#pragma once

// Zvbc: vector carry-less multiplication over 64-bit polynomial elements.
#include <array>
#include <cstdint>
#include "cvm/cpu/exec/modules/vector.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::detail::exec {
    namespace zvbc {
        constexpr std::array<std::uint64_t, 2> clmul64(std::uint64_t a,
                                                       std::uint64_t b) noexcept {
            std::uint64_t low = a & (std::uint64_t{0} - (b & 1u));
            std::uint64_t high = 0;
            // Fixed iteration count and mask-based selection satisfy Zvkt's
            // data-independent execution requirement when both tags are enabled.
            for (unsigned bit = 1; bit < 64; ++bit) {
                const std::uint64_t select = std::uint64_t{0} - ((b >> bit) & 1u);
                low ^= (a << bit) & select;
                high ^= (a >> (64u - bit)) & select;
            }
            return {low, high};
        }

        template <bool High, bool Scalar>
        struct instruction {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                using namespace ::cvm::detail::exec::vector;
                decoded_vtype type{};
                if (!decode_vtype<Regs>(c.v.csr.vtype, type) || type.sew != 64)
                    return make_trap(illegal_instruction{raw});

                const unsigned vd = (raw >> 7) & 0x1fu;
                const unsigned rs1 = (raw >> 15) & 0x1fu;
                const unsigned vs2 = (raw >> 20) & 0x1fu;
                const bool vm = ((raw >> 25) & 1u) != 0;
                if (!valid_group(vd, type) || !valid_group(vs2, type) ||
                    (!Scalar && !valid_group(rs1, type)) ||
                    (!vm && (vd == 0 || vs2 == 0 || (!Scalar && rs1 == 0))))
                    return make_trap(illegal_instruction{raw});

                const auto snapshot = c.v.reg;
                const std::uint64_t scalar = Scalar
                    ? static_cast<std::uint64_t>(c.x.ld(rs1)) : 0;
                const std::uint64_t vl = c.v.csr.vl;
                const std::uint64_t vstart = c.v.csr.vstart;
                const bool vta = ((c.v.csr.vtype >> 6) & 1u) != 0;
                const bool vma = ((c.v.csr.vtype >> 7) & 1u) != 0;
                if (vstart < vl) {
                    for (std::uint64_t i = vstart; i < vl; ++i) {
                        const bool active = vm ||
                            ((snapshot[0][static_cast<unsigned>(i / 64)] >> (i % 64)) & 1u) != 0;
                        if (!active) {
                            if (vma) set_element(c.v, vd, i, 64, ~std::uint64_t{0});
                            continue;
                        }
                        const std::uint64_t a = source_element(snapshot, vs2, i);
                        const std::uint64_t b = Scalar ? scalar : source_element(snapshot, rs1, i);
                        const auto product = clmul64(a, b);
                        set_element(c.v, vd, i, 64, product[High ? 1u : 0u]);
                    }
                    if (vta) {
                        for (std::uint64_t i = vl; i < type.vlmax; ++i)
                            set_element(c.v, vd, i, 64, ~std::uint64_t{0});
                    }
                }
                c.v.csr.vstart = 0;
                c.pc += 4;
                return nullptr;
            }

        private:
            static std::uint64_t source_element(
                const std::array<std::array<std::uint64_t, 2>, 32>& regs,
                unsigned base, std::uint64_t index) noexcept {
                const std::uint64_t bit = index * 64;
                const unsigned reg_offset = static_cast<unsigned>(bit / 128);
                const unsigned in_reg = static_cast<unsigned>(bit % 128);
                return regs[base + reg_offset][in_reg / 64];
            }
        };

        using vclmul_vv = instruction<false, false>;
        using vclmul_vx = instruction<false, true>;
        using vclmulh_vv = instruction<true, false>;
        using vclmulh_vx = instruction<true, true>;
    }

    inline constexpr auto zvbc_set = merge(
        register_function<zvbc::vclmul_vv, inst_info{0x57, 0x2, 0x18, 0x7E}>(),
        register_function<zvbc::vclmul_vx, inst_info{0x57, 0x6, 0x18, 0x7E}>(),
        register_function<zvbc::vclmulh_vv, inst_info{0x57, 0x2, 0x1A, 0x7E}>(),
        register_function<zvbc::vclmulh_vx, inst_info{0x57, 0x6, 0x1A, 0x7E}>());

    template <>
    struct zvbc_set_holder<true> {
        static constexpr auto value = with_vector_state_guard(zvbc_set);
    };

    template <>
    struct inst_set_of<::cvm::isa::zvbc> {
        static constexpr auto value = bundle<>{};
    };
}


