#pragma once

/// 32 位基础整数指令，以及它对应的压缩指令。
/// 基础表与压缩表分开导出，是否合并由使用方决定；
/// 压缩指令的位段知识属于压缩扩展，这里只使用。

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/exec/modules/c.hpp"
#include "cvm/cpu/exec/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"

#include <atomic>

namespace cvm::detail::exec {

    // ================================================================ RV32I

    namespace rv32i {

        // -------------------------------------------------- I 型算术 / 逻辑

        struct addi {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a + b);
                });
                            return nullptr;
            }
        };

        struct slti {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(a) <
                                                     static_cast<sreg_t<Regs>>(b));
                });
                            return nullptr;
            }
        };

        /// 立即数按有符号扩展后再按无符号比较
        struct sltiu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a < b);
                });
                            return nullptr;
            }
        };

        struct xori {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a ^ b);
                });
                            return nullptr;
            }
        };

        struct ori {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a | b);
                });
                            return nullptr;
            }
        };

        struct andi {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_i<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a & b);
                });
                            return nullptr;
            }
        };

        struct slli {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) << imm_shamt<Regs>(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct srli {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> imm_shamt<Regs>(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct srai {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(c.x.ld(d.rs1)) >>
                                                 imm_shamt<Regs>(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        // ------------------------------------------------------ R 型算术

        struct add {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a + b);
                });
                            return nullptr;
            }
        };

        struct sub {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a - b);
                });
                            return nullptr;
            }
        };

        struct sll {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) << shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct slt {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(a) <
                                                     static_cast<sreg_t<Regs>>(b));
                });
                            return nullptr;
            }
        };

        struct sltu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a < b);
                });
                            return nullptr;
            }
        };

        struct xor_ {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a ^ b);
                });
                            return nullptr;
            }
        };

        struct srl {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct sra {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       static_cast<xreg_t<Regs>>(static_cast<sreg_t<Regs>>(c.x.ld(d.rs1)) >>
                                                 shift_amount<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct or_ {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a | b);
                });
                            return nullptr;
            }
        };

        struct and_ {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<xreg_t<Regs>>(a & b);
                });
                            return nullptr;
            }
        };

        // -------------------------------------- 高位立即数 / 跳转 / 分支

        struct lui {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::U::decoded d = enc::U::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(d.imm));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct auipc {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::U::decoded d = enc::U::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct jal {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::J::decoded d = enc::J::decode(raw);
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + 4));
                c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm));
                            return nullptr;
            }
        };

        struct jalr {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d      = enc::I::decode(raw);
                xreg_t<Regs>          target = c.x.ld(d.rs1) + static_cast<xreg_t<Regs>>(d.imm);
                // 规范要求目标地址最低位恒为 0
                cvm::detail::bits::insert_bits<xreg_t<Regs>, xreg_t<Regs>, cvm::detail::bits::bit_span{0, 1}>(
                    target, xreg_t<Regs>{0});
                c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.pc + 4));
                c.pc = target;
                            return nullptr;
            }
        };

        struct beq {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a == b;
                });
                            return nullptr;
            }
        };

        struct bne {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a != b;
                });
                            return nullptr;
            }
        };

        struct blt {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<sreg_t<Regs>>(a) < static_cast<sreg_t<Regs>>(b);
                });
                            return nullptr;
            }
        };

        struct bge {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return static_cast<sreg_t<Regs>>(a) >= static_cast<sreg_t<Regs>>(b);
                });
                            return nullptr;
            }
        };

        struct bltu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a < b;
                });
                            return nullptr;
            }
        };

        struct bgeu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                    return a >= b;
                });
                            return nullptr;
            }
        };

        // ------------------------------------------------------------ 访存

        struct lb {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint8_t, true>(c, mem, raw);
            }
        };

        struct lh {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint16_t, true>(c, mem, raw);
            }
        };

        struct lw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint32_t, true>(c, mem, raw);
            }
        };

        struct lbu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint8_t, false>(c, mem, raw);
            }
        };

        struct lhu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint16_t, false>(c, mem, raw);
            }
        };

        struct sb {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                return exec_store<Regs, std::uint8_t>(c, mem, io, raw);
            }
        };

        struct sh {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                return exec_store<Regs, std::uint16_t>(c, mem, io, raw);
            }
        };

        struct sw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                return exec_store<Regs, std::uint32_t>(c, mem, io, raw);
            }
        };

        // -------------------------------------------------- 内存序 / 环境

        /// 访存屏障：前后的访存不得互相越过。客户机的内存序比宿主弱，
        /// 宿主的强序不能替它作保证，编译器重排与设备观察也都要挡。
        /// 获取释序足够，不需要单一总序；在强序平台上退化为纯编译器屏障
        struct fence {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t) {
                std::atomic_thread_fence(std::memory_order_acq_rel);
                c.pc += 4;
                            return nullptr;
            }
        };

        /// ECALL / EBREAK：共用操作码与两个功能码，只能靠第二个源寄存器字段区分。
        /// 主动陷入不推进 pc；恢复点由拿到结果的一方按长度算
        struct env {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                if (d.rd != 0 || d.rs1 != 0 || d.rs2 > 1)
                    return make_trap(illegal_instruction{raw});
                return make_trap(environment_call{
                    d.rs2 == 0 ? environment_call::type::ecall : environment_call::type::ebreak,
                    raw, 4});
            }
        };

    } // namespace rv32i

    // ================================================================ RV32C

    namespace rv32i_c {

        /// C.ADDI4SPN。全零编码不是这条指令，是规范的非法指令（c.illegal），
        /// 必须在此拦下——否则 pc 会静默滑过嵌入的裸零字
        struct addi4spn {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                if (raw == 0)
                    return make_trap(illegal_instruction{raw});
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<4, cimm::addi4spn>(raw) << 2;
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(2) + static_cast<xreg_t<Regs>>(imm)));
                c.pc += 2;
                            return nullptr;
            }
        };

        /// C.LW：rd' = x8 + inst[4:2]，rs1' = x8 + inst[9:7]
        struct lw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint32_t imm = cimm_of<5, cimm::lw_sw>(raw) << 2;
                load_result<std::uint32_t> m = mem.template load<std::uint32_t>(
                    address_of(c, rs1, static_cast<std::int32_t>(imm)));
                if (m.err) [[unlikely]]
                    return std::move(m.err);
                c.x.st(rd, sext_to<Regs>(m.value));
                c.pc += 2;
                return nullptr;
            }
        };

        struct sw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint8_t  rs2 = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<5, cimm::lw_sw>(raw) << 2;
