#pragma once

#include <array>
#include <cstdint>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    /// f 浮点寄存器组：f0–f31，FLEN = 32，f0 无零值约束
    struct freg32 {
        std::array<float, 32> f{};

        constexpr float ld(std::uint8_t id) const noexcept {
            return f[id];
        }
        constexpr void st(std::uint8_t id, float v) noexcept {
            f[id] = v;
        }
    };

    template <>
    struct reg_groups_of<isa::f> {
        static constexpr bool present = true;
        freg32                f;
    };
} // namespace cvm::detail::reg
