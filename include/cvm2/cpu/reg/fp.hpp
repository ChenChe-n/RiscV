#pragma once

/// F / D 共用的浮点寄存器组。
/// FLEN 恒为 64：D 需要，F 的单精度值按 NaN-box 存在低 32 位（高 32 位全 1）。
/// 因此 F 与 D 是同一组 f0–f31，`isa::d` 不引入新状态。

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"

namespace cvm2::detail::reg {

    /// f 与 d 共用：f0–f31（64 位）+ fcsr，f0 无零值约束
    struct freg64 {
        std::array<std::uint64_t, 32> f{};
        std::uint32_t                 fcsr = 0; ///< fflags[4:0] | frm[7:5]

        constexpr std::uint64_t ld(std::uint8_t id) const noexcept {
            return f[id];
        }
        constexpr void st(std::uint8_t id, std::uint64_t v) noexcept {
            f[id] = v;
        }
    };

    template <class... Ext>
    struct reg_groups_of<isa::f, Ext...> {
        static constexpr bool present = true;
        freg64                f;
    };

    /// 寄存器组是否带浮点槽——指令层用它决定要不要把 fcsr 接进 CSR 空间
    template <class Regs, class = void>
    struct has_freg : std::false_type {};
    template <class Regs>
    struct has_freg<Regs, std::void_t<decltype(std::declval<Regs&>().f)>> : std::true_type {};

    /// fcsr 的三个地址视图；fflags 与 frm 是 fcsr 的切片
    inline constexpr std::uint16_t csr_fflags = 0x001;
    inline constexpr std::uint16_t csr_frm    = 0x002;
    inline constexpr std::uint16_t csr_fcsr   = 0x003;

    inline constexpr std::uint32_t fflags_bits = 0x1F;
    inline constexpr std::uint32_t frm_bits    = 0x07;

    /// 读 fflags / frm / fcsr；地址不属这三个返回 false
    constexpr bool fp_csr_read(const freg64& r, std::uint16_t addr, std::uint64_t& out) noexcept {
        switch (addr) {
        case csr_fflags: out = r.fcsr & fflags_bits; return true;
        case csr_frm: out = (r.fcsr >> 5) & frm_bits; return true;
        case csr_fcsr: out = r.fcsr; return true;
        }
        return false;
    }

    /// 写 fflags / frm / fcsr；三个地址互为切片，写任一都只动自己那几位
    constexpr bool fp_csr_write(freg64& r, std::uint16_t addr, std::uint64_t v) noexcept {
        const auto value = static_cast<std::uint32_t>(v);
        switch (addr) {
        case csr_fflags:
            r.fcsr = (r.fcsr & ~fflags_bits) | (value & fflags_bits);
            return true;
        case csr_frm:
            r.fcsr = (r.fcsr & ~(frm_bits << 5)) | ((value & frm_bits) << 5);
            return true;
        case csr_fcsr:
            r.fcsr = value & (fflags_bits | (frm_bits << 5));
            return true;
        }
        return false;
    }

} // namespace cvm2::detail::reg
