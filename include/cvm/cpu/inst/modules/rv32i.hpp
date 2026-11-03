#pragma once

/// RV32I 及其内嵌的 C 扩展。
/// 基础指令表与 C 扩展表分开导出，是否合并由使用方决定（见文件末尾）。

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/inst/modules/common.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::cpu::inst {

    /// RV32I 基础指令（含 fence 与环境的空实现）
    inline constexpr auto rv32i = merge(
        // I 型算术 / 逻辑
        register_function<addi, inst_info{0x13, 0x0, any}>(),
        register_function<slti, inst_info{0x13, 0x2, any}>(),
        register_function<sltiu, inst_info{0x13, 0x3, any}>(),
        register_function<xori, inst_info{0x13, 0x4, any}>(),
        register_function<ori, inst_info{0x13, 0x6, any}>(),
        register_function<andi, inst_info{0x13, 0x7, any}>(),
        register_function<slli, inst_info{0x13, 0x1, 0x00}>(),
        register_function<srli, inst_info{0x13, 0x5, 0x00}>(),
        register_function<srai, inst_info{0x13, 0x5, 0x20}>(),
        // R 型算术 / 逻辑
        register_function<add, inst_info{0x33, 0x0, 0x00}>(),
        register_function<sub, inst_info{0x33, 0x0, 0x20}>(),
        register_function<sll, inst_info{0x33, 0x1, 0x00}>(),
        register_function<slt, inst_info{0x33, 0x2, 0x00}>(),
        register_function<sltu, inst_info{0x33, 0x3, 0x00}>(),
        register_function<xor_, inst_info{0x33, 0x4, 0x00}>(),
        register_function<srl, inst_info{0x33, 0x5, 0x00}>(),
        register_function<sra, inst_info{0x33, 0x5, 0x20}>(),
        register_function<or_, inst_info{0x33, 0x6, 0x00}>(),
        register_function<and_, inst_info{0x33, 0x7, 0x00}>(),
        // 高位立即数 / 跳转
        register_function<lui, inst_info{0x37, any, any}>(),
        register_function<auipc, inst_info{0x17, any, any}>(),
        register_function<jal, inst_info{0x6F, any, any}>(),
        register_function<jalr, inst_info{0x67, 0x0, any}>(),
        // 条件分支
        register_function<beq, inst_info{0x63, 0x0, any}>(),
        register_function<bne, inst_info{0x63, 0x1, any}>(),
        register_function<blt, inst_info{0x63, 0x4, any}>(),
        register_function<bge, inst_info{0x63, 0x5, any}>(),
        register_function<bltu, inst_info{0x63, 0x6, any}>(),
        register_function<bgeu, inst_info{0x63, 0x7, any}>(),
        // 加载
        register_function<lb, inst_info{0x03, 0x0, any}>(),
        register_function<lh, inst_info{0x03, 0x1, any}>(),
        register_function<lw, inst_info{0x03, 0x2, any}>(),
        register_function<lbu, inst_info{0x03, 0x4, any}>(),
        register_function<lhu, inst_info{0x03, 0x5, any}>(),
        // 存储
        register_function<sb, inst_info{0x23, 0x0, any}>(),
        register_function<sh, inst_info{0x23, 0x1, any}>(),
        register_function<sw, inst_info{0x23, 0x2, any}>(),
        // 内存序 / 环境
        register_function<fence, inst_info{0x0F, 0x0, any}>(),
        register_function<fence_i, inst_info{0x0F, 0x1, any}>(),
        register_function<env, inst_info{0x73, 0x0, 0x00}>());

    /// RV32C；F/D 部分的编码（C.FLD / C.FLW / C.FSD / C.FSW）暂不注册，落到非法指令
    inline constexpr auto rv32i_c = merge(
        register_function<c_addi4spn, inst_info{0x00, 0x0, any}>(),
        register_function<c_lw, inst_info{0x00, 0x2, any}>(),
        register_function<c_sw, inst_info{0x00, 0x6, any}>(),

        register_function<c_addi, inst_info{0x01, 0x0, any}>(),
        register_function<c_jal, inst_info{0x01, 0x1, any}>(),
        register_function<c_li, inst_info{0x01, 0x2, any}>(),
        register_function<c_addi16sp_lui, inst_info{0x01, 0x3, any}>(),
        register_function<c_shift_logic, inst_info{0x01, 0x4, any}>(),
        register_function<c_j, inst_info{0x01, 0x5, any}>(),
        register_function<c_beqz, inst_info{0x01, 0x6, any}>(),
        register_function<c_bnez, inst_info{0x01, 0x7, any}>(),

        register_function<c_slli, inst_info{0x02, 0x0, any}>(),
        register_function<c_lwsp, inst_info{0x02, 0x2, any}>(),
        register_function<c_stack, inst_info{0x02, 0x4, any}>(),
        register_function<c_swsp, inst_info{0x02, 0x6, any}>());

    /// 只挂基础表；要启用 C 扩展把下一行改成 concat(rv32i, rv32i_c)
    template <>
    struct inst_set_of<::cvm::detail::isa::rv32i> {
        static constexpr auto value = rv32i;
    };

} // namespace cvm::cpu::inst
