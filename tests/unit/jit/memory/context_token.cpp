#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    namespace isa = cvm2::isa;

    constexpr std::uint64_t satp_root(std::uint64_t ppn) {
        return (std::uint64_t{8} << 60) | ppn;
    }

    struct sfence_observer_counter {
        unsigned calls = 0;
        bool succeed = true;
        static bool notify(void* owner,
                           const cvm2::detail::memory::sfence_scope&) noexcept {
            auto& counter = *static_cast<sfence_observer_counter*>(owner);
            ++counter.calls;
            return counter.succeed;
        }
    };
}

CVMT_CASE(jit_context_tokens_retain_exact_space_and_permission_variants) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);

    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    const auto a = mem.jit_context_id();
    const auto epoch = mem.jit_version();
    ctx.satp = satp_root(2);
    mem.set_ctx(ctx);
    const auto b = mem.jit_context_id();
    check(a != b && mem.jit_version() == epoch,
          "different SATP roots have stable identities at one mapping epoch");
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "A to B to A reuses the resident A context ID");

    ctx.set_level(cvm2::mode_u, cvm2::mode_u);
    mem.set_ctx(ctx);
    const auto u = mem.jit_context_id();
    check(u != a, "U permissions have a distinct context token");
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "returning to S reuses the exact S context");
    ctx.sum = true;
    mem.set_ctx(ctx);
    const auto sum = mem.jit_context_id();
    check(sum != a, "SUM is part of the exact context key");
    ctx.sum = false;
    ctx.mxr = true;
    mem.set_ctx(ctx);
    check(mem.jit_context_id() != a && mem.jit_context_id() != sum,
          "MXR is part of the exact context key");
    ctx.sum = false;
    ctx.mxr = false;
    ctx.set_level(cvm2::mode_m, cvm2::mode_s); // MPRV effective data level S
    mem.set_ctx(ctx);
    const auto mprv_s = mem.jit_context_id();
    ctx.set_level(cvm2::mode_m, cvm2::mode_m);
    mem.set_ctx(ctx);
    check(mem.jit_context_id() != mprv_s,
          "MPRV effective data privilege is part of the exact context key");
}

CVMT_CASE(jit_context_tokens_global_epoch_and_pmp_invalidate_all_spaces) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(3);
    mem.set_ctx(ctx);
    const auto a = mem.jit_context_id();
    const auto before_fence_epoch = mem.jit_version();
    ctx.satp = satp_root(4);
    mem.set_ctx(ctx);
    const auto b = mem.jit_context_id();
    const auto before_fence_b_epoch = mem.jit_version();

    mem.invalidate_translation(cvm2::memory<isa::rv64i, isa::sv39>::jit_sfence_scope{});
    const auto after_fence_epoch = mem.jit_version();
    check(after_fence_epoch != before_fence_b_epoch && after_fence_epoch != before_fence_epoch,
          "global SFENCE advances mapping epoch without changing context identity");
    check_eq(mem.jit_context_id(), b, "global SFENCE preserves active B context ID");
    ctx.satp = satp_root(3);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "global SFENCE preserves inactive A context ID");
    check_eq(mem.jit_version(), after_fence_epoch,
             "all contexts observe the same global mapping epoch");

    std::array<std::byte, 4096> borrowed{};
    const auto before_map = mem.jit_version();
    const auto map_context = mem.jit_context_id();
    check(!mem.map_borrowed(0x10000, borrowed.data(), borrowed.size(), false),
          "map_borrowed succeeds in paged memory");
    const auto after_map = mem.jit_version();
    check(after_map != before_map && mem.jit_context_id() == map_context,
          "map_borrowed advances epoch while preserving context identity");
    ctx.satp = satp_root(4);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), b, "mapping change preserves inactive B identity");
    check_eq(mem.jit_version(), after_map,
             "mapping change is one global epoch shared by all contexts");
    const auto before_unmap = mem.jit_version();
    check(!mem.unmap(0x10000, borrowed.size()), "unmap succeeds in paged memory");
    check(mem.jit_version() != before_unmap, "unmap globally advances mapping epoch");

    using guarded_t = cvm2::memory<isa::rv64i, isa::mode_s>;
    guarded_t guarded{0x20000};
    const auto before_pmp = guarded.jit_version();
    guarded.pmp().set_addr(0, ~std::uint64_t{0});
    const auto after_pmp = guarded.jit_version();
    check(after_pmp != before_pmp,
          "PMP generation change advances global mapping epoch");
    guarded.set_priv(cvm2::mode_s, cvm2::mode_s);
    const auto s = guarded.jit_context_id();
    guarded.set_priv(cvm2::mode_u, cvm2::mode_u);
    check(guarded.jit_context_id() != s,
          "guarded bare privilege changes select distinct context IDs");
}

