#pragma once

/// Zvfhmin vector half/single conversion instructions.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <type_traits>

#include "cvm2/cpu/exec/modules/softfloat.hpp"
#include "cvm2/cpu/exec/modules/f.hpp"
#include "cvm2/cpu/exec/modules/vector.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace vector_float {

        enum class arith_form : std::uint8_t { vv, vf, wv, wf };
        enum class arith_op : std::uint8_t { add, sub, rsub, mul, div, rdiv };

        enum class fused_op : std::uint8_t { macc, nmacc, msac, nmsac, madd, nmadd, msub, nmsub };

        enum class sign_inject_op : std::uint8_t { copy, negate, xor_ };

        template <sign_inject_op Op, arith_form Form>
        struct vf_sign_inject {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Op == sign_inject_op::copy
                    ? 0x08u
                    : (Op == sign_inject_op::negate ? 0x09u : 0x0Au);
                constexpr unsigned funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd  = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool     vm  = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(vs1, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && vs1 == 0))))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t scalar = [&] {
                    if constexpr (Form == arith_form::vf) {
                        if (type.sew == 32u)
                            return static_cast<std::uint64_t>(f::fp::value<32>::load(
                                c.f,
                                static_cast<std::uint8_t>(vs1)));
                        return f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(vs1));
                    }
                    return std::uint64_t{0};
                }();
                const std::uint64_t sign      = type.sew == 32u
                                                    ? 0x80000000ull
                                                    : 0x8000000000000000ull;
                const std::uint64_t lane_mask = type.sew == 32u
                                                    ? 0xFFFFFFFFull
                                                    : ~std::uint64_t{0};
                const std::uint64_t vl        = c.v.csr.vl;
                const std::uint64_t vstart    = c.v.csr.vstart;
                const bool          vta       = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool          vma       = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto&               v         = c.v;
                const auto          sources   = v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t x = vector::element(sources, vs2, i, type.sew);
                            const std::uint64_t y = [&] {
                                if constexpr (Form == arith_form::vv)
                                    return vector::element(sources, vs1, i, type.sew);
                                return scalar;
                            }();
                            const std::uint64_t y_sign      = y & sign;
                            const std::uint64_t result_sign =
                                Op == sign_inject_op::copy
                                    ? y_sign
                                    : (Op == sign_inject_op::negate ? (y_sign ^ sign) : ((x ^ y) & sign));
                            vector::set_element(v, vd, i, type.sew, (x & (lane_mask ^ sign)) | result_sign);
                        } else if (vma) {
                            vector::set_element(v, vd, i, type.sew, lane_mask);
                        }
                    }
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(v, vd, i, type.sew, lane_mask);
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        template <fused_op Op, arith_form Form>
        struct vf_fused {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Op == fused_op::macc ? 0x2Cu :
                    (Op == fused_op::nmacc ? 0x2Du :
                     (Op == fused_op::msac ? 0x2Eu :
                      (Op == fused_op::nmsac ? 0x2Fu :
                       (Op == fused_op::madd ? 0x28u :
                        (Op == fused_op::nmadd ? 0x29u :
                         (Op == fused_op::msub ? 0x2Au : 0x2Bu))))));
                constexpr unsigned funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(vs1, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && vs1 == 0))))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u) return make_trap(illegal_instruction{raw});
                std::uint64_t scalar = 0;
                if constexpr (Form == arith_form::vf) {
                    scalar = type.sew == 32u
                        ? f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(vs1))
                        : f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(vs1));
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                const auto sources = v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const auto x = vector::element(sources, vs2, i, type.sew);
                                const auto y = [&] {
                                    if constexpr (Form == arith_form::vv)
                                        return vector::element(sources, vs1, i, type.sew);
                                    return scalar;
                                }();
                                const auto old_d = vector::element(sources, vd, i, type.sew);
                                const bool overwrite = Op == fused_op::madd || Op == fused_op::nmadd ||
                                    Op == fused_op::msub || Op == fused_op::nmsub;
                                const bool negate_product = Op == fused_op::nmacc || Op == fused_op::nmsac ||
                                    Op == fused_op::nmadd || Op == fused_op::nmsub;
                                const bool negate_addend = Op == fused_op::nmacc || Op == fused_op::msac ||
                                    Op == fused_op::nmadd || Op == fused_op::msub;
                                const auto sign = type.sew == 32u ? std::uint64_t{0x80000000u}
                                                                  : std::uint64_t{0x8000000000000000ull};
                                const auto a = (overwrite ? old_d : y) ^ (negate_product ? sign : 0u);
                                const auto b = overwrite ? y : x;
                                const auto csrc = (overwrite ? x : old_d) ^ (negate_addend ? sign : 0u);
                                const auto result = type.sew == 32u
                                    ? softfp::api<32>::mul_add(static_cast<std::uint32_t>(a),
                                          static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(csrc))
                                    : softfp::api<64>::mul_add(a, b, csrc);
                                vector::set_element(v, vd, i, type.sew, result);
                            } else if (vma) {
                                vector::set_element(v, vd, i, type.sew, vector::element_mask(type.sew));
                            }
                        }
                    });
                    if (vta) {
                        const std::uint64_t tail_end = std::max(type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(v, vd, i, type.sew, vector::element_mask(type.sew));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        template <bool Max>
        struct vfredminmax {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Max ? 0x07u : 0x05u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != 1u)
                    return make_trap(illegal_instruction{raw});
                if (c.v.csr.vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }
                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vs2, type) ||
                    (!vm && (vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});
                const std::uint64_t vl = c.v.csr.vl;
                if (vl == 0) {
                    c.v.csr.vstart = 0;
                    c.pc += 4;
                    return nullptr;
                }
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const auto sources = c.v; // vd may overlap vs1, vs2, and v0.
                std::uint64_t result = vector::element(sources, vs1, 0, type.sew);
                bool saw_snan = false;
                for (std::uint64_t i = 0; i < vl; ++i) {
                    const bool active = vm ||
                        ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) continue;
                    const std::uint64_t operand = vector::element(sources, vs2, i, type.sew);
                    if (type.sew == 32u) {
                        const auto x = static_cast<std::uint32_t>(result);
                        const auto y = static_cast<std::uint32_t>(operand);
                        const bool xn = f::fp::is_nan<32>(x);
                        const bool yn = f::fp::is_nan<32>(y);
                        saw_snan |= f::fp::is_snan<32>(x) || f::fp::is_snan<32>(y);
                        if (xn || yn) result = xn && yn ? f::fp::value<32>::canonical : (xn ? y : x);
                        else if ((x & f::fp::value<32>::mag_mask) == 0 &&
                                 (y & f::fp::value<32>::mag_mask) == 0)
                            result = Max ? ((x & f::fp::value<32>::sign_mask) ? y : x)
                                         : ((x & f::fp::value<32>::sign_mask) ? x : y);
                        else if (x != y) {
                            const bool less = softfp::api<32>::lt(x, y);
                            result = (Max == less) ? y : x;
                        }
                    } else {
                        const bool xn = f::fp::is_nan<64>(result);
                        const bool yn = f::fp::is_nan<64>(operand);
                        saw_snan |= f::fp::is_snan<64>(result) || f::fp::is_snan<64>(operand);
                        if (xn || yn) result = xn && yn ? f::fp::value<64>::canonical : (xn ? operand : result);
                        else if ((result & f::fp::value<64>::mag_mask) == 0 &&
                                 (operand & f::fp::value<64>::mag_mask) == 0)
                            result = Max ? ((result & f::fp::value<64>::sign_mask) ? operand : result)
                                         : ((result & f::fp::value<64>::sign_mask) ? result : operand);
                        else if (result != operand) {
                            const bool less = softfp::api<64>::lt(result, operand);
                            result = (Max == less) ? operand : result;
                        }
                    }
                }
                vector::set_element(c.v, vd, 0, type.sew, result);
                if (vta) {
                    const std::uint64_t tail_lanes = ::cvm2::detail::reg::vector_vlen_bits / type.sew;
                    for (std::uint64_t i = 1; i < tail_lanes; ++i)
                        vector::set_element(c.v, vd, i, type.sew, vector::element_mask(type.sew));
                }
                if (saw_snan) c.f.fcsr |= 0x10u;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        template <unsigned Funct6>
        struct vfredsum {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != Funct6 || ((raw >> 12) & 7u) != 1u)
                    return make_trap(illegal_instruction{raw});
                if (c.v.csr.vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vs2, type) ||
                    (!vm && (vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u) return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                if (vl == 0) {
                    c.v.csr.vstart = 0;
                    c.pc += 4;
                    return nullptr;
                }
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const auto sources = c.v; // vd may overlap vs1, vs2, and v0.
                std::uint64_t result = vector::element(sources, vs1, 0, type.sew);
                std::uint32_t flags = 0;
                bool performed_addition = false;

                for (std::uint64_t i = 0; i < vl; ++i) {
                    const bool active = vm ||
                        ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) continue;

                    const std::uint64_t operand = vector::element(sources, vs2, i, type.sew);
                    performed_addition = true;
                    flags |= softfp::with_round(frm, [&] {
                        if (type.sew == 32u)
                            result = softfp::api<32>::add(static_cast<std::uint32_t>(result),
                                                          static_cast<std::uint32_t>(operand));
                        else
                            result = softfp::api<64>::add(result, operand);
                    });
                }

                if (performed_addition) {
                    if (type.sew == 32u && f::fp::is_nan<32>(static_cast<std::uint32_t>(result)))
                        result = f::fp::value<32>::canonical;
                    else if (type.sew == 64u && f::fp::is_nan<64>(result))
                        result = f::fp::value<64>::canonical;
                }
                auto& v = c.v;
                vector::set_element(v, vd, 0, type.sew, result);
                if (vta) {
                    const std::uint64_t tail_lanes =
                        ::cvm2::detail::reg::vector_vlen_bits / type.sew;
                    for (std::uint64_t i = 1; i < tail_lanes; ++i)
                        vector::set_element(v, vd, i, type.sew, vector::element_mask(type.sew));
                }

                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        template <unsigned Funct6>
        struct vfwredsum {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != Funct6 || ((raw >> 12) & 7u) != 1u)
                    return make_trap(illegal_instruction{raw});
                if (c.v.csr.vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew != 32u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vs2, type) ||
                    (!vm && (vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u) return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                if (vl == 0) {
                    c.v.csr.vstart = 0;
                    c.pc += 4;
                    return nullptr;
                }
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const auto sources = c.v; // vd may overlap the seed, vs2, or v0 mask.
                std::uint64_t result = vector::element(sources, vs1, 0, 64);
                bool performed_addition = false;
                const std::uint32_t flags = softfp::with_round(frm, [&] {
                    for (std::uint64_t i = 0; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) continue;
                        const auto operand32 = static_cast<std::uint32_t>(
                            vector::element(sources, vs2, i, 32));
                        const auto operand64 = softfp::convert<32, 64>(operand32);
                        result = softfp::api<64>::add(result, operand64);
                        performed_addition = true;
                    }
                });

                if (performed_addition && f::fp::is_nan<64>(result))
                    result = f::fp::value<64>::canonical;
                vector::set_element(c.v, vd, 0, 64, result);
                if (vta) {
                    const std::uint64_t tail_lanes =
                        ::cvm2::detail::reg::vector_vlen_bits / 64u;
                    for (std::uint64_t i = 1; i < tail_lanes; ++i)
                        vector::set_element(c.v, vd, i, 64, vector::element_mask(64));
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        enum class slide1_kind : std::uint8_t { up, down };

        template <slide1_kind Kind>
        struct vf_slide1 {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == slide1_kind::up ? 0x0Eu : 0x0Fu;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != 5u)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned fs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const bool groups_overlap = vd < vs2 + group_regs && vs2 < vd + group_regs;
                if constexpr (Kind == slide1_kind::up) {
                    if (groups_overlap)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint64_t scalar = type.sew == 32u
                    ? f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(fs1))
                    : f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(fs1));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                vector::set_element(v, vd, i, type.sew, vector::element_mask(type.sew));
                            continue;
                        }

                        if constexpr (Kind == slide1_kind::up) {
                            vector::set_element(v, vd, i, type.sew,
                                i == 0 ? scalar : vector::element(v, vs2, i - 1, type.sew));
                        } else {
                            vector::set_element(v, vd, i, type.sew,
                                i + 1 == vl ? scalar : vector::element(v, vs2, i + 1, type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(v, vd, i, type.sew, vector::element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        // Scalar/vector moves transfer element bits without a floating-point
        // operation. FP register helpers apply SEW=32 NaN-boxing semantics.
        template <bool ToScalar>
        struct vf_scalar_move {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct3 = ToScalar ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != 0x10u ||
                    ((raw >> 12) & 7u) != funct3 ||
                    ((raw >> 25) & 1u) == 0)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned rs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                if constexpr (ToScalar) {
                    if (rs1 != 0) return make_trap(illegal_instruction{raw});
                } else {
                    if (vs2 != 0) return make_trap(illegal_instruction{raw});
                }

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                if constexpr (ToScalar) {
                    const auto bits = vector::element(c.v, vs2, 0, type.sew);
                    if (type.sew == 32u)
                        f::fp::value<32>::store_bits(c.f, static_cast<std::uint8_t>(vd),
                            static_cast<std::uint32_t>(bits));
                    else
                        f::fp::value<64>::store_bits(c.f, static_cast<std::uint8_t>(vd), bits);
                } else if (c.v.csr.vstart < c.v.csr.vl) {
                    if (c.v.csr.vstart == 0) {
                        const std::uint64_t bits = type.sew == 32u
                            ? f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(rs1))
                            : f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(rs1));
                        vector::set_element(c.v, vd, 0, type.sew, bits);
                    }
                    if (((c.v.csr.vtype >> 6) & 1u) != 0) {
                        const std::uint64_t register_lanes =
                            ::cvm2::detail::reg::vector_vlen_bits / type.sew;
                        for (std::uint64_t i = 1; i < register_lanes; ++i)
                            vector::set_element(c.v, vd, i, type.sew,
                                vector::element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vf_broadcast {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x17u ||
                    ((raw >> 12) & 7u) != 5u ||
                    ((raw >> 25) & 1u) == 0 ||
                    ((raw >> 20) & 0x1Fu) != 0)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                if (!vector::valid_group(vd, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned fs1 = (raw >> 15) & 0x1Fu;
                const std::uint64_t scalar = type.sew == 32u
                    ? f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(fs1))
                    : f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(fs1));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i)
                        vector::set_element(c.v, vd, i, type.sew, scalar);
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(c.v, vd, i, type.sew,
                                                vector::element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <arith_op Op, arith_form Form>
        struct vf_widening_arithmetic {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr bool wide_form = Form == arith_form::wv || Form == arith_form::wf;
                constexpr bool vector_form = Form == arith_form::vv || Form == arith_form::wv;
                constexpr unsigned expected_funct6 = Op == arith_op::add
                    ? (wide_form ? 0x34u : 0x30u)
                    : (wide_form ? 0x36u : 0x32u);
                constexpr unsigned expected_funct3 = vector_form ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != expected_funct6 ||
                    ((raw >> 12) & 7u) != expected_funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew != 32u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_memory_emul(vd, type, 64u) ||
                    (wide_form ? !vector::valid_memory_emul(vs2, type, 64u)
                               : !vector::valid_group(vs2, type)) ||
                    (Form == arith_form::vv && !vector::valid_group(operand, type)) ||
                    (Form == arith_form::wv && !vector::valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && operand == 0) ||
                             (Form == arith_form::wv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned narrow_source_regs = type.lmul_num >= type.lmul_den
                    ? type.lmul_num / type.lmul_den : 1u;
                const unsigned dest_num = type.lmul_num * 2u;
                const unsigned dest_regs = dest_num >= type.lmul_den
                    ? dest_num / type.lmul_den : 1u;
                const auto narrow_overlap_is_legal = [&](unsigned source) {
                    const bool overlap = vd < source + narrow_source_regs &&
                                         source < vd + dest_regs;
                    return !overlap || (type.lmul_num >= type.lmul_den &&
                                        vd + dest_regs == source + narrow_source_regs);
                };
                const auto overlaps_destination = [&](unsigned source) {
                    return vd < source + narrow_source_regs &&
                           source < vd + dest_regs;
                };
                bool narrow_source_overlap = false;
                if constexpr (Form == arith_form::vv || Form == arith_form::vf) {
                    if (!narrow_overlap_is_legal(vs2))
                        return make_trap(illegal_instruction{raw});
                    narrow_source_overlap = overlaps_destination(vs2);
                    if constexpr (Form == arith_form::vv) {
                        if (!narrow_overlap_is_legal(operand))
                            return make_trap(illegal_instruction{raw});
                        narrow_source_overlap = narrow_source_overlap ||
                                                overlaps_destination(operand);
                    }
                } else if constexpr (Form == arith_form::wv) {
                    if (!narrow_overlap_is_legal(operand))
                        return make_trap(illegal_instruction{raw});
                    narrow_source_overlap = overlaps_destination(operand);
                    const bool wide_narrow_source_overlap =
                        vs2 < operand + narrow_source_regs && operand < vs2 + dest_regs;
                    if (wide_narrow_source_overlap)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u)
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t scalar = [&] {
                    if constexpr (Form == arith_form::vf || Form == arith_form::wf)
                        return static_cast<std::uint64_t>(f::fp::value<32>::load(
                            c.f, static_cast<std::uint8_t>(operand)));
                    return std::uint64_t{0};
                }();
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0 || narrow_source_overlap;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0 || narrow_source_overlap;
                const auto sources = c.v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const auto a = wide_form
                                    ? vector::element(sources, vs2, i, 64u)
                                    : softfp::convert<32, 64>(static_cast<std::uint32_t>(
                                          vector::element(sources, vs2, i, 32u)));
                                const auto b = [&] {
                                    if constexpr (Form == arith_form::vv || Form == arith_form::wv)
                                        return softfp::convert<32, 64>(static_cast<std::uint32_t>(
                                            vector::element(sources, operand, i, 32u)));
                                    return softfp::convert<32, 64>(static_cast<std::uint32_t>(scalar));
                                }();
                                const auto result = Op == arith_op::add
                                    ? softfp::api<64>::add(a, b) : softfp::api<64>::sub(a, b);
                                vector::set_element(c.v, vd, i, 64u, result);
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                            }
                        }
                    });
                    if (vta) {
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <fused_op Op, arith_form Form>
        struct vf_widening_fused {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Op == fused_op::macc ? 0x3Cu :
                    (Op == fused_op::nmacc ? 0x3Du :
                     (Op == fused_op::msac ? 0x3Eu : 0x3Fu));
                constexpr unsigned funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});
                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew != 32u)
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 31u, vs1 = (raw >> 15) & 31u, vs2 = (raw >> 20) & 31u;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_memory_emul(vd, type, 64u) || !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(vs1, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && vs1 == 0))))
                    return make_trap(illegal_instruction{raw});
                const unsigned src_regs = type.lmul_num >= type.lmul_den ? type.lmul_num / type.lmul_den : 1u;
                const unsigned dest_num = type.lmul_num * 2u;
                const unsigned dest_regs = dest_num >= type.lmul_den ? dest_num / type.lmul_den : 1u;
                const auto overlaps = [&](unsigned source) {
                    return vd < source + src_regs && source < vd + dest_regs;
                };
                // vd is a wide accumulator source. A narrow vector source may
                // not share any of its registers because that would read one
                // register at both EEW=32 and EEW=64.
                if (overlaps(vs2) || (Form == arith_form::vv && overlaps(vs1)))
                    return make_trap(illegal_instruction{raw});
                const auto frm = static_cast<std::uint32_t>((c.f.fcsr >> 5) & 7u);
                if (frm > 4u) return make_trap(illegal_instruction{raw});
                const std::uint32_t scalar = [&] {
                    if constexpr (Form == arith_form::vf)
                        return f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(vs1));
                    return std::uint32_t{0};
                }();
                const auto vl = c.v.csr.vl, vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u);
                const bool vma = ((c.v.csr.vtype >> 7) & 1u);
                const auto sources = c.v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm || ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u);
                            if (active) {
                                const auto x32 = static_cast<std::uint32_t>(vector::element(sources, vs2, i, 32u));
                                const auto y32 = [&] {
                                    if constexpr (Form == arith_form::vv)
                                        return static_cast<std::uint32_t>(vector::element(sources, vs1, i, 32u));
                                    return scalar;
                                }();
                                const auto x = softfp::convert<32, 64>(x32);
                                const auto y = softfp::convert<32, 64>(y32);
                                const auto addend = vector::element(sources, vd, i, 64u);
                                constexpr bool neg_prod = Op == fused_op::nmacc || Op == fused_op::nmsac;
                                constexpr bool neg_add = Op == fused_op::nmacc || Op == fused_op::msac;
                                const auto result = softfp::api<64>::mul_add(
                                    x ^ (neg_prod ? 0x8000000000000000ull : 0ull), y,
                                    addend ^ (neg_add ? 0x8000000000000000ull : 0ull));
                                vector::set_element(c.v, vd, i, 64u, result);
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                            }
                        }
                    });
                    if (vta) for (std::uint64_t i = vl; i < type.vlmax; ++i)
                        vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <arith_form Form>
        struct vf_widening_multiply {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned expected_funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != 0x38u ||
                    ((raw >> 12) & 7u) != expected_funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew != 32u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_memory_emul(vd, type, 64u) ||
                    !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(vs1, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && vs1 == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned narrow_source_regs = type.lmul_num >= type.lmul_den
                    ? type.lmul_num / type.lmul_den : 1u;
                const unsigned dest_num = type.lmul_num * 2u;
                const unsigned dest_regs = dest_num >= type.lmul_den
                    ? dest_num / type.lmul_den : 1u;
                const auto source_overlap_is_legal = [&](unsigned source) {
                    const bool overlap = vd < source + narrow_source_regs &&
                                         source < vd + dest_regs;
                    return !overlap || (type.lmul_num >= type.lmul_den &&
                                        vd + dest_regs == source + narrow_source_regs);
                };
                const auto overlaps_destination = [&](unsigned source) {
                    return vd < source + narrow_source_regs &&
                           source < vd + dest_regs;
                };
                if (!source_overlap_is_legal(vs2) ||
                    (Form == arith_form::vv && !source_overlap_is_legal(vs1)))
                    return make_trap(illegal_instruction{raw});
                const bool narrow_source_overlap = overlaps_destination(vs2) ||
                    (Form == arith_form::vv && overlaps_destination(vs1));

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u)
                    return make_trap(illegal_instruction{raw});
                const std::uint64_t scalar = [&] {
                    if constexpr (Form == arith_form::vf)
                        return static_cast<std::uint64_t>(f::fp::value<32>::load(
                            c.f, static_cast<std::uint8_t>(vs1)));
                    return std::uint64_t{0};
                }();

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0 || narrow_source_overlap;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0 || narrow_source_overlap;
                const auto sources = c.v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const auto a = softfp::convert<32, 64>(static_cast<std::uint32_t>(
                                    vector::element(sources, vs2, i, 32u)));
                                const auto b = [&] {
                                    if constexpr (Form == arith_form::vv)
                                        return softfp::convert<32, 64>(static_cast<std::uint32_t>(
                                            vector::element(sources, vs1, i, 32u)));
                                    return softfp::convert<32, 64>(static_cast<std::uint32_t>(scalar));
                                }();
                                vector::set_element(c.v, vd, i, 64u, softfp::api<64>::mul(a, b));
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                            }
                        }
                    });
                    if (vta) {
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            vector::set_element(c.v, vd, i, 64u, vector::element_mask(64u));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <arith_op Op, arith_form Form>
        struct vf_arithmetic {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned expected_funct3 = Form == arith_form::vv ? 1u : 5u;
                constexpr unsigned expected_funct6 = Op == arith_op::add ? 0u :
                    (Op == arith_op::sub ? 2u :
                     (Op == arith_op::rsub ? 3u :
                      (Op == arith_op::mul ? 0x24u :
                       (Op == arith_op::div ? 0x20u : 0x21u))));
                if (((raw >> 26) & 0x3Fu) != expected_funct6 ||
                    ((raw >> 12) & 7u) != expected_funct3 ||
                    ((Op == arith_op::rsub || Op == arith_op::rdiv) && Form != arith_form::vf))
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u)
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == arith_form::vf) {
                    if (type.sew == 32u)
                        scalar = f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(operand));
                    else
                        scalar = f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(operand));
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                const auto sources = v;
                std::uint32_t flags = 0;

                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const std::uint64_t vector_src = vector::element(sources, vs2, i, type.sew);
                                const std::uint64_t other_src = [&]() {
                                    if constexpr (Form == arith_form::vv)
                                        return vector::element(sources, operand, i, type.sew);
                                    else
                                        return scalar;
                                }();
                                const std::uint64_t lhs =
                                    (Op == arith_op::rsub || Op == arith_op::rdiv) ? other_src : vector_src;
                                const std::uint64_t rhs = Op == arith_op::add ? other_src :
                                    ((Op == arith_op::rsub || Op == arith_op::rdiv) ? vector_src : other_src);
                                const std::uint64_t result = type.sew == 32u
                                    ? (Op == arith_op::add
                                        ? softfp::api<32>::add(static_cast<std::uint32_t>(lhs),
                                                              static_cast<std::uint32_t>(rhs))
                                        : (Op == arith_op::mul
                                            ? softfp::api<32>::mul(static_cast<std::uint32_t>(lhs),
                                                                  static_cast<std::uint32_t>(rhs))
                                            : ((Op == arith_op::div || Op == arith_op::rdiv)
                                                ? softfp::api<32>::div(static_cast<std::uint32_t>(lhs),
                                                                      static_cast<std::uint32_t>(rhs))
                                                : softfp::api<32>::sub(static_cast<std::uint32_t>(lhs),
                                                                      static_cast<std::uint32_t>(rhs)))))
                                    : (Op == arith_op::add
                                        ? softfp::api<64>::add(lhs, rhs)
                                        : (Op == arith_op::mul
                                            ? softfp::api<64>::mul(lhs, rhs)
                                            : ((Op == arith_op::div || Op == arith_op::rdiv)
                                                ? softfp::api<64>::div(lhs, rhs)
                                                : softfp::api<64>::sub(lhs, rhs))));
                                vector::set_element(v, vd, i, type.sew, result);
                            } else if (vma) {
                                vector::set_element(v, vd, i, type.sew,
                                                    vector::element_mask(type.sew));
                            }
                        }
                    });

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(v, vd, i, type.sew,
                                                vector::element_mask(type.sew));
                    }
                }

                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vfsqrt {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x13u ||
                    ((raw >> 12) & 7u) != 1u || ((raw >> 15) & 0x1Fu) != 0u)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (frm > 4u)
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(frm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const std::uint64_t value = vector::element(sources, vs2, i, type.sew);
                                const std::uint64_t result = type.sew == 32u
                                    ? softfp::api<32>::sqrt(static_cast<std::uint32_t>(value))
                                    : softfp::api<64>::sqrt(value);
                                vector::set_element(c.v, vd, i, type.sew, result);
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, type.sew,
                                                    vector::element_mask(type.sew));
                            }
                        }
                    });
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(c.v, vd, i, type.sew,
                                                vector::element_mask(type.sew));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <int Bits>
        struct vf_estimate_format;

        template <>
        struct vf_estimate_format<32> {
            static constexpr unsigned fraction_bits = 23;
            static constexpr unsigned exponent_bits = 8;
            static constexpr int bias = 127;
            static constexpr std::uint32_t exponent_mask = 0xFFu;
            static constexpr std::uint32_t fraction_mask = 0x7FFFFFu;
            static constexpr std::uint32_t sign_mask = 0x80000000u;
            static constexpr std::uint32_t canonical_nan = 0x7FC00000u;
            static constexpr std::array<std::uint8_t, 128> reciprocal = {
                127,125,123,121,119,117,116,114,112,110,109,107,105,104,102,100,
                99,97,96,94,93,91,90,88,87,85,84,83,81,80,79,77,
                76,75,74,72,71,70,69,68,66,65,64,63,62,61,60,59,
                58,57,56,55,54,53,52,51,50,49,48,47,46,45,44,43,
                42,41,40,40,39,38,37,36,35,35,34,33,32,31,31,30,
                29,28,28,27,26,25,25,24,23,23,22,21,21,20,19,19,
                18,17,17,16,15,15,14,14,13,12,12,11,11,10,9,9,
                8,8,7,7,6,5,5,4,4,3,3,2,2,1,1,0
            };
            static constexpr std::array<std::uint8_t, 128> reciprocal_sqrt = {
                52,51,50,48,47,46,44,43,42,41,40,39,38,36,35,34,
                33,32,31,30,30,29,28,27,26,25,24,23,23,22,21,20,
                19,19,18,17,16,16,15,14,14,13,12,12,11,10,10,9,
                9,8,7,7,6,6,5,4,4,3,3,2,2,1,1,0,
                127,125,123,121,119,118,116,114,113,111,109,108,106,105,103,102,
                100,99,97,96,95,93,92,91,90,88,87,86,85,84,83,82,
                80,79,78,77,76,75,74,73,72,71,70,70,69,68,67,66,
                65,64,63,63,62,61,60,59,59,58,57,56,56,55,54,53
            };
        };

        template <>
        struct vf_estimate_format<64> {
            static constexpr unsigned fraction_bits = 52;
            static constexpr unsigned exponent_bits = 11;
            static constexpr int bias = 1023;
            static constexpr std::uint64_t exponent_mask = 0x7FFull;
            static constexpr std::uint64_t fraction_mask = 0xFFFFFFFFFFFFFull;
            static constexpr std::uint64_t sign_mask = 0x8000000000000000ull;
            static constexpr std::uint64_t canonical_nan = 0x7FF8000000000000ull;
            static constexpr auto reciprocal = vf_estimate_format<32>::reciprocal;
            static constexpr auto reciprocal_sqrt = vf_estimate_format<32>::reciprocal_sqrt;
        };

        enum class vfunary1_op : std::uint8_t { reciprocal_sqrt, reciprocal, classify };

        template <int Bits>
        struct vf_unary_estimate_math {
            using format = vf_estimate_format<Bits>;
            using word = std::conditional_t<Bits == 32, std::uint32_t, std::uint64_t>;

            static constexpr unsigned exponent_max = (1u << format::exponent_bits) - 1u;

            static unsigned leading_zeroes(word fraction) noexcept {
                unsigned count = 0;
                const word leading = word{1} << (format::fraction_bits - 1u);
                while ((fraction & leading) == 0) {
                    fraction <<= 1;
                    ++count;
                }
                return count;
            }

            static std::uint16_t classify(word value) noexcept {
                const bool negative = (value & format::sign_mask) != 0;
                const word exponent = (value >> format::fraction_bits) & format::exponent_mask;
                const word fraction = value & format::fraction_mask;
                if (exponent == format::exponent_mask) {
                    if (fraction == 0)
                        return static_cast<std::uint16_t>(1u << (negative ? 0u : 7u));
                    const bool signaling = (fraction & (word{1} << (format::fraction_bits - 1u))) == 0;
                    return static_cast<std::uint16_t>(1u << (signaling ? 8u : 9u));
                }
                if (exponent == 0) {
                    if (fraction == 0)
                        return static_cast<std::uint16_t>(1u << (negative ? 3u : 4u));
                    return static_cast<std::uint16_t>(1u << (negative ? 2u : 5u));
                }
                return static_cast<std::uint16_t>(1u << (negative ? 1u : 6u));
            }

            template <vfunary1_op Op>
            static word apply(word value, unsigned frm, std::uint32_t& flags) noexcept {
                const bool negative = (value & format::sign_mask) != 0;
                const word exponent = (value >> format::fraction_bits) & format::exponent_mask;
                const word fraction = value & format::fraction_mask;
                const word inf_exponent = format::exponent_mask;
                const word sign = negative ? format::sign_mask : 0;

                if constexpr (Op == vfunary1_op::classify) {
                    return static_cast<word>(classify(value));
                }

                if (exponent == inf_exponent && fraction != 0) {
                    if ((fraction & (word{1} << (format::fraction_bits - 1u))) == 0)
                        flags |= 0x10u;
                    return format::canonical_nan;
                }

                if constexpr (Op == vfunary1_op::reciprocal_sqrt) {
                    if (negative && (exponent != 0 || fraction != 0)) {
                        flags |= 0x10u;
                        return format::canonical_nan;
                    }
                    if (exponent == inf_exponent)
                        return 0; // +infinity -> +0
                    if (exponent == 0 && fraction == 0) {
                        flags |= 0x08u;
                        return sign | (inf_exponent << format::fraction_bits);
                    }
                } else {
                    if (exponent == inf_exponent)
                        return sign; // signed infinity -> signed zero
                    if (exponent == 0 && fraction == 0) {
                        flags |= 0x08u;
                        return sign | (inf_exponent << format::fraction_bits);
                    }
                }

                int normalized_exponent;
                word normalized_fraction;
                if (exponent == 0) {
                    const unsigned zeros = leading_zeroes(fraction);
                    normalized_exponent = -static_cast<int>(zeros);
                    normalized_fraction = (fraction << (zeros + 1u)) & format::fraction_mask;
                } else {
                    normalized_exponent = static_cast<int>(exponent);
                    normalized_fraction = fraction;
                }

                if constexpr (Op == vfunary1_op::reciprocal) {
                    const int output_exponent = 2 * format::bias - 1 - normalized_exponent;
                    if (output_exponent > static_cast<int>(2 * format::bias)) {
                        flags |= 0x05u; // OF | NX
                        const bool to_infinity = frm == 0u || frm == 4u ||
                            (frm == 3u && !negative) || (frm == 2u && negative);
                        if (to_infinity)
                            return sign | (inf_exponent << format::fraction_bits);
                        return sign | ((inf_exponent - 1u) << format::fraction_bits) |
                            format::fraction_mask;
                    }

                    const unsigned index = static_cast<unsigned>(normalized_fraction >>
                        (format::fraction_bits - 7u));
                    const word output_fraction = static_cast<word>(format::reciprocal[index]) <<
                        (format::fraction_bits - 7u);
                    if (output_exponent <= 0) {
                        const unsigned shift = static_cast<unsigned>(1 - output_exponent);
                        const word significand = (word{1} << format::fraction_bits) | output_fraction;
                        return sign | (significand >> shift);
                    }
                    return sign | (static_cast<word>(output_exponent) << format::fraction_bits) |
                        output_fraction;
                } else {
                    const unsigned parity = static_cast<unsigned>((normalized_exponent % 2 + 2) % 2);
                    const unsigned index = (parity << 6) | static_cast<unsigned>(normalized_fraction >>
                        (format::fraction_bits - 6u));
                    const int output_exponent = (3 * format::bias - 1 - normalized_exponent) / 2;
                    const word output_fraction = static_cast<word>(format::reciprocal_sqrt[index]) <<
                        (format::fraction_bits - 7u);
                    return (static_cast<word>(output_exponent) << format::fraction_bits) |
                        output_fraction;
                }
            }
        };

        template <vfunary1_op Op, unsigned Subop>
        struct vf_unary1_estimate {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x13u ||
                    ((raw >> 12) & 7u) != 1u || ((raw >> 15) & 0x1Fu) != Subop)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                std::uint32_t frm = 0;
                if constexpr (Op == vfunary1_op::reciprocal) {
                    frm = (c.f.fcsr >> 5) & 7u;
                    if (frm > 4u)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    const auto execute_active = [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const std::uint64_t value = vector::element(sources, vs2, i, type.sew);
                                const std::uint64_t result = type.sew == 32u
                                    ? vf_unary_estimate_math<32>::template apply<Op>(
                                          static_cast<std::uint32_t>(value), frm, flags)
                                    : vf_unary_estimate_math<64>::template apply<Op>(value, frm, flags);
                                vector::set_element(c.v, vd, i, type.sew, result);
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, type.sew,
                                                    vector::element_mask(type.sew));
                            }
                        }
                    };
                    if constexpr (Op == vfunary1_op::reciprocal)
                        softfp::with_round(frm, execute_active);
                    else
                        execute_active();
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(c.v, vd, i, type.sew,
                                                vector::element_mask(type.sew));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vfrec7 = vf_unary1_estimate<vfunary1_op::reciprocal, 5>;
        using vfrsqrt7 = vf_unary1_estimate<vfunary1_op::reciprocal_sqrt, 4>;
        using vfclass = vf_unary1_estimate<vfunary1_op::classify, 16>;

        struct vfunary1_dispatch {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                switch ((raw >> 15) & 0x1Fu) {
                case 0: return vfsqrt::exec(c, mem, io, raw);
                case 4: return vfrsqrt7::exec(c, mem, io, raw);
                case 5: return vfrec7::exec(c, mem, io, raw);
                case 16: return vfclass::exec(c, mem, io, raw);
                default: return make_trap(illegal_instruction{raw});
                }
            }
        };

        template <bool Max, arith_form Form>
        struct vf_minmax {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Max ? 0x06u : 0x04u;
                constexpr unsigned funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != funct6 ||
                    ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == arith_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t scalar = [&] {
                    if constexpr (Form == arith_form::vf) {
                        if (type.sew == 32u)
                            return static_cast<std::uint64_t>(
                                f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(operand)));
                        return f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(operand));
                    }
                    return std::uint64_t{0};
                }();
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                std::uint32_t flags = 0;
                bool saw_snan = false;
                if (vstart < vl) {
                    flags = softfp::with_round(0, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const std::uint64_t a = vector::element(sources, vs2, i, type.sew);
                                const std::uint64_t b = [&] {
                                    if constexpr (Form == arith_form::vv)
                                        return vector::element(sources, operand, i, type.sew);
                                    return scalar;
                                }();
                                const std::uint64_t result = type.sew == 32u
                                    ? [&] {
                                        const auto x = static_cast<std::uint32_t>(a);
                                        const auto y = static_cast<std::uint32_t>(b);
                                        const bool xn = f::fp::is_nan<32>(x);
                                        const bool yn = f::fp::is_nan<32>(y);
                                        if (f::fp::is_snan<32>(x) || f::fp::is_snan<32>(y)) saw_snan = true;
                                        if (xn || yn) return static_cast<std::uint64_t>(
                                            xn && yn ? f::fp::value<32>::canonical : (xn ? y : x));
                                        const bool both_zero =
                                            (x & f::fp::value<32>::mag_mask) == 0 &&
                                            (y & f::fp::value<32>::mag_mask) == 0;
                                        if (both_zero)
                                            return static_cast<std::uint64_t>(
                                                Max ? ((x & f::fp::value<32>::sign_mask) ? y : x)
                                                    : ((x & f::fp::value<32>::sign_mask) ? x : y));
                                        if (x == y) return static_cast<std::uint64_t>(x);
                                        const bool less = softfp::api<32>::lt(x, y);
                                        return static_cast<std::uint64_t>((Max == less) ? y : x);
                                    }()
                                    : [&] {
                                        const bool xn = f::fp::is_nan<64>(a);
                                        const bool yn = f::fp::is_nan<64>(b);
                                        if (f::fp::is_snan<64>(a) || f::fp::is_snan<64>(b)) saw_snan = true;
                                        if (xn || yn)
                                            return xn && yn ? f::fp::value<64>::canonical : (xn ? b : a);
                                        const bool both_zero =
                                            (a & f::fp::value<64>::mag_mask) == 0 &&
                                            (b & f::fp::value<64>::mag_mask) == 0;
                                        if (both_zero)
                                            return Max ? ((a & f::fp::value<64>::sign_mask) ? b : a)
                                                       : ((a & f::fp::value<64>::sign_mask) ? a : b);
                                        if (a == b) return a;
                                        const bool less = softfp::api<64>::lt(a, b);
                                        return (Max == less) ? b : a;
                                    }();
                                vector::set_element(c.v, vd, i, type.sew, result);
                            } else if (vma) {
                                vector::set_element(c.v, vd, i, type.sew,
                                                    vector::element_mask(type.sew));
                            }
                        }
                    });
                    if (saw_snan) flags |= 0x10u;
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(c.v, vd, i, type.sew,
                                                vector::element_mask(type.sew));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        enum class compare_op : std::uint8_t { equal, not_equal, less_than, less_equal };

        template <compare_op Op, arith_form Form>
        struct compare {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned expected_funct6 = Op == compare_op::equal ? 0x18u :
                    (Op == compare_op::not_equal ? 0x1Cu :
                     (Op == compare_op::less_than ? 0x1Bu : 0x19u));
                constexpr unsigned expected_funct3 = Form == arith_form::vv ? 1u : 5u;
                if (((raw >> 26) & 0x3Fu) != expected_funct6 ||
                    ((raw >> 12) & 7u) != expected_funct3)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vs2, type) ||
                    (Form == arith_form::vv && !vector::valid_group(operand, type)) ||
                    (!vm && (vs2 == 0 ||
                             (Form == arith_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                // A mask destination may overlap the low-numbered register of a
                // wider source group, but not a later register in that group.
                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const auto reserved_overlap = [&](unsigned source) {
                    return vd > source && vd < source + group_regs;
                };
                if ((Form == arith_form::vv && reserved_overlap(operand)) ||
                    reserved_overlap(vs2))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t scalar = [&] {
                    if constexpr (Form == arith_form::vf) {
                        if (type.sew == 32u)
                            return static_cast<std::uint64_t>(
                                f::fp::value<32>::load(c.f, static_cast<std::uint8_t>(operand)));
                        return f::fp::value<64>::load(c.f, static_cast<std::uint8_t>(operand));
                    } else {
                        return std::uint64_t{0};
                    }
                }();

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                auto result = v.reg[vd];
                std::uint32_t flags = 0;
                if (vstart < vl) {
                    flags = softfp::with_round(0, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            bool bit = ((result[static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (active) {
                                const std::uint64_t lhs = vector::element(v, vs2, i, type.sew);
                                const std::uint64_t rhs = [&] {
                                    if constexpr (Form == arith_form::vv)
                                        return vector::element(v, operand, i, type.sew);
                                    else
                                        return scalar;
                                }();
                                if (type.sew == 32u) {
                                    const auto a = static_cast<std::uint32_t>(lhs);
                                    const auto b = static_cast<std::uint32_t>(rhs);
                                    if constexpr (Op == compare_op::equal)
                                        bit = softfp::api<32>::eq(a, b);
                                    else if constexpr (Op == compare_op::not_equal)
                                        bit = !softfp::api<32>::eq(a, b);
                                    else if constexpr (Op == compare_op::less_than)
                                        bit = softfp::api<32>::lt(a, b);
                                    else
                                        bit = softfp::api<32>::le(a, b);
                                } else {
                                    if constexpr (Op == compare_op::equal)
                                        bit = softfp::api<64>::eq(lhs, rhs);
                                    else if constexpr (Op == compare_op::not_equal)
                                        bit = !softfp::api<64>::eq(lhs, rhs);
                                    else if constexpr (Op == compare_op::less_than)
                                        bit = softfp::api<64>::lt(lhs, rhs);
                                    else
                                        bit = softfp::api<64>::le(lhs, rhs);
                                }
                            } else if (vma) {
                                bit = true;
                            }

                            const std::uint64_t bit_mask = std::uint64_t{1} << (i % 64);
                            auto& word = result[static_cast<unsigned>(i / 64)];
                            word = bit ? (word | bit_mask) : (word & ~bit_mask);
                        }
                    });
                    // Mask-producing comparisons are always tail-agnostic.
                    for (std::uint64_t i = vl; i < type.vlmax; ++i)
                        result[static_cast<unsigned>(i / 64)] |=
                            std::uint64_t{1} << (i % 64);
                    v.reg[vd] = result;
                }

                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <class Regs>
        struct has_zvfhmin : std::false_type {};

        template <class... Ext>
        struct has_zvfhmin<::cvm2::detail::reg::bank<Ext...>>
            : std::bool_constant<(std::is_same_v<::cvm2::isa::zvfhmin, Ext> || ...)> {};

        template <class Regs>
        struct has_d : std::false_type {};

        template <class... Ext>
        struct has_d<::cvm2::detail::reg::bank<Ext...>>
            : std::bool_constant<(std::is_same_v<::cvm2::isa::d, Ext> || ...)> {};

        template <bool Widen>
        struct convert_f_f {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const unsigned subop = (raw >> 15) & 0x1Fu;
                const bool round_odd = !Widen && subop == 0x15u;
                if (((raw >> 26) & 0x3Fu) != 0x12u ||
                    ((raw >> 12) & 7u) != 1u ||
                    (Widen ? subop != 0x0Cu : (subop != 0x14u && subop != 0x15u)))
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 16u && type.sew != 32u))
                    return make_trap(illegal_instruction{raw});
                if (type.sew == 16u) {
                    if constexpr (!has_zvfhmin<Regs>::value)
                        return make_trap(illegal_instruction{raw});
                    // Zvfhmin defines the binary32<->binary16 conversion
                    // forms, but not the separate round-to-odd narrowing form.
                    if (round_odd)
                        return make_trap(illegal_instruction{raw});
                } else {
                    if constexpr (!has_d<Regs>::value)
                        return make_trap(illegal_instruction{raw});
                }

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                const unsigned source_eew = Widen ? type.sew : type.sew * 2u;
                const unsigned dest_eew = Widen ? type.sew * 2u : type.sew;
                if (!vector::valid_memory_emul(vs2, type, source_eew) ||
                    !vector::valid_memory_emul(vd, type, dest_eew) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned source_num = type.lmul_num * source_eew;
                const unsigned source_den = type.lmul_den * type.sew;
                const unsigned dest_num = type.lmul_num * dest_eew;
                const unsigned dest_den = type.lmul_den * type.sew;
                const unsigned source_regs = source_num >= source_den
                    ? source_num / source_den : 1u;
                const unsigned dest_regs = dest_num >= dest_den
                    ? dest_num / dest_den : 1u;
                const bool overlap = vd < vs2 + source_regs && vs2 < vd + dest_regs;
                if constexpr (Widen) {
                    // Widening overlap is legal only in the high part of vd's
                    // group, with an integral source EMUL of at least one.
                    if (overlap && !(source_num >= source_den &&
                                     vd + dest_regs == vs2 + source_regs))
                        return make_trap(illegal_instruction{raw});
                } else {
                    // Narrowing may overlap only when both groups start at vd.
                    if (overlap && vd != vs2)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint32_t frm = (c.f.fcsr >> 5) & 7u;
                if (!round_odd && frm > 4u)
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0 || (!Widen && overlap);
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0 || (!Widen && overlap);
                std::array<std::uint64_t, ::cvm2::detail::reg::vector_vlen_bits> source{};
                for (std::uint64_t i = vstart; i < vl; ++i)
                    source[static_cast<std::size_t>(i)] =
                        vector::element(c.v, vs2, i, source_eew);

                const auto convert_lanes = [&] {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                vector::set_element(c.v, vd, i, dest_eew,
                                                    vector::element_mask(dest_eew));
                            continue;
                        }

                        const std::uint64_t input = source[static_cast<std::size_t>(i)];
                        std::uint64_t result = 0;
                        if constexpr (Widen) {
                            if (type.sew == 16u) {
                                const auto half = static_cast<std::uint16_t>(input);
                                result = softfp::convert<16, 32>(half);
                                if (f::fp::is_nan<16>(half))
                                    result = f::fp::value<32>::canonical;
                            } else {
                                const auto single = static_cast<std::uint32_t>(input);
                                result = softfp::convert<32, 64>(single);
                                if (f::fp::is_nan<32>(single))
                                    result = f::fp::value<64>::canonical;
                            }
                        } else {
                            if (type.sew == 16u) {
                                const auto single = static_cast<std::uint32_t>(input);
                                result = softfp::convert<32, 16>(single);
                                if (f::fp::is_nan<32>(single))
                                    result = f::fp::value<16>::canonical;
                            } else {
                                result = softfp::convert<64, 32>(input);
                                if (f::fp::is_nan<64>(input))
                                    result = f::fp::value<32>::canonical;
                            }
                        }
                        vector::set_element(c.v, vd, i, dest_eew, result);
                    }
                };
                const std::uint32_t flags = round_odd ? softfp::with_round_odd(convert_lanes)
                                                      : softfp::with_round(frm, convert_lanes);
                c.f.fcsr |= flags;

                if (vstart < vl && vta) {
                    const std::uint64_t tail_end = std::max(
                        type.vlmax,
                        static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / dest_eew));
                    for (std::uint64_t i = vl; i < tail_end; ++i)
                        vector::set_element(c.v, vd, i, dest_eew, vector::element_mask(dest_eew));
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <unsigned Selector>
        struct convert_int_fp {
            static constexpr bool widen       = Selector >= 8 && Selector <= 15;
            static constexpr bool to_int      = Selector == 8 || Selector == 9 || Selector == 14 || Selector == 15 || Selector == 16 || Selector == 17 || Selector == 22 || Selector == 23;
            static constexpr bool unsigned_op = Selector == 8 || Selector == 10 || Selector == 14 || Selector == 16 || Selector == 18 || Selector == 22;
            static constexpr bool rtz         = Selector == 14 || Selector == 15 || Selector == 22 || Selector == 23;
            struct int_result {
                std::uint64_t bits;
                bool          narrow_invalid;
            };

            template <int FpBits, int IntBits, bool Unsigned>
            static int_result float_to_int(std::uint64_t input, std::uint32_t rm) {
                std::uint64_t result = 0;
                if constexpr (FpBits == 32) {
                    const auto f = static_cast<std::uint32_t>(input);
                    if constexpr (IntBits == 16 || IntBits == 32) {
                        if constexpr (Unsigned)
                            result = softfp::api<32>::to_int<std::uint32_t>(f, rm);
                        else
                            result = static_cast<std::uint32_t>(softfp::api<32>::to_int<std::int32_t>(f, rm));
                    } else {
                        if constexpr (Unsigned)
                            result = softfp::api<32>::to_int<std::uint64_t>(f, rm);
                        else
                            result = static_cast<std::uint64_t>(softfp::api<32>::to_int<std::int64_t>(f, rm));
                    }
                } else {
                    if constexpr (IntBits == 32) {
                        if constexpr (Unsigned)
                            result = static_cast<std::uint32_t>(softfp::api<64>::to_int<std::uint32_t>(input, rm));
                        else
                            result = static_cast<std::uint32_t>(softfp::api<64>::to_int<std::int32_t>(input, rm));
                    } else {
                        if constexpr (Unsigned)
                            result = softfp::api<64>::to_int<std::uint64_t>(input, rm);
                        else
                            result = static_cast<std::uint64_t>(softfp::api<64>::to_int<std::int64_t>(input, rm));
                    }
                }
                if constexpr (IntBits == 16) {
                    bool invalid;
                    if constexpr (Unsigned) {
                        invalid = result > 0xFFFFu;
                        if (invalid)
                            result = 0xFFFFu;
                    } else {
                        const auto x = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(result));
                        invalid      = x < -32768 || x > 32767;
                        if (invalid)
                            result = x < 0 ? 0xFFFF8000u : 0x7FFFu;
                    }
                    return {result, invalid};
                }
                return {result, false};
            }

            template <int IntBits, int FpBits, bool Unsigned>
            static std::uint64_t int_to_float(std::uint64_t input) {
                if constexpr (FpBits == 32) {
                    if constexpr (IntBits == 16) {
                        if constexpr (Unsigned)
                            return softfp::api<32>::from_int(static_cast<std::uint16_t>(input));
                        else
                            return softfp::api<32>::from_int(static_cast<std::int16_t>(input));
                    } else if constexpr (IntBits == 32) {
                        if constexpr (Unsigned)
                            return softfp::api<32>::from_int(static_cast<std::uint32_t>(input));
                        else
                            return softfp::api<32>::from_int(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(input)));
                    } else {
                        if constexpr (Unsigned)
                            return softfp::api<32>::from_int(input);
                        else
                            return softfp::api<32>::from_int(std::bit_cast<std::int64_t>(input));
                    }
                } else {
                    if constexpr (IntBits == 16) {
                        if constexpr (Unsigned)
                            return softfp::api<64>::from_int(static_cast<std::uint16_t>(input));
                        else
                            return softfp::api<64>::from_int(static_cast<std::int16_t>(input));
                    } else if constexpr (IntBits == 32) {
                        if constexpr (Unsigned)
                            return softfp::api<64>::from_int(static_cast<std::uint32_t>(input));
                        else
                            return softfp::api<64>::from_int(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(input)));
                    } else {
                        if constexpr (Unsigned)
                            return softfp::api<64>::from_int(input);
                        else
                            return softfp::api<64>::from_int(std::bit_cast<std::int64_t>(input));
                    }
                }
                return 0;
            }

            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x12u || ((raw >> 12) & 7u) != 1u || ((raw >> 15) & 0x1Fu) != Selector)
                    return make_trap(illegal_instruction{raw});
                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) || (type.sew != 16u && type.sew != 32u))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 31u, vs2 = (raw >> 20) & 31u;
                const bool     vm      = ((raw >> 25) & 1u) != 0;
                const unsigned src_eew = widen ? type.sew : type.sew * 2u, dst_eew = widen ? type.sew * 2u : type.sew;
                if (!vector::valid_memory_emul(vs2, type, src_eew) || !vector::valid_memory_emul(vd, type, dst_eew) || (!vm && (vs2 == 0 || vd == 0)))
                    return make_trap(illegal_instruction{raw});
                const unsigned sn = type.lmul_num * src_eew, sd = type.lmul_den * type.sew, dn = type.lmul_num * dst_eew, dd = type.lmul_den * type.sew;
                const unsigned sr = sn >= sd ? sn / sd : 1u, dr = dn >= dd ? dn / dd : 1u;
                const bool     overlap = vd < vs2 + sr && vs2 < vd + dr;
                if constexpr (widen) {
                    if (overlap && !(sn >= sd && vd + dr == vs2 + sr))
                        return make_trap(illegal_instruction{raw});
                } else if (overlap && vd != vs2)
                    return make_trap(illegal_instruction{raw});
                // Zvfhmin does not add integer<->FP16 conversions; full Zvfh is not modeled.
                const unsigned fp_eew = to_int ? src_eew : dst_eew;
                if (fp_eew == 16u || (fp_eew == 64u && !has_d<Regs>::value))
                    return make_trap(illegal_instruction{raw});
                const auto frm = (c.f.fcsr >> 5) & 7u;
                if (!rtz && frm > 4u)
                    return make_trap(illegal_instruction{raw});
                const auto    rm      = rtz ? 1u : frm;
                const auto    sources = c.v;
                const auto    vl = c.v.csr.vl, vstart = c.v.csr.vstart;
                const bool    vta = ((c.v.csr.vtype >> 6) & 1u) != 0 || (!widen && overlap);
                const bool    vma = ((c.v.csr.vtype >> 7) & 1u) != 0 || (!widen && overlap);
                std::uint32_t accrued_flags = 0;
                if (vstart < vl)
                    accrued_flags = softfp::with_round(rm, [&] {
                        std::uint32_t lane_flags = 0;
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm || ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (!active) {
                                if (vma)
                                    vector::set_element(c.v, vd, i, dst_eew, vector::element_mask(dst_eew));
                                continue;
                            }
                            softfloat_exceptionFlags     = 0;
                            const auto    input          = vector::element(sources, vs2, i, src_eew);
                            std::uint64_t result         = 0;
                            bool          narrow_invalid = false;
                            if constexpr (to_int) {
                                int_result cv{};
                                if constexpr (widen) {
                                    if (type.sew == 16)
                                        cv = float_to_int<32, 32, unsigned_op>(input, rm);
                                    else
                                        cv = float_to_int<32, 64, unsigned_op>(input, rm);
                                } else {
                                    if (type.sew == 16)
                                        cv = float_to_int<32, 16, unsigned_op>(input, rm);
                                    else
                                        cv = float_to_int<64, 32, unsigned_op>(input, rm);
                                }
                                result         = cv.bits;
                                narrow_invalid = cv.narrow_invalid;
                            } else {
                                if constexpr (widen) {
                                    if (type.sew == 16)
                                        result = int_to_float<16, 32, unsigned_op>(input);
                                    else
                                        result = int_to_float<32, 64, unsigned_op>(input);
                                } else {
                                    if (type.sew == 16)
                                        result = int_to_float<32, 16, unsigned_op>(input);
                                    else
                                        result = int_to_float<64, 32, unsigned_op>(input);
                                }
                            }
                            auto this_flags = static_cast<std::uint32_t>(softfloat_exceptionFlags) & softfp::flags_mask;
                            if (narrow_invalid) {
                                this_flags &= ~static_cast<std::uint32_t>(softfloat_flag_inexact);
                                this_flags |= softfloat_flag_invalid;
                            }
                            lane_flags |= this_flags;
                            softfloat_exceptionFlags = static_cast<std::uint_fast8_t>(lane_flags);
                            vector::set_element(c.v, vd, i, dst_eew, result);
                        }
                    });
                c.f.fcsr |= accrued_flags;
                if (vstart < vl && vta) {
                    const auto end = std::max(type.vlmax, static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / dst_eew));
                    for (std::uint64_t i = vl; i < end; ++i)
                        vector::set_element(c.v, vd, i, dst_eew, vector::element_mask(dst_eew));
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        enum class numeric_conversion : std::uint8_t {
            xu_from_f,
            x_from_f,
            rtz_xu_from_f,
            rtz_x_from_f,
            f_from_xu,
            f_from_x
        };

        template <numeric_conversion Op>
        struct convert_numeric {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned subop = Op == numeric_conversion::xu_from_f ? 0u : (Op == numeric_conversion::x_from_f ? 1u : (Op == numeric_conversion::f_from_xu ? 2u : (Op == numeric_conversion::f_from_x ? 3u : (Op == numeric_conversion::rtz_xu_from_f ? 6u : 7u))));
                if (((raw >> 26) & 0x3Fu) != 0x12u || ((raw >> 12) & 7u) != 1u ||
                    ((raw >> 15) & 0x1Fu) != subop)
                    return make_trap(illegal_instruction{raw});

                vector::decoded_vtype type{};
                if (!vector::decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    (type.sew != 32u && type.sew != 64u))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd  = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool     vm  = ((raw >> 25) & 1u) != 0;
                if (!vector::valid_group(vd, type) || !vector::valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint32_t frm      = (c.f.fcsr >> 5) & 7u;
                constexpr bool      uses_frm = Op != numeric_conversion::rtz_xu_from_f &&
                                          Op != numeric_conversion::rtz_x_from_f;
                if constexpr (uses_frm) {
                    if (frm > 4u)
                        return make_trap(illegal_instruction{raw});
                }
                const std::uint32_t rm      = uses_frm ? frm : 1u;
                const std::uint64_t vl      = c.v.csr.vl;
                const std::uint64_t vstart  = c.v.csr.vstart;
                const bool          vta     = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool          vma     = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto          sources = c.v;
                std::uint32_t       flags   = 0;

                if (vstart < vl) {
                    flags = softfp::with_round(rm, [&] {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const bool active = vm ||
                                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            if (!active) {
                                if (vma)
                                    vector::set_element(c.v, vd, i, type.sew, vector::element_mask(type.sew));
                                continue;
                            }
                            const std::uint64_t src    = vector::element(sources, vs2, i, type.sew);
                            std::uint64_t       result = 0;
                            if constexpr (Op == numeric_conversion::xu_from_f ||
                                          Op == numeric_conversion::rtz_xu_from_f) {
                                result = type.sew == 32u
                                             ? softfp::api<32>::to_int<std::uint32_t>(
                                                   static_cast<std::uint32_t>(src),
                                                   rm)
                                             : softfp::api<64>::to_int<std::uint64_t>(src, rm);
                            } else if constexpr (Op == numeric_conversion::x_from_f ||
                                                 Op == numeric_conversion::rtz_x_from_f) {
                                result = type.sew == 32u
                                             ? static_cast<std::uint32_t>(softfp::api<32>::to_int<std::int32_t>(
                                                   static_cast<std::uint32_t>(src),
                                                   rm))
                                             : std::bit_cast<std::uint64_t>(
                                                   softfp::api<64>::to_int<std::int64_t>(src, rm));
                            } else if constexpr (Op == numeric_conversion::f_from_xu) {
                                result = type.sew == 32u
                                             ? softfp::api<32>::from_int(static_cast<std::uint32_t>(src))
                                             : softfp::api<64>::from_int(src);
                            } else {
                                result = type.sew == 32u
                                             ? softfp::api<32>::from_int(std::bit_cast<std::int32_t>(
                                                   static_cast<std::uint32_t>(src)))
                                             : softfp::api<64>::from_int(std::bit_cast<std::int64_t>(src));
                            }
                            vector::set_element(c.v, vd, i, type.sew, result);
                        }
                    });
                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            vector::set_element(c.v, vd, i, type.sew, vector::element_mask(type.sew));
                    }
                }
                c.f.fcsr |= flags;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const unsigned subop = (raw >> 15) & 0x1Fu;
                switch (subop) {
                case 0:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::xu_from_f>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 1:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::x_from_f>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 2:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::f_from_xu>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 3:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::f_from_x>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 6:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::rtz_xu_from_f>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 7:
                    if constexpr (has_d<Regs>::value)
                        return convert_numeric<numeric_conversion::rtz_x_from_f>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 8:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<8>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 9:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<9>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 10:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<10>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 11:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<11>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 14:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<14>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 15:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<15>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 16:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<16>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 17:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<17>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 18:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<18>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 19:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<19>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 22:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<22>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 23:
                    if constexpr (has_d<Regs>::value)
                        return convert_int_fp<23>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 0x0C:
                    if constexpr (has_zvfhmin<Regs>::value || has_d<Regs>::value)
                        return convert_f_f<true>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 0x14:
                    if constexpr (has_zvfhmin<Regs>::value || has_d<Regs>::value)
                        return convert_f_f<false>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                case 0x15:
                    if constexpr (has_zvfhmin<Regs>::value || has_d<Regs>::value)
                        return convert_f_f<false>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                    break;
                default: break;
                }
                return make_trap(illegal_instruction{raw});
            }
        };

    } // namespace vector_float

    inline constexpr auto vector_float_set = merge(
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::macc, vector_float::arith_form::vv>, inst_info{0x57, 0x1, 0x78, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::macc, vector_float::arith_form::vf>, inst_info{0x57, 0x5, 0x78, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::nmacc, vector_float::arith_form::vv>, inst_info{0x57, 0x1, 0x7A, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::nmacc, vector_float::arith_form::vf>, inst_info{0x57, 0x5, 0x7A, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::msac, vector_float::arith_form::vv>, inst_info{0x57, 0x1, 0x7C, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::msac, vector_float::arith_form::vf>, inst_info{0x57, 0x5, 0x7C, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::nmsac, vector_float::arith_form::vv>, inst_info{0x57, 0x1, 0x7E, 0x7E}>(),
        register_function<vector_float::vf_widening_fused<vector_float::fused_op::nmsac, vector_float::arith_form::vf>, inst_info{0x57, 0x5, 0x7E, 0x7E}>(),
        register_function<vector_float::vf_widening_multiply<vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x70, 0x7E}>(),
        register_function<vector_float::vf_widening_multiply<vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x70, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::add,
                                                                      vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x60, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::add,
                                                                      vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x60, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::sub,
                                                                      vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x64, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::sub,
                                                                      vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x64, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::add,
                                                                      vector_float::arith_form::wv>,
                          inst_info{0x57, 0x1, 0x68, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::add,
                                                                      vector_float::arith_form::wf>,
                          inst_info{0x57, 0x5, 0x68, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::sub,
                                                                      vector_float::arith_form::wv>,
                          inst_info{0x57, 0x1, 0x6C, 0x7E}>(),
        register_function<vector_float::vf_widening_arithmetic<vector_float::arith_op::sub,
                                                                      vector_float::arith_form::wf>,
                          inst_info{0x57, 0x5, 0x6C, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::add,
                                                            vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x00, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::add,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x00, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::sub,
                                                            vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x04, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::sub,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x04, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::rsub,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x06, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::mul,
                                                            vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x48, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::mul,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x48, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::div,
                                                            vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x40, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::div,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x40, 0x7E}>(),
        register_function<vector_float::vf_arithmetic<vector_float::arith_op::rdiv,
                                                            vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x42, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::macc, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x58, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::macc, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x58, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmacc, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x5A, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmacc, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x5A, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::msac, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x5C, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::msac, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x5C, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmsac, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x5E, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmsac, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x5E, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::madd, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x50, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::madd, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x50, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmadd, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x52, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmadd, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x52, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::msub, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x54, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::msub, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x54, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmsub, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x56, 0x7E}>(),
        register_function<vector_float::vf_fused<vector_float::fused_op::nmsub, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x56, 0x7E}>(),
        register_function<vector_float::dispatcher,
                          inst_info{0x57, 0x1, 0x24},
                          inst_info{0x57, 0x1, 0x25}>(),
        register_function<vector_float::vfredsum<0x03>,
                          inst_info{0x57, 0x1, 0x06, 0x7E}>(),
        register_function<vector_float::vfredsum<0x01>,
                          inst_info{0x57, 0x1, 0x02, 0x7E}>(),
        register_function<vector_float::vfwredsum<0x33>,
                          inst_info{0x57, 0x1, 0x66, 0x7E}>(),
        register_function<vector_float::vfwredsum<0x31>,
                          inst_info{0x57, 0x1, 0x62, 0x7E}>(),
        register_function<vector_float::vfredminmax<false>,
                          inst_info{0x57, 0x1, 0x0A, 0x7E}>(),
        register_function<vector_float::vfredminmax<true>,
                          inst_info{0x57, 0x1, 0x0E, 0x7E}>(),
        register_function<vector_float::vf_scalar_move<true>,
                          inst_info{0x57, 0x1, 0x20, 0x7E}>(),
        register_function<vector_float::vf_scalar_move<false>,
                          inst_info{0x57, 0x5, 0x20, 0x7E}>(),
        register_function<vector_float::vf_broadcast,
                          inst_info{0x57, 0x5, 0x2E, 0x7E}>(),
        register_function<vector_float::vf_slide1<vector_float::slide1_kind::up>,
                          inst_info{0x57, 0x5, 0x1C, 0x7E}>(),
        register_function<vector_float::vf_slide1<vector_float::slide1_kind::down>,
                          inst_info{0x57, 0x5, 0x1E, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::copy,
                                                       vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x10, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::copy,
                                                       vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x10, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::negate,
                                                       vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x12, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::negate,
                                                       vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x12, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::xor_,
                                                       vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x14, 0x7E}>(),
        register_function<vector_float::vf_sign_inject<vector_float::sign_inject_op::xor_,
                                                       vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x14, 0x7E}>(),
        register_function<vector_float::vf_minmax<false, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x08, 0x7E}>(),
        register_function<vector_float::vf_minmax<false, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x08, 0x7E}>(),
        register_function<vector_float::vf_minmax<true, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x0C, 0x7E}>(),
        register_function<vector_float::vf_minmax<true, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x0C, 0x7E}>(),
        register_function<vector_float::vfunary1_dispatch,
                          inst_info{0x57, 0x1, 0x26, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::equal, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x30, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::equal, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x30, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::not_equal, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x38, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::not_equal, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x38, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::less_than, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x36, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::less_than, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x36, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::less_equal, vector_float::arith_form::vv>,
                          inst_info{0x57, 0x1, 0x32, 0x7E}>(),
        register_function<vector_float::compare<vector_float::compare_op::less_equal, vector_float::arith_form::vf>,
                          inst_info{0x57, 0x5, 0x32, 0x7E}>());

    inline constexpr auto zvfhmin_vector_set = merge(
        register_function<vector_float::dispatcher,
                          inst_info{0x57, 0x1, 0x24, 0x7E}>());

    template <>
    struct vector_float_set_holder<true> {
        static constexpr auto value = with_fp_state_guard(with_vector_state_guard(vector_float_set));
    };

    template <>
    struct zvfhmin_vector_set_holder<true, false> {
        static constexpr auto value = with_fp_state_guard(with_vector_state_guard(zvfhmin_vector_set));
    };

    template <>
    struct zvfhmin_vector_set_holder<true, true> {
        static constexpr auto value = bundle<>{};
    };

} // namespace cvm2::detail::exec
