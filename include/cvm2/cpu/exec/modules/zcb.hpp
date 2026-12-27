#pragma once

/// Zcb：C 的附加压缩指令。按指令级依赖启用 Zbb / Zba / M 子集；
/// 识别在 lookup 的编译期扩展开关内，不增加压缩表格尺寸或寄存器状态。

#include <cstdint>
#include <utility>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/c.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"

namespace cvm2::detail::exec::zcb {

    constexpr bool match(std::uint32_t raw, std::uint32_t value, std::uint32_t mask) noexcept {
        return (raw & mask) == value;
    }

    template <std::uint32_t Xlen, bool HasZbb, bool HasZba, bool HasM>
    constexpr bool is_encoding(std::uint32_t raw) noexcept {
        if (match(raw, 0x8000, 0xFC03) || // C.LBU
            match(raw, 0x8400, 0xFC43) || // C.LHU
            match(raw, 0x8440, 0xFC43) || // C.LH
            match(raw, 0x8800, 0xFC03) || // C.SB
            match(raw, 0x8C00, 0xFC43) || // C.SH
            match(raw, 0x9C61, 0xFC7F) || // C.ZEXT.B
            match(raw, 0x9C75, 0xFC7F))   // C.NOT
            return true;
        if constexpr (HasZbb) {
            if (match(raw, 0x9C65, 0xFC7F) || // C.SEXT.B
                match(raw, 0x9C69, 0xFC7F) || // C.ZEXT.H
                match(raw, 0x9C6D, 0xFC7F))   // C.SEXT.H
                return true;
        }
        if constexpr (HasZba && Xlen == 64) {
            if (match(raw, 0x9C71, 0xFC7F)) // C.ZEXT.W
                return true;
        }
        if constexpr (HasM) {
            if (match(raw, 0x9C41, 0xFC63)) // C.MUL
                return true;
        }
        return false;
    }

    template <std::uint32_t Xlen, bool HasZbb, bool HasZba, bool HasM>
    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher<Xlen, HasZbb, HasZba, HasM>::exec(
        Regs&         c,
        Mem&          mem,
        Io&           io,
        std::uint32_t raw) {
        const std::uint8_t  rdp  = creg_of(field_of<cbits::rd3>(raw));
        const std::uint8_t  rs2p = creg_of(field_of<cbits::rs2_3>(raw));
        const std::uint32_t q    = quadrant_of(raw);
        const std::uint32_t f3   = compressed_funct3_of(raw);

        if (q == 0 && f3 == 4) {
            const std::uint32_t op   = (raw >> 10) & 7u;
            const std::uint8_t  base = creg_of(field_of<cbits::rd3>(raw));
            const std::uint64_t addr = [&] {
                std::uint32_t off = 0;
                if (op == 0 || op == 2)
                    off = (((raw >> 5) & 1u) << 1) | ((raw >> 6) & 1u);
                else
                    off = ((raw >> 5) & 1u) << 1;
                return address_of(c, base, static_cast<std::int32_t>(off));
            }();
            if (op == 0) { // C.LBU
                auto r = mem.template load<std::uint8_t>(addr);
                if (r.err) [[unlikely]]
                    return std::move(r.err);
                c.x.st(rs2p, static_cast<xreg_t<Regs>>(r.value));
            } else if (op == 1) { // C.LHU / C.LH
                auto r = mem.template load<std::uint16_t>(addr);
                if (r.err) [[unlikely]]
                    return std::move(r.err);
                if (((raw >> 6) & 1u) == 0)
                    c.x.st(rs2p, static_cast<xreg_t<Regs>>(r.value));
                else
                    c.x.st(rs2p, sext_to<Regs>(r.value));
            } else if (op == 2) { // C.SB
                if (auto e = store_mem(mem, io, addr, static_cast<std::uint8_t>(c.x.ld(rs2p)))) [[unlikely]]
                    return e;
            } else if (op == 3) { // C.SH
                if (auto e = store_mem(mem, io, addr, static_cast<std::uint16_t>(c.x.ld(rs2p)))) [[unlikely]]
                    return e;
            } else {
                return make_trap(illegal_instruction{raw});
            }
            c.pc += 2;
            return nullptr;
        }

        if constexpr (HasM) {
            if (q == 1 && f3 == 4 && match(raw, 0x9C41, 0xFC63)) {
                c.x.st(rdp, static_cast<xreg_t<Regs>>(c.x.ld(rdp) * c.x.ld(rs2p)));
                c.pc += 2;
                return nullptr;
            }
        }

        if (q == 1 && f3 == 4) {
            xreg_t<Regs> value = c.x.ld(rdp);
            if (match(raw, 0x9C61, 0xFC7F)) { // C.ZEXT.B
                value &= 0xFFu;
            } else if (match(raw, 0x9C75, 0xFC7F)) { // C.NOT
                value = ~value;
            } else if constexpr (HasZbb) {
                if (match(raw, 0x9C65, 0xFC7F)) // C.SEXT.B
                    value = sext_to<Regs>(static_cast<std::uint8_t>(value));
                else if (match(raw, 0x9C69, 0xFC7F)) // C.ZEXT.H
                    value &= 0xFFFFu;
                else if (match(raw, 0x9C6D, 0xFC7F)) // C.SEXT.H
                    value = sext_to<Regs>(static_cast<std::uint16_t>(value));
                else if constexpr (Xlen == 64 && HasZba) {
                    if (match(raw, 0x9C71, 0xFC7F)) // C.ZEXT.W
                        value = static_cast<std::uint32_t>(value);
                    else
                        return make_trap(illegal_instruction{raw});
                } else {
                    return make_trap(illegal_instruction{raw});
                }
            } else if constexpr (Xlen == 64 && HasZba) {
                if (match(raw, 0x9C71, 0xFC7F)) // C.ZEXT.W
                    value = static_cast<std::uint32_t>(value);
                else
                    return make_trap(illegal_instruction{raw});
            } else {
                return make_trap(illegal_instruction{raw});
            }
            c.x.st(rdp, value);
            c.pc += 2;
            return nullptr;
        }

        return make_trap(illegal_instruction{raw});
    }

} // namespace cvm2::detail::exec::zcb
