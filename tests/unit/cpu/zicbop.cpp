// Zicbop encodings and direct-dispatch no-effect hint behavior.

#include <array>
#include <cstdint>
#include <cstdio>
#include <variant>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/exec/modules/zicbop.hpp"

namespace {
    namespace zicbop = cvm2::detail::exec::zicbop;
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint64_t start_pc = 0x12345678;

    struct test_regs {
        std::uint64_t pc = start_pc;
        std::array<std::uint64_t, 32> x{};
    };
    struct test_mem {
        unsigned calls = 0;
    };
    struct test_io {
        unsigned calls = 0;
    };

    constexpr std::uint32_t encode(std::uint32_t kind, std::uint32_t rs1 = 0,
                                   std::uint32_t offset_hi = 0) {
        return ((offset_hi & 0x7Fu) << 25) | ((kind & 0x1Fu) << 20) |
               ((rs1 & 0x1Fu) << 15) | (6u << 12) | 0x13u;
    }

    cvm2::trap_ptr run(test_regs& regs, test_mem& mem, test_io& io, std::uint32_t raw) {
        return zicbop::dispatcher::exec<test_regs, test_mem, test_io>(regs, mem, io, raw);
    }
} // namespace

CVMT_CASE(zicbop_official_encodings) {
    // imm[24:20] encodes I=00000, R=00001, W=00011.
    constexpr std::array<std::uint32_t, 3> expected{
        0x00006013u, // PREFETCH.I
        0x00106013u, // PREFETCH.R
        0x00306013u, // PREFETCH.W
    };
    constexpr std::array<std::uint32_t, 3> actual{
        zicbop::encode(zicbop::kind::instruction),
        zicbop::encode(zicbop::kind::read),
        zicbop::encode(zicbop::kind::write),
    };
    check(actual == expected, "PREFETCH.I/R/W use the standard exact encodings");
    for (const auto raw : expected)
        check(zicbop::is_encoding(raw), "all three standard prefetch encodings are recognized");

    check(zicbop::is_encoding(encode(0, 17, 0x25)),
          "PREFETCH.I permits rs1 and upper immediate offset fields");
    check(zicbop::is_encoding(encode(1, 3, 0x7f)),
          "PREFETCH.R permits rs1 and upper immediate offset fields");
    check(zicbop::is_encoding(encode(3, 31, 0x40)),
          "PREFETCH.W permits rs1 and upper immediate offset fields");
}

CVMT_CASE(zicbop_hints_advance_without_effects) {
    constexpr std::array<std::uint32_t, 6> encodings{
        0x00006013u, 0x00106013u, 0x00306013u,
        encode(0, 5, 0x7F), encode(1, 5, 0x7F), encode(3, 5, 0x7F),
    };
    for (const auto raw : encodings) {
        test_regs regs{};
        regs.x[5] = 0xfeedfacecafebeefull;
        const auto original_x = regs.x;
        test_mem mem{};
        test_io io{};

        const auto trap = run(regs, mem, io, raw);
        check(!trap, "valid prefetch hint does not trap");
        check(regs.pc == start_pc + 4, "prefetch hint advances PC by four");
        check(regs.x == original_x, "prefetch hint leaves integer registers unchanged");
        check(mem.calls == 0 && io.calls == 0, "prefetch hint performs no memory or I/O operation");
    }
}

CVMT_CASE(zicbop_rejects_non_prefetch_encodings) {
    constexpr std::array<std::uint32_t, 8> malformed{
        0x00006093u, // rd/imm[4:0] != 0
        0x00005013u, // funct3 != ORI
        0x00006017u, // opcode != OP-IMM
        0x00206013u, // reserved PREFETCH kind 00010
        0x00406013u, // unsupported PREFETCH kind 00100
        0x00106093u, // PREFETCH.R with imm[4:0] != 0
        0x00307013u, // PREFETCH.W with funct3 != 110
        0x00006033u, // opcode != OP-IMM
    };
    for (const auto raw : malformed) {
        test_regs regs{};
        test_mem mem{};
        test_io io{};
        const auto trap = run(regs, mem, io, raw);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "noncanonical encoding is not claimed as a prefetch hint");
        check(regs.pc == start_pc, "invalid encoding does not advance PC");
        check(mem.calls == 0 && io.calls == 0, "invalid encoding has no memory or I/O effect");
    }
}


CVMT_CASE(zicbop_isa_gating) {
    using plain = cvm2::vcpu<isa::rv64i>;
    using with_ext = cvm2::vcpu<isa::rv64i, isa::zicbop>;
    check(sizeof(typename plain::regs_t) == sizeof(typename with_ext::regs_t),
          "Zicbop does not add register state");
    check(sizeof(plain::inst_map) == sizeof(with_ext::inst_map),
          "Zicbop does not add dispatch table storage");
    check(!plain::inst_map.has_zicbop && with_ext::inst_map.has_zicbop,
          "Zicbop routing is compile-time gated");

}

CVMT_CASE(zicbop_vm_dispatch) {
    constexpr std::uint64_t pc = 0x1000;
    cvm2::test_vm<isa::rv64i, isa::zicbop> machine{0x4000};
    machine.regs().pc = pc;
    machine.mem().template store<std::uint32_t>(pc, 0x00106013u); // PREFETCH.R
    const auto trap = machine.step();
    check(!trap, "enabled Zicbop encoding executes through normal vm dispatch");
    check(machine.pc() == pc + 4, "vm dispatch advances PC");

    cvm2::test_vm<isa::rv64i, isa::zicbop> invalid_address_machine{0x4000};
    invalid_address_machine.regs().pc = pc;
    invalid_address_machine.regs().x.st(5, UINT64_MAX);
    invalid_address_machine.mem().template store<std::uint32_t>(
        pc, zicbop::encode(zicbop::kind::read, 5, 0x7F));
    const auto invalid_address_trap = invalid_address_machine.step();
    check(!invalid_address_trap,
          "PREFETCH.R to an inaccessible address does not raise a synchronous exception");
    check(invalid_address_machine.pc() == pc + 4,
          "inaccessible-address prefetch still advances PC");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
