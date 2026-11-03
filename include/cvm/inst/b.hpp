#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// B 型：条件分支，如 beq / bne / blt / bge；立即数仅 imm[12:1]
    struct B {
        static constexpr tools::bit_span imm_11   = {7, 8};
        static constexpr tools::bit_span imm_4_1  = {8, 12};
        static constexpr tools::bit_span imm_10_5 = {25, 31};
        static constexpr tools::bit_span imm_12   = {31, 32};

        static constexpr std::array<tools::bit_span, 4> spans = {
            bits::opcode,
            bits::funct3,
            bits::rs1,
            bits::rs2};

        static constexpr std::array<tools::bit_span, 4> imm_inst = {
            imm_4_1,
            imm_10_5,
            imm_11,
            imm_12};

        static constexpr std::array<tools::bit_span, 4> imm_value = {
            tools::bit_span{1, 5},
            tools::bit_span{5, 11},
            tools::bit_span{11, 12},
            tools::bit_span{12, 13}};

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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::simm<13>(detail::gather<4, imm_inst, imm_value>(inst))};
        }
    };
} // namespace cvm::inst
