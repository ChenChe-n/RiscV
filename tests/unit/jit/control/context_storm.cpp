#include <array>
#include <cstddef>
#include <cstdint>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                    cvm2::isa::rv64i, cvm2::isa::sv39>;

    constexpr std::uint64_t pte_v = 1;
    constexpr std::uint64_t pte_r = 2;
    constexpr std::uint64_t pte_w = 4;
    constexpr std::uint64_t pte_x = 8;
    constexpr std::uint64_t pte_a = 0x40;
    constexpr std::uint64_t pte_d = 0x80;

    constexpr std::uint64_t pte_table(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }
    constexpr std::uint64_t pte_leaf(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
    }
    constexpr std::uint32_t ld(unsigned rd, unsigned rs1) {
        return (rs1 << 15) | (3u << 12) | (rd << 7) | 0x03u;
    }
    constexpr std::uint32_t jal(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 20) & 1) << 31) | (((v >> 1) & 0x3ff) << 21) |
               (((v >> 11) & 1) << 20) | (((v >> 12) & 0xff) << 12) |
               (rd << 7) | 0x6fu;
    }

    constexpr std::uint64_t code_va = 0x1000;
    constexpr std::uint64_t data_va = 0x2000;
    constexpr std::uint64_t code_pa = 0x27000;
    constexpr std::uint64_t data_pa_base = 0x30000;
    constexpr std::uint64_t context_count = 12;
    constexpr std::uint64_t memory_size = 0x40000;

    void set_context(jit_t& jit, std::uint64_t root_ppn) {
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | root_ppn;
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        jit.mem().set_ctx(ctx);
    }

    void run_load_loop(jit_t& jit, std::uint64_t expected, const char* what) {
        jit.regs().x.x[5] = data_va;
        jit.regs().x.x[10] = 0;
        jit.regs().pc = code_va;
        bool returned = false;
        for (unsigned i = 0; i < 8; ++i) {
            check(!jit.jit_step(), what);
            if (jit.pc() == code_va) {
                returned = true;
                break;
            }
        }
        check(returned, "context storm returns to shared source VA");
        check_eq(jit.regs().x.x[10], expected, "same data VA resolves through active root");
    }
} // namespace

CVMT_CASE(jit_context_storm_over_eight_roots_and_mapping_invalidations) {
    jit_t jit{memory_size};
    auto& mem = jit.mem();

    // Twelve roots share code VA/PA but map one data VA to twelve distinct PAs.
    for (std::uint64_t i = 0; i < context_count; ++i) {
        const std::uint64_t root = 0x1000 + i * 0x3000;
        const std::uint64_t middle = root + 0x1000;
        const std::uint64_t leaf = root + 0x2000;
        const std::uint64_t data_pa = data_pa_base + i * 0x1000;
        check(!mem.store_phys<std::uint64_t>(root, pte_table(middle)), "write root PTE");
        check(!mem.store_phys<std::uint64_t>(middle, pte_table(leaf)), "write middle PTE");
        check(!mem.store_phys<std::uint64_t>(leaf + 1 * 8, pte_leaf(code_pa)),
              "map shared code VA");
        check(!mem.store_phys<std::uint64_t>(leaf + 2 * 8, pte_leaf(data_pa)),
              "map context-specific data VA");
        check(!mem.store_phys<std::uint64_t>(data_pa, 0xC07E'0000'0000'0000ull + i),
              "initialize context-specific data page");
    }
    check(!mem.store_phys<std::uint32_t>(code_pa, ld(10, 5)), "write shared load instruction");
    check(!mem.store_phys<std::uint32_t>(code_pa + 4, jal(0, -4)), "write source loop");

    jit.set_jit_stop_pc(code_va);
    for (std::uint64_t round = 0; round < 3; ++round) {
        // Ascending then descending order deliberately exceeds the eight-entry
        // context registry and repeatedly revisits both resident and evicted roots.
        for (std::uint64_t step = 0; step < context_count; ++step) {
            const std::uint64_t i = round % 2 == 0 ? step : context_count - step - 1;
            set_context(jit, (0x1000 + i * 0x3000) >> 12);
            run_load_loop(jit, 0xC07E'0000'0000'0000ull + i,
                          "JIT load succeeds while switching more than eight roots");
        }
    }

    // Edit context 0's data PTE, execute a global SFENCE equivalent, and prove
    // the same VA observes the replacement physical page.
    constexpr std::uint64_t replacement_pa = 0x3D000;
    check(!mem.store_phys<std::uint64_t>(replacement_pa, 0xA11A'5F00'1234'5678ull),
          "initialize PTE replacement data page");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 2 * 8, pte_leaf(replacement_pa)),
          "replace context 0 data PTE");
    mem.bump_version();
    set_context(jit, 1);
    run_load_loop(jit, 0xA11A'5F00'1234'5678ull,
                  "SFENCE-equivalent version bump refreshes context 0 data mapping");

    // Replacing the backing physical page through the host mapping API must
    // invalidate cached translations/code metadata before the next load.
    alignas(4096) std::array<std::byte, 4096> borrowed{};
    constexpr std::uint64_t borrowed_value = 0xB077'0A6E'1122'3344ull;
    for (std::size_t i = 0; i < sizeof(borrowed_value); ++i)
        borrowed[i] = static_cast<std::byte>((borrowed_value >> (8 * i)) & 0xFF);
    check(!mem.map_borrowed(replacement_pa, borrowed.data(), borrowed.size(), false),
          "replace data page with borrowed host mapping");
    run_load_loop(jit, borrowed_value,
                  "host mapping invalidation refreshes translated data backing");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
