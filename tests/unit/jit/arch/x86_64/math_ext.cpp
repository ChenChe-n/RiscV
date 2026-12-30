// x86-64 host differential test for plan 3C M/Zbb pure-helper calls.
//
// A program of helper instructions mixed with base ALU must match the
// interpreter register for register, and must retire all of its instructions
// in a single JIT entry: pure helpers continue the block instead of ending it.
// Extension gating is checked separately: without isa::m / isa::zbb in Ext...
// the same raw words must stay interpreter-only and trap identically.

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <string>
#include <variant>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/arch/x86-64/emitter.hpp"
#include "cvm2/jit/arch/x86-64/translate/math_ext.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::isa::m;
    using cvm2::isa::rv64i;
    using cvm2::isa::zbb;
    using cvm2::jit::x86_64::emitter;
    using cvm2::jit::frontend::riscv::decode_for;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::frontend::riscv::is_math_helper;

    constexpr std::uint64_t mem_size = 0x10000;
    constexpr std::uint64_t start = 0x4000;

    constexpr std::uint32_t r(std::uint32_t f7, std::uint32_t rs2, std::uint32_t rs1,
                              std::uint32_t f3, std::uint32_t rd, std::uint32_t opc) {
        return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }
    constexpr std::uint32_t i(std::uint32_t imm, std::uint32_t rs1, std::uint32_t f3,
                              std::uint32_t rd, std::uint32_t opc) {
        return ((imm & 0xfffu) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }

    /// Build the raw word for one helper. `imm` is the RORI shift amount and is
    /// ignored by every other helper.
    constexpr std::uint32_t helper_word(guest_op op, std::uint32_t rd, std::uint32_t rs1,
                                        std::uint32_t rs2 = 0, std::uint32_t imm = 0) {
        switch (op) {
        case guest_op::mul:    return r(0x01, rs2, rs1, 0, rd, 0x33);
        case guest_op::mulh:   return r(0x01, rs2, rs1, 1, rd, 0x33);
        case guest_op::mulhsu: return r(0x01, rs2, rs1, 2, rd, 0x33);
        case guest_op::mulhu:  return r(0x01, rs2, rs1, 3, rd, 0x33);
        case guest_op::div:    return r(0x01, rs2, rs1, 4, rd, 0x33);
        case guest_op::divu:   return r(0x01, rs2, rs1, 5, rd, 0x33);
        case guest_op::rem:    return r(0x01, rs2, rs1, 6, rd, 0x33);
        case guest_op::remu:   return r(0x01, rs2, rs1, 7, rd, 0x33);
        case guest_op::mulw:   return r(0x01, rs2, rs1, 0, rd, 0x3B);
        case guest_op::divw:   return r(0x01, rs2, rs1, 4, rd, 0x3B);
        case guest_op::divuw:  return r(0x01, rs2, rs1, 5, rd, 0x3B);
        case guest_op::remw:   return r(0x01, rs2, rs1, 6, rd, 0x3B);
        case guest_op::remuw:  return r(0x01, rs2, rs1, 7, rd, 0x3B);
        case guest_op::andn:   return r(0x20, rs2, rs1, 7, rd, 0x33);
        case guest_op::orn:    return r(0x20, rs2, rs1, 6, rd, 0x33);
        case guest_op::xnor:   return r(0x20, rs2, rs1, 4, rd, 0x33);
        case guest_op::min_s:  return r(0x05, rs2, rs1, 4, rd, 0x33);
        case guest_op::min_u:  return r(0x05, rs2, rs1, 5, rd, 0x33);
        case guest_op::max_s:  return r(0x05, rs2, rs1, 6, rd, 0x33);
        case guest_op::max_u:  return r(0x05, rs2, rs1, 7, rd, 0x33);
        case guest_op::rol:    return r(0x30, rs2, rs1, 1, rd, 0x33);
        case guest_op::ror:    return r(0x30, rs2, rs1, 5, rd, 0x33);
        case guest_op::rori:   return i(0x600u | (imm & 63u), rs1, 5, rd, 0x13);
        case guest_op::clz:    return i(0x600u, rs1, 1, rd, 0x13);
        case guest_op::ctz:    return i(0x601u, rs1, 1, rd, 0x13);
        case guest_op::cpop:   return i(0x602u, rs1, 1, rd, 0x13);
        case guest_op::sext_b: return i(0x604u, rs1, 1, rd, 0x13);
        case guest_op::sext_h: return i(0x605u, rs1, 1, rd, 0x13);
        case guest_op::zext_h: return r(0x04, 0, rs1, 4, rd, 0x3B);
        case guest_op::rev8:   return i(0x6B8u, rs1, 5, rd, 0x13);
        case guest_op::orc_b:  return i(0x287u, rs1, 5, rd, 0x13);
        default:               return 0;
        }
    }

    constexpr std::uint32_t alu_rr(std::uint32_t f7, std::uint32_t rs2, std::uint32_t rs1,
                                   std::uint32_t f3, std::uint32_t rd, std::uint32_t opc) {
        return r(f7, rs2, rs1, f3, rd, opc);
    }
    constexpr std::uint32_t alu_add(std::uint32_t rd, std::uint32_t rs1, std::uint32_t rs2) {
        return alu_rr(0, rs2, rs1, 0, rd, 0x33);
    }
    constexpr std::uint32_t alu_xor(std::uint32_t rd, std::uint32_t rs1, std::uint32_t rs2) {
        return alu_rr(0, rs2, rs1, 4, rd, 0x33);
    }
    constexpr std::uint32_t alu_addi(std::uint32_t rd, std::uint32_t rs1, std::uint32_t imm12) {
        return i(imm12, rs1, 0, rd, 0x13);
    }

    std::uint32_t random_alu(std::mt19937_64& rng) {
        const unsigned rs1 = static_cast<unsigned>(rng() % 11);
        const unsigned rs2 = static_cast<unsigned>(rng() % 11);
        unsigned rd = 11 + static_cast<unsigned>(rng() % 21);
        if (rng() % 9 == 0)
            rd = 0;
        switch (static_cast<unsigned>(rng() % 8)) {
        case 0: return alu_rr(0, rs2, rs1, 0, rd, 0x33);
        case 1: return alu_rr(0x20, rs2, rs1, 0, rd, 0x33);
        case 2: return alu_rr(0, rs2, rs1, 7, rd, 0x33);
        case 3: return alu_rr(0, rs2, rs1, 6, rd, 0x33);
        case 4: return alu_rr(0, rs2, rs1, 4, rd, 0x33);
        case 5: return i(static_cast<std::uint32_t>(rng() & 0xfffu), rs1, 0, rd, 0x13);
        case 6: return i(static_cast<std::uint32_t>(rng() & 63u), rs1, 1, rd, 0x13);
        default: return alu_rr(0, rs2, rs1, 0, rd, 0x3B);
        }
    }

    /// Run one program against interpreter and JIT. Registers 1..31 are set to
    /// `init` on entry; the program must not rely on anything else. Each warm-up
    /// call grows the JIT block by one instruction, so the per-step register
    /// comparison localises a mismatch to the instruction that caused it.
    template <class... Ext>
    void run_program(const std::vector<std::uint32_t>& words,
                     const std::array<std::uint64_t, 32>& init) {
        using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, Ext...>;
        using vm_t = cvm2::vm<Ext...>;
        const std::size_t n = words.size();
        check(n != 0, "test program is not empty");
        vm_t ref(mem_size);
        jit_t jit(mem_size);
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint64_t addr = start + k * 4;
            check(!ref.mem().store(addr, words[k]), "store word in reference memory");
            check(!jit.mem().store(addr, words[k]), "store word in JIT memory");
        }
        const auto restore = [&](auto& machine) {
            machine.regs().pc = start;
            for (unsigned reg = 1; reg < 32; ++reg)
                machine.regs().x.st(static_cast<std::uint8_t>(reg), init[reg]);
        };
        restore(ref);
        restore(jit);

        for (std::size_t k = 0; k < n; ++k) {
            check(!ref.step(), "interpreter warm-up step");
            check(!jit.step(), "JIT warm-up step");
            for (unsigned reg = 0; reg < 32; ++reg)
                check(ref.regs().x.x[reg] == jit.regs().x.x[reg],
                      "warm-up step " + std::to_string(k) + " matches interpreter in x" +
                          std::to_string(reg));
            check(ref.regs().pc == jit.regs().pc, "warm-up step leaves both pcs equal");
        }
        check(jit.blocks_created() == 1, "the helper program is a single JIT block");
        check(jit.instructions_translated() == n, "every program instruction was translated");
        check(jit.jit_fallbacks() == 0, "helper program needs no interpreter fallback");

        // Restore the inputs and execute the completed block in one entry.
        restore(ref);
        restore(jit);
        check(!jit.jit_step(), "one JIT entry runs the whole helper block");
        check(jit.last_steps() == n, "all helper block instructions retire in one JIT entry");
        check(jit.last_total_steps() == n, "block entry reports every JIT retirement");
        check(jit.jit_fallbacks() == 0, "completed helper block does not fall back");
        for (std::size_t k = 0; k < n; ++k)
            check(!ref.step(), "interpreter reference step");
        for (unsigned reg = 0; reg < 32; ++reg)
            check(ref.regs().x.x[reg] == jit.regs().x.x[reg],
                  "single-entry helper block matches interpreter in x" + std::to_string(reg));
        check(ref.regs().pc == jit.regs().pc, "single-entry helper block ends at interpreter pc");
    }

    constexpr std::array<guest_op, 13> m_helpers = {
        guest_op::mul, guest_op::mulh, guest_op::mulhsu, guest_op::mulhu,
        guest_op::div, guest_op::divu, guest_op::rem, guest_op::remu,
        guest_op::mulw, guest_op::divw, guest_op::divuw, guest_op::remw, guest_op::remuw,
    };
    constexpr std::array<guest_op, 18> zbb_helpers = {
        guest_op::andn, guest_op::orn, guest_op::xnor,
        guest_op::min_s, guest_op::min_u, guest_op::max_s, guest_op::max_u,
        guest_op::rol, guest_op::ror, guest_op::rori,
        guest_op::clz, guest_op::ctz, guest_op::cpop,
        guest_op::sext_b, guest_op::sext_h, guest_op::zext_h,
        guest_op::rev8, guest_op::orc_b,
    };

    /// All thirteen M helpers with fixed operands (and a base ALU instruction
    /// between calls so the block cannot accidentally split at a helper).
    void run_m_matrix(std::uint64_t a, std::uint64_t b) {
        std::array<std::uint64_t, 32> init{};
        init[1] = a;
        init[2] = b;
        std::vector<std::uint32_t> program;
        for (std::size_t k = 0; k < m_helpers.size(); ++k) {
            program.push_back(helper_word(m_helpers[k], static_cast<std::uint32_t>(11 + k), 1, 2));
            if (k % 3 == 2)
                program.push_back(alu_add(31, 1, 2));
        }
        run_program<rv64i, m, zbb>(program, init);
    }

    void run_rotate_matrix(std::uint64_t shift) {
        std::array<std::uint64_t, 32> init{};
        init[1] = 0x0123456789ABCDEFULL;
        init[2] = 0x8000000000000001ULL;
        init[3] = 0;
        init[4] = 0xFFFFFFFFFFFFFFFFULL;
        init[5] = shift;
        std::vector<std::uint32_t> program;
        for (std::uint32_t a = 1; a <= 4; ++a) {
            program.push_back(helper_word(guest_op::rol, 10 + a, a, 5));
            program.push_back(alu_add(31, 1, 2));
            program.push_back(helper_word(guest_op::ror, 15 + a, a, 5));
        }
        const auto shamt = static_cast<std::uint32_t>(shift & 63u);
        program.push_back(helper_word(guest_op::rori, 20, 1, 0, shamt));
        program.push_back(helper_word(guest_op::rori, 21, 2, 0, shamt));
        run_program<rv64i, m, zbb>(program, init);
    }

    void run_rori_sweep(std::uint64_t value) {
        std::array<std::uint64_t, 32> init{};
        init[1] = value;
        init[2] = ~value;
        std::vector<std::uint32_t> program;
        for (std::uint32_t shamt = 0; shamt < 64; ++shamt) {
            const std::uint32_t rd = 11 + (shamt % 21);
            const std::uint32_t rs1 = 1 + (shamt % 2);
            program.push_back(helper_word(guest_op::rori, rd, rs1, 0, shamt));
            if (shamt % 8 == 7)
                program.push_back(alu_xor(31, 1, 2));
        }
        run_program<rv64i, m, zbb>(program, init);
    }

    void run_unary_group(const std::array<std::uint64_t, 4>& values) {
        constexpr std::array<guest_op, 8> unary_ops = {
            guest_op::clz, guest_op::ctz, guest_op::cpop, guest_op::sext_b,
            guest_op::sext_h, guest_op::zext_h, guest_op::rev8, guest_op::orc_b,
        };
        std::array<std::uint64_t, 32> init{};
        for (std::uint32_t k = 0; k < 4; ++k)
            init[1 + k] = values[k];
        std::vector<std::uint32_t> program;
        for (std::uint32_t k = 0; k < 4; ++k) {
            for (std::size_t u = 0; u < unary_ops.size(); ++u) {
                const std::uint32_t rd = 11 + (k * 8 + static_cast<std::uint32_t>(u)) % 21;
                program.push_back(helper_word(unary_ops[u], rd, 1 + k, 0));
                if (u == 3)
                    program.push_back(alu_add(31, 1, 2));
            }
        }
        run_program<rv64i, m, zbb>(program, init);
    }

    void run_zbb_pair_matrix(std::uint64_t a, std::uint64_t b) {
        constexpr std::array<guest_op, 7> pair_ops = {
            guest_op::andn, guest_op::orn, guest_op::xnor,
            guest_op::min_s, guest_op::min_u, guest_op::max_s, guest_op::max_u,
        };
        std::array<std::uint64_t, 32> init{};
        init[1] = a;
        init[2] = b;
        std::vector<std::uint32_t> program;
        for (std::size_t k = 0; k < pair_ops.size(); ++k) {
            program.push_back(helper_word(pair_ops[k], static_cast<std::uint32_t>(11 + k), 1, 2));
            if (k % 3 == 2)
                program.push_back(alu_add(31, 1, 2));
        }
        program.push_back(alu_rr(0, 2, 1, 2, 20, 0x33)); // slt
        program.push_back(alu_rr(0, 2, 1, 3, 21, 0x33)); // sltu
        run_program<rv64i, m, zbb>(program, init);
    }

    /// Both machines must trap identically for an instruction whose extension
    /// is not enabled, and the JIT must not have translated it.
    template <class... Ext>
    void check_illegal_trap_parity(std::uint32_t raw,
                                   const std::array<std::uint64_t, 32>& init) {
        using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, Ext...>;
        using vm_t = cvm2::vm<Ext...>;
        vm_t ref(mem_size);
        jit_t jit(mem_size);
        check(!ref.mem().store(start, raw), "store gated word in reference memory");
        check(!jit.mem().store(start, raw), "store gated word in JIT memory");
        for (unsigned reg = 1; reg < 32; ++reg) {
            ref.regs().x.st(static_cast<std::uint8_t>(reg), init[reg]);
            jit.regs().x.st(static_cast<std::uint8_t>(reg), init[reg]);
        }
        ref.regs().pc = start;
        jit.regs().pc = start;
        const auto ref_trap = ref.step();
        const auto jit_trap = jit.step();
        check(static_cast<bool>(ref_trap) && static_cast<bool>(jit_trap),
              "gated extension instruction traps in both machines");
        check(std::holds_alternative<cvm2::illegal_instruction>(*ref_trap) &&
                  std::holds_alternative<cvm2::illegal_instruction>(*jit_trap),
              "both machines report illegal_instruction");
        const auto& ref_illegal = std::get<cvm2::illegal_instruction>(*ref_trap);
        const auto& jit_illegal = std::get<cvm2::illegal_instruction>(*jit_trap);
        check(ref_illegal.inst == raw && jit_illegal.inst == raw,
              "both traps carry the gated instruction word");
        check(jit.instructions_translated() == 0 && jit.blocks_created() == 0,
              "gated instruction is neither translated nor placed in a block");
        check(jit.jit_fallbacks() == 1, "gated instruction uses the interpreter fallback");
        check(jit.last_steps() == 0 && jit.jit_entries() == 0,
              "gated instruction runs no JIT entry");
        for (unsigned reg = 0; reg < 32; ++reg)
            check(ref.regs().x.x[reg] == jit.regs().x.x[reg],
                  "gated trap leaves registers identical");
        check(ref.regs().pc == jit.regs().pc, "gated trap leaves pc identical");
    }

    /// Run translated `prefix` helpers, then a gated raw word. The built block
    /// must not grow, and the gated word must fall back and trap like the
    /// interpreter without disturbing the already-retired helper state.
    template <class... Ext>
    void run_prefix_then_gated(const std::vector<std::uint32_t>& prefix,
                               std::uint32_t gated,
                               const std::array<std::uint64_t, 32>& init) {
        using jit_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, Ext...>;
        using vm_t = cvm2::vm<Ext...>;
        const std::size_t n = prefix.size();
        vm_t ref(mem_size);
        jit_t jit(mem_size);
        for (std::size_t k = 0; k < n; ++k) {
            check(!ref.mem().store(start + k * 4, prefix[k]), "store prefix word in reference");
            check(!jit.mem().store(start + k * 4, prefix[k]), "store prefix word in JIT");
        }
        check(!ref.mem().store(start + n * 4, gated), "store gated tail in reference");
        check(!jit.mem().store(start + n * 4, gated), "store gated tail in JIT");
        for (unsigned reg = 1; reg < 32; ++reg) {
            ref.regs().x.st(static_cast<std::uint8_t>(reg), init[reg]);
            jit.regs().x.st(static_cast<std::uint8_t>(reg), init[reg]);
        }
        ref.regs().pc = start;
        jit.regs().pc = start;
        for (std::size_t k = 0; k < n; ++k) {
            check(!ref.step(), "prefix interpreter step");
            check(!jit.step(), "prefix JIT step");
            for (unsigned reg = 0; reg < 32; ++reg)
                check(ref.regs().x.x[reg] == jit.regs().x.x[reg],
                      "prefix helper matches interpreter register-by-register");
            check(ref.regs().pc == jit.regs().pc, "prefix step leaves both pcs equal");
        }
        check(jit.blocks_created() == 1 && jit.instructions_translated() == n,
              "prefix helpers form one translated block");
        check(jit.jit_fallbacks() == 0, "prefix helpers do not fall back");
        const auto ref_trap = ref.step();
        const auto jit_trap = jit.step();
        check(static_cast<bool>(ref_trap) && static_cast<bool>(jit_trap),
              "gated tail traps in both machines");
        check(std::holds_alternative<cvm2::illegal_instruction>(*ref_trap) &&
                  std::holds_alternative<cvm2::illegal_instruction>(*jit_trap),
              "gated tail reports illegal_instruction in both machines");
        check(std::get<cvm2::illegal_instruction>(*jit_trap).inst == gated,
              "gated tail trap carries its own word");
        check(jit.instructions_translated() == n && jit.blocks_created() == 1,
              "gated tail is not appended to the built block");
        check(jit.jit_fallbacks() == 1, "gated tail uses the interpreter fallback");
        check(jit.last_steps() == 0, "gated tail retires no JIT step");
        for (unsigned reg = 0; reg < 32; ++reg)
            check(ref.regs().x.x[reg] == jit.regs().x.x[reg],
                  "gated tail leaves registers identical");
        check(ref.regs().pc == jit.regs().pc, "gated tail leaves pc identical");
    }
} // namespace

