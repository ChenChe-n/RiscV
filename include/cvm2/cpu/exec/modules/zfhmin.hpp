#pragma once

/// Zfhmin: half-precision loads/stores, bit moves, and conversions only.

#include <cstdint>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/f.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::exec {

    namespace zfhmin {

        using flh = f::fp::memory<16, false>;
        using fsh = f::fp::memory<16, true>;

        struct move_x_h {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const auto d = enc::R::decode(raw);
                if (d.rs2 != 0 || funct3_of(raw) != 0)
                    return make_trap(illegal_instruction{raw});
                const std::uint16_t bits = f::fp::value<16>::bits_of(f::fp::regs_of(c), d.rs1);
                c.x.st(d.rd, sext_to<Regs>(bits));
                c.pc += 4;
                return nullptr;
            }
        };

        struct move_h_x {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const auto d = enc::R::decode(raw);
                if (d.rs2 != 0 || funct3_of(raw) != 0)
                    return make_trap(illegal_instruction{raw});
                f::fp::value<16>::store_bits(f::fp::regs_of(c), d.rd,
                                             static_cast<std::uint16_t>(c.x.ld(d.rs1)));
                c.pc += 4;
                return nullptr;
            }
        };

        template <int From, int To>
        struct convert {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                auto& fregs = f::fp::regs_of(c);
                const std::uint32_t encoded_rm = funct3_of(raw);
                const std::uint32_t rm = encoded_rm == 7u ? ((fregs.fcsr >> 5) & 7u) : encoded_rm;
                if (rm > 4u)
                    return make_trap(illegal_instruction{raw});
                return f::fp::convert<From, To>::template exec<Regs, Mem, Io>(c, mem, io, raw);
            }
        };

        template <bool HasD>
        template <class Regs, class Mem, class Io>
        trap_ptr conversion_dispatcher<HasD>::exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
            const std::uint32_t rs2 = (raw >> 20) & 0x1Fu;
            const std::uint32_t funct7 = funct7_of(raw);
            if (funct7 == 0x20u && rs2 == 2u)
                return convert<16, 32>::template exec<Regs, Mem, Io>(c, mem, io, raw);
            if constexpr (HasD) {
                if (funct7 == 0x21u && rs2 == 2u)
                    return convert<16, 64>::template exec<Regs, Mem, Io>(c, mem, io, raw);
                if (funct7 == 0x22u && rs2 == 1u)
                    return convert<64, 16>::template exec<Regs, Mem, Io>(c, mem, io, raw);
            }
            if (funct7 == 0x22u && rs2 == 0u)
                return convert<32, 16>::template exec<Regs, Mem, Io>(c, mem, io, raw);
            return make_trap(illegal_instruction{raw});
        }
    } // namespace zfhmin

    inline constexpr auto zfhmin_set = with_fp_state_guard(merge(
        register_function<zfhmin::flh, inst_info{0x07, 0x1, any}>(),
        register_function<zfhmin::fsh, inst_info{0x27, 0x1, any}>(),
        register_function<zfhmin::move_x_h, inst_info{0x53, 0x0, 0x72}>(),
        register_function<zfhmin::move_h_x, inst_info{0x53, 0x0, 0x7A}>()));

    template <>
    struct inst_set_of<::cvm2::isa::zfhmin> {
        static constexpr auto value = zfhmin_set;
    };

} // namespace cvm2::detail::exec
