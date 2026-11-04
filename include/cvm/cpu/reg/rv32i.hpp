#pragma once

#include <array>
#include <cstdint>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    /// rv32i 的 x0–x31，x0 恒为 0
    struct xreg32 {
        std::array<std::uint32_t, 32> x{};

        constexpr std::uint32_t ld(std::uint8_t id) const noexcept {
            return x[id];
        }
        constexpr void st(std::uint8_t id, std::uint32_t v) noexcept {
            if (id != 0)
                x[id] = v;
        }
    };

    template <class... Ext>
    struct reg_groups_of<isa::rv32i, Ext...> {
        static constexpr bool present = true;
        xreg32                x;
        std::uint32_t         pc = 0;
    };
} // namespace cvm::detail::reg
