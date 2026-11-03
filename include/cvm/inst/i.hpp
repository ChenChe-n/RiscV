#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// I 型：立即数运算 / 访存 / jalr，如 addi / lw / jalr
    struct I {
        static constexpr tools::bit_span imm = {20, 32};

        static constexpr std::array<tools::bit_span, 4> spans = {
            bits::opcode,
            bits::rd,
            bits::funct3,
            bits::rs1};

        static constexpr std::array<tools::bit_span, 1> imm_inst  = {imm};
        static constexpr std::array<tools::bit_span, 1> imm_value = {tools::bit_span{0, 12}};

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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::simm<12>(detail::gather<1, imm_inst, imm_value>(inst))};
        }
    };
} // namespace cvm::inst
