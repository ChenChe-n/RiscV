#pragma once

/// RISC-V 客户机指令的宿主无关表示。
/// 这里只描述“客户机要做什么”，不出现任何宿主架构的枚举或编码。

#include <cstdint>

namespace cvm2::jit::frontend::riscv {

    enum class guest_op : std::uint8_t {
        invalid = 0,
        // RV64I register-register ALU
        add, sub, bit_and, bit_or, bit_xor, slt, sltu, sll, srl, sra,
        // RV64I immediate ALU / shifts
        addi, andi, ori, xori, slti, sltiu, slli, srli, srai,
        // upper immediates
        lui, auipc,
        // ABI/boundary operations (classified, emitted by later milestones)
        load, store, branch, jal, jalr, system, misc,
        // RV64I word-size integer operations: compute on the low 32 bits and
        // sign-extend bit 31 to XLEN. Appended at the end so existing numeric
        // values of guest_op stay stable.
        addw, subw, addiw, sllw, srlw, sraw, slliw, srliw, sraiw,
        // M extension (helper-based pure computation per plan 3C)
        mul, mulh, mulhsu, mulhu, div, divu, rem, remu,
        mulw, divw, divuw, remw, remuw,
        // Zbb pure bit-manipulation (helper-based per plan 3C)
        andn, orn, xnor, min_s, min_u, max_s, max_u, rol, ror, rori,
        clz, ctz, cpop, sext_b, sext_h, zext_h, rev8, orc_b,
        // Memory-ordering fence; appended to preserve existing numeric values.
        fence_barrier,
        // Privileged translation-context operations; appended for enum stability.
        satp_write, sfence_vma
    };

    struct decoded_instruction {
        std::uint32_t raw    = 0;
        std::uint8_t  length = 4;
        guest_op      op     = guest_op::invalid;
        std::uint8_t  rd = 0, rs1 = 0, rs2 = 0;
        std::uint8_t  funct3 = 0, funct7 = 0;
        std::int64_t  imm = 0;
        bool          jit_able = false;
    };

    /// 该操作是否由 x86-64 后端的 ALU 译码族覆盖。
    constexpr bool is_alu(guest_op op) noexcept {
        switch (op) {
        case guest_op::add: case guest_op::sub: case guest_op::bit_and:
        case guest_op::bit_or: case guest_op::bit_xor:
        case guest_op::slt: case guest_op::sltu:
        case guest_op::addi: case guest_op::andi: case guest_op::ori:
        case guest_op::xori: case guest_op::slti: case guest_op::sltiu:
            return true;
        default:
            return false;
        }
    }

    constexpr bool is_shift(guest_op op) noexcept {
        switch (op) {
        case guest_op::sll: case guest_op::srl: case guest_op::sra:
        case guest_op::slli: case guest_op::srli: case guest_op::srai:
            return true;
        default:
            return false;
        }
    }

    constexpr bool is_upper(guest_op op) noexcept {
        return op == guest_op::lui || op == guest_op::auipc;
    }

    /// 该操作是否属于 RV64I 的 32 位字运算族（结果符号扩展到 64 位）。
    /// 字运算与普通 ALU / 移位族互斥，路由时必须单独归类。
    constexpr bool is_word(guest_op op) noexcept {
        switch (op) {
        case guest_op::addw: case guest_op::subw: case guest_op::addiw:
        case guest_op::sllw: case guest_op::srlw: case guest_op::sraw:
        case guest_op::slliw: case guest_op::srliw: case guest_op::sraiw:
            return true;
        default:
            return false;
        }
    }

    /// 可由 C++ 纯计算 helper 调用后继续块内执行的扩展指令（计划 3C）。
    /// 这些 helper 不读写客户机内存、不修改 PC/CSR/特权级，因此 helper 返回后
    /// 留在块内执行下一条翻译指令是安全的。
    constexpr bool is_math_helper(guest_op op) noexcept {
        return op >= guest_op::mul && op <= guest_op::orc_b;
    }

} // namespace cvm2::jit::frontend::riscv
