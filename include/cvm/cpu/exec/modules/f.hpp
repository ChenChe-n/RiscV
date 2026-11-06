#pragma once

/// 单精度浮点，以及双精度复用的全部实现模板。
/// 两种格式共用同一组浮点寄存器与控制状态字，单精度值按规定装箱存放，
/// 所以双精度那边只是换一个宽度参数，不引入新状态。
/// 编码按高位功能码分组，一组一个处理器，组内再按舍入模式与子操作分——
/// 舍入模式落在功能码字段里，逐条注册会让表里出现成倍的重复项。

#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "cvm/port.hpp"

// x86 上直接读写 MXCSR：标准库的清标志接口要走 x87 的保存与恢复，
// 单次开销比整条解释器单步还大。能不能用由平台层判定，这里只取结果——
// 三家编译器揭示 x86-64 的方式不一样，判据不能散在模块里
#if defined(CVM_FP_MXCSR)
#    include <xmmintrin.h>
#endif

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/exec/modules/c.hpp"
#include "cvm/cpu/exec/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/fp.hpp"
#include "cvm/cpu/reg/groups.hpp"
#include "cvm/trap.hpp"

namespace cvm::detail::exec {

    namespace f {

        // ------------------------------------------------ 两种格式的共用实现

        namespace fp {

            using regs_type = ::cvm::detail::reg::freg64;

