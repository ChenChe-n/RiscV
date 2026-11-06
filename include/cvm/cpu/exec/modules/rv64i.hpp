#pragma once

/// 64 位基础整数指令，以及它对应的压缩指令。
/// 与 32 位同构的部分复用同一份实现，行为差异由位宽在实例化时决定；
/// 这里只写 64 位特有的指令与压缩编码位置。
/// 注册表各自独立——共享的是实现，不是指令表的归属。

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/exec/modules/c.hpp"
#include "cvm/cpu/exec/modules/rv32i.hpp"
#include "cvm/cpu/exec/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::detail::exec {

    // ================================================================ RV64I

    namespace rv64i {

        // ---------------------------------- 与 RV32I 完全同构，直接引用

        using rv32i::addi;
        using rv32i::slti;
        using rv32i::sltiu;
        using rv32i::xori;
        using rv32i::ori;
        using rv32i::andi;
        using rv32i::slli;
        using rv32i::srli;
        using rv32i::srai;

        using rv32i::add;
        using rv32i::sub;
        using rv32i::sll;
        using rv32i::slt;
        using rv32i::sltu;
        using rv32i::xor_;
        using rv32i::srl;
        using rv32i::sra;
        using rv32i::or_;
        using rv32i::and_;

        using rv32i::lui;
        using rv32i::auipc;
        using rv32i::jal;
        using rv32i::jalr;

        using rv32i::beq;
        using rv32i::bne;
        using rv32i::blt;
        using rv32i::bge;
        using rv32i::bltu;
        using rv32i::bgeu;

        using rv32i::lb;
        using rv32i::lh;
        using rv32i::lw;
        using rv32i::lbu;
        using rv32i::lhu;

        using rv32i::sb;
        using rv32i::sh;
        using rv32i::sw;

        using rv32i::fence;
        using rv32i::env;

        // ------------------------------------------ *W：只保留低 32 位

        /// 立即数形式
        struct addiw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1) +
                                                                static_cast<xreg_t<Regs>>(d.imm))));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct slliw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) <<
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct srliw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) >>
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct sraiw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::I::decoded d = enc::I::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::int32_t>(c.x.ld(d.rs1)) >>
                                     imm_shamt_w(d.imm)));
                c.pc += 4;
                            return nullptr;
            }
        };

        /// 寄存器形式
        struct addw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, [](std::uint32_t a, std::uint32_t b) {
                    return a + b;
                });
                            return nullptr;
            }
        };

        struct subw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                exec_rw<Regs>(c, raw, [](std::uint32_t a, std::uint32_t b) {
                    return a - b;
                });
                            return nullptr;
            }
        };

        struct sllw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1))
                                     << shamt_w<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct srlw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(d.rs1)) >>
                                     shamt_w<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        struct sraw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const enc::R::decoded d = enc::R::decode(raw);
                c.x.st(d.rd,
                       sext_to<Regs>(static_cast<std::int32_t>(c.x.ld(d.rs1)) >>
                                     shamt_w<Regs>(c, d.rs2)));
                c.pc += 4;
                            return nullptr;
            }
        };

        // ------------------------------------------------------- 宽访存

        struct ld {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint64_t, true>(c, mem, raw);
            }
        };

        struct sd {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                return exec_store<Regs, std::uint64_t>(c, mem, io, raw);
            }
        };

        /// 32 位加载后零扩展，与 lw 的区别只在这里
        struct lwu {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                return exec_load<Regs, std::uint32_t, false>(c, mem, raw);
            }
        };

    } // namespace rv64i

    // ================================================================ RV64C

    namespace rv64i_c {

        // ---------------------------------- 与 RV32C 完全同构，直接引用

        using rv32i_c::addi4spn;
        using rv32i_c::lw;
        using rv32i_c::sw;
        using rv32i_c::addi;
        using rv32i_c::li;
        using rv32i_c::addi16sp_lui;
        using rv32i_c::j;
        using rv32i_c::beqz;
        using rv32i_c::bnez;
        using rv32i_c::slli;
        using rv32i_c::lwsp;
        using rv32i_c::swsp;
        using rv32i_c::stack;

        /// 位段与 C.LW 相同，仅宽度与 Q0 的 funct3 不同
        struct ld {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ld_sd>(raw) << 3;
                load_result<std::uint64_t> m = mem.template load<std::uint64_t>(
                    address_of(c, rs1, static_cast<std::int32_t>(imm)));
                if (m.err) [[unlikely]]
                    return std::move(m.err);
                c.x.st(rd, static_cast<xreg_t<Regs>>(m.value));
                c.pc += 2;
                            return nullptr;
            }
        };

        struct sd {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const std::uint8_t  rs1 = creg_of(field_of<cbits::rd3>(raw));
                const std::uint8_t  rs2 = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::ld_sd>(raw) << 3;
if (auto e = store_mem(mem, io,
                                       address_of(c, rs1, static_cast<std::int32_t>(imm)),
                                       static_cast<std::uint64_t>(c.x.ld(rs2)))) [[unlikely]]
                    return e;
                c.pc += 2;
                return nullptr;
            }
        };

        /// C.ADDIW：32 位结果符号扩展，rd 不得为 x0（RV32 的同一编码位置是 C.JAL）
        struct addiw {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t raw) {
                const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
                c.x.st(rd,
                       sext_to<Regs>(
                           static_cast<std::uint32_t>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm))));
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
            /// inst[12]=0 为 SUB/XOR/OR/AND，=1 为 SUBW/ADDW
            template <class Regs>
            static trap_ptr exec_arith(Regs& c, std::uint32_t raw, std::uint8_t rd) {
                const std::uint8_t  rs2  = creg_of(field_of<cbits::rs2_3>(raw));
                const std::uint32_t f2b  = field_of<cbits::funct2b>(raw);
                const bool          wide = field_of<cbits::bit12>(raw) != 0;

                if (!wide) {
                    switch (f2b) {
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

                if (f2b == 0) {
                    c.x.st(rd,
                           sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(rd) - c.x.ld(rs2))));
                    return nullptr;
                }
                if (f2b == 1) {
                    c.x.st(rd,
                           sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(rd) + c.x.ld(rs2))));
                    return nullptr;
                }
                return make_trap(illegal_instruction{raw});
            }
        };

        /// 立即数与 C.FLDSP 同构：6 位 uimm 按 8 缩放
        struct ldsp {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
                const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
                const std::uint32_t imm = cimm_of<3, cimm::ldsp>(raw) << 3;
                load_result<std::uint64_t> m = mem.template load<std::uint64_t>(
                    address_of(c, 2, static_cast<std::int32_t>(imm)));
                if (m.err) [[unlikely]]
                    return std::move(m.err);
                c.x.st(rd, static_cast<xreg_t<Regs>>(m.value));
                c.pc += 2;
                            return nullptr;
            }
        };

        struct sdsp {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
                const std::uint32_t imm = cimm_of<2, cimm::sdsp>(raw) << 3;
if (auto e = store_mem(mem, io,
                                       address_of(c, 2, static_cast<std::int32_t>(imm)),
                                       static_cast<std::uint64_t>(c.x.ld(rs2)))) [[unlikely]]
                    return e;
                c.pc += 2;
                return nullptr;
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

    /// 基础表；压缩指令不在这里，见下面的 compressed_set
    template <>
    struct inst_set_of<::cvm::isa::rv64i> {
        static constexpr auto value = rv64i_set;
    };

    /// vcpu<rv64i, isa::c> 时挂上的压缩指令表
    template <>
    struct compressed_set<64> {
        static constexpr auto value = rv64i_c_set;
    };

} // namespace cvm::detail::exec
