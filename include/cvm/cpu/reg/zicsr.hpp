#pragma once

#include <cstdint>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    /// 机器模式 CSR 地址
    namespace csr_addr {
        inline constexpr std::uint16_t mstatus  = 0x300;
        inline constexpr std::uint16_t misa     = 0x301;
        inline constexpr std::uint16_t mie      = 0x304;
        inline constexpr std::uint16_t mtvec    = 0x305;
        inline constexpr std::uint16_t mscratch = 0x340;
        inline constexpr std::uint16_t mepc     = 0x341;
        inline constexpr std::uint16_t mcause   = 0x342;
        inline constexpr std::uint16_t mtval    = 0x343;
        inline constexpr std::uint16_t mip      = 0x344;
    } // namespace csr_addr

    /// 机器模式 CSR 文件：按地址读写，未实现的地址返回 false 由调用方报非法指令。
    /// 恒按 64 位存，宽度截断交给调用方用 xreg 取值，因此不依赖 XLEN。
    struct machine_csr {
        // 写入口即收敛到合法值，读路径不再掩码
        static constexpr std::uint64_t mstatus_mask = 0x1888;            // MIE / MPIE / MPP
        static constexpr std::uint64_t mie_mask     = 0x0888;            // MSIE / MTIE / MEIE
        static constexpr std::uint64_t mepc_mask    = ~std::uint64_t{1}; // bit0 恒 0；IALIGN=16 时 bit1 可写

        std::uint64_t mstatus  = 0;
        std::uint64_t misa     = 0;
        std::uint64_t mie      = 0;
        std::uint64_t mtvec    = 0;
        std::uint64_t mscratch = 0;
        std::uint64_t mepc     = 0;
        std::uint64_t mcause   = 0;
        std::uint64_t mtval    = 0;
        std::uint64_t mip      = 0;

        /// MODE >= 2 属保留编码，收敛到 direct
        static constexpr std::uint64_t tvec_of(std::uint64_t v) noexcept {
            const std::uint64_t mode = v & 3;
            return (v & ~std::uint64_t{3}) | (mode <= 1 ? mode : 0);
        }

        constexpr bool read(std::uint16_t addr, std::uint64_t& out) const noexcept {
            switch (addr) {
            case csr_addr::mstatus: out = mstatus; break;
            case csr_addr::misa: out = misa; break;
            case csr_addr::mie: out = mie; break;
            case csr_addr::mtvec: out = mtvec; break;
            case csr_addr::mscratch: out = mscratch; break;
            case csr_addr::mepc: out = mepc; break;
            case csr_addr::mcause: out = mcause; break;
            case csr_addr::mtval: out = mtval; break;
            case csr_addr::mip: out = mip; break;
            default: return false;
            }
            return true;
        }

        constexpr bool write(std::uint16_t addr, std::uint64_t v) noexcept {
            switch (addr) {
            case csr_addr::mstatus: mstatus = v & mstatus_mask; break;
            case csr_addr::misa: misa = v; break;
            case csr_addr::mie: mie = v & mie_mask; break;
            case csr_addr::mtvec: mtvec = tvec_of(v); break;
            case csr_addr::mscratch: mscratch = v; break;
            case csr_addr::mepc: mepc = v & mepc_mask; break;
            case csr_addr::mcause: mcause = v; break;
            case csr_addr::mtval: mtval = v; break;
            case csr_addr::mip: mip = v & mie_mask; break;
            default: return false;
            }
            return true;
        }
    };

    template <>
    struct reg_groups_of<isa::zicsr> {
        static constexpr bool present = true;
        machine_csr csr;
    };
} // namespace cvm::detail::reg
