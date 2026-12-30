#pragma once

/// 指令编码层：RV32I 六种基础格式与立即数落位。
/// 立即数落位由 imm_inst[] / imm_value[] 成对描述；B / J 的值段从 bit1 起，
/// 恒 0 的 bit0 不做映射。本层只认 32 位指令字，不认识寄存器与内存。

#include <array>
#include <cstdint>

#include "cvm2/core/port.hpp"
#include "cvm2/core/bits.hpp"

namespace cvm2::detail::decode {

    /// 六种格式共用的字段位置
    namespace bits {
        inline constexpr cvm2::detail::bits::bit_span opcode = {0, 7};
        inline constexpr cvm2::detail::bits::bit_span rd     = {7, 12};
        inline constexpr cvm2::detail::bits::bit_span funct3 = {12, 15};
        inline constexpr cvm2::detail::bits::bit_span rs1    = {15, 20};
        inline constexpr cvm2::detail::bits::bit_span rs2    = {20, 25};
        inline constexpr cvm2::detail::bits::bit_span funct7 = {25, 32};
    } // namespace bits

    namespace detail {

        /// 取位段为无符号小整数
        template <cvm2::detail::bits::bit_span Span>
        CVM_FORCE_INLINE constexpr std::uint8_t field(std::uint32_t inst) noexcept {
            return cvm2::detail::bits::extract_bits<std::uint32_t, std::uint8_t, Span>(inst);
        }

        /// 非立即数字段按 spans 落位，拼成指令字
        template <std::size_t N, std::array<cvm2::detail::bits::bit_span, N> Spans>
        CVM_FORCE_INLINE constexpr std::uint32_t scatter(std::array<std::uint32_t, N> values) noexcept {
            std::uint32_t inst = 0;
            cvm2::detail::bits::select_insert_bits<std::uint32_t, std::uint32_t, N, Spans>(inst, values);
            return inst;
        }

        /// 从指令字按成对位段拼出立即数
        template <std::size_t N, std::array<cvm2::detail::bits::bit_span, N> Src, std::array<cvm2::detail::bits::bit_span, N> Dst>
        CVM_FORCE_INLINE constexpr std::uint32_t gather(std::uint32_t inst) noexcept {
            return cvm2::detail::bits::remap_bits<std::uint32_t, std::uint32_t, N, Src, Dst>(inst);
        }

        /// 立即数按成对位段落位到指令字
        template <std::size_t N, std::array<cvm2::detail::bits::bit_span, N> Src, std::array<cvm2::detail::bits::bit_span, N> Dst>
        CVM_FORCE_INLINE constexpr std::uint32_t place_imm(std::uint32_t inst, std::uint32_t imm) noexcept {
            cvm2::detail::bits::remap_bits<std::uint32_t, std::uint32_t, N, Src, Dst>(inst, imm);
            return inst;
        }

        /// 立即数符号扩展
        template <std::size_t Width>
        CVM_FORCE_INLINE constexpr std::int32_t simm(std::uint32_t bits) noexcept {
            return cvm2::detail::bits::sign_extend<std::uint32_t, std::int32_t, Width, 32>(bits);
        }
    } // namespace detail

    /// I 型：立即数运算 / 访存 / jalr，如 addi / lw / jalr
    struct I {
        static constexpr cvm2::detail::bits::bit_span imm = {20, 32};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> spans = {
            bits::opcode,
            bits::rd,
            bits::funct3,
            bits::rs1};