CVMT_CASE(jit_x86_64_math_random_programs_match_interpreter) {
    constexpr std::array<guest_op, 31> helpers = {
        guest_op::mul, guest_op::mulh, guest_op::mulhsu, guest_op::mulhu,
        guest_op::div, guest_op::divu, guest_op::rem, guest_op::remu,
        guest_op::mulw, guest_op::divw, guest_op::divuw, guest_op::remw, guest_op::remuw,
        guest_op::andn, guest_op::orn, guest_op::xnor,
        guest_op::min_s, guest_op::min_u, guest_op::max_s, guest_op::max_u,
        guest_op::rol, guest_op::ror, guest_op::rori,
        guest_op::clz, guest_op::ctz, guest_op::cpop,
        guest_op::sext_b, guest_op::sext_h, guest_op::zext_h,
        guest_op::rev8, guest_op::orc_b,
    };
    constexpr std::uint64_t edges[] = {
        0, 1, 2, 0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0x7FFFFFFFFFFFFFFFULL,
        0x00000000FFFFFFFFULL, 0x0000000080000000ULL, 0x000000007FFFFFFFULL,
        0xFFFFFFFF00000000ULL, 0x0000000100000000ULL, 0x0123456789ABCDEFULL,
        0xFEDCBA9876543210ULL, 0x00FF00FF00FF00FFULL, 0x0100010001000100ULL,
        0x8080808080808080ULL, 0x0101010101010101ULL, 0x8000000000000001ULL,
        0xFFFF0000FFFF0000ULL, 0x0000FFFF0000FFFFULL, 31, 32, 63, 64,
        0x5555555555555555ULL, 0xAAAAAAAAAAAAAAAAULL,
    };
    constexpr std::size_t edge_count = sizeof(edges) / sizeof(edges[0]);
    bool seen[31]{};
    for (std::uint64_t seed = 1; seed <= 24; ++seed) {
        std::mt19937_64 rng(seed * 0x9E3779B97F4A7C15ULL + 0x1234567ULL);
        std::array<std::uint64_t, 32> init{};
        for (unsigned reg = 1; reg <= 10; ++reg) {
            const std::size_t idx =
                static_cast<std::size_t>((seed * 7 + reg * 3) % edge_count);
            init[reg] = edges[idx];
            if ((seed + reg) % 5 == 0)
                init[reg] = rng();
        }
        for (std::size_t half = 0; half < 2; ++half) {
            std::vector<std::uint32_t> program;
            const std::size_t begin = half == 0 ? 0 : 16;
            const std::size_t end = half == 0 ? 16 : helpers.size();
            for (std::size_t h = begin; h < end; ++h) {
                const guest_op op = helpers[h];
                seen[h] = true;
                const auto rs1 = static_cast<std::uint32_t>(rng() % 11);
                const auto rs2 = static_cast<std::uint32_t>(rng() % 11);
                std::uint32_t rd = 11 + static_cast<std::uint32_t>(rng() % 21);
                if (rng() % 11 == 0)
                    rd = 0;
                const auto imm = static_cast<std::uint32_t>(rng() % 64);
                const std::uint32_t word = helper_word(op, rd, rs1, rs2, imm);
                const auto d = decode_for<rv64i, m, zbb>(word);
                check(d.jit_able && d.op == op && is_math_helper(d.op),
                      "generated helper word decodes to the intended helper");
                program.push_back(word);
                // Interleave base ALU so helper calls must preserve the JIT
                // fixed registers and return into the same block.
                program.push_back(random_alu(rng));
                if (rng() % 2 == 0)
                    program.push_back(random_alu(rng));
            }
            run_program<rv64i, m, zbb>(program, init);
        }
    }
    for (bool covered : seen)
        check(covered, "all 31 M/Zbb helper ops were exercised by random programs");
}

