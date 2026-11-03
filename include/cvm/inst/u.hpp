#pragma once

#include <array>
#include <cstdint>

#include "cvm/inst/core.hpp"

namespace cvm::inst {

    /// U 型：高位立即数，如 lui / auipc；以完整 32 位立即数进出
    struct U {
        static constexpr tools::bit_span imm = {12, 32};

        static constexpr std::array<tools::bit_span, 2> spans = {
            bits::opcode,
            bits::rd};

        static constexpr std::array<tools::bit_span, 1> imm_inst  = {imm};
        static constexpr std::array<tools::bit_span, 1> imm_value = {tools::bit_span{12, 32}};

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

        static constexpr decoded decode(std::uint32_t inst) noexcept {
            return {
                detail::field<bits::opcode>(inst),
                detail::field<bits::rd>(inst),
                static_cast<std::int32_t>(detail::gather<1, imm_inst, imm_value>(inst))};
        }
    };
} // namespace cvm::inst
