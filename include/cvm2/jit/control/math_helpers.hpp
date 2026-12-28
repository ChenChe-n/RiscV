#pragma once

/// 计划 3C 的纯计算 C++ helper：只接受两个 64 位值、返回一个 64 位值，
/// 不接触客户机内存、PC、CSR 或特权级，也不会产生客户机陷入。
/// 机器码用绝对间接调用（函数地址加载进寄存器后 `call reg`/`jalr`），
/// 函数地址位于进程固定代码段，JIT 块整体复制搬迁无需修改任何字节（25A）。

#include <bit>
#include <cstdint>
#include <limits>

#include "cvm2/jit/frontend/riscv/instruction.hpp"

namespace cvm2::jit::math_helpers {

    namespace detail {
        using u64 = std::uint64_t;
        using i64 = std::int64_t;

        constexpr u64 mul_hi_uu(u64 a, u64 b) noexcept {
            // 拆高低 32 位乘法，标准 C++ 可在 MSVC 下编译（与解释器 m.hpp 同式）
            constexpr u64 half = 0xFFFF'FFFFULL;
            const u64 a0 = a & half, a1 = a >> 32;
            const u64 b0 = b & half, b1 = b >> 32;
            const u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
            const u64 mid = (p00 >> 32) + (p01 & half) + (p10 & half);
            return p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
        }
        constexpr u64 sext32(u64 v) noexcept {
            return static_cast<u64>(static_cast<i64>(static_cast<std::int32_t>(v)));
        }
    } // namespace detail

    using u64 = std::uint64_t;
    using fn_t = u64 (*)(u64, u64) noexcept;

    inline u64 mul(u64 a, u64 b) noexcept { return a * b; }
    inline u64 mulh(u64 a, u64 b) noexcept {
        u64 hi = detail::mul_hi_uu(a, b);
        const u64 ma = u64{0} - (a >> 63), mb = u64{0} - (b >> 63);
        hi -= b & ma;
        hi -= a & mb;
        return hi;
    }
    inline u64 mulhsu(u64 a, u64 b) noexcept {
        return detail::mul_hi_uu(a, b) - (b & (u64{0} - (a >> 63)));
    }
    inline u64 mulhu(u64 a, u64 b) noexcept { return detail::mul_hi_uu(a, b); }
    inline u64 div_s(u64 a, u64 b) noexcept {
        if (b == 0) return std::numeric_limits<u64>::max();
        if (a == (u64{1} << 63) && b == std::numeric_limits<u64>::max()) return a;
        return static_cast<u64>(static_cast<std::int64_t>(a) / static_cast<std::int64_t>(b));
    }
    inline u64 div_u(u64 a, u64 b) noexcept { return b == 0 ? std::numeric_limits<u64>::max() : a / b; }
    inline u64 rem_s(u64 a, u64 b) noexcept {
        if (b == 0) return a;
        if (a == (u64{1} << 63) && b == std::numeric_limits<u64>::max()) return 0;
        return static_cast<u64>(static_cast<std::int64_t>(a) % static_cast<std::int64_t>(b));
    }
    inline u64 rem_u(u64 a, u64 b) noexcept { return b == 0 ? a : a % b; }