CVMT_CASE(jit_x86_64_math_m_corner_cases_match_interpreter) {
    constexpr std::uint64_t values[] = {
        0, 1, 2, 0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL, 0x7FFFFFFFFFFFFFFFULL,
        0x0000000080000000ULL, 0x00000000FFFFFFFFULL, 0x000000007FFFFFFFULL,
        0x0000000100000000ULL,
    };
    // Every div/rem variant divides by zero as well as producing ordinary and
    // overflowing quotients/remainders.
    for (std::uint64_t a : values)
        run_m_matrix(a, 0);
    run_m_matrix(0x8000000000000000ULL, 0xFFFFFFFFFFFFFFFFULL); // 64-bit signed overflow
    run_m_matrix(0x0000000080000000ULL, 0x00000000FFFFFFFFULL); // 32-bit signed overflow
    run_m_matrix(0x0000000100000000ULL, 0x0000000100000000ULL); // both low words zero
    run_m_matrix(0xFFFFFFFFFFFFFFFFULL, 1);
    run_m_matrix(0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL);
    run_m_matrix(0, 0xFFFFFFFFFFFFFFFFULL);
}

CVMT_CASE(jit_x86_64_math_zbb_corner_cases_match_interpreter) {
    // Register rotates exercise every shift-count bit pattern including the
    // 0/31/32/63/64 masking boundaries; RORI uses the same counts immediately.
    for (std::uint64_t shift : {0ULL, 1ULL, 31ULL, 32ULL, 63ULL, 64ULL})
        run_rotate_matrix(shift);
    // Every RORI shamt 0..63 against several bit patterns.
    for (std::uint64_t value : {0x0123456789ABCDEFULL, 0x8000000000000000ULL, 0ULL,
                                0xFFFFFFFFFFFFFFFFULL})
        run_rori_sweep(value);

    // Unary helpers: zero/one/sign boundaries and byte patterns with zero and
    // nonzero bytes for REV8 / ORC.B.
    constexpr std::uint64_t unary_values[] = {
        0, 1, 0xFFFFFFFFFFFFFFFFULL, 0x7F, 0x80, 0x7FFF, 0x8000, 0xFFFF,
        0xFFFFFFFF80000000ULL, 0xFFFFFFFFFFFF8000ULL, 0x0102030405060708ULL,
        0x00FF00FF00FF00FFULL, 0x0100010001000100ULL, 0x8000000000000000ULL,
        0x7FFFFFFFFFFFFFFFULL, 0x00000000000000FFULL, 0xFF00000000000000ULL,
        0x8000000000000001ULL,
    };
    constexpr std::size_t unary_count = sizeof(unary_values) / sizeof(unary_values[0]);
    for (std::size_t base = 0; base < unary_count; base += 4) {
        std::array<std::uint64_t, 4> group{};
        for (std::size_t k = 0; k < 4 && base + k < unary_count; ++k)
            group[k] = unary_values[base + k];
        run_unary_group(group);
    }

    // Signed/unsigned min/max, logic-with-not and SLT/SLTU sign boundaries.
    constexpr std::uint64_t pairs[][2] = {
        {0x8000000000000000ULL, 0x7FFFFFFFFFFFFFFFULL},
        {0x8000000000000000ULL, 0},
        {0xFFFFFFFFFFFFFFFFULL, 0},
        {0xFFFFFFFFFFFFFFFFULL, 1},
        {0, 0x7FFFFFFFFFFFFFFFULL},
        {0x8000000000000000ULL, 0xFFFFFFFFFFFFFFFFULL},
        {0x0000000080000000ULL, 0x000000007FFFFFFFULL},
        {0xFFFFFFFF00000000ULL, 0x00000000FFFFFFFFULL},
        {0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL},
        {1, 0xFFFFFFFFFFFFFFFFULL},
    };
    for (const auto& pair : pairs)
        run_zbb_pair_matrix(pair[0], pair[1]);
}

