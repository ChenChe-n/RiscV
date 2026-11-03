#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// R 型：寄存器-寄存器，如 add / sub
    struct R {
        static constexpr std::array<tools::bit_span, 6> spans = {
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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::field<bits::funct7>(inst)};
        }
    };
} // namespace cvm::inst