    inline u64 mulw(u64 a, u64 b) noexcept { return detail::sext32(static_cast<u64>(std::uint32_t(a) * std::uint32_t(b))); }
    inline u64 divw(u64 a, u64 b) noexcept {
        const std::uint32_t ua = std::uint32_t(a), ub = std::uint32_t(b);
        std::uint32_t r = 0;
        if (ub == 0) r = 0xFFFF'FFFFu;
        else if (ua == 0x8000'0000u && ub == 0xFFFF'FFFFu) r = ua;
        else r = static_cast<std::uint32_t>(static_cast<std::int32_t>(ua) / static_cast<std::int32_t>(ub));
        return detail::sext32(r);
    }
    inline u64 divuw(u64 a, u64 b) noexcept {
        const std::uint32_t ua = std::uint32_t(a), ub = std::uint32_t(b);
        return detail::sext32(ub == 0 ? 0xFFFF'FFFFu : (ua / ub));
    }
    inline u64 remw(u64 a, u64 b) noexcept {
        const std::uint32_t ua = std::uint32_t(a), ub = std::uint32_t(b);
        std::uint32_t r = 0;
        if (ub == 0) r = ua;
        else if (ua == 0x8000'0000u && ub == 0xFFFF'FFFFu) r = 0;
        else r = static_cast<std::uint32_t>(static_cast<std::int32_t>(ua) % static_cast<std::int32_t>(ub));
        return detail::sext32(r);
    }
    inline u64 remuw(u64 a, u64 b) noexcept {
        const std::uint32_t ua = std::uint32_t(a), ub = std::uint32_t(b);
        return detail::sext32(ub == 0 ? ua : (ua % ub));
    }

    inline u64 andn(u64 a, u64 b) noexcept { return a & ~b; }
    inline u64 orn(u64 a, u64 b) noexcept { return a | ~b; }
    inline u64 xnor(u64 a, u64 b) noexcept { return ~(a ^ b); }
    inline u64 min_s(u64 a, u64 b) noexcept {
        return static_cast<std::int64_t>(a) < static_cast<std::int64_t>(b) ? a : b;
    }
    inline u64 min_u(u64 a, u64 b) noexcept { return a < b ? a : b; }
    inline u64 max_s(u64 a, u64 b) noexcept {
        return static_cast<std::int64_t>(a) < static_cast<std::int64_t>(b) ? b : a;
    }
    inline u64 max_u(u64 a, u64 b) noexcept { return a < b ? b : a; }
    inline u64 rol(u64 a, u64 b) noexcept { return std::rotl(a, static_cast<int>(b & 63)); }
    inline u64 ror(u64 a, u64 b) noexcept { return std::rotr(a, static_cast<int>(b & 63)); }

    inline u64 clz(u64 a, u64) noexcept { return static_cast<u64>(std::countl_zero(a)); }
    inline u64 ctz(u64 a, u64) noexcept { return static_cast<u64>(std::countr_zero(a)); }
    inline u64 cpop(u64 a, u64) noexcept { return static_cast<u64>(std::popcount(a)); }
    inline u64 sext_b(u64 a, u64) noexcept { return static_cast<u64>(static_cast<std::int64_t>(static_cast<std::int8_t>(a))); }
    inline u64 sext_h(u64 a, u64) noexcept { return static_cast<u64>(static_cast<std::int64_t>(static_cast<std::int16_t>(a))); }
    inline u64 zext_h(u64 a, u64) noexcept { return static_cast<u64>(static_cast<std::uint16_t>(a)); }
    inline u64 rev8(u64 a, u64) noexcept { return std::byteswap(a); }
    inline u64 orc_b(u64 a, u64) noexcept {
        u64 out = 0;
        for (unsigned sh = 0; sh < 64; sh += 8)
            if (((a >> sh) & 0xFFu) != 0)
                out |= u64{0xFF} << sh;
        return out;
    }

    using frontend::riscv::guest_op;

    /// 该 guest_op 对应的 C++ 纯 helper 函数地址（用于位置无关绝对间接调用）；非 helper 返回 0。
    inline std::uintptr_t address_of(guest_op op) noexcept {
        switch (op) {
        case guest_op::mul:     return reinterpret_cast<std::uintptr_t>(&mul);
        case guest_op::mulh:    return reinterpret_cast<std::uintptr_t>(&mulh);
        case guest_op::mulhsu:  return reinterpret_cast<std::uintptr_t>(&mulhsu);
        case guest_op::mulhu:   return reinterpret_cast<std::uintptr_t>(&mulhu);
        case guest_op::div:     return reinterpret_cast<std::uintptr_t>(&div_s);
        case guest_op::divu:    return reinterpret_cast<std::uintptr_t>(&div_u);
        case guest_op::rem:     return reinterpret_cast<std::uintptr_t>(&rem_s);
        case guest_op::remu:    return reinterpret_cast<std::uintptr_t>(&rem_u);
        case guest_op::mulw:    return reinterpret_cast<std::uintptr_t>(&mulw);
        case guest_op::divw:    return reinterpret_cast<std::uintptr_t>(&divw);
        case guest_op::divuw:   return reinterpret_cast<std::uintptr_t>(&divuw);
        case guest_op::remw:    return reinterpret_cast<std::uintptr_t>(&remw);
        case guest_op::remuw:   return reinterpret_cast<std::uintptr_t>(&remuw);
        case guest_op::andn:    return reinterpret_cast<std::uintptr_t>(&andn);
        case guest_op::orn:     return reinterpret_cast<std::uintptr_t>(&orn);
        case guest_op::xnor:    return reinterpret_cast<std::uintptr_t>(&xnor);
        case guest_op::min_s:   return reinterpret_cast<std::uintptr_t>(&min_s);
        case guest_op::min_u:   return reinterpret_cast<std::uintptr_t>(&min_u);
        case guest_op::max_s:   return reinterpret_cast<std::uintptr_t>(&max_s);
        case guest_op::max_u:   return reinterpret_cast<std::uintptr_t>(&max_u);
        case guest_op::rol:     return reinterpret_cast<std::uintptr_t>(&rol);
        case guest_op::ror:     return reinterpret_cast<std::uintptr_t>(&ror);
        case guest_op::rori:    return reinterpret_cast<std::uintptr_t>(&ror); // b 传 shamt，ror 相同语义
        case guest_op::clz:     return reinterpret_cast<std::uintptr_t>(&clz);
        case guest_op::ctz:     return reinterpret_cast<std::uintptr_t>(&ctz);
        case guest_op::cpop:    return reinterpret_cast<std::uintptr_t>(&cpop);
        case guest_op::sext_b:  return reinterpret_cast<std::uintptr_t>(&sext_b);
        case guest_op::sext_h:  return reinterpret_cast<std::uintptr_t>(&sext_h);
        case guest_op::zext_h:  return reinterpret_cast<std::uintptr_t>(&zext_h);
        case guest_op::rev8:    return reinterpret_cast<std::uintptr_t>(&rev8);
        case guest_op::orc_b:   return reinterpret_cast<std::uintptr_t>(&orc_b);
        default:                return 0;
        }
    }

} // namespace cvm2::jit::math_helpers
