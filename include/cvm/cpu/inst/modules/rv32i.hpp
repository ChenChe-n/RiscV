#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/inst/inst.hpp"
#include "cvm/tools/tools.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

    /// 编码层（R/I/S/B/U/J）别名，避免与本命名空间重名
    namespace enc = ::cvm::inst;

    struct addi {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) + static_cast<xreg_t<Regs>>(d.imm)));
            c.pc += 4;
        }
    };

    struct xori {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) ^ static_cast<xreg_t<Regs>>(d.imm)));
            c.pc += 4;
        }
    };

    struct ori {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) | static_cast<xreg_t<Regs>>(d.imm)));
            c.pc += 4;
        }
    };

    struct andi {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) & static_cast<xreg_t<Regs>>(d.imm)));
            c.pc += 4;
        }
    };

    struct srli {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            // 移位量只取 imm[4:0]，高位是 funct7
            const auto shamt =
                tools::extract_bits<std::int32_t, std::uint32_t, tools::bit_span{0, 5}>(d.imm);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(c.x.ld(d.rs1) >> shamt));
            c.pc += 4;
        }
    };

    struct srai {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const enc::I::decoded d = enc::I::decode(raw);
            using sreg_t            = std::make_signed_t<xreg_t<Regs>>;
            const auto shamt =
                tools::extract_bits<std::int32_t, std::uint32_t, tools::bit_span{0, 5}>(d.imm);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(static_cast<sreg_t>(c.x.ld(d.rs1)) >> shamt));
            c.pc += 4;
        }
    };

    /// R 型算术的公共骨架：rs1 与 rs2 三个字段的取用方式一致
    template <class Regs, class Op>
    void exec_r(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), c.x.ld(d.rs2))));
        c.pc += 4;
    }

    /// R 型移位量：取 rs2 寄存器值的低 5 位（C++ 移位量超出位宽是 UB，规范也要求只取低 5 位）
    template <class Regs>
    std::uint32_t shift_amount(Regs& c, std::uint8_t rs2) {
        return tools::extract_bits<xreg_t<Regs>, std::uint32_t, tools::bit_span{0, 5}>(c.x.ld(rs2));
    }

    struct add {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                return a + b;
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
            using sreg_t            = std::make_signed_t<xreg_t<Regs>>;
            c.x.st(d.rd,
                   static_cast<xreg_t<Regs>>(static_cast<sreg_t>(c.x.ld(d.rs1)) >>
                                             shift_amount<Regs>(c, d.rs2)));
            c.pc += 4;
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

    struct slt {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            using sreg_t = std::make_signed_t<xreg_t<Regs>>;
            exec_r<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                return static_cast<xreg_t<Regs>>(static_cast<sreg_t>(a) < static_cast<sreg_t>(b));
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

    /// 分支的公共骨架：条件成立则 pc += imm，否则落到下一条
    template <class Regs, class Cond>
    void exec_b(Regs& c, std::uint32_t raw, Cond cond) {
        const enc::B::decoded d = enc::B::decode(raw);
        c.pc                    = cond(c.x.ld(d.rs1), c.x.ld(d.rs2))
                                      ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm))
                                      : static_cast<xreg_t<Regs>>(c.pc + 4);
    }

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
            using sreg_t = std::make_signed_t<xreg_t<Regs>>;
            exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                return static_cast<sreg_t>(a) < static_cast<sreg_t>(b);
            });
        }
    };

    struct bge {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            using sreg_t = std::make_signed_t<xreg_t<Regs>>;
            exec_b<Regs>(c, raw, [](xreg_t<Regs> a, xreg_t<Regs> b) {
                return static_cast<sreg_t>(a) >= static_cast<sreg_t>(b);
            });
        }
    };

    /// c.addi 的立即数：inst[12] 是符号位，inst[6:2] 是 imm[4:0]
    inline constexpr std::array<tools::bit_span, 2> c_addi_imm = {tools::bit_span{2, 7},
                                                                  tools::bit_span{12, 13}};

    /// c.addi：rd = inst[11:7]，imm = sext(inst[12|6:2], 6)
    struct c_addi {
        template <class Regs>
        static void exec(Regs& c, vram&, vio&, std::uint32_t raw) {
            const std::uint8_t rd =
                tools::extract_bits<std::uint32_t, std::uint8_t, ::cvm::inst::bits::rd>(raw);
            const std::uint32_t bits =
                tools::select_extract_bits<std::uint32_t, std::uint32_t, 2, c_addi_imm>(raw);
            const std::int32_t imm = tools::sign_extend<std::uint32_t, std::int32_t, 6, 32>(bits);

            c.x.st(rd, static_cast<xreg_t<Regs>>(c.x.ld(rd) + static_cast<xreg_t<Regs>>(imm)));
            c.pc += 2;
        }
    };

    /// RV32I 起步集合（不含访存与 CSR，暂未涉及内存模型）
    inline constexpr auto rv32i = merge(
        // I 型算术
        register_function<addi, inst_info{0x13, 0x0, any}>(),
        register_function<xori, inst_info{0x13, 0x4, any}>(),
        register_function<ori, inst_info{0x13, 0x6, any}>(),
        register_function<andi, inst_info{0x13, 0x7, any}>(),
        register_function<srli, inst_info{0x13, 0x5, 0x00}>(),
        register_function<srai, inst_info{0x13, 0x5, 0x20}>(),
        // R 型算术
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
        // 高位立即数 / 跳转 / 分支
        register_function<lui, inst_info{0x37, any, any}>(),
        register_function<auipc, inst_info{0x17, any, any}>(),
        register_function<jal, inst_info{0x6F, any, any}>(),
        register_function<jalr, inst_info{0x67, 0x0, any}>(),
        register_function<beq, inst_info{0x63, 0x0, any}>(),
        register_function<bne, inst_info{0x63, 0x1, any}>(),
        register_function<blt, inst_info{0x63, 0x4, any}>(),
        register_function<bge, inst_info{0x63, 0x5, any}>(),
        // C 扩展
        register_function<c_addi, inst_info{0x01, 0x0, any}>());

    /// 把 rv32i 的指令集合挂到 ISA 标签上，供 make_inst_map 取用
    template <>
    struct inst_set_of<::cvm::detail::isa::rv32i> {
        static constexpr auto value = rv32i;
    };

} // namespace cvm::cpu::inst
