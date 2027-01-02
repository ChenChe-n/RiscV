// Fixed-workload RV64GC+Sv39 step benchmark with 32-bit instructions at pc % 4 == 2.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

namespace {

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;
    using vm_t = cvm2::test_vm<isa::rv64i, isa::c, isa::zicsr, isa::mode_s,
                         isa::mode_u, isa::sv39, isa::vio_mtime, isa::vio_mtimecmp>;
    using steady_clock = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t pt_root = 0xF0000;
    constexpr std::uint64_t pt_mid = 0xE0000;
    constexpr std::uint64_t pt_leaf = 0xD0000;
    constexpr std::uint64_t mret_site = 0xC0000;
    constexpr std::uint64_t trap_site = 0xC1000;
    constexpr std::uint64_t ops = 1'500'000;
    constexpr int rounds = 7;

    volatile std::uint64_t g_sink = 0;

    void prepare(vm_t& vm) {
        constexpr std::uint64_t v = 1, r = 2, w = 4, x = 8, a = 64, d = 128;
        const auto pte = [](std::uint64_t pa, std::uint64_t flags) {
            return ((pa >> 12) << 10) | flags;
        };
        vm.mem().template store<std::uint64_t>(pt_root, pte(pt_mid, v));
        vm.mem().template store<std::uint64_t>(pt_mid, pte(pt_leaf, v));
        for (std::uint64_t i = 0; i < mem_size / 4096; ++i)
            vm.mem().template store<std::uint64_t>(pt_leaf + i * 8,
                                                   pte(i * 4096, v | r | w | x | a | d));

        vm.mem().pmp().set_addr(0, ((mem_size / 2) - 1) >> 2);
        vm.mem().pmp().set_cfg(0, 0x1F);

        constexpr std::uint16_t cnop = 0x0001;
        vm.mem().template store<std::uint16_t>(code_base, cnop);
        vm.mem().template store<std::uint32_t>(code_base + 2,
                                                enc::I::encode(0x13, 5, 0, 5, 1));
        vm.mem().template store<std::uint16_t>(code_base + 6, cnop);
        vm.mem().template store<std::uint32_t>(code_base + 8,
                                                enc::I::encode(0x13, 6, 0, 6, 1));
        vm.mem().template store<std::uint16_t>(code_base + 12, cnop);
        vm.mem().template store<std::uint32_t>(code_base + 14,
                                                enc::J::encode(0x6F, 0, -14));
        vm.mem().template store<std::uint32_t>(trap_site, enc::J::encode(0x6F, 0, 0));
        vm.mem().template store<std::uint32_t>(mret_site, 0x3020'0073u);

        vm.io().mtimecmp = ~std::uint64_t{0};
        namespace ca = cvm2::detail::reg::csr_addr;
        vm.regs().csr.write(ca::mtvec, trap_site);
        vm.regs().csr.write(ca::mepc, code_base);
        vm.regs().csr.write(ca::mstatus, 1ull << 11);
        vm.regs().csr.write(ca::satp, (8ull << 60) | (pt_root >> 12));
        vm.regs().pc = mret_site;
        if (vm.step())
            std::abort();
    }

    template <class VM>
    double run(VM& vm) {
        struct sample { double seconds; std::uint64_t retired; };
        std::array<sample, rounds> times{};
        for (auto& result : times) {
            vm.regs().pc = code_base;
            vm.regs().x.st(5, 0);
            vm.regs().x.st(6, 0);
            const auto start = steady_clock::now();
            std::uint64_t retired = 0;
            if constexpr (requires { vm.last_total_steps(); }) {
                // A JIT step can retire a whole block and continue through
                // already-linked blocks. Budget guest instructions, not calls
                // to step(), and use its exact retirement count.
                while (retired < ops) {
                    if (vm.step()) std::abort();
                    const auto just_retired = vm.last_total_steps();
                    if (just_retired == 0) std::abort();
                    retired += just_retired;
                }
            } else {
                for (std::uint64_t i = 0; i < ops; ++i)
                    if (vm.step()) std::abort();
                retired = ops;
            }
            const std::uint64_t full_loops = retired / 6;
            const std::uint64_t remainder = retired % 6;
            const std::uint64_t expected_x5 = full_loops + (remainder > 1 ? 1 : 0);
            const std::uint64_t expected_x6 = full_loops + (remainder > 3 ? 1 : 0);
            if (vm.regs().x.ld(5) != expected_x5 || vm.regs().x.ld(6) != expected_x6)
                std::abort();
            result.seconds = std::chrono::duration<double>(steady_clock::now() - start).count();
            result.retired = retired;
            g_sink = vm.regs().x.ld(5) ^ vm.regs().x.ld(6);
        }
        std::sort(times.begin(), times.end(), [](const sample& a, const sample& b) {
            return a.seconds < b.seconds;
        });
        const auto& median = times[times.size() / 2];
        return static_cast<double>(median.retired) / median.seconds / 1e6;
    }

} // namespace

int main() {
    vm_t vm{mem_size};
    prepare(vm);
    std::printf("STEP_SV39 %.3f\n", run(vm));
}
