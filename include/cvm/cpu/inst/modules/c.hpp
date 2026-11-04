#pragma once

/// C 压缩扩展的编码原语：位段、立即数拼接、寄存器编号。
/// 只放两种字宽共用的编码知识，不含指令——指令在 rv32i_c / rv64i_c 里。

#include <array>
#include <cstdint>

#include "cvm/cpu/inst/modules/skeleton.hpp"
#include "cvm/tools/tools.hpp"

namespace cvm::cpu::inst {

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

    /// 压缩指令的三位寄存器字段落在 x8–x15
    constexpr std::uint8_t creg_of(std::uint32_t f) noexcept {
        return static_cast<std::uint8_t>(8 + f);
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

        /// C.FLW / C.FSW（RV32）：uimm = {inst[12:10], inst[6], inst[5], 2'b00}
        inline constexpr std::array<tools::bit_span, 5> flw_fsw = {
            tools::bit_span{6, 7},
            tools::bit_span{10, 11},
            tools::bit_span{11, 12},
            tools::bit_span{12, 13},
            tools::bit_span{5, 6},
        };

        /// C.FLD / C.FSD：uimm = {inst[12:10], inst[6:5], 3'b000}
        inline constexpr std::array<tools::bit_span, 2> fld_fsd = {
            tools::bit_span{10, 13},
            tools::bit_span{5, 7},
        };

        /// C.FLWSP：uimm = {inst[12], inst[6:4], inst[3:2], 2'b00}
        inline constexpr std::array<tools::bit_span, 3> flwsp = {
            tools::bit_span{4, 7},
            tools::bit_span{12, 13},
            tools::bit_span{2, 4},
        };

        /// C.FLDSP：uimm = {inst[12], inst[6:5], inst[4:2], 3'b000}
        inline constexpr std::array<tools::bit_span, 3> fldsp = {
            tools::bit_span{3, 7},
            tools::bit_span{12, 13},
            tools::bit_span{2, 5},
        };

        /// C.FSWSP：uimm = {inst[12:9], inst[8:7], 2'b00}
        inline constexpr std::array<tools::bit_span, 2> fswsp = {
            tools::bit_span{9, 13},
            tools::bit_span{7, 9},
        };

        /// C.FSDSP：uimm = {inst[12:10], inst[9:7], 3'b000}
        inline constexpr std::array<tools::bit_span, 2> fsdsp = {
            tools::bit_span{10, 13},
            tools::bit_span{7, 10},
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
