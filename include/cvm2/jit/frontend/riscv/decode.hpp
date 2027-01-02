#pragma once

/// RV64I 基本指令（含 32 位字运算 ADDW/SUBW/ADDIW/SLLW/SRLW/SRAW/
/// SLLIW/SRLIW/SRAIW）与 RV64C 纯整数 ALU 解码：输出宿主无关的 decoded_instruction。
/// 压缩的访存/分支/跳转/字运算/浮点/系统指令以及乘除、浮点/向量、CSR 等
/// 仍不标记为 jit_able，由解释器执行；C.NOP/C.ADDI x0 hints 可作为纯 no-op JIT。

#include <cstdint>

#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/isa/isa.hpp"

namespace cvm2::jit::frontend::riscv {

    constexpr std::int64_t sign_extend(std::uint32_t v, unsigned bits) noexcept {
        const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
        return static_cast<std::int64_t>((std::uint64_t(v) ^ sign) - sign);
    }

    namespace detail {

        // 压缩指令的立即数位段与 RISC-V C 规范及解释器 exec/modules/c.hpp 的
        // cimm 表一致；注释标出结果位与指令位的对应关系。

        /// 三位压缩寄存器字段映射到 x8–x15。
        constexpr std::uint8_t c_reg(std::uint32_t field) noexcept {
            return static_cast<std::uint8_t>(8u + (field & 7u));
        }

        /// CI 的六位字段：imm[4:0] = inst[6:2]，imm[5] = inst[12]。
        constexpr std::uint32_t c_ci_bits(std::uint32_t inst) noexcept {
            return ((inst >> 2) & 0x1fu) | (((inst >> 12) & 1u) << 5);
        }

        /// C.ADDI / C.LI / C.ANDI 等的六位有符号立即数。
        constexpr std::int64_t c_ci_simm(std::uint32_t inst) noexcept {
            return sign_extend(c_ci_bits(inst), 6);
        }

        /// C.SRLI / C.SRAI / C.SLLI 的移位量（RV64C 为 6 位无符号）。
        constexpr std::int64_t c_ci_shamt(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>(c_ci_bits(inst));
        }

