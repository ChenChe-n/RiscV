// Multiplication high-half regression cases for RV32/RV64 M-extension helpers.

#include <cstdint>

#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/exec/modules/m.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;

    using regs32 = cvm2::vcpu<cvm2::isa::rv32i>::regs_t;
    using regs64 = cvm2::vcpu<cvm2::isa::rv64i>::regs_t;
}

CVMT_CASE(rv32_high_multiply) {
    check(cvm2::detail::exec::m::mul_hi_ss<regs32>(0xFFFF'FFFFu, 2u) == 0xFFFF'FFFFu,
          "RV32 MULH sign-correction for negative operand");
    check(cvm2::detail::exec::m::mul_hi_su<regs32>(0x8000'0000u, 0xFFFF'FFFFu) == 0x8000'0000u,
          "RV32 MULHSU sign-correction for minimum signed operand");
    check(cvm2::detail::exec::m::mul_hi_uu<regs32>(0xFFFF'FFFFu, 0xFFFF'FFFFu) == 0xFFFF'FFFEu,
          "RV32 MULHU high half");
}

CVMT_CASE(rv64_high_multiply) {
    check(cvm2::detail::exec::m::mul_hi_ss<regs64>(0xFFFF'FFFF'FFFF'FFFFull, 2ull) ==
              0xFFFF'FFFF'FFFF'FFFFull,
          "RV64 MULH sign-correction for negative operand");
    check(cvm2::detail::exec::m::mul_hi_ss<regs64>(0x8000'0000'0000'0000ull,
                                                   0x8000'0000'0000'0000ull) ==
              0x4000'0000'0000'0000ull,
          "RV64 MULH minimum times minimum");
    check(cvm2::detail::exec::m::mul_hi_su<regs64>(0x8000'0000'0000'0000ull,
                                                   0xFFFF'FFFF'FFFF'FFFFull) ==
              0x8000'0000'0000'0000ull,
          "RV64 MULHSU minimum signed times maximum unsigned");
    check(cvm2::detail::exec::m::mul_hi_uu<regs64>(0xFFFF'FFFF'FFFF'FFFFull,
                                                   0xFFFF'FFFF'FFFF'FFFFull) ==
              0xFFFF'FFFF'FFFF'FFFEull,
          "RV64 MULHU high half");
}


namespace {
    constexpr std::uint64_t m_code = 0x1000;

    constexpr std::uint32_t encode_r(std::uint8_t opcode, std::uint8_t funct3,
                                     std::uint8_t funct7 = 0x01) {
        return cvm2::detail::decode::R::encode(opcode, 5, funct3, 6, 7, funct7);
    }

    template <class... Ext>
    std::uint64_t run_m(std::uint32_t instruction, std::uint64_t a, std::uint64_t b) {
        cvm2::test_vm<Ext...> machine{0x4000};
        machine.regs().pc = static_cast<decltype(machine.regs().pc)>(m_code);
        machine.regs().x.st(6, a);
        machine.regs().x.st(7, b);
        machine.mem().template store<std::uint32_t>(m_code, instruction);
        const auto trap = machine.step();
        check(!trap, "合法 M 指令不应陷入");
        check(machine.pc() == m_code + 4, "M 指令应前进 4 字节");
        return machine.regs().x.ld(5);
    }
}

CVMT_CASE(rv64m_instruction_semantics) {
    using rv64m = cvm2::isa::rv64i;
    using m = cvm2::isa::m;
    using plain = cvm2::vcpu<rv64m>;

    const auto mul = encode_r(0x33, 0);
    check(cvm2::detail::exec::lookup(plain::inst_map, mul) == nullptr,
          "未启用 M 时 MUL 不应注册");
    check(run_m<rv64m, m>(mul, 0xFFFF'FFFF'FFFF'FFFFull, 3) == 0xFFFF'FFFF'FFFF'FFFDull,
          "MUL 应返回低 XLEN 位");

    check(run_m<rv64m, m>(encode_r(0x33, 1), 0xFFFF'FFFF'FFFF'FFFEull, 3) ==
              0xFFFF'FFFF'FFFF'FFFFull,
          "MULH 应返回有符号乘积高半部");
    check(run_m<rv64m, m>(encode_r(0x33, 2), 0xFFFF'FFFF'FFFF'FFFEull,
                          0xFFFF'FFFF'FFFF'FFFFull) == 0xFFFF'FFFF'FFFF'FFFEull,
          "MULHSU 应按 rs1 有符号、rs2 无符号计算高半部");
    check(run_m<rv64m, m>(encode_r(0x33, 3), 0xFFFF'FFFF'FFFF'FFFFull,
                          0xFFFF'FFFF'FFFF'FFFFull) == 0xFFFF'FFFF'FFFF'FFFEull,
          "MULHU 应返回无符号乘积高半部");

    check(run_m<rv64m, m>(encode_r(0x33, 4), static_cast<std::uint64_t>(-7ll), 3) ==
              static_cast<std::uint64_t>(-2ll), "DIV 应向零舍入");
    check(run_m<rv64m, m>(encode_r(0x33, 5), 17, 5) == 3, "DIVU 应执行无符号除法");
    check(run_m<rv64m, m>(encode_r(0x33, 6), static_cast<std::uint64_t>(-7ll), 3) ==
              static_cast<std::uint64_t>(-1ll), "REM 应保留被除数符号");
    check(run_m<rv64m, m>(encode_r(0x33, 7), 17, 5) == 2, "REMU 应执行无符号余数");
    check(run_m<rv64m, m>(encode_r(0x33, 4), 0x8000'0000'0000'0000ull,
                          0xFFFF'FFFF'FFFF'FFFFull) == 0x8000'0000'0000'0000ull,
          "DIV 的 MIN/-1 溢出结果应为 MIN");
    check(run_m<rv64m, m>(encode_r(0x33, 5), 0x1234, 0) == 0xFFFF'FFFF'FFFF'FFFFull,
          "DIVU 除零应返回全 1");
    check(run_m<rv64m, m>(encode_r(0x33, 6), 0x1234, 0) == 0x1234,
          "REM 除零应返回被除数");
    check(run_m<rv64m, m>(encode_r(0x33, 7), 0x1234, 0) == 0x1234,
          "REMU 除零应返回被除数");

    check(run_m<rv64m, m>(encode_r(0x3B, 0), 0xFFFF'FFFF'8000'0000ull, 3) ==
              0xFFFF'FFFF'8000'0000ull,
          "MULW 应截取低 32 位并符号扩展");
    check(run_m<rv64m, m>(encode_r(0x3B, 4), 0xFFFF'FFFF'FFFFFFF9ull, 3) ==
              0xFFFF'FFFF'FFFFFFFEull,
          "DIVW 应按有符号 32 位计算并符号扩展");
    check(run_m<rv64m, m>(encode_r(0x3B, 5), 0xFFFF'FFFF'FFFF'FFFFull, 2) ==
              0x0000'0000'7FFF'FFFFull,
          "DIVUW 应将低 32 位视为无符号数并符号扩展结果");
    check(run_m<rv64m, m>(encode_r(0x3B, 6), 0xFFFF'FFFF'FFFFFFF9ull, 3) ==
              0xFFFF'FFFF'FFFF'FFFFull,
          "REMW 应按有符号 32 位计算并符号扩展");
    check(run_m<rv64m, m>(encode_r(0x3B, 7), 0xFFFF'FFFF'FFFF'FFFFull, 2) == 1,
          "REMUW 应将低 32 位视为无符号数");
    check(run_m<rv64m, m>(encode_r(0x3B, 4), 0x0000'0000'8000'0000ull, 0xFFFF'FFFFull) ==
              0xFFFF'FFFF'8000'0000ull,
          "DIVW 的 MIN/-1 溢出结果应符号扩展 MIN");
    check(run_m<rv64m, m>(encode_r(0x3B, 5), 0x1234, 0) == 0xFFFF'FFFF'FFFF'FFFFull,
          "DIVUW 除零应返回符号扩展的全 1 word");
    check(run_m<rv64m, m>(encode_r(0x3B, 6), 0x0000'0000'8000'0000ull, 0xFFFF'FFFFull) == 0,
          "REMW 的 MIN/-1 溢出余数应为 0");
    check(run_m<rv64m, m>(encode_r(0x3B, 6), 0x1234, 0) == 0x1234,
          "REMW 除零应返回符号扩展的低 32 位被除数");
    check(run_m<rv64m, m>(encode_r(0x3B, 7), 0x1234, 0) == 0x1234,
          "REMUW 除零应返回符号扩展的低 32 位被除数");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
