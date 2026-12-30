// RV64I integer register/immediate ALU and word-operation semantics.

#include <cstdint>
#include <cstdio>
#include <format>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint64_t base = 0x1000;

    constexpr std::uint32_t r(std::uint8_t opcode, std::uint8_t funct3,
                              std::uint8_t funct7, std::uint8_t rs2 = 7) {
        return enc::R::encode(opcode, 5, funct3, 6, rs2, funct7);
    }

    constexpr std::uint32_t i(std::uint8_t opcode, std::uint8_t funct3, std::int32_t imm) {
        return enc::I::encode(opcode, 5, funct3, 6, imm);
    }

    template <class... Ext>
    std::uint64_t run(std::uint32_t inst, std::uint64_t a, std::uint64_t b = 0) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.regs().x.st(6, a);
        machine.regs().x.st(7, b);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap, std::format("RV64I ALU 合法编码不应陷入，编码={:#010x}", inst));
        check(machine.pc() == base + 4, "RV64I ALU 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }

    template <class... Ext>
    bool illegal(std::uint32_t inst) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        return trap && std::holds_alternative<cvm2::illegal_instruction>(*trap);
    }
}

CVMT_CASE(rv64i_alu_register) {
    using rv64i = isa::rv64i;
    check(run<rv64i>(r(0x33, 0, 0x00), 9, 4) == 13, "ADD");
    check(run<rv64i>(r(0x33, 0, 0x20), 4, 9) == UINT64_MAX - 4, "SUB 回绕");
    check(run<rv64i>(r(0x33, 1, 0x00), 3, 4) == 48, "SLL");
    check(run<rv64i>(r(0x33, 2, 0x00), UINT64_MAX, 1) == 1, "SLT 有符号比较");
    check(run<rv64i>(r(0x33, 3, 0x00), UINT64_MAX, 1) == 0, "SLTU 无符号比较");
    check(run<rv64i>(r(0x33, 4, 0x00), 0xAA55, 0x0FF0) == 0xA5A5, "XOR");
    check(run<rv64i>(r(0x33, 5, 0x00), 0x8000'0000'0000'0000ull, 63) == 1, "SRL 高位移位");
    check(run<rv64i>(r(0x33, 5, 0x20), 0x8000'0000'0000'0000ull, 63) == UINT64_MAX, "SRA");
    check(run<rv64i>(r(0x33, 6, 0x00), 0xA500, 0x0F0F) == 0xAF0F, "OR");
    check(run<rv64i>(r(0x33, 7, 0x00), 0xA5F0, 0x0FF3) == 0x05F0, "AND");
    check(run<rv64i>(r(0x33, 1, 0x00), 1, 64) == 1, "SLL 屏蔽寄存器移位量高位");
    check(run<rv64i>(r(0x33, 5, 0x20), 0x8000'0000'0000'0000ull, 127) == UINT64_MAX,
          "SRA 移位量按 6 位截取");
}

CVMT_CASE(rv64i_alu_immediate) {
    using rv64i = isa::rv64i;
    check(run<rv64i>(i(0x13, 0, -1), 0) == UINT64_MAX, "ADDI 符号扩展立即数");
    check(run<rv64i>(i(0x13, 2, -1), UINT64_MAX) == 0, "SLTI 有符号比较");
    check(run<rv64i>(i(0x13, 3, -1), 1) == 1, "SLTIU 将符号扩展立即数视为无符号");
    check(run<rv64i>(i(0x13, 4, 0x5A5), 0xFFFF) == (0xFFFFull ^ 0x5A5ull), "XORI");
    check(run<rv64i>(i(0x13, 6, 0x135), 0x800) == 0x935, "ORI");
    check(run<rv64i>(i(0x13, 7, 0x5A5), UINT64_MAX) == 0x5A5, "ANDI");
    check(run<rv64i>(i(0x13, 1, 63), 1) == 0x8000'0000'0000'0000ull, "SLLI shamt=63");
    check(run<rv64i>(i(0x13, 5, 63), 0x8000'0000'0000'0000ull) == 1, "SRLI shamt=63");
    check(run<rv64i>(i(0x13, 5, (0x20 << 5) | 63), 0x8000'0000'0000'0000ull) == UINT64_MAX,
          "SRAI shamt=63");
}

CVMT_CASE(rv64i_alu_word) {
    using rv64i = isa::rv64i;
    check(run<rv64i>(i(0x1B, 0, 1), 0x1234'5678'7FFF'FFFFull) == 0xFFFF'FFFF'8000'0000ull,
          "ADDIW 截断并符号扩展负的 word 结果");
    check(run<rv64i>(r(0x3B, 0, 0x00), 0x1234'5678'7FFF'FFFFull, 1) == 0xFFFF'FFFF'8000'0000ull,
          "ADDW 截断并符号扩展");
    check(run<rv64i>(r(0x3B, 0, 0x20), 0x0000'0000'8000'0000ull, 1) == 0x7FFF'FFFFull,
          "SUBW 截断并符号扩展负的 word 结果");
    check(run<rv64i>(i(0x1B, 1, 31), 1) == 0xFFFF'FFFF'8000'0000ull, "SLLIW shamt=31");
    check(run<rv64i>(i(0x1B, 5, 31), 0xFFFF'FFFF'8000'0000ull) == 1, "SRLIW shamt=31");
    check(run<rv64i>(i(0x1B, 5, (0x20 << 5) | 31), 0x8000'0000ull) == UINT64_MAX, "SRAIW");
    check(run<rv64i>(r(0x3B, 1, 0x00), 1, 31) == 0xFFFF'FFFF'8000'0000ull, "SLLW shamt=31");
    check(run<rv64i>(r(0x3B, 5, 0x00), 0xFFFF'FFFF'8000'0000ull, 31) == 1, "SRLW");
    check(run<rv64i>(r(0x3B, 5, 0x20), 0x8000'0000ull, 31) == UINT64_MAX, "SRAW");
    check(run<rv64i>(r(0x3B, 1, 0x00), 1, 32) == 1, "SLLW ignores rs2[5]");
    check(run<rv64i>(r(0x3B, 5, 0x20), 0x8000'0000ull, 63) == UINT64_MAX, "SRAW masks to 5-bit shift");
}

CVMT_CASE(rv64i_alu_reserved_encodings) {
    using rv64i = isa::rv64i;
    check(illegal<rv64i>(r(0x33, 0, 0x01)), "M 扩展编码在 RV64I 下保留");
    check(illegal<rv64i>(r(0x33, 1, 0x20)), "SLL 保留 funct7 必须非法");
    check(illegal<rv64i>(i(0x13, 1, (1 << 6) | 3)), "SLLI 保留 funct6 必须非法");
    check(illegal<rv64i>(i(0x13, 5, (0x08 << 6) | 3)), "SRLI 保留 funct6 必须非法");
    check(illegal<rv64i>(i(0x13, 5, (0x22 << 5) | 3)), "SRAI 保留 funct6 必须非法");
    check(illegal<rv64i>(i(0x1B, 1, 32)), "SLLIW shamt[5] 保留编码必须非法");
    check(illegal<rv64i>(i(0x1B, 5, (0x01 << 5) | 3)), "SRLIW 保留 funct7 必须非法");
    check(illegal<rv64i>(i(0x1B, 5, (0x21 << 5) | 3)), "SRAIW 保留 funct7 必须非法");
    check(illegal<rv64i>(r(0x3B, 1, 0x20)), "SLLW 保留 funct7 必须非法");
    check(illegal<rv64i>(r(0x3B, 5, 0x01)), "SRLW 保留 funct7 必须非法");
    check(illegal<rv64i>(r(0x3B, 5, 0x21)), "SRAW 保留 funct7 必须非法");
    check(illegal<rv64i>(r(0x3B, 1, 0x01)), "RV64I 不支持 MULW 编码");
}

CVMT_CASE(rv64i_control_flow_branches) {
    using rv64i = isa::rv64i;
    const auto branch = [](std::uint8_t funct3, std::uint64_t lhs, std::uint64_t rhs,
                           std::int32_t offset, bool taken) {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, lhs);
        machine.regs().x.st(7, rhs);
        const auto inst = enc::B::encode(0x63, funct3, 6, 7, offset);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap, std::format("branch funct3={} should execute", funct3));
        check(machine.pc() == base + (taken ? offset : 4),
              std::format("branch funct3={} selects the expected signed PC offset", funct3));
    };

    branch(0, 5, 5, 12, true);                           // BEQ taken
    branch(0, 5, 6, -4, false);                          // BEQ not taken
    branch(1, 5, 6, -8, true);                           // BNE backward
    branch(1, 5, 5, 8, false);                           // BNE not taken
    branch(4, UINT64_MAX, 1, 8, true);                   // BLT signed
    branch(5, UINT64_MAX, 1, -4, false);                 // BGE signed
    branch(5, 1, UINT64_MAX, -8, true);                  // BGE signed backward
    branch(6, UINT64_MAX, 1, 12, false);                 // BLTU unsigned
    branch(7, UINT64_MAX, 1, 8, true);                   // BGEU unsigned
    branch(7, 1, UINT64_MAX, -4, false);                 // BGEU unsigned backward
    check(illegal<rv64i>(enc::B::encode(0x63, 2, 6, 7, 8)), "branch funct3=2 is reserved");
    check(illegal<rv64i>(enc::B::encode(0x63, 3, 6, 7, 8)), "branch funct3=3 is reserved");
}

CVMT_CASE(rv64i_control_flow_jumps) {
    using rv64i = isa::rv64i;
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        const auto inst = enc::J::encode(0x6F, 5, 20);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 20 && machine.regs().x.ld(5) == base + 4,
              "JAL takes positive offset and writes sequential link address");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        const auto inst = enc::J::encode(0x6F, 0, -12);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base - 12 && machine.regs().x.ld(0) == 0,
              "JAL supports backward offset and discards link to x0");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, base + 0x21);
        const auto inst = enc::I::encode(0x67, 5, 0, 6, 0);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 0x20 && machine.regs().x.ld(5) == base + 4,
              "JALR clears target bit 0 and writes sequential link address");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, base + 0x40);
        const auto inst = enc::I::encode(0x67, 0, 0, 6, 0);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 0x40 && machine.regs().x.ld(0) == 0,
              "JALR with rd=x0 jumps without writing a link");
    }
    for (std::uint8_t funct3 = 1; funct3 < 8; ++funct3)
        check(illegal<rv64i>(enc::I::encode(0x67, 5, funct3, 6, 0)),
              std::format("JALR funct3={} is reserved", funct3));
}

CVMT_CASE(rv64i_memory_load_store) {
    using rv64i = isa::rv64i;
    cvm2::test_vm<rv64i> machine{0x4000};
    constexpr std::uint64_t data = 0x3000;
    machine.regs().pc = base;
    machine.regs().x.st(6, data);
    machine.mem().template store<std::uint64_t>(data, 0x80FF'7F01'FE02'03AAull);

    const auto load = [&](std::uint8_t funct3) {
        const auto inst = enc::I::encode(0x03, 5, funct3, 6, 0);
        machine.mem().template store<std::uint32_t>(machine.pc(), inst);
        const auto trap = machine.step();
        check(!trap, std::format("load funct3={} executes", funct3));
        return machine.regs().x.ld(5);
    };
    check(load(0) == 0xFFFF'FFFF'FFFF'FFAAull, "LB sign extends byte");
    check(load(4) == 0xAA, "LBU zero extends byte");
    check(load(1) == 0x03AA, "LH sign extends positive halfword");
    check(load(5) == 0x03AA, "LHU zero extends halfword");
    check(load(2) == 0xFFFF'FFFF'FE02'03AAull, "LW sign extends word");
    check(load(6) == 0x0000'0000'FE02'03AAull, "LWU zero extends word");
    check(load(3) == 0x80FF'7F01'FE02'03AAull, "LD reads full doubleword");
    check(illegal<rv64i>(enc::I::encode(0x03, 5, 7, 6, 0)), "load funct3=7 is reserved");

    machine.regs().pc = base + 0x100;
    machine.regs().x.st(7, 0x1122'3344'5566'7788ull);
    const auto store = [&](std::uint8_t funct3, std::int32_t offset) {
        const auto inst = enc::S::encode(0x23, funct3, 6, 7, offset);
        machine.mem().template store<std::uint32_t>(machine.pc(), inst);
        const auto trap = machine.step();
        check(!trap, std::format("store funct3={} executes", funct3));
    };
    store(0, 1);
    check(machine.mem().template load<std::uint8_t>(data + 1).value == 0x88, "SB stores low byte");
    store(1, 2);
    check(machine.mem().template load<std::uint16_t>(data + 2).value == 0x7788, "SH stores low halfword");
    store(2, 4);
    check(machine.mem().template load<std::uint32_t>(data + 4).value == 0x5566'7788,
          "SW stores low word");
    store(3, 8);
    check(machine.mem().template load<std::uint64_t>(data + 8).value == 0x1122'3344'5566'7788ull,
          "SD stores full doubleword");
    for (std::uint8_t funct3 = 4; funct3 < 8; ++funct3)
        check(illegal<rv64i>(enc::S::encode(0x23, funct3, 6, 7, 0)),
              std::format("store funct3={} is reserved", funct3));
}

CVMT_CASE(rv64i_xlen_specific_memory_and_word_encodings) {
    using rv32i = isa::rv32i;
    using rv64i = isa::rv64i;

    check(illegal<rv32i>(enc::I::encode(0x03, 5, 3, 6, 0)), "RV32 rejects LD");
    check(illegal<rv32i>(enc::I::encode(0x03, 5, 6, 6, 0)), "RV32 rejects LWU");
    check(illegal<rv32i>(enc::S::encode(0x23, 3, 6, 7, 0)), "RV32 rejects SD");
    check(illegal<rv32i>(enc::I::encode(0x1B, 5, 0, 6, 1)), "RV32 rejects ADDIW opcode");
    check(illegal<rv32i>(enc::R::encode(0x3B, 5, 0, 6, 7, 0)), "RV32 rejects ADDW opcode");
    check(illegal<rv32i>(enc::R::encode(0x3B, 5, 5, 6, 7, 0x20)), "RV32 rejects SRAW opcode");

    check(illegal<rv64i>(enc::I::encode(0x03, 5, 7, 6, 0)), "RV64 rejects load funct3=7");
    for (std::uint8_t funct3 = 4; funct3 < 8; ++funct3)
        check(illegal<rv64i>(enc::S::encode(0x23, funct3, 6, 7, 0)),
              std::format("RV64 rejects store funct3={}", funct3));
}

CVMT_CASE(rv64i_control_transfer_misaligned_target) {
    using rv64i = isa::rv64i;
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, 0);
        machine.regs().x.st(7, 1);
        const auto inst = enc::B::encode(0x63, 0, 6, 7, 2); // Not taken: target is ignored.
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 4,
              "not-taken branch does not fault on its misaligned encoded target");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, 9);
        machine.regs().x.st(7, 9);
        const auto inst = enc::B::encode(0x63, 0, 6, 7, 2); // BEQ target is halfword-only aligned.
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(trap && std::holds_alternative<cvm2::misaligned_fetch>(*trap) &&
                  std::get<cvm2::misaligned_fetch>(*trap).addr == base + 2 && machine.pc() == base,
              "taken branch reports target and traps before changing PC with IALIGN=32");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(5, 0xAABB'CCDD);
        const auto inst = enc::J::encode(0x6F, 5, 2);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(trap && std::holds_alternative<cvm2::misaligned_fetch>(*trap) &&
                  std::get<cvm2::misaligned_fetch>(*trap).addr == base + 2 &&
                  machine.pc() == base && machine.regs().x.ld(5) == 0xAABB'CCDD,
              "JAL reports target and traps without updating PC or link register");
    }
    {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(5, 0xAABB'CCDD);
        machine.regs().x.st(6, base + 0x22);
        const auto inst = enc::I::encode(0x67, 5, 0, 6, 0);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(trap && std::holds_alternative<cvm2::misaligned_fetch>(*trap) &&
                  std::get<cvm2::misaligned_fetch>(*trap).addr == base + 0x22 &&
                  machine.pc() == base && machine.regs().x.ld(5) == 0xAABB'CCDD,
              "JALR reports target and traps without updating PC or link register");
    }
    {
        cvm2::test_vm<rv64i, isa::c> machine{0x4000};
        machine.regs().pc = base;
        machine.regs().x.st(6, base + 0x22);
        const auto inst = enc::I::encode(0x67, 0, 0, 6, 0);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 0x22,
              "JALR accepts halfword-aligned target when C sets IALIGN=16");
    }
}

CVMT_CASE(rv64i_misaligned_control_transfer_delivers_target_mtval) {
    using rv64i = isa::rv64i;
    cvm2::test_vm<rv64i, isa::zicsr, isa::mode_u> machine{0x4000};
    constexpr std::uint64_t code = 0x1000;
    constexpr std::uint64_t trap_code = 0x3000;
    const auto beq = enc::B::encode(0x63, 0, 6, 7, 2);
    machine.mem().template store<std::uint32_t>(code, beq);
    machine.regs().x.st(6, 1);
    machine.regs().x.st(7, 1);
    machine.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, trap_code);
    machine.regs().pc = code;

    const auto trap = machine.step();
    check(!trap, std::format("misaligned branch is internally delivered (trap returned={})", bool(trap)));
    check(machine.regs().csr.level() == cvm2::mode_m && machine.pc() == trap_code,
          std::format("M vector state level={} pc={:#x}", static_cast<unsigned>(machine.regs().csr.level()),
                      static_cast<std::uint64_t>(machine.pc())));
    std::uint64_t mepc = 0, mtval = 0, mcause = ~std::uint64_t{0};
    machine.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    machine.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    machine.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    check(mepc == code, "M trap mepc points to the branch instruction");
    check(mtval == code + 2, std::format("M trap mtval reports target: got {:#x}", mtval));
    check(mcause == 0, "misaligned branch target reports cause 0");

    cvm2::test_vm<rv64i, isa::zicsr, isa::mode_u> fetch_machine{0x4000};
    fetch_machine.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, trap_code);
    fetch_machine.regs().pc = code + 2;
    const auto fetch_trap = fetch_machine.step();
    fetch_machine.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    fetch_machine.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    fetch_machine.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    check(!fetch_trap && fetch_machine.pc() == trap_code && mepc == code + 2 &&
              mtval == code + 2 && mcause == 0,
          "unaligned instruction fetch still reports its own PC as mtval");
}

CVMT_CASE(rv64i_memory_access_faults_preserve_architectural_state) {
    using rv64i = isa::rv64i;
    cvm2::test_vm<rv64i> machine{0x4000};
    machine.regs().pc = base;
    machine.regs().x.st(5, 0xCAFE'BABE'DEAD'1234ull);
    machine.regs().x.st(6, 0x4000); // First byte beyond the allocated RAM.
    auto load_inst = enc::I::encode(0x03, 5, 3, 6, 0); // LD x5, 0(x6)
    machine.mem().template store<std::uint32_t>(base, load_inst);
    auto trap = machine.step();
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "out-of-range LD returns a memory access fault");
    if (trap && std::holds_alternative<cvm2::memory_fault>(*trap)) {
        const auto& fault = std::get<cvm2::memory_fault>(*trap);
        check(fault.addr == 0x4000 && fault.len == 8 &&
                  fault.kind == cvm2::memory_fault::access::load,
              "LD fault reports exact address, width, and access kind");
    }
    check(machine.pc() == base && machine.regs().x.ld(5) == 0xCAFE'BABE'DEAD'1234ull,
          "faulting LD leaves PC and destination register unchanged");

    machine.regs().pc = base + 4;
    machine.regs().x.st(7, 0x1122'3344'5566'7788ull);
    const auto store_inst = enc::S::encode(0x23, 3, 6, 7, 0); // SD x7, 0(x6)
    machine.mem().template store<std::uint32_t>(base + 4, store_inst);
    trap = machine.step();
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "out-of-range SD returns a memory access fault");
    if (trap && std::holds_alternative<cvm2::memory_fault>(*trap)) {
        const auto& fault = std::get<cvm2::memory_fault>(*trap);
        check(fault.addr == 0x4000 && fault.len == 8 &&
                  fault.kind == cvm2::memory_fault::access::store,
              "SD fault reports exact address, width, and access kind");
    }
    check(machine.pc() == base + 4,
          "faulting SD leaves PC on the faulting instruction");
}

CVMT_CASE(rv64i_fence_reserved_configurations) {
    using rv64i = isa::rv64i;
    for (const std::uint32_t inst : {0x0330'000Fu, // FENCE RW,RW
                                     0x8330'000Fu, // FENCE.TSO
                                     0x1330'000Fu, // Reserved fm is treated as fm=0
                                     0x0000'808Fu  // Reserved rd/rs1 fields are ignored
                                     }) {
        cvm2::test_vm<rv64i> machine{0x4000};
        machine.regs().pc = base;
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        check(!trap && machine.pc() == base + 4,
              std::format("FENCE configuration {:#010x} executes and retires", inst));
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}

