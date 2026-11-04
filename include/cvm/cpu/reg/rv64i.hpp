#pragma once

#include <array>
#include <cstdint>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    /// rv64i 的 x0–x31，x0 恒为 0
    struct xreg64 {
        std::array<std::uint64_t, 32> x{};

        constexpr std::uint64_t ld(std::uint8_t id) const noexcept {
            return x[id];
        }
        constexpr void st(std::uint8_t id, std::uint64_t v) noexcept {
            if (id != 0)
                x[id] = v;
        }
    };

    template <class... Ext>
    struct reg_groups_of<isa::rv64i, Ext...> {
        static constexpr bool present = true;
        xreg64                x;
        std::uint64_t         pc = 0;
    };
} // namespace cvm::detail::reg
