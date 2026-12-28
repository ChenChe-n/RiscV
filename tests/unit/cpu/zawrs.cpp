// Zawrs: encoding validation, immediate-completion semantics, and reservation preservation.

#include <cstdint>
#include <cstdio>
#include <variant>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"
#include "cvm2/cpu/exec/modules/zawrs.hpp"
#include "cvm2/memory/reservation.hpp"

namespace {
    namespace zawrs = cvm2::detail::exec::zawrs;
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint64_t start_pc = 0x1000;

    struct test_regs {
        std::uint64_t pc = 0;
    };
    struct test_mem {
        cvm2::detail::memory::reservation state;
    };
    struct test_io {};

    template <class... Ext>
    cvm2::trap_ptr run_vm(cvm2::test_vm<Ext...>& m, std::uint32_t raw) {
        using cpu_t = typename cvm2::test_vm<Ext...>::cpu_t;
        return cvm2::detail::exec::execute(cpu_t::inst_map, m.regs(), m.mem(), m.io(), raw);
    }

    cvm2::trap_ptr run(test_regs& regs, test_mem& mem, std::uint32_t raw) {
        test_io io;
        return zawrs::dispatcher::exec<test_regs, test_mem, test_io>(regs, mem, io, raw);
    }
} // namespace

CVMT_CASE(zawrs_encodings_and_semantics) {
    test_regs regs{};
    test_mem mem{};

    for (const auto raw : {zawrs::wrs_nto_encoding, zawrs::wrs_sto_encoding}) {
        regs.pc = start_pc;
        mem.state.arm(0x2348);
        const auto reserved_block = mem.state.block();

        const auto trap = run(regs, mem, raw);
        check(!trap, "valid WRS encoding completes without trapping");
        check(regs.pc == start_pc + 4, "WRS advances PC by four bytes");
        check(mem.state.valid(), "WRS preserves an active reservation");
        check(mem.state.block() == reserved_block, "WRS preserves the reserved block");
    }
}

CVMT_CASE(zawrs_keeps_reservation_consumable_by_sc) {
    test_regs regs{};
    test_mem mem{};

    for (const auto raw : {zawrs::wrs_nto_encoding, zawrs::wrs_sto_encoding}) {
        regs.pc = start_pc;
        mem.state.arm(0x2348);

        const auto trap = run(regs, mem, raw);
        check(!trap, "WRS completes while an LR reservation is active");
        check(regs.pc == start_pc + 4, "WRS advances PC before the matching SC");
        check(mem.state.commit(0x2348), "same-block SC still succeeds after WRS");
        check(!mem.state.valid(), "successful SC consumes the preserved reservation");
    }
}

CVMT_CASE(zawrs_rejects_reserved_fields) {
    test_regs regs{};
    test_mem mem{};
    constexpr std::uint32_t malformed[] = {
        0x00D000F3u, // rd != x0
        0x00D08073u, // rs1 != x0
        0x00D01073u, // funct3 != 0
        0x00C00073u, // invalid immediate (neither NTO nor STO)
        0x01D000F3u, // STO with rd != x0
    };

    for (const auto raw : malformed) {
        regs.pc = start_pc;
        mem.state.arm(0x2348);
        const auto trap = run(regs, mem, raw);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
              "noncanonical WRS fields trap as illegal instruction");
        check(regs.pc == start_pc, "illegal WRS does not advance PC");
        check(mem.state.valid(), "illegal WRS does not change reservation state");
    }
}


CVMT_CASE(zawrs_dispatch_gating) {
    using base = cvm2::vcpu<isa::rv64i>;
    using with_zawrs = cvm2::vcpu<isa::rv64i, isa::zawrs>;
    static_assert(sizeof(typename base::regs_t) == sizeof(typename with_zawrs::regs_t));
    check(sizeof(base::inst_map) == sizeof(with_zawrs::inst_map),
          "Zawrs adds no table or register state");

    cvm2::test_vm<isa::rv64i> without{0x4000};
    cvm2::test_vm<isa::rv64i, isa::zawrs> enabled{0x4000};
    check(static_cast<bool>(run_vm(without, zawrs::wrs_nto_encoding)),
          "WRS.NTO is illegal when Zawrs is disabled");
    check(!run_vm(enabled, zawrs::wrs_nto_encoding),
          "WRS.NTO is dispatched when Zawrs is enabled");
    enabled.regs().pc = 0;
    check(!run_vm(enabled, zawrs::wrs_sto_encoding),
          "WRS.STO is dispatched when Zawrs is enabled");
}
int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
