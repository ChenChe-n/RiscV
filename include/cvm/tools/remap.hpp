#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/tools/core.hpp"
#include "cvm/tools/extract.hpp"
#include "cvm/tools/insert.hpp"

namespace cvm::tools {

    /// 把 value 中 SrcSpans 的位段按下标搬到 dst 的 DstSpans 位段，逐段宽度须相等
    template <std::integral           InputT,
              std::integral           OutputT,
              std::size_t             N,
              std::array<bit_span, N> SrcSpans,
              std::array<bit_span, N> DstSpans>
    constexpr void remap_bits(OutputT& dst, InputT value) noexcept {
        static_assert(N >= 1, "remap_bits: spans must be non-empty");
        detail::no_bool<InputT, OutputT>();

        [&]<std::size_t... I>(std::index_sequence<I...>) {
            static_assert(((SrcSpans[I].begin < SrcSpans[I].end &&
                            SrcSpans[I].end <= detail::width_v<InputT>) &&
                           ...),
                          "remap_bits: invalid source span");
            static_assert(((DstSpans[I].begin < DstSpans[I].end &&
                            DstSpans[I].end <= detail::width_v<OutputT>) &&
                           ...),
                          "remap_bits: invalid destination span");
            static_assert((((SrcSpans[I].end - SrcSpans[I].begin) ==
                            (DstSpans[I].end - DstSpans[I].begin)) &&
                           ...),
                          "remap_bits: source/destination span width mismatch");
        }(std::make_index_sequence<N>{});

        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((insert_bits<InputT, OutputT, DstSpans[I]>(
                 dst,
                 extract_bits<InputT, InputT, SrcSpans[I]>(value))),
             ...);
        }(std::make_index_sequence<N>{});
    }

    /// remap_bits 的取值版
    template <std::integral           InputT,
              std::integral           OutputT,
              std::size_t             N,
              std::array<bit_span, N> SrcSpans,
              std::array<bit_span, N> DstSpans>
    constexpr OutputT remap_bits(InputT value) noexcept {
        OutputT result = 0;
        remap_bits<InputT, OutputT, N, SrcSpans, DstSpans>(result, value);
        return result;
    }

} // namespace cvm::tools
