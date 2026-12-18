#pragma once

/// RVV 1.0 configuration instructions and integer vector operations.
/// These handlers enter the dispatch table only through isa::v.

#include <algorithm>
#include <cstdint>
#include <utility>
#include <type_traits>

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/exec/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/vector.hpp"

namespace cvm::detail::exec {

    namespace vector {

        inline constexpr std::uint32_t opcode = 0x57;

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
                    return apply(c, rd, avl, requested_vtype);
                }

                return make_trap(illegal_instruction{raw});
            }

        private:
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

                if (sew * lmul_den > ::cvm::detail::reg::vector_elen_bits * lmul_num)
                    return false;

                const std::uint64_t numerator =
                    static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits) * lmul_num;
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
                ::cvm::detail::reg::vector_elen_bits * out.lmul_num)
                return false;

            const std::uint64_t numerator =
                static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits) * out.lmul_num;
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

        inline std::uint64_t element(const ::cvm::detail::reg::vector_registers& v,
                                    unsigned base, std::uint64_t index,
                                    unsigned sew) noexcept {
            const std::uint64_t bit = index * sew;
            const unsigned reg_offset = static_cast<unsigned>(bit / 128);
            const unsigned in_reg = static_cast<unsigned>(bit % 128);
            const unsigned lane = in_reg / 64;
            const unsigned shift = in_reg % 64;
            return (v.reg[base + reg_offset][lane] >> shift) & element_mask(sew);
        }

        inline void set_element(::cvm::detail::reg::vector_registers& v,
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

        template <unsigned Eew, bool Store, bool Strided = false>
        struct unit_stride {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                // The dispatch key cannot see lumop/sumop. Validate the entire
                // fixed encoding here, including nf, mew, mop, and lumop/sumop.
                constexpr std::uint32_t opcode = Store ? 0x27u : 0x07u;
                constexpr unsigned width = Eew == 8 ? 0u : Eew == 16 ? 5u : Eew == 32 ? 6u : 7u;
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
                    (!Store && !vm && vd_vs3 == 0))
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
                            static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / Eew));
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
                    (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == logical_form::vx) {
                    constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    if constexpr (xlen < 64) {
                        if (type.sew > xlen && ((scalar >> (xlen - 1)) & 1) != 0)
                            scalar |= ~element_mask(xlen);
                    }
                    scalar &= element_mask(type.sew);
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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                if (vm || !valid_group(vd, type) || !valid_group(vs2, type) ||
                    (Form == merge_form::vvm && !valid_group(operand, type)))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == merge_form::vxm) {
                    constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    if constexpr (xlen < 64) {
                        if (type.sew > xlen && ((scalar >> (xlen - 1)) & 1u) != 0)
                            scalar |= ~element_mask(xlen);
                    }
                    scalar &= element_mask(type.sew);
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
                        const bool select_second = i < ::cvm::detail::reg::vector_vlen_bits &&
                            ((selector[static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        const std::uint64_t first = element(v, vs2, i, type.sew);
                        const std::uint64_t second = [&]() -> std::uint64_t {
                            if constexpr (Form == merge_form::vvm)
                                return element(v, operand, i, type.sew);
                            else
                                return scalar;
                        }();
                        set_element(v, vd, i, type.sew, select_second ? second : first);
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax, static_cast<std::uint64_t>(
                                ::cvm::detail::reg::vector_vlen_bits / type.sew));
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

        enum class shift_kind : std::uint8_t { left_logical, right_logical, right_arithmetic };
        enum class shift_form : std::uint8_t { vv, vx, vi };

        template <shift_kind Kind, shift_form Form>
        struct shift {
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
                    (!vm && vd == 0))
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
                            std::uint64_t result = 0;
                            if constexpr (Kind == shift_kind::left_logical) {
                                // value is unsigned and amount is always less than SEW <= 64.
                                result = (value << amount) & mask;
                            } else if constexpr (Kind == shift_kind::right_logical) {
                                result = value >> amount;
                            } else {
                                // Construct sign fill with unsigned operations; signed right
                                // shift is implementation-defined and must not be relied on.
                                result = value >> amount;
                                const std::uint64_t sign_bit = std::uint64_t{1} << (type.sew - 1);
                                if ((value & sign_bit) != 0)
                                    result |= mask ^ (mask >> amount);
                            }
                            set_element(v, vd, i, type.sew, result & mask);
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, mask);
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                    (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                std::uint64_t scalar = 0;
                if constexpr (Form == minmax_form::vx) {
                    constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                    scalar = static_cast<std::uint64_t>(c.x.ld(operand));
                    if constexpr (xlen < 64) {
                        if (type.sew > xlen && ((scalar >> (xlen - 1)) & 1) != 0)
                            scalar |= ~element_mask(xlen);
                    }
                    scalar &= element_mask(type.sew);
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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                if (!valid_group(vd, type) || !valid_group(vs2, type) || (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                std::uint64_t scalar = static_cast<std::uint64_t>(c.x.ld(rs1));
                if constexpr (xlen < 64) {
                    if (type.sew > xlen && ((scalar >> (xlen - 1)) & 1) != 0)
                        scalar |= ~element_mask(xlen);
                }
                scalar &= element_mask(type.sew);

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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                if (!valid_group(vd, type) || !valid_group(vs2, type) || (!vm && vd == 0))
                    return make_trap(illegal_instruction{raw});

                // Match vadd.vx: sign-extend the XLEN scalar only when SEW is wider.
                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                std::uint64_t scalar = static_cast<std::uint64_t>(c.x.ld(rs1));
                if constexpr (xlen < 64) {
                    if (type.sew > xlen && ((scalar >> (xlen - 1)) & 1) != 0)
                        scalar |= ~element_mask(xlen);
                }
                scalar &= element_mask(type.sew);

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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                if (!valid_group(vd, type) || !valid_group(vs2, type) || (!vm && vd == 0))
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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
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
                    !valid_group(vs2, type) || (!vm && vd == 0))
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
                            set_element(v, vd, i, type.sew, (a - b) & element_mask(type.sew));
                        } else if (vma) {
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                        }
                    }

                    if (vta) {
                        const std::uint64_t tail_end =
                            std::max(type.vlmax,
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }
        };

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
                    !valid_group(vs2, type) || (!vm && vd == 0))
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
                                     static_cast<std::uint64_t>(::cvm::detail::reg::vector_vlen_bits / type.sew));
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(v, vd, i, type.sew, element_mask(type.sew));
                    }
                }

                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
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
        register_function<vector::vadd_vv, inst_info{0x57, 0x0, 0x00, 0x7E}>(),
        register_function<vector::vadd_vx, inst_info{0x57, 0x4, 0x00, 0x7E}>(),
        register_function<vector::vadd_vi, inst_info{0x57, 0x3, 0x00, 0x7E}>(),
        register_function<vector::vsub_vv, inst_info{0x57, 0x0, 0x04, 0x7E}>(),
        register_function<vector::vsub_vx, inst_info{0x57, 0x4, 0x04, 0x7E}>(),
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
        register_function<vector::vsse64, inst_info{0x27, 0x7, 0x04, 0x06}>());

    template <>
    struct inst_set_of<::cvm::isa::v> {
        static constexpr auto value = vector_set;
    };

} // namespace cvm::detail::exec
