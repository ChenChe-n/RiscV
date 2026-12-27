// Fixed-round Zvkt multiplication primitive: compile-time and hand-known results.
#include <cstdint>
#include "cvm2/cpu/exec/modules/vector_fixed_multiply.hpp"
#include "../framework/framework.hpp"

namespace {
    using cvm2::detail::exec::vector::fixed_product;
    using cvm2::detail::exec::vector::multiply_fixed;

    static_assert(multiply_fixed<8>(0xFF, 0xFF) == fixed_product<8>{0xFE01, 0});
    static_assert(multiply_fixed<8>(0x81, 0x80) == fixed_product<8>{0x4080, 0});
    static_assert(multiply_fixed<8>(0x1FF, 0x102) == fixed_product<8>{0x01FE, 0});

    static_assert(multiply_fixed<16>(0xFFFF, 0xFFFF) == fixed_product<16>{0xFFFE'0001, 0});
    static_assert(multiply_fixed<16>(0x1234, 0x5678) == fixed_product<16>{0x0626'0060, 0});

    static_assert(multiply_fixed<32>(0xFFFF'FFFF, 0xFFFF'FFFF) ==
                  fixed_product<32>{0xFFFF'FFFE'0000'0001, 0});
    static_assert(multiply_fixed<32>(0x8000'0000, 2) ==
                  fixed_product<32>{0x0000'0001'0000'0000, 0});

    static_assert(multiply_fixed<64>(0xFFFF'FFFF'FFFF'FFFF,
                                     0xFFFF'FFFF'FFFF'FFFF) ==
                  fixed_product<64>{0x1, 0xFFFF'FFFF'FFFF'FFFE});
    static_assert(multiply_fixed<64>(0x8000'0000'0000'0000, 2) ==
                  fixed_product<64>{0, 1});
}

CVMT_CASE(zvkt_fixed_round_unsigned_multiply_known_results) {
    using cvm2test::check;

    check(multiply_fixed<8>(0, 0xFF) == fixed_product<8>{0, 0},
          "8-bit zero product has zero limbs");
    check(multiply_fixed<16>(0x1234, 0x5678) == fixed_product<16>{0x0626'0060, 0},
          "16-bit full product is contained in the low limb");
    volatile std::uint64_t runtime_a16 = 0x1234;
    volatile std::uint64_t runtime_b16 = 0x5678;
    check(multiply_fixed<16>(runtime_a16, runtime_b16) ==
              fixed_product<16>{0x0626'0060, 0},
          "16-bit runtime operands produce the hand-computed full product");
    check(multiply_fixed<32>(0xFFFF'FFFF, 2) ==
              fixed_product<32>{0x0000'0001'FFFF'FFFE, 0},
          "32-bit full product and low-half result are available in the low limb");
    check(multiply_fixed<64>(0xFFFF'FFFF'FFFF'FFFF, 2) ==
              fixed_product<64>{0xFFFF'FFFF'FFFF'FFFE, 1},
          "64-bit full product carries into the high limb");
    volatile std::uint64_t runtime_a64 = 0xFFFF'FFFF'FFFF'FFFF;
    volatile std::uint64_t runtime_b64 = 2;
    check(multiply_fixed<64>(runtime_a64, runtime_b64) ==
              fixed_product<64>{0xFFFF'FFFF'FFFF'FFFE, 1},
          "64-bit runtime operands produce the hand-computed two-limb result");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