        /// C.ADDI4SPN：nzuimm[5:4]=inst[12:11]，[9:6]=inst[10:7]，
        /// [3]=inst[5]，[2]=inst[6]（低位两位恒为零）。
        constexpr std::int64_t c_addi4spn_imm(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 11) & 0x3u) << 4) |
                                             (((inst >> 7) & 0xfu) << 6) |
                                             (((inst >> 5) & 1u) << 3) |
                                             (((inst >> 6) & 1u) << 2));
        }

        /// C.ADDI16SP：nzimm[9]=inst[12]，[4]=inst[6]，[6]=inst[5]，
        /// [8:7]=inst[4:3]，[5]=inst[2]，低四位恒为零。
        constexpr std::int64_t c_addi16sp_imm(std::uint32_t inst) noexcept {
            const std::uint32_t raw6 = ((inst >> 6) & 1u) |
                                       (((inst >> 2) & 1u) << 1) |
                                       (((inst >> 5) & 1u) << 2) |
                                       (((inst >> 3) & 0x3u) << 3) |
                                       (((inst >> 12) & 1u) << 5);
            return sign_extend(raw6, 6) * 16;
        }

        /// C.LW / C.SW：offset[6]=inst[5]，[5:3]=inst[12:10]，[2]=inst[6]。
        constexpr std::int64_t c_lw_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 6) & 1u) << 2) |
                                             (((inst >> 10) & 0x7u) << 3) |
                                             (((inst >> 5) & 1u) << 6));
        }

        /// C.LD / C.SD：offset[5:3]=inst[12:10]，[7:6]=inst[6:5]。
        constexpr std::int64_t c_ld_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 10) & 0x7u) << 3) |
                                             (((inst >> 5) & 0x3u) << 6));
        }

        /// C.LWSP：offset[7:6]=inst[3:2]，[5]=inst[12]，[4:2]=inst[6:4]。
        constexpr std::int64_t c_lwsp_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 2) & 0x3u) << 6) |
                                             (((inst >> 12) & 1u) << 5) |
                                             (((inst >> 4) & 0x7u) << 2));
        }

        /// C.LDSP：offset[8:6]=inst[4:2]，[5]=inst[12]，[4:3]=inst[6:5]。
        constexpr std::int64_t c_ldsp_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 2) & 0x7u) << 6) |
                                             (((inst >> 12) & 1u) << 5) |
                                             (((inst >> 5) & 0x3u) << 3));
        }

        /// C.SWSP：offset[7:6]=inst[8:7]，[5:2]=inst[12:9]。
        constexpr std::int64_t c_swsp_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 7) & 0x3u) << 6) |
                                             (((inst >> 9) & 0xfu) << 2));
        }

        /// C.SDSP：offset[8:6]=inst[9:7]，[5:3]=inst[12:10]。
        constexpr std::int64_t c_sdsp_offset(std::uint32_t inst) noexcept {
            return static_cast<std::int64_t>((((inst >> 7) & 0x7u) << 6) |
                                             (((inst >> 10) & 0x7u) << 3));
        }

        /// C.J：offset[11]=inst[12]，[4]=inst[11]，[9:8]=inst[10:9]，
        /// [10]=inst[8]，[6]=inst[7]，[7]=inst[6]，[3:1]=inst[5:3]，[5]=inst[2]。
        constexpr std::int64_t c_j_offset(std::uint32_t inst) noexcept {
            const std::uint32_t raw =
                ((inst >> 3) & 0x7u) | (((inst >> 11) & 1u) << 3) |
                (((inst >> 2) & 1u) << 4) | (((inst >> 7) & 1u) << 5) |
                (((inst >> 6) & 1u) << 6) | (((inst >> 9) & 0x3u) << 7) |
                (((inst >> 8) & 1u) << 9) | (((inst >> 12) & 1u) << 10);
            return sign_extend(raw, 11) * 2;
        }

        /// C.BEQZ / C.BNEZ：offset[8]=inst[12]，[4:3]=inst[11:10]，
        /// [7:6]=inst[6:5]，[2:1]=inst[4:3]，[5]=inst[2]。
        constexpr std::int64_t c_branch_offset(std::uint32_t inst) noexcept {
            const std::uint32_t raw =
                ((inst >> 3) & 0x3u) | (((inst >> 10) & 0x3u) << 2) |
                (((inst >> 2) & 1u) << 4) | (((inst >> 5) & 0x3u) << 5) |
                (((inst >> 12) & 1u) << 7);
            return sign_extend(raw, 8) * 2;
        }

        /// 解码 16 位压缩指令（quadrant != 3）。只把纯整数 ALU 和 C.NOP hints 标为 jit_able；
        /// 其余合法指令按 guest_op 分类但留给解释器，保留编码保持 invalid。
        constexpr void decode_compressed(std::uint32_t inst, decoded_instruction& d) noexcept {
            const std::uint8_t quadrant = static_cast<std::uint8_t>(inst & 3u);
            const std::uint8_t funct3 = static_cast<std::uint8_t>((inst >> 13) & 7u);
            const std::uint8_t rd = static_cast<std::uint8_t>((inst >> 7) & 0x1fu);
            const std::uint8_t rs2 = static_cast<std::uint8_t>((inst >> 2) & 0x1fu);
            // Q0：rd' 在 inst[4:2]（loads 的目的 / stores 的源），rs1' 在 inst[9:7]。
            // Q1 算术与移位：rd' 在 inst[9:7]，rs2' 在 inst[4:2]。
            const std::uint8_t rd_compact = c_reg((inst >> 2) & 7u);
            const std::uint8_t rs1_compact = c_reg((inst >> 7) & 7u);

            if (quadrant == 0) {
                switch (funct3) {
                case 0: { // C.ADDI4SPN
                    const std::int64_t imm = c_addi4spn_imm(inst);
                    if (imm == 0)
                        return; // reserved
                    d.op = guest_op::addi;
                    d.funct3 = 0;
                    d.rd = rd_compact;
                    d.rs1 = 2;
                    d.imm = imm;
                    d.jit_able = true;
                    return;
                }
                case 2: // C.LW
                    d.op = guest_op::load;
                    d.funct3 = 2;
                    d.rd = rd_compact;
                    d.rs1 = rs1_compact;
                    d.imm = c_lw_offset(inst);
                    d.jit_able = true;
                    return;
                case 3: // C.LD (RV64)
                    d.op = guest_op::load;
                    d.funct3 = 3;
                    d.rd = rd_compact;
                    d.rs1 = rs1_compact;
                    d.imm = c_ld_offset(inst);
                    d.jit_able = true;
                    return;
                case 6: // C.SW
                    d.op = guest_op::store;
                    d.funct3 = 2;
                    d.rs1 = rs1_compact;
                    d.rs2 = rd_compact;
                    d.imm = c_lw_offset(inst);
                    d.jit_able = true;
                    return;
                case 7: // C.SD (RV64)
                    d.op = guest_op::store;
                    d.funct3 = 3;
                    d.rs1 = rs1_compact;
                    d.rs2 = rd_compact;
                    d.imm = c_ld_offset(inst);
                    d.jit_able = true;
                    return;
                default: // C.FLD / reserved / C.FSD：浮点或保留
                    return;
                }
            }

            if (quadrant == 1) {
                switch (funct3) {
                case 0: // C.ADDI / C.NOP / hint
                    if (rd == 0) {
                        d.op = guest_op::addi;
                        d.funct3 = 0;
                        d.rd = 0;
                        d.rs1 = 0;
                        d.imm = 0;
                        d.jit_able = true;
                        return;
                    }
                    d.op = guest_op::addi;
                    d.funct3 = 0;
                    d.rd = rd;
                    d.rs1 = rd;
                    d.imm = c_ci_simm(inst);
                    d.jit_able = true;
                    return;
                case 1: // C.ADDIW
                    if (rd == 0)
                        return; // reserved
                    d.op = guest_op::addiw;
                    d.rd = rd;
                    d.rs1 = rd;
                    d.rs2 = 0;
                    d.imm = c_ci_simm(inst);
                    d.jit_able = true;
                    return;
                case 2: // C.LI
                    if (rd == 0)
                        return; // hint
                    d.op = guest_op::addi;
                    d.funct3 = 0;
                    d.rd = rd;
                    d.rs1 = 0;
                    d.imm = c_ci_simm(inst);
                    d.jit_able = true;
                    return;
                case 3: { // C.ADDI16SP (rd==x2) / C.LUI
                    if (rd == 2) {
                        const std::int64_t imm = c_addi16sp_imm(inst);
                        if (imm == 0)
                            return; // reserved
                        d.op = guest_op::addi;
                        d.funct3 = 0;
                        d.rd = 2;
                        d.rs1 = 2;
                        d.imm = imm;
                        d.jit_able = true;
                        return;
                    }
                    const std::int64_t imm = c_ci_simm(inst) * 4096;
                    if (rd == 0 || imm == 0)
                        return; // rd=x0 提示 / nzimm==0 保留
                    d.op = guest_op::lui;
                    d.funct3 = 3;
                    d.rd = rd;
                    d.imm = imm;
                    d.jit_able = true;
                    return;
                }
                case 4: { // C.SRLI / C.SRAI / C.ANDI / C.SUB.. / C.SUBW..
                    const std::uint8_t funct2 = static_cast<std::uint8_t>((inst >> 10) & 3u);
                    switch (funct2) {
                    case 0: // C.SRLI
                        d.op = guest_op::srli;
                        d.funct3 = 5;
                        d.rd = rs1_compact;
                        d.rs1 = rs1_compact;
                        d.imm = c_ci_shamt(inst);
                        d.jit_able = true;
                        return;
                    case 1: // C.SRAI
                        d.op = guest_op::srai;
                        d.funct3 = 5;
                        d.rd = rs1_compact;
                        d.rs1 = rs1_compact;
                        d.imm = c_ci_shamt(inst);
                        d.jit_able = true;
                        return;
                    case 2: // C.ANDI
                        d.op = guest_op::andi;
                        d.funct3 = 7;
                        d.rd = rs1_compact;
                        d.rs1 = rs1_compact;
                        d.imm = c_ci_simm(inst);
                        d.jit_able = true;
                        return;
                    default: { // funct2 == 3
                        const std::uint8_t funct2b = static_cast<std::uint8_t>((inst >> 5) & 3u);
                        d.rd = rs1_compact;
                        d.rs1 = rs1_compact;
                        d.rs2 = rd_compact;
                        if (((inst >> 12) & 1u) != 0) {
                            if (funct2b > 1)
                                return; // reserved in RV64C
                            d.op = funct2b == 0 ? guest_op::subw : guest_op::addw;
                            d.funct3 = 0;
                            d.funct7 = funct2b == 0 ? 0x20 : 0;
                            d.jit_able = true;
                            return;
                        }
                        switch (funct2b) {
                        case 0:
                            d.op = guest_op::sub;
                            d.funct3 = 0;
                            d.funct7 = 0x20;
                            break;
                        case 1:
                            d.op = guest_op::bit_xor;
                            d.funct3 = 4;
                            break;
                        case 2:
                            d.op = guest_op::bit_or;
                            d.funct3 = 6;
                            break;
                        default:
                            d.op = guest_op::bit_and;
                            d.funct3 = 7;
                            break;
                        }
                        d.jit_able = true;
                        return;
                    }
                    }
                }
                case 5: // C.J
                    d.op = guest_op::jal;
                    d.rd = 0;
                    d.imm = c_j_offset(inst);
                    return;
                case 6: // C.BEQZ
                    d.op = guest_op::branch;
                    d.funct3 = 0;
                    d.rs1 = rs1_compact;
                    d.imm = c_branch_offset(inst);
                    return;
                default: // 7: C.BNEZ
                    d.op = guest_op::branch;
                    d.funct3 = 1;
                    d.rs1 = rs1_compact;
                    d.imm = c_branch_offset(inst);
                    return;
                }
            }

            // quadrant == 2
            switch (funct3) {
            case 0: // C.SLLI
                if (rd == 0)
                    return; // hint
                d.op = guest_op::slli;
                d.funct3 = 1;
                d.rd = rd;
                d.rs1 = rd;
                d.imm = c_ci_shamt(inst);
                d.jit_able = true;
                return;
            case 2: // C.LWSP
                if (rd == 0)
                    return; // reserved
                d.op = guest_op::load;
                d.funct3 = 2;
                d.rd = rd;
                d.rs1 = 2;
                d.imm = c_lwsp_offset(inst);
                d.jit_able = true;
                return;
            case 3: // C.LDSP (RV64)
                if (rd == 0)
                    return; // reserved
                d.op = guest_op::load;
                d.funct3 = 3;
                d.rd = rd;
                d.rs1 = 2;
                d.imm = c_ldsp_offset(inst);
                d.jit_able = true;
                return;
            case 4: {
                const bool bit12 = ((inst >> 12) & 1u) != 0;
                if (!bit12) {
                    if (rs2 == 0) { // C.JR
                        if (rd == 0)
                            return; // reserved
                        d.op = guest_op::jalr;
                        d.rd = 0;
                        d.rs1 = rd;
                        d.imm = 0;
                        return;
                    }
                    // C.MV
                    if (rd == 0)
                        return; // hint
                    d.op = guest_op::add;
                    d.funct3 = 0;
                    d.rd = rd;
                    d.rs1 = 0;
                    d.rs2 = rs2;
                    d.imm = 0;
                    d.jit_able = true;
                    return;
                }
                if (rs2 == 0) {
                    if (rd == 0) { // C.EBREAK
                        d.op = guest_op::system;
                        return;
                    }
                    // C.JALR：链接寄存器为 x1，跳转目标为 x[rs1]。
                    d.op = guest_op::jalr;
                    d.rd = 1;
                    d.rs1 = rd;
                    d.imm = 0;
                    return;
                }
                // C.ADD
                if (rd == 0)
                    return; // hint
                d.op = guest_op::add;
                d.funct3 = 0;
                d.rd = rd;
                d.rs1 = rd;
                d.rs2 = rs2;
                d.imm = 0;
                d.jit_able = true;
                return;
            }
            case 6: // C.SWSP
                d.op = guest_op::store;
                d.funct3 = 2;
                d.rs1 = 2;
                d.rs2 = rs2;
                d.imm = c_swsp_offset(inst);
                d.jit_able = true;
                return;
            case 7: // C.SDSP (RV64)
                d.op = guest_op::store;
                d.funct3 = 3;
                d.rs1 = 2;
                d.rs2 = rs2;
                d.imm = c_sdsp_offset(inst);
                d.jit_able = true;
                return;
            default: // C.FLDSP / C.FSDSP：浮点
                return;
            }
        }

    } // namespace detail

    constexpr decoded_instruction decode(std::uint32_t inst) noexcept {
        decoded_instruction d{};
        d.raw = inst;
        if ((inst & 3u) != 3u) {
            d.length = 2;
            detail::decode_compressed(inst, d);
            return d;
        }
        const std::uint8_t major = static_cast<std::uint8_t>(inst & 0x7f);
        d.rd = (inst >> 7) & 31;
        d.funct3 = (inst >> 12) & 7;
        d.rs1 = (inst >> 15) & 31;
        d.rs2 = (inst >> 20) & 31;
        d.funct7 = (inst >> 25) & 0x7f;
        switch (major) {
        case 0x13: // OP-IMM
            d.imm = sign_extend(inst >> 20, 12);
            switch (d.funct3) {
            case 0: d.op = guest_op::addi; break;
            case 7: d.op = guest_op::andi; break;
            case 6: d.op = guest_op::ori; break;
            case 4: d.op = guest_op::xori; break;
            case 2: d.op = guest_op::slti; break;
            case 3: d.op = guest_op::sltiu; break;
            case 1:
                // RV64I uses funct6 in bits 31:26 and a six-bit shamt.
                if ((inst >> 26) != 0)
                    return d;
                d.imm = (inst >> 20) & 63;
                d.op = guest_op::slli;
                break;
            case 5:
                if ((inst >> 26) == 0)
                    d.op = guest_op::srli;
                else if ((inst >> 26) == 0x10)
                    d.op = guest_op::srai;
                else
                    return d;
                d.imm = (inst >> 20) & 63;
                break;
            default:
                return d;
            }
            d.jit_able = d.op != guest_op::invalid;
            break;
        case 0x33: // OP: base integer only (multiply/divide left to interpreter)
            if (d.funct7 == 0) {
                switch (d.funct3) {
                case 0: d.op = guest_op::add; break;
                case 7: d.op = guest_op::bit_and; break;
                case 6: d.op = guest_op::bit_or; break;
                case 4: d.op = guest_op::bit_xor; break;
                case 2: d.op = guest_op::slt; break;
                case 3: d.op = guest_op::sltu; break;
                case 1: d.op = guest_op::sll; break;
                case 5: d.op = guest_op::srl; break;
                default: return d;
                }
            } else if (d.funct7 == 0x20 && d.funct3 == 0) {
                d.op = guest_op::sub;
            } else if (d.funct7 == 0x20 && d.funct3 == 5) {
                d.op = guest_op::sra;
            } else {
                return d;
            }
            d.jit_able = true;
            break;
        case 0x37: // LUI
            d.imm = sign_extend(inst & 0xfffff000u, 32);
            d.op = guest_op::lui;
            d.jit_able = true;
            break;
        case 0x17: // AUIPC
            d.imm = sign_extend(inst & 0xfffff000u, 32);
            d.op = guest_op::auipc;
            d.jit_able = true;
            break;
        case 0x03: // LOAD
            if (d.funct3 > 6)
                return d;
            d.imm = sign_extend(inst >> 20, 12);
            d.op = guest_op::load;
            break;
        case 0x23: // STORE
            if (d.funct3 > 3)
                return d;
            d.imm = sign_extend(((inst >> 25) << 5) | ((inst >> 7) & 31), 12);
            d.op = guest_op::store;
            break;
        case 0x63: // BRANCH
            if (d.funct3 != 0 && d.funct3 != 1 && d.funct3 != 4 &&
                d.funct3 != 5 && d.funct3 != 6 && d.funct3 != 7)
                return d;
            d.imm = sign_extend(((inst >> 31) << 12) | (((inst >> 7) & 1) << 11) |
                                (((inst >> 25) & 0x3f) << 5) | (((inst >> 8) & 0xf) << 1), 13);
            d.op = guest_op::branch;
            break;
        case 0x6f: // JAL
            d.imm = sign_extend(((inst >> 31) << 20) | (((inst >> 12) & 0xff) << 12) |
                                (((inst >> 20) & 1) << 11) | (((inst >> 21) & 0x3ff) << 1), 21);
            d.op = guest_op::jal;
            break;
        case 0x67: // JALR
            if (d.funct3 != 0)
                return d;
            d.imm = sign_extend(inst >> 20, 12);
            d.op = guest_op::jalr;
            break;
        case 0x0f: // FENCE / FENCE.I
            if (d.funct3 != 0 && d.funct3 != 1)
                return d;
            d.op = guest_op::misc;
            break;
        case 0x73: // SYSTEM / CSR (classified for interpreter fallback)
            if (d.funct3 > 7)
                return d;
            d.op = guest_op::system;
            break;
        case 0x1B: // OP-IMM-32: RV64I word operations with immediate
            switch (d.funct3) {
            case 0: // ADDIW: any 12-bit signed immediate in inst[31:20]
                d.imm = sign_extend(inst >> 20, 12);
                d.op = guest_op::addiw;
                break;
            case 1: // SLLIW: funct7 must be 0000000; shamt is five bits
                if (d.funct7 != 0)
                    return d;
                d.imm = (inst >> 20) & 31;
                d.op = guest_op::slliw;
                break;
            case 5: // SRLIW / SRAIW: funct7 0000000 / 0100000; shamt is five bits
                if (d.funct7 == 0)
                    d.op = guest_op::srliw;
                else if (d.funct7 == 0x20)
                    d.op = guest_op::sraiw;
                else
                    return d;
                d.imm = (inst >> 20) & 31;
                break;
            default:
                return d;
            }
            d.jit_able = true;
            break;
        case 0x3B: // OP-32: RV64I word operations on registers
            // Only the base integer encodings are JIT-able; M-extension *W
            // operations (funct7=0x01) stay invalid here and run interpreted.
            if (d.funct7 == 0) {
                switch (d.funct3) {
                case 0: d.op = guest_op::addw; break;
                case 1: d.op = guest_op::sllw; break;
                case 5: d.op = guest_op::srlw; break;
                default: return d;
                }
            } else if (d.funct7 == 0x20 && d.funct3 == 0) {
                d.op = guest_op::subw;
            } else if (d.funct7 == 0x20 && d.funct3 == 5) {
                d.op = guest_op::sraw;
            } else {
                return d;
            }
            d.jit_able = true;
            break;
        default:
            return d;
        }
        return d;
    }

    /// 带客户机 ISA 扩展列表的解码：基础 RV64I/RV64C 部分与 decode() 完全相同；
    /// 额外在 Ext... 显式启用 m 或 zbb 时把对应的纯计算指令标记为 helper 可 JIT。
    /// 计划 3C：这些指令经 C++ 纯 helper 执行后继续块内，未启用扩展时必须仍走解释器
    /// 交付 illegal_instruction，因此绝不能把未启用扩展的操作标记为 jit_able。
    template <class... Ext>
    constexpr decoded_instruction decode_for(std::uint32_t inst) noexcept {
        decoded_instruction d = decode(inst);
        if (d.length != 4 || (inst & 3u) != 3u) {
            if constexpr (!::cvm2::isa::has<::cvm2::isa::c, Ext...>)
                d.jit_able = false;
            return d;
        }
        const auto rd = static_cast<std::uint8_t>((inst >> 7) & 31);
        const auto rs1 = static_cast<std::uint8_t>((inst >> 15) & 31);
        const auto rs2 = static_cast<std::uint8_t>((inst >> 20) & 31);
        const auto funct3 = static_cast<std::uint8_t>((inst >> 12) & 7);
        const auto funct7 = static_cast<std::uint8_t>((inst >> 25) & 0x7f);
        const auto imm12 = static_cast<std::uint32_t>(inst >> 20);
        const auto major = static_cast<std::uint8_t>(inst & 0x7f);

        if (major == 0x0f) {
            if (funct3 == 0 ||
                (funct3 == 1 && ::cvm2::isa::has<::cvm2::isa::zifencei, Ext...>)) {
                d.op = guest_op::fence_barrier;
                d.jit_able = true;
            }
            return d;
        }

        auto set_helper = [&](guest_op op, std::int64_t imm = 0) constexpr {
            d.op = op;
            d.rd = rd;
            d.rs1 = rs1;
            d.rs2 = rs2;
            d.funct3 = funct3;
            d.funct7 = funct7;
            d.imm = imm;
            d.jit_able = true;
            return d;
        };

        // Keep the SYSTEM fast path deliberately narrow: only RV64 supervisor
        // configurations with Zicsr/Sv39 can execute these translation-context
        // operations. Every other CSR/system instruction stays interpreted.
        if constexpr (::cvm2::isa::has<::cvm2::isa::rv64i, Ext...> &&
                      ::cvm2::isa::has<::cvm2::isa::mode_s, Ext...> &&
                      ::cvm2::isa::has<::cvm2::isa::sv39, Ext...> &&
                      ::cvm2::isa::has<::cvm2::isa::zicsr, Ext...>) {
            if (major == 0x73) {
                if (rd == 0 && (inst & 0xfe00707fu) == 0x12000073u)
                    return set_helper(guest_op::sfence_vma);
                if ((inst >> 20) == 0x180u && rd == 0 &&
                    (funct3 == 1 || funct3 == 5))
                    return set_helper(guest_op::satp_write);
            }
        }

        if constexpr (::cvm2::isa::has<::cvm2::isa::m, Ext...>) {
            if (major == 0x33 && funct7 == 0x01) {
                switch (funct3) {
                case 0: return set_helper(guest_op::mul);
                case 1: return set_helper(guest_op::mulh);
                case 2: return set_helper(guest_op::mulhsu);
                case 3: return set_helper(guest_op::mulhu);
                case 4: return set_helper(guest_op::div);
                case 5: return set_helper(guest_op::divu);
                case 6: return set_helper(guest_op::rem);
                case 7: return set_helper(guest_op::remu);
                default: return d;
                }
            }
            if (major == 0x3B && funct7 == 0x01) {
                switch (funct3) {
                case 0: return set_helper(guest_op::mulw);
                case 4: return set_helper(guest_op::divw);
                case 5: return set_helper(guest_op::divuw);
                case 6: return set_helper(guest_op::remw);
                case 7: return set_helper(guest_op::remuw);
                default: return d;
                }
            }
        }

        if constexpr (::cvm2::isa::has<::cvm2::isa::zbb, Ext...>) {
            if (major == 0x33) {
                if (funct7 == 0x20) {
                    switch (funct3) {
                    case 7: return set_helper(guest_op::andn);
                    case 6: return set_helper(guest_op::orn);
                    case 4: return set_helper(guest_op::xnor);
                    default: return d;
                    }
                }
                if (funct7 == 0x05) {
                    switch (funct3) {
                    case 4: return set_helper(guest_op::min_s);
                    case 5: return set_helper(guest_op::min_u);
                    case 6: return set_helper(guest_op::max_s);
                    case 7: return set_helper(guest_op::max_u);
                    default: return d;
                    }
                }
                if (funct7 == 0x30) {
                    if (funct3 == 1) return set_helper(guest_op::rol);
                    if (funct3 == 5) return set_helper(guest_op::ror);
                    return d;
                }
            }
            if (major == 0x3B && funct7 == 0x04 && funct3 == 4 && rs2 == 0) {
                // RV64 ZEXT.H 在 OP-32 (0x3B) 下（RV32 才是 0x33）
                return set_helper(guest_op::zext_h);
            }
            if (major == 0x13 && funct3 == 5 && (inst >> 26) == 0x18)
                return set_helper(guest_op::rori, static_cast<std::int64_t>(imm12 & 63u));
            if (major == 0x13 && funct3 == 1) {
                switch (imm12) {
                case 0x600: return set_helper(guest_op::clz);
                case 0x601: return set_helper(guest_op::ctz);
                case 0x602: return set_helper(guest_op::cpop);
                case 0x604: return set_helper(guest_op::sext_b);
                case 0x605: return set_helper(guest_op::sext_h);
                default: return d;
                }
            }
            if (major == 0x13 && funct3 == 5) {
                if (imm12 == 0x6B8) return set_helper(guest_op::rev8);
                if (imm12 == 0x287) return set_helper(guest_op::orc_b);
            }
        }
        return d;
    }

} // namespace cvm2::jit::frontend::riscv
