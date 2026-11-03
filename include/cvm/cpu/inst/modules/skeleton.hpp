#pragma once

/// 跨扩展共用的实现原语：类型推导、字段提取、地址计算、各格式的执行骨架，
/// 以及 C 扩展的立即数位段。
/// **这里不含任何指令定义**——每条指令都属于它所在的扩展文件（modules/<扩展>.hpp）。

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

    /// R 型 32 位运算：算完低 32 位再符号扩展回 xlen
    template <class Regs, class Op>
    void exec_rw(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, sext_to<Regs>(op(static_cast<std::uint32_t>(c.x.ld(d.rs1)),
                                      static_cast<std::uint32_t>(c.x.ld(d.rs2)))));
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

    /// I 型移位的移位量：imm 低位，高位属 funct6 / funct7
    template <class Regs>
    constexpr std::uint32_t imm_shamt(std::int32_t imm) noexcept {
        return tools::extract_bits<std::int32_t,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(imm);
    }

    /// *W 的移位量固定 5 位，与 xlen 无关
    template <class Regs>
    constexpr std::uint32_t shamt_w(const Regs& c, std::uint8_t rs2) noexcept {
        return tools::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   tools::bit_span{0, 5}>(c.x.ld(rs2));
    }

    /// *W 的立即数移位量
    constexpr std::uint32_t imm_shamt_w(std::int32_t imm) noexcept {
        return tools::extract_bits<std::int32_t, std::uint32_t, tools::bit_span{0, 5}>(imm);
    }

    // ------------------------------------------------------- C 扩展编码段
    // 同一 (quadrant, funct3) 下的多条指令由 handler 内再按 funct2 / funct2b /
    // bit12 区分，这是压缩编码本身的结构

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

} // namespace cvm::cpu::inst