        static constexpr std::array<cvm2::detail::bits::bit_span, 1> imm_inst  = {imm};
        static constexpr std::array<cvm2::detail::bits::bit_span, 1> imm_value = {cvm2::detail::bits::bit_span{0, 12}};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t rd;
            std::uint8_t funct3;
            std::uint8_t rs1;
            std::int32_t imm;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t rd,
                                              std::uint8_t funct3,
                                              std::uint8_t rs1,
                                              std::int32_t imm) noexcept {
            const std::uint32_t inst = detail::scatter<4, spans>({opcode, rd, funct3, rs1});
            return detail::place_imm<1, imm_value, imm_inst>(inst, static_cast<std::uint32_t>(imm));
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::simm<12>(detail::gather<1, imm_inst, imm_value>(inst))};
        }
    };

    /// R 型：寄存器-寄存器，如 add / sub
    struct R {
        static constexpr std::array<cvm2::detail::bits::bit_span, 6> spans = {
            bits::opcode,
            bits::rd,
            bits::funct3,
            bits::rs1,
            bits::rs2,
            bits::funct7};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t rd;
            std::uint8_t funct3;
            std::uint8_t rs1;
            std::uint8_t rs2;
            std::uint8_t funct7;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t rd,
                                              std::uint8_t funct3,
                                              std::uint8_t rs1,
                                              std::uint8_t rs2,
                                              std::uint8_t funct7) noexcept {
            return detail::scatter<6, spans>({opcode, rd, funct3, rs1, rs2, funct7});
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::field<bits::funct7>(inst)};
        }
    };

    /// S 型：store，如 sb / sh / sw
    struct S {
        static constexpr cvm2::detail::bits::bit_span imm_lo = {7, 12};
        static constexpr cvm2::detail::bits::bit_span imm_hi = {25, 32};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> spans = {
            bits::opcode,
            bits::funct3,
            bits::rs1,
            bits::rs2};

        static constexpr std::array<cvm2::detail::bits::bit_span, 2> imm_inst  = {imm_lo, imm_hi};
        static constexpr std::array<cvm2::detail::bits::bit_span, 2> imm_value = {
            cvm2::detail::bits::bit_span{0, 5},
            cvm2::detail::bits::bit_span{5, 12}};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t funct3;
            std::uint8_t rs1;
            std::uint8_t rs2;
            std::int32_t imm;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t funct3,
                                              std::uint8_t rs1,
                                              std::uint8_t rs2,
                                              std::int32_t imm) noexcept {
            const std::uint32_t inst = detail::scatter<4, spans>({opcode, funct3, rs1, rs2});
            return detail::place_imm<2, imm_value, imm_inst>(inst, static_cast<std::uint32_t>(imm));
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::simm<12>(detail::gather<2, imm_inst, imm_value>(inst))};
        }
    };

    /// B 型：条件分支，如 beq / bne / blt / bge；立即数仅 imm[12:1]
    struct B {
        static constexpr cvm2::detail::bits::bit_span imm_11   = {7, 8};
        static constexpr cvm2::detail::bits::bit_span imm_4_1  = {8, 12};
        static constexpr cvm2::detail::bits::bit_span imm_10_5 = {25, 31};
        static constexpr cvm2::detail::bits::bit_span imm_12   = {31, 32};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> spans = {
            bits::opcode,
            bits::funct3,
            bits::rs1,
            bits::rs2};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> imm_inst = {
            imm_4_1,
            imm_10_5,
            imm_11,
            imm_12};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> imm_value = {
            cvm2::detail::bits::bit_span{1, 5},
            cvm2::detail::bits::bit_span{5, 11},
            cvm2::detail::bits::bit_span{11, 12},
            cvm2::detail::bits::bit_span{12, 13}};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t funct3;
            std::uint8_t rs1;
            std::uint8_t rs2;
            std::int32_t imm;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t funct3,
                                              std::uint8_t rs1,
                                              std::uint8_t rs2,
                                              std::int32_t imm) noexcept {
            const std::uint32_t inst = detail::scatter<4, spans>({opcode, funct3, rs1, rs2});
            return detail::place_imm<4, imm_value, imm_inst>(inst, static_cast<std::uint32_t>(imm));
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::simm<13>(detail::gather<4, imm_inst, imm_value>(inst))};
        }
    };

    /// U 型：高位立即数，如 lui / auipc；以完整 32 位立即数进出
    struct U {
        static constexpr cvm2::detail::bits::bit_span imm = {12, 32};

        static constexpr std::array<cvm2::detail::bits::bit_span, 2> spans = {
            bits::opcode,
            bits::rd};

        static constexpr std::array<cvm2::detail::bits::bit_span, 1> imm_inst  = {imm};
        static constexpr std::array<cvm2::detail::bits::bit_span, 1> imm_value = {cvm2::detail::bits::bit_span{12, 32}};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t rd;
            std::int32_t imm;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t rd,
                                              std::int32_t imm) noexcept {
            const std::uint32_t inst = detail::scatter<2, spans>({opcode, rd});
            return detail::place_imm<1, imm_value, imm_inst>(inst, static_cast<std::uint32_t>(imm));
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                static_cast<std::int32_t>(detail::gather<1, imm_inst, imm_value>(inst))};
        }
    };

    /// J 型：无条件跳转 jal；立即数仅 imm[20:1]
    struct J {
        static constexpr cvm2::detail::bits::bit_span imm_19_12 = {12, 20};
        static constexpr cvm2::detail::bits::bit_span imm_11    = {20, 21};
        static constexpr cvm2::detail::bits::bit_span imm_10_1  = {21, 31};
        static constexpr cvm2::detail::bits::bit_span imm_20    = {31, 32};

        static constexpr std::array<cvm2::detail::bits::bit_span, 2> spans = {
            bits::opcode,
            bits::rd};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> imm_inst = {
            imm_10_1,
            imm_11,
            imm_19_12,
            imm_20};

        static constexpr std::array<cvm2::detail::bits::bit_span, 4> imm_value = {
            cvm2::detail::bits::bit_span{1, 11},
            cvm2::detail::bits::bit_span{11, 12},
            cvm2::detail::bits::bit_span{12, 20},
            cvm2::detail::bits::bit_span{20, 21}};

        struct decoded {
            std::uint8_t opcode;
            std::uint8_t rd;
            std::int32_t imm;
        };

        static constexpr std::uint32_t encode(std::uint8_t opcode,
                                              std::uint8_t rd,
                                              std::int32_t imm) noexcept {
            const std::uint32_t inst = detail::scatter<2, spans>({opcode, rd});
            return detail::place_imm<4, imm_value, imm_inst>(inst, static_cast<std::uint32_t>(imm));
        }

        static CVM_FORCE_INLINE constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::simm<21>(detail::gather<4, imm_inst, imm_value>(inst))};
        }
    };

} // namespace cvm2::detail::decode