            /// fflags 位
            enum : std::uint32_t {
                nx = 1u << 0, ///< 不精确
                uf = 1u << 1, ///< 下溢
                of = 1u << 2, ///< 上溢
                dz = 1u << 3, ///< 除零
                nv = 1u << 4, ///< 无效运算
            };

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
            struct value<32> {
                using type                                = float;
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
                        return std::bit_cast<type>(canonical);
                    return std::bit_cast<type>(static_cast<std::uint32_t>(raw));
                }
                static void store(regs_type& r, std::uint8_t id, type v) noexcept {
                    r.st(id, box | std::bit_cast<std::uint32_t>(v));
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
                using type                                = double;
                static constexpr std::uint64_t sign_mask  = 0x8000000000000000ull;
                static constexpr std::uint64_t mag_mask   = 0x7FFFFFFFFFFFFFFFull;
                static constexpr std::uint64_t exp_mask   = 0x7FF0000000000000ull;
                static constexpr std::uint64_t mant_mask  = 0x000FFFFFFFFFFFFFull;
                static constexpr std::uint64_t quiet_bit  = 0x0008000000000000ull;
                static constexpr std::uint64_t canonical  = nan64;

                static type load(const regs_type& r, std::uint8_t id) noexcept {
                    return std::bit_cast<type>(r.ld(id));
                }
                static void store(regs_type& r, std::uint8_t id, type v) noexcept {
                    r.st(id, std::bit_cast<std::uint64_t>(v));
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

            /// 信号 NaN：阶码全 1、尾数非零、quiet 位为 0
            template <int Bits>
            bool is_snan(float_t<Bits> v) noexcept {
                using V              = value<Bits>;
                const auto b         = std::bit_cast<decltype(V::canonical)>(v);
                return (b & V::exp_mask) == V::exp_mask && (b & V::mant_mask) != 0 &&
                       (b & V::quiet_bit) == 0;
            }

            template <int Bits>
            float_t<Bits> canonical_nan() noexcept {
                return std::bit_cast<float_t<Bits>>(value<Bits>::canonical);
            }

            /// 把结果里的 NaN 收敛到规范 NaN。
            /// 无 NaN 输入时（0/0、inf−inf、负数开方）规范只认规范 NaN，而宿主管线
            /// 给的是带符号位的 QNaN（0xFFC0_0000），必须换掉；有信号 NaN 输入时
            /// 同样换成规范 NaN，安静 NaN 输入则放行宿主的载荷传播。
            template <int Bits, class... In>
            void fix_nan(float_t<Bits>& out, In... in) noexcept {
                if (!std::isnan(out))
                    return;
                const bool snan = ((std::isnan(in) && is_snan<Bits>(in)) || ...);
                const bool qnan = ((std::isnan(in) && !is_snan<Bits>(in)) || ...);
                if (!qnan || snan)
                    out = canonical_nan<Bits>();
            }

            /// RMM 的平局修正：p 是 RNE 结果，e 是精确残差（精确值 − p）。
            /// 只有 |e| 恰为半个 ulp 时 RNE 与 RMM 才不同：中点两侧的候选值里
            /// 取绝对值大的那个，而 RNE 取的是尾数为偶的那个——两者可能同一个。
            /// 子正规区间的半个 ulp 不可表示（残差本身下溢成 0），那一段仍按 RNE。
            template <int Bits>
            float_t<Bits> rmm_tie(float_t<Bits> p, float_t<Bits> e) noexcept {
                if (e == 0 || !std::isfinite(p))
                    return p;
                const auto inf = std::numeric_limits<float_t<Bits>>::infinity();
                const float_t<Bits> other = std::nextafter(p, e > 0 ? inf : -inf);
                // 中点判据看残差那一侧的 ulp：|e| == ulp / 2
                if (e * 2 != other - p)
                    return p;
                return std::fabs(other) > std::fabs(p) ? other : p;
            }

            // ------------------------------------------------------ 舍入

            /// 指令的 rm 字段落在 funct3；7 表示改用 fcsr.frm
            inline std::uint32_t round_mode(std::uint32_t raw, const regs_type& r) noexcept {
                const std::uint32_t rm = funct3_of(raw);
                return rm == 7u ? ((r.fcsr >> 5) & 7u) : rm;
            }

            /// 舍入到最近、平局远离零。宿主没有这个模式，先按 RNE 求值再单独修平局
            inline constexpr std::uint32_t rm_rmm = 4;

            inline int host_round(std::uint32_t rm) noexcept {
                switch (rm) {
                case 1: return FE_TOWARDZERO;
                case 2: return FE_DOWNWARD;
                case 3: return FE_UPWARD;
                default: return FE_TONEAREST; // RNE / RMM（平局另修）/ 保留值
                }
            }

            /// 整数到目标格式，只舍入一次。不能拿 long double 当中间量：它的
            /// 有效位宽度随平台而定，Windows 上就等同双精度的 53 位，64 位整数
            /// 落进去先丢一次低位，再转目标格式就是两次舍入，RMM 的平局也判不
            /// 出来。这里全程在整数域算，只有最后按 2 的幂缩放交给宿主——那一步
            /// 是精确的，不引入第二次舍入。
            template <int Bits, class I>
            std::uint32_t from_integer(I v, std::uint32_t rm, float_t<Bits>& out) noexcept {
                using F            = float_t<Bits>;
                constexpr int need = std::numeric_limits<F>::digits;

                bool          neg = false;
                std::uint64_t mag = 0;
                if constexpr (std::is_signed_v<I>) {
                    neg = v < I{0};
                    mag = neg ? ~static_cast<std::uint64_t>(v) + 1u : static_cast<std::uint64_t>(v);
                } else {
                    mag = static_cast<std::uint64_t>(v);
                }
                if (mag == 0) {
                    out = F{0};
                    return 0;
                }

                const unsigned width = std::bit_width(mag);
                if (width <= static_cast<unsigned>(need)) {
                    out = static_cast<F>(v); // 有效位装得下，这一步宿主也是精确的
                    return 0;
                }

                // 目标格式只留 need 位，其余按舍入模式决定进位与否
                const unsigned      shift = width - static_cast<unsigned>(need);
                const std::uint64_t q     = mag >> shift;
                const std::uint64_t rem   = mag & ((std::uint64_t{1} << shift) - 1u);
                const std::uint64_t half  = std::uint64_t{1} << (shift - 1);

                bool up = false;
                switch (rm) {
                case 1: break;                       // RTZ：截断
                case 2: up = neg && rem != 0; break; // RDN：向负无穷
                case 3: up = !neg && rem != 0; break;// RUP：向正无穷
                case rm_rmm: up = rem >= half; break; // RMM：平局远离零
                default: up = rem > half || (rem == half && (q & 1u) != 0); break;
                }

                std::uint64_t m = q;
                unsigned      s = shift;
                if (up) {
                    ++m;
                    if ((m >> need) != 0) { // 进位撞出 need 位：退一格重算指数
                        m >>= 1;
                        ++s;
                    }
                }

                out = std::ldexp(static_cast<F>(m), static_cast<int>(s));
                if (neg)
                    out = -out;
                return rem != 0 ? static_cast<std::uint32_t>(nx) : 0u;
            }

#if defined(CVM_FP_MXCSR)
            /// MXCSR：bit0 IE、bit1 DE、bit2 ZE、bit3 OE、bit4 UE、bit5 PE，bit13-14 是舍入方式
            inline constexpr unsigned mxcsr_flags = 0x3Fu;
            inline constexpr unsigned mxcsr_round = 0x6000u;

            /// rm → MXCSR 的 RC 字段。RMM 与保留值都按 RNE 求值（平局另修）
            inline unsigned mxcsr_rc(std::uint32_t rm) noexcept {
                switch (rm) {
                case 1: return 3u;    // RTZ
                case 2: return 1u;    // RDN
                case 3: return 2u;    // RUP
                default: return 0u;   // RNE / RMM
                }
            }

            /// MXCSR 标志 → fflags。DE（非正规操作数）在 RISC-V 里没有对应位，丢掉
            inline std::uint32_t flags_of(unsigned mx) noexcept {
                return ((mx & 0x01u) ? nv : 0u) | ((mx & 0x04u) ? dz : 0u) |
                       ((mx & 0x08u) ? of : 0u) | ((mx & 0x10u) ? uf : 0u) |
                       ((mx & 0x20u) ? nx : 0u);
            }
#endif

            /// 舍入模式是宿主线程级状态：收尾交给 RAII，处理器中途返回时也要还原。
            /// saved 必须取真实值——rm=RNE 时若宿主还停在 RUP，不显式设回 RNE 就会串味。
            struct round_guard {
                int want;
                int saved;
                explicit round_guard(int w) : want(w), saved(std::fegetround()) {
                    if (want != saved)
                        std::fesetround(want);
                }
                ~round_guard() {
                    if (want != saved)
                        std::fesetround(saved);
                }
                round_guard(const round_guard&) = delete;
            };

#if defined(CVM_FP_MXCSR)
            struct mxcsr_guard {
                unsigned saved;
                unsigned want;
                explicit mxcsr_guard(std::uint32_t rm)
                    : saved(_mm_getcsr()),
                      want((saved & ~(mxcsr_flags | mxcsr_round)) | (mxcsr_rc(rm) << 13)) {
                    if (want != saved)
                        _mm_setcsr(want);
                }
                ~mxcsr_guard() {
                    if (want != saved)
                        _mm_setcsr(saved);
                }
                mxcsr_guard(const mxcsr_guard&) = delete;
            };
#endif

            /// 走 fenv 的版本：非 x86 平台的主路径，以及 x87 参与运算的场合都用它
            template <class Fn>
            std::uint32_t with_round_fenv(std::uint32_t rm, Fn fn) {
                const round_guard guard(host_round(rm));
                std::feclearexcept(FE_ALL_EXCEPT);
                fn();
                const int e = std::fetestexcept(FE_ALL_EXCEPT);

                std::uint32_t out = 0;
                if (e & FE_INEXACT) out |= nx;
                if (e & FE_UNDERFLOW) out |= uf;
                if (e & FE_OVERFLOW) out |= of;
                if (e & FE_DIVBYZERO) out |= dz;
                if (e & FE_INVALID) out |= nv;
                return out;
            }

            /// 在指定舍入模式下求值，返回本次产生的 fflags。
            /// x86 走 MXCSR 直取：标志位已干净且舍入方式不变时连写都不用，只两次读；
            /// 需要改动时只动 6 个标志位与 RC，掩码位、DAZ/FTZ 一律保持宿主原样。
            /// 浮点环境是宿主线程级状态，所以每条指令都完整保存与恢复；
            /// 这样同一线程里跑多台机器、或多线程各跑一台都安全。
            template <class Fn>
            std::uint32_t with_round(std::uint32_t rm, Fn fn) {
#if defined(CVM_FP_MXCSR)
                const mxcsr_guard guard(rm);
                fn();
                return flags_of(_mm_getcsr());
#else
                return with_round_fenv(rm, fn);
#endif
            }

            /// RMM 是 ties-away-from-zero，宿主没有对应模式，靠 std::round 单独实现
            template <class T>
            T round_to_int(T v, std::uint32_t rm) noexcept {
                switch (rm) {
                case 1: return std::trunc(v);
                case 2: return std::floor(v);
                case 3: return std::ceil(v);
                case 4: return std::round(v);
                default: break;
                }
                // RNE：floor 后看半个单位的取舍，平局取偶
                const T lo   = std::floor(v);
                const T diff = v - lo;
                if (diff > T(0.5))
                    return lo + T(1);
                if (diff < T(0.5))
                    return lo;
                if (diff == T(0.5))
                    return std::fmod(lo, T(2)) == T(0) ? lo : lo + T(1);
                return lo; // NaN / inf
            }

            /// 浮点转整数：饱和 + 置标志，边界取 2^digits（double 里精确）
            template <class I, class T>
            I cast_to(T v, std::uint32_t rm, std::uint32_t& fl) noexcept {
                using limits   = std::numeric_limits<I>;
                const T bound  = std::ldexp(T(1), limits::digits);

                if (std::isnan(v)) {
                    // 规范：NaN 一律饱和到最大值，不看符号；只有 -inf 才给最小值
                    fl |= nv;
                    return limits::max();
                }
                const T r = round_to_int(v, rm);
                if (r >= bound) {
                    fl |= nv;
                    return limits::max();
                }
                if constexpr (std::is_signed_v<I>) {
                    if (r < -bound) {
                        fl |= nv;
                        return limits::min();
                    }
                } else {
                    // -0.5 舍入到 -0.0 时不算溢出，故判 r < 0 而不是 r < -0
                    if (r < T(0)) {
                        fl |= nv;
                        return limits::min();
                    }
                }
                if (v != r)
                    fl |= nx;
                return static_cast<I>(r);
            }

            // ------------------------------------------------------ 处理器

            /// 二元算术；funct3 是 rm
            enum class arith { add, sub, mul, div };

            /// 精确残差（精确值 − p），供 RMM 判断平局。
            /// 乘法除法的残差可由一次 fma 精确给出，加减用 2Sum（只含可精确完成的加减）。
            template <arith A, class T>
            T residual_of(T a, T b, T p) noexcept {
                if constexpr (A == arith::mul) {
                    return std::fma(a, b, -p);
                } else if constexpr (A == arith::div) {
                    return std::fma(-p, b, a);
                } else {
                    const T bp = A == arith::add ? b : -b;
                    const T bb = p - a;
                    return (a - (p - bb)) + (bp - bb);
                }
            }

            template <int Bits, arith A>
            struct binop {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);
                    const float_t<Bits>   a = V::load(r, d.rs1);
                    const float_t<Bits>   b = V::load(r, d.rs2);
                    const std::uint32_t   rm = round_mode(raw, r);

                    float_t<Bits>     out{};
                    const std::uint32_t fl = with_round(rm, [&] {
                        if constexpr (A == arith::add)
                            out = a + b;
                        else if constexpr (A == arith::sub)
                            out = a - b;
                        else if constexpr (A == arith::mul)
                            out = a * b;
                        else
                            out = a / b;
                    });
                    if (rm == rm_rmm)
                        out = rmm_tie<Bits>(out, residual_of<A>(a, b, out));
                    r.fcsr |= fl;
                    fix_nan<Bits>(out, a, b);
                    V::store(r, d.rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FSQRT：rs2 必须为 0
            template <int Bits>
            struct sqrt_op {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    if (d.rs2 != 0)
                        return make_trap(illegal_instruction{raw});

                    regs_type&          r  = regs_of(c);
                    const float_t<Bits> a  = V::load(r, d.rs1);
                    const std::uint32_t rm = round_mode(raw, r);
                    float_t<Bits>       out{};
                    const std::uint32_t fl = with_round(rm, [&] { out = std::sqrt(a); });
                    if (rm == rm_rmm)
                        out = rmm_tie<Bits>(out, std::fma(-out, out, a));
                    r.fcsr |= fl;
                    fix_nan<Bits>(out, a);
                    V::store(r, d.rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// 融合乘加的精确残差：先把积拆成 (ph + pl)，再对 ph + cc 做 2Sum，
            /// 于是 a*b + cc 的精确值 = s + (e2 + pl)，残差即 (s − p) + (e2 + pl)
            template <class T>
            T residual_of_fma(T a, T b, T cc, T p) noexcept {
                const T ph = a * b;
                const T pl = std::fma(a, b, -ph);
                const T s  = ph + cc;
                const T bb = s - ph;
                const T e2 = (ph - (s - bb)) + (cc - bb);
                return (s - p) + (e2 + pl);
            }

            /// 融合乘加，一次舍入；Kind 取 0/1/2/3 对应 FMADD/FMSUB/FNMSUB/FNMADD
            inline constexpr cvm::detail::bits::bit_span rs3_span = {27, 32};

            template <int Bits, int Kind>
            struct fused {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                    = value<Bits>;
                    const auto rd              = static_cast<std::uint8_t>(field_of<enc::bits::rd>(raw));
                    const auto rs1             = static_cast<std::uint8_t>(field_of<enc::bits::rs1>(raw));
                    const auto rs2             = static_cast<std::uint8_t>(field_of<enc::bits::rs2>(raw));
                    const auto rs3             = static_cast<std::uint8_t>(field_of<rs3_span>(raw));
                    regs_type& r               = regs_of(c);
                    float_t<Bits> a            = V::load(r, rs1);
                    const float_t<Bits> b      = V::load(r, rs2);
                    float_t<Bits>       cc     = V::load(r, rs3);

                    if constexpr (Kind == 1 || Kind == 3)
                        cc = -cc;
                    if constexpr (Kind == 2 || Kind == 3)
                        a = -a;

                    float_t<Bits>       out{};
                    const std::uint32_t rm = round_mode(raw, r);
                    const std::uint32_t fl = with_round(rm, [&] { out = std::fma(a, b, cc); });
                    if (rm == rm_rmm)
                        out = rmm_tie<Bits>(out, residual_of_fma(a, b, cc, out));
                    r.fcsr |= fl;
                    fix_nan<Bits>(out, a, b, cc);
                    V::store(r, rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FSGNJ / FSGNJN / FSGNJX：按位搬符号，不做 NaN-box 检查
            template <int Bits>
            struct sign_op {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t   m = funct3_of(raw);
                    if (m > 2)
                        return make_trap(illegal_instruction{raw});

                    regs_type& r = regs_of(c);
                    using U      = decltype(V::bits_of(r, d.rs1));
                    // 两个操作数都要走 load 吃单精度的 NaN-box 检查：
                    // 高位非全 1 时读作规范 NaN，连符号位也取规范 NaN 的
                    const U     a = std::bit_cast<U>(V::load(r, d.rs1));
                    const U     b = std::bit_cast<U>(V::load(r, d.rs2));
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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t   m = funct3_of(raw);
                    if (m > 1)
                        return make_trap(illegal_instruction{raw});

                    regs_type&          r   = regs_of(c);
                    const float_t<Bits> a   = V::load(r, d.rs1);
                    const float_t<Bits> b   = V::load(r, d.rs2);
                    const bool          max = m == 1;

                    std::uint32_t fl = 0;
                    if (is_snan<Bits>(a) || is_snan<Bits>(b))
                        fl |= nv;

                    float_t<Bits> out;
                    if (std::isnan(a) && std::isnan(b))
                        out = canonical_nan<Bits>();
                    else if (std::isnan(a))
                        out = b;
                    else if (std::isnan(b))
                        out = a;
                    else if (a == b)
                        // 值相等只剩符号可能不同：max 取 +0，min 取 -0
                        out = (max != std::signbit(a)) ? a : b;
                    else
                        out = (max ? a > b : a < b) ? a : b;

                    r.fcsr |= fl;
                    V::store(r, d.rd, out);
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FEQ / FLT / FLE：结果写整数寄存器，NaN 一律为 0
            template <int Bits>
            struct compare {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    const std::uint32_t   m = funct3_of(raw);
                    if (m > 2)
                        return make_trap(illegal_instruction{raw});

                    regs_type&          r = regs_of(c);
                    const float_t<Bits> a = V::load(r, d.rs1);
                    const float_t<Bits> b = V::load(r, d.rs2);

                    bool          res = false;
                    std::uint32_t fl  = 0;
                    if (std::isnan(a) || std::isnan(b)) {
                        // FEQ 是安静比较，只有信号 NaN 才置 nv；FLT / FLE 是信号比较
                        if (m != 2 || is_snan<Bits>(a) || is_snan<Bits>(b))
                            fl |= nv;
                    } else {
                        res = m == 2 ? a == b : m == 1 ? a < b : a <= b;
                    }

                    r.fcsr |= fl;
                    c.x.st(d.rd, static_cast<xreg_t<Regs>>(res ? 1 : 0));
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FCLASS：十个类别各占一位
            template <int Bits>
            struct classify {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

                    const auto b     = V::bits_of(r, d.rs1);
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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

                    const float_t<Bits> v = V::load(r, d.rs1);
                    const std::uint32_t rm = round_mode(raw, r);
                    std::uint32_t       fl = 0;
                    xreg_t<Regs>        out{};

                    switch (d.rs2) {
                    case 0: out = static_cast<xreg_t<Regs>>(cast_to<std::int32_t>(v, rm, fl)); break;
                    case 1: {
                        // WU 的 32 位结果在 RV64 里同样要符号扩展到 XLEN
                        const std::uint32_t u = cast_to<std::uint32_t>(v, rm, fl);
                        out                   = sext_to<Regs>(u);
                        break;
                    }
                    case 2:
                        if constexpr (xlen_of<Regs> > 32)
                            out = static_cast<xreg_t<Regs>>(cast_to<std::int64_t>(v, rm, fl));
                        else
                            return make_trap(illegal_instruction{raw});
                        break;
                    case 3:
                        if constexpr (xlen_of<Regs> > 32)
                            out = static_cast<xreg_t<Regs>>(cast_to<std::uint64_t>(v, rm, fl));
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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

                    const xreg_t<Regs> src = c.x.ld(d.rs1);
                    float_t<Bits>      out{};

                    const std::uint32_t rm = round_mode(raw, r);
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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using VFrom             = value<From>;
                    using VTo               = value<To>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    if (d.rs2 != (From == 32 ? 0u : 1u))
                        return make_trap(illegal_instruction{raw});

                    regs_type&            r = regs_of(c);
                    const float_t<From>   a = VFrom::load(r, d.rs1);
                    float_t<To>           out{};
                    const std::uint32_t   rm = round_mode(raw, r);
                    const std::uint32_t   fl = with_round(rm, [&] {
                        out = static_cast<float_t<To>>(a);
                    });
                    if (rm == rm_rmm)
                        out = rmm_tie<To>(out,
                                          static_cast<float_t<To>>(static_cast<long double>(a) -
                                                                   static_cast<long double>(out)));
                    r.fcsr |= fl;
                    if (std::isnan(a)) {
                        // 跨格式转换不传播 NaN 载荷，一律给目标格式的规范 NaN
                        if (is_snan<From>(a))
                            r.fcsr |= nv;
                        VTo::store(r, d.rd, canonical_nan<To>());
                    } else {
                        fix_nan<To>(out, static_cast<float_t<To>>(a));
                        VTo::store(r, d.rd, out);
                    }
                    c.pc += 4;
                                    return nullptr;
                }
            };

            /// FMV：两个方向共用，ToInt 决定走哪边
            template <int Bits, bool ToInt>
            struct move {
                template <class Regs, class Mem, class Io>
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                    using V                 = value<Bits>;
                    const enc::R::decoded d = enc::R::decode(raw);
                    regs_type&            r = regs_of(c);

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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                    using U = std::conditional_t<Bits == 32, std::uint32_t, std::uint64_t>;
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
                CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                    using U = std::conditional_t<Bits == 32, std::uint32_t, std::uint64_t>;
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
                        if constexpr (Bits == 32)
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
    inline constexpr auto f_set = merge(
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
        register_function<f::fmin_s, inst_info{0x53, any, 0x14}>(),
        register_function<f::fcmp_s, inst_info{0x53, any, 0x50}>(),
        register_function<f::fclass_s, inst_info{0x53, 0x1, 0x70}>(),
        register_function<f::fmv_x_w, inst_info{0x53, 0x0, 0x70}>(),
        register_function<f::fmv_w_x, inst_info{0x53, 0x0, 0x78}>(),
        register_function<f::fcvt_to_int_s, inst_info{0x53, any, 0x60}>(),
        register_function<f::fcvt_from_int_s, inst_info{0x53, any, 0x68}>());

    template <>
    struct inst_set_of<::cvm::isa::f> {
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
    inline constexpr auto f_c_set = merge(
        register_function<f_c::flw, inst_info{0x00, 0x3, any}>(),
        register_function<f_c::fsw, inst_info{0x00, 0x7, any}>(),
        register_function<f_c::flwsp, inst_info{0x02, 0x3, any}>(),
        register_function<f_c::fswsp, inst_info{0x02, 0x7, any}>());

    template <>
    struct compressed_f_set<32> {
        static constexpr auto value = f_c_set;
    };
    template <>
    struct compressed_f_set<64> {
        static constexpr auto value = bundle<>{};
    };

} // namespace cvm::detail::exec
