// RV64GC compressed-fetch microbenchmark for 32-bit instructions at pc % 4 == 2.
//
// Each timed direction runs 8M fetches. The baseline and candidate versions
// use this same source so the only code difference is exec::fetch().

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

namespace {

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;
    using vm_t = cvm2::test_vm<isa::rv64i, isa::c>;
    using steady_clock = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t ops = 8'000'000;
    constexpr std::uint64_t warmup = ops / 4;
    constexpr int rounds = 7;
    volatile std::uint64_t g_sink = 0;

    template <class F>
    double measure(F&& run) {
        run(warmup);
        std::array<double, rounds> times{};
        for (double& elapsed : times) {
            const auto start = steady_clock::now();
            run(ops);
            elapsed = std::chrono::duration<double>(steady_clock::now() - start).count();
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    }

    double run(bool compressed_mix) {
        vm_t vm{mem_size};
        constexpr std::uint16_t cnop = 0x0001;
        constexpr std::uint32_t addi = enc::I::encode(0x13, 5, 0, 6, 7);
        for (std::uint64_t i = 0; i < 16; ++i) {
            const std::uint64_t pc = code_base + 2 + i * 8;
            if (compressed_mix && (i & 1u) == 0)
                vm.mem().template store<std::uint16_t>(pc, cnop);
            else
                vm.mem().template store<std::uint32_t>(pc, addi);
        }

        std::uint64_t sink = 0;
        const double elapsed = measure([&](std::uint64_t n) {
            sink = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                const std::uint64_t pc = code_base + 2 + (i & 15u) * 8;
                sink += cvm2::detail::exec::fetch<true>(vm.mem(), pc).inst;
            }
        });
        g_sink = sink;
        return static_cast<double>(ops) / elapsed / 1e6;
    }

} // namespace

int main() {
    std::printf("FETCH32 %.3f\n", run(false));
    std::printf("FETCHMIX %.3f\n", run(true));
}