CVMT_CASE(sfence_observers_are_multiple_raii_and_fail_closed) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    sfence_observer_counter first{}, second{};
    auto first_handle = mem.register_sfence_observer(&first, &sfence_observer_counter::notify);
    auto second_handle = mem.register_sfence_observer(&second, &sfence_observer_counter::notify);
    check(static_cast<bool>(first_handle) && static_cast<bool>(second_handle),
          "two JIT observers register on one memory");
    mem.invalidate_translation({0x4000, std::uint16_t{3}, false});
    check_eq(first.calls, 1u, "first observer receives scoped fence");
    check_eq(second.calls, 1u, "second observer receives scoped fence");

    first_handle.reset();
    auto moved = std::move(mem);
    moved.invalidate_translation({0x8000, std::uint16_t{3}, false});
    check_eq(first.calls, 1u, "RAII reset detaches the first observer");
    check_eq(second.calls, 2u, "observer state follows moved memory");

    mem_t crowded{0x20000};
    std::array<sfence_observer_counter, 9> counters{};
    std::array<cvm2::detail::memory::sfence_observer_handle, 9> handles{};
    for (std::size_t i = 0; i < handles.size(); ++i)
        handles[i] = crowded.register_sfence_observer(
            &counters[i], &sfence_observer_counter::notify);
    check(!static_cast<bool>(handles.back()), "observer capacity exhaustion is reported");
    const auto before = crowded.jit_version();
    crowded.invalidate_translation({0x4000, std::uint16_t{3}, false});
    check(crowded.jit_version() != before,
          "observer capacity exhaustion falls back to global epoch invalidation");
}

CVMT_CASE(va_table_scoped_fence_preserves_unrelated_asid_va_and_global_entries) {
    cvm2::jit::va_table table{64};
    std::byte page{};
    std::uint64_t pa_page = 0;
    std::byte* host_page = nullptr;
    constexpr std::uint64_t va = 0x2000;
    constexpr std::uint64_t outside_va = 0x4000'0000;
    table.insert(va, 0x9000, 3, 1, cvm2::jit::va_table::read, &page, false, 3);
    table.insert(va, 0xA000, 4, 1, cvm2::jit::va_table::read, &page, false, 4);
    table.insert(outside_va, 0xB000, 3, 1, cvm2::jit::va_table::read, &page, false, 3);
    table.insert(va, 0xC000, 5, 1, cvm2::jit::va_table::read, &page, true, 5);

    table.invalidate_scoped(va, std::uint16_t{3}, false, 30);
    check(!table.lookup(va, 3, 1, cvm2::jit::va_table::read, pa_page, &host_page),
          "matching ASID and VA entry is invalidated");
    check(table.lookup(va, 4, 1, cvm2::jit::va_table::read, pa_page, &host_page) &&
              pa_page == 0xA000,
          "same VA in an unrelated ASID remains cached");
    check(table.lookup(outside_va, 3, 1, cvm2::jit::va_table::read, pa_page, &host_page) &&
              pa_page == 0xB000,
          "same ASID outside the conservative superpage range remains cached");
    check(table.lookup(va, 5, 1, cvm2::jit::va_table::read, pa_page, &host_page, true) &&
              pa_page == 0xC000,
          "ASID-specific fence preserves global entry");
}

CVMT_CASE(jit_context_tokens_retain_256_and_evict_without_reuse) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    std::vector<std::uint64_t> issued;
    issued.reserve(700);
    for (std::uint64_t root = 1; root <= 700; ++root) {
        ctx.satp = satp_root(root);
        mem.set_ctx(ctx);
        const auto token = mem.jit_context_id();
        check(token != 0, "every resident context gets a nonzero token");
        for (const auto old : issued)
            check(token != old, "eviction never reuses a prior token");
        const std::size_t resident_start = issued.size() > 255 ? issued.size() - 255 : 0;
        for (std::size_t i = resident_start; i < issued.size(); ++i)
            check(((token ^ issued[i]) & 0x3fffu) != 0,
                  "resident tokens have distinct low 14 index bits");
        issued.push_back(token);
    }
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    const auto reissued = mem.jit_context_id();
    check(reissued != issued.front(), "an evicted address space receives a fresh token");
    for (const auto old : issued)
        check(reissued != old, "fresh post-eviction token is never reused");

    check(sizeof(cvm2::memory<isa::rv32i>) == 72,
          "plain bare/no-PMP memory keeps its existing object size");
    check(sizeof(cvm2::memory<isa::rv32i, isa::sv32>) == 6336,
          "Sv32 memory includes its 16-byte SFENCE observer state");
    check(sizeof(cvm2::memory<isa::rv64i, isa::sv39>) == 7016,
          "Sv39 memory includes its 16-byte SFENCE observer state");
    check(sizeof(cvm2::memory<isa::rv64i, isa::mode_s>) == 6688,
          "protected bare memory keeps its previous object size");
    check(sizeof(cvm2::memory<isa::rv64i, isa::mode_s, isa::mode_u, isa::sv39>) == 7440,
          "Sv39 S/U memory includes its 16-byte SFENCE observer state");
    check(sizeof(cvm2::detail::memory::jit_context_registry) == 6192,
          "256-entry exact-key context registry has the documented 6192-byte footprint");
}

CVMT_CASE(jit_context_token_survives_memory_move) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t source{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = satp_root(9);
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    source.set_ctx(ctx);
    const auto token = source.jit_context_id();
    const auto epoch = source.jit_version();
    mem_t moved{std::move(source)};
    check_eq(moved.jit_context_id(), token,
             "moving memory preserves its active exact context ID");
    check_eq(moved.jit_version(), epoch, "moving memory preserves mapping epoch");
    ctx.satp = satp_root(10);
    moved.set_ctx(ctx);
    check(moved.jit_context_id() != token,
          "moved memory still selects a distinct ID for another root");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
