#pragma once

/// Fixed VLEN=128, ELEN=64 architectural vector state.
///
/// This is state groundwork only: it does not implement vector instruction
/// execution. The register file is contributed only by isa::v. Vector CSRs
/// live in csr_file so the existing Zicsr read/write path can expose them
/// without adding a runtime extension check to CSR execution.

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"

namespace cvm2::detail::reg {

    inline constexpr std::uint32_t vector_vlen_bits = 128;
    inline constexpr std::uint32_t vector_elen_bits = 64;
    inline constexpr std::uint32_t vector_vlen_bytes = vector_vlen_bits / 8;

    /// CSR state whose values are maintained by vector instructions later.
    struct vector_csr_state {
        std::uint64_t vstart = 0;
        std::uint8_t vxsat = 0;
        std::uint8_t vxrm = 0;
        std::uint64_t vtype = 0;
        std::uint64_t vl = 0;
    };

    /// Thirty-two 128-bit vector registers. Each register is represented as
    /// two XLEN-independent 64-bit lanes to keep the layout fixed on RV32/RV64.
    /// Vector control CSRs are part of the V state and share its compile-time gate.
    struct vector_registers {
        alignas(16) std::array<std::array<std::uint64_t, 2>, 32> reg{};
        vector_csr_state csr{};
    };

    template <class... Ext>
    struct reg_groups_of<isa::v, Ext...> {
        static constexpr bool present = true;
        vector_registers v;
    };

    template <class Regs, class = void>
    struct has_vreg : std::false_type {};
    template <class Regs>
    struct has_vreg<Regs, std::void_t<decltype(std::declval<Regs&>().v)>> : std::true_type {};

    inline constexpr std::uint16_t csr_vstart = 0x008;
    inline constexpr std::uint16_t csr_vxsat  = 0x009;
    inline constexpr std::uint16_t csr_vxrm   = 0x00A;
    inline constexpr std::uint16_t csr_vcsr   = 0x00F;
    inline constexpr std::uint16_t csr_vl     = 0xC20;
    inline constexpr std::uint16_t csr_vtype  = 0xC21;
    inline constexpr std::uint16_t csr_vlenb  = 0xC22;

    constexpr bool vector_csr_read(const vector_csr_state& state, std::uint16_t addr,
                                   std::uint64_t& out) noexcept {
        switch (addr) {
        case csr_vstart: out = state.vstart; return true;
        case csr_vxsat: out = state.vxsat; return true;
        case csr_vxrm: out = state.vxrm; return true;
        case csr_vcsr: out = (static_cast<std::uint64_t>(state.vxrm) << 1) | state.vxsat; return true;
        case csr_vl: out = state.vl; return true;
        case csr_vtype: out = state.vtype; return true;
        case csr_vlenb: out = vector_vlen_bytes; return true;
        default: return false;
        }
    }

    constexpr bool vector_csr_write(vector_csr_state& state, std::uint16_t addr,
                                    std::uint64_t value) noexcept {
        switch (addr) {
        case csr_vstart: state.vstart = value; return true;
        case csr_vxsat: state.vxsat = static_cast<std::uint8_t>(value & 1); return true;
        case csr_vxrm: state.vxrm = static_cast<std::uint8_t>(value & 3); return true;
        case csr_vcsr:
            state.vxsat = static_cast<std::uint8_t>(value & 1);
            state.vxrm = static_cast<std::uint8_t>((value >> 1) & 3);
            return true;
        default: return false;
        }
    }

} // namespace cvm2::detail::reg
