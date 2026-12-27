// Ziccif-aligned fetch checks for mixed 16/32-bit instruction streams.

#include <cstdint>
#include <array>
#include <cstdio>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "../framework/framework.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    struct fetch_probe {
        mutable std::array<unsigned, 2> calls{};

        template <class T>
        cvm2::load_result<T> fetch(std::uint64_t) const {
            if constexpr (sizeof(T) == 4) {
                ++calls[1];
                return {static_cast<T>(0x00100093u), nullptr};
            } else {
                ++calls[0];
                return {static_cast<T>(0x0093u), nullptr};
            }
        }
    };
}


CVMT_CASE(ziccif_aligned_word_fetch_is_single_backend_access) {
    fetch_probe mem{};
    const auto result = cvm2::detail::exec::fetch<true>(mem, 0x1000);
    check(!result.err && result.inst == 0x00100093u,
          "naturally aligned instruction fetch returns the complete word");
    check(mem.calls[1] == 1 && mem.calls[0] == 0,
          "naturally aligned 32-bit fetch uses one backend operation");
}

CVMT_CASE(ziccif_unaligned_32bit_instruction_uses_halfword_fetches) {
    cvm2::memory<isa::rv64i, isa::c> mem{0x3000};
    constexpr std::uint64_t pc = 0x1002;
    constexpr std::uint16_t low = 0x0093;  // ADDI x1,x0,1 low half
    constexpr std::uint16_t high = 0x0010;
    mem.template store<std::uint16_t>(pc, low);
    mem.template store<std::uint16_t>(pc + 2, high);

    const auto result = cvm2::detail::exec::fetch<true>(mem, pc);
    check(!result.err && result.inst == 0x00100093u,
          "32-bit instruction at PC mod 4 = 2 is assembled from aligned halves");
}

CVMT_CASE(ziccif_cross_page_halfword_fetch) {
    cvm2::memory<isa::rv64i, isa::c> mem{0x3000};
    constexpr std::uint64_t pc = 0x0FFE;
    mem.template store<std::uint16_t>(pc, 0x0093);
    mem.template store<std::uint16_t>(pc + 2, 0x0010);

    const auto result = cvm2::detail::exec::fetch<true>(mem, pc);
    check(!result.err && result.inst == 0x00100093u,
          "instruction can span pages using two naturally aligned halfword fetches");
}

CVMT_CASE(ziccif_second_half_fault_propagates) {
    cvm2::memory<isa::rv64i, isa::c> mem{0x1000};
    constexpr std::uint64_t pc = 0x0FFE;
    mem.template store<std::uint16_t>(pc, 0x0093);
    const auto result = cvm2::detail::exec::fetch<true>(mem, pc);
    check(result.err && std::holds_alternative<cvm2::memory_fault>(*result.err),
          "fault on the second halfword is reported as a fetch fault");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
