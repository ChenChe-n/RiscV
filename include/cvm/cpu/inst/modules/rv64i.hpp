#pragma once

/// RV64I 及其内嵌的 C 扩展。
/// 与 rv32i 的差异只有三处：移位量取 6 位、多一组 *W 指令、访存多 8 字节宽度。

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/inst/modules/common.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::cpu::inst {

    // ------------------------------------------------------- RV64I 专有指令

    /// I 型 32 位运算：算完低 32 位再符号扩展
    struct addiw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1) +
                                                            static_cast<xreg_t<Regs>>(d.imm))));
            c.pc += 4;
        }
    };

    /// R 型 32 位运算骨架
    template <class Regs, class Op>
    void exec_rw(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, sext_to<Regs>(op(static_cast<std::uint32_t>(c.x.ld(d.rs1)),
                                      static_cast<std::uint32_t>(c.x.ld(d.rs2)))));
        c.pc += 4;
    }

    /// *W 的移位量固定 5 位，与 xlen 无关
    template <class Regs>
    constexpr std::uint32_t shamt_w(const Regs& c, std::uint8_t rs2) noexcept {
        return tools::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   tools::bit_span{0, 5}>(c.x.ld(rs2));
    }

    struct addw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            exec_rw<Regs>(c, raw, [](std::uint32_t a, std::uint32_t b) {
                return a + b;
            });
        }
    };

    struct subw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            exec_rw<Regs>(c, raw, [](std::uint32_t a, std::uint32_t b) {
                return a - b;
            });
        }
    };

    struct sllw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::R::decoded d = enc::R::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) <<
                                 shamt_w<Regs>(c, d.rs2)));
            c.pc += 4;
        }
    };

    struct srlw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::R::decoded d = enc::R::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) >>
                                 shamt_w<Regs>(c, d.rs2)));
            c.pc += 4;
        }
    };

    struct sraw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::R::decoded d = enc::R::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::int32_t>(c.x.ld(d.rs1)) >>
                                 shamt_w<Regs>(c, d.rs2)));
            c.pc += 4;
        }
    };

    struct slliw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1))
                                 << tools::extract_bits<std::int32_t,
                                                        std::uint32_t,
                                                        tools::bit_span{0, 5}>(d.imm)));
            c.pc += 4;
        }
    };

    struct srliw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) >>
                                 tools::extract_bits<std::int32_t,
                                                     std::uint32_t,
                                                     tools::bit_span{0, 5}>(d.imm)));
            c.pc += 4;
        }
    };

    struct sraiw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd,
                   sext_to<Regs>(static_cast<std::int32_t>(c.x.ld(d.rs1))
                                 >> tools::extract_bits<std::int32_t,
                                                        std::uint32_t,
                                                        tools::bit_span{0, 5}>(d.imm)));
            c.pc += 4;
        }
    };

    struct ld {
        template <class Regs>
        static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
            exec_load<Regs, std::uint64_t, true>(c, mem, raw);
        }
    };

    struct lwu {
        template <class Regs>
        static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
            exec_load<Regs, std::uint32_t, false>(c, mem, raw);
        }
    };

    struct sd {
        template <class Regs>
        static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
            exec_store<Regs, std::uint64_t>(c, mem, raw);
        }
    };

    // ------------------------------------------------------------- 指令表

    /// RV64I 基础指令
    inline constexpr auto rv64i = merge(
        // I 型算术 / 逻辑
        register_function<addi, inst_info{0x13, 0x0, any}>(),
        register_function<slti, inst_info{0x13, 0x2, any}>(),
        register_function<sltiu, inst_info{0x13, 0x3, any}>(),
        register_function<xori, inst_info{0x13, 0x4, any}>(),
        register_function<ori, inst_info{0x13, 0x6, any}>(),
        register_function<andi, inst_info{0x13, 0x7, any}>(),
        // 移位量 6 位：slli / srli 的 funct6 全 0，只有 srai 的 funct6 是 010000，
        // 故 srai 按 inst[25] 拆成两条，其余落 slli / srli 兜底
        register_function<slli, inst_info{0x13, 0x1, any}>(),
        register_function<srli, inst_info{0x13, 0x5, any}>(),
        register_function<srai, inst_info{0x13, 0x5, 0x20}, inst_info{0x13, 0x5, 0x21}>(),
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
        // *W 的立即数形式
        register_function<addiw, inst_info{0x1B, 0x0, any}>(),
        register_function<slliw, inst_info{0x1B, 0x1, 0x00}>(),
        register_function<srliw, inst_info{0x1B, 0x5, 0x00}>(),
        register_function<sraiw, inst_info{0x1B, 0x5, 0x20}>(),
        // *W 的寄存器形式
        register_function<addw, inst_info{0x3B, 0x0, 0x00}>(),
        register_function<subw, inst_info{0x3B, 0x0, 0x20}>(),
        register_function<sllw, inst_info{0x3B, 0x1, 0x00}>(),
        register_function<srlw, inst_info{0x3B, 0x5, 0x00}>(),
        register_function<sraw, inst_info{0x3B, 0x5, 0x20}>(),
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
        register_function<ld, inst_info{0x03, 0x3, any}>(),
        register_function<lbu, inst_info{0x03, 0x4, any}>(),
        register_function<lhu, inst_info{0x03, 0x5, any}>(),
        register_function<lwu, inst_info{0x03, 0x6, any}>(),
        // 存储
        register_function<sb, inst_info{0x23, 0x0, any}>(),
        register_function<sh, inst_info{0x23, 0x1, any}>(),
        register_function<sw, inst_info{0x23, 0x2, any}>(),
        register_function<sd, inst_info{0x23, 0x3, any}>(),
        // 内存序 / 环境
        register_function<fence, inst_info{0x0F, 0x0, any}>(),
        register_function<fence_i, inst_info{0x0F, 0x1, any}>(),
        register_function<env, inst_info{0x73, 0x0, 0x00}>());

    /// RV64C：与 RV32C 的差别只有 Q1 funct3=1（C.ADDIW 取代 C.JAL）
    /// 以及 Q1 funct3=4 中 C.SUBW / C.ADDW 由 c_shift_logic 内部的 xlen 判断放行
    inline constexpr auto rv64i_c = merge(
        register_function<c_addi4spn, inst_info{0x00, 0x0, any}>(),
        register_function<c_lw, inst_info{0x00, 0x2, any}>(),
        register_function<c_ld, inst_info{0x00, 0x3, any}>(),
        register_function<c_sw, inst_info{0x00, 0x6, any}>(),
        register_function<c_sd, inst_info{0x00, 0x7, any}>(),

        register_function<c_addi, inst_info{0x01, 0x0, any}>(),
        register_function<c_addiw, inst_info{0x01, 0x1, any}>(),
        register_function<c_li, inst_info{0x01, 0x2, any}>(),
        register_function<c_addi16sp_lui, inst_info{0x01, 0x3, any}>(),
        register_function<c_shift_logic, inst_info{0x01, 0x4, any}>(),
        register_function<c_j, inst_info{0x01, 0x5, any}>(),
        register_function<c_beqz, inst_info{0x01, 0x6, any}>(),
        register_function<c_bnez, inst_info{0x01, 0x7, any}>(),

        register_function<c_slli, inst_info{0x02, 0x0, any}>(),
        register_function<c_lwsp, inst_info{0x02, 0x2, any}>(),
        register_function<c_ldsp, inst_info{0x02, 0x3, any}>(),
        register_function<c_stack, inst_info{0x02, 0x4, any}>(),
        register_function<c_swsp, inst_info{0x02, 0x6, any}>(),
        register_function<c_sdsp, inst_info{0x02, 0x7, any}>());

    /// 只挂基础表；要启用 C 扩展把下一行改成 concat(rv64i, rv64i_c)
    template <>
    struct inst_set_of<::cvm::detail::isa::rv64i> {
        static constexpr auto value = rv64i;
    };

} // namespace cvm::cpu::inst