CVMT_CASE(jit_x86_64_math_ext_variants_enable_only_their_extension) {
    // RV64I + M (no Zbb): all thirteen M helpers must translate and run.
    {
        std::array<std::uint64_t, 32> init{};
        init[1] = 0x8000000000000000ULL;
        init[2] = 0xFFFFFFFFFFFFFFFFULL;
        init[3] = 0x0123456789ABCDEFULL;
        init[4] = 7;
        std::vector<std::uint32_t> program;
        for (std::size_t k = 0; k < m_helpers.size(); ++k) {
            const std::uint32_t rs1 = 1 + static_cast<std::uint32_t>((k % 2) * 2);
            const std::uint32_t rs2 = 2 + static_cast<std::uint32_t>((k % 2) * 2);
            const std::uint32_t word =
                helper_word(m_helpers[k], static_cast<std::uint32_t>(11 + k), rs1, rs2);
            const auto d = decode_for<rv64i, m>(word);
            check(d.jit_able && d.op == m_helpers[k], "isa::m alone enables its helper");
            program.push_back(word);
            program.push_back(alu_add(30, 1, 3));
        }
        run_program<rv64i, m>(program, init);
    }
    // RV64I + Zbb (no M): all eighteen Zbb helpers must translate and run.
    {
        std::array<std::uint64_t, 32> init{};
        init[1] = 0x0123456789ABCDEFULL;
        init[2] = 31;
        init[3] = 0x8000000000000001ULL;
        init[4] = 0xFF00FF00FF00FF00ULL;
        std::vector<std::uint32_t> program;
        for (std::size_t k = 0; k < zbb_helpers.size(); ++k) {
            const std::uint32_t rs1 = 1 + static_cast<std::uint32_t>(k % 4);
            const std::uint32_t rs2 = (k % 2 == 0) ? 2 : 4;
            const std::uint32_t word =
                helper_word(zbb_helpers[k], static_cast<std::uint32_t>(11 + k), rs1, rs2, 13);
            const auto d = decode_for<rv64i, zbb>(word);
            check(d.jit_able && d.op == zbb_helpers[k], "isa::zbb alone enables its helper");
            program.push_back(word);
            program.push_back(alu_xor(30, 1, 3));
        }
        run_program<rv64i, zbb>(program, init);
    }
}

