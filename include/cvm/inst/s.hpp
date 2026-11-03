#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// S 型：store，如 sb / sh / sw
    struct S {
        static constexpr tools::bit_span imm_lo = {7, 12};
        static constexpr tools::bit_span imm_hi = {25, 32};

        static constexpr std::array<tools::bit_span, 4> spans = {
            bits::opcode,
            bits::funct3,
            bits::rs1,
            bits::rs2};

        static constexpr std::array<tools::bit_span, 2> imm_inst  = {imm_lo, imm_hi};
        static constexpr std::array<tools::bit_span, 2> imm_value = {
            tools::bit_span{0, 5},
            tools::bit_span{5, 12}};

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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::funct3>(inst),
                detail::field<bits::rs1>(inst),
                detail::field<bits::rs2>(inst),
                detail::simm<12>(detail::gather<2, imm_inst, imm_value>(inst))};
        }
    };
} // namespace cvm::inst
