// Fixed VLEN=128 / ELEN=64 vector state and CSR groundwork.
//
// Compile: g++ -std=c++23 -Wall -Wextra -Werror -I include tests/unit/vector_state.cpp

#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <variant>
#include <utility>

#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/reg/vector.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;

    using regs_plain = cvm2::vcpu<isa::rv64i, isa::zicsr>::regs_t;
    using regs_vector = cvm2::vcpu<isa::rv64i, isa::zicsr, isa::v>::regs_t;
    using regs_vector32 = cvm2::vcpu<isa::rv32i, isa::zicsr, isa::v>::regs_t;
    using vm_plain = cvm2::test_vm<isa::rv64i, isa::zicsr>;
    using vm_vector = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::v>;
    using vm_vector32 = cvm2::test_vm<isa::rv32i, isa::zicsr, isa::v>;

    static_assert(cvm2::detail::reg::vector_vlen_bits == 128);
    static_assert(cvm2::detail::reg::vector_elen_bits == 64);
    static_assert(cvm2::detail::reg::vector_vlen_bytes == 16);
    static_assert(!cvm2::detail::reg::has_vreg<regs_plain>::value);
    static_assert(cvm2::detail::reg::has_vreg<regs_vector>::value);
    static_assert(cvm2::detail::reg::has_vreg<regs_vector32>::value);
    static_assert(sizeof(regs_vector) >= sizeof(regs_plain) + 32 * 16);

    constexpr std::uint64_t code = 0x1000;

    constexpr std::uint32_t csrrw(std::uint8_t rd, std::uint16_t csr, std::uint8_t rs1) {
        return enc::I::encode(0x73, rd, 1, rs1, csr);
    }
    constexpr std::uint32_t csrrs(std::uint8_t rd, std::uint16_t csr) {
        return enc::I::encode(0x73, rd, 2, 0, csr);
    }

    template <class VM>
    void execute(VM& m, std::uint32_t inst) {
        m.mem().template store<std::uint32_t>(code, inst);
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        check(!m.step(), "vector CSR instruction should execute without a trap");
    }

} // namespace

CVMT_CASE(state_and_gating) {
    vm_plain plain{0x4000};
    vm_vector vector{0x4000};

    check(sizeof(plain.regs()) == sizeof(regs_plain), "plain register bank has no vector state");
    check(sizeof(vector.regs()) >= sizeof(plain.regs()) + 32 * 16,
          "V adds exactly the 32 fixed 128-bit registers, subject to ABI padding");
    check(vector.regs().v.reg[0][0] == 0 && vector.regs().v.reg[31][1] == 0,
          "vector registers reset to zero");
    check(vector.regs().v.csr.vstart == 0 && vector.regs().v.csr.vl == 0,
          "V enables vector CSR state alongside its register group");
    check(!cvm2::detail::reg::has_vreg<regs_plain>::value,
          "without V, the bank has no vector registers or vector CSR state");

    vm_vector32 rv32{0x4000};
    rv32.regs().v.csr.vstart = 0x1'0000'0005ull;
    std::uint64_t value = 0;
    rv32.mem().template store<std::uint32_t>(code,
        csrrs(6, cvm2::detail::reg::csr_vstart));
    rv32.regs().pc = static_cast<decltype(rv32.regs().pc)>(code);
    check(!rv32.step(), "RV32 can read vector CSRs through Zicsr");
    check(rv32.regs().x.ld(6) == 5,
          "RV32 vector CSR reads expose only XLEN bits");
    rv32.regs().x.st(7, 0xFFFF'FFFEu);
    execute(rv32, csrrw(0, cvm2::detail::reg::csr_vstart, 7));
    check(rv32.regs().v.csr.vstart == 0xFFFF'FFFEu,
          "RV32 vector CSR writes store only XLEN bits");
    check(cvm2::detail::reg::vector_csr_read(rv32.regs().v.csr,
                                             cvm2::detail::reg::csr_vlenb, value) && value == 16,
          "RV32 reports the fixed vector register byte length");
    rv32.regs().x.st(1, 7);
    execute(rv32, csrrw(0, cvm2::detail::reg::csr_vstart, 1));
    execute(rv32, csrrs(6, cvm2::detail::reg::csr_vstart));
    check(rv32.regs().x.ld(6) == 7, "RV32 CSR instructions expose XLEN-wide vstart");
}

CVMT_CASE(csr_access_and_aliases) {
    vm_vector m{0x4000};

    // vstart is XLEN-wide, while vxsat and vxrm are WARL bit fields.
    m.regs().x.st(1, 0x1234);
    execute(m, csrrw(0, cvm2::detail::reg::csr_vstart, 1));
    std::uint64_t value = 0;
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vstart, value) && value == 0x1234,
          "CSRRW stores the XLEN-wide vstart value");

    m.regs().x.st(2, 0xFF);
    execute(m, csrrw(0, cvm2::detail::reg::csr_vxsat, 2));
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vxsat, value) && value == 1,
          "vxsat masks writes to one bit");

    m.regs().x.st(3, 0xFE);
    execute(m, csrrw(0, cvm2::detail::reg::csr_vxrm, 3));
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vxrm, value) && value == 2,
          "vxrm masks writes to two bits");
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vcsr, value) && value == 5,
          "vcsr aliases vxrm and vxsat");

    m.regs().x.st(4, 2);
    execute(m, csrrw(0, cvm2::detail::reg::csr_vcsr, 4));
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vxsat, value) && value == 0,
          "writing vcsr updates vxsat");
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vxrm, value) && value == 1,
          "writing vcsr updates vxrm");
}

