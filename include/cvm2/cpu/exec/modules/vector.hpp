#pragma once

/// RVV 1.0 configuration instructions and integer vector operations.
/// These handlers enter the dispatch table only through isa::v.

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <type_traits>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/cpu/exec/modules/vector_fixed_multiply.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/vector.hpp"

namespace cvm2::detail::exec {

    namespace vector {

        inline constexpr std::uint32_t opcode = 0x57;

        inline constexpr fixed_product<64> multiply_fixed_for_sew(
            unsigned sew, std::uint64_t a, std::uint64_t b) noexcept {
            switch (sew) {
            case 8: {
                const auto product = multiply_fixed<8>(a, b);
                return {product.low, product.high};
            }
            case 16: {
                const auto product = multiply_fixed<16>(a, b);
                return {product.low, product.high};
            }
            case 32: {
                const auto product = multiply_fixed<32>(a, b);
                return {product.low, product.high};
            }
            default: return multiply_fixed<64>(a, b);
            }
        }

        template <bool SignedA, bool SignedB>
        inline constexpr std::uint64_t multiply_fixed_widening(
            unsigned sew, std::uint64_t a, std::uint64_t b) noexcept {
            const auto product = multiply_fixed_for_sew(sew, a, b);
            std::uint64_t result = product.low;
            if constexpr (SignedA) {
                const std::uint64_t sign_mask =
                    std::uint64_t{0} - ((a >> (sew - 1u)) & 1u);
                result -= (b << sew) & sign_mask;
            }
            if constexpr (SignedB) {
                const std::uint64_t sign_mask =
                    std::uint64_t{0} - ((b >> (sew - 1u)) & 1u);
                result -= (a << sew) & sign_mask;
            }
            const unsigned wide_sew = sew * 2u;
            const std::uint64_t wide_mask = wide_sew == 64u
                ? ~std::uint64_t{0} : (std::uint64_t{1} << wide_sew) - 1u;
            return result & wide_mask;
        }

        struct config {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint32_t top = raw >> 30;
                std::uint64_t avl = 0;
                std::uint64_t requested_vtype = 0;

                if ((raw & 0x8000'0000u) == 0) { // vsetvli: bit 30 remains part of vtypei
                    const std::uint8_t rd = static_cast<std::uint8_t>((raw >> 7) & 0x1F);
                    const std::uint8_t rs1 = static_cast<std::uint8_t>((raw >> 15) & 0x1F);
                    requested_vtype = (raw >> 20) & 0x7FFu;
                    if (rs1 != 0)
                        avl = c.x.ld(rs1);
                    else if (rd == 0)
                        avl = c.v.csr.vl;
                    else
                        avl = ~std::uint64_t{0};
                    if (rd == 0 && rs1 == 0 && reserved_preserve_vl_form<Regs>(c, requested_vtype))
                        return make_trap(illegal_instruction{raw});
                    return apply(c, rd, avl, requested_vtype);
                }

                if (top == 3) { // vsetivli
                    const std::uint8_t rd = static_cast<std::uint8_t>((raw >> 7) & 0x1F);
                    avl = (raw >> 15) & 0x1F;
                    requested_vtype = (raw >> 20) & 0x3FFu;
                    return apply(c, rd, avl, requested_vtype);
                }

                if (top == 2 && (raw & 0xFE00'0000u) == 0x8000'0000u) { // vsetvl
                    const std::uint8_t rd = static_cast<std::uint8_t>((raw >> 7) & 0x1F);
                    const std::uint8_t rs1 = static_cast<std::uint8_t>((raw >> 15) & 0x1F);
                    const std::uint8_t rs2 = static_cast<std::uint8_t>((raw >> 20) & 0x1F);
                    requested_vtype = c.x.ld(rs2);
                    if (rs1 != 0)
                        avl = c.x.ld(rs1);
                    else if (rd == 0)
                        avl = c.v.csr.vl;
                    else
                        avl = ~std::uint64_t{0};
                    if (rd == 0 && rs1 == 0 && reserved_preserve_vl_form<Regs>(c, requested_vtype))
                        return make_trap(illegal_instruction{raw});
                    return apply(c, rd, avl, requested_vtype);
                }

                return make_trap(illegal_instruction{raw});
            }

        private:
            template <class Regs>
            static bool reserved_preserve_vl_form(const Regs& c, std::uint64_t requested_vtype) noexcept {
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                constexpr std::uint64_t vill = std::uint64_t{1} << (xlen - 1);
                if ((c.v.csr.vtype & vill) != 0)
                    return true;

                std::uint64_t old_vlmax = 0;
                std::uint64_t new_vlmax = 0;
                return !vlmax_of<Regs>(c.v.csr.vtype, old_vlmax) ||
                       (vlmax_of<Regs>(requested_vtype, new_vlmax) && old_vlmax != new_vlmax);
            }

            template <class Regs>
            static constexpr bool vlmax_of(std::uint64_t vtype, std::uint64_t& vlmax) noexcept {
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                const std::uint64_t vill = std::uint64_t{1} << (xlen - 1);
                if ((vtype & vill) != 0 || (vtype & ~(std::uint64_t{0xFF})) != 0)
                    return false;

                const unsigned lmul = static_cast<unsigned>(vtype & 7);
                const unsigned sew_code = static_cast<unsigned>((vtype >> 3) & 7);
                if (lmul == 4 || sew_code > 3)
                    return false;

                const unsigned sew = 8u << sew_code;
                unsigned lmul_num = 1;
                unsigned lmul_den = 1;
                if (lmul <= 3)
                    lmul_num = 1u << lmul;
                else
                    lmul_den = 1u << (8u - lmul);

                if (sew * lmul_den > ::cvm2::detail::reg::vector_elen_bits * lmul_num)
                    return false;

                const std::uint64_t numerator =
                    static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits) * lmul_num;
                const std::uint64_t denominator =
                    static_cast<std::uint64_t>(sew) * lmul_den;
                if (denominator == 0 || numerator < denominator || numerator % denominator != 0)
                    return false;
                vlmax = numerator / denominator;
                return true;
            }

            template <class Regs>
            static trap_ptr apply(Regs& c, std::uint8_t rd, std::uint64_t avl,
                                  std::uint64_t requested_vtype) {
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                constexpr std::uint64_t vill = std::uint64_t{1} << (xlen - 1);
                std::uint64_t vlmax = 0;
                std::uint64_t new_vl = 0;
                std::uint64_t new_vtype = requested_vtype;

                if (!vlmax_of<Regs>(requested_vtype, vlmax))
                    new_vtype = vill;
                else
                    new_vl = avl < vlmax ? avl : vlmax;

                c.v.csr.vtype = new_vtype;
                c.v.csr.vl = new_vl;
                c.v.csr.vstart = 0;
                if (rd != 0)
                    c.x.st(rd, static_cast<xreg_t<Regs>>(new_vl));
                c.pc += 4;
                return nullptr;
            }
        };

        struct decoded_vtype {
            unsigned sew = 0;
            unsigned lmul_num = 1;
            unsigned lmul_den = 1;
            std::uint64_t vlmax = 0;
        };

        template <class Regs>
        constexpr bool decode_vtype(std::uint64_t bits, decoded_vtype& out) noexcept {
            constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
            if ((bits & (std::uint64_t{1} << (xlen - 1))) != 0 ||
                (bits & ~std::uint64_t{0xFF}) != 0)
                return false;

            const unsigned lmul = static_cast<unsigned>(bits & 7);
            const unsigned sew_code = static_cast<unsigned>((bits >> 3) & 7);
            if (lmul == 4 || sew_code > 3)
                return false;

            out.sew = 8u << sew_code;
            if (lmul <= 3)
                out.lmul_num = 1u << lmul;
            else
                out.lmul_den = 1u << (8u - lmul); // 5..7 are mf8..mf2

            if (out.sew * out.lmul_den >
                ::cvm2::detail::reg::vector_elen_bits * out.lmul_num)
                return false;

            const std::uint64_t numerator =
                static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits) * out.lmul_num;
            const std::uint64_t denominator =
                static_cast<std::uint64_t>(out.sew) * out.lmul_den;
            if (denominator == 0 || numerator < denominator || numerator % denominator != 0)
                return false;
            out.vlmax = numerator / denominator;
            return true;
        }

