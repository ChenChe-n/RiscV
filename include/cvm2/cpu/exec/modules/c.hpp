#pragma once

/// 压缩指令的编码原语：位段、立即数拼接、寄存器编号。
/// 只放两种字宽共用的编码知识，一条指令也不放——指令属于基础整数扩展。

#include <array>
#include <cstdint>

#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/core/bits.hpp"

namespace cvm2::detail::exec {

    /// 压缩指令的位段。第二个源寄存器字段比标准格式低得多，所以单列一份
    namespace cbits {
        inline constexpr cvm2::detail::bits::bit_span rdf     = ::cvm2::detail::decode::bits::rd; // inst[11:7]
        inline constexpr cvm2::detail::bits::bit_span rs2f    = {2, 7};                // inst[6:2]
        inline constexpr cvm2::detail::bits::bit_span rd3     = {7, 10};               // inst[9:7]，rd' / rs1'
        inline constexpr cvm2::detail::bits::bit_span rs2_3   = {2, 5};                // inst[4:2]，rs2'
        inline constexpr cvm2::detail::bits::bit_span funct2  = {10, 12};              // inst[11:10]
        inline constexpr cvm2::detail::bits::bit_span funct2b = {5, 7};                // inst[6:5]
        inline constexpr cvm2::detail::bits::bit_span bit12   = {12, 13};
    } // namespace cbits

    /// 压缩指令的三位寄存器字段落在 x8–x15
    constexpr std::uint8_t creg_of(std::uint32_t f) noexcept {
        return static_cast<std::uint8_t>(8 + f);
    }

    // ------------------------------------------------------- 立即数位段
    // 同一象限与功能码下常常挤着好几条指令，处理器内部再按更细的字段区分，
    // 这是压缩编码本身的结构

    namespace cimm {
        /// C.ADDI4SPN 的立即数：结果第 i 位对应规范 nzuimm 的第 i+2 位
        /// （最终立即数 = nzuimm << 2）。规范散布：nzuimm[2]=inst[6]、
        /// nzuimm[3]=inst[5]、nzuimm[5:4]=inst[12:11]、nzuimm[9:6]=inst[10:7]。
        /// 注意前两位来源是交叉的（6 在前 5 在后），写反会让 8 变 4、
        /// 4 变 8——栈帧寻址全错且极难察觉
        inline constexpr std::array<cvm2::detail::bits::bit_span, 4> addi4spn = {
            cvm2::detail::bits::bit_span{6, 7},
            cvm2::detail::bits::bit_span{5, 6},
            cvm2::detail::bits::bit_span{11, 13},
            cvm2::detail::bits::bit_span{7, 11},
        };

        /// C.LW / C.SW 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 5> lw_sw = {
            cvm2::detail::bits::bit_span{6, 7},
            cvm2::detail::bits::bit_span{10, 11},
            cvm2::detail::bits::bit_span{11, 12},
            cvm2::detail::bits::bit_span{12, 13},
            cvm2::detail::bits::bit_span{5, 6},
        };

        /// 五条小立即数指令共用的六位字段
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> ci = {
            cvm2::detail::bits::bit_span{2, 7},
            cvm2::detail::bits::bit_span{12, 13},
        };

