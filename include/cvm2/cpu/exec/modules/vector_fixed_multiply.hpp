#pragma once

/// Fixed-round unsigned multiplication for statically enabled Zvkt paths.
/// This primitive is independent of the vector instruction handlers.

#include <cstdint>

namespace cvm2::detail::exec::vector {

    /// Complete unsigned 2*Bits product in two 64-bit limbs.
    /// For Bits below 64, `low` contains the complete product and `high` is zero.
    template <unsigned Bits>
    struct fixed_product {
        static_assert(Bits == 8 || Bits == 16 || Bits == 32 || Bits == 64,
                      "fixed_product supports only 8, 16, 32, or 64 bits");

        std::uint64_t low;
        std::uint64_t high;

        constexpr bool operator==(const fixed_product&) const = default;
    };

    /// Multiply the low Bits of a and b in exactly Bits shift-add rounds.
    /// Partial-product selection uses a bit mask, with no source-level
    /// data-dependent branch or lookup table.
    template <unsigned Bits>
    constexpr fixed_product<Bits> multiply_fixed(std::uint64_t a,
                                                  std::uint64_t b) noexcept {
        static_assert(Bits == 8 || Bits == 16 || Bits == 32 || Bits == 64,
                      "multiply_fixed supports only 8, 16, 32, or 64 bits");

        if constexpr (Bits < 64) {
            constexpr std::uint64_t input_mask = (std::uint64_t{1} << Bits) - 1;
            a &= input_mask;
            b &= input_mask;
        }

        std::uint64_t product_low = 0;
        std::uint64_t product_high = 0;
        std::uint64_t addend_low = a;
        std::uint64_t addend_high = 0;

        for (unsigned round = 0; round < Bits; ++round) {
            const std::uint64_t select = std::uint64_t{0} - (b & 1u);
            const std::uint64_t partial_low = addend_low & select;
            const std::uint64_t partial_high = addend_high & select;

            const std::uint64_t previous_low = product_low;
            product_low += partial_low;
            const std::uint64_t carry =
                static_cast<std::uint64_t>(product_low < previous_low);
            product_high += partial_high;
            product_high += carry;

            addend_high = (addend_high << 1) | (addend_low >> 63);
            addend_low <<= 1;
            b >>= 1;
        }

        return {product_low, product_high};
    }

} // namespace cvm2::detail::exec::vector

