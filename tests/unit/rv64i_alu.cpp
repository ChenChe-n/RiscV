// RV64I integer register/immediate ALU and word-operation semantics.

#include <cstdint>
#include <cstdio>
#include <format>
#include <variant>

#include "cvm/cvm.hpp"
#include "../framework/framework.hpp"

namespace {
    namespace enc = cvm::detail::decode;
    namespace isa = cvm::isa;
    using cvmtest::check;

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
        cvm::vm<Ext...> machine{0x4000};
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
        cvm::vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(base);
        machine.mem().template store<std::uint32_t>(base, inst);
        const auto trap = machine.step();
        return trap && std::holds_alternative<cvm::illegal_instruction>(*trap);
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

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}

