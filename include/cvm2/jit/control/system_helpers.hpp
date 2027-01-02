#pragma once

/// Shared semantic entry for the small SYSTEM subset emitted by JIT backends.
/// It delegates architectural behavior to the same helpers used by interpreter
/// dispatch; JIT code only captures operands and chooses its block exit.

#include <cstdint>

#include "cvm2/cpu/exec/modules/priv.hpp"
#include "cvm2/cpu/exec/modules/zicsr.hpp"

namespace cvm2::jit::system_helpers {

    template <class Regs, class Mem, class Io>
    trap_ptr execute(std::uint32_t raw, std::uint64_t rs1_value,
                     std::uint64_t rs2_value, Regs& regs, Mem& mem, Io& io) {
        const auto opcode = raw & 0x7fu;
        const auto funct3 = (raw >> 12) & 7u;
        const auto funct7 = raw >> 25;

        if (opcode == 0x73u && funct3 == 0 && funct7 == 0x09u)
            return ::cvm2::detail::exec::deliver::sfence_vma_semantics(
                regs, mem, raw, rs1_value, rs2_value);

        const auto csr = static_cast<std::uint16_t>(raw >> 20);
        const auto rd = static_cast<std::uint8_t>((raw >> 7) & 31u);
        const auto rs1 = static_cast<std::uint8_t>((raw >> 15) & 31u);
        if (opcode == 0x73u && csr == 0x180u && rd == 0 &&
            (funct3 == 1u || funct3 == 5u)) {
            const std::uint64_t source = funct3 == 5u
                ? static_cast<std::uint64_t>(rs1)
                : (rs1 == 0 ? 0 : rs1_value);
            // CSRRW[I] rd=x0 never reads the old CSR. Keep the canonical
            // csr_write(), deliver::sync(), and PC-advance implementation.
            return ::cvm2::detail::exec::zicsr::detail::csr_update<
                ::cvm2::detail::exec::zicsr::detail::write_mode::swap, Regs>(
                    regs, mem, io, raw, source, true);
        }

        return make_trap(illegal_instruction{raw});
    }

} // namespace cvm2::jit::system_helpers
