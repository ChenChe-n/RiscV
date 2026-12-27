#pragma once

/// RVA23U64 Zfa 1.0 scalar instruction subset (S/D forms, no H or Q forms).
/// Floating-point values cross the SoftFloat boundary as raw integer bit patterns.

#include <array>
#include <cstdint>

#include "cvm2/cpu/exec/modules/f.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zfa {

        using regs_type = f::fp::regs_type;

        template <int Bits>
        using raw_t = f::fp::float_t<Bits>;

        template <int Bits>
        constexpr const auto& fli_table() noexcept {
            if constexpr (Bits == 32) {
                static constexpr std::array<std::uint32_t, 32> values{
                    0xBF800000u, 0x00800000u, 0x37800000u, 0x38000000u,
                    0x3B800000u, 0x3C000000u, 0x3D800000u, 0x3E000000u,
                    0x3E800000u, 0x3EA00000u, 0x3EC00000u, 0x3EE00000u,
                    0x3F000000u, 0x3F200000u, 0x3F400000u, 0x3F600000u,
                    0x3F800000u, 0x3FA00000u, 0x3FC00000u, 0x3FE00000u,
                    0x40000000u, 0x40200000u, 0x40400000u, 0x40800000u,
                    0x41000000u, 0x41800000u, 0x43000000u, 0x43800000u,
                    0x47000000u, 0x47800000u, 0x7F800000u, 0x7FC00000u};
                return values;
            } else {
                static constexpr std::array<std::uint64_t, 32> values{
                    0xBFF0000000000000ull, 0x0010000000000000ull, 0x3EF0000000000000ull, 0x3F00000000000000ull,
                    0x3F70000000000000ull, 0x3F80000000000000ull, 0x3FB0000000000000ull, 0x3FC0000000000000ull,
                    0x3FD0000000000000ull, 0x3FD4000000000000ull, 0x3FD8000000000000ull, 0x3FDC000000000000ull,
                    0x3FE0000000000000ull, 0x3FE4000000000000ull, 0x3FE8000000000000ull, 0x3FEC000000000000ull,
                    0x3FF0000000000000ull, 0x3FF4000000000000ull, 0x3FF8000000000000ull, 0x3FFC000000000000ull,
                    0x4000000000000000ull, 0x4004000000000000ull, 0x4008000000000000ull, 0x4010000000000000ull,
                    0x4020000000000000ull, 0x4030000000000000ull, 0x4060000000000000ull, 0x4070000000000000ull,
                    0x40E0000000000000ull, 0x40F0000000000000ull, 0x7FF0000000000000ull, 0x7FF8000000000000ull};
                return values;
            }
        }

        inline bool resolve_rm(std::uint32_t encoded, const regs_type& r, std::uint32_t& rm) noexcept {
            rm = encoded == 7u ? ((r.fcsr >> 5) & 7u) : encoded;
            return rm <= 4u;
        }

        template <int Bits>
        struct load_imm {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                using V = f::fp::value<Bits>;
                const auto d = enc::R::decode(raw);
                if (d.rs2 != 1u || funct3_of(raw) != 0u)
                    return make_trap(illegal_instruction{raw});
                if constexpr (Bits == 32)
                    V::store(f::fp::regs_of(c), d.rd, fli_table<Bits>()[d.rs1]);
                else
                    V::store(f::fp::regs_of(c), d.rd, fli_table<Bits>()[d.rs1]);
                c.pc += 4;
                return nullptr;
            }
        };

        template <int Bits, bool Max>
        struct min_max {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                using V = f::fp::value<Bits>;
                const auto d = enc::R::decode(raw);
                if (funct3_of(raw) != (Max ? 3u : 2u))
                    return make_trap(illegal_instruction{raw});
                auto& r = f::fp::regs_of(c);
                const raw_t<Bits> a = V::load(r, d.rs1);
                const raw_t<Bits> b = V::load(r, d.rs2);
                std::uint32_t flags = 0;
                raw_t<Bits> out{};
                if (f::fp::is_nan<Bits>(a) || f::fp::is_nan<Bits>(b)) {
                    if (f::fp::is_snan<Bits>(a) || f::fp::is_snan<Bits>(b))
                        flags |= f::fp::nv;
                    out = V::canonical;
                } else if (a == b || ((a & V::mag_mask) == 0 && (b & V::mag_mask) == 0)) {
                    const bool a_negative = (a & V::sign_mask) != 0;
                    if constexpr (Max)
                        out = a_negative ? b : a;
                    else
                        out = a_negative ? a : b;
                } else {
                    const bool a_less = softfp::api<Bits>::lt(a, b);
                    out = (Max != a_less) ? a : b;
                }
                r.fcsr |= flags;
                V::store(r, d.rd, out);
                c.pc += 4;
                return nullptr;
            }
        };

        template <int Bits, bool LessEqual>
        struct quiet_compare {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const auto d = enc::R::decode(raw);
                const std::uint32_t expected = LessEqual ? 4u : 5u;
                if (funct3_of(raw) != expected)
                    return make_trap(illegal_instruction{raw});
                using V = f::fp::value<Bits>;
                auto& r = f::fp::regs_of(c);
                const raw_t<Bits> a = V::load(r, d.rs1);
                const raw_t<Bits> b = V::load(r, d.rs2);
                bool result = false;
                std::uint32_t flags = 0;
                if (f::fp::is_nan<Bits>(a) || f::fp::is_nan<Bits>(b)) {
                    if (f::fp::is_snan<Bits>(a) || f::fp::is_snan<Bits>(b))
                        flags |= f::fp::nv;
                } else {
                    result = LessEqual ? softfp::api<Bits>::le(a, b) : softfp::api<Bits>::lt(a, b);
                }
                r.fcsr |= flags;
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(result));
                c.pc += 4;
                return nullptr;
            }
        };

        template <int Bits>
        struct round_to_int {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                using V = f::fp::value<Bits>;
                const auto d = enc::R::decode(raw);
                if (d.rs2 != 4u && d.rs2 != 5u)
                    return make_trap(illegal_instruction{raw});
                const bool exact = d.rs2 == 5u;
                auto& r = f::fp::regs_of(c);
                std::uint32_t rm = 0;
                if (!resolve_rm(funct3_of(raw), r, rm))
                    return make_trap(illegal_instruction{raw});
                const raw_t<Bits> input = V::load(r, d.rs1);
                raw_t<Bits> result{};
                const std::uint32_t flags = softfp::with_round(rm, [&] {
                    if constexpr (Bits == 32)
                        result = softfp::api<32>::bits(f32_roundToInt(softfp::api<32>::value(input), softfp::rounding_mode(rm), exact));
                    else
                        result = softfp::api<64>::bits(f64_roundToInt(softfp::api<64>::value(input), softfp::rounding_mode(rm), exact));
                });
                // RISC-V floating-point operations return the canonical NaN;
                // SoftFloat payload propagation is not the architectural result.
                if (f::fp::is_nan<Bits>(input))
                    result = V::canonical;
                r.fcsr |= flags;
                V::store(r, d.rd, result);
                c.pc += 4;
                return nullptr;
            }
        };

        struct convert_mod_w_d {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const auto d = enc::R::decode(raw);
                if (d.rs2 != 8u || funct3_of(raw) != 1u)
                    return make_trap(illegal_instruction{raw});
                auto& r = f::fp::regs_of(c);
                const std::uint64_t bits = f::fp::value<64>::load(r, d.rs1);
                const std::uint64_t exponent = (bits >> 52) & 0x7FFu;
                const std::uint64_t fraction = bits & 0x000FFFFFFFFFFFFFull;
                std::uint32_t flags = 0;
                std::uint32_t result = 0;
                bool invalid = exponent == 0x7FFu;
                if (!invalid) {
                    const int e = exponent == 0 ? -1022 : static_cast<int>(exponent) - 1023;
                    const std::uint64_t significand = exponent == 0 ? fraction : (std::uint64_t{1} << 52) | fraction;
                    std::uint64_t whole = 0;
                    bool fractional = false;
                    if (e < 0) {
                        fractional = significand != 0;
                    } else if (e >= 52) {
                        const int shift = e - 52;
                        whole = shift >= 32 ? 0 : ((significand << shift) & 0xFFFFFFFFu);
                    } else {
                        const unsigned shift = static_cast<unsigned>(52 - e);
                        const std::uint64_t mask = (std::uint64_t{1} << shift) - 1;
                        whole = significand >> shift;
                        fractional = (significand & mask) != 0;
                    }
                    const bool negative = (bits >> 63) != 0;
                    // Modulo uses only the low 32 bits, while NV checks the
                    // full truncated magnitude. Any exponent >= 32 is out of
                    // range for signed W; exponent 31 is checked against the
                    // asymmetric positive/negative limits below.
                    invalid = e >= 32 ||
                              (negative ? (whole > 0x80000000ull)
                                        : (whole > 0x7FFFFFFFull));
                    if (invalid)
                        flags |= f::fp::nv;
                    else if (fractional)
                        flags |= f::fp::nx;
                    result = static_cast<std::uint32_t>(whole);
                    if (negative)
                        result = 0u - result;
                } else {
                    flags |= f::fp::nv;
                }
                r.fcsr |= flags;
                c.x.st(d.rd, sext_to<Regs>(result));
                c.pc += 4;
                return nullptr;
            }
        };

    } // namespace zfa

    inline constexpr auto zfa_s_set = with_fp_state_guard(merge(
        register_function<zfa::min_max<32, false>, inst_info{0x53, 0x2, 0x14}>(),
        register_function<zfa::min_max<32, true>, inst_info{0x53, 0x3, 0x14}>(),
        register_function<zfa::quiet_compare<32, true>, inst_info{0x53, 0x4, 0x50}>(),
        register_function<zfa::quiet_compare<32, false>, inst_info{0x53, 0x5, 0x50}>()));

    inline constexpr auto zfa_d_set = with_fp_state_guard(merge(
        register_function<zfa::min_max<64, false>, inst_info{0x53, 0x2, 0x15}>(),
        register_function<zfa::min_max<64, true>, inst_info{0x53, 0x3, 0x15}>(),
        register_function<zfa::quiet_compare<64, true>, inst_info{0x53, 0x4, 0x51}>(),
        register_function<zfa::quiet_compare<64, false>, inst_info{0x53, 0x5, 0x51}>()));

    template <int Bits>
    template <class Regs, class Mem, class Io>
    trap_ptr zfa::fli_dispatcher<Bits>::exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
        return zfa::load_imm<Bits>::template exec<Regs, Mem, Io>(c, mem, io, raw);
    }

    template <int Bits>
    template <class Regs, class Mem, class Io>
    trap_ptr zfa::round_dispatcher<Bits>::exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
        return zfa::round_to_int<Bits>::template exec<Regs, Mem, Io>(c, mem, io, raw);
    }

    template <class Regs, class Mem, class Io>
    trap_ptr zfa::convert_mod_dispatcher::exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
        return zfa::convert_mod_w_d::template exec<Regs, Mem, Io>(c, mem, io, raw);
    }


    template <>
    struct inst_set_of<::cvm2::isa::zfa> {
        static constexpr auto value = zfa_s_set;
    };

} // namespace cvm2::detail::exec