CVMT_CASE(jit_x86_64_math_ext_extension_gating_matches_interpreter) {
    std::array<std::uint64_t, 32> init{};
    init[1] = 0x123456789ABCDEF0ULL;
    init[2] = 0x00000000FFFFFFFFULL;
    init[3] = 0x8000000000000000ULL;
    init[4] = 31;
    const std::uint32_t mul_word = helper_word(guest_op::mul, 3, 1, 2);
    const std::uint32_t rev8_word = helper_word(guest_op::rev8, 3, 1);

    check(!decode_for<rv64i>(mul_word).jit_able && !is_math_helper(decode_for<rv64i>(mul_word).op),
          "mul is not JIT-able without isa::m");
    check(!decode_for<rv64i>(rev8_word).jit_able &&
              !is_math_helper(decode_for<rv64i>(rev8_word).op),
          "rev8 is not JIT-able without isa::zbb");
    check(decode_for<rv64i, m, zbb>(mul_word).jit_able &&
              decode_for<rv64i, m, zbb>(mul_word).op == guest_op::mul,
          "mul is JIT-able when isa::m is enabled");
    check(decode_for<rv64i, m, zbb>(rev8_word).jit_able &&
              decode_for<rv64i, m, zbb>(rev8_word).op == guest_op::rev8,
          "rev8 is JIT-able when isa::zbb is enabled");

    // RV64I without either extension: the interpreter traps and the JIT falls
    // back to it without translating anything.
    check_illegal_trap_parity<rv64i>(mul_word, init);
    check_illegal_trap_parity<rv64i>(rev8_word, init);

    // M-only: Zbb instruction still falls back and traps, even after a block of
    // translated M helpers was built.
    {
        std::vector<std::uint32_t> prefix;
        for (std::size_t k = 0; k < m_helpers.size(); ++k)
            prefix.push_back(helper_word(m_helpers[k], static_cast<std::uint32_t>(11 + k), 1, 2));
        check_illegal_trap_parity<rv64i, m>(rev8_word, init);
        init[1] = 0x8000000000000000ULL;
        init[2] = 0xFFFFFFFFFFFFFFFFULL;
        run_prefix_then_gated<rv64i, m>(prefix, rev8_word, init);
    }
    // Zbb-only: M instruction still falls back and traps after Zbb helpers.
    {
        std::vector<std::uint32_t> prefix;
        for (std::size_t k = 0; k < zbb_helpers.size(); ++k)
            prefix.push_back(helper_word(zbb_helpers[k], static_cast<std::uint32_t>(11 + k),
                                         1, 2, 13));
        init[1] = 0x0123456789ABCDEFULL;
        init[2] = 31;
        check_illegal_trap_parity<rv64i, zbb>(mul_word, init);
        run_prefix_then_gated<rv64i, zbb>(prefix, mul_word, init);
    }
}