        /// C.ADDI16SP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 5> addi16sp = {
            cvm2::detail::bits::bit_span{6, 7},
            cvm2::detail::bits::bit_span{2, 3},
            cvm2::detail::bits::bit_span{5, 6},
            cvm2::detail::bits::bit_span{3, 5},
            cvm2::detail::bits::bit_span{12, 13},
        };

        /// C.BEQZ / C.BNEZ 的偏移
        inline constexpr std::array<cvm2::detail::bits::bit_span, 5> cb = {
            cvm2::detail::bits::bit_span{3, 5},
            cvm2::detail::bits::bit_span{10, 12},
            cvm2::detail::bits::bit_span{2, 3},
            cvm2::detail::bits::bit_span{5, 7},
            cvm2::detail::bits::bit_span{12, 13},
        };

        /// C.J / C.JAL 的偏移
        inline constexpr std::array<cvm2::detail::bits::bit_span, 8> cj = {
            cvm2::detail::bits::bit_span{3, 6},
            cvm2::detail::bits::bit_span{11, 12},
            cvm2::detail::bits::bit_span{2, 3},
            cvm2::detail::bits::bit_span{7, 8},
            cvm2::detail::bits::bit_span{6, 7},
            cvm2::detail::bits::bit_span{9, 11},
            cvm2::detail::bits::bit_span{8, 9},
            cvm2::detail::bits::bit_span{12, 13},
        };

        /// C.LWSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 3> lwsp = {
            cvm2::detail::bits::bit_span{4, 7},
            cvm2::detail::bits::bit_span{12, 13},
            cvm2::detail::bits::bit_span{2, 4},
        };

        /// C.LD / C.SD 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> ld_sd = {
            cvm2::detail::bits::bit_span{10, 13},
            cvm2::detail::bits::bit_span{5, 7},
        };

        /// C.LDSP / C.FLDSP 的立即数。与 C.LWSP 不是同一组位段，低位也有来源
        inline constexpr std::array<cvm2::detail::bits::bit_span, 3> ldsp = {
            cvm2::detail::bits::bit_span{5, 7},
            cvm2::detail::bits::bit_span{12, 13},
            cvm2::detail::bits::bit_span{2, 5},
        };

        /// C.SDSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> sdsp = {
            cvm2::detail::bits::bit_span{10, 13},
            cvm2::detail::bits::bit_span{7, 10},
        };

        /// C.SWSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> swsp = {
            cvm2::detail::bits::bit_span{9, 13},
            cvm2::detail::bits::bit_span{7, 9},
        };

        /// C.FLW / C.FSW 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 5> flw_fsw = {
            cvm2::detail::bits::bit_span{6, 7},
            cvm2::detail::bits::bit_span{10, 11},
            cvm2::detail::bits::bit_span{11, 12},
            cvm2::detail::bits::bit_span{12, 13},
            cvm2::detail::bits::bit_span{5, 6},
        };

        /// C.FLD / C.FSD 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> fld_fsd = {
            cvm2::detail::bits::bit_span{10, 13},
            cvm2::detail::bits::bit_span{5, 7},
        };

        /// C.FLWSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 3> flwsp = {
            cvm2::detail::bits::bit_span{4, 7},
            cvm2::detail::bits::bit_span{12, 13},
            cvm2::detail::bits::bit_span{2, 4},
        };

        /// C.FSWSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> fswsp = {
            cvm2::detail::bits::bit_span{9, 13},
            cvm2::detail::bits::bit_span{7, 9},
        };

        /// C.FSDSP 的立即数
        inline constexpr std::array<cvm2::detail::bits::bit_span, 2> fsdsp = {
            cvm2::detail::bits::bit_span{10, 13},
            cvm2::detail::bits::bit_span{7, 10},
        };
    } // namespace cimm

    /// 按 cimm 的位段顺序拼出立即数，最低段落在结果最低位
    template <std::size_t N, std::array<cvm2::detail::bits::bit_span, N> Spans>
    constexpr std::uint32_t cimm_of(std::uint32_t raw) noexcept {
        return cvm2::detail::bits::select_extract_bits<std::uint32_t, std::uint32_t, N, Spans>(raw);
    }

    /// 压缩移位的移位量：只有 shamt_width 位有效
    template <class Regs>
    constexpr std::uint32_t c_shamt(std::uint32_t v) noexcept {
        return cvm2::detail::bits::extract_bits<std::uint32_t,
                                   std::uint32_t,
                                   cvm2::detail::bits::bit_span{0, shamt_width<Regs>}>(v);
    }

    /// 六位有符号立即数（C.ADDI / C.LI / C.ANDI / C.SLLI 共用）
    constexpr std::int32_t c_simm6(std::uint32_t v) noexcept {
        return cvm2::detail::bits::sign_extend<std::uint32_t, std::int32_t, 6, 32>(v);
    }

} // namespace cvm2::detail::exec
