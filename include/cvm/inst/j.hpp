#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// J 型：无条件跳转 jal；立即数仅 imm[20:1]
    struct J {
        static constexpr tools::bit_span imm_19_12 = {12, 20};
        static constexpr tools::bit_span imm_11    = {20, 21};
        static constexpr tools::bit_span imm_10_1  = {21, 31};
        static constexpr tools::bit_span imm_20    = {31, 32};

        static constexpr std::array<tools::bit_span, 2> spans = {
            bits::opcode,
            bits::rd};

        static constexpr std::array<tools::bit_span, 4> imm_inst = {
            imm_10_1,
            imm_11,
            imm_19_12,
            imm_20};

        static constexpr std::array<tools::bit_span, 4> imm_value = {
            tools::bit_span{1, 11},
            tools::bit_span{11, 12},
            tools::bit_span{12, 20},
            tools::bit_span{20, 21}};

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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                detail::simm<21>(detail::gather<4, imm_inst, imm_value>(inst))};
        }
    };
} // namespace cvm::inst
