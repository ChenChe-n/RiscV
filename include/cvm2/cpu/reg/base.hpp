#pragma once

/// 通用寄存器组：x0–x31 与 pc，x0 恒为 0 的约束由寄存器组自己保证。
/// 位宽由基础 ISA 决定，两组各自独立，机器只带其中一份。

#include <array>
#include <cstdint>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"

namespace cvm2::detail::reg {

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

} // namespace cvm2::detail::reg
