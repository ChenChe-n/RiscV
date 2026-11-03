#pragma once

/// 各 ISA 扩展共用的指令实现：凡是只依赖 xlen、不依赖具体扩展的指令都在这里。
/// 每个 modules/<扩展>.hpp 只负责挑选哪些指令、挂成什么样的表。

#include <array>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/inst/inst.hpp"
#include "cvm/tools/tools.hpp"
#include "cvm/trap.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

    /// 编码层（R/I/S/B/U/J）别名，避免与本命名空间重名
    namespace enc = ::cvm::inst;

    /// 压缩指令的位段；32 位的 rs2 在 inst[24:20]，压缩在 inst[6:2]，故单列
    namespace cbits {
        inline constexpr tools::bit_span rdf     = ::cvm::inst::bits::rd; // inst[11:7]
        inline constexpr tools::bit_span rs2f    = {2, 7};                // inst[6:2]
        inline constexpr tools::bit_span rd3     = {7, 10};               // inst[9:7]，rd' / rs1'
        inline constexpr tools::bit_span rs2_3   = {2, 5};                // inst[4:2]，rs2'
        inline constexpr tools::bit_span funct2  = {10, 12};              // inst[11:10]
        inline constexpr tools::bit_span funct2b = {5, 7};                // inst[6:5]
        inline constexpr tools::bit_span bit12   = {12, 13};
    } // namespace cbits

    /// 通用寄存器位宽
    template <class Regs>
    inline constexpr std::uint64_t xlen_of = sizeof(xreg_t<Regs>) * 8;

    /// 有符号视图
    template <class Regs>
    using sreg_t = std::make_signed_t<xreg_t<Regs>>;

    /// 移位量的有效位宽：RV32 取 5 位，RV64 取 6 位
    template <class Regs>
    inline constexpr std::uint64_t shamt_width = xlen_of<Regs> > 32 ? 6 : 5;

    /// 取位段
    template <tools::bit_span Span>
    constexpr std::uint32_t field_of(std::uint32_t raw) noexcept {
        return tools::extract_bits<std::uint32_t, std::uint32_t, Span>(raw);
    }

    /// 把 U 类型的值按有符号搬进 xreg
    template <class Regs, class U>
    constexpr xreg_t<Regs> sext_to(U v) noexcept {
        constexpr std::uint64_t src_bits = static_cast<std::uint64_t>(sizeof(U)) * 8;
        return tools::sign_extend<U, xreg_t<Regs>, src_bits, xlen_of<Regs>>(v);
    }

    /// 低位有符号字段左移固定位数；左移在无符号域做，避免负数左移的 UB
    template <std::uint64_t LowBits, std::uint64_t Shift>
    constexpr std::int32_t sext_shl(std::uint32_t v) noexcept {
        const std::int32_t s = tools::sign_extend<std::uint32_t, std::int32_t, LowBits, 32>(v);
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(s) << Shift);
    }

    /// 访存有效地址：rs1 + 符号扩展的 12 位立即数
    template <class Regs>
    constexpr std::uint64_t address_of(const Regs& c, std::uint8_t rs1, std::int32_t imm) noexcept {
        return static_cast<std::uint64_t>(c.x.ld(rs1) + static_cast<xreg_t<Regs>>(imm));
    }

    /// 压缩指令的三位寄存器字段落在 x8–x15
    constexpr std::uint8_t creg_of(std::uint32_t f) noexcept {
        return static_cast<std::uint8_t>(8 + f);
    }

    // ---------------------------------------------------------------- 骨架

    /// I 型算术：op 吃 (rs1, sext(imm))
    template <class Regs, class Op>
    void exec_i(Regs& c, std::uint32_t raw, Op op) {
        const enc::I::decoded d = enc::I::decode(raw);
        c.x.st(d.rd,
               static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), static_cast<xreg_t<Regs>>(d.imm))));
        c.pc += 4;
    }

    /// R 型算术：op 吃 (rs1, rs2)
    template <class Regs, class Op>
    void exec_r(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), c.x.ld(d.rs2))));
        c.pc += 4;
    }

    /// 分支：条件成立则 pc += imm，否则落到下一条
    template <class Regs, class Cond>
    void exec_b(Regs& c, std::uint32_t raw, Cond cond) {
        const enc::B::decoded d = enc::B::decode(raw);
        c.pc = cond(c.x.ld(d.rs1), c.x.ld(d.rs2))
                   ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm))
                   : static_cast<xreg_t<Regs>>(c.pc + 4);
    }

    /// 加载：按 U 的宽度读内存，Sign 决定符号扩展还是零扩展
    template <class Regs, class U, bool Sign>
    void exec_load(Regs& c, vram& mem, std::uint32_t raw) {
        const enc::I::decoded d = enc::I::decode(raw);
        const U               v = mem.load<U>(address_of(c, d.rs1, d.imm));
        if constexpr (Sign)
            c.x.st(d.rd, sext_to<Regs>(v));
        else
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(v));
        c.pc += 4;
    }

    /// 存储：把 rs2 的低位按 U 的宽度写入内存
    template <class Regs, class U>
    void exec_store(Regs& c, vram& mem, std::uint32_t raw) {
        const enc::S::decoded d = enc::S::decode(raw);
        mem.store<U>(address_of(c, d.rs1, d.imm), static_cast<U>(c.x.ld(d.rs2)));
        c.pc += 4;
    }

    /// R 型移位的移位量：取 rs2 寄存器值的低位，C++ 移位量超出位宽是 UB
    template <class Regs>
    constexpr std::uint32_t shift_amount(const Regs& c, std::uint8_t rs2) noexcept {
        return tools::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(c.x.ld(rs2));
    }

    /// I 型移位的移位量：imm 低位，高位属 funct7
    template <class Regs>
    constexpr std::uint32_t imm_shamt(std::int32_t imm) noexcept {
        return tools::extract_bits<std::int32_t,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(imm);
    }

    // ------------------------------------------------------- I 型算术 / 逻辑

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

    /// 立即数按有符号扩展后再按无符号比较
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

    // ------------------------------------------------------------- R 型算术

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
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) << shift_amount<Regs>(c, d.rs2)));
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
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> shift_amount<Regs>(c, d.rs2)));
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

    // ------------------------------------------------- 高位立即数 / 跳转 / 分支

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
            // 规范要求目标地址最低位恒为 0
            tools::insert_bits<xreg_t<Regs>, xreg_t<Regs>, tools::bit_span{0, 1}>(target,
                                                                                  xreg_t<Regs>{0});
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

    // ---------------------------------------------------------------- 访存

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

    // ------------------------------------------------------- 内存序 / 环境

    /// FENCE：单核顺序执行，无需额外动作
    struct fence {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t) {
            c.pc += 4;
        }
    };

    /// FENCE.I：取指与数据共用同一块内存，无需同步指令缓存
    struct fence_i {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t) {
            c.pc += 4;
        }
    };

    /// ecall / ebreak：共用 opcode、funct3、funct7，只能靠 rs2 区分
    /// 陷入机制尚未建立，暂时只推进 pc
    struct env {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t) {
            c.pc += 4;
        }
    };

    // -------------------------------------------------------------- C 扩展
    // 各压缩格式的立即数位段；同一 (quadrant, funct3) 下的多条指令由 handler 内
    // 再按 funct2 / funct2b / bit12 区分，这是压缩编码本身的结构

    namespace cimm {
        /// C.ADDI4SPN：nzuimm = {inst[12:11], inst[10:7], inst[6], inst[5], 2'b00}
        inline constexpr std::array<tools::bit_span, 4> addi4spn = {
            tools::bit_span{5, 6},
            tools::bit_span{6, 7},
            tools::bit_span{11, 13},
            tools::bit_span{7, 11},
        };

        /// C.LW / C.SW：uimm = {inst[12:10], inst[6], inst[5], 2'b00}
        inline constexpr std::array<tools::bit_span, 5> lw_sw = {
            tools::bit_span{6, 7},
            tools::bit_span{10, 11},
            tools::bit_span{11, 12},
            tools::bit_span{12, 13},
            tools::bit_span{5, 6},
        };

        /// C.ADDI / C.LI / C.ANDI / C.SLLI：imm = sext({inst[12], inst[6:2]}, 6)
        inline constexpr std::array<tools::bit_span, 2> ci = {
            tools::bit_span{2, 7},
            tools::bit_span{12, 13},
        };

        /// C.ADDI16SP：nzimm[9]=inst[12]，[8:7]=inst[4:3]，[6]=inst[5]，[5]=inst[2]，[4]=inst[6]
        inline constexpr std::array<tools::bit_span, 5> addi16sp = {
            tools::bit_span{6, 7},
            tools::bit_span{2, 3},
            tools::bit_span{5, 6},
            tools::bit_span{3, 5},
            tools::bit_span{12, 13},
        };

        /// C.BEQZ / C.BNEZ：offset[8]=inst[12]，[4:3]=inst[11:10]，[7:6]=inst[6:5]，
        /// [2:1]=inst[4:3]，[5]=inst[2]
        inline constexpr std::array<tools::bit_span, 5> cb = {
            tools::bit_span{3, 5},
            tools::bit_span{10, 12},
            tools::bit_span{2, 3},
            tools::bit_span{5, 7},
            tools::bit_span{12, 13},
        };

        /// C.J / C.JAL：offset[11]=inst[12]，[4]=inst[11]，[9:8]=inst[10:9]，[10]=inst[8]，
        /// [6]=inst[7]，[7]=inst[6]，[3:1]=inst[5:3]，[5]=inst[2]
        inline constexpr std::array<tools::bit_span, 8> cj = {
            tools::bit_span{3, 6},
            tools::bit_span{11, 12},
            tools::bit_span{2, 3},
            tools::bit_span{7, 8},
            tools::bit_span{6, 7},
            tools::bit_span{9, 11},
            tools::bit_span{8, 9},
            tools::bit_span{12, 13},
        };

        /// C.LWSP：uimm = {inst[12], inst[6:4], inst[3:2], 2'b00}
        inline constexpr std::array<tools::bit_span, 3> lwsp = {
            tools::bit_span{4, 7},
            tools::bit_span{12, 13},
            tools::bit_span{2, 4},
        };

        /// C.LD / C.SD（RV64）：uimm = {inst[12:10], inst[6:5], 3'b000}
        inline constexpr std::array<tools::bit_span, 2> ld_sd = {
            tools::bit_span{10, 13},
            tools::bit_span{5, 7},
        };

        /// C.LDSP（RV64）：位段与 C.LWSP 相同，仅要求 uimm[2:0] 为 0
        inline constexpr std::array<tools::bit_span, 3> ldsp = {
            tools::bit_span{4, 7},
            tools::bit_span{12, 13},
            tools::bit_span{2, 4},
        };

        /// C.SDSP（RV64）：uimm = {inst[12:10], inst[9:7], 3'b000}
        inline constexpr std::array<tools::bit_span, 2> sdsp = {
            tools::bit_span{10, 13},
            tools::bit_span{7, 10},
        };

        /// C.SWSP：uimm = {inst[12:9], inst[8:7], 2'b00}
        inline constexpr std::array<tools::bit_span, 2> swsp = {
            tools::bit_span{9, 13},
            tools::bit_span{7, 9},
        };
    } // namespace cimm

    /// 按 cimm 的位段顺序拼出立即数，最低段落在结果最低位
    template <std::size_t N, std::array<tools::bit_span, N> Spans>
    constexpr std::uint32_t cimm_of(std::uint32_t raw) noexcept {
        return tools::select_extract_bits<std::uint32_t, std::uint32_t, N, Spans>(raw);
    }

    /// 压缩移位的移位量：只有 shamt_width 位有效
    template <class Regs>
    constexpr std::uint32_t c_shamt(std::uint32_t v) noexcept {
        return tools::extract_bits<std::uint32_t,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(v);
    }

    /// 六位有符号立即数（C.ADDI / C.LI / C.ANDI / C.SLLI 共用）
    constexpr std::int32_t c_simm6(std::uint32_t v) noexcept {
        return tools::sign_extend<std::uint32_t, std::int32_t, 6, 32>(v);
    }

    /// C.ADDI4SPN
    struct c_addi4spn {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t  rd  = creg_of(field_of<cbits::rs2_3>(raw));
            const std::uint32_t imm = cimm_of<4, cimm::addi4spn>(raw) << 2;
            c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(2) + static_cast<xreg_t<Regs>>(imm)));
            c.pc += 2;
        }
    };

    /// C.LW：rd' = x8 + inst[4:2]，rs1' = x8 + inst[9:7]
    struct c_lw {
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

    struct c_sw {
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

    /// C.NOP / C.ADDI：rd 为 0 时写操作自行丢弃
    /// C.LD / C.SD：位段与 C.LW / C.SW 相同，仅宽度与 Q0 的 funct3 不同
    struct c_ld {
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

    struct c_sd {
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

    struct c_addi {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
            const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
            c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm)));
            c.pc += 2;
        }
    };

    /// C.JAL：RV32 专有，返回地址写 x1
    struct c_jal {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::int32_t imm = sext_shl<11, 1>(cimm_of<8, cimm::cj>(raw));
            c.x.st(1, static_cast<xreg_t<Regs>>(c.pc + 2));
            c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm));
        }
    };

    /// C.ADDIW：RV64 专有，32 位结果符号扩展
    struct c_addiw {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
            const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
            c.x.st(rd,
                   sext_to<Regs>(static_cast<std::uint32_t>(c.x.ld(rd) +
                                                           static_cast<xreg_t<Regs>>(imm))));
            c.pc += 2;
        }
    };

    struct c_li {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
            const std::int32_t imm = c_simm6(cimm_of<2, cimm::ci>(raw));
            c.x.st(rd, static_cast<xreg_t<Regs>>(imm));
            c.pc += 2;
        }
    };

    /// Q1 funct3=3：rd 为 sp 是 C.ADDI16SP，否则 C.LUI
    struct c_addi16sp_lui {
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
    struct c_shift_logic {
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
        /// inst[12]=0 为 SUB/XOR/OR/AND，=1 为 SUBW/ADDW（仅 RV64，其余保留编码）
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

            if constexpr (xlen_of<Regs> > 32) {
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
            }
            throw illegal_instruction(raw, c.pc);
        }
    };

    struct c_j {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::int32_t imm = sext_shl<11, 1>(cimm_of<8, cimm::cj>(raw));
            c.pc = static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm));
        }
    };

    /// C.BEQZ
    struct c_beqz {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
            const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
            c.pc = c.x.ld(rs1) == 0
                       ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                       : static_cast<xreg_t<Regs>>(c.pc + 2);
        }
    };

    /// C.BNEZ
    struct c_bnez {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rs1 = creg_of(field_of<cbits::rd3>(raw));
            const std::int32_t imm = sext_shl<8, 1>(cimm_of<5, cimm::cb>(raw));
            c.pc = c.x.ld(rs1) != 0
                       ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(imm))
                       : static_cast<xreg_t<Regs>>(c.pc + 2);
        }
    };

    struct c_slli {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
            const std::uint32_t imm = cimm_of<2, cimm::ci>(raw);
            c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) << c_shamt<Regs>(imm)));
            c.pc += 2;
        }
    };

    struct c_lwsp {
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

    struct c_swsp {
        template <class Regs>
        static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
            const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
            const std::uint32_t imm = cimm_of<2, cimm::swsp>(raw) << 2;
            mem.store<std::uint32_t>(address_of(c, 2, static_cast<std::int32_t>(imm)),
                                     static_cast<std::uint32_t>(c.x.ld(rs2)));
            c.pc += 2;
        }
    };

    struct c_ldsp {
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

    struct c_sdsp {
        template <class Regs>
        static void exec(Regs& c, vram& mem, vio&, std::uint32_t raw) {
            const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
            const std::uint32_t imm = cimm_of<2, cimm::sdsp>(raw) << 3;
            mem.store<std::uint64_t>(address_of(c, 2, static_cast<std::int32_t>(imm)),
                                     static_cast<std::uint64_t>(c.x.ld(rs2)));
            c.pc += 2;
        }
    };

    /// Q2 funct3=4：inst[12] 与 rs2 一起区分 JR / MV / EBREAK / JALR / ADD
    struct c_stack {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t  rd  = static_cast<std::uint8_t>(field_of<cbits::rdf>(raw));
            const std::uint8_t  rs2 = static_cast<std::uint8_t>(field_of<cbits::rs2f>(raw));
            const bool          b12 = field_of<cbits::bit12>(raw) != 0;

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

} // namespace cvm::cpu::inst