        constexpr std::uint64_t element_mask(unsigned sew) noexcept {
            return sew == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << sew) - 1);
        }

        template <class Regs>
        inline std::uint64_t sign_extend_scalar(std::uint64_t value, unsigned sew) noexcept {
            constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8u;
            if constexpr (xlen < 64u) {
                const std::uint64_t sign_mask = std::uint64_t{0} -
                    ((value >> (xlen - 1u)) & 1u);
                const std::uint64_t extension = element_mask(sew) & ~element_mask(xlen);
                value |= sign_mask & extension;
            }
            return value & element_mask(sew);
        }

        inline std::uint64_t element(const ::cvm2::detail::reg::vector_registers& v,
                                    unsigned base, std::uint64_t index,
                                    unsigned sew) noexcept {
            const std::uint64_t bit = index * sew;
            const unsigned reg_offset = static_cast<unsigned>(bit / 128);
            const unsigned in_reg = static_cast<unsigned>(bit % 128);
            const unsigned lane = in_reg / 64;
            const unsigned shift = in_reg % 64;
            return (v.reg[base + reg_offset][lane] >> shift) & element_mask(sew);
        }

        inline void set_element(::cvm2::detail::reg::vector_registers& v,
                                unsigned base, std::uint64_t index, unsigned sew,
                                std::uint64_t value) noexcept {
            const std::uint64_t bit = index * sew;
            const unsigned reg_offset = static_cast<unsigned>(bit / 128);
            const unsigned in_reg = static_cast<unsigned>(bit % 128);
            const unsigned lane = in_reg / 64;
            const unsigned shift = in_reg % 64;
            const std::uint64_t mask = element_mask(sew) << shift;
            std::uint64_t& word = v.reg[base + reg_offset][lane];
            word = (word & ~mask) | ((value << shift) & mask);
        }

        inline bool valid_group(unsigned base, const decoded_vtype& type) noexcept {
            if (type.lmul_den != 1)
                return true;
            return (base % type.lmul_num) == 0 && base + type.lmul_num <= 32;
        }

        // Unit-stride accesses use EMUL = LMUL * EEW / SEW. Keep the
        // ratio exact so fractional groups and the reserved range are handled
        // without rounding.
        inline bool valid_memory_emul(unsigned base, const decoded_vtype& type,
                                      unsigned eew) noexcept {
            const unsigned emul_num = type.lmul_num * eew;
            const unsigned emul_den = type.lmul_den * type.sew;
            if (emul_num * 8 < emul_den || emul_num > emul_den * 8)
                return false;
            if (emul_den % emul_num == 0)
                return true; // EMUL < 1: elements occupy a fraction of one register.
            if (emul_num % emul_den != 0)
                return false;
            const unsigned group = emul_num / emul_den;
            return (base % group) == 0 && base + group <= 32;
        }

        template <unsigned Eew, bool Store>
        struct whole_register_memory {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u :
                                           Eew == 32 ? 6u : 7u;
                const unsigned nregs = ((raw >> 29) & 7u) + 1u;
                const unsigned vd_vs3 = (raw >> 7) & 0x1Fu;
                const std::uint64_t evl =
                    static_cast<std::uint64_t>(nregs) *
                    (::cvm2::detail::reg::vector_vlen_bits / Eew);
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 28) & 1u) != 0 || ((raw >> 26) & 3u) != 0 ||
                    ((raw >> 25) & 1u) == 0 || ((raw >> 20) & 0x1Fu) != 0x08u ||
                    (nregs != 1u && nregs != 2u && nregs != 4u && nregs != 8u) ||
                    vd_vs3 % nregs != 0 || vd_vs3 + nregs > 32u)
                    return make_trap(illegal_instruction{raw});

                using xreg_type = xreg_t<Regs>;
                using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                    std::conditional_t<Eew == 16, std::uint16_t,
                        std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;
                const xreg_type base = static_cast<xreg_type>(c.x.ld((raw >> 15) & 0x1Fu));
                constexpr std::uint64_t elements_per_reg =
                    ::cvm2::detail::reg::vector_vlen_bits / Eew;
                for (std::uint64_t i = c.v.csr.vstart; i < evl; ++i) {
                    const xreg_type xaddr = static_cast<xreg_type>(
                        base + static_cast<xreg_type>(i * (Eew / 8u)));
                    const std::uint64_t address = mask_user_data_pointer(
                        c, static_cast<std::uint64_t>(xaddr));
                    const unsigned reg = vd_vs3 + static_cast<unsigned>(i / elements_per_reg);
                    const unsigned lane = static_cast<unsigned>(i % elements_per_reg);
                    if constexpr (Store) {
                        const auto value = static_cast<value_type>(
                            element(c.v, reg, lane, Eew));
                        if (auto err = mem.template store<value_type>(address, value)) {
                            c.v.csr.vstart = i;
                            return err;
                        }
                    } else {
                        auto loaded = mem.template load<value_type>(address);
                        if (loaded.err) {
                            c.v.csr.vstart = i;
                            return std::move(loaded.err);
                        }
                        set_element(c.v, reg, lane, Eew, loaded.value);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        // vlm.v/vsm.v reuse the unit-stride byte-load/store dispatch cell.
        // Their lumop/sumop field is not part of the dispatch key, so the
        // byte handlers route this exact encoding here before normal checks.
        template <bool Store>
        struct mask_memory {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != 0 ||
                    ((raw >> 29) & 7u) != 0 || ((raw >> 28) & 1u) != 0 ||
                    ((raw >> 26) & 3u) != 0 || ((raw >> 20) & 0x1Fu) != 0x0Bu ||
                    ((raw >> 25) & 1u) == 0)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned reg = (raw >> 7) & 0x1Fu;
                const auto xlen_base = static_cast<xreg_t<Regs>>(c.x.ld((raw >> 15) & 0x1Fu));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t byte_count = vl / 8 + ((vl % 8) != 0 ? 1u : 0u);
                const std::uint64_t vstart = c.v.csr.vstart;

                for (std::uint64_t byte = vstart; byte < byte_count; ++byte) {
                    const auto xaddr = static_cast<xreg_t<Regs>>(
                        xlen_base + static_cast<xreg_t<Regs>>(byte));
                    const std::uint64_t address = mask_user_data_pointer(
                        c, static_cast<std::uint64_t>(xaddr));
                    if constexpr (Store) {
                        const std::uint8_t value = static_cast<std::uint8_t>(
                            element(c.v, reg, byte, 8));
                        if (auto err = mem.template store<std::uint8_t>(address, value)) {
                            c.v.csr.vstart = byte;
                            return err;
                        }
                    } else {
                        auto loaded = mem.template load<std::uint8_t>(address);
                        if (loaded.err) {
                            c.v.csr.vstart = byte;
                            return std::move(loaded.err);
                        }
                        set_element(c.v, reg, byte, 8, loaded.value);
                    }
                }

                // Mask loads are tail-agnostic regardless of vtype.vta.
                if constexpr (!Store) {
                    if (vstart < byte_count) {
                        constexpr std::uint64_t mask_bytes =
                            ::cvm2::detail::reg::vector_vlen_bits / 8;
                        for (std::uint64_t byte = byte_count; byte < mask_bytes; ++byte)
                            set_element(c.v, reg, byte, 8, 0xFFu);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        // Unit-stride segment accesses have their own implementation, reached
        // from the V-gated memory dispatch when nf is nonzero.
        template <unsigned Eew, bool Store>
        struct unit_stride_segment {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u :
                                           Eew == 32 ? 6u : 7u;
                const unsigned nf = ((raw >> 29) & 7u) + 1u;
                const unsigned base_reg = (raw >> 7) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;

                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 28) & 1u) != 0 || ((raw >> 26) & 3u) != 0 ||
                    ((raw >> 20) & 0x1Fu) != 0 || nf < 2 || nf > 8)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    !valid_memory_emul(base_reg, type, Eew))
                    return make_trap(illegal_instruction{raw});

                const unsigned emul_num = type.lmul_num * Eew;
                const unsigned emul_den = type.lmul_den * type.sew;
                const bool fractional = emul_num < emul_den;
                const unsigned field_reg_span = fractional ? 1u : emul_num / emul_den;
                const unsigned dest_end = base_reg + field_reg_span * nf;
                const bool dest_overlaps_v0 = base_reg < 1u && 0u < dest_end;
                if (emul_num * nf > emul_den * 8u || dest_end > 32u ||
                    (!vm && dest_overlaps_v0))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t base = static_cast<std::uint64_t>(
                    static_cast<xreg_t<Regs>>(c.x.ld((raw >> 15) & 0x1Fu)));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                    std::conditional_t<Eew == 16, std::uint16_t,
                        std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;

                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if constexpr (!Store) {
                            if (vma)
                                for (unsigned field = 0; field < nf; ++field)
                                    set_element(c.v, base_reg + field * field_reg_span,
                                                i, Eew, element_mask(Eew));
                        }
                        continue;
                    }

                    for (unsigned field = 0; field < nf; ++field) {
                        const unsigned field_reg = base_reg + field * field_reg_span;
                        const auto offset = static_cast<xreg_t<Regs>>(
                            i * nf * (Eew / 8u) + field * (Eew / 8u));
                        const auto xaddr = static_cast<xreg_t<Regs>>(
                            static_cast<xreg_t<Regs>>(base) + offset);
                        const std::uint64_t address = mask_user_data_pointer(
                            c, static_cast<std::uint64_t>(xaddr));
                        if constexpr (Store) {
                            const auto value = static_cast<value_type>(
                                element(c.v, field_reg, i, Eew));
                            if (auto err = mem.template store<value_type>(address, value)) {
                                c.v.csr.vstart = i;
                                return err;
                            }
                        } else {
                            auto loaded = mem.template load<value_type>(address);
                            if (loaded.err) {
                                c.v.csr.vstart = i;
                                return std::move(loaded.err);
                            }
                            set_element(c.v, field_reg, i, Eew, loaded.value);
                        }
                    }
                }

                if constexpr (!Store) {
                    if (vstart < vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / Eew));
                        for (unsigned field = 0; field < nf; ++field)
                            for (std::uint64_t i = vl; i < tail_end; ++i)
                                set_element(c.v, base_reg + field * field_reg_span,
                                            i, Eew, element_mask(Eew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        // Strided segments use the unit segment register grouping rules.
        template <unsigned Eew, bool Store>
        struct strided_segment {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u : Eew == 32 ? 6u : 7u;
                const unsigned nf = ((raw >> 29) & 7u) + 1u;
                const unsigned vd_vs3 = (raw >> 7) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 28) & 1u) != 0 || ((raw >> 26) & 3u) != 2u || nf < 2)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    !valid_memory_emul(vd_vs3, type, Eew))
                    return make_trap(illegal_instruction{raw});
                const unsigned emul_num = type.lmul_num * Eew;
                const unsigned emul_den = type.lmul_den * type.sew;
                const unsigned reg_span = emul_num < emul_den ? 1u : emul_num / emul_den;
                const unsigned dest_end = vd_vs3 + reg_span * nf;
                const bool dest_overlaps_v0 = vd_vs3 < 1u && 0u < dest_end;
                if (emul_num * nf > emul_den * 8u || dest_end > 32u ||
                    (!vm && dest_overlaps_v0))
                    return make_trap(illegal_instruction{raw});

                using xreg_type = xreg_t<Regs>;
                const xreg_type base = static_cast<xreg_type>(c.x.ld((raw >> 15) & 0x1Fu));
                const xreg_type stride = static_cast<xreg_type>(c.x.ld((raw >> 20) & 0x1Fu));
                const auto vl = c.v.csr.vl;
                const auto vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                    std::conditional_t<Eew == 16, std::uint16_t,
                        std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;
                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if constexpr (!Store) {
                            if (vma)
                                for (unsigned f = 0; f < nf; ++f)
                                    set_element(c.v, vd_vs3 + f * reg_span, i, Eew, element_mask(Eew));
                        }
                        continue;
                    }
                    const xreg_type segment_offset = static_cast<xreg_type>(
                        static_cast<xreg_type>(i) * stride);
                    for (unsigned f = 0; f < nf; ++f) {
                        const unsigned field_reg = vd_vs3 + f * reg_span;
                        const xreg_type field_offset = static_cast<xreg_type>(f * (Eew / 8u));
                        const xreg_type xaddr = static_cast<xreg_type>(base + segment_offset + field_offset);
                        const auto address = mask_user_data_pointer(c, static_cast<std::uint64_t>(xaddr));
                        if constexpr (Store) {
                            const auto value = static_cast<value_type>(element(c.v, field_reg, i, Eew));
                            if (auto err = mem.template store<value_type>(address, value)) {
                                c.v.csr.vstart = i;
                                return err;
                            }
                        } else {
                            auto loaded = mem.template load<value_type>(address);
                            if (loaded.err) {
                                c.v.csr.vstart = i;
                                return std::move(loaded.err);
                            }
                            set_element(c.v, field_reg, i, Eew, loaded.value);
                        }
                    }
                }
                if constexpr (!Store) {
                    if (vstart < vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / Eew));
                        for (unsigned f = 0; f < nf; ++f)
                            for (std::uint64_t i = vl; i < tail_end; ++i)
                                set_element(c.v, vd_vs3 + f * reg_span, i, Eew, element_mask(Eew));
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        template <unsigned IndexEew, bool Store, bool Ordered>
        struct indexed_segment {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = IndexEew == 8 ? 0u : IndexEew == 16 ? 5u :
                                           IndexEew == 32 ? 6u : 7u;
                constexpr unsigned mop = Ordered ? 3u : 1u;
                const unsigned nf = ((raw >> 29) & 7u) + 1u;
                const unsigned vd_vs3 = (raw >> 7) & 0x1Fu;
                const unsigned index_reg = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 28) & 1u) != 0 || ((raw >> 26) & 3u) != mop ||
                    nf < 2 || nf > 8)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    !valid_group(vd_vs3, type) ||
                    !valid_memory_emul(index_reg, type, IndexEew))
                    return make_trap(illegal_instruction{raw});

                const unsigned data_num = type.lmul_num;
                const unsigned data_den = type.lmul_den;
                const unsigned field_reg_span = data_num < data_den ? 1u : data_num / data_den;
                const unsigned index_num = type.lmul_num * IndexEew;
                const unsigned index_den = type.lmul_den * type.sew;
                const unsigned index_regs = index_num < index_den ? 1u : index_num / index_den;
                if (data_num * nf > data_den * 8u ||
                    vd_vs3 + field_reg_span * nf > 32u ||
                    (!vm && (vd_vs3 == 0 || index_reg == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned data_end = vd_vs3 + field_reg_span * nf;
                const unsigned index_end = index_reg + index_regs;
                if constexpr (!Store) {
                    // Indexed segment loads must retain the index vector until
                    // the whole operation can be restarted after a fault.
                    if (vd_vs3 < index_end && index_reg < data_end)
                        return make_trap(illegal_instruction{raw});
                } else {
                    // One vector register cannot be read at two different EEWs.
                    if (type.sew != IndexEew && vd_vs3 < index_end &&
                        index_reg < data_end)
                        return make_trap(illegal_instruction{raw});
                }

                using xreg_type = xreg_t<Regs>;
                const xreg_type base = static_cast<xreg_type>(c.x.ld((raw >> 15) & 0x1Fu));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                std::array<std::uint64_t, ::cvm2::detail::reg::vector_vlen_bits> indices{};
                for (std::uint64_t i = vstart; i < vl; ++i)
                    indices[static_cast<std::size_t>(i)] = element(c.v, index_reg, i, IndexEew);

                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if constexpr (!Store) {
                            if (vma)
                                for (unsigned field = 0; field < nf; ++field)
                                    set_element(c.v, vd_vs3 + field * field_reg_span, i,
                                                type.sew, element_mask(type.sew));
                        }
                        continue;
                    }

                    const auto segment_base = static_cast<xreg_type>(
                        base + static_cast<xreg_type>(indices[static_cast<std::size_t>(i)]));
                    for (unsigned field = 0; field < nf; ++field) {
                        const unsigned field_reg = vd_vs3 + field * field_reg_span;
                        const auto xaddr = static_cast<xreg_type>(segment_base +
                            static_cast<xreg_type>(field * (type.sew / 8u)));
                        const std::uint64_t address = mask_user_data_pointer(
                            c, static_cast<std::uint64_t>(xaddr));
                        auto access = [&]<class Value>() -> trap_ptr {
                            if constexpr (Store) {
                                const auto value = static_cast<Value>(
                                    element(c.v, field_reg, i, type.sew));
                                return mem.template store<Value>(address, value);
                            } else {
                                auto loaded = mem.template load<Value>(address);
                                if (loaded.err)
                                    return std::move(loaded.err);
                                set_element(c.v, field_reg, i, type.sew, loaded.value);
                                return nullptr;
                            }
                        };
                        trap_ptr err;
                        if (type.sew == 8) err = access.template operator()<std::uint8_t>();
                        else if (type.sew == 16) err = access.template operator()<std::uint16_t>();
                        else if (type.sew == 32) err = access.template operator()<std::uint32_t>();
                        else err = access.template operator()<std::uint64_t>();
                        if (err) {
                            c.v.csr.vstart = i;
                            return err;
                        }
                    }
                }

                if constexpr (!Store) {
                    if (vstart < vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (unsigned field = 0; field < nf; ++field)
                            for (std::uint64_t i = vl; i < tail_end; ++i)
                                set_element(c.v, vd_vs3 + field * field_reg_span, i,
                                            type.sew, element_mask(type.sew));
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <unsigned Eew>
        struct unit_stride_fault_only_first {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u : Eew == 32 ? 6u : 7u;
                if ((raw & 0x7Fu) != 0x07u || ((raw >> 12) & 7u) != width ||
                    ((raw >> 29) & 7u) != 0 || ((raw >> 28) & 1u) != 0 ||
                    ((raw >> 26) & 3u) != 0 || ((raw >> 20) & 0x1Fu) != 0x10u)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_memory_emul(vd, type, Eew) || (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                const auto base = static_cast<xreg_t<Regs>>(c.x.ld((raw >> 15) & 0x1Fu));
                const std::uint64_t original_vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                    std::conditional_t<Eew == 16, std::uint16_t,
                        std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;

                const auto apply_tail = [&]() {
                    if (vstart < original_vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / Eew));
                        const std::uint64_t tail_start = c.v.csr.vl;
                        for (std::uint64_t i = tail_start; i < tail_end; ++i)
                            set_element(c.v, vd, i, Eew, element_mask(Eew));
                    }
                };

                for (std::uint64_t i = vstart; i < original_vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if (vma)
                            set_element(c.v, vd, i, Eew, element_mask(Eew));
                        continue;
                    }

                    const auto xaddr = static_cast<xreg_t<Regs>>(
                        base + static_cast<xreg_t<Regs>>(i * (Eew / 8)));
                    const std::uint64_t address = mask_user_data_pointer(
                        c, static_cast<std::uint64_t>(xaddr));
                    auto loaded = mem.template load<value_type>(address);
                    if (loaded.err) {
                        if (i == 0) {
                            c.v.csr.vstart = 0;
                            return std::move(loaded.err);
                        }
                        // Per RVV 1.0, only a synchronous exception on element
                        // index zero traps. Later faults trim vl to that index,
                        // even when earlier indices were masked off.
                        c.v.csr.vl = i;
                        c.v.csr.vstart = 0;
                        apply_tail();
                        c.pc += 4;
                        return nullptr;
                    }
                    set_element(c.v, vd, i, Eew, loaded.value);
                }

                apply_tail();
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <unsigned Eew>
        struct unit_stride_segment_fault_only_first {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u :
                                           Eew == 32 ? 6u : 7u;
                const unsigned nf = ((raw >> 29) & 7u) + 1u;
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if ((raw & 0x7Fu) != 0x07u || ((raw >> 12) & 7u) != width ||
                    ((raw >> 28) & 1u) != 0 || ((raw >> 26) & 3u) != 0 ||
                    ((raw >> 20) & 0x1Fu) != 0x10u || nf < 2 || nf > 8)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    !valid_memory_emul(vd, type, Eew))
                    return make_trap(illegal_instruction{raw});

                const unsigned emul_num = type.lmul_num * Eew;
                const unsigned emul_den = type.lmul_den * type.sew;
                const unsigned field_reg_span = emul_num < emul_den ? 1u : emul_num / emul_den;
                if (emul_num * nf > emul_den * 8u ||
                    vd + field_reg_span * nf > 32u || (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                using xreg_type = xreg_t<Regs>;
                using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                    std::conditional_t<Eew == 16, std::uint16_t,
                        std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;
                const xreg_type base = static_cast<xreg_type>(c.x.ld((raw >> 15) & 0x1Fu));
                const std::uint64_t original_vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;

                const auto apply_tail = [&]() {
                    if (vstart < original_vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / Eew));
                        for (unsigned field = 0; field < nf; ++field)
                            for (std::uint64_t i = c.v.csr.vl; i < tail_end; ++i)
                                set_element(c.v, vd + field * field_reg_span, i, Eew,
                                            element_mask(Eew));
                    }
                };

                for (std::uint64_t i = vstart; i < original_vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if (vma)
                            for (unsigned field = 0; field < nf; ++field)
                                set_element(c.v, vd + field * field_reg_span, i, Eew,
                                            element_mask(Eew));
                        continue;
                    }

                    for (unsigned field = 0; field < nf; ++field) {
                        const xreg_type offset = static_cast<xreg_type>(
                            (i * nf + field) * (Eew / 8u));
                        const auto xaddr = static_cast<xreg_type>(base + offset);
                        const std::uint64_t address = mask_user_data_pointer(
                            c, static_cast<std::uint64_t>(xaddr));
                        auto loaded = mem.template load<value_type>(address);
                        if (loaded.err) {
                            if (i == 0) {
                                c.v.csr.vstart = 0;
                                return std::move(loaded.err);
                            }
                            c.v.csr.vl = i;
                            c.v.csr.vstart = 0;
                            apply_tail();
                            c.pc += 4;
                            return nullptr;
                        }
                        set_element(c.v, vd + field * field_reg_span, i, Eew,
                                    loaded.value);
                    }
                }

                apply_tail();
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <unsigned IndexEew, bool Store, bool Ordered>
        struct indexed_unordered;

        template <unsigned Eew, bool Store, bool Strided = false>
        struct unit_stride {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                if constexpr (!Strided) {
                    if (((raw >> 26) & 3u) == 0u &&
                        ((raw >> 20) & 0x1Fu) == 0x08u)
                        return whole_register_memory<Eew, Store>::
                            template exec<Regs, Mem, Io>(c, mem, io, raw);
                }
                if constexpr (Strided) {
                    if (((raw >> 29) & 7u) != 0)
                        return strided_segment<Eew, Store>::template exec<Regs, Mem, Io>(
                            c, mem, io, raw);
                }
                // The dispatch key cannot see lumop/sumop. Validate the entire
                // fixed encoding here, including nf, mew, mop, and lumop/sumop.
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u : Eew == 32 ? 6u : 7u;
                if constexpr (!Strided) {
                    const unsigned nf = (raw >> 29) & 7u;
                    const unsigned mop = (raw >> 26) & 3u;
                    if (mop == 3u) {
                        // The generic unit-stride table entry also catches mop=11.
                        // NF=1 is ordered indexed; NF>1 is ordered indexed segment.
                        if (nf == 0)
                            return indexed_unordered<Eew, Store, true>::
                                template exec<Regs, Mem, Io>(c, mem, io, raw);
                        return indexed_segment<Eew, Store, true>::
                            template exec<Regs, Mem, Io>(c, mem, io, raw);
                    }
                    if (nf != 0) {
                        if constexpr (!Store) {
                            if (mop == 0u && ((raw >> 20) & 0x1Fu) == 0x10u)
                                return unit_stride_segment_fault_only_first<Eew>::
                                    template exec<Regs, Mem, Io>(c, mem, io, raw);
                        }
                        if (mop == 1u)
                            return indexed_segment<Eew, Store, false>::
                                template exec<Regs, Mem, Io>(c, mem, io, raw);
                        return unit_stride_segment<Eew, Store>::template exec<Regs, Mem, Io>(
                            c, mem, io, raw);
                    }
                }
                if constexpr (!Store && !Strided) {
                    if (((raw >> 20) & 0x1Fu) == 0x10u)
                        return unit_stride_fault_only_first<Eew>::template exec<Regs, Mem, Io>(
                            c, mem, io, raw);
                }
                if constexpr (Eew == 8 && !Strided) {
                    if ((raw & 0x7Fu) == opcode && ((raw >> 12) & 7u) == 0 &&
                        ((raw >> 29) & 7u) == 0 && ((raw >> 28) & 1u) == 0 &&
                        ((raw >> 26) & 3u) == 0 && ((raw >> 20) & 0x1Fu) == 0x0Bu)
                        return mask_memory<Store>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                }
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 29) & 7u) != 0 || ((raw >> 28) & 1u) != 0 ||
                    ((raw >> 26) & 3u) != (Strided ? 2u : 0u) ||
                    (!Strided && ((raw >> 20) & 0x1Fu) != 0))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd_vs3 = (raw >> 7) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_memory_emul(vd_vs3, type, Eew) ||
                    (!vm && vd_vs3 == 0))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t base = static_cast<std::uint64_t>(
                    static_cast<xreg_t<Regs>>(c.x.ld((raw >> 15) & 0x1Fu)));
                using xreg_type = xreg_t<Regs>;
                const xreg_type stride = static_cast<xreg_type>(
                    c.x.ld((raw >> 20) & 0x1Fu));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;

                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if constexpr (!Store) {
                            if (vma)
                                set_element(c.v, vd_vs3, i, Eew, element_mask(Eew));
                        }
                        continue;
                    }

                    const auto xbase = static_cast<xreg_t<Regs>>(base);
                    const auto element_offset = [&]() -> xreg_type {
                        if constexpr (Strided)
                            return static_cast<xreg_type>(static_cast<xreg_type>(i) * stride);
                        else
                            return static_cast<xreg_type>(i * (Eew / 8));
                    }();
                    const auto xaddr = static_cast<xreg_type>(xbase + element_offset);
                    const std::uint64_t address = mask_user_data_pointer(
                        c, static_cast<std::uint64_t>(xaddr));
                    if constexpr (Store) {
                        using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                            std::conditional_t<Eew == 16, std::uint16_t,
                                std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;
                        const auto value = static_cast<value_type>(element(c.v, vd_vs3, i, Eew));
                        if (auto err = mem.template store<value_type>(address, value)) {
                            c.v.csr.vstart = i;
                            return err;
                        }
                    } else {
                        using value_type = std::conditional_t<Eew == 8, std::uint8_t,
                            std::conditional_t<Eew == 16, std::uint16_t,
                                std::conditional_t<Eew == 32, std::uint32_t, std::uint64_t>>>;
                        auto loaded = mem.template load<value_type>(address);
                        if (loaded.err) {
                            c.v.csr.vstart = i;
                            return std::move(loaded.err);
                        }
                        set_element(c.v, vd_vs3, i, Eew, loaded.value);
                    }
                }

                if constexpr (!Store) {
                    if (vstart < vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / Eew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(c.v, vd_vs3, i, Eew, element_mask(Eew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vle8 = unit_stride<8, false>;
        using vse8 = unit_stride<8, true>;
        using vle16 = unit_stride<16, false>;
        using vse16 = unit_stride<16, true>;
        using vle32 = unit_stride<32, false>;
        using vse32 = unit_stride<32, true>;
        using vle64 = unit_stride<64, false>;
        using vse64 = unit_stride<64, true>;
        template <unsigned Eew, bool Store>
        using strided = unit_stride<Eew, Store, true>;
        using vlse8 = strided<8, false>;
        using vsse8 = strided<8, true>;
        using vlse16 = strided<16, false>;
        using vsse16 = strided<16, true>;
        using vlse32 = strided<32, false>;
        using vsse32 = strided<32, true>;
        using vlse64 = strided<64, false>;
        using vsse64 = strided<64, true>;
        template <unsigned IndexEew, bool Store, bool Ordered = false>
        struct indexed_unordered {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                if (((raw >> 29) & 7u) != 0)
                    return indexed_segment<IndexEew, Store, Ordered>::
                        template exec<Regs, Mem, Io>(c, mem, io, raw);
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = IndexEew == 8 ? 0u : IndexEew == 16 ? 5u :
                                           IndexEew == 32 ? 6u : 7u;
                if ((raw & 0x7Fu) != opcode || ((raw >> 12) & 7u) != width ||
                    ((raw >> 29) & 7u) != 0 || ((raw >> 28) & 1u) != 0 ||
                    ((raw >> 26) & 3u) != (Ordered ? 3u : 1u))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd_vs3 = (raw >> 7) & 0x1Fu;
                const unsigned index_reg = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd_vs3, type) ||
                    !valid_memory_emul(index_reg, type, IndexEew) ||
                    (!vm && (vd_vs3 == 0 || index_reg == 0)))
                    return make_trap(illegal_instruction{raw});
                const unsigned data_regs = type.lmul_num < type.lmul_den
                    ? 1u : type.lmul_num / type.lmul_den;
                const unsigned index_num = type.lmul_num * IndexEew;
                const unsigned index_den = type.lmul_den * type.sew;
                const unsigned index_regs = index_num < index_den
                    ? 1u : index_num / index_den;
                const unsigned data_end = vd_vs3 + data_regs;
                const unsigned index_end = index_reg + index_regs;
                const bool data_index_overlap = vd_vs3 < index_end && index_reg < data_end;
                if constexpr (Store) {
                    // Stores read both vector operands; overlapping registers at
                    // different EEWs would read the same register inconsistently.
                    if (type.sew != IndexEew && data_index_overlap)
                        return make_trap(illegal_instruction{raw});
                } else {
                    // Loads may overlap their destination and index source only
                    // under the general EEW overlap rules: wider destinations
                    // overlap the high end of an EMUL>=1 index group; narrower
                    // destinations overlap the low end of the index group.
                    if (data_index_overlap &&
                        ((type.sew > IndexEew &&
                          (index_num < index_den || index_end != data_end)) ||
                         (type.sew < IndexEew && vd_vs3 != index_reg)))
                        return make_trap(illegal_instruction{raw});
                }

                using xreg_type = xreg_t<Regs>;
                const auto xbase = static_cast<xreg_type>(c.x.ld((raw >> 15) & 0x1Fu));
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                std::array<std::uint64_t, ::cvm2::detail::reg::vector_vlen_bits> indices{};
                for (std::uint64_t i = vstart; i < vl; ++i)
                    indices[static_cast<std::size_t>(i)] = element(c.v, index_reg, i, IndexEew);

                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (!active) {
                        if constexpr (!Store) {
                            if (vma)
                                set_element(c.v, vd_vs3, i, type.sew, element_mask(type.sew));
                        }
                        continue;
                    }

                    const auto offset = static_cast<xreg_type>(indices[static_cast<std::size_t>(i)]);
                    const auto xaddr = static_cast<xreg_type>(xbase + offset);
                    const std::uint64_t address = mask_user_data_pointer(
                        c, static_cast<std::uint64_t>(xaddr));
                    auto access = [&]<class Value>() -> trap_ptr {
                        if constexpr (Store) {
                            const auto value = static_cast<Value>(element(c.v, vd_vs3, i, type.sew));
                            return mem.template store<Value>(address, value);
                        } else {
                            auto loaded = mem.template load<Value>(address);
                            if (loaded.err)
                                return std::move(loaded.err);
                            set_element(c.v, vd_vs3, i, type.sew, loaded.value);
                            return nullptr;
                        }
                    };
                    trap_ptr err;
                    if (type.sew == 8) err = access.template operator()<std::uint8_t>();
                    else if (type.sew == 16) err = access.template operator()<std::uint16_t>();
                    else if (type.sew == 32) err = access.template operator()<std::uint32_t>();
                    else err = access.template operator()<std::uint64_t>();
                    if (err) {
                        c.v.csr.vstart = i;
                        return err;
                    }
                }

                if constexpr (!Store) {
                    if (vstart < vl && vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(c.v, vd_vs3, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vluxei8 = indexed_unordered<8, false>;
        using vsuxei8 = indexed_unordered<8, true>;
        using vluxei16 = indexed_unordered<16, false>;
        using vsuxei16 = indexed_unordered<16, true>;
        using vluxei32 = indexed_unordered<32, false>;
        using vsuxei32 = indexed_unordered<32, true>;
        using vluxei64 = indexed_unordered<64, false>;
        using vsuxei64 = indexed_unordered<64, true>;
        using vloxei8 = indexed_unordered<8, false, true>;
        using vsoxei8 = indexed_unordered<8, true, true>;
        using vloxei16 = indexed_unordered<16, false, true>;
        using vsoxei16 = indexed_unordered<16, true, true>;
        using vloxei32 = indexed_unordered<32, false, true>;
        using vsoxei32 = indexed_unordered<32, true, true>;
        using vloxei64 = indexed_unordered<64, false, true>;
        using vsoxei64 = indexed_unordered<64, true, true>;

        enum class slide_kind : std::uint8_t { up, down };
        enum class slide_form : std::uint8_t { vx, vi };

        template <slide_kind Kind, slide_form Form>
        struct slide {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == slide_kind::up ? 0x0Eu : 0x0Fu;
                constexpr unsigned funct3 = Form == slide_form::vx ? 4u : 3u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const bool groups_overlap = vd < vs2 + group_regs && vs2 < vd + group_regs;
                if constexpr (Kind == slide_kind::up) {
                    if (groups_overlap)
                        return make_trap(illegal_instruction{raw});
                }

                std::uint64_t amount = 0;
                if constexpr (Form == slide_form::vx)
                    amount = static_cast<std::uint64_t>(c.x.ld(operand));
                else
                    amount = operand; // uimm[4:0], zero-extended.

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        // Slide-up leaves the vacated low elements undisturbed,
                        // independent of vma; masking applies at destination i.
                        if constexpr (Kind == slide_kind::up) {
                            if (i < amount)
                                continue;
                        }
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                set_element(v, vd, i, type.sew, element_mask(type.sew));
                            continue;
                        }

                        std::uint64_t value = 0;
                        if constexpr (Kind == slide_kind::up) {
                            value = element(v, vs2, i - amount, type.sew);
                        } else if (amount < type.vlmax && i < type.vlmax - amount) {
                            value = element(v, vs2, i + amount, type.sew);
                        }
                        set_element(v, vd, i, type.sew, value);
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vslideup_vx = slide<slide_kind::up, slide_form::vx>;
        using vslideup_vi = slide<slide_kind::up, slide_form::vi>;
        using vslidedown_vx = slide<slide_kind::down, slide_form::vx>;
        using vslidedown_vi = slide<slide_kind::down, slide_form::vi>;

        template <slide_kind Kind>
        struct slide1 {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == slide_kind::up ? 0x0Eu : 0x0Fu;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != 6u)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned rs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const bool groups_overlap = vd < vs2 + group_regs && vs2 < vd + group_regs;
                if constexpr (Kind == slide_kind::up) {
                    if (groups_overlap)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint64_t scalar = sign_extend_scalar<Regs>(
                    static_cast<std::uint64_t>(c.x.ld(rs1)), type.sew);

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
                                set_element(v, vd, i, type.sew, element_mask(type.sew));
                            continue;
                        }

                        if constexpr (Kind == slide_kind::up) {
                            set_element(v, vd, i, type.sew,
                                i == 0 ? scalar : element(v, vs2, i - 1, type.sew));
                        } else {
                            set_element(v, vd, i, type.sew,
                                i + 1 == vl ? scalar : element(v, vs2, i + 1, type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vslide1up_vx = slide1<slide_kind::up>;
        using vslide1down_vx = slide1<slide_kind::down>;

        enum class gather_form : std::uint8_t { vv, vx, vi };

        template <gather_form Form>
        struct vrgather {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const unsigned funct3 = (raw >> 12) & 7u;
                if (((raw >> 26) & 0x3Fu) != 0x0Cu ||
                    (Form == gather_form::vv && funct3 != 0u) ||
                    (Form == gather_form::vx && funct3 != 4u) ||
                    (Form == gather_form::vi && funct3 != 3u))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == gather_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == gather_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const auto overlaps = [group_regs](unsigned lhs, unsigned rhs) {
                    return lhs < rhs + group_regs && rhs < lhs + group_regs;
                };
                if (overlaps(vd, vs2) ||
                    (Form == gather_form::vv && overlaps(vd, operand)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar_index = 0;
                if constexpr (Form == gather_form::vx) {
                    scalar_index = static_cast<std::uint64_t>(c.x.ld(operand));
                } else if constexpr (Form == gather_form::vi) {
                    scalar_index = operand; // uimm[4:0], zero-extended.
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                const auto sources = v; // Keep data, index, and v0 predicate reads stable.

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t index = [&]() {
                                if constexpr (Form == gather_form::vv)
                                    return element(sources, operand, i, type.sew);
                                else
                                    return scalar_index;
                            }();
                            const std::uint64_t value = index < type.vlmax
                                ? element(sources, vs2, index, type.sew) : 0;
                            set_element(v, vd, i, type.sew, value);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vrgather_vv = vrgather<gather_form::vv>;
        using vrgather_vx = vrgather<gather_form::vx>;
        using vrgather_vi = vrgather<gather_form::vi>;

        struct vrgatherei16_vv {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x0Eu || ((raw >> 12) & 7u) != 0u)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    !valid_memory_emul(vs1, type, 16u) ||
                    (!vm && (vd == 0 || vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned data_group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const unsigned index_emul_num = type.lmul_num * 16u;
                const unsigned index_emul_den = type.lmul_den * type.sew;
                const unsigned index_group_regs = index_emul_num < index_emul_den
                    ? 1u : index_emul_num / index_emul_den;
                const auto overlaps = [](unsigned lhs, unsigned lhs_regs,
                                         unsigned rhs, unsigned rhs_regs) {
                    return lhs < rhs + rhs_regs && rhs < lhs + lhs_regs;
                };
                if (overlaps(vd, data_group_regs, vs2, data_group_regs) ||
                    overlaps(vd, data_group_regs, vs1, index_group_regs) ||
                    (type.sew != 16u &&
                     overlaps(vs2, data_group_regs, vs1, index_group_regs)))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                const auto& sources = v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t index = element(sources, vs1, i, 16u);
                            const std::uint64_t value = index < type.vlmax
                                ? element(sources, vs2, index, type.sew) : 0;
                            set_element(v, vd, i, type.sew, value);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        enum class logical_kind : std::uint8_t { bit_and, bit_or, bit_xor };
        enum class logical_form : std::uint8_t { vv, vx, vi };

        template <logical_kind Kind, logical_form Form>
        struct logical {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned operand = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == logical_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == logical_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == logical_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                } else if constexpr (Form == logical_form::vi) {
                    const std::int64_t simm = (operand & 0x10u) != 0
                        ? static_cast<std::int64_t>(operand) - 32
                        : static_cast<std::int64_t>(operand);
                    scalar = static_cast<std::uint64_t>(simm) & element_mask(type.sew);
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t lhs = [&] {
                                if constexpr (Form == logical_form::vv)
                                    return element(v, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            const std::uint64_t rhs = element(v, vs2, i, type.sew);
                            std::uint64_t result = 0;
                            if constexpr (Kind == logical_kind::bit_and)
                                result = lhs & rhs;
                            else if constexpr (Kind == logical_kind::bit_or)
                                result = lhs | rhs;
                            else
                                result = lhs ^ rhs;
                            set_element(v, vd, i, type.sew, result & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vand_vv = logical<logical_kind::bit_and, logical_form::vv>;
        using vand_vx = logical<logical_kind::bit_and, logical_form::vx>;
        using vand_vi = logical<logical_kind::bit_and, logical_form::vi>;
        using vor_vv = logical<logical_kind::bit_or, logical_form::vv>;
        using vor_vx = logical<logical_kind::bit_or, logical_form::vx>;
        using vor_vi = logical<logical_kind::bit_or, logical_form::vi>;
        using vxor_vv = logical<logical_kind::bit_xor, logical_form::vv>;
        using vxor_vx = logical<logical_kind::bit_xor, logical_form::vx>;
        using vxor_vi = logical<logical_kind::bit_xor, logical_form::vi>;

        enum class merge_form : std::uint8_t { vvm, vxm, vim };

        template <merge_form Form>
        struct vmerge {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) ||
                    (vm ? (vs2 != 0 || (Form == merge_form::vvm && !valid_group(operand, type)))
                        : (!valid_group(vs2, type) ||
                           (Form == merge_form::vvm && !valid_group(operand, type)))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == merge_form::vxm) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                } else if constexpr (Form == merge_form::vim) {
                    const unsigned imm = operand & 0x1Fu;
                    const std::int64_t simm = (imm & 0x10u) != 0
                        ? static_cast<std::int64_t>(imm) - 32
                        : static_cast<std::int64_t>(imm);
                    scalar = static_cast<std::uint64_t>(simm) & element_mask(type.sew);
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                auto& v = c.v;
                // v0 is a selector, not a predicate. Snapshot it before writes to vd.
                const auto selector = v.reg[0];
                const std::uint64_t mask = element_mask(type.sew);

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        if (vm) {
                            // VMV shares the encoding class; vm=1 and vs2=0
                            // broadcast/copy without consulting v0 as a selector.
                            const std::uint64_t value = [&]() {
                                if constexpr (Form == merge_form::vvm)
                                    return element(v, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            set_element(v, vd, i, type.sew, value);
                        } else {
                            const bool select_second = i < ::cvm2::detail::reg::vector_vlen_bits &&
                                ((selector[static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            const std::uint64_t first = element(v, vs2, i, type.sew);
                            const std::uint64_t second = [&]() -> std::uint64_t {
                                if constexpr (Form == merge_form::vvm)
                                    return element(v, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            const std::uint64_t select_mask = std::uint64_t{0} -
                                static_cast<std::uint64_t>(select_second);
                            const std::uint64_t value = (second & select_mask) |
                                (first & ~select_mask);
                            set_element(v, vd, i, type.sew, value);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax, static_cast<std::uint64_t>(
                                ::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vmerge_vvm = vmerge<merge_form::vvm>;
        using vmerge_vxm = vmerge<merge_form::vxm>;
        using vmerge_vim = vmerge<merge_form::vim>;

        enum class mask_prefix_kind : std::uint8_t { before_first, including_first, only_first };

        template <mask_prefix_kind Kind>
        struct mask_prefix {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                // RVV 1.0 mask-prefix encodings (vs1 field): 1=vmsbf.m
                // (before first), 2=vmsof.m (only first), 3=vmsif.m
                // (through the first set bit, inclusive). glibc's RVV
                // strcpy/strcat use vmsif.m (0x5211a057) to build the
                // masked-store predicate that must include the NUL byte.
                constexpr unsigned selector = Kind == mask_prefix_kind::before_first ? 1u :
                    Kind == mask_prefix_kind::only_first ? 2u : 3u;
                if (((raw >> 26) & 0x3Fu) != 0x14u || ((raw >> 12) & 7u) != 2u ||
                    ((raw >> 15) & 0x1Fu) != selector)
                    return make_trap(illegal_instruction{raw});
                const std::uint64_t vstart = c.v.csr.vstart;
                if (vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (vd == vs2 || (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});
                const auto sources = c.v;
                const std::uint64_t vl = c.v.csr.vl;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                std::uint64_t seen = 0;
                std::uint64_t first = vl;
                for (std::uint64_t i = 0; i < vl; ++i) {
                    const bool active = vm ||
                        ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    const std::uint64_t source_bit = active ?
                        ((sources.reg[vs2][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) : 0u;
                    const std::uint64_t found = source_bit & (seen ^ 1u);
                    const std::uint64_t found_mask = std::uint64_t{0} - found;
                    first = (first & ~found_mask) | (i & found_mask);
                    seen |= source_bit;
                }
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const std::uint64_t bit = std::uint64_t{1} << (i % 64);
                        auto& word = c.v.reg[vd][static_cast<unsigned>(i / 64)];
                        if (!vm && ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) == 0) {
                            if (vma) word |= bit;
                        } else {
                            std::uint64_t result = 0;
                            if constexpr (Kind == mask_prefix_kind::before_first)
                                result = static_cast<std::uint64_t>(i < first);
                            else if constexpr (Kind == mask_prefix_kind::including_first)
                                result = static_cast<std::uint64_t>(i <= first);
                            else
                                result = static_cast<std::uint64_t>(i == first);
                            const std::uint64_t result_bit = (std::uint64_t{0} - result) & bit;
                            word = (word & ~bit) | result_bit;
                        }
                    }
                    for (std::uint64_t i = vl; i < type.vlmax; ++i)
                        c.v.reg[vd][static_cast<unsigned>(i / 64)] |=
                            std::uint64_t{1} << (i % 64);
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vmv_x_s {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                if (((raw >> 26) & 0x3Fu) != 0x10u || ((raw >> 12) & 7u) != 2u ||
                    ((raw >> 25) & 1u) == 0 || ((raw >> 15) & 0x1Fu) != 0)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned rd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                std::uint64_t value = element(c.v, vs2, 0, type.sew);
                if (type.sew < xlen && ((value >> (type.sew - 1u)) & 1u) != 0)
                    value |= ~element_mask(type.sew);

                // Scalar moves access element zero regardless of vl/vstart.
                c.x.st(rd, static_cast<xreg_t<Regs>>(value));
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct mask_scalar_or_move_dispatch {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const unsigned selector = (raw >> 15) & 0x1Fu;
                if (selector == 0)
                    return vmv_x_s::exec(c, mem, io, raw);
                if (((raw >> 26) & 0x3Fu) != 0x10u || ((raw >> 12) & 7u) != 2u ||
                    (selector != 16u && selector != 17u))
                    return make_trap(illegal_instruction{raw});
                const unsigned rd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }
                std::uint64_t result = selector == 16u ? 0u : ~std::uint64_t{0};
                for (std::uint64_t i = vstart; i < vl; ++i) {
                    const bool active = vm ||
                        ((c.v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    const bool bit = active &&
                        ((c.v.reg[vs2][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                    if (selector == 16u) result += static_cast<std::uint64_t>(bit);
                    else if (bit) { result = i; break; }
                }
                c.x.st(rd, static_cast<xreg_t<Regs>>(result));
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vmv_s_x {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x10u || ((raw >> 12) & 7u) != 6u ||
                    ((raw >> 25) & 1u) == 0 || ((raw >> 20) & 0x1Fu) != 0)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned rs1 = (raw >> 15) & 0x1Fu;
                if (c.v.csr.vstart < c.v.csr.vl) {
                    if (c.v.csr.vstart == 0) {
                        std::uint64_t value = static_cast<std::uint64_t>(
                            static_cast<xreg_t<Regs>>(c.x.ld(rs1)));
                        value = sign_extend_scalar<Regs>(value, type.sew);
                        set_element(c.v, vd, 0, type.sew, value);
                    }

                    if (((c.v.csr.vtype >> 6) & 1u) != 0) {
                        const std::uint64_t vlmax =
                            ::cvm2::detail::reg::vector_vlen_bits / type.sew;
                        for (std::uint64_t i = 1; i < vlmax; ++i)
                            set_element(c.v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        enum class shift_kind : std::uint8_t { left_logical, right_logical, right_arithmetic };
        enum class shift_form : std::uint8_t { vv, vx, vi };

        template <shift_kind Kind, shift_form Form>
        struct shift {
            template <unsigned Width, unsigned Stage>
#if defined(_MSC_VER)
            __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
            __attribute__((noinline))
#endif
            static std::uint64_t shift_stage(std::uint64_t value, std::uint64_t amount,
                                             std::uint64_t mask) {
                if constexpr (Stage == (Width == 8 ? 3u : Width == 16 ? 4u : Width == 32 ? 5u : 6u)) {
                    return value;
                } else {
                    constexpr unsigned distance = 1u << Stage;
                    std::uint64_t candidate = 0;
                    if constexpr (Kind == shift_kind::left_logical) {
                        candidate = (value << distance) & mask;
                    } else {
                        candidate = value >> distance;
                        if constexpr (Kind == shift_kind::right_arithmetic) {
                            const std::uint64_t sign = value >> (Width - 1u);
                            candidate |= (std::uint64_t{0} - sign) &
                                         (mask ^ (mask >> distance));
                        }
                    }

                    // Select the fixed-distance candidate with an all-zero/all-one mask.
                    // The amount only feeds bitwise arithmetic, never a branch or shift count.
                    const std::uint64_t select =
                        std::uint64_t{0} - ((amount >> Stage) & std::uint64_t{1});
                    value ^= (value ^ candidate) & select;
                    return shift_stage<Width, Stage + 1>(value, amount, mask);
                }
            }

            template <unsigned Width>
            static std::uint64_t data_independent_shift(std::uint64_t value,
                                                        std::uint64_t amount,
                                                        std::uint64_t mask) {
                return shift_stage<Width, 0>(value, amount, mask);
            }

            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned operand = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == shift_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == shift_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned shift_mask = type.sew - 1;
                const std::uint64_t scalar = [&]() -> std::uint64_t {
                    if constexpr (Form == shift_form::vx)
                        return static_cast<std::uint64_t>(c.x.ld(operand));
                    else if constexpr (Form == shift_form::vi)
                        return operand; // uimm5 is zero-extended for vector shifts.
                    else
                        return 0;
                }();

                const std::uint64_t mask = element_mask(type.sew);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            const std::uint64_t amount = [&]() -> std::uint64_t {
                                if constexpr (Form == shift_form::vv)
                                    return element(v, operand, i, type.sew) & shift_mask;
                                else
                                    return scalar & shift_mask;
                            }();
                            if constexpr (std::is_base_of_v<
                                              ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                // SEW is public configuration. Zvkt-enabled instances use
                                // fixed-distance stages selected only by operand bit masks.
                                const std::uint64_t result = [&]() -> std::uint64_t {
                                    switch (type.sew) {
                                    case 8: return data_independent_shift<8>(value, amount, mask);
                                    case 16: return data_independent_shift<16>(value, amount, mask);
                                    case 32: return data_independent_shift<32>(value, amount, mask);
                                    default: return data_independent_shift<64>(value, amount, mask);
                                    }
                                }();
                                set_element(v, vd, i, type.sew, result & mask);
                            } else {
                                std::uint64_t result = 0;
                                if constexpr (Kind == shift_kind::left_logical)
                                    result = (value << amount) & mask;
                                else {
                                    result = value >> amount;
                                    if constexpr (Kind == shift_kind::right_arithmetic) {
                                        const std::uint64_t sign_bit =
                                            std::uint64_t{1} << (type.sew - 1);
                                        const std::uint64_t sign_mask = std::uint64_t{0} -
                                            ((value & sign_bit) >> (type.sew - 1));
                                        result |= sign_mask & (mask ^ (mask >> amount));
                                    }
                                }
                                set_element(v, vd, i, type.sew, result & mask);
                            }
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, mask);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vsll_vv = shift<shift_kind::left_logical, shift_form::vv>;
        using vsll_vx = shift<shift_kind::left_logical, shift_form::vx>;
        using vsll_vi = shift<shift_kind::left_logical, shift_form::vi>;
        using vsrl_vv = shift<shift_kind::right_logical, shift_form::vv>;
        using vsrl_vx = shift<shift_kind::right_logical, shift_form::vx>;
        using vsrl_vi = shift<shift_kind::right_logical, shift_form::vi>;
        using vsra_vv = shift<shift_kind::right_arithmetic, shift_form::vv>;
        using vsra_vx = shift<shift_kind::right_arithmetic, shift_form::vx>;
        using vsra_vi = shift<shift_kind::right_arithmetic, shift_form::vi>;
        enum class scaling_shift_kind : std::uint8_t { right_logical, right_arithmetic };

        template <scaling_shift_kind Kind, shift_form Form>
        struct scaling_shift {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == scaling_shift_kind::right_logical ? 0x2Au : 0x2Bu;
                constexpr unsigned funct3 = Form == shift_form::vv ? 0u :
                                            Form == shift_form::vx ? 4u : 3u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == shift_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == shift_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned shift_mask = type.sew - 1u;
                const std::uint64_t scalar = [&]() -> std::uint64_t {
                    if constexpr (Form == shift_form::vx)
                        return static_cast<std::uint64_t>(c.x.ld(operand));
                    else if constexpr (Form == shift_form::vi)
                        return operand; // uimm5 is zero-extended for vector shifts.
                    else
                        return 0;
                }();

                const std::uint64_t mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                const unsigned vxrm = c.v.csr.vxrm & 3u;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                set_element(c.v, vd, i, type.sew, mask);
                            continue;
                        }

                        const std::uint64_t value = element(sources, vs2, i, type.sew) & mask;
                        const unsigned amount = static_cast<unsigned>([&]() -> std::uint64_t {
                            if constexpr (Form == shift_form::vv)
                                return element(sources, operand, i, type.sew) & shift_mask;
                            else
                                return scalar & shift_mask;
                        }());
                        std::uint64_t shifted = value >> amount;
                        if constexpr (Kind == scaling_shift_kind::right_arithmetic) {
                            if ((value & sign_bit) != 0)
                                shifted |= mask ^ (mask >> amount);
                        }

                        bool increment = false;
                        if (amount != 0) {
                            const bool guard = ((value >> (amount - 1u)) & 1u) != 0;
                            const std::uint64_t discarded_mask =
                                (std::uint64_t{1} << amount) - 1u;
                            const bool discarded_nonzero = (value & discarded_mask) != 0;
                            const bool lower_nonzero = amount > 1u &&
                                (value & ((std::uint64_t{1} << (amount - 1u)) - 1u)) != 0;
                            const bool retained_lsb = (shifted & 1u) != 0;
                            switch (vxrm) {
                                case 0: increment = guard; break; // RNU
                                case 1: increment = guard && (lower_nonzero || retained_lsb); break; // RNE
                                case 2: increment = false; break; // RDN
                                default: increment = !retained_lsb && discarded_nonzero; break; // ROD
                            }
                        }
                        set_element(c.v, vd, i, type.sew,
                                    (shifted + (increment ? 1u : 0u)) & mask);
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(c.v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vssrl_vv = scaling_shift<scaling_shift_kind::right_logical, shift_form::vv>;
        using vssrl_vx = scaling_shift<scaling_shift_kind::right_logical, shift_form::vx>;
        using vssrl_vi = scaling_shift<scaling_shift_kind::right_logical, shift_form::vi>;
        using vssra_vv = scaling_shift<scaling_shift_kind::right_arithmetic, shift_form::vv>;
        using vssra_vx = scaling_shift<scaling_shift_kind::right_arithmetic, shift_form::vx>;
        using vssra_vi = scaling_shift<scaling_shift_kind::right_arithmetic, shift_form::vi>;
        enum class minmax_kind : std::uint8_t { min_unsigned, min_signed, max_unsigned, max_signed };
        enum class minmax_form : std::uint8_t { vv, vx };

        template <minmax_kind Kind, minmax_form Form>
        struct minmax {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned operand = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == minmax_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == minmax_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == minmax_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                }

                constexpr bool is_signed = Kind == minmax_kind::min_signed ||
                                           Kind == minmax_kind::max_signed;
                constexpr bool is_max = Kind == minmax_kind::max_unsigned ||
                                        Kind == minmax_kind::max_signed;
                const std::uint64_t mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t lhs = [&] {
                                if constexpr (Form == minmax_form::vv)
                                    return element(v, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            const std::uint64_t rhs = element(v, vs2, i, type.sew);
                            const std::uint64_t ordered_lhs = is_signed ? lhs ^ sign_bit : lhs;
                            const std::uint64_t ordered_rhs = is_signed ? rhs ^ sign_bit : rhs;
                            const bool take_lhs = is_max ? ordered_lhs > ordered_rhs
                                                         : ordered_lhs < ordered_rhs;
                            set_element(v, vd, i, type.sew, take_lhs ? lhs : rhs);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, mask);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vminu_vv = minmax<minmax_kind::min_unsigned, minmax_form::vv>;
        using vminu_vx = minmax<minmax_kind::min_unsigned, minmax_form::vx>;
        using vmin_vv = minmax<minmax_kind::min_signed, minmax_form::vv>;
        using vmin_vx = minmax<minmax_kind::min_signed, minmax_form::vx>;
        using vmaxu_vv = minmax<minmax_kind::max_unsigned, minmax_form::vv>;
        using vmaxu_vx = minmax<minmax_kind::max_unsigned, minmax_form::vx>;
        using vmax_vv = minmax<minmax_kind::max_signed, minmax_form::vv>;
        using vmax_vx = minmax<minmax_kind::max_signed, minmax_form::vx>;

        enum class compare_kind : std::uint8_t { equal, not_equal, less_unsigned, less_signed, less_equal_unsigned, less_equal_signed, greater_unsigned, greater_signed };
        enum class compare_form : std::uint8_t { vv, vx, vi };

        template <compare_kind Kind, compare_form Form>
        struct compare {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vs2, type) ||
                    (Form == compare_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vs2 == 0 ||
                             (Form == compare_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const auto reserved_overlap = [&](unsigned source) {
                    // Mask elements have EEW=1. When the mask destination overlaps
                    // a wider data source, RVV permits only the source group's
                    // lowest-numbered register to be shared.
                    return vd > source && vd < source + group_regs;
                };
                if (reserved_overlap(vs2) ||
                    (Form == compare_form::vv && reserved_overlap(operand)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == compare_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                } else if constexpr (Form == compare_form::vi) {
                    const unsigned imm = operand & 0x1Fu;
                    const std::int64_t simm = (imm & 0x10u) != 0
                        ? static_cast<std::int64_t>(imm) - 32
                        : static_cast<std::int64_t>(imm);
                    scalar = static_cast<std::uint64_t>(simm) & element_mask(type.sew);
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;

                // Comparison results are packed mask bits, independent of SEW/LMUL.
                // Stage writes so vd=v0 and any source/destination overlap preserve
                // all predicate and source bits until the operation has finished.
                auto result = v.reg[vd];
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        bool bit = ((result[static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t lhs = [&]() {
                                if constexpr (Form == compare_form::vv)
                                    return element(v, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            const std::uint64_t rhs = element(v, vs2, i, type.sew);
                            if constexpr (Kind == compare_kind::equal)
                                bit = lhs == rhs;
                            else if constexpr (Kind == compare_kind::not_equal)
                                bit = lhs != rhs;
                            else {
                                constexpr bool signed_compare =
                                    Kind == compare_kind::less_signed ||
                                    Kind == compare_kind::less_equal_signed ||
                                    Kind == compare_kind::greater_signed;
                                constexpr bool greater = Kind == compare_kind::greater_unsigned ||
                                                         Kind == compare_kind::greater_signed;
                                constexpr bool inclusive = Kind == compare_kind::less_equal_unsigned ||
                                                           Kind == compare_kind::less_equal_signed;
                                const std::uint64_t sign = std::uint64_t{1} << (type.sew - 1);
                                const std::uint64_t ordered_lhs = signed_compare ? lhs ^ sign : lhs;
                                const std::uint64_t ordered_rhs = signed_compare ? rhs ^ sign : rhs;
                                bit = greater
                                    ? ordered_rhs > ordered_lhs
                                    : inclusive ? ordered_rhs <= ordered_lhs
                                                : ordered_rhs < ordered_lhs;
                            }
                        } else if (vma) {
                            bit = true;
                        }

                        const std::uint64_t bit_mask = std::uint64_t{1} << (i % 64);
                        auto& word = result[static_cast<unsigned>(i / 64)];
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                            const std::uint64_t value_mask =
                                std::uint64_t{0} - static_cast<std::uint64_t>(bit);
                            word = (word & ~bit_mask) | (bit_mask & value_mask);
                        } else {
                            word = bit ? (word | bit_mask) : (word & ~bit_mask);
                        }
                    }

                    // Mask destination tails are always agnostic, irrespective of vta.
                    for (std::uint64_t i = vl; i < type.vlmax; ++i)
                        result[static_cast<unsigned>(i / 64)] |=
                            std::uint64_t{1} << (i % 64);
                    v.reg[vd] = result;
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vmseq_vv = compare<compare_kind::equal, compare_form::vv>;
        using vmseq_vx = compare<compare_kind::equal, compare_form::vx>;
        using vmseq_vi = compare<compare_kind::equal, compare_form::vi>;
        using vmsne_vv = compare<compare_kind::not_equal, compare_form::vv>;
        using vmsne_vx = compare<compare_kind::not_equal, compare_form::vx>;
        using vmsne_vi = compare<compare_kind::not_equal, compare_form::vi>;
        using vmsltu_vv = compare<compare_kind::less_unsigned, compare_form::vv>;
        using vmsltu_vx = compare<compare_kind::less_unsigned, compare_form::vx>;
        using vmslt_vv = compare<compare_kind::less_signed, compare_form::vv>;
        using vmslt_vx = compare<compare_kind::less_signed, compare_form::vx>;
        using vmsleu_vv = compare<compare_kind::less_equal_unsigned, compare_form::vv>;
        using vmsleu_vx = compare<compare_kind::less_equal_unsigned, compare_form::vx>;
        using vmsleu_vi = compare<compare_kind::less_equal_unsigned, compare_form::vi>;
        using vmsle_vv = compare<compare_kind::less_equal_signed, compare_form::vv>;
        using vmsle_vx = compare<compare_kind::less_equal_signed, compare_form::vx>;
        using vmsle_vi = compare<compare_kind::less_equal_signed, compare_form::vi>;
        using vmsgtu_vx = compare<compare_kind::greater_unsigned, compare_form::vx>;
        using vmsgtu_vi = compare<compare_kind::greater_unsigned, compare_form::vi>;
        using vmsgt_vx = compare<compare_kind::greater_signed, compare_form::vx>;
        using vmsgt_vi = compare<compare_kind::greater_signed, compare_form::vi>;

        template <unsigned Funct6>
        struct mask_boolean {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 12) & 7u) != 2u || ((raw >> 25) & 1u) == 0 ||
                    ((raw >> 26) & 0x3Fu) != Funct6)
                    return make_trap(illegal_instruction{raw});
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs1 = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                // Snapshot sources so vd may overlap either source, including v0.
                const auto lhs = c.v.reg[vs1];
                const auto rhs = c.v.reg[vs2];
                auto result = c.v.reg[vd];
                if (vstart < vl) {
                    const std::uint64_t body_end = std::min(
                        vl, static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits));
                    for (std::uint64_t i = vstart; i < body_end; ++i) {
                        const unsigned word = static_cast<unsigned>(i / 64);
                        const std::uint64_t bit = std::uint64_t{1} << (i % 64);
                        const bool a = (lhs[word] & bit) != 0;
                        const bool b = (rhs[word] & bit) != 0;
                        bool value = false;
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                            if constexpr (Funct6 == 0x19)      value = a & b;
                            else if constexpr (Funct6 == 0x1D) value = !(a & b);
                            else if constexpr (Funct6 == 0x18) value = b & !a;
                            else if constexpr (Funct6 == 0x1B) value = a ^ b;
                            else if constexpr (Funct6 == 0x1A) value = a | b;
                            else if constexpr (Funct6 == 0x1E) value = !(a | b);
                            else if constexpr (Funct6 == 0x1C) value = b | !a;
                            else if constexpr (Funct6 == 0x1F) value = !(a ^ b);
                            const std::uint64_t value_mask = std::uint64_t{0} -
                                                             static_cast<std::uint64_t>(value);
                            result[word] = (result[word] & ~bit) | (value_mask & bit);
                        } else {
                            if constexpr (Funct6 == 0x19)      value = a && b;
                            else if constexpr (Funct6 == 0x1D) value = !(a && b);
                            else if constexpr (Funct6 == 0x18) value = b && !a;
                            else if constexpr (Funct6 == 0x1B) value = a != b;
                            else if constexpr (Funct6 == 0x1A) value = a || b;
                            else if constexpr (Funct6 == 0x1E) value = !(a || b);
                            else if constexpr (Funct6 == 0x1C) value = b || !a;
                            else if constexpr (Funct6 == 0x1F) value = a == b;
                            if (value) result[word] |= bit;
                            else result[word] &= ~bit;
                        }
                    }
                    // Mask destination tails are always agnostic; vm=1 means
                    // vma/predicate masking does not apply to this instruction.
                    for (std::uint64_t i = vl;
                         i < ::cvm2::detail::reg::vector_vlen_bits; ++i)
                        result[static_cast<unsigned>(i / 64)] |=
                            std::uint64_t{1} << (i % 64);
                    c.v.reg[vd] = result;
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vmand_mm = mask_boolean<0x19>;
        using vmnand_mm = mask_boolean<0x1D>;
        using vmandn_mm = mask_boolean<0x18>;
        using vmxor_mm = mask_boolean<0x1B>;
        using vmor_mm = mask_boolean<0x1A>;
        using vmnor_mm = mask_boolean<0x1E>;
        using vmorn_mm = mask_boolean<0x1C>;
        using vmxnor_mm = mask_boolean<0x1F>;


        enum class carry_kind : std::uint8_t { add, add_to_mask, sub, sub_to_mask };
        enum class carry_form : std::uint8_t { vv, vx, vi };

        template <carry_kind Kind, carry_form Form>
        struct carry_chain {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == carry_kind::add ? 0x10u :
                    Kind == carry_kind::add_to_mask ? 0x11u :
                    Kind == carry_kind::sub ? 0x12u : 0x13u;
                constexpr unsigned funct3 = Form == carry_form::vv ? 0u :
                    Form == carry_form::vx ? 4u : 3u;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3 ||
                    ((Kind == carry_kind::add || Kind == carry_kind::sub) && vm))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                constexpr bool mask_result = Kind == carry_kind::add_to_mask ||
                                             Kind == carry_kind::sub_to_mask;
                const bool carry_input = !vm;
                if (!valid_group(vs2, type) ||
                    (Form == carry_form::vv && !valid_group(operand, type)) ||
                    (!mask_result && vd == 0) ||
                    (!mask_result && !valid_group(vd, type)) ||
                    (carry_input && (vs2 == 0 ||
                                     (Form == carry_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                if constexpr (mask_result) {
                    const unsigned source_span = type.lmul_den == 1 ? type.lmul_num : 1u;
                    const auto illegal_mask_overlap = [&](unsigned source) {
                        // A mask destination may overlap only the low register of
                        // a source group when the source has EMUL greater than one.
                        return source_span > 1 && vd > source && vd < source + source_span;
                    };
                    if (illegal_mask_overlap(vs2) ||
                        (Form == carry_form::vv && illegal_mask_overlap(operand)))
                        return make_trap(illegal_instruction{raw});
                }

                std::uint64_t scalar = 0;
                if constexpr (Form == carry_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                } else if constexpr (Form == carry_form::vi) {
                    const unsigned imm = operand & 0x1Fu;
                    scalar = (imm & 0x10u) != 0 ? (0xFFFFFFFFFFFFFFE0ull | imm) : imm;
                    scalar &= element_mask(type.sew);
                }

                auto& v = c.v;
                const auto sources = v;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                if (vstart < vl) {
                    if constexpr (mask_result) {
                        auto result = v.reg[vd];
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const std::uint64_t a = Form == carry_form::vv
                                ? element(sources, operand, i, type.sew) : scalar;
                            const std::uint64_t b = element(sources, vs2, i, type.sew);
                            const bool carry_in = !vm &&
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            std::uint64_t carry_result;
                            if constexpr (Kind == carry_kind::add_to_mask) {
                                const std::uint64_t mask = element_mask(type.sew);
                                const std::uint64_t sum = (a + b) & mask;
                                if constexpr (std::is_base_of_v<
                                                  ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                    const std::uint64_t carry_without_input =
                                        ((a & b) | ((a | b) & ~sum)) >> (type.sew - 1u);
                                    const std::uint64_t carry_from_input =
                                        (static_cast<std::uint64_t>(carry_in) & static_cast<std::uint64_t>(sum == mask));
                                    carry_result = (carry_without_input | carry_from_input) & 1u;
                                } else {
                                    const bool first_carry = type.sew == 64 ? (a + b) < a : (a + b) > mask;
                                    carry_result = first_carry || (carry_in && sum == mask);
                                }
                            } else if constexpr (std::is_base_of_v<
                                                     ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                const std::uint64_t mask = element_mask(type.sew);
                                const std::uint64_t difference = (b - a - static_cast<unsigned>(carry_in)) & mask;
                                const std::uint64_t borrow =
                                    ((~b & a) | (~(b ^ a) & difference)) >> (type.sew - 1u);
                                carry_result = borrow & 1u;
                            } else {
                                carry_result = b < a || (carry_in && b == a);
                            }
                            const std::uint64_t bit = std::uint64_t{1} << (i % 64);
                            auto& word = result[static_cast<unsigned>(i / 64)];
                            if constexpr (std::is_base_of_v<
                                              ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                const std::uint64_t carry_mask = std::uint64_t{0} - carry_result;
                                word ^= (word ^ carry_mask) & bit;
                            } else {
                                word = carry_result ? (word | bit) : (word & ~bit);
                            }
                        }
                        // Mask-result tails are always agnostic when the body executes.
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            result[static_cast<unsigned>(i / 64)] |=
                                std::uint64_t{1} << (i % 64);
                        v.reg[vd] = result;
                    } else {
                        for (std::uint64_t i = vstart; i < vl; ++i) {
                            const std::uint64_t a = Form == carry_form::vv
                                ? element(sources, operand, i, type.sew) : scalar;
                            const std::uint64_t b = element(sources, vs2, i, type.sew);
                            const bool carry_in =
                                ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                            const std::uint64_t value = Kind == carry_kind::add
                                ? a + b + static_cast<unsigned>(carry_in)
                                : b - a - static_cast<unsigned>(carry_in);
                            set_element(v, vd, i, type.sew, value & element_mask(type.sew));
                        }
                        if (((c.v.csr.vtype >> 6) & 1u) != 0)
                            for (std::uint64_t i = vl; i < type.vlmax; ++i)
                                set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vadc_vv = carry_chain<carry_kind::add, carry_form::vv>;
        using vadc_vx = carry_chain<carry_kind::add, carry_form::vx>;
        using vadc_vi = carry_chain<carry_kind::add, carry_form::vi>;
        using vmadc_vv = carry_chain<carry_kind::add_to_mask, carry_form::vv>;
        using vmadc_vx = carry_chain<carry_kind::add_to_mask, carry_form::vx>;
        using vmadc_vi = carry_chain<carry_kind::add_to_mask, carry_form::vi>;
        using vsbc_vv = carry_chain<carry_kind::sub, carry_form::vv>;
        using vsbc_vx = carry_chain<carry_kind::sub, carry_form::vx>;
        using vmsbc_vv = carry_chain<carry_kind::sub_to_mask, carry_form::vv>;
        using vmsbc_vx = carry_chain<carry_kind::sub_to_mask, carry_form::vx>;

        struct integer_extend {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (((raw >> 26) & 0x3Fu) != 0x12u || ((raw >> 12) & 7u) != 2u)
                    return make_trap(illegal_instruction{raw});

                const unsigned selector = (raw >> 15) & 0x1Fu;
                unsigned ratio = 0;
                bool signed_extend = false;
                switch (selector) {
                case 6: ratio = 2; break; // vzext.vf2
                case 4: ratio = 4; break; // vzext.vf4
                case 2: ratio = 8; break; // vzext.vf8
                case 7: ratio = 2; signed_extend = true; break;
                case 5: ratio = 4; signed_extend = true; break;
                case 3: ratio = 8; signed_extend = true; break;
                default: return make_trap(illegal_instruction{raw});
                }

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew < 8u * ratio)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                decoded_vtype source_type = type;
                if (source_type.lmul_num % ratio == 0)
                    source_type.lmul_num /= ratio;
                else
                    source_type.lmul_den *= ratio;
                if (source_type.lmul_num * 8u < source_type.lmul_den)
                    return make_trap(illegal_instruction{raw});
                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                if (!valid_group(vd, type) || !valid_group(vs2, source_type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned dest_span = group_span(type);
                const unsigned source_span = group_span(source_type);
                const bool overlap = vd < vs2 + source_span && vs2 < vd + dest_span;
                if (overlap && !(source_type.lmul_den == 1 &&
                                 source_type.lmul_num < type.lmul_num &&
                                 vs2 == vd + dest_span - source_span))
                    return make_trap(illegal_instruction{raw});

                const auto sources = c.v;
                auto& v = c.v;
                const unsigned source_sew = type.sew / ratio;
                const std::uint64_t source_mask = element_mask(source_sew);
                const std::uint64_t dest_mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (source_sew - 1u);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || overlap)
                                set_element(v, vd, i, type.sew, dest_mask);
                            continue;
                        }
                        std::uint64_t value = element(sources, vs2, i, source_sew) & source_mask;
                        const std::uint64_t sign_fill = std::uint64_t{0} -
                            (((value & sign_bit) >> (source_sew - 1u)) &
                             static_cast<std::uint64_t>(signed_extend));
                        value |= sign_fill & ~source_mask;
                        set_element(v, vd, i, type.sew, value & dest_mask);
                    }
                    if (vta || overlap) {
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(v, vd, i, type.sew, dest_mask);
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        enum class average_kind : std::uint8_t { add_unsigned, add_signed, sub_unsigned, sub_signed };
        enum class average_form : std::uint8_t { vv, vx };

        template <average_kind Kind, average_form Form>
        struct average {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr bool is_unsigned = Kind == average_kind::add_unsigned ||
                                             Kind == average_kind::sub_unsigned;
                constexpr bool is_add = Kind == average_kind::add_unsigned ||
                                        Kind == average_kind::add_signed;
                constexpr unsigned funct6 = Kind == average_kind::add_unsigned ? 0x08u :
                                            Kind == average_kind::add_signed ? 0x09u :
                                            Kind == average_kind::sub_unsigned ? 0x0Au : 0x0Bu;
                constexpr unsigned funct3 = Form == average_form::vv ? 2u : 6u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == average_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == average_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == average_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                }
                const unsigned vxrm = c.v.csr.vxrm & 3u;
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
                            if (vma) set_element(v, vd, i, type.sew, element_mask(type.sew));
                            continue;
                        }
                        const std::uint64_t mask = element_mask(type.sew);
                        const std::uint64_t a = element(v, vs2, i, type.sew);
                        const std::uint64_t b = Form == average_form::vv
                            ? element(v, operand, i, type.sew) : scalar;
                        const bool remainder = ((a ^ b) & 1u) != 0;
                        std::uint64_t quotient;
                        if constexpr (is_unsigned) {
                            if constexpr (is_add) {
                                quotient = (a >> 1) + (b >> 1) + ((a & 1u) + (b & 1u)) / 2u;
                            } else {
                                quotient = ((a - b) & mask) >> 1;
                            }
                        } else {
                            const std::uint64_t sign = std::uint64_t{1} << (type.sew - 1);
                            const std::uint64_t complement_b = (~b) & mask;
                            const std::uint64_t xor_term = is_add ? (a ^ b) : (a ^ complement_b);
                            const std::uint64_t shifted = (xor_term >> 1) |
                                ((xor_term & sign) ? sign : 0u);
                            quotient = is_add ? ((a & b) + shifted) & mask
                                              : ((a & complement_b) + shifted) & mask;
                            if constexpr (!is_add) {
                                if (((a ^ b) & 1u) == 0)
                                    quotient = (quotient + 1u) & mask;
                            }
                        }
                        if (remainder && (vxrm == 0 || (vxrm == 1 && (quotient & 1u)) || vxrm == 3)) {
                            if (vxrm == 3) quotient |= 1u;
                            else quotient = (quotient + 1u) & mask;
                        }
                        set_element(v, vd, i, type.sew,
                                    quotient & mask);
                    }
                    if (vta) {
                        const std::uint64_t tail_end = std::max(type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vadd_vx {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned rs1 = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = static_cast<std::uint64_t>(c.x.ld(rs1));
                scalar = sign_extend_scalar<Regs>(scalar, type.sew);

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew,
                                        (value + scalar) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vsub_vx {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned rs1 = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                // Match vadd.vx: sign-extend the XLEN scalar only when SEW is wider.
                std::uint64_t scalar = static_cast<std::uint64_t>(c.x.ld(rs1));
                scalar = sign_extend_scalar<Regs>(scalar, type.sew);

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew,
                                        (value - scalar) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vrsub_vx {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned rs1 = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = static_cast<std::uint64_t>(c.x.ld(rs1));
                scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew,
                                        (scalar - value) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vrsub_vi {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned imm_bits = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::int64_t simm = (imm_bits & 0x10u) != 0
                    ? static_cast<std::int64_t>(imm_bits) - 32
                    : static_cast<std::int64_t>(imm_bits);
                const std::uint64_t scalar = static_cast<std::uint64_t>(simm) &
                                             element_mask(type.sew);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew,
                                        (scalar - value) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        struct vadd_vi {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned imm_bits = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                // OPIVI carries a signed 5-bit immediate, sign-extended to SEW.
                const std::int64_t simm = (imm_bits & 0x10u) != 0
                    ? static_cast<std::int64_t>(imm_bits) - 32
                    : static_cast<std::int64_t>(imm_bits);
                const std::uint64_t scalar = static_cast<std::uint64_t>(simm) & element_mask(type.sew);
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t value = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew,
                                        (value + scalar) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vsub_vv {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned vs1 = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs1, type) ||
                    !valid_group(vs2, type) || (!vm && (vd == 0 || vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t a = element(v, vs1, i, type.sew);
                            const std::uint64_t b = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew, (b - a) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        enum class divide_kind : std::uint8_t { div_unsigned, div_signed, rem_unsigned, rem_signed };
        enum class divide_form : std::uint8_t { vv, vx };

        template <divide_kind Kind, divide_form Form>
        struct divide {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == divide_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == divide_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == divide_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                // Snapshot the register file so writes to vd cannot change later
                // source values when the legal groups overlap.
                const auto sources = v;
                const std::uint64_t mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1);

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t dividend = element(sources, vs2, i, type.sew);
                            const std::uint64_t divisor = [&]() {
                                if constexpr (Form == divide_form::vv)
                                    return element(sources, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            std::uint64_t result = 0;
                            if constexpr (Kind == divide_kind::div_unsigned ||
                                          Kind == divide_kind::rem_unsigned) {
                                if constexpr (Kind == divide_kind::div_unsigned)
                                    result = divisor == 0 ? mask : dividend / divisor;
                                else
                                    result = divisor == 0 ? dividend : dividend % divisor;
                            } else {
                                const bool dividend_negative = (dividend & sign_bit) != 0;
                                const bool divisor_negative = (divisor & sign_bit) != 0;
                                const std::uint64_t dividend_magnitude = dividend_negative
                                    ? ((~dividend + 1u) & mask) : dividend;
                                const std::uint64_t divisor_magnitude = divisor_negative
                                    ? ((~divisor + 1u) & mask) : divisor;
                                if constexpr (Kind == divide_kind::div_signed) {
                                    if (divisor == 0) {
                                        result = mask;
                                    } else {
                                        result = dividend_magnitude / divisor_magnitude;
                                        if (dividend_negative != divisor_negative)
                                            result = (~result + 1u) & mask;
                                    }
                                } else {
                                    if (divisor == 0) {
                                        result = dividend;
                                    } else {
                                        result = dividend_magnitude % divisor_magnitude;
                                        if (dividend_negative)
                                            result = (~result + 1u) & mask;
                                    }
                                }
                            }
                            set_element(v, vd, i, type.sew, result & mask);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, mask);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vdivu_vv = divide<divide_kind::div_unsigned, divide_form::vv>;
        using vdivu_vx = divide<divide_kind::div_unsigned, divide_form::vx>;
        using vdiv_vv = divide<divide_kind::div_signed, divide_form::vv>;
        using vdiv_vx = divide<divide_kind::div_signed, divide_form::vx>;
        using vremu_vv = divide<divide_kind::rem_unsigned, divide_form::vv>;
        using vremu_vx = divide<divide_kind::rem_unsigned, divide_form::vx>;
        using vrem_vv = divide<divide_kind::rem_signed, divide_form::vv>;
        using vrem_vx = divide<divide_kind::rem_signed, divide_form::vx>;

        enum class widening_arith_kind : std::uint8_t { add_unsigned, add_signed, sub_unsigned, sub_signed };
        enum class widening_arith_form : std::uint8_t { vv, vx, wv, wx };

        template <widening_arith_kind Kind, widening_arith_form Form>
        struct widening_arith {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr bool wide_form = Form == widening_arith_form::wv ||
                                           Form == widening_arith_form::wx;
                constexpr unsigned operation_offset =
                    Kind == widening_arith_kind::add_unsigned ? 0u :
                    Kind == widening_arith_kind::add_signed ? 1u :
                    Kind == widening_arith_kind::sub_unsigned ? 2u : 3u;
                constexpr unsigned funct6 = (wide_form ? 0x34u : 0x30u) + operation_offset;
                constexpr bool vector_operand = Form == widening_arith_form::vv ||
                                                Form == widening_arith_form::wv;
                constexpr unsigned funct3 = Form == widening_arith_form::vv ? 2u :
                                            Form == widening_arith_form::vx ? 6u :
                                            Form == widening_arith_form::wv ? 2u : 6u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew > 32u ||
                    type.lmul_num * 2u > type.lmul_den * 8u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                decoded_vtype dest_type = type;
                dest_type.lmul_num *= 2u;
                if (!valid_group(vd, dest_type) ||
                    !valid_group(vs2, wide_form ? dest_type : type) ||
                    (vector_operand && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (vector_operand && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                const auto overlaps = [&](unsigned a, const decoded_vtype& at,
                                          unsigned b, const decoded_vtype& bt) {
                    const unsigned as = group_span(at);
                    const unsigned bs = group_span(bt);
                    return a < b + bs && b < a + as;
                };
                const auto legal_widening_overlap = [&](unsigned source) {
                    return type.lmul_den == 1 && dest_type.lmul_den == 1 &&
                           type.lmul_num < dest_type.lmul_num &&
                           source == vd + dest_type.lmul_num - type.lmul_num;
                };
                if constexpr (wide_form && vector_operand) {
                    if (overlaps(vs2, dest_type, operand, type))
                        return make_trap(illegal_instruction{raw});
                }
                bool widening_overlap = false;
                if constexpr (!wide_form) {
                    if (overlaps(vd, dest_type, vs2, type)) {
                        if (!legal_widening_overlap(vs2))
                            return make_trap(illegal_instruction{raw});
                        widening_overlap = true;
                    }
                }
                if constexpr (vector_operand) {
                    if (overlaps(vd, dest_type, operand, type)) {
                        if (!legal_widening_overlap(operand))
                            return make_trap(illegal_instruction{raw});
                        widening_overlap = true;
                    }
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                std::uint64_t scalar = 0;
                if constexpr (Form == widening_arith_form::vx || Form == widening_arith_form::wx)
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand)) & element_mask(type.sew);

                constexpr bool signed_op = Kind == widening_arith_kind::add_signed ||
                                           Kind == widening_arith_kind::sub_signed;
                constexpr bool subtract = Kind == widening_arith_kind::sub_signed ||
                                          Kind == widening_arith_kind::sub_unsigned;
                const unsigned wide_sew = type.sew * 2u;
                const std::uint64_t wide_mask = element_mask(wide_sew);
                const std::uint64_t source_mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                const auto extend = [&](std::uint64_t value) {
                    value &= source_mask;
                    if constexpr (signed_op) {
                        const std::uint64_t sign_fill = std::uint64_t{0} -
                            ((value & sign_bit) >> (type.sew - 1u));
                        value |= sign_fill & ~source_mask;
                    }
                    return value;
                };

                auto& v = c.v;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || widening_overlap)
                                set_element(v, vd, i, wide_sew, wide_mask);
                            continue;
                        }
                        const std::uint64_t a = [&]() {
                            if constexpr (wide_form)
                                return element(sources, vs2, i, wide_sew);
                            else
                                return extend(element(sources, vs2, i, type.sew));
                        }();
                        const std::uint64_t b = [&]() {
                            if constexpr (Form == widening_arith_form::vv ||
                                          Form == widening_arith_form::wv)
                                return extend(element(sources, operand, i, type.sew));
                            else
                                return extend(scalar);
                        }();
                        const std::uint64_t result = subtract ? a - b : a + b;
                        set_element(v, vd, i, wide_sew, result & wide_mask);
                    }
                    if (vta || widening_overlap) {
                        for (std::uint64_t i = vl; i < dest_type.vlmax; ++i)
                            set_element(v, vd, i, wide_sew, wide_mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vwaddu_vv = widening_arith<widening_arith_kind::add_unsigned, widening_arith_form::vv>;
        using vwaddu_vx = widening_arith<widening_arith_kind::add_unsigned, widening_arith_form::vx>;
        using vwadd_vv = widening_arith<widening_arith_kind::add_signed, widening_arith_form::vv>;
        using vwadd_vx = widening_arith<widening_arith_kind::add_signed, widening_arith_form::vx>;
        using vwsubu_vv = widening_arith<widening_arith_kind::sub_unsigned, widening_arith_form::vv>;
        using vwsubu_vx = widening_arith<widening_arith_kind::sub_unsigned, widening_arith_form::vx>;
        using vwsub_vv = widening_arith<widening_arith_kind::sub_signed, widening_arith_form::vv>;
        using vwsub_vx = widening_arith<widening_arith_kind::sub_signed, widening_arith_form::vx>;
        using vwaddu_wv = widening_arith<widening_arith_kind::add_unsigned, widening_arith_form::wv>;
        using vwaddu_wx = widening_arith<widening_arith_kind::add_unsigned, widening_arith_form::wx>;
        using vwadd_wv = widening_arith<widening_arith_kind::add_signed, widening_arith_form::wv>;
        using vwadd_wx = widening_arith<widening_arith_kind::add_signed, widening_arith_form::wx>;
        using vwsubu_wv = widening_arith<widening_arith_kind::sub_unsigned, widening_arith_form::wv>;
        using vwsubu_wx = widening_arith<widening_arith_kind::sub_unsigned, widening_arith_form::wx>;
        using vwsub_wv = widening_arith<widening_arith_kind::sub_signed, widening_arith_form::wv>;
        using vwsub_wx = widening_arith<widening_arith_kind::sub_signed, widening_arith_form::wx>;

        enum class widening_multiply_kind : std::uint8_t { unsigned_, signed_, signed_unsigned };
        enum class widening_multiply_form : std::uint8_t { vv, vx };

        template <widening_multiply_kind Kind, widening_multiply_form Form>
        struct widening_multiply {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == widening_multiply_kind::unsigned_ ? 0x38u :
                                            Kind == widening_multiply_kind::signed_unsigned ? 0x3Au :
                                            0x3Bu;
                constexpr unsigned funct3 = Form == widening_multiply_form::vv ? 2u : 6u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew > 32u ||
                    type.lmul_num * 2u > type.lmul_den * 8u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                decoded_vtype dest_type = type;
                dest_type.lmul_num *= 2u;
                if (!valid_group(vd, dest_type) || !valid_group(vs2, type) ||
                    (Form == widening_multiply_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == widening_multiply_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                const auto overlaps = [&](unsigned a, const decoded_vtype& at,
                                          unsigned b, const decoded_vtype& bt) {
                    return a < b + group_span(bt) && b < a + group_span(at);
                };
                const auto legal_widening_overlap = [&](unsigned source) {
                    return type.lmul_den == 1 && dest_type.lmul_den == 1 &&
                           type.lmul_num < dest_type.lmul_num &&
                           source == vd + dest_type.lmul_num - type.lmul_num;
                };
                bool widening_overlap = false;
                if (overlaps(vd, dest_type, vs2, type)) {
                    if (!legal_widening_overlap(vs2))
                        return make_trap(illegal_instruction{raw});
                    widening_overlap = true;
                }
                if constexpr (Form == widening_multiply_form::vv) {
                    if (overlaps(vd, dest_type, operand, type)) {
                        if (!legal_widening_overlap(operand))
                            return make_trap(illegal_instruction{raw});
                        widening_overlap = true;
                    }
                }

                std::uint64_t scalar = 0;
                if constexpr (Form == widening_multiply_form::vx)
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand)) & element_mask(type.sew);

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                const unsigned wide_sew = type.sew * 2u;
                const std::uint64_t narrow_mask = element_mask(type.sew);
                const std::uint64_t wide_mask = element_mask(wide_sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                const auto sign_extend = [&](std::uint64_t value) {
                    value &= narrow_mask;
                    const std::uint64_t sign_fill = std::uint64_t{0} -
                        ((value & sign_bit) >> (type.sew - 1u));
                    return value | (sign_fill & ~narrow_mask);
                };

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || widening_overlap)
                                set_element(c.v, vd, i, wide_sew, wide_mask);
                            continue;
                        }
                        const std::uint64_t a_bits = element(sources, vs2, i, type.sew);
                        const std::uint64_t b_bits = [&]() {
                            if constexpr (Form == widening_multiply_form::vv)
                                return element(sources, operand, i, type.sew);
                            else
                                return scalar;
                        }();
                        const std::uint64_t a = Kind == widening_multiply_kind::unsigned_
                            ? a_bits : sign_extend(a_bits);
                        const std::uint64_t b = Kind == widening_multiply_kind::signed_
                            ? sign_extend(b_bits) : b_bits;
                        std::uint64_t product = 0;
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                            constexpr bool signed_a = Kind != widening_multiply_kind::unsigned_;
                            constexpr bool signed_b = Kind == widening_multiply_kind::signed_;
                            product = multiply_fixed_widening<signed_a, signed_b>(
                                type.sew, a_bits, b_bits);
                        } else {
                            product = (a * b) & wide_mask;
                        }
                        set_element(c.v, vd, i, wide_sew, product);
                    }
                    if (vta || widening_overlap)
                        for (std::uint64_t i = vl; i < dest_type.vlmax; ++i)
                            set_element(c.v, vd, i, wide_sew, wide_mask);
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vwmulu_vv = widening_multiply<widening_multiply_kind::unsigned_, widening_multiply_form::vv>;
        using vwmulu_vx = widening_multiply<widening_multiply_kind::unsigned_, widening_multiply_form::vx>;
        using vwmul_vv = widening_multiply<widening_multiply_kind::signed_, widening_multiply_form::vv>;
        using vwmul_vx = widening_multiply<widening_multiply_kind::signed_, widening_multiply_form::vx>;
        using vwmulsu_vv = widening_multiply<widening_multiply_kind::signed_unsigned, widening_multiply_form::vv>;
        using vwmulsu_vx = widening_multiply<widening_multiply_kind::signed_unsigned, widening_multiply_form::vx>;

        enum class reduction_kind : std::uint8_t { sum, bit_and, bit_or, bit_xor, min_unsigned, min_signed, max_unsigned, max_signed };

        template <reduction_kind Kind>
        struct reduction {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = static_cast<unsigned>(Kind);
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != 2u)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});
                if (c.v.csr.vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned seed_reg = (raw >> 15) & 0x1Fu;
                const unsigned source_reg = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(source_reg, type) ||
                    (!vm && (seed_reg == 0 || source_reg == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                if (vl != 0) {
                    const auto sources = c.v;
                    const std::uint64_t mask = element_mask(type.sew);
                    const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                    std::uint64_t result = element(sources, seed_reg, 0, type.sew) & mask;
                    for (std::uint64_t i = 0; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active)
                            continue;
                        const std::uint64_t value = element(sources, source_reg, i, type.sew) & mask;
                        if constexpr (Kind == reduction_kind::sum)
                            result = (result + value) & mask;
                        else if constexpr (Kind == reduction_kind::bit_and)
                            result &= value;
                        else if constexpr (Kind == reduction_kind::bit_or)
                            result |= value;
                        else if constexpr (Kind == reduction_kind::bit_xor)
                            result ^= value;
                        else if constexpr (Kind == reduction_kind::min_unsigned)
                            result = std::min(result, value);
                        else if constexpr (Kind == reduction_kind::max_unsigned)
                            result = std::max(result, value);
                        else {
                            const std::uint64_t ordered_result = result ^ sign_bit;
                            const std::uint64_t ordered_value = value ^ sign_bit;
                            const bool choose_value = Kind == reduction_kind::min_signed
                                ? ordered_value < ordered_result : ordered_value > ordered_result;
                            if (choose_value)
                                result = value;
                        }
                    }
                    set_element(c.v, vd, 0, type.sew, result);
                    if (((c.v.csr.vtype >> 6) & 1u) != 0) {
                        const std::uint64_t tail_end =
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew);
                        for (std::uint64_t i = 1; i < tail_end; ++i)
                            set_element(c.v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vredsum = reduction<reduction_kind::sum>;
        using vredand = reduction<reduction_kind::bit_and>;
        using vredor = reduction<reduction_kind::bit_or>;
        using vredxor = reduction<reduction_kind::bit_xor>;
        using vredminu = reduction<reduction_kind::min_unsigned>;
        using vredmin = reduction<reduction_kind::min_signed>;
        using vredmaxu = reduction<reduction_kind::max_unsigned>;
        using vredmax = reduction<reduction_kind::max_signed>;

        template <bool Signed>
        struct widening_reduction {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Signed ? 0x31u : 0x30u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != 0u)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) ||
                    type.sew * 2u > ::cvm2::detail::reg::vector_elen_bits) {
                    if (c.v.csr.vstart != 0)
                        c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }
                if (c.v.csr.vstart != 0) {
                    c.v.csr.vstart = 0;
                    return make_trap(illegal_instruction{raw});
                }

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned seed_reg = (raw >> 15) & 0x1Fu;
                const unsigned source_reg = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(source_reg, type) ||
                    (!vm && (seed_reg == 0 || source_reg == 0)))
                    return make_trap(illegal_instruction{raw});

                const unsigned source_span = type.lmul_den == 1 ? type.lmul_num : 1u;
                if (seed_reg >= source_reg && seed_reg < source_reg + source_span)
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                if (vl != 0) {
                    const auto sources = c.v;
                    const unsigned wide_sew = type.sew * 2u;
                    const std::uint64_t wide_mask = element_mask(wide_sew);
                    const std::uint64_t narrow_mask = element_mask(type.sew);
                    std::uint64_t result = element(sources, seed_reg, 0, wide_sew) & wide_mask;
                    for (std::uint64_t i = 0; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active)
                            continue;
                        std::uint64_t value = element(sources, source_reg, i, type.sew) & narrow_mask;
                        if constexpr (Signed) {
                            const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                            if ((value & sign_bit) != 0)
                                value |= ~narrow_mask;
                        }
                        result = (result + value) & wide_mask;
                    }

                    set_element(c.v, vd, 0, wide_sew, result);
                    if (((c.v.csr.vtype >> 6) & 1u) != 0) {
                        const std::uint64_t tail_end =
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / wide_sew);
                        for (std::uint64_t i = 1; i < tail_end; ++i)
                            set_element(c.v, vd, i, wide_sew, wide_mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vwredsumu = widening_reduction<false>;
        using vwredsum = widening_reduction<true>;

        enum class saturating_arith_kind : std::uint8_t { add_unsigned, add_signed, sub_unsigned, sub_signed };
        enum class saturating_arith_form : std::uint8_t { vv, vx, vi };

        template <saturating_arith_kind Kind, saturating_arith_form Form>
        struct saturating_arith {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == saturating_arith_kind::add_unsigned ? 0x20u :
                                            Kind == saturating_arith_kind::add_signed ? 0x21u :
                                            Kind == saturating_arith_kind::sub_unsigned ? 0x22u : 0x23u;
                constexpr unsigned funct3 = Form == saturating_arith_form::vv ? 2u :
                                            Form == saturating_arith_form::vx ? 6u : 3u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});
                if constexpr ((Kind == saturating_arith_kind::sub_unsigned ||
                               Kind == saturating_arith_kind::sub_signed) &&
                              Form == saturating_arith_form::vi)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == saturating_arith_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == saturating_arith_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t scalar = [&]() {
                    if constexpr (Form == saturating_arith_form::vx)
                        return sign_extend_scalar<Regs>(
                            static_cast<std::uint64_t>(c.x.ld(operand)), type.sew);
                    else if constexpr (Form == saturating_arith_form::vi) {
                        const std::int64_t simm = (operand & 0x10u) != 0
                            ? static_cast<std::int64_t>(operand) - 32
                            : static_cast<std::int64_t>(operand);
                        return static_cast<std::uint64_t>(simm) & element_mask(type.sew);
                    }
                    else
                        return std::uint64_t{0};
                }();
                const auto sources = c.v;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const unsigned sew = type.sew;
                const std::uint64_t mask = element_mask(sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (sew - 1u);
                bool any_saturated = false;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                set_element(c.v, vd, i, sew, mask);
                            continue;
                        }
                        const std::uint64_t a = element(sources, vs2, i, sew) & mask;
                        const std::uint64_t b = [&]() {
                            if constexpr (Form == saturating_arith_form::vv)
                                return element(sources, operand, i, sew) & mask;
                            else
                                return scalar;
                        }();
                        std::uint64_t result = 0;
                        bool saturated = false;
                        if constexpr (Kind == saturating_arith_kind::add_unsigned) {
                            const std::uint64_t sum = a + b;
                            saturated = sew == 64 ? sum < a : sum > mask;
                            result = saturated ? mask : (sum & mask);
                        } else if constexpr (Kind == saturating_arith_kind::sub_unsigned) {
                            saturated = a < b;
                            result = saturated ? 0 : a - b;
                        } else if constexpr (Kind == saturating_arith_kind::add_signed) {
                            const std::uint64_t sum = (a + b) & mask;
                            saturated = ((~(a ^ b) & (a ^ sum) & sign_bit) != 0);
                            result = saturated ? ((a & sign_bit) != 0 ? sign_bit : sign_bit - 1u) : sum;
                        } else {
                            const std::uint64_t difference = (a - b) & mask;
                            saturated = (((a ^ b) & (a ^ difference) & sign_bit) != 0);
                            result = saturated ? ((a & sign_bit) != 0 ? sign_bit : sign_bit - 1u)
                                               : difference;
                        }
                        any_saturated = any_saturated || saturated;
                        set_element(c.v, vd, i, sew, result);
                    }
                    if (vta)
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, sew, mask);
                }
                if (any_saturated)
                    c.v.csr.vxsat = 1;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vsaddu_vv = saturating_arith<saturating_arith_kind::add_unsigned, saturating_arith_form::vv>;
        using vsaddu_vx = saturating_arith<saturating_arith_kind::add_unsigned, saturating_arith_form::vx>;
        using vsaddu_vi = saturating_arith<saturating_arith_kind::add_unsigned, saturating_arith_form::vi>;
        using vsadd_vv = saturating_arith<saturating_arith_kind::add_signed, saturating_arith_form::vv>;
        using vsadd_vx = saturating_arith<saturating_arith_kind::add_signed, saturating_arith_form::vx>;
        using vsadd_vi = saturating_arith<saturating_arith_kind::add_signed, saturating_arith_form::vi>;
        using vssubu_vv = saturating_arith<saturating_arith_kind::sub_unsigned, saturating_arith_form::vv>;
        using vssubu_vx = saturating_arith<saturating_arith_kind::sub_unsigned, saturating_arith_form::vx>;
        using vssub_vv = saturating_arith<saturating_arith_kind::sub_signed, saturating_arith_form::vv>;
        using vssub_vx = saturating_arith<saturating_arith_kind::sub_signed, saturating_arith_form::vx>;

        enum class narrowing_shift_form : std::uint8_t { wv, wx, wi };

        template <bool Arithmetic, narrowing_shift_form Form, unsigned Width>
        static std::uint64_t fixed_narrowing_shift(std::uint64_t value, unsigned amount,
                                                   std::uint64_t mask) {
            constexpr shift_form source_form = Form == narrowing_shift_form::wv ? shift_form::vv :
                                               Form == narrowing_shift_form::wx ? shift_form::vx :
                                                                                  shift_form::vi;
            if constexpr (Arithmetic)
                return shift<shift_kind::right_arithmetic, source_form>::template
                    data_independent_shift<Width>(value, amount, mask);
            else
                return shift<shift_kind::right_logical, source_form>::template
                    data_independent_shift<Width>(value, amount, mask);
        }

        template <bool Arithmetic, narrowing_shift_form Form>
        struct narrowing_shift {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Arithmetic ? 0x2Du : 0x2Cu;
                constexpr unsigned funct3 = Form == narrowing_shift_form::wv ? 0u :
                                            Form == narrowing_shift_form::wx ? 4u : 3u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew > 32u)
                    return make_trap(illegal_instruction{raw});
                decoded_vtype wide_type = type;
                wide_type.lmul_num *= 2u;
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_memory_emul(vs2, type, type.sew * 2u) ||
                    (Form == narrowing_shift_form::wv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == narrowing_shift_form::wv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                const unsigned dest_span = group_span(type);
                const unsigned source_span = group_span(wide_type);
                const bool overlap = vd < vs2 + source_span && vs2 < vd + dest_span;
                if (overlap && vd != vs2)
                    return make_trap(illegal_instruction{raw});
                if constexpr (Form == narrowing_shift_form::wv) {
                    if (operand < vs2 + source_span && vs2 < operand + group_span(type))
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                const unsigned sew = type.sew;
                const unsigned wide_sew = sew * 2u;
                const std::uint64_t wide_mask = element_mask(wide_sew);
                const std::uint64_t dest_mask = element_mask(sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (wide_sew - 1u);

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || overlap)
                                set_element(c.v, vd, i, sew, dest_mask);
                            continue;
                        }
                        const std::uint64_t value = element(sources, vs2, i, wide_sew) & wide_mask;
                        const std::uint64_t shift_source = [&]() {
                            if constexpr (Form == narrowing_shift_form::wv)
                                return element(sources, operand, i, sew);
                            else if constexpr (Form == narrowing_shift_form::wx)
                                return static_cast<std::uint64_t>(c.x.ld(operand));
                            else
                                return static_cast<std::uint64_t>(operand);
                        }();
                        const unsigned shift = static_cast<unsigned>(shift_source & (wide_sew - 1u));
                        std::uint64_t shifted = 0;
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                            switch (wide_sew) {
                            case 16: shifted = fixed_narrowing_shift<Arithmetic, Form, 16>(value, shift, wide_mask); break;
                            case 32: shifted = fixed_narrowing_shift<Arithmetic, Form, 32>(value, shift, wide_mask); break;
                            default: shifted = fixed_narrowing_shift<Arithmetic, Form, 64>(value, shift, wide_mask); break;
                            }
                        } else {
                            shifted = value >> shift;
                            if constexpr (Arithmetic) {
                                const std::uint64_t sign_fill = std::uint64_t{0} -
                                    ((value & sign_bit) >> (wide_sew - 1u));
                                shifted |= sign_fill & (wide_mask ^ (wide_mask >> shift));
                            }
                        }
                        set_element(c.v, vd, i, sew, shifted & dest_mask);
                    }
                    if (vta || overlap)
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, sew, dest_mask);
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vnsrl_wv = narrowing_shift<false, narrowing_shift_form::wv>;
        using vnsrl_wx = narrowing_shift<false, narrowing_shift_form::wx>;
        using vnsrl_wi = narrowing_shift<false, narrowing_shift_form::wi>;
        using vnsra_wv = narrowing_shift<true, narrowing_shift_form::wv>;
        using vnsra_wx = narrowing_shift<true, narrowing_shift_form::wx>;
        using vnsra_wi = narrowing_shift<true, narrowing_shift_form::wi>;

        enum class narrowing_clip_form : std::uint8_t { wv, wx, wi };

        template <bool Unsigned, narrowing_clip_form Form>
        struct narrowing_clip {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Unsigned ? 0x2Eu : 0x2Fu;
                constexpr unsigned funct3 = Form == narrowing_clip_form::wv ? 0u :
                                            Form == narrowing_clip_form::wx ? 4u : 3u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew > 32u)
                    return make_trap(illegal_instruction{raw});
                decoded_vtype wide_type = type;
                wide_type.lmul_num *= 2u;
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_memory_emul(vs2, type, type.sew * 2u) ||
                    (Form == narrowing_clip_form::wv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == narrowing_clip_form::wv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                const unsigned dest_span = group_span(type);
                const unsigned source_span = group_span(wide_type);
                const bool dest_source_overlap =
                    vd < vs2 + source_span && vs2 < vd + dest_span;
                if (dest_source_overlap && vd != vs2)
                    return make_trap(illegal_instruction{raw});
                const bool overlap = dest_source_overlap;

                if constexpr (Form == narrowing_clip_form::wv) {
                    const unsigned shift_span = group_span(type);
                    const bool source_eew_overlap =
                        operand < vs2 + source_span && vs2 < operand + shift_span;
                    if (source_eew_overlap)
                        return make_trap(illegal_instruction{raw});
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                const unsigned sew = type.sew;
                const unsigned wide_sew = sew * 2u;
                const std::uint64_t wide_mask = element_mask(wide_sew);
                const std::uint64_t dest_mask = element_mask(sew);
                const std::uint64_t wide_sign = std::uint64_t{1} << (wide_sew - 1u);
                const std::uint64_t dest_sign = std::uint64_t{1} << (sew - 1u);
                const unsigned vxrm = c.v.csr.vxrm & 3u;
                const auto sign_extend_dest = [&](std::uint64_t value) {
                    value &= dest_mask;
                    if ((value & dest_sign) != 0)
                        value |= wide_mask ^ dest_mask;
                    return value & wide_mask;
                };

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || overlap)
                                set_element(c.v, vd, i, sew, dest_mask);
                            continue;
                        }
                        const std::uint64_t value = element(sources, vs2, i, wide_sew) & wide_mask;
                        const std::uint64_t shift_source = [&]() {
                            if constexpr (Form == narrowing_clip_form::wv)
                                return element(sources, operand, i, sew);
                            else if constexpr (Form == narrowing_clip_form::wx)
                                return static_cast<std::uint64_t>(c.x.ld(operand));
                            else
                                return static_cast<std::uint64_t>(operand);
                        }();
                        const unsigned shift = static_cast<unsigned>(shift_source & (wide_sew - 1u));
                        std::uint64_t shifted = value;
                        bool increment = false;
                        if (shift != 0) {
                            shifted = value >> shift;
                            if constexpr (!Unsigned) {
                                if ((value & wide_sign) != 0)
                                    shifted |= wide_mask ^ (wide_mask >> shift);
                            }
                            const bool guard = ((value >> (shift - 1u)) & 1u) != 0;
                            const std::uint64_t low_mask =
                                (std::uint64_t{1} << shift) - 1u;
                            const bool discarded_nonzero = (value & low_mask) != 0;
                            const bool lower_nonzero = shift > 1u &&
                                (value & ((std::uint64_t{1} << (shift - 1u)) - 1u)) != 0;
                            const bool retained_lsb = (shifted & 1u) != 0;
                            switch (vxrm) {
                                case 0: increment = guard; break; // RNU
                                case 1: increment = guard && (lower_nonzero || retained_lsb); break; // RNE
                                case 2: increment = false; break; // RDN
                                default: increment = !retained_lsb && discarded_nonzero; break; // ROD
                            }
                        }
                        const std::uint64_t rounded = (shifted + (increment ? 1u : 0u)) & wide_mask;
                        std::uint64_t result = rounded & dest_mask;
                        bool saturated = false;
                        if constexpr (Unsigned) {
                            saturated = rounded > dest_mask;
                            if (saturated)
                                result = dest_mask;
                        } else {
                            const std::uint64_t extended = sign_extend_dest(result);
                            saturated = extended != rounded;
                            if (saturated)
                                result = (rounded & wide_sign) != 0
                                    ? dest_sign : (dest_sign - 1u);
                        }
                        if (saturated)
                            c.v.csr.vxsat = 1;
                        set_element(c.v, vd, i, sew, result);
                    }
                    if (vta || overlap)
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, sew, dest_mask);
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vnclipu_wv = narrowing_clip<true, narrowing_clip_form::wv>;
        using vnclipu_wx = narrowing_clip<true, narrowing_clip_form::wx>;
        using vnclipu_wi = narrowing_clip<true, narrowing_clip_form::wi>;
        using vnclip_wv = narrowing_clip<false, narrowing_clip_form::wv>;
        using vnclip_wx = narrowing_clip<false, narrowing_clip_form::wx>;
        using vnclip_wi = narrowing_clip<false, narrowing_clip_form::wi>;

        enum class integer_mac_kind : std::uint8_t { accumulate, negative_accumulate, add, subtract };
        enum class integer_mac_form : std::uint8_t { vv, vx };

        template <integer_mac_kind Kind, integer_mac_form Form>
        struct integer_mac {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == integer_mac_kind::accumulate ? 0x2Du :
                                            Kind == integer_mac_kind::negative_accumulate ? 0x2Fu :
                                            Kind == integer_mac_kind::add ? 0x29u : 0x2Bu;
                constexpr unsigned funct3 = Form == integer_mac_form::vv ? 2u : 6u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == integer_mac_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == integer_mac_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});
                const std::uint64_t scalar = [&]() {
                    if constexpr (Form == integer_mac_form::vx) {
                        constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8u;
                        std::uint64_t value = static_cast<std::uint64_t>(c.x.ld(operand));
                        if constexpr (xlen < 64u) {
                            const std::uint64_t xmask = element_mask(xlen);
                            const std::uint64_t sign = (value >> (xlen - 1u)) & 1u;
                            value |= (std::uint64_t{0} - sign) & ~xmask;
                        }
                        return value & element_mask(type.sew);
                    } else return std::uint64_t{0};
                }();
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                const std::uint64_t mask = element_mask(type.sew);
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma) set_element(c.v, vd, i, type.sew, mask);
                            continue;
                        }
                        const std::uint64_t lhs = [&]() {
                            if constexpr (Kind == integer_mac_kind::add || Kind == integer_mac_kind::subtract)
                                return element(sources, vd, i, type.sew);
                            else return element(sources, vs2, i, type.sew);
                        }();
                        const std::uint64_t rhs = [&]() {
                            if constexpr (Form == integer_mac_form::vv) return element(sources, operand, i, type.sew);
                            else return scalar;
                        }();
                        const std::uint64_t addend = [&]() {
                            if constexpr (Kind == integer_mac_kind::add || Kind == integer_mac_kind::subtract)
                                return element(sources, vs2, i, type.sew);
                            else return element(sources, vd, i, type.sew);
                        }();
                        std::uint64_t product = 0;
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>)
                            product = multiply_fixed_for_sew(type.sew, lhs, rhs).low;
                        else
                            product = lhs * rhs;
                        std::uint64_t result = 0;
                        if constexpr (Kind == integer_mac_kind::accumulate) result = addend + product;
                        else if constexpr (Kind == integer_mac_kind::negative_accumulate) result = addend - product;
                        else if constexpr (Kind == integer_mac_kind::add) result = product + addend;
                        else result = addend - product;
                        set_element(c.v, vd, i, type.sew, result & mask);
                    }
                    if (vta)
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, type.sew, mask);
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };
        using vmacc_vv = integer_mac<integer_mac_kind::accumulate, integer_mac_form::vv>;
        using vmacc_vx = integer_mac<integer_mac_kind::accumulate, integer_mac_form::vx>;
        using vnmsac_vv = integer_mac<integer_mac_kind::negative_accumulate, integer_mac_form::vv>;
        using vnmsac_vx = integer_mac<integer_mac_kind::negative_accumulate, integer_mac_form::vx>;
        using vmadd_vv = integer_mac<integer_mac_kind::add, integer_mac_form::vv>;
        using vmadd_vx = integer_mac<integer_mac_kind::add, integer_mac_form::vx>;
        using vnmsub_vv = integer_mac<integer_mac_kind::subtract, integer_mac_form::vv>;
        using vnmsub_vx = integer_mac<integer_mac_kind::subtract, integer_mac_form::vx>;

        enum class widening_mac_kind : std::uint8_t { unsigned_, signed_, signed_unsigned, unsigned_signed };
        enum class widening_mac_form : std::uint8_t { vv, vx };

        template <widening_mac_kind Kind, widening_mac_form Form>
        struct widening_mac {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct6 = Kind == widening_mac_kind::unsigned_ ? 0x3Cu :
                                            Kind == widening_mac_kind::signed_ ? 0x3Du :
                                            Kind == widening_mac_kind::unsigned_signed ? 0x3Eu :
                                            0x3Fu;
                constexpr unsigned funct3 = Form == widening_mac_form::vv ? 2u : 6u;
                if (((raw >> 26) & 0x3Fu) != funct6 || ((raw >> 12) & 7u) != funct3 ||
                    (Kind == widening_mac_kind::unsigned_signed &&
                     Form == widening_mac_form::vv))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew > 32u ||
                    type.lmul_num * 2u > type.lmul_den * 8u)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                decoded_vtype dest_type = type;
                dest_type.lmul_num *= 2u;
                if (!valid_group(vd, dest_type) || !valid_group(vs2, type) ||
                    (Form == widening_mac_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == widening_mac_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto group_span = [](const decoded_vtype& t) {
                    return t.lmul_den == 1 ? t.lmul_num : 1u;
                };
                const auto overlaps = [&](unsigned a, const decoded_vtype& at,
                                          unsigned b, const decoded_vtype& bt) {
                    return a < b + group_span(bt) && b < a + group_span(at);
                };
                // vd is also read as a wide accumulator source. Any overlap
                // with a narrow vector multiplicand would read the same vector
                // register at two EEWs, which is a reserved encoding.
                if (overlaps(vd, dest_type, vs2, type) ||
                    (Form == widening_mac_form::vv &&
                     overlaps(vd, dest_type, operand, type)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == widening_mac_form::vx)
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand)) & element_mask(type.sew);

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const auto sources = c.v;
                const unsigned wide_sew = type.sew * 2u;
                const std::uint64_t narrow_mask = element_mask(type.sew);
                const std::uint64_t wide_mask = element_mask(wide_sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1u);
                const auto sign_extend = [&](std::uint64_t value) {
                    value &= narrow_mask;
                    const std::uint64_t sign_fill = std::uint64_t{0} -
                        ((value & sign_bit) >> (type.sew - 1u));
                    return value | (sign_fill & ~narrow_mask);
                };
                constexpr bool signed_vs2 = Kind == widening_mac_kind::signed_ ||
                                            Kind == widening_mac_kind::unsigned_signed;
                constexpr bool signed_rhs = Kind == widening_mac_kind::signed_ ||
                                            Kind == widening_mac_kind::signed_unsigned;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                set_element(c.v, vd, i, wide_sew, wide_mask);
                            continue;
                        }
                        const std::uint64_t vs2_bits = element(sources, vs2, i, type.sew);
                        const std::uint64_t rhs_bits = [&]() {
                            if constexpr (Form == widening_mac_form::vv)
                                return element(sources, operand, i, type.sew);
                            else
                                return scalar;
                        }();
                        const std::uint64_t lhs = signed_vs2 ? sign_extend(vs2_bits) : vs2_bits;
                        const std::uint64_t rhs = signed_rhs ? sign_extend(rhs_bits) : rhs_bits;
                        std::uint64_t product = 0;
                        if constexpr (std::is_base_of_v<
                                          ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>)
                            product = multiply_fixed_widening<signed_vs2, signed_rhs>(
                                type.sew, vs2_bits, rhs_bits);
                        else
                            product = lhs * rhs;
                        const std::uint64_t accumulator = element(sources, vd, i, wide_sew);
                        set_element(c.v, vd, i, wide_sew, (accumulator + product) & wide_mask);
                    }
                    if (vta)
                        for (std::uint64_t i = vl; i < dest_type.vlmax; ++i)
                            set_element(c.v, vd, i, wide_sew, wide_mask);
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vwmaccu_vv = widening_mac<widening_mac_kind::unsigned_, widening_mac_form::vv>;
        using vwmaccu_vx = widening_mac<widening_mac_kind::unsigned_, widening_mac_form::vx>;
        using vwmacc_vv = widening_mac<widening_mac_kind::signed_, widening_mac_form::vv>;
        using vwmacc_vx = widening_mac<widening_mac_kind::signed_, widening_mac_form::vx>;
        using vwmaccsu_vv = widening_mac<widening_mac_kind::signed_unsigned, widening_mac_form::vv>;
        using vwmaccsu_vx = widening_mac<widening_mac_kind::signed_unsigned, widening_mac_form::vx>;
        using vwmaccus_vx = widening_mac<widening_mac_kind::unsigned_signed, widening_mac_form::vx>;

        enum class multiply_kind : std::uint8_t { low, high_signed, high_unsigned, high_signed_unsigned };
        enum class multiply_form : std::uint8_t { vv, vx };

        // Return the upper half of a 64x64 unsigned product without relying on
        // a wider host integer type (or signed overflow).
        constexpr std::uint64_t multiply_high_unsigned(std::uint64_t a,
                                                       std::uint64_t b) noexcept {
            constexpr std::uint64_t low_mask = 0xFFFFFFFFull;
            const std::uint64_t a_low = a & low_mask;
            const std::uint64_t a_high = a >> 32;
            const std::uint64_t b_low = b & low_mask;
            const std::uint64_t b_high = b >> 32;
            const std::uint64_t low_product = a_low * b_low;
            const std::uint64_t cross_a = a_high * b_low;
            const std::uint64_t cross_b = a_low * b_high;
            const std::uint64_t middle = (low_product >> 32) + (cross_a & low_mask) +
                                         (cross_b & low_mask);
            return a_high * b_high + (cross_a >> 32) + (cross_b >> 32) + (middle >> 32);
        }

        enum class fractional_multiply_form : std::uint8_t { vv, vx };

        template <fractional_multiply_form Form>
        struct fractional_multiply {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                constexpr unsigned funct3 = Form == fractional_multiply_form::vv ? 0u : 4u;
                if (((raw >> 26) & 0x3Fu) != 0x27u || ((raw >> 12) & 7u) != funct3)
                    return make_trap(illegal_instruction{raw});

                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == fractional_multiply_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 ||
                             (Form == fractional_multiply_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == fractional_multiply_form::vx) {
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    scalar = sign_extend_scalar<Regs>(scalar, type.sew);
                }

                const auto sources = c.v;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const unsigned sew = type.sew;
                const std::uint64_t mask = element_mask(sew);
                const unsigned shift = sew - 1u;
                const unsigned vxrm = c.v.csr.vxrm & 3u;
                bool saturated = false;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma)
                                set_element(c.v, vd, i, sew, mask);
                            continue;
                        }

                        const std::uint64_t a_bits = element(sources, vs2, i, sew) & mask;
                        const std::uint64_t b_bits = [&]() {
                            if constexpr (Form == fractional_multiply_form::vv)
                                return element(sources, operand, i, sew) & mask;
                            else
                                return scalar;
                        }();
                        const std::uint64_t sign_bit = std::uint64_t{1} << (sew - 1u);
                        const std::uint64_t a = (a_bits & sign_bit) != 0
                            ? (a_bits | ~mask) : a_bits;
                        const std::uint64_t b = (b_bits & sign_bit) != 0
                            ? (b_bits | ~mask) : b_bits;
                        const std::uint64_t low = a * b;
                        std::uint64_t high = multiply_high_unsigned(a, b);
                        if ((a & sign_bit) != 0)
                            high -= b;
                        if ((b & sign_bit) != 0)
                            high -= a;

                        std::uint64_t quotient = low >> shift;
                        if (sew == 64)
                            quotient |= high << (64u - shift);
                        else
                            quotient |= (high << (64u - shift)) & mask;
                        quotient &= mask;

                        const bool guard = ((low >> (shift - 1u)) & 1u) != 0;
                        const std::uint64_t discarded_mask = (std::uint64_t{1} << shift) - 1u;
                        const bool discarded = (low & discarded_mask) != 0;
                        const bool lower = shift > 1u &&
                            (low & ((std::uint64_t{1} << (shift - 1u)) - 1u)) != 0;
                        const bool lsb = (quotient & 1u) != 0;
                        bool increment = false;
                        switch (vxrm) {
                            case 0: increment = guard; break; // RNU
                            case 1: increment = guard && (lower || lsb); break; // RNE
                            case 2: increment = false; break; // RDN
                            default: increment = !lsb && discarded; break; // ROD
                        }
                        quotient = (quotient + (increment ? 1u : 0u)) & mask;

                        // min * min is the sole signed fractional overflow.
                        if (quotient == sign_bit) {
                            quotient = sign_bit - 1u;
                            saturated = true;
                        }
                        set_element(c.v, vd, i, sew, quotient);
                    }
                    if (vta)
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, sew, mask);
                }

                if (saturated)
                    c.v.csr.vxsat = 1;
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vsmul_vv = fractional_multiply<fractional_multiply_form::vv>;
        using vsmul_vx = fractional_multiply<fractional_multiply_form::vx>;

        struct whole_register_move {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned simm = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vm || ((raw >> 12) & 7u) != 3u)
                    return make_trap(illegal_instruction{raw});

                unsigned nreg = 0;
                switch (simm) {
                case 0: nreg = 1; break;
                case 1: nreg = 2; break;
                case 3: nreg = 4; break;
                case 7: nreg = 8; break;
                default: return make_trap(illegal_instruction{raw});
                }

                if ((vd % nreg) != 0 || (vs2 % nreg) != 0 ||
                    vd + nreg > 32 || vs2 + nreg > 32)
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vstart = c.v.csr.vstart;
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                constexpr std::uint64_t vill_mask = std::uint64_t{1} << (xlen - 1);
                const bool vill = (c.v.csr.vtype & vill_mask) != 0;
                decoded_vtype type{};
                if (!vill && !decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                // A vill state has no usable SEW for a nonzero element index.
                // At vstart=0, the move still copies the complete physical group.
                if (vill && vstart != 0)
                    return make_trap(illegal_instruction{raw});
                const std::uint64_t evl = vill ? 0 :
                    (static_cast<std::uint64_t>(nreg) *
                     ::cvm2::detail::reg::vector_vlen_bits / type.sew);
                if (!vill && vstart >= evl)
                    return make_trap(illegal_instruction{raw});

                // Snapshot source so an identical or overlapping group is safe.
                const auto source = c.v;
                if (vd != vs2) {
                    if (vill) {
                        for (unsigned reg = 0; reg < nreg; ++reg)
                            c.v.reg[vd + reg] = source.reg[vs2 + reg];
                    } else {
                        for (std::uint64_t i = vstart; i < evl; ++i)
                            set_element(c.v, vd, i, type.sew,
                                        element(source, vs2, i, type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        template <multiply_kind Kind, multiply_form Form>
        struct multiply {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned operand = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == multiply_form::vv && !valid_group(operand, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == multiply_form::vv && operand == 0))))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == multiply_form::vx) {
                    constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    if constexpr (xlen < 64) {
                        const std::uint64_t sign = (scalar >> (xlen - 1u)) & 1u;
                        const std::uint64_t extension =
                            ~element_mask(xlen) & element_mask(type.sew);
                        scalar |= (std::uint64_t{0} - sign) & extension;
                    }
                    scalar &= element_mask(type.sew);
                }

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                auto& v = c.v;
                const auto sources = v; // Preserve legal vd/source overlap and v0 masks.
                const std::uint64_t mask = element_mask(type.sew);
                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1);

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active) {
                            const std::uint64_t a = element(sources, vs2, i, type.sew);
                            const std::uint64_t b = [&]() {
                                if constexpr (Form == multiply_form::vv)
                                    return element(sources, operand, i, type.sew);
                                else
                                    return scalar;
                            }();
                            std::uint64_t result = 0;
                            if constexpr (Kind == multiply_kind::low) {
                                if constexpr (std::is_base_of_v<
                                                  ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>)
                                    result = multiply_fixed_for_sew(type.sew, a, b).low & mask;
                                else
                                    result = (a * b) & mask;
                            } else {
                                std::uint64_t high = 0;
                                if constexpr (std::is_base_of_v<
                                                  ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                    const auto product = multiply_fixed_for_sew(type.sew, a, b);
                                    high = type.sew == 64 ? product.high :
                                           (product.low >> type.sew);
                                } else {
                                    high = type.sew == 64 ? multiply_high_unsigned(a, b) :
                                           ((a * b) >> type.sew);
                                }
                                if constexpr (Kind == multiply_kind::high_signed ||
                                              Kind == multiply_kind::high_signed_unsigned) {
                                    const std::uint64_t sign_mask_a = std::uint64_t{0} -
                                        ((a & sign_bit) >> (type.sew - 1));
                                    high -= b & sign_mask_a;
                                }
                                if constexpr (Kind == multiply_kind::high_signed) {
                                    const std::uint64_t sign_mask_b = std::uint64_t{0} -
                                        ((b & sign_bit) >> (type.sew - 1));
                                    high -= a & sign_mask_b;
                                }
                                result = high & mask;
                            }
                            set_element(v, vd, i, type.sew, result);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, mask);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end = std::max(
                            type.vlmax,
                            static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, mask);
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        using vmul_vv = multiply<multiply_kind::low, multiply_form::vv>;
        using vmul_vx = multiply<multiply_kind::low, multiply_form::vx>;
        using vmulh_vv = multiply<multiply_kind::high_signed, multiply_form::vv>;
        using vmulh_vx = multiply<multiply_kind::high_signed, multiply_form::vx>;
        using vmulhu_vv = multiply<multiply_kind::high_unsigned, multiply_form::vv>;
        using vmulhu_vx = multiply<multiply_kind::high_unsigned, multiply_form::vx>;
        using vmulhsu_vv = multiply<multiply_kind::high_signed_unsigned, multiply_form::vv>;
        using vmulhsu_vx = multiply<multiply_kind::high_signed_unsigned, multiply_form::vx>;

        struct vadd_vv {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1F;
                const unsigned vs1 = (raw >> 15) & 0x1F;
                const unsigned vs2 = (raw >> 20) & 0x1F;
                const bool vm = ((raw >> 25) & 1) != 0;
                if (!valid_group(vd, type) || !valid_group(vs1, type) ||
                    !valid_group(vs2, type) || (!vm && (vd == 0 || vs1 == 0 || vs2 == 0)))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1) != 0;
                auto& v = c.v;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((v.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1) != 0;
                        if (active) {
                            const std::uint64_t a = element(v, vs1, i, type.sew);
                            const std::uint64_t b = element(v, vs2, i, type.sew);
                            set_element(v, vd, i, type.sew, (a + b) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct vcompress_vm {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned selector = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!vm || !valid_group(vd, type) || !valid_group(vs2, type) ||
                    ((raw >> 12) & 7u) != 2u || c.v.csr.vstart != 0)
                    return make_trap(illegal_instruction{raw});

                const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                const auto overlaps = [group_regs](unsigned base, unsigned reg) {
                    return reg >= base && reg < base + group_regs;
                };
                if (overlaps(vd, vs2) || overlaps(vd, selector))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const auto sources = c.v;
                auto& v = c.v;
                std::uint64_t packed = 0;
                for (std::uint64_t i = 0; i < vl; ++i) {
                    const bool selected = ((sources.reg[selector][static_cast<unsigned>(i / 64)] >>
                                            (i % 64)) & 1u) != 0;
                    if (selected)
                        set_element(v, vd, packed++, type.sew,
                                    element(sources, vs2, i, type.sew));
                }

                if (vstart < vl && ((c.v.csr.vtype >> 6) & 1u) != 0) {
                    const std::uint64_t tail_end =
                        std::max(type.vlmax,
                                 static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                    for (std::uint64_t i = packed; i < tail_end; ++i)
                        set_element(v, vd, i, type.sew, element_mask(type.sew));
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct viota_vid {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1Fu;
                const unsigned subop = (raw >> 15) & 0x1Fu;
                const unsigned vs2 = (raw >> 20) & 0x1Fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (((raw >> 12) & 7u) != 2u || !valid_group(vd, type) ||
                    (subop != 0x10u && subop != 0x11u))
                    return make_trap(illegal_instruction{raw});

                const bool is_iota = subop == 0x10u;
                if (is_iota) {
                    if (c.v.csr.vstart != 0)
                        return make_trap(illegal_instruction{raw});
                    const unsigned group_regs = type.lmul_den == 1 ? type.lmul_num : 1u;
                    if (vs2 >= vd && vs2 < vd + group_regs)
                        return make_trap(illegal_instruction{raw});
                    if (!vm && vd == 0)
                        return make_trap(illegal_instruction{raw});
                } else {
                    if (vs2 != 0 || (!vm && vd == 0))
                        return make_trap(illegal_instruction{raw});
                }

                const auto sources = c.v;
                auto& v = c.v;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                std::uint64_t prefix = 0;
                if (is_iota) {
                    for (std::uint64_t i = 0; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        const bool selected =
                            ((sources.reg[vs2][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (i >= vstart) {
                            if (active)
                                set_element(v, vd, i, type.sew, prefix);
                            else if (vma)
                                set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                        if (active && selected)
                            ++prefix;
                    }
                } else {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((sources.reg[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (active)
                            set_element(v, vd, i, type.sew, i);
                        else if (vma)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                if (vstart < vl && vta) {
                    const std::uint64_t tail_end =
                        std::max(type.vlmax,
                                 static_cast<std::uint64_t>(::cvm2::detail::reg::vector_vlen_bits / type.sew));
                    for (std::uint64_t i = vl; i < tail_end; ++i)
                        set_element(v, vd, i, type.sew, element_mask(type.sew));
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

        struct mask_unary_dispatch {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const unsigned selector = (raw >> 15) & 0x1Fu;
                if (selector == 16u || selector == 17u)
                    return viota_vid::exec(c, mem, io, raw);
                switch (selector) {
                case 1: return mask_prefix<mask_prefix_kind::before_first>::exec(c, mem, io, raw);
                case 2: return mask_prefix<mask_prefix_kind::only_first>::exec(c, mem, io, raw);
                case 3: return mask_prefix<mask_prefix_kind::including_first>::exec(c, mem, io, raw);
                default: return make_trap(illegal_instruction{raw});
                }
            }
        };


    } // namespace vector

    // Configuration encodings are grouped by their funct7 prefix, so invalid
    // OP-V encodings no longer route through the configuration handler.
    inline constexpr auto vector_set = merge(
        register_function<vector::config,
                          inst_info{0x57, 0x7, 0x00, 0x40},
                          inst_info{0x57, 0x7, 0x60, 0x60},
                          inst_info{0x57, 0x7, 0x40, 0x7F}>(),
        register_function<vector::vmseq_vv, inst_info{0x57, 0x0, 0x30, 0x7E}>(),
        register_function<vector::vmseq_vx, inst_info{0x57, 0x4, 0x30, 0x7E}>(),
        register_function<vector::vmseq_vi, inst_info{0x57, 0x3, 0x30, 0x7E}>(),
        register_function<vector::vmsne_vv, inst_info{0x57, 0x0, 0x32, 0x7E}>(),
        register_function<vector::vmsne_vx, inst_info{0x57, 0x4, 0x32, 0x7E}>(),
        register_function<vector::vmsne_vi, inst_info{0x57, 0x3, 0x32, 0x7E}>(),
        register_function<vector::vmsltu_vv, inst_info{0x57, 0x0, 0x34, 0x7E}>(),
        register_function<vector::vmsltu_vx, inst_info{0x57, 0x4, 0x34, 0x7E}>(),
        register_function<vector::vmslt_vv, inst_info{0x57, 0x0, 0x36, 0x7E}>(),
        register_function<vector::vmslt_vx, inst_info{0x57, 0x4, 0x36, 0x7E}>(),
        register_function<vector::vmsleu_vv, inst_info{0x57, 0x0, 0x38, 0x7E}>(),
        register_function<vector::vmsleu_vx, inst_info{0x57, 0x4, 0x38, 0x7E}>(),
        register_function<vector::vmsleu_vi, inst_info{0x57, 0x3, 0x38, 0x7E}>(),
        register_function<vector::vmsle_vv, inst_info{0x57, 0x0, 0x3A, 0x7E}>(),
        register_function<vector::vmsle_vx, inst_info{0x57, 0x4, 0x3A, 0x7E}>(),
        register_function<vector::vmsle_vi, inst_info{0x57, 0x3, 0x3A, 0x7E}>(),
        register_function<vector::vmsgtu_vx, inst_info{0x57, 0x4, 0x3C, 0x7E}>(),
        register_function<vector::vmsgtu_vi, inst_info{0x57, 0x3, 0x3C, 0x7E}>(),
        register_function<vector::vmsgt_vx, inst_info{0x57, 0x4, 0x3E, 0x7E}>(),
        register_function<vector::vmand_mm, inst_info{0x57, 0x2, 0x33, 0x7F}>(),
        register_function<vector::vmnand_mm, inst_info{0x57, 0x2, 0x3B, 0x7F}>(),
        register_function<vector::vmandn_mm, inst_info{0x57, 0x2, 0x31, 0x7F}>(),
        register_function<vector::vmxor_mm, inst_info{0x57, 0x2, 0x37, 0x7F}>(),
        register_function<vector::vmor_mm, inst_info{0x57, 0x2, 0x35, 0x7F}>(),
        register_function<vector::vmnor_mm, inst_info{0x57, 0x2, 0x3D, 0x7F}>(),
        register_function<vector::vmorn_mm, inst_info{0x57, 0x2, 0x39, 0x7F}>(),
        register_function<vector::vmxnor_mm, inst_info{0x57, 0x2, 0x3F, 0x7F}>(),
        register_function<vector::vmsgt_vi, inst_info{0x57, 0x3, 0x3E, 0x7E}>(),
        register_function<vector::vadc_vv, inst_info{0x57, 0x0, 0x20, 0x7F}>(),
        register_function<vector::vadc_vx, inst_info{0x57, 0x4, 0x20, 0x7F}>(),
        register_function<vector::vadc_vi, inst_info{0x57, 0x3, 0x20, 0x7F}>(),
        register_function<vector::vmadc_vv, inst_info{0x57, 0x0, 0x22, 0x7E}>(),
        register_function<vector::vmadc_vx, inst_info{0x57, 0x4, 0x22, 0x7E}>(),
        register_function<vector::vmadc_vi, inst_info{0x57, 0x3, 0x22, 0x7E}>(),
        register_function<vector::vsbc_vv, inst_info{0x57, 0x0, 0x24, 0x7F}>(),
        register_function<vector::vsbc_vx, inst_info{0x57, 0x4, 0x24, 0x7F}>(),
        register_function<vector::vmsbc_vv, inst_info{0x57, 0x0, 0x26, 0x7E}>(),
        register_function<vector::vmsbc_vx, inst_info{0x57, 0x4, 0x26, 0x7E}>(),
        register_function<vector::vwaddu_vv, inst_info{0x57, 0x2, 0x60, 0x7E}>(),
        register_function<vector::vwaddu_vx, inst_info{0x57, 0x6, 0x60, 0x7E}>(),
        register_function<vector::vwadd_vv, inst_info{0x57, 0x2, 0x62, 0x7E}>(),
        register_function<vector::vwadd_vx, inst_info{0x57, 0x6, 0x62, 0x7E}>(),
        register_function<vector::vwsubu_vv, inst_info{0x57, 0x2, 0x64, 0x7E}>(),
        register_function<vector::vwsubu_vx, inst_info{0x57, 0x6, 0x64, 0x7E}>(),
        register_function<vector::vwsub_vv, inst_info{0x57, 0x2, 0x66, 0x7E}>(),
        register_function<vector::vwsub_vx, inst_info{0x57, 0x6, 0x66, 0x7E}>(),
        register_function<vector::vwaddu_wv, inst_info{0x57, 0x2, 0x68, 0x7E}>(),
        register_function<vector::vwaddu_wx, inst_info{0x57, 0x6, 0x68, 0x7E}>(),
        register_function<vector::vwadd_wv, inst_info{0x57, 0x2, 0x6A, 0x7E}>(),
        register_function<vector::vwadd_wx, inst_info{0x57, 0x6, 0x6A, 0x7E}>(),
        register_function<vector::vwsubu_wv, inst_info{0x57, 0x2, 0x6C, 0x7E}>(),
        register_function<vector::vwsubu_wx, inst_info{0x57, 0x6, 0x6C, 0x7E}>(),
        register_function<vector::vwsub_wv, inst_info{0x57, 0x2, 0x6E, 0x7E}>(),
        register_function<vector::vwsub_wx, inst_info{0x57, 0x6, 0x6E, 0x7E}>(),
        register_function<vector::vredsum, inst_info{0x57, 0x2, 0x00, 0x7E}>(),
        register_function<vector::vredand, inst_info{0x57, 0x2, 0x02, 0x7E}>(),
        register_function<vector::vredor, inst_info{0x57, 0x2, 0x04, 0x7E}>(),
        register_function<vector::vredxor, inst_info{0x57, 0x2, 0x06, 0x7E}>(),
        register_function<vector::vredminu, inst_info{0x57, 0x2, 0x08, 0x7E}>(),
        register_function<vector::vredmin, inst_info{0x57, 0x2, 0x0A, 0x7E}>(),
        register_function<vector::vredmaxu, inst_info{0x57, 0x2, 0x0C, 0x7E}>(),
        register_function<vector::vredmax, inst_info{0x57, 0x2, 0x0E, 0x7E}>(),
        register_function<vector::vwredsumu, inst_info{0x57, 0x0, 0x60, 0x7E}>(),
        register_function<vector::vwredsum, inst_info{0x57, 0x0, 0x62, 0x7E}>(),
        register_function<vector::vsaddu_vv, inst_info{0x57, 0x2, 0x40, 0x7E}>(),
        register_function<vector::vsaddu_vx, inst_info{0x57, 0x6, 0x40, 0x7E}>(),
        register_function<vector::vsaddu_vi, inst_info{0x57, 0x3, 0x40, 0x7E}>(),
        register_function<vector::vsadd_vv, inst_info{0x57, 0x2, 0x42, 0x7E}>(),
        register_function<vector::vsadd_vx, inst_info{0x57, 0x6, 0x42, 0x7E}>(),
        register_function<vector::vsadd_vi, inst_info{0x57, 0x3, 0x42, 0x7E}>(),
        register_function<vector::vssubu_vv, inst_info{0x57, 0x2, 0x44, 0x7E}>(),
        register_function<vector::vssubu_vx, inst_info{0x57, 0x6, 0x44, 0x7E}>(),
        register_function<vector::vssub_vv, inst_info{0x57, 0x2, 0x46, 0x7E}>(),
        register_function<vector::vssub_vx, inst_info{0x57, 0x6, 0x46, 0x7E}>(),
        register_function<vector::vnclipu_wv, inst_info{0x57, 0x0, 0x5C, 0x7E}>(),
        register_function<vector::vnclipu_wx, inst_info{0x57, 0x4, 0x5C, 0x7E}>(),
        register_function<vector::vnclipu_wi, inst_info{0x57, 0x3, 0x5C, 0x7E}>(),
        register_function<vector::vnclip_wv, inst_info{0x57, 0x0, 0x5E, 0x7E}>(),
        register_function<vector::vnclip_wx, inst_info{0x57, 0x4, 0x5E, 0x7E}>(),
        register_function<vector::vnclip_wi, inst_info{0x57, 0x3, 0x5E, 0x7E}>(),
        register_function<vector::vnsrl_wv, inst_info{0x57, 0x0, 0x58, 0x7E}>(),
        register_function<vector::vnsrl_wx, inst_info{0x57, 0x4, 0x58, 0x7E}>(),
        register_function<vector::vnsrl_wi, inst_info{0x57, 0x3, 0x58, 0x7E}>(),
        register_function<vector::vnsra_wv, inst_info{0x57, 0x0, 0x5A, 0x7E}>(),
        register_function<vector::vnsra_wx, inst_info{0x57, 0x4, 0x5A, 0x7E}>(),
        register_function<vector::vnsra_wi, inst_info{0x57, 0x3, 0x5A, 0x7E}>(),
        register_function<vector::vsmul_vv, inst_info{0x57, 0x0, 0x4E, 0x7E}>(),
        register_function<vector::vsmul_vx, inst_info{0x57, 0x4, 0x4E, 0x7E}>(),
        register_function<vector::whole_register_move, inst_info{0x57, 0x3, 0x4E, 0x7E}>(),
        register_function<vector::vmul_vv, inst_info{0x57, 0x2, 0x4A, 0x7E}>(),
        register_function<vector::vmul_vx, inst_info{0x57, 0x6, 0x4A, 0x7E}>(),
        register_function<vector::vmulh_vv, inst_info{0x57, 0x2, 0x4E, 0x7E}>(),
        register_function<vector::vmulh_vx, inst_info{0x57, 0x6, 0x4E, 0x7E}>(),
        register_function<vector::vmulhu_vv, inst_info{0x57, 0x2, 0x48, 0x7E}>(),
        register_function<vector::vmulhu_vx, inst_info{0x57, 0x6, 0x48, 0x7E}>(),
        register_function<vector::vmulhsu_vv, inst_info{0x57, 0x2, 0x4C, 0x7E}>(),
        register_function<vector::vmulhsu_vx, inst_info{0x57, 0x6, 0x4C, 0x7E}>(),
        register_function<vector::vwmulu_vv, inst_info{0x57, 0x2, 0x70, 0x7E}>(),
        register_function<vector::vwmulu_vx, inst_info{0x57, 0x6, 0x70, 0x7E}>(),
        register_function<vector::vwmulsu_vv, inst_info{0x57, 0x2, 0x74, 0x7E}>(),
        register_function<vector::vwmulsu_vx, inst_info{0x57, 0x6, 0x74, 0x7E}>(),
        register_function<vector::vwmul_vv, inst_info{0x57, 0x2, 0x76, 0x7E}>(),
        register_function<vector::vwmul_vx, inst_info{0x57, 0x6, 0x76, 0x7E}>(),
        register_function<vector::vmacc_vv, inst_info{0x57, 0x2, 0x5A, 0x7E}>(),
        register_function<vector::vmacc_vx, inst_info{0x57, 0x6, 0x5A, 0x7E}>(),
        register_function<vector::vnmsac_vv, inst_info{0x57, 0x2, 0x5E, 0x7E}>(),
        register_function<vector::vnmsac_vx, inst_info{0x57, 0x6, 0x5E, 0x7E}>(),
        register_function<vector::vmadd_vv, inst_info{0x57, 0x2, 0x52, 0x7E}>(),
        register_function<vector::vmadd_vx, inst_info{0x57, 0x6, 0x52, 0x7E}>(),
        register_function<vector::vnmsub_vv, inst_info{0x57, 0x2, 0x56, 0x7E}>(),
        register_function<vector::vnmsub_vx, inst_info{0x57, 0x6, 0x56, 0x7E}>(),
        register_function<vector::vwmaccu_vv, inst_info{0x57, 0x2, 0x78, 0x7E}>(),
        register_function<vector::vwmaccu_vx, inst_info{0x57, 0x6, 0x78, 0x7E}>(),
        register_function<vector::vwmacc_vv, inst_info{0x57, 0x2, 0x7A, 0x7E}>(),
        register_function<vector::vwmacc_vx, inst_info{0x57, 0x6, 0x7A, 0x7E}>(),
        register_function<vector::vwmaccus_vx, inst_info{0x57, 0x6, 0x7C, 0x7E}>(),
        register_function<vector::vwmaccsu_vv, inst_info{0x57, 0x2, 0x7E, 0x7E}>(),
        register_function<vector::vwmaccsu_vx, inst_info{0x57, 0x6, 0x7E, 0x7E}>(),
        register_function<vector::vcompress_vm, inst_info{0x57, 0x2, 0x2E, 0x7E}>(),
        register_function<vector::mask_unary_dispatch, inst_info{0x57, 0x2, 0x28, 0x7E}>(),
        register_function<vector::vdivu_vv, inst_info{0x57, 0x0, 0x40, 0x7E}>(),
        register_function<vector::vdivu_vx, inst_info{0x57, 0x4, 0x40, 0x7E}>(),
        register_function<vector::vdiv_vv, inst_info{0x57, 0x0, 0x42, 0x7E}>(),
        register_function<vector::vdiv_vx, inst_info{0x57, 0x4, 0x42, 0x7E}>(),
        register_function<vector::vremu_vv, inst_info{0x57, 0x0, 0x44, 0x7E}>(),
        register_function<vector::vremu_vx, inst_info{0x57, 0x4, 0x44, 0x7E}>(),
        register_function<vector::vrem_vv, inst_info{0x57, 0x0, 0x46, 0x7E}>(),
        register_function<vector::vrem_vx, inst_info{0x57, 0x4, 0x46, 0x7E}>(),
        register_function<vector::mask_scalar_or_move_dispatch, inst_info{0x57, 0x2, 0x20, 0x7E}>(),
        register_function<vector::vmv_s_x, inst_info{0x57, 0x6, 0x20, 0x7E}>(),
        register_function<vector::vslideup_vx, inst_info{0x57, 0x4, 0x1C, 0x7E}>(),
        register_function<vector::vslideup_vi, inst_info{0x57, 0x3, 0x1C, 0x7E}>(),
        register_function<vector::vslidedown_vx, inst_info{0x57, 0x4, 0x1E, 0x7E}>(),
        register_function<vector::vslidedown_vi, inst_info{0x57, 0x3, 0x1E, 0x7E}>(),
        register_function<vector::vslide1up_vx, inst_info{0x57, 0x6, 0x1C, 0x7E}>(),
        register_function<vector::vslide1down_vx, inst_info{0x57, 0x6, 0x1E, 0x7E}>(),
        register_function<vector::vrgather_vv,
                          inst_info{0x57, 0x0, 0x18, 0x7E}>(),
        register_function<vector::vrgather_vx,
                          inst_info{0x57, 0x4, 0x18, 0x7E}>(),
        register_function<vector::vrgather_vi,
                          inst_info{0x57, 0x3, 0x18, 0x7E}>(),
        register_function<vector::vrgatherei16_vv,
                          inst_info{0x57, 0x0, 0x1C, 0x7E}>(),
        register_function<vector::average<vector::average_kind::add_unsigned, vector::average_form::vv>, inst_info{0x57, 0x2, 0x10, 0x7E}>(),
        register_function<vector::average<vector::average_kind::add_unsigned, vector::average_form::vx>, inst_info{0x57, 0x6, 0x10, 0x7E}>(),
        register_function<vector::average<vector::average_kind::add_signed, vector::average_form::vv>, inst_info{0x57, 0x2, 0x12, 0x7E}>(),
        register_function<vector::average<vector::average_kind::add_signed, vector::average_form::vx>, inst_info{0x57, 0x6, 0x12, 0x7E}>(),
        register_function<vector::average<vector::average_kind::sub_unsigned, vector::average_form::vv>, inst_info{0x57, 0x2, 0x14, 0x7E}>(),
        register_function<vector::average<vector::average_kind::sub_unsigned, vector::average_form::vx>, inst_info{0x57, 0x6, 0x14, 0x7E}>(),
        register_function<vector::average<vector::average_kind::sub_signed, vector::average_form::vv>, inst_info{0x57, 0x2, 0x16, 0x7E}>(),
        register_function<vector::average<vector::average_kind::sub_signed, vector::average_form::vx>, inst_info{0x57, 0x6, 0x16, 0x7E}>(),
        register_function<vector::vadd_vv, inst_info{0x57, 0x0, 0x00, 0x7E}>(),
        register_function<vector::vadd_vx, inst_info{0x57, 0x4, 0x00, 0x7E}>(),
        register_function<vector::vadd_vi, inst_info{0x57, 0x3, 0x00, 0x7E}>(),
        register_function<vector::vsub_vv, inst_info{0x57, 0x0, 0x04, 0x7E}>(),
        register_function<vector::vsub_vx, inst_info{0x57, 0x4, 0x04, 0x7E}>(),
        register_function<vector::vrsub_vx, inst_info{0x57, 0x4, 0x06, 0x7E}>(),
        register_function<vector::vrsub_vi, inst_info{0x57, 0x3, 0x06, 0x7E}>(),
        register_function<vector::vminu_vv, inst_info{0x57, 0x0, 0x08, 0x7E}>(),
        register_function<vector::vminu_vx, inst_info{0x57, 0x4, 0x08, 0x7E}>(),
        register_function<vector::vmin_vv, inst_info{0x57, 0x0, 0x0A, 0x7E}>(),
        register_function<vector::vmin_vx, inst_info{0x57, 0x4, 0x0A, 0x7E}>(),
        register_function<vector::vmaxu_vv, inst_info{0x57, 0x0, 0x0C, 0x7E}>(),
        register_function<vector::vmaxu_vx, inst_info{0x57, 0x4, 0x0C, 0x7E}>(),
        register_function<vector::vmax_vv, inst_info{0x57, 0x0, 0x0E, 0x7E}>(),
        register_function<vector::vmax_vx, inst_info{0x57, 0x4, 0x0E, 0x7E}>(),
        register_function<vector::vsll_vv, inst_info{0x57, 0x0, 0x4A, 0x7E}>(),
        register_function<vector::vsll_vx, inst_info{0x57, 0x4, 0x4A, 0x7E}>(),
        register_function<vector::vsll_vi, inst_info{0x57, 0x3, 0x4A, 0x7E}>(),
        register_function<vector::vsrl_vv, inst_info{0x57, 0x0, 0x50, 0x7E}>(),
        register_function<vector::vsrl_vx, inst_info{0x57, 0x4, 0x50, 0x7E}>(),
        register_function<vector::vsrl_vi, inst_info{0x57, 0x3, 0x50, 0x7E}>(),
        register_function<vector::vsra_vv, inst_info{0x57, 0x0, 0x52, 0x7E}>(),
        register_function<vector::vsra_vx, inst_info{0x57, 0x4, 0x52, 0x7E}>(),
        register_function<vector::vsra_vi, inst_info{0x57, 0x3, 0x52, 0x7E}>(),
        register_function<vector::vssrl_vv, inst_info{0x57, 0x0, 0x54, 0x7E}>(),
        register_function<vector::vssrl_vx, inst_info{0x57, 0x4, 0x54, 0x7E}>(),
        register_function<vector::vssrl_vi, inst_info{0x57, 0x3, 0x54, 0x7E}>(),
        register_function<vector::vssra_vv, inst_info{0x57, 0x0, 0x56, 0x7E}>(),
        register_function<vector::vssra_vx, inst_info{0x57, 0x4, 0x56, 0x7E}>(),
        register_function<vector::vssra_vi, inst_info{0x57, 0x3, 0x56, 0x7E}>(),
        register_function<vector::vmerge_vvm, inst_info{0x57, 0x0, 0x2E, 0x7E}>(),
        register_function<vector::vmerge_vxm, inst_info{0x57, 0x4, 0x2E, 0x7E}>(),
        register_function<vector::vmerge_vim, inst_info{0x57, 0x3, 0x2E, 0x7E}>(),
        register_function<vector::vand_vv, inst_info{0x57, 0x0, 0x12, 0x7E}>(),
        register_function<vector::vand_vx, inst_info{0x57, 0x4, 0x12, 0x7E}>(),
        register_function<vector::vand_vi, inst_info{0x57, 0x3, 0x12, 0x7E}>(),
        register_function<vector::vor_vv, inst_info{0x57, 0x0, 0x14, 0x7E}>(),
        register_function<vector::vor_vx, inst_info{0x57, 0x4, 0x14, 0x7E}>(),
        register_function<vector::vor_vi, inst_info{0x57, 0x3, 0x14, 0x7E}>(),
        register_function<vector::vxor_vv, inst_info{0x57, 0x0, 0x16, 0x7E}>(),
        register_function<vector::vxor_vx, inst_info{0x57, 0x4, 0x16, 0x7E}>(),
        register_function<vector::vxor_vi, inst_info{0x57, 0x3, 0x16, 0x7E}>(),
        register_function<vector::vle8, inst_info{0x07, 0x0, any}>(),
        register_function<vector::vse8, inst_info{0x27, 0x0, any}>(),
        register_function<vector::vle16, inst_info{0x07, 0x5, any}>(),
        register_function<vector::vse16, inst_info{0x27, 0x5, any}>(),
        register_function<vector::vle32, inst_info{0x07, 0x6, any}>(),
        register_function<vector::vse32, inst_info{0x27, 0x6, any}>(),
        register_function<vector::vle64, inst_info{0x07, 0x7, any}>(),
        register_function<vector::vse64, inst_info{0x27, 0x7, any}>(),
        register_function<vector::vlse8, inst_info{0x07, 0x0, 0x04, 0x06}>(),
        register_function<vector::vsse8, inst_info{0x27, 0x0, 0x04, 0x06}>(),
        register_function<vector::vlse16, inst_info{0x07, 0x5, 0x04, 0x06}>(),
        register_function<vector::vsse16, inst_info{0x27, 0x5, 0x04, 0x06}>(),
        register_function<vector::vlse32, inst_info{0x07, 0x6, 0x04, 0x06}>(),
        register_function<vector::vsse32, inst_info{0x27, 0x6, 0x04, 0x06}>(),
        register_function<vector::vlse64, inst_info{0x07, 0x7, 0x04, 0x06}>(),
        register_function<vector::vsse64, inst_info{0x27, 0x7, 0x04, 0x06}>(),
        register_function<vector::vluxei8, inst_info{0x07, 0x0, 0x02, 0x06}>(),
        register_function<vector::vsuxei8, inst_info{0x27, 0x0, 0x02, 0x06}>(),
        register_function<vector::vluxei16, inst_info{0x07, 0x5, 0x02, 0x06}>(),
        register_function<vector::vsuxei16, inst_info{0x27, 0x5, 0x02, 0x06}>(),
        register_function<vector::vluxei32, inst_info{0x07, 0x6, 0x02, 0x06}>(),
        register_function<vector::vsuxei32, inst_info{0x27, 0x6, 0x02, 0x06}>(),
        register_function<vector::vluxei64, inst_info{0x07, 0x7, 0x02, 0x06}>(),
        register_function<vector::vsuxei64, inst_info{0x27, 0x7, 0x02, 0x06}>(),
        register_function<vector::vle8, inst_info{0x07, 0x0, 0x06, 0x06}>(),
        register_function<vector::vse8, inst_info{0x27, 0x0, 0x06, 0x06}>(),
        register_function<vector::vle16, inst_info{0x07, 0x5, 0x06, 0x06}>(),
        register_function<vector::vse16, inst_info{0x27, 0x5, 0x06, 0x06}>(),
        register_function<vector::vle32, inst_info{0x07, 0x6, 0x06, 0x06}>(),
        register_function<vector::vse32, inst_info{0x27, 0x6, 0x06, 0x06}>(),
        register_function<vector::vle64, inst_info{0x07, 0x7, 0x06, 0x06}>(),
        register_function<vector::vse64, inst_info{0x27, 0x7, 0x06, 0x06}>());

    template <>
    struct inst_set_of<::cvm2::isa::v> {
        static constexpr auto value = with_vector_state_guard(vector_set);
    };

} // namespace cvm2::detail::exec
