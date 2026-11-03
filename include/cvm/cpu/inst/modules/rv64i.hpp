#pragma once

/// RV64I 及其内嵌的 RV64C。
/// 与 RV32 的差异：移位量 6 位、多一组 *W 指令、访存多 8 字节宽度、
/// C 扩展的 Q1 funct3=1 是 C.ADDIW（RV32 那里是 C.JAL）。
/// 指令实现与注册表都在本文件；基础表与 C 表分开导出。

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/inst/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::cpu::inst {

    // ================================================================ RV64I

    namespace rv64i {

        // -------------------------------------------------- I 型算术 / 逻辑

        struct addi {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a + b);
                });
            }
        };

        struct slti {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(a) <
                                                     static_cast<sreg_t<Regs>>(b));
                });
            }
        };

        struct sltiu {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a < b);
                });
            }
        };

        struct xori {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a ^ b);
                });
            }
        };

        struct ori {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a | b);
                });
            }
        };

        struct andi {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a & b);
                });
            }
        };

        struct slli {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) << imm_shamt<Regs>(d.imm)));
                c.pc += 4;
            }
        };

        struct srli {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> imm_shamt<Regs>(d.imm)));
                c.pc += 4;
            }
        };

        struct srai {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(c.x.ld(d.rs1)) >>
                                                 imm_shamt<Regs>(d.imm)));
                c.pc += 4;
            }
        };

        // ------------------------------------------------------ R 型算术

        struct add {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a + b);
                });
            }
        };

        struct sub {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a - b);
                });
            }
        };

        struct sll {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) << shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
            }
        };

        struct slt {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(a) <
                                                     static_cast<sreg_t<Regs>>(b));
                });
            }
        };

        struct sltu {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a < b);
                });
            }
        };

        struct xor_ {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a ^ b);
                });
            }
        };

        struct srl {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
            }
        };

        struct sra {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(c.x.ld(d.rs1)) >>
                                                 shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
            }
        };

        struct or_ {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a | b);
                });
            }
        };

        struct and_ {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a & b);
                });
            }
        };

        // ------------------------------------------ *W：只保留低 32 位

        /// 立即数形式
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

        struct slliw {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) <<
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
            }
        };

        struct srliw {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) >>
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
            }
        };

        struct sraiw {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::int32_t>(c.x.ld(d.rs1)) >>
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
            }
        };

        /// 寄存器形式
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
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1))
                                     << shamt_w<Regs>(c, d.rs2)));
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

        // -------------------------------------- 高位立即数 / 跳转 / 分支

        struct lui {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::U::decoded d = enc::U::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(d.imm));
                c.pc += 4;
            }
        };

        struct auipc {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::U::decoded d = enc::U::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm)));
                c.pc += 4;
            }
        };

        struct jal {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::J::decoded d = enc::J::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + 4));
                c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm));
            }
        };

        struct jalr {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const enc::I::decoded d      = enc::I::decode(raw);
                xreg_t<Regs>          target = c.x.ld(d.rs1) + static_cast<xreg_t<Regs>>(d.imm);
                tools::insert_bits<xreg_t<Regs>, xreg_t<Regs>, tools::bit_span{0, 1}>(
                    target, xreg_t<Regs>{0});
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + 4));
                c.pc = target;
            }
        };

        struct beq {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a == b;
                });
            }
        };

        struct bne {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a != b;
                });
            }
        };

        struct blt {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<sreg_t<Regs>>(a) < static_cast<sreg_t<Regs>>(b);
                });
            }
        };

        struct bge {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<sreg_t<Regs>>(a) >= static_cast<sreg_t<Regs>>(b);
                });
            }
        };

        struct bltu {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a < b;
                });
            }
        };

        struct bgeu {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a >= b;
                });
            }
        };

        // ------------------------------------------------------------ 访存

        struct lb {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint8_t, true>(c, mem, raw);
            }
        };

        struct lh {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint16_t, true>(c, mem, raw);
            }
        };

        struct lw {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint32_t, true>(c, mem, raw);
            }
        };

        struct ld {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint64_t, true>(c, mem, raw);
            }
        };

        struct lbu {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint8_t, false>(c, mem, raw);
            }
        };

        struct lhu {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint16_t, false>(c, mem, raw);
            }
        };

        struct lwu {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_load<Regs, std::uint32_t, false>(c, mem, raw);
            }
        };

        struct sb {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_store<Regs, std::uint8_t>(c, mem, raw);
            }
        };

        struct sh {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_store<Regs, std::uint16_t>(c, mem, raw);
            }
        };

        struct sw {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_store<Regs, std::uint32_t>(c, mem, raw);
            }
        };

        struct sd {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                exec_store<Regs, std::uint64_t>(c, mem, raw);
            }
        };

        // -------------------------------------------------- 内存序 / 环境

        struct fence {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t) {
                c.pc += 4;
            }
        };

        struct fence_i {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t) {
                c.pc += 4;
            }
        };

        /// 陷入机制尚未建立，暂时只推进 pc
        struct env {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t) {
                c.pc += 4;
            }
        };

    } // namespace rv64i

    // ================================================================ RV64C

    namespace rv64i_c {

        struct addi4spn {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<4, cimm::addi4spn>(raw) << 2;
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(2) + static_cast<xreg_t<Regs>>(imm)));
                c.pc += 2;
            }
        };

        struct lw {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint32_t imm = cimm_of<5, cimm::lw_sw>(raw) << 2;
                c.x.st(rd,
                       sext_to<Regs>(mem.load<std::uint32_t>(
                           address_of(c, rs1, static_cast<std::int32_t>(imm)))));
                c.pc += 2;
            }
        };

        /// 位段与 C.LW 相同，仅宽度与 Q0 的 funct3 不同
        struct ld {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ld_sd>(raw) << 3;
                c.x.st(rd,
                       static_cast<xreg_t<Regs>>(mem.load<std::uint64_t>(
                           address_of(c, rs1, static_cast<std::int32_t>(imm)))));
                c.pc += 2;
            }
        };

        struct sw {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint8_t  rs2 = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<5, cimm::lw_sw>(raw) << 2;
                mem.store<std::uint32_t>(address_of(c, rs1, static_cast<std::int32_t>(imm)),
                                         static_cast<std::uint32_t>(c.x.ld(rs2)));
                c.pc += 2;
            }
        };

        struct sd {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint8_t  rs2 = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ld_sd>(raw) << 3;
                mem.store<std::uint64_t>(address_of(c, rs1, static_cast<std::int32_t>(imm)),
                                         static_cast<std::uint64_t>(c.x.ld(rs2)));
                c.pc += 2;
            }
        };

        struct addi {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm)));
                c.pc += 2;
            }
        };

        /// C.ADDIW：32 位结果符号扩展，rd 不得为 x0
        struct addiw {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd,
                       sext_to<Regs>(
                           static_cast<std::uint32_t>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm))));
                c.pc += 2;
            }
        };

        struct li {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd, static_cast<xreg_t<Regs>>(imm));
                c.pc += 2;
            }
        };

        struct addi16sp_lui {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rd = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                if (rd == 2) {
                    const std::int32_t imm = sext_shl<6, 4>(cimm_of<5, cimm::addi16sp>(raw));
                    c.x.st(2,
                           static_cast<xreg_t<Regs>>(c.x.ld(2) + static_cast<xreg_t<Regs>>(imm)));
                } else {
                    const std::int32_t imm = sext_shl<6, 12>(cimm_of<2, cimm::ci>(raw));
                    c.x.st(rd, static_cast<xreg_t<Regs>>(imm));
                }
                c.pc += 2;
            }
        };

        /// Q1 funct3=4：inst[11:10] 选 C.SRLI / C.SRAI / C.ANDI / 算术组
        struct shift_logic {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rd3>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ci>(raw);

                switch (field_of<cbits::funct2>(raw)) {
                case 0:
                    c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) >> c_shamt<Regs>(imm)));
                    break;
                case 1:
                    c.x.st(rd,
                           static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(c.x.ld(rd)) >>
                                                     c_shamt<Regs>(imm)));
                    break;
                case 2:
                    c.x.st(rd,
                           static_cast<xreg_t<Regs>>(c.x.ld(rd) &
                                                     static_cast<xreg_t<Regs>>(c_simm6(imm))));
                    break;
                default:
                    exec_arith<Regs>(c, raw, rd);
                    break;
                }
                c.pc += 2;
            }

        private:
            /// inst[12]=0 为 SUB/XOR/OR/AND，=1 为 SUBW/ADDW
            template <class Regs>
            static void exec_arith(Regs& c, std::uint32_t raw, std::uint8_t rd) {
                const std::uint8_t  rs2  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t f2b  = field_of<cbits::funct2b>(raw);
                const bool          wide = field_of<cbits::bit12>(raw) != 0;

                if (!wide) {
                    switch (f2b) {
                    case 0:
                        c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) - c.x.ld(rs2)));
                        return;
                    case 1:
                        c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) ^ c.x.ld(rs2)));
                        return;
                    case 2:
                        c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) | c.x.ld(rs2)));
                        return;
                    default:
                        c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) & c.x.ld(rs2)));
                        return;
                    }
                }

                if (f2b == 0) {
                    c.x.st(rd,
                           sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(rd) - c.x.ld(rs2))));
                    return;
                }
                if (f2b == 1) {
                    c.x.st(rd,
                           sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(rd) + c.x.ld(rs2))));
                    return;
                }
                throw illegal_instruction(raw, c.pc);
            }
        };

        struct j {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::int32_t imm = sext_shl<11, 1>(cimm_of<8, cimm::cj>(raw));
                c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm));
            }
        };

        struct beqz {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
                c.pc = c.x.ld(rs1) == 0
                           ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                           : static_cast<xreg_t<Regs>>(c.pc + 2);
            }
        };

        struct bnez {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
                c.pc = c.x.ld(rs1) != 0
                           ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                           : static_cast<xreg_t<Regs>>(c.pc + 2);
            }
        };

        struct slli {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ci>(raw);
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) << c_shamt<Regs>(imm)));
                c.pc += 2;
            }
        };

        struct lwsp {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<3, cimm::lwsp>(raw) << 2;
                c.x.st(rd,
                       sext_to<Regs>(mem.load<std::uint32_t>(
                           address_of(c, 2, static_cast<std::int32_t>(imm)))));
                c.pc += 2;
            }
        };

        /// 位段与 C.LWSP 相同，仅移位量与宽度不同
        struct ldsp {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<3, cimm::ldsp>(raw) << 2;
                c.x.st(rd,
                       static_cast<xreg_t<Regs>>(mem.load<std::uint64_t>(
                           address_of(c, 2, static_cast<std::int32_t>(imm)))));
                c.pc += 2;
            }
        };

        struct swsp {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::swsp>(raw) << 2;
                mem.store<std::uint32_t>(address_of(c, 2, static_cast<std::int32_t>(imm)),
                                         static_cast<std::uint32_t>(c.x.ld(rs2)));
                c.pc += 2;
            }
        };

        struct sdsp {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
                const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::sdsp>(raw) << 3;
                mem.store<std::uint64_t>(address_of(c, 2, static_cast<std::int32_t>(imm)),
                                         static_cast<std::uint64_t>(c.x.ld(rs2)));
                c.pc += 2;
            }
        };

        struct stack {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint8_t rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const bool         b12 = field_of<cbits::bit12>(raw) != 0;

                if (!b12) {
                    if (rs2 == 0) { // C.JR
                        xreg_t<Regs> target = c.x.ld(rd);
                        tools::insert_bits<xreg_t<Regs>, xreg_t<Regs>, tools::bit_span{0, 1}>(
                            target, xreg_t<Regs>{0});
                        c.pc = target;
                    } else { // C.MV
                        c.x.st(rd, c.x.ld(rs2));
                        c.pc += 2;
                    }
                    return;
                }

                if (rs2 == 0) {
                    if (rd == 0) { // C.EBREAK
                        c.pc += 2;
                    } else { // C.JALR
                        const xreg_t<Regs> target = c.x.ld(rd);
                        c.x.st(1, static_cast<xreg_t<Regs>>(c.pc + 2));
                        c.pc = target;
                    }
                    return;
                }

                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + c.x.ld(rs2)));
                c.pc += 2;
            }
        };

    } // namespace rv64i_c

    // ================================================================ 指令表

    /// RV64I 基础指令
    inline constexpr auto rv64i_set = merge(
        register_function<rv64i::addi, inst_info{0x13, 0x0, any}>(),
        register_function<rv64i::slti, inst_info{0x13, 0x2, any}>(),
        register_function<rv64i::sltiu, inst_info{0x13, 0x3, any}>(),
        register_function<rv64i::xori, inst_info{0x13, 0x4, any}>(),
        register_function<rv64i::ori, inst_info{0x13, 0x6, any}>(),
        register_function<rv64i::andi, inst_info{0x13, 0x7, any}>(),
        // 移位量 6 位：slli / srli 的 funct6 全 0，只有 srai 的 funct6 是 010000，
        // 故 srai 按 inst[25] 拆成两条，其余落 slli / srli 兜底
        register_function<rv64i::slli, inst_info{0x13, 0x1, any}>(),
        register_function<rv64i::srli, inst_info{0x13, 0x5, any}>(),
        register_function<rv64i::srai, inst_info{0x13, 0x5, 0x20}, inst_info{0x13, 0x5, 0x21}>(),

        register_function<rv64i::add, inst_info{0x33, 0x0, 0x00}>(),
        register_function<rv64i::sub, inst_info{0x33, 0x0, 0x20}>(),
        register_function<rv64i::sll, inst_info{0x33, 0x1, 0x00}>(),
        register_function<rv64i::slt, inst_info{0x33, 0x2, 0x00}>(),
        register_function<rv64i::sltu, inst_info{0x33, 0x3, 0x00}>(),
        register_function<rv64i::xor_, inst_info{0x33, 0x4, 0x00}>(),
        register_function<rv64i::srl, inst_info{0x33, 0x5, 0x00}>(),
        register_function<rv64i::sra, inst_info{0x33, 0x5, 0x20}>(),
        register_function<rv64i::or_, inst_info{0x33, 0x6, 0x00}>(),
        register_function<rv64i::and_, inst_info{0x33, 0x7, 0x00}>(),

        register_function<rv64i::addiw, inst_info{0x1B, 0x0, any}>(),
        register_function<rv64i::slliw, inst_info{0x1B, 0x1, 0x00}>(),
        register_function<rv64i::srliw, inst_info{0x1B, 0x5, 0x00}>(),
        register_function<rv64i::sraiw, inst_info{0x1B, 0x5, 0x20}>(),

        register_function<rv64i::addw, inst_info{0x3B, 0x0, 0x00}>(),
        register_function<rv64i::subw, inst_info{0x3B, 0x0, 0x20}>(),
        register_function<rv64i::sllw, inst_info{0x3B, 0x1, 0x00}>(),
        register_function<rv64i::srlw, inst_info{0x3B, 0x5, 0x00}>(),
        register_function<rv64i::sraw, inst_info{0x3B, 0x5, 0x20}>(),

        register_function<rv64i::lui, inst_info{0x37, any, any}>(),
        register_function<rv64i::auipc, inst_info{0x17, any, any}>(),
        register_function<rv64i::jal, inst_info{0x6F, any, any}>(),
        register_function<rv64i::jalr, inst_info{0x67, 0x0, any}>(),

        register_function<rv64i::beq, inst_info{0x63, 0x0, any}>(),
        register_function<rv64i::bne, inst_info{0x63, 0x1, any}>(),
        register_function<rv64i::blt, inst_info{0x63, 0x4, any}>(),
        register_function<rv64i::bge, inst_info{0x63, 0x5, any}>(),
        register_function<rv64i::bltu, inst_info{0x63, 0x6, any}>(),
        register_function<rv64i::bgeu, inst_info{0x63, 0x7, any}>(),

        register_function<rv64i::lb, inst_info{0x03, 0x0, any}>(),
        register_function<rv64i::lh, inst_info{0x03, 0x1, any}>(),
        register_function<rv64i::lw, inst_info{0x03, 0x2, any}>(),
        register_function<rv64i::ld, inst_info{0x03, 0x3, any}>(),
        register_function<rv64i::lbu, inst_info{0x03, 0x4, any}>(),
        register_function<rv64i::lhu, inst_info{0x03, 0x5, any}>(),
        register_function<rv64i::lwu, inst_info{0x03, 0x6, any}>(),

        register_function<rv64i::sb, inst_info{0x23, 0x0, any}>(),
        register_function<rv64i::sh, inst_info{0x23, 0x1, any}>(),
        register_function<rv64i::sw, inst_info{0x23, 0x2, any}>(),
        register_function<rv64i::sd, inst_info{0x23, 0x3, any}>(),

        register_function<rv64i::fence, inst_info{0x0F, 0x0, any}>(),
        register_function<rv64i::fence_i, inst_info{0x0F, 0x1, any}>(),
        register_function<rv64i::env, inst_info{0x73, 0x0, 0x00}>());

    /// RV64C
    inline constexpr auto rv64i_c_set = merge(
        register_function<rv64i_c::addi4spn, inst_info{0x00, 0x0, any}>(),
        register_function<rv64i_c::lw, inst_info{0x00, 0x2, any}>(),
        register_function<rv64i_c::ld, inst_info{0x00, 0x3, any}>(),
        register_function<rv64i_c::sw, inst_info{0x00, 0x6, any}>(),
        register_function<rv64i_c::sd, inst_info{0x00, 0x7, any}>(),

        register_function<rv64i_c::addi, inst_info{0x01, 0x0, any}>(),
        register_function<rv64i_c::addiw, inst_info{0x01, 0x1, any}>(),
        register_function<rv64i_c::li, inst_info{0x01, 0x2, any}>(),
        register_function<rv64i_c::addi16sp_lui, inst_info{0x01, 0x3, any}>(),
        register_function<rv64i_c::shift_logic, inst_info{0x01, 0x4, any}>(),
        register_function<rv64i_c::j, inst_info{0x01, 0x5, any}>(),
        register_function<rv64i_c::beqz, inst_info{0x01, 0x6, any}>(),
        register_function<rv64i_c::bnez, inst_info{0x01, 0x7, any}>(),

        register_function<rv64i_c::slli, inst_info{0x02, 0x0, any}>(),
        register_function<rv64i_c::lwsp, inst_info{0x02, 0x2, any}>(),
        register_function<rv64i_c::ldsp, inst_info{0x02, 0x3, any}>(),
        register_function<rv64i_c::stack, inst_info{0x02, 0x4, any}>(),
        register_function<rv64i_c::swsp, inst_info{0x02, 0x6, any}>(),
        register_function<rv64i_c::sdsp, inst_info{0x02, 0x7, any}>());

    /// 只挂基础表；要启用 C 扩展把下一行改成 concat(rv64i_set, rv64i_c_set)
    template <>
    struct inst_set_of<::cvm::detail::isa::rv64i> {
        static constexpr auto value = rv64i_set;
    };

} // namespace cvm::cpu::inst