namespace {
    bool same_bytes(const emitter& e, std::initializer_list<std::uint8_t> expected) {
        if (e.size() != expected.size())
            return false;
        std::size_t k = 0;
        for (std::uint8_t byte : expected) {
            if (e.bytes()[k++] != byte)
                return false;
        }
        return true;
    }
} // namespace

CVMT_CASE(jit_x86_64_math_emitter_primitives_and_zero_destination) {
    // Encodings are fixed by the x86-64 ISA, independent of the host ABI.
    emitter enc;
    enc.adjust_stack(-40);
    check(same_bytes(enc, {0x48, 0x83, 0xEC, 0x28}), "adjust_stack(-40) is sub rsp, 40");
    enc.clear();
    enc.adjust_stack(40);
    check(same_bytes(enc, {0x48, 0x83, 0xC4, 0x28}), "adjust_stack(40) is add rsp, 40");
    enc.clear();
    enc.adjust_stack(-8);
    check(same_bytes(enc, {0x48, 0x83, 0xEC, 0x08}), "adjust_stack(-8) is sub rsp, 8");
    enc.clear();
    enc.adjust_stack(8);
    check(same_bytes(enc, {0x48, 0x83, 0xC4, 0x08}), "adjust_stack(8) is add rsp, 8");
    enc.clear();
    enc.adjust_stack(0);
    check(enc.size() == 0, "adjust_stack(0) emits nothing");
    enc.clear();
    enc.adjust_stack(-128);
    check(same_bytes(enc, {0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00}),
          "adjust_stack(-128) widens to imm32 sub rsp, 128");
    enc.clear();
    enc.adjust_stack(128);
    check(same_bytes(enc, {0x48, 0x81, 0xC4, 0x80, 0x00, 0x00, 0x00}),
          "adjust_stack(128) widens to imm32 add rsp, 128");
    enc.clear();
    enc.call_reg(0);
    check(same_bytes(enc, {0x48, 0xFF, 0xD0}), "call_reg(0) is call rax");
    enc.clear();
    enc.call_reg(9);
    check(same_bytes(enc, {0x49, 0xFF, 0xD1}), "call_reg(9) is call r9");

    // Classification and helper address table agree for all 31 ops.
    constexpr std::array<guest_op, 31> helpers = {
        guest_op::mul, guest_op::mulh, guest_op::mulhsu, guest_op::mulhu,
        guest_op::div, guest_op::divu, guest_op::rem, guest_op::remu,
        guest_op::mulw, guest_op::divw, guest_op::divuw, guest_op::remw, guest_op::remuw,
        guest_op::andn, guest_op::orn, guest_op::xnor,
        guest_op::min_s, guest_op::min_u, guest_op::max_s, guest_op::max_u,
        guest_op::rol, guest_op::ror, guest_op::rori,
        guest_op::clz, guest_op::ctz, guest_op::cpop,
        guest_op::sext_b, guest_op::sext_h, guest_op::zext_h,
        guest_op::rev8, guest_op::orc_b,
    };
    for (guest_op op : helpers) {
        check(is_math_helper(op), "helper op is classified by is_math_helper");
        check(cvm2::jit::math_helpers::address_of(op) != 0,
              "helper op has a C++ entry point");
        cvm2::jit::frontend::riscv::decoded_instruction in{};
        in.op = op;
        in.rd = 3;
        in.rs1 = 1;
        in.rs2 = 2;
        in.imm = 5;
        emitter unit;
        check(cvm2::jit::x86_64::translate::math_ext(unit, in),
              "math_ext accepts every helper op");
        check(unit.size() != 0, "math_ext emits a call sequence");
    }
    {
        cvm2::jit::frontend::riscv::decoded_instruction in{};
        in.op = guest_op::add;
        emitter unit;
        check(!cvm2::jit::x86_64::translate::math_ext(unit, in),
              "math_ext rejects a non-helper op");
        check(unit.size() == 0, "rejected non-helper emits nothing");
        check(!is_math_helper(guest_op::add) && !is_math_helper(guest_op::invalid),
              "base and invalid ops are not math helpers");
        check(cvm2::jit::math_helpers::address_of(guest_op::add) == 0,
              "non-helper op has no helper address");
    }

    // x0 destinations of helper instructions still retire (and continue the
    // block) while the write to x0 is suppressed.
    {
        std::array<std::uint64_t, 32> init{};
        init[1] = 0x0123456789ABCDEFULL;
        init[2] = 0xFFFFFFFFFFFFFFFDULL;
        init[3] = 77;
        std::vector<std::uint32_t> program = {
            helper_word(guest_op::mul, 0, 1, 2),
            helper_word(guest_op::rev8, 0, 1),
            helper_word(guest_op::div, 0, 1, 2),
            alu_addi(4, 3, 5),
            helper_word(guest_op::clz, 0, 1),
            helper_word(guest_op::rol, 5, 1, 3),
            alu_add(6, 4, 5),
        };
        run_program<rv64i, m, zbb>(program, init);
    }
    // rd may alias rs1/rs2: operands must be read before the result is stored.
    {
        std::array<std::uint64_t, 32> init{};
        init[1] = 0x0123456789ABCDEFULL;
        init[2] = 13;
        std::vector<std::uint32_t> program = {
            helper_word(guest_op::mul, 1, 1, 2),
            helper_word(guest_op::rori, 1, 1, 0, 7),
            alu_add(3, 1, 1),
            helper_word(guest_op::mulh, 2, 2, 1),
            helper_word(guest_op::rev8, 2, 2),
            helper_word(guest_op::divu, 2, 2, 1),
            helper_word(guest_op::rol, 1, 2, 1),
        };
        run_program<rv64i, m, zbb>(program, init);
    }

    // Exercise each guest index as an ALU memory operand, including x0, x4,
    // and registers above x15; rotate rs1 and rd through the full register file.
    {
        std::array<std::uint64_t, 32> init{};
        for (unsigned reg = 1; reg < 32; ++reg)
            init[reg] = 0x9e3779b97f4a7c15ull * reg;
        init[1] = UINT64_MAX;
        init[4] = 0x8000000000000000ull;
        init[16] = 0;
        init[31] = 0x0123456789abcdefull;
        std::vector<std::uint32_t> program;
        for (std::uint32_t rs2 = 0; rs2 < 32; ++rs2) {
            const std::uint32_t rs1 = (rs2 + 1) & 31;
            for (std::uint32_t op = 0; op < 7; ++op) {
                const std::uint32_t rd = (rs2 * 7 + op) & 31;
                const std::uint32_t f7 = op == 1 ? 0x20 : 0;
                const std::uint32_t f3[] = {0, 0, 7, 6, 4, 2, 3};
                program.push_back(alu_rr(f7, rs2, rs1, f3[op], rd, 0x33));
            }
        }
        run_program<rv64i>(program, init);
    }
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
