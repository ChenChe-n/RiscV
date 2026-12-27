#pragma once

/// 单精度浮点，以及双精度复用的全部实现模板。
/// 两种格式共用同一组浮点寄存器与控制状态字，单精度值按规定装箱存放，
/// 所以双精度那边只是换一个宽度参数，不引入新状态。
/// 编码按高位功能码分组，一组一个处理器，组内再按舍入模式与子操作分——
/// 舍入模式落在功能码字段里，逐条注册会让表里出现成倍的重复项。

#include <cstdint>
#include <type_traits>

#include "cvm2/core/port.hpp"

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/c.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/cpu/exec/modules/softfloat.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/fp.hpp"
#include "cvm2/cpu/reg/groups.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2::detail::exec {

    namespace f {

        // ------------------------------------------------ 两种格式的共用实现

        namespace fp {

            using regs_type = ::cvm2::detail::reg::freg64;

            /// fflags 位
            enum : std::uint32_t {
                nx = 1u << 0, ///< 不精确
                uf = 1u << 1, ///< 下溢
                of = 1u << 2, ///< 上溢
                dz = 1u << 3, ///< 除零
                nv = 1u << 4, ///< 无效运算
            };

            inline constexpr std::uint16_t nan16 = 0x7E00u;
            inline constexpr std::uint32_t nan32 = 0x7FC00000u;
            inline constexpr std::uint64_t nan64 = 0x7FF8000000000000ull;
            inline constexpr std::uint64_t box   = 0xFFFFFFFF00000000ull;

            template <class Regs>
            constexpr regs_type& regs_of(Regs& c) noexcept {
                return c.f;
            }
            template <class Regs>
            constexpr const regs_type& regs_of(const Regs& c) noexcept {
                return c.f;
            }

            // ------------------------------------------------------ 值存取

            /// 一种浮点格式的位布局；load / store 走 NaN-box，bits_of 只看低位
            template <int Bits>
            struct value;

            template <>
            struct value<16> {
                using type = std::uint16_t;
                static constexpr std::uint16_t sign_mask = 0x8000u;
                static constexpr std::uint16_t mag_mask = 0x7FFFu;
                static constexpr std::uint16_t exp_mask = 0x7C00u;
                static constexpr std::uint16_t mant_mask = 0x03FFu;
                static constexpr std::uint16_t quiet_bit = 0x0200u;
                static constexpr std::uint16_t canonical = nan16;

                static type load(const regs_type& r, std::uint8_t id) noexcept {
                    const std::uint64_t raw = r.ld(id);
                    if ((raw >> 16) != 0xFFFFFFFFFFFFull)
                        return canonical;
                    return static_cast<type>(raw);
                }
                static void store(regs_type& r, std::uint8_t id, type v) noexcept {
                    r.st(id, 0xFFFFFFFFFFFF0000ull | v);
                }
                static std::uint16_t bits_of(const regs_type& r, std::uint8_t id) noexcept {
                    return static_cast<std::uint16_t>(r.ld(id));
                }
                static void store_bits(regs_type& r, std::uint8_t id, std::uint16_t b) noexcept {
                    store(r, id, b);
                }
            };
            template <>
            struct value<32> {
                using type                                = std::uint32_t;
                static constexpr std::uint32_t sign_mask  = 0x80000000u;
                static constexpr std::uint32_t mag_mask   = 0x7FFFFFFFu;
                static constexpr std::uint32_t exp_mask   = 0x7F800000u;
                static constexpr std::uint32_t mant_mask  = 0x007FFFFFu;
                static constexpr std::uint32_t quiet_bit  = 0x00400000u;
                static constexpr std::uint32_t canonical  = nan32;

                static type load(const regs_type& r, std::uint8_t id) noexcept {
                    const std::uint64_t raw = r.ld(id);
                    // 高位不是全 1 说明没按单精度存过，按规范读作规范 NaN
                    if (static_cast<std::uint32_t>(raw >> 32) != 0xFFFFFFFFu)
                        return canonical;
                    return static_cast<std::uint32_t>(raw);
                }
                static void store(regs_type& r, std::uint8_t id, type v) noexcept {
                    r.st(id, box | v);
                }
                static std::uint32_t bits_of(const regs_type& r, std::uint8_t id) noexcept {
                    return static_cast<std::uint32_t>(r.ld(id));
                }
                static void store_bits(regs_type& r, std::uint8_t id, std::uint32_t b) noexcept {
                    r.st(id, box | b);
                }
            };

            template <>
            struct value<64> {
                using type                                = std::uint64_t;
                static constexpr std::uint64_t sign_mask  = 0x8000000000000000ull;
                static constexpr std::uint64_t mag_mask   = 0x7FFFFFFFFFFFFFFFull;
                static constexpr std::uint64_t exp_mask   = 0x7FF0000000000000ull;
                static constexpr std::uint64_t mant_mask  = 0x000FFFFFFFFFFFFFull;
                static constexpr std::uint64_t quiet_bit  = 0x0008000000000000ull;
                static constexpr std::uint64_t canonical  = nan64;

                static type load(const regs_type& r, std::uint8_t id) noexcept {
                    return r.ld(id);
                }
                static void store(regs_type& r, std::uint8_t id, type v) noexcept {
                    r.st(id, v);
                }
                static std::uint64_t bits_of(const regs_type& r, std::uint8_t id) noexcept {
                    return r.ld(id);
                }
                static void store_bits(regs_type& r, std::uint8_t id, std::uint64_t b) noexcept {
                    r.st(id, b);
                }
            };

            template <int Bits>
            using float_t = typename value<Bits>::type;

            template <int Bits>
            bool is_nan(float_t<Bits> v) noexcept {
                using V = value<Bits>;
                return (v & V::exp_mask) == V::exp_mask && (v & V::mant_mask) != 0;
            }

            template <int Bits>
            bool is_snan(float_t<Bits> v) noexcept {
                using V = value<Bits>;
                return is_nan<Bits>(v) && (v & V::quiet_bit) == 0;
            }

            inline std::uint32_t round_mode(std::uint32_t raw, const regs_type& r) noexcept {
                const std::uint32_t rm = funct3_of(raw);
                return rm == 7u ? ((r.fcsr >> 5) & 7u) : rm;
            }

            inline constexpr bool valid_round_mode(std::uint32_t rm) noexcept {
                return rm <= 4u;
            }

            inline constexpr std::uint32_t rm_rmm = 4;

            template <int Bits, class I>
            std::uint32_t from_integer(I v, std::uint32_t rm, float_t<Bits>& out) {
                return softfp::with_round(rm, [&] {
                    out = softfp::api<Bits>::template from_int<I>(v);
                });
            }

            template <class I, int Bits>
            I cast_to(float_t<Bits> v, std::uint32_t rm, std::uint32_t& fl) {
                I out{};
                fl |= softfp::with_round(rm, [&] {
                    out = softfp::api<Bits>::template to_int<I>(v, rm);
                });
                return out;
            }

            // ------------------------------------------------------ processors

            /// 二元算术；funct3 是 rm
            enum class arith { add, sub, mul, div };

            template <int Bits, arith A>
            struct binop {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type& r = regs_of(c);
                    const float_t<Bits> a = V::load(r, d.rs1);
                    const float_t<Bits> b = V::load(r, d.rs2);
                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    float_t<Bits> out{};
                    const std::uint32_t fl = softfp::with_round(rm, [&] {
                        if constexpr (A == arith::add)
                            out = softfp::api<Bits>::add(a, b);
                        else if constexpr (A == arith::sub)
                            out = softfp::api<Bits>::sub(a, b);
                        else if constexpr (A == arith::mul)
                            out = softfp::api<Bits>::mul(a, b);
                        else
                            out = softfp::api<Bits>::div(a, b);
                    });
                    r.fcsr |= fl;
                    V::store(r, d.rd, out);
                    c.pc += 4;
                    return nullptr;
                }
            };

            template <int Bits>
            struct sqrt_op {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    if (d.rs2 != 0)
                        return make_trap(illegal_instruction{raw});

                    regs_type& r = regs_of(c);
                    const float_t<Bits> a = V::load(r, d.rs1);
                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    float_t<Bits> out{};
                    const std::uint32_t fl = softfp::with_round(rm, [&] {
                        out = softfp::api<Bits>::sqrt(a);
                    });
                    r.fcsr |= fl;
                    V::store(r, d.rd, out);
                    c.pc += 4;
                    return nullptr;
                }
            };

            inline constexpr cvm2::detail::bits::bit_span rs3_span = {27, 32};

            template <int Bits, int Kind>
            struct fused {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V = value<Bits>;
                    using U = std::remove_cv_t<decltype(V::canonical)>;
                    const auto rd = static_cast<std::uint8_t>(field_of<enc::bits::rd>(raw));
                    const auto rs1 = static_cast<std::uint8_t>(field_of<enc::bits::rs1>(raw));
                    const auto rs2 = static_cast<std::uint8_t>(field_of<enc::bits::rs2>(raw));
                    const auto rs3 = static_cast<std::uint8_t>(field_of<rs3_span>(raw));
                    regs_type& r = regs_of(c);
                    U a = V::load(r, rs1);
                    const U b = V::load(r, rs2);
                    U cc = V::load(r, rs3);
                    if constexpr (Kind == 1 || Kind == 3)
                        cc ^= V::sign_mask;
                    if constexpr (Kind == 2 || Kind == 3)
                        a ^= V::sign_mask;
                    U out{};
                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    const std::uint32_t fl = softfp::with_round(rm, [&] {
                        out = softfp::api<Bits>::mul_add(a, b, cc);
                    });
                    r.fcsr |= fl;
                    V::store(r, rd, out);
                    c.pc += 4;
                    return nullptr;
                }
            };

            /// FSGNJ / FSGNJN / FSGNJX: raw sign-bit operations.
            template <int Bits>
            struct sign_op {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t   m = funct3_of(raw);
                    if (m > 2)
                        return make_trap(illegal_instruction{raw});

                    regs_type& r = regs_of(c);
                    using U      = decltype(V::bits_of(r, d.rs1));
                    // 两个操作数都要走 load 吃单精度的 NaN-box 检查：
                    // 高位非全 1 时读作规范 NaN，连符号位也取规范 NaN 的
                    const U     a = V::load(r, d.rs1);
                    const U     b = V::load(r, d.rs2);
                    auto        s = static_cast<U>(0);
                    if (m == 0)
                        s = static_cast<U>(b & V::sign_mask);
                    else if (m == 1)
                        s = static_cast<U>(~b & V::sign_mask);
                    else
                        s = static_cast<U>((a ^ b) & V::sign_mask);
                    V::store_bits(r, d.rd, static_cast<U>((a & V::mag_mask) | s));
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FMIN / FMAX：NaN 时取另一个操作数，±0 按规范取向
            template <int Bits>
            struct min_max {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t m = funct3_of(raw);
                    if (m > 1)
                        return make_trap(illegal_instruction{raw});
                    regs_type& r = regs_of(c);
                    const auto a = V::load(r, d.rs1);
                    const auto b = V::load(r, d.rs2);
                    const bool max = m == 1;
                    std::uint32_t fl = 0;
                    const bool a_nan = is_nan<Bits>(a);
                    const bool b_nan = is_nan<Bits>(b);
                    if (is_snan<Bits>(a) || is_snan<Bits>(b))
                        fl |= nv;
                    std::remove_cv_t<decltype(a)> out{};
                    if (a_nan && b_nan)
                        out = V::canonical;
                    else if (a_nan)
                        out = b;
                    else if (b_nan)
                        out = a;
                    else if (a == b || ((a & V::mag_mask) == 0 && (b & V::mag_mask) == 0))
                        out = (max != ((a & V::sign_mask) != 0)) ? a : b;
                    else {
                        const bool a_less = softfp::api<Bits>::lt(a, b);
                        out = (max != a_less) ? a : b;
                    }
                    r.fcsr |= fl;
                    V::store(r, d.rd, out);
                    c.pc += 4;
                    return nullptr;
                }
            };

            template <int Bits>
            struct compare {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t m = funct3_of(raw);
                    if (m > 2)
                        return make_trap(illegal_instruction{raw});
                    regs_type& r = regs_of(c);
                    const auto a = V::load(r, d.rs1);
                    const auto b = V::load(r, d.rs2);
                    bool res = false;
                    std::uint32_t fl = 0;
                    if (is_nan<Bits>(a) || is_nan<Bits>(b)) {
                        if (m != 2 || is_snan<Bits>(a) || is_snan<Bits>(b))
                            fl |= nv;
                    } else if (m == 2) {
                        res = softfp::api<Bits>::eq(a, b);
                    } else if (m == 1) {
                        res = softfp::api<Bits>::lt(a, b);
                    } else {
                        res = softfp::api<Bits>::le(a, b);
                    }
                    r.fcsr |= fl;
                    c.x.st(d.rd, static_cast<xreg_t<Regs>>(res ? 1 : 0));
                    c.pc += 4;
                    return nullptr;
                }
            };

            /// FCLASS: ten classes, one bit per class.
            template <int Bits>
            struct classify {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    if (d.rs2 != 0)
                        return make_trap(illegal_instruction{raw});
                    regs_type&            r = regs_of(c);

                    // Computational S-format instructions consume an invalid NaN box
                    // as the canonical quiet NaN; use load() so FCLASS observes that rule.
                    const auto b     = V::load(r, d.rs1);
                    const auto exp   = static_cast<decltype(b)>(b & V::exp_mask);
                    const auto mant  = static_cast<decltype(b)>(b & V::mant_mask);
                    const bool sign  = (b & V::sign_mask) != 0;

                    std::uint32_t out;
                    if (exp == V::exp_mask) {
                        if (mant == 0)
                            out = sign ? 1u << 0 : 1u << 7; // ∓inf
                        else if ((mant & V::quiet_bit) != 0)
                            out = 1u << 9; // qNaN
                        else
                            out = 1u << 8; // sNaN
                    } else if (exp == 0) {
                        if (mant == 0)
                            out = sign ? 1u << 3 : 1u << 4; // ∓0
                        else
                            out = sign ? 1u << 2 : 1u << 5; // 次正规
                    } else {
                        out = sign ? 1u << 1 : 1u << 6; // 正规
                    }

                    c.x.st(d.rd, static_cast<xreg_t<Regs>>(out));
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FCVT 到整数：rs2 选 W / WU / L / LU
            template <int Bits>
            struct to_int {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

                    const float_t<Bits> v = V::load(r, d.rs1);
                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    std::uint32_t       fl = 0;
                    xreg_t<Regs>        out{};

                    switch (d.rs2) {
                    case 0: out = static_cast<xreg_t<Regs>>(cast_to<std::int32_t, Bits>(v, rm, fl)); break;
                    case 1: {
                        // WU 的 32 位结果在 RV64 里同样要符号扩展到 XLEN
                        const std::uint32_t u = cast_to<std::uint32_t, Bits>(v, rm, fl);
                        out                   = sext_to<Regs>(u);
                        break;
                    }
                    case 2:
                        if constexpr (xlen_of<Regs> > 32)
                            out = static_cast<xreg_t<Regs>>(cast_to<std::int64_t, Bits>(v, rm, fl));
                        else
                            return make_trap(illegal_instruction{raw});
                        break;
                    case 3:
                        if constexpr (xlen_of<Regs> > 32)
                            out = static_cast<xreg_t<Regs>>(cast_to<std::uint64_t, Bits>(v, rm, fl));
                        else
                            return make_trap(illegal_instruction{raw});
                        break;
                    default: return make_trap(illegal_instruction{raw});
                    }

                    r.fcsr |= fl;
                    c.x.st(d.rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FCVT 从整数：rs2 选 W / WU / L / LU
            template <int Bits>
            struct from_int {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

                    const xreg_t<Regs> src = c.x.ld(d.rs1);
                    float_t<Bits>      out{};

                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    std::uint32_t       fl = 0;
                    switch (d.rs2) {
                    case 0: fl = from_integer<Bits>(static_cast<std::int32_t>(src), rm, out); break;
                    case 1: fl = from_integer<Bits>(static_cast<std::uint32_t>(src), rm, out); break;
                    case 2:
                        if constexpr (xlen_of<Regs> > 32)
                            fl = from_integer<Bits>(static_cast<std::int64_t>(src), rm, out);
                        else
                            return make_trap(illegal_instruction{raw});
                        break;
                    case 3:
                        if constexpr (xlen_of<Regs> > 32)
                            fl = from_integer<Bits>(static_cast<std::uint64_t>(src), rm, out);
                        else
                            return make_trap(illegal_instruction{raw});
                        break;
                    default: return make_trap(illegal_instruction{raw});
                    }

                    r.fcsr |= fl;
                    V::store(r, d.rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// 格式转换：From → To，按 frm 舍入。rs2 必须指向源格式
            template <int From, int To>
            struct convert {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using VFrom = value<From>;
                    using VTo = value<To>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    constexpr std::uint32_t source_format = From == 16 ? 2u : (From == 32 ? 0u : 1u);
                    if (d.rs2 != source_format)
                        return make_trap(illegal_instruction{raw});
                    regs_type& r = regs_of(c);
                    const float_t<From> a = VFrom::load(r, d.rs1);
                    float_t<To> out{};
                    const std::uint32_t rm = round_mode(raw, r);
                    if (!valid_round_mode(rm))
                        return make_trap(illegal_instruction{raw});
                    const std::uint32_t fl = softfp::with_round(rm, [&] {
                        out = softfp::convert<From, To>(a);
                    });
                    r.fcsr |= fl;
                    VTo::store(r, d.rd, out);
                    c.pc += 4;
                    return nullptr;
                }
            };

            /// FMV transfers raw bits between integer and floating-point registers.
            template <int Bits, bool ToInt>
            struct move {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);
                    if (d.rs2 != 0)
                        return make_trap(illegal_instruction{raw});

                    if constexpr (ToInt) {
                        if constexpr (Bits == 32) {
                            c.x.st(d.rd, sext_to<Regs>(V::bits_of(r, d.rs1)));
                        } else {
                            // FMV.X.D 只在 RV64 存在：RV32 没有 64 位整数寄存器
                            if constexpr (xlen_of<Regs> <= 32)
                                return make_trap(illegal_instruction{raw});
                            else
                                c.x.st(d.rd, static_cast<xreg_t<Regs>>(V::bits_of(r, d.rs1)));
                        }
                    } else {
                        if constexpr (Bits == 32) {
                            V::store_bits(r, d.rd, static_cast<std::uint32_t>(c.x.ld(d.rs1)));
                        } else {
                            if constexpr (xlen_of<Regs> <= 32)
                                return make_trap(illegal_instruction{raw});
                            else
                                V::store_bits(r, d.rd, static_cast<std::uint64_t>(c.x.ld(d.rs1)));
                        }
                    }
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// C.FLW / C.FSW / C.FLD / C.FSD 与四种 SP 形式。
            /// Q0=true 用 3 位寄存器字段（f8–f15），否则用 5 位字段与 sp 基址。
            template <int Bits, bool Store, bool Q0>
            struct compressed_memory {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                    using U = std::conditional_t<Bits == 16, std::uint16_t, std::conditional_t<Bits == 32, std::uint32_t, std::uint64_t>>;
                    regs_type& r = regs_of(c);

                    std::uint8_t base = 2;
                    if constexpr (Q0)
                        base = creg_of(field_of<cbits::rd3>(raw));
                    std::uint8_t fr = 0;
                    if constexpr (Q0)
                        fr = creg_of(field_of<cbits::rs2_3>(raw));
                    else if constexpr (Store)
                        fr = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                    else
                        fr = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));

                    std::uint32_t imm = 0;
                    if constexpr (Q0 && Bits == 32)
                        imm = cimm_of<5, cimm::flw_fsw>(raw) << 2;
                    else if constexpr (Q0)
                        imm = cimm_of<2, cimm::fld_fsd>(raw) << 3;
                    else if constexpr (Bits == 32 && Store)
                        imm = cimm_of<2, cimm::fswsp>(raw) << 2;
                    else if constexpr (Bits == 32)
                        imm = cimm_of<3, cimm::flwsp>(raw) << 2;
                    else if constexpr (Store)
                        imm = cimm_of<2, cimm::fsdsp>(raw) << 3;
                    else
                        imm = cimm_of<3, cimm::ldsp>(raw) << 3;

                    const std::uint64_t addr = address_of(c, base, static_cast<std::int32_t>(imm));
                    if constexpr (Store) {
                        if (auto e = store_mem(mem, io, addr, static_cast<U>(r.ld(fr)))) [[unlikely]]
                            return e;
                    } else {
                        load_result<U> m = mem.template load<U>(addr);
                        if (m.err) [[unlikely]]
                            return std::move(m.err);
                        // FLW 读进来的单精度值同样要装箱
                        if constexpr (Bits == 32)
                            r.st(fr, box | m.value);
                        else
                            r.st(fr, m.value);
                    }
                    c.pc += 2;
                    return nullptr;
                }
            };

            /// FLW / FSW / FLD / FSD：宽度由 Bits 决定
            template <int Bits, bool Store>
            struct memory {
                template <class Regs, class Mem, class Io>
                static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                    using U = std::conditional_t<Bits == 16, std::uint16_t, std::conditional_t<Bits == 32, std::uint32_t, std::uint64_t>>;
                    regs_type& r = regs_of(c);

                    if constexpr (Store) {
                        const enc::S::decoded s = enc::S::decode(raw);
                        if (auto e = store_mem(mem, io, address_of(c, s.rs1, s.imm),
                                               static_cast<U>(r.ld(s.rs2)))) [[unlikely]]
                            return e;
                    } else {
                        const enc::I::decoded d = enc::I::decode(raw);
                        load_result<U>  m = mem.template load<U>(address_of(c, d.rs1, d.imm));
                        if (m.err) [[unlikely]]
                            return std::move(m.err);
                        if constexpr (Bits == 16)
                            value<16>::store(r, d.rd, m.value);
                        else if constexpr (Bits == 32)
                            r.st(d.rd, box | m.value); // FLW 也要 box
                        else
                            r.st(d.rd, m.value);
                    }
                    c.pc += 4;
                    return nullptr;
                }
            };

        } // namespace fp

        // -------------------------------------------------------- F 指令

        using flw = fp::memory<32, false>;
        using fsw = fp::memory<32, true>;

        using fmadd_s  = fp::fused<32, 0>;
        using fmsub_s  = fp::fused<32, 1>;
        using fnmsub_s = fp::fused<32, 2>;
        using fnmadd_s = fp::fused<32, 3>;

        using fadd_s = fp::binop<32, fp::arith::add>;
        using fsub_s = fp::binop<32, fp::arith::sub>;
        using fmul_s = fp::binop<32, fp::arith::mul>;
        using fdiv_s = fp::binop<32, fp::arith::div>;

        using fsqrt_s  = fp::sqrt_op<32>;
        using fsgnj_s  = fp::sign_op<32>;
        using fmin_s   = fp::min_max<32>;
        using fcmp_s   = fp::compare<32>;
        using fclass_s = fp::classify<32>;
        using fcvt_to_int_s   = fp::to_int<32>;
        using fcvt_from_int_s = fp::from_int<32>;
        using fmv_x_w         = fp::move<32, true>;
        using fmv_w_x         = fp::move<32, false>;

    } // namespace f

    // ------------------------------------------------------------ 指令表

    /// F：funct3 是 rm 字段，故算术/转换类一律 funct3 = any，组内再校验。
    /// 融合乘加的 funct7 高位是 rs3，只有 fmt[1:0] 属于指令本身（掩码 0x03）
    inline constexpr auto f_set = with_fp_state_guard(merge(
        register_function<f::flw, inst_info{0x07, 0x2, any}>(),
        register_function<f::fsw, inst_info{0x27, 0x2, any}>(),

        register_function<f::fmadd_s, inst_info{0x43, any, 0x00, 0x03}>(),
        register_function<f::fmsub_s, inst_info{0x47, any, 0x00, 0x03}>(),
        register_function<f::fnmsub_s, inst_info{0x4B, any, 0x00, 0x03}>(),
        register_function<f::fnmadd_s, inst_info{0x4F, any, 0x00, 0x03}>(),

        register_function<f::fadd_s, inst_info{0x53, any, 0x00}>(),
        register_function<f::fsub_s, inst_info{0x53, any, 0x04}>(),
        register_function<f::fmul_s, inst_info{0x53, any, 0x08}>(),
        register_function<f::fdiv_s, inst_info{0x53, any, 0x0C}>(),
        register_function<f::fsqrt_s, inst_info{0x53, any, 0x2C}>(),
        register_function<f::fsgnj_s, inst_info{0x53, any, 0x10}>(),
        register_function<f::fmin_s, inst_info{0x53, 0x0, 0x14}>(),
        register_function<f::fmin_s, inst_info{0x53, 0x1, 0x14}>(),
        register_function<f::fcmp_s, inst_info{0x53, 0x0, 0x50}>(),
        register_function<f::fcmp_s, inst_info{0x53, 0x1, 0x50}>(),
        register_function<f::fcmp_s, inst_info{0x53, 0x2, 0x50}>(),
        register_function<f::fclass_s, inst_info{0x53, 0x1, 0x70}>(),
        register_function<f::fmv_x_w, inst_info{0x53, 0x0, 0x70}>(),
        register_function<f::fmv_w_x, inst_info{0x53, 0x0, 0x78}>(),
        register_function<f::fcvt_to_int_s, inst_info{0x53, any, 0x60}>(),
        register_function<f::fcvt_from_int_s, inst_info{0x53, any, 0x68}>()));

    template <>
    struct inst_set_of<::cvm2::isa::f> {
        static constexpr auto value = f_set;
    };

    // ------------------------------------------------------ F 的压缩访存

    namespace f_c {

        using flw   = f::fp::compressed_memory<32, false, true>;
        using fsw   = f::fp::compressed_memory<32, true, true>;
        using flwsp = f::fp::compressed_memory<32, false, false>;
        using fswsp = f::fp::compressed_memory<32, true, false>;

    } // namespace f_c

    /// Q0 funct3=3/7 与 Q2 funct3=3/7 在 RV32 是浮点压缩访存；
    /// RV64 的这四个格子是 C.LD / C.SD / C.LDSP / C.SDSP，故 RV64 不贡献 F 压缩指令
    inline constexpr auto f_c_set = with_fp_state_guard(merge(
        register_function<f_c::flw, inst_info{0x00, 0x3, any}>(),
        register_function<f_c::fsw, inst_info{0x00, 0x7, any}>(),
        register_function<f_c::flwsp, inst_info{0x02, 0x3, any}>(),
        register_function<f_c::fswsp, inst_info{0x02, 0x7, any}>()));

    template <>
    struct compressed_f_set<32> {
        static constexpr auto value = f_c_set;
    };
    template <>
    struct compressed_f_set<64> {
        static constexpr auto value = bundle<>{};
    };

} // namespace cvm2::detail::exec
