#include <cstdint>
#include <variant>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using machine = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::m, cvm2::isa::c, cvm2::isa::zicntr>;

    constexpr std::uint32_t branch(unsigned f3, unsigned rs1, unsigned rs2, unsigned imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 12) & 1u) << 31) | (((v >> 5) & 0x3fu) << 25) |
               (rs2 << 20) | (rs1 << 15) | (f3 << 12) |
               (((v >> 1) & 0xfu) << 8) | (((v >> 11) & 1u) << 7) | 0x63u;
    }
    constexpr std::uint32_t jal(unsigned rd, unsigned imm) {
        const auto v = static_cast<std::uint32_t>(imm);
        return (((v >> 20) & 1u) << 31) | (((v >> 1) & 0x3ffu) << 21) |
               (((v >> 11) & 1u) << 20) | (((v >> 12) & 0xffu) << 12) |
               (rd << 7) | 0x6fu;
    }
    constexpr std::uint32_t jalr(unsigned f3, unsigned rd, unsigned rs1, unsigned imm) {
        return ((imm & 0xfffu) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | 0x67u;
    }

    bool expected_supported(std::uint32_t raw) {
        const auto q = raw & 3u;
        const auto maj = raw & 0x7fu;
        const auto f3 = (raw >> 12) & 7u;
        const auto cf3 = (raw >> 13) & 7u;
        if (q == 3u && maj == 0x63u)
            return f3 == 0u || f3 == 1u || (f3 >= 4u && f3 <= 7u);
        if (q == 3u)
            return maj == 0x6fu || (maj == 0x67u && f3 == 0u);
        return (q == 1u && (cf3 == 5u || cf3 == 6u || cf3 == 7u)) ||
               (q == 2u && cf3 == 4u);
    }

    void compare_control(std::uint32_t raw) {
        machine fast(0x10000), ref(0x10000);
        fast.regs().pc = ref.regs().pc = 0x1000;
        fast.regs().x.x[1] = ref.regs().x.x[1] = 0x1020;
        fast.regs().x.x[2] = ref.regs().x.x[2] = 0x1020;
        for (unsigned i = 3; i < 32; ++i)
            fast.regs().x.x[i] = ref.regs().x.x[i] = (i * 37u) ^ 0x155u;
        if ((raw & 3u) == 3u) {
            check(!fast.mem().store(0x1000, raw), "store 32-bit differential instruction");
            check(!ref.mem().store(0x1000, raw), "store reference 32-bit instruction");
        } else {
            const auto half = static_cast<std::uint16_t>(raw);
            check(!fast.mem().store(0x1000, half), "store compressed differential instruction");
            check(!ref.mem().store(0x1000, half), "store reference compressed instruction");
        }

        bool handled = true;
        const auto fast_trap = fast.jit_exec_control_fast(raw, handled);
        check(handled == expected_supported(raw), "fast fallback handled set matches contract");
        if (!handled) {
            check(fast.pc() == 0x1000, "unsupported encoding leaves PC untouched");
            check(fast.regs().ctr.cycle == 0 && fast.regs().ctr.instret == 0,
                  "unsupported encoding leaves counters untouched");
            check(fast.regs().x.x[1] == 0x1020 && fast.regs().x.x[2] == 0x1020,
                  "unsupported encoding leaves source registers untouched");
            for (unsigned i = 3; i < 32; ++i)
                check(fast.regs().x.x[i] == ((i * 37u) ^ 0x155u),
                      "unsupported encoding leaves destination registers untouched");
            return;
        }

        const auto ref_trap = ref.step();
        check(bool(fast_trap) == bool(ref_trap), "control trap result matches interpreter");
        if (fast_trap && ref_trap) {
            check(fast_trap->index() == ref_trap->index(), "control trap kind matches interpreter");
            if (const auto* illegal = std::get_if<cvm2::illegal_instruction>(fast_trap.get())) {
                const auto& b = std::get<cvm2::illegal_instruction>(*ref_trap);
                check(illegal->inst == b.inst, "illegal instruction payload matches interpreter");
            } else if (const auto* ecall = std::get_if<cvm2::environment_call>(fast_trap.get())) {
                const auto& b = std::get<cvm2::environment_call>(*ref_trap);
                check(ecall->kind == b.kind && ecall->inst == b.inst && ecall->len == b.len,
                      "environment call payload matches interpreter");
            } else if (const auto* misaligned = std::get_if<cvm2::misaligned_fetch>(fast_trap.get())) {
                check(misaligned->addr == std::get<cvm2::misaligned_fetch>(*ref_trap).addr,
                      "misaligned target matches interpreter");
            }
        }
        check(fast.pc() == ref.pc(), "control PC matches interpreter");
        for (unsigned i = 0; i < 32; ++i)
            check(fast.regs().x.x[i] == ref.regs().x.x[i], "control registers match interpreter");
        check(fast.regs().ctr.cycle == ref.regs().ctr.cycle, "control cycle matches interpreter");
        check(fast.regs().ctr.instret == ref.regs().ctr.instret,
              "control instret matches interpreter");
    }
}

CVMT_CASE(jit_control_fast_matches_interpreter) {
    for (unsigned i = 0; i < 1024; ++i) {
        const unsigned imm = (i * 2u) & 0x1ffeu;
        for (unsigned f3 = 0; f3 < 8; ++f3)
            compare_control(branch(f3, i & 31u, (i >> 3) & 31u, imm));
        compare_control(jal(i & 31u, imm));
        for (unsigned f3 = 0; f3 < 8; ++f3)
            compare_control(jalr(f3, i & 31u, (i >> 3) & 31u, i * 17u));

        const auto payload = (i * 73u) & 0x1ffcu;
        for (unsigned f3 = 0; f3 < 8; ++f3) {
            compare_control((f3 << 13) | payload | 1u); // quadrant 1, including RV32-only C.JAL
            compare_control((f3 << 13) | payload | 2u); // quadrant 2, including C.MV/C.ADD/EBREAK
        }
    }

    for (unsigned rs1 = 1; rs1 < 32; ++rs1) {
        compare_control((4u << 13) | (rs1 << 7) | 2u);          // C.JR
        compare_control((4u << 13) | (1u << 12) | (rs1 << 7) | 2u); // C.JALR
        for (unsigned rs2 = 1; rs2 < 32; ++rs2) {
            compare_control((4u << 13) | (rs1 << 7) | (rs2 << 2) | 2u); // C.MV
            compare_control((4u << 13) | (1u << 12) | (rs1 << 7) |
                            (rs2 << 2) | 2u); // C.ADD
        }
    }
    compare_control((4u << 13) | (1u << 12) | 2u); // C.EBREAK

    using rv32_machine = cvm2::vm<cvm2::isa::rv32i, cvm2::isa::c>;
    rv32_machine rv32(0x1000);
    rv32.regs().pc = 0x200;
    bool handled = true;
    check(!rv32.jit_exec_control_fast((1u << 13) | 1u, handled),
          "RV32-only C.JAL is not executed by the RV64 control fast path");
    check(!handled && rv32.pc() == 0x200, "RV32 C.JAL leaves fast-path state untouched");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