if (auto e = store_mem(mem, io,
                                       address_of(c, rs1, static_cast<std::int32_t>(imm)),
                                       static_cast<std::uint32_t>(c.x.ld(rs2)))) [[unlikely]]
                    return e;
                c.pc += 2;
                return nullptr;
            }
        };

        /// C.NOP / C.ADDI：rd 为 0 时写操作自行丢弃
        struct addi {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm)));
                c.pc += 2;
                            return nullptr;
            }
        };

        /// C.JAL：返回地址写 x1
        struct jal {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::int32_t imm = sext_shl<11, 1>(cimm_of<8, cimm::cj>(raw));
                c.x.st(1, static_cast<xreg_t<Regs>>(c.pc + 2));
                c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm));
                            return nullptr;
            }
        };

        struct li {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd, static_cast<xreg_t<Regs>>(imm));
                c.pc += 2;
                            return nullptr;
            }
        };

        /// Q1 funct3=3：rd 为 sp 是 C.ADDI16SP，否则 C.LUI
        struct addi16sp_lui {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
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
                            return nullptr;
            }
        };

        /// Q1 funct3=4：inst[11:10] 选 C.SRLI / C.SRAI / C.ANDI / 算术组
        struct shift_logic {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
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
                    if (auto e = exec_arith<Regs>(c, raw, rd)) [[unlikely]]
                        return e;
                    break;
                }
                c.pc += 2;
                return nullptr;
            }

        private:
            /// inst[12]=0 为 SUB/XOR/OR/AND；=1 是 RV64 的 SUBW/ADDW，RV32 下为保留编码
            template <class Regs>
            static trap_ptr exec_arith(Regs& c, std::uint32_t raw, std::uint8_t rd) {
                if (field_of<cbits::bit12>(raw) != 0)
                    return make_trap(illegal_instruction{raw});

                const std::uint8_t rs2 = creg_of(field_of<cbits::rs2_3>(raw));
                switch (field_of<cbits::funct2b>(raw)) {
                case 0:
                    c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) - c.x.ld(rs2)));
                    return nullptr;
                case 1:
                    c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) ^ c.x.ld(rs2)));
                    return nullptr;
                case 2:
                    c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) | c.x.ld(rs2)));
                    return nullptr;
                default:
                    c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) & c.x.ld(rs2)));
                    return nullptr;
                }
            }
        };

        struct j {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::int32_t imm = sext_shl<11, 1>(cimm_of<8, cimm::cj>(raw));
                c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm));
                            return nullptr;
            }
        };

        struct beqz {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
                c.pc = c.x.ld(rs1) == 0
                           ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                           : static_cast<xreg_t<Regs>>(c.pc + 2);
                            return nullptr;
            }
        };

        struct bnez {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
                c.pc = c.x.ld(rs1) != 0
                           ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                           : static_cast<xreg_t<Regs>>(c.pc + 2);
                            return nullptr;
            }
        };

        struct slli {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ci>(raw);
                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) << c_shamt<Regs>(imm)));
                c.pc += 2;
                            return nullptr;
            }
        };

        struct lwsp {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<3, cimm::lwsp>(raw) << 2;
                load_result<std::uint32_t> m = mem.template load<std::uint32_t>(
                    address_of(c, 2, static_cast<std::int32_t>(imm)));
                if (m.err) [[unlikely]]
                    return std::move(m.err);
                c.x.st(rd, sext_to<Regs>(m.value));
                c.pc += 2;
                return nullptr;
            }
        };

        struct swsp {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::swsp>(raw) << 2;
if (auto e = store_mem(mem, io,
                                       address_of(c, 2, static_cast<std::int32_t>(imm)),
                                       static_cast<std::uint32_t>(c.x.ld(rs2)))) [[unlikely]]
                    return e;
                c.pc += 2;
                return nullptr;
            }
        };

        /// Q2 funct3=4：inst[12] 与 rs2 一起区分 JR / MV / EBREAK / JALR / ADD
        struct stack {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint8_t rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const bool         b12 = field_of<cbits::bit12>(raw) != 0;

                if (!b12) {
                    if (rs2 == 0) { // C.JR
                        xreg_t<Regs> target = c.x.ld(rd);
                        cvm::detail::bits::insert_bits<xreg_t<Regs>, xreg_t<Regs>, cvm::detail::bits::bit_span{0, 1}>(
                            target, xreg_t<Regs>{0});
                        c.pc = target;
                    } else { // C.MV
                        c.x.st(rd, c.x.ld(rs2));
                        c.pc += 2;
                    }
                    return nullptr;
                }

                if (rs2 == 0) {
                    // C.EBREAK 与 32 位 EBREAK 同一种陷入，只是长度为 2
                    if (rd == 0)
                        return make_trap(
                            environment_call{environment_call::type::ebreak, raw, 2});
                    // C.JALR
                    const xreg_t<Regs> target = c.x.ld(rd);
                    c.x.st(1, static_cast<xreg_t<Regs>>(c.pc + 2));
                    c.pc = target;
                    return nullptr;
                }

                c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + c.x.ld(rs2)));
                c.pc += 2;
                            return nullptr;
            }
        };

    } // namespace rv32i_c

    // ================================================================ 指令表

    /// RV32I 基础指令
    inline constexpr auto rv32i_set = merge(
        register_function<rv32i::addi, inst_info{0x13, 0x0, any}>(),
        register_function<rv32i::slti, inst_info{0x13, 0x2, any}>(),
        register_function<rv32i::sltiu, inst_info{0x13, 0x3, any}>(),
        register_function<rv32i::xori, inst_info{0x13, 0x4, any}>(),
        register_function<rv32i::ori, inst_info{0x13, 0x6, any}>(),
        register_function<rv32i::andi, inst_info{0x13, 0x7, any}>(),
        // RV32 的移位量 5 位，funct7 固定，可直接按 funct7 精确注册
        register_function<rv32i::slli, inst_info{0x13, 0x1, 0x00}>(),
        register_function<rv32i::srli, inst_info{0x13, 0x5, 0x00}>(),
        register_function<rv32i::srai, inst_info{0x13, 0x5, 0x20}>(),

        register_function<rv32i::add, inst_info{0x33, 0x0, 0x00}>(),
        register_function<rv32i::sub, inst_info{0x33, 0x0, 0x20}>(),
        register_function<rv32i::sll, inst_info{0x33, 0x1, 0x00}>(),
        register_function<rv32i::slt, inst_info{0x33, 0x2, 0x00}>(),
        register_function<rv32i::sltu, inst_info{0x33, 0x3, 0x00}>(),
        register_function<rv32i::xor_, inst_info{0x33, 0x4, 0x00}>(),
        register_function<rv32i::srl, inst_info{0x33, 0x5, 0x00}>(),
        register_function<rv32i::sra, inst_info{0x33, 0x5, 0x20}>(),
        register_function<rv32i::or_, inst_info{0x33, 0x6, 0x00}>(),
        register_function<rv32i::and_, inst_info{0x33, 0x7, 0x00}>(),

        register_function<rv32i::lui, inst_info{0x37, any, any}>(),
        register_function<rv32i::auipc, inst_info{0x17, any, any}>(),
        register_function<rv32i::jal, inst_info{0x6F, any, any}>(),
        register_function<rv32i::jalr, inst_info{0x67, 0x0, any}>(),

        register_function<rv32i::beq, inst_info{0x63, 0x0, any}>(),
        register_function<rv32i::bne, inst_info{0x63, 0x1, any}>(),
        register_function<rv32i::blt, inst_info{0x63, 0x4, any}>(),
        register_function<rv32i::bge, inst_info{0x63, 0x5, any}>(),
        register_function<rv32i::bltu, inst_info{0x63, 0x6, any}>(),
        register_function<rv32i::bgeu, inst_info{0x63, 0x7, any}>(),

        register_function<rv32i::lb, inst_info{0x03, 0x0, any}>(),
        register_function<rv32i::lh, inst_info{0x03, 0x1, any}>(),
        register_function<rv32i::lw, inst_info{0x03, 0x2, any}>(),
        register_function<rv32i::lbu, inst_info{0x03, 0x4, any}>(),
        register_function<rv32i::lhu, inst_info{0x03, 0x5, any}>(),

        register_function<rv32i::sb, inst_info{0x23, 0x0, any}>(),
        register_function<rv32i::sh, inst_info{0x23, 0x1, any}>(),
        register_function<rv32i::sw, inst_info{0x23, 0x2, any}>(),

        register_function<rv32i::fence, inst_info{0x0F, 0x0, any}>(),
        register_function<rv32i::env, inst_info{0x73, 0x0, 0x00}>());

    /// RV32C 的整数部分；浮点压缩访存由 f.hpp / d.hpp 在启用 C 时并入
    inline constexpr auto rv32i_c_set = merge(
        register_function<rv32i_c::addi4spn, inst_info{0x00, 0x0, any}>(),
        register_function<rv32i_c::lw, inst_info{0x00, 0x2, any}>(),
        register_function<rv32i_c::sw, inst_info{0x00, 0x6, any}>(),

        register_function<rv32i_c::addi, inst_info{0x01, 0x0, any}>(),
        register_function<rv32i_c::jal, inst_info{0x01, 0x1, any}>(),
        register_function<rv32i_c::li, inst_info{0x01, 0x2, any}>(),
        register_function<rv32i_c::addi16sp_lui, inst_info{0x01, 0x3, any}>(),
        register_function<rv32i_c::shift_logic, inst_info{0x01, 0x4, any}>(),
        register_function<rv32i_c::j, inst_info{0x01, 0x5, any}>(),
        register_function<rv32i_c::beqz, inst_info{0x01, 0x6, any}>(),
        register_function<rv32i_c::bnez, inst_info{0x01, 0x7, any}>(),

        register_function<rv32i_c::slli, inst_info{0x02, 0x0, any}>(),
        register_function<rv32i_c::lwsp, inst_info{0x02, 0x2, any}>(),
        register_function<rv32i_c::stack, inst_info{0x02, 0x4, any}>(),
        register_function<rv32i_c::swsp, inst_info{0x02, 0x6, any}>());

    /// 基础表；压缩指令不在这里，见下面的 compressed_set
    template <>
    struct inst_set_of<::cvm::isa::rv32i> {
        static constexpr auto value = rv32i_set;
    };

    /// vcpu<rv32i, isa::c> 时挂上的压缩指令表
    template <>
    struct compressed_set<32> {
        static constexpr auto value = rv32i_c_set;
    };

} // namespace cvm::detail::exec