CVMT_CASE(vector_status_vill_traps_preserve_vstart_then_completion_clears_it) {
    vm_vector m{0x4000};
    constexpr std::uint32_t vadd_vv = (1u << 25) | (2u << 20) | (1u << 15) | (1u << 7) | 0x57u;

    m.mem().template store<std::uint32_t>(code, vadd_vv);
    m.regs().v.csr.vtype = 0; // legal e8,m1
    m.regs().v.csr.vl = 0;
    m.regs().v.csr.vstart = 3;
    m.regs().x.st(1, 0);
    execute(m, csrrw(0, cvm2::detail::reg::csr_addr::mstatus, 1)); // VS=Off
    m.mem().template store<std::uint32_t>(code, vadd_vv);

    m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
    auto trap = m.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "valid vector instruction traps when VS is Off");
    check(m.regs().v.csr.vtype == 0 && m.regs().v.csr.vstart == 3,
          "VS-Off trap preserves valid vtype and vstart");

    m.regs().v.csr.vtype = std::uint64_t{1} << 63; // vill
    m.regs().x.st(2, cvm2::detail::reg::status_bits::vs);
    execute(m, csrrw(0, cvm2::detail::reg::csr_addr::mstatus, 2)); // VS=Dirty
    m.mem().template store<std::uint32_t>(code, vadd_vv);
    m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
    trap = m.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vector instruction traps with VS enabled while vill is set");
    check(m.regs().v.csr.vstart == 3,
          "vill trap preserves a nonzero vstart");

    m.regs().v.csr.vtype = 0; // legal e8,m1
    m.regs().v.csr.vl = 0;
    m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
    check(!m.step(), "legal zero-length vector instruction completes");
    check(m.regs().v.csr.vstart == 0,
          "completed zero-length vector instruction clears vstart");
}

CVMT_CASE(mask_compare_writeback_preserves_prestart_and_agnostic_tail) {
    vm_vector m{0x4000};
    // vmseq.vv v3, v1, v2, v0.t (vtype=e8,m1,ta=0,ma=1).
    constexpr std::uint32_t vmseq_vv = (0x18u << 26) | (0u << 12) |
        (2u << 20) | (1u << 15) | (3u << 7) | 0x57u;

    m.regs().v.csr.vtype = 1u << 7;
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0][0] = std::uint64_t{1} << 2; // i=1 masked, i=2 active
    m.regs().v.reg[1][0] = std::uint64_t{5} << 16;
    m.regs().v.reg[2][0] = std::uint64_t{5} << 16; // i=2 compares equal
    constexpr std::uint64_t old_destination = 0xA5A5'5A5A'D3C7'0000ull;
    m.regs().v.reg[3][0] = old_destination;

    m.mem().template store<std::uint32_t>(code, vmseq_vv);
    m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
    check(!m.step(), "masked vmseq.vv completes from nonzero vstart");

    check(m.regs().v.reg[3][0] == ((old_destination & ~std::uint64_t{0xFFFF}) | 0xFFFEu),
          "mask writeback preserves prestart and out-of-VLMAX bits, applies vma, and makes mask tails agnostic even with vta=0");
    check(m.regs().v.csr.vstart == 0,
          "completed mask comparison clears vstart");
}

CVMT_CASE(read_only_csrs_and_absence) {
    vm_vector m{0x4000};
    std::uint64_t value = 0;

    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vlenb, value) && value == 16,
          "vlenb reports VLEN/8");
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vl, value) && value == 0,
          "vl starts at zero");
    check(cvm2::detail::reg::vector_csr_read(m.regs().v.csr,
                                             cvm2::detail::reg::csr_vtype, value) && value == 0,
          "vtype starts at zero");
    check(!cvm2::detail::reg::vector_csr_write(m.regs().v.csr,
                                               cvm2::detail::reg::csr_vlenb, 32),
          "vlenb is read-only");
    check(!cvm2::detail::reg::vector_csr_write(m.regs().v.csr,
                                               cvm2::detail::reg::csr_vl, 1), "vl is read-only");
    check(!cvm2::detail::reg::vector_csr_write(m.regs().v.csr,
                                               cvm2::detail::reg::csr_vtype, 1), "vtype is read-only");

    vm_plain plain{0x4000};
    check(!cvm2::detail::reg::has_vreg<regs_plain>::value,
          "vector CSR storage is absent when V is disabled");

    // Exercise the actual CSR instruction path as well as the CSR file methods.
    execute(m, csrrs(5, cvm2::detail::reg::csr_vlenb));
    check(m.regs().x.ld(5) == 16, "CSRRs reads vlenb through the normal Zicsr path");
    m.regs().x.st(1, 1);
    m.mem().template store<std::uint32_t>(code, csrrw(0, cvm2::detail::reg::csr_vl, 1));
    m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
    const auto readonly_trap = m.step();
    check(readonly_trap && std::holds_alternative<cvm2::illegal_instruction>(*readonly_trap),
          "Zicsr rejects writes to read-only vl");
    plain.mem().template store<std::uint32_t>(code, csrrs(5, cvm2::detail::reg::csr_vstart));
    plain.regs().pc = static_cast<decltype(plain.regs().pc)>(code);
    const auto trap = plain.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "absent vector CSR traps as an illegal instruction");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
