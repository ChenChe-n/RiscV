#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/tools/core.hpp"

namespace cvm::tools {

    /// 从 value 取 span 对应的位，零扩展后落在 OutputT 低位
    template <std::integral InputT,
              std::integral OutputT,
              bit_span      Span>
    constexpr OutputT extract_bits(InputT value) noexcept {
        detail::no_bool<InputT, OutputT>();
        static_assert(Span.begin < Span.end,
                      "extract_bits: Span.begin must be < Span.end");
        static_assert(Span.end <= detail::width_v<InputT>,
                      "extract_bits: Span.end out of InputT range");
        static_assert(Span.end - Span.begin <= detail::width_v<OutputT>,
                      "extract_bits: slice wider than OutputT");

        using UIn  = std::make_unsigned_t<InputT>;
        using UOut = std::make_unsigned_t<OutputT>;

        constexpr UIn mask = static_cast<UIn>(detail::low_mask(Span.end - Span.begin));

        // 先升到 64 位再右移，避免 UIn 较窄时移位结果被提前截断
        const auto u = static_cast<std::uint64_t>(static_cast<UIn>(value)) >> Span.begin;
        return static_cast<OutputT>(static_cast<UOut>(static_cast<UIn>(u) & mask));
    }

    /// 按 Spans 顺序提取各段，依次紧排到结果低位
    template <std::integral           InputT,
              std::integral           OutputT,
              std::size_t             N,
              std::array<bit_span, N> Spans>
    constexpr OutputT select_extract_bits(InputT value) noexcept {
        static_assert(N >= 1, "select_extract_bits: Spans must be non-empty");
        detail::no_bool<InputT, OutputT>();

        [&]<std::size_t... I>(std::index_sequence<I...>) {
            static_assert(((Spans[I].begin < Spans[I].end &&
                            Spans[I].end <= detail::width_v<InputT>) &&
                           ...),
                          "select_extract_bits: invalid span");
        }(std::make_index_sequence<N>{});

        constexpr auto offsets = detail::pack_offsets<N, Spans>();
        static_assert(offsets[N] <= detail::width_v<OutputT>,
                      "select_extract_bits: total width exceeds OutputT");

        std::uint64_t result = 0;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((result |= static_cast<std::uint64_t>(
                            extract_bits<InputT, std::uint64_t, Spans[I]>(value))
                        << offsets[I]),
             ...);
        }(std::make_index_sequence<N>{});

        return static_cast<OutputT>(static_cast<std::make_unsigned_t<OutputT>>(result));
    }

} // namespace cvm::tools
