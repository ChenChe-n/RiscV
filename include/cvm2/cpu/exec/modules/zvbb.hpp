#pragma once

// Zvbb: vector bit manipulation instructions. Included after vector.hpp so the
// handlers share its vtype and element helpers.
#include "cvm2/cpu/exec/modules/vector.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {
    namespace zvbb {
        enum operation : int {
            and_not, bitmanip, count_leading, count_population, count_trailing,
            rotate_left, rotate_right, widen_shift_left
        };
        enum form : int { vv, vx, vi, unary };

        constexpr std::uint64_t reverse_element(std::uint64_t x, unsigned sew) noexcept {
            std::uint64_t r = 0;
            for (unsigned i = 0; i < sew; ++i)
                r |= ((x >> i) & 1u) << (sew - 1 - i);
            return r;
        }
        constexpr unsigned reverse_byte_bits(std::uint64_t x) noexcept {
            unsigned r = 0;
            for (unsigned i = 0; i < 8; ++i) r |= static_cast<unsigned>((x >> i) & 1u) << (7 - i);
            return r;
        }
        constexpr unsigned popcount(std::uint64_t x) noexcept {
            x -= (x >> 1) & 0x5555'5555'5555'5555ull;
            x = (x & 0x3333'3333'3333'3333ull) +
                ((x >> 2) & 0x3333'3333'3333'3333ull);
            x = (x + (x >> 4)) & 0x0F0F'0F0F'0F0F'0F0Full;
            x += x >> 8;
            x += x >> 16;
            x += x >> 32;
            return static_cast<unsigned>(x & 0x7Fu);
        }
        constexpr unsigned clz_element(std::uint64_t x, unsigned sew) noexcept {
            x &= ::cvm2::detail::exec::vector::element_mask(sew);
            x |= x >> 1;
            x |= x >> 2;
            x |= x >> 4;
            x |= x >> 8;
            x |= x >> 16;
            x |= x >> 32;
            return sew - popcount(x);
        }
        constexpr unsigned ctz_element(std::uint64_t x, unsigned sew) noexcept {
            const auto mask = ::cvm2::detail::exec::vector::element_mask(sew);
            x &= mask;
            const std::uint64_t lowest_bit = x & (std::uint64_t{0} - x);
            return popcount((lowest_bit - 1u) & mask);
        }

        template <unsigned Width, unsigned Stage, bool Left>
#if defined(_MSC_VER)
        __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
        __attribute__((noinline))
#endif
        std::uint64_t fixed_rotate_stage(std::uint64_t value, std::uint64_t amount,
                                         std::uint64_t mask) {
            constexpr unsigned stages = Width == 8 ? 3u : Width == 16 ? 4u :
                                        Width == 32 ? 5u : 6u;
            if constexpr (Stage == stages) {
                return value;
            } else {
                constexpr unsigned distance = 1u << Stage;
                std::uint64_t candidate = 0;
                if constexpr (Left)
                    candidate = ((value << distance) | (value >> (Width - distance))) & mask;
                else
                    candidate = ((value >> distance) | (value << (Width - distance))) & mask;
                const std::uint64_t select =
                    std::uint64_t{0} - ((amount >> Stage) & std::uint64_t{1});
                value ^= (value ^ candidate) & select;
                return fixed_rotate_stage<Width, Stage + 1, Left>(value, amount, mask);
            }
        }

        template <unsigned Width, unsigned Stage>
#if defined(_MSC_VER)
        __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
        __attribute__((noinline))
#endif
        std::uint64_t fixed_widen_shift_stage(std::uint64_t value, std::uint64_t amount,
                                              std::uint64_t mask) {
            constexpr unsigned stages = Width == 16 ? 4u : Width == 32 ? 5u : 6u;
            if constexpr (Stage == stages) {
                return value;
            } else {
                constexpr unsigned distance = 1u << Stage;
                const std::uint64_t candidate = (value << distance) & mask;
                const std::uint64_t select =
                    std::uint64_t{0} - ((amount >> Stage) & std::uint64_t{1});
                value ^= (value ^ candidate) & select;
                return fixed_widen_shift_stage<Width, Stage + 1>(value, amount, mask);
            }
        }

        template <operation Op, form Form>
        struct instruction {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                using namespace ::cvm2::detail::exec::vector;
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type))
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 31u;
                const unsigned rs1 = (raw >> 15) & 31u;
                const unsigned vs2 = (raw >> 20) & 31u;
                const bool vm = ((raw >> 25) & 1u) != 0;
                const bool widening = Op == widen_shift_left;
                if constexpr (Op == bitmanip) {
                    if (rs1 != 8 && rs1 != 9 && rs1 != 10 &&
                        rs1 != 12 && rs1 != 13 && rs1 != 14)
                        return make_trap(illegal_instruction{raw});
                }
                if (widening && (type.sew > 32 || type.lmul_num * 2 > type.lmul_den * 8))
                    return make_trap(illegal_instruction{raw});

                decoded_vtype dst_type = type;
                if (widening) dst_type.lmul_num *= 2;
                if (!valid_group(vd, dst_type) || !valid_group(vs2, type) ||
                    (!vm && (vd == 0 || vs2 == 0 || (Form == vv && rs1 == 0))))
                    return make_trap(illegal_instruction{raw});
                if constexpr (Form == vv) {
                    if (!valid_group(rs1, type)) return make_trap(illegal_instruction{raw});
                }
                bool widening_overlap = false;
                if (widening) {
                    const bool overlap_vs2 = overlaps(vd, dst_type, vs2, type);
                    if (overlap_vs2) {
                        if (!widening_overlap_ok(vd, dst_type, vs2, type))
                            return make_trap(illegal_instruction{raw});
                        widening_overlap = true;
                    }
                    if constexpr (Form == vv) {
                        if (overlaps(vd, dst_type, rs1, type)) {
                            if (!widening_overlap_ok(vd, dst_type, rs1, type))
                                return make_trap(illegal_instruction{raw});
                            widening_overlap = true;
                        }
                    }
                }

                // Snapshot vector sources: widening destinations may cover a
                // source register, and element writes must not affect later reads.
                const auto snapshot = c.v.reg;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                const unsigned out_sew = widening ? type.sew * 2 : type.sew;
                const std::uint64_t mask = element_mask(out_sew);
                const unsigned shift_mask = out_sew - 1;

                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm || ((snapshot[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma || widening_overlap) set_element(c.v, vd, i, out_sew, mask);
                            continue;
                        }
                        const std::uint64_t a = snapshot_element(snapshot, vs2, i, type.sew);
                        std::uint64_t b = 0;
                        if constexpr (Form == vv)
                            b = snapshot_element(snapshot, rs1, i, type.sew);
                        else if constexpr (Form == vx) {
                            b = static_cast<std::uint64_t>(c.x.ld(rs1));
                            if constexpr (Op != rotate_left && Op != rotate_right && Op != widen_shift_left) {
                                constexpr unsigned xlen = sizeof(xreg_t<Regs>) * 8;
                                if (type.sew > xlen) {
                                    const std::uint64_t sign_mask =
                                        std::uint64_t{0} - ((b >> (xlen - 1)) & 1u);
                                    b |= sign_mask & ~element_mask(xlen);
                                }
                            }
                        } else if constexpr (Form == vi) {
                            b = rs1;
                        }

                        std::uint64_t value = 0;
                        if constexpr (Op == and_not) value = a & ~b;
                        else if constexpr (Op == bitmanip) {
                            switch (rs1) {
                            case 10: value = reverse_element(a, type.sew); break;
                            case 8:
                                for (unsigned byte = 0; byte < type.sew / 8; ++byte)
                                    value |= static_cast<std::uint64_t>(reverse_byte_bits((a >> (byte * 8)) & 0xffu)) << (byte * 8);
                                break;
                            case 9:
                                for (unsigned byte = 0; byte < type.sew / 8; ++byte)
                                    value |= ((a >> (byte * 8)) & 0xffu) << (type.sew - 8 - byte * 8);
                                break;
                            case 12: value = clz_element(a, type.sew); break;
                            case 13: value = ctz_element(a, type.sew); break;
                            case 14: value = popcount(a); break;
                            default: return make_trap(illegal_instruction{raw});
                            }
                        } else if constexpr (Op == count_leading) value = clz_element(a, type.sew);
                        else if constexpr (Op == count_population) value = popcount(a);
                        else if constexpr (Op == count_trailing) value = ctz_element(a, type.sew);
                        else if constexpr (Op == rotate_left || Op == rotate_right) {
                            const unsigned sh = static_cast<unsigned>(b) & (type.sew - 1);
                            if constexpr (std::is_base_of_v<
                                              ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                if constexpr (Op == rotate_left) {
                                    switch (type.sew) {
                                    case 8: value = fixed_rotate_stage<8, 0, true>(a, sh, mask); break;
                                    case 16: value = fixed_rotate_stage<16, 0, true>(a, sh, mask); break;
                                    case 32: value = fixed_rotate_stage<32, 0, true>(a, sh, mask); break;
                                    default: value = fixed_rotate_stage<64, 0, true>(a, sh, mask); break;
                                    }
                                } else {
                                    switch (type.sew) {
                                    case 8: value = fixed_rotate_stage<8, 0, false>(a, sh, mask); break;
                                    case 16: value = fixed_rotate_stage<16, 0, false>(a, sh, mask); break;
                                    case 32: value = fixed_rotate_stage<32, 0, false>(a, sh, mask); break;
                                    default: value = fixed_rotate_stage<64, 0, false>(a, sh, mask); break;
                                    }
                                }
                            } else {
                                const unsigned reverse_shift = (type.sew - sh) & (type.sew - 1u);
                                if constexpr (Op == rotate_left)
                                    value = (a << sh) | (a >> reverse_shift);
                                else
                                    value = (a >> sh) | (a << reverse_shift);
                            }
                        } else if constexpr (Op == widen_shift_left) {
                            const unsigned sh = static_cast<unsigned>(b) & shift_mask;
                            if constexpr (std::is_base_of_v<
                                              ::cvm2::detail::reg::empty<::cvm2::isa::zvkt>, Regs>) {
                                switch (out_sew) {
                                case 16: value = fixed_widen_shift_stage<16, 0>(a, sh, mask); break;
                                case 32: value = fixed_widen_shift_stage<32, 0>(a, sh, mask); break;
                                default: value = fixed_widen_shift_stage<64, 0>(a, sh, mask); break;
                                }
                            } else {
                                value = a << sh;
                            }
                        }
                        set_element(c.v, vd, i, out_sew, value & mask);
                    }
                    if (vta || widening_overlap) {
                        const std::uint64_t tail_end = dst_type.vlmax;
                        for (std::uint64_t i = vl; i < tail_end; ++i)
                            set_element(c.v, vd, i, out_sew, mask);
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }

        private:
            static bool widening_overlap_ok(unsigned dest, const vector::decoded_vtype& dest_type,
                                            unsigned source, const vector::decoded_vtype& source_type) noexcept {
                if (dest_type.lmul_den != 1 || source_type.lmul_den != 1 ||
                    source_type.lmul_num < 1 || dest_type.lmul_num < source_type.lmul_num)
                    return false;
                return source == dest + dest_type.lmul_num - source_type.lmul_num;
            }
            static bool overlaps(unsigned a, const vector::decoded_vtype& at,
                                 unsigned b, const vector::decoded_vtype& bt) noexcept {
                const unsigned as = at.lmul_den == 1 ? at.lmul_num : 1;
                const unsigned bs = bt.lmul_den == 1 ? bt.lmul_num : 1;
                return a < b + bs && b < a + as;
            }
            static std::uint64_t snapshot_element(
                const std::array<std::array<std::uint64_t, 2>, 32>& regs,
                unsigned base, std::uint64_t index, unsigned sew) noexcept {
                const std::uint64_t bit = index * sew;
                const unsigned reg_offset = static_cast<unsigned>(bit / 128);
                const unsigned in_reg = static_cast<unsigned>(bit % 128);
                return (regs[base + reg_offset][in_reg / 64] >> (in_reg % 64)) &
                       vector::element_mask(sew);
            }
        };

        using vandn_vv = instruction<and_not, vv>;
        using vandn_vx = instruction<and_not, vx>;
        using vbitmanip = instruction<bitmanip, unary>;
        using vrol_vv = instruction<rotate_left, vv>;
        using vrol_vx = instruction<rotate_left, vx>;
        using vror_vv = instruction<rotate_right, vv>;
        using vror_vx = instruction<rotate_right, vx>;
        using vror_vi = instruction<rotate_right, vi>;
        using vwsll_vv = instruction<widen_shift_left, vv>;
        using vwsll_vx = instruction<widen_shift_left, vx>;
        using vwsll_vi = instruction<widen_shift_left, vi>;
    }

    struct integer_unary_dispatch {
        template <class Regs, class Mem, class Io>
        static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
            const unsigned selector = (raw >> 15) & 0x1Fu;
            if (selector >= 2 && selector <= 7)
                return vector::integer_extend::exec(c, mem, io, raw);
            return zvbb::vbitmanip::exec(c, mem, io, raw);
        }
    };

    inline constexpr auto zvbb_set = merge(
        register_function<zvbb::vandn_vv, inst_info{0x57, 0x0, 0x02, 0x7E}>(),
        register_function<zvbb::vandn_vx, inst_info{0x57, 0x4, 0x02, 0x7E}>(),
        register_function<zvbb::vrol_vv, inst_info{0x57, 0x0, 0x2A, 0x7E}>(),
        register_function<zvbb::vrol_vx, inst_info{0x57, 0x4, 0x2A, 0x7E}>(),
        register_function<zvbb::vror_vv, inst_info{0x57, 0x0, 0x28, 0x7E}>(),
        register_function<zvbb::vror_vx, inst_info{0x57, 0x4, 0x28, 0x7E}>(),
        register_function<zvbb::vror_vi, inst_info{0x57, 0x3, 0x28, 0x7E}>(),
        register_function<zvbb::vwsll_vv, inst_info{0x57, 0x0, 0x6A, 0x7E}>(),
        register_function<zvbb::vwsll_vx, inst_info{0x57, 0x4, 0x6A, 0x7E}>(),
        register_function<zvbb::vwsll_vi, inst_info{0x57, 0x3, 0x6A, 0x7E}>());

    template <>
    struct zvbb_set_holder<true> {
        static constexpr auto value = with_vector_state_guard(zvbb_set);
    };

    template <>
    struct vector_integer_unary_set_holder<true, false> {
        static constexpr auto value = with_vector_state_guard(merge(register_function<
            vector::integer_extend, inst_info{0x57, 0x2, 0x24, 0x7E}>()));
    };

    template <>
    struct vector_integer_unary_set_holder<true, true> {
        static constexpr auto value = with_vector_state_guard(merge(register_function<
            integer_unary_dispatch, inst_info{0x57, 0x2, 0x24, 0x7E}>()));
    };

    // Zvbb is merged only by zvbb_of when both V and Zvbb are selected.
    // Keeping the per-tag set empty prevents Zvbb-only builds from instantiating
    // handlers that require the vector register state.
    template <>
    struct inst_set_of<::cvm2::isa::zvbb> {
        static constexpr auto value = bundle<>{};
    };
}
