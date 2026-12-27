#pragma once

/// 整数乘除。本扩展不带架构状态，所以寄存器组里没有它的槽。
/// 基础八条共用一套实现，位宽由寄存器组决定；64 位另加五条只算低半字的指令。

#include <cstdint>
#include <limits>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace m {

        /// 无符号乘积的高 XLEN 位。拆半字是算中间值，不是取编码字段；
        /// 不用 __int128，保证 -Wpedantic 下仍是标准 C++。
        template <class Regs>
        constexpr xreg_t<Regs> mul_hi_uu(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            if constexpr (xlen_of<Regs> == 32) {
                return static_cast<U>((static_cast<std::uint64_t>(a) *
                                       static_cast<std::uint64_t>(b)) >> 32);
            } else {
                constexpr U half = static_cast<U>(0xFFFF'FFFFULL);
                const U a0 = a & half;
                const U a1 = a >> 32;
                const U b0 = b & half;
                const U b1 = b >> 32;
                const U p00 = a0 * b0;
                const U p01 = a0 * b1;
                const U p10 = a1 * b0;
                const U p11 = a1 * b1;
                const U mid = (p00 >> 32) + (p01 & half) + (p10 & half);
                return static_cast<U>(p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32));
            }
        }

        /// 补码权重修正：负数操作数在高位多算了一份，扣回去即得有符号乘积高位
        template <class Regs>
        constexpr xreg_t<Regs> mul_hi_ss(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            U hi = mul_hi_uu<Regs>(a, b);
            constexpr unsigned sign_bit = static_cast<unsigned>(xlen_of<Regs> - 1);
            const U mask_a = static_cast<U>(U{0} - (a >> sign_bit));
            const U mask_b = static_cast<U>(U{0} - (b >> sign_bit));
            hi = static_cast<U>(hi - (b & mask_a));
            hi = static_cast<U>(hi - (a & mask_b));
            return hi;
        }

        /// rs1 有符号、rs2 无符号；只需扣 rs1 的那一份
        template <class Regs>
        constexpr xreg_t<Regs> mul_hi_su(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            U hi = mul_hi_uu<Regs>(a, b);
            constexpr unsigned sign_bit = static_cast<unsigned>(xlen_of<Regs> - 1);
            const U mask_a = static_cast<U>(U{0} - (a >> sign_bit));
            return static_cast<U>(hi - (b & mask_a));
        }

        /// 除零返回全 1；MIN / -1 是 C++ 的 UB，规范规定返回被除数
        template <class Regs>
        constexpr xreg_t<Regs> div_s(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            constexpr U ones = std::numeric_limits<U>::max();
            constexpr U min  = static_cast<U>(U{1} << (xlen_of<Regs> - 1));
            if (b == 0)
                return ones;
            if (a == min && b == ones)
                return a;
            return static_cast<U>(static_cast<sreg_t<Regs>>(a) / static_cast<sreg_t<Regs>>(b));
        }

        /// 除零返回被除数；MIN % -1 溢出返回 0
        template <class Regs>
        constexpr xreg_t<Regs> rem_s(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            constexpr U ones = std::numeric_limits<U>::max();
            constexpr U min  = static_cast<U>(U{1} << (xlen_of<Regs> - 1));
            if (b == 0)
                return a;
            if (a == min && b == ones)
                return U{0};
            return static_cast<U>(static_cast<sreg_t<Regs>>(a) % static_cast<sreg_t<Regs>>(b));
        }

        template <class Regs>
        constexpr xreg_t<Regs> div_u(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            return b == 0 ? std::numeric_limits<U>::max() : static_cast<U>(a / b);
        }

        template <class Regs>
        constexpr xreg_t<Regs> rem_u(xreg_t<Regs> a, xreg_t<Regs> b) noexcept {
            using U = xreg_t<Regs>;
            return b == 0 ? a : static_cast<U>(a % b);
        }

        // *W 只参与低 32 位运算，结果由 exec_rw 符号扩展回 XLEN

        constexpr std::uint32_t mul_w_op(std::uint32_t a, std::uint32_t b) noexcept {
            return a * b;
        }

        constexpr std::uint32_t div_w_op(std::uint32_t a, std::uint32_t b) noexcept {
            constexpr std::uint32_t ones = 0xFFFF'FFFFu;
            constexpr std::uint32_t min  = 0x8000'0000u;
            if (b == 0)
                return ones;
            if (a == min && b == ones)
                return a;
            return static_cast<std::uint32_t>(static_cast<std::int32_t>(a) /
                                              static_cast<std::int32_t>(b));
        }

        constexpr std::uint32_t rem_w_op(std::uint32_t a, std::uint32_t b) noexcept {
            constexpr std::uint32_t ones = 0xFFFF'FFFFu;
            constexpr std::uint32_t min  = 0x8000'0000u;
            if (b == 0)
                return a;
            if (a == min && b == ones)
                return 0u;
            return static_cast<std::uint32_t>(static_cast<std::int32_t>(a) %
                                              static_cast<std::int32_t>(b));
        }

        constexpr std::uint32_t divu_w_op(std::uint32_t a, std::uint32_t b) noexcept {
            return b == 0 ? 0xFFFF'FFFFu : a / b;
        }

        constexpr std::uint32_t remu_w_op(std::uint32_t a, std::uint32_t b) noexcept {
            return b == 0 ? a : a % b;
        }

        // ------------------------------------------------------------ 指令

        struct mul {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a * b);
                });
                            return nullptr;
            }
        };

        struct mulh {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return mul_hi_ss<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct mulhsu {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return mul_hi_su<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct mulhu {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return mul_hi_uu<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct div {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return div_s<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct divu {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return div_u<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct rem {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return rem_s<Regs>(a, b);
                });
                            return nullptr;
            }
        };

        struct remu {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return rem_u<Regs>(a, b);
                });
                            return nullptr;
            }
        };

    } // namespace m

    namespace rv64m {

        /// *W 与基础表共享同一套 R 型编码位置，只是 opcode 换到 0x3B

        struct mulw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, m::mul_w_op);
                            return nullptr;
            }
        };

        struct divw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, m::div_w_op);
                            return nullptr;
            }
        };

        struct divuw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, m::divu_w_op);
                            return nullptr;
            }
        };

        struct remw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, m::rem_w_op);
                            return nullptr;
            }
        };

        struct remuw {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, m::remu_w_op);
                            return nullptr;
            }
        };

    } // namespace rv64m

    // ------------------------------------------------------------ 指令表

    /// 八条基础指令：funct7 固定 0x01，与 I 的 0x00 / 0x20 不冲突
    inline constexpr auto m_set = merge(
        register_function<m::mul, inst_info{0x33, 0x0, 0x01}>(),
        register_function<m::mulh, inst_info{0x33, 0x1, 0x01}>(),
        register_function<m::mulhsu, inst_info{0x33, 0x2, 0x01}>(),
        register_function<m::mulhu, inst_info{0x33, 0x3, 0x01}>(),
        register_function<m::div, inst_info{0x33, 0x4, 0x01}>(),
        register_function<m::divu, inst_info{0x33, 0x5, 0x01}>(),
        register_function<m::rem, inst_info{0x33, 0x6, 0x01}>(),
        register_function<m::remu, inst_info{0x33, 0x7, 0x01}>());

    /// RV64M 独有的五条，独立成表以便按 XLEN 裁切
    inline constexpr auto rv64m_set = merge(
        register_function<rv64m::mulw, inst_info{0x3B, 0x0, 0x01}>(),
        register_function<rv64m::divw, inst_info{0x3B, 0x4, 0x01}>(),
        register_function<rv64m::divuw, inst_info{0x3B, 0x5, 0x01}>(),
        register_function<rv64m::remw, inst_info{0x3B, 0x6, 0x01}>(),
        register_function<rv64m::remuw, inst_info{0x3B, 0x7, 0x01}>());

    template <>
    struct inst_set_of<::cvm2::isa::m> {
        static constexpr auto value = m_set;
    };

    /// RV64 除基础八条外还要挂 *W；与 isa::c 一样按 Xlen 挑表
    template <>
    struct inst_set_for<::cvm2::isa::m, 64> {
        static constexpr auto value = concat(m_set, rv64m_set);
    };

} // namespace cvm2::detail::exec
