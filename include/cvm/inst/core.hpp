#pragma once

#include <array>
#include <cstdint>

#include "cvm/tools/tools.hpp"

namespace cvm::inst {

    /// 六种格式共用的字段位置
    namespace bits {
        inline constexpr tools::bit_span opcode = {0, 7};
        inline constexpr tools::bit_span rd     = {7, 12};
        inline constexpr tools::bit_span funct3 = {12, 15};
        inline constexpr tools::bit_span rs1    = {15, 20};
        inline constexpr tools::bit_span rs2    = {20, 25};
        inline constexpr tools::bit_span funct7 = {25, 32};
    } // namespace bits

    namespace detail {

        /// 取位段为无符号小整数
        template <tools::bit_span Span>
        constexpr std::uint8_t field(std::uint32_t inst) noexcept {
            return tools::extract_bits<std::uint32_t, std::uint8_t, Span>(inst);
        }

        /// 非立即数字段按 spans 落位，拼成指令字
        template <std::size_t N, std::array<tools::bit_span, N> Spans>
        constexpr std::uint32_t scatter(std::array<std::uint32_t, N> values) noexcept {
            std::uint32_t inst = 0;
            tools::select_insert_bits<std::uint32_t, std::uint32_t, N, Spans>(inst, values);
            return inst;
        }

        /// 从指令字按成对位段拼出立即数
        template <std::size_t N, std::array<tools::bit_span, N> Src, std::array<tools::bit_span, N> Dst>
        constexpr std::uint32_t gather(std::uint32_t inst) noexcept {
            return tools::remap_bits<std::uint32_t, std::uint32_t, N, Src, Dst>(inst);
        }

        /// 立即数按成对位段落位到指令字
        template <std::size_t N, std::array<tools::bit_span, N> Src, std::array<tools::bit_span, N> Dst>
        constexpr std::uint32_t place_imm(std::uint32_t inst, std::uint32_t imm) noexcept {
            tools::remap_bits<std::uint32_t, std::uint32_t, N, Src, Dst>(inst, imm);
            return inst;
        }

        /// 立即数符号扩展
        template <std::size_t Width>
        constexpr std::int32_t simm(std::uint32_t bits) noexcept {
            return tools::sign_extend<std::uint32_t, std::int32_t, Width, 32>(bits);
        }
    } // namespace detail
} // namespace cvm::inst
