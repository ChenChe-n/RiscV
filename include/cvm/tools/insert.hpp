#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/tools/core.hpp"

namespace cvm::tools {

    /// 用 value 的低位替换 dst 中 span 对应的位，其余位不动
    template <std::integral InputT,
              std::integral OutputT,
              bit_span      Span>
    constexpr void insert_bits(OutputT& dst, InputT value) noexcept {
        detail::no_bool<InputT, OutputT>();
        static_assert(Span.begin < Span.end,
                      "insert_bits: Span.begin must be < Span.end");
        static_assert(Span.end <= detail::width_v<OutputT>,
                      "insert_bits: Span.end out of OutputT range");
        static_assert(Span.end - Span.begin <= detail::width_v<InputT>,
                      "insert_bits: slice wider than InputT");

        using UIn  = std::make_unsigned_t<InputT>;
        using UOut = std::make_unsigned_t<OutputT>;

        constexpr UOut mask  = detail::span_mask<OutputT, Span>();
        constexpr auto slice = Span.end - Span.begin;
        constexpr auto shift = Span.begin;

        const UOut v       = static_cast<UOut>(static_cast<UIn>(value)) & static_cast<UOut>(detail::low_mask(slice));
        const UOut cleared = static_cast<UOut>(static_cast<UOut>(dst) & static_cast<UOut>(~mask));
        const UOut placed  = static_cast<UOut>(v << shift);

        dst = static_cast<OutputT>(static_cast<UOut>(cleared | placed));
    }

    /// 把 value 各元素低位依次写入 dst 中 Spans 指定的位段
    template <std::integral           InputT,
              std::integral           OutputT,
              std::size_t             N,
              std::array<bit_span, N> Spans>
    constexpr void select_insert_bits(OutputT& dst, std::array<InputT, N> value) noexcept {
        static_assert(N >= 1, "select_insert_bits: Spans must be non-empty");
        detail::no_bool<InputT, OutputT>();

        [&]<std::size_t... I>(std::index_sequence<I...>) {
            static_assert(((Spans[I].begin < Spans[I].end &&
                            Spans[I].end <= detail::width_v<OutputT>) &&
                           ...),
                          "select_insert_bits: invalid span (out of OutputT range)");
            static_assert((((Spans[I].end - Spans[I].begin) <= detail::width_v<InputT>) && ...),
                          "select_insert_bits: span wider than InputT");
        }(std::make_index_sequence<N>{});

        using UIn  = std::make_unsigned_t<InputT>;
        using UOut = std::make_unsigned_t<OutputT>;

        UOut obj = static_cast<UOut>(dst);

        // 先清空所有目标位段再写入，重叠位段因此等价于按位或
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((obj &= static_cast<UOut>(~detail::span_mask<OutputT, Spans[I]>())), ...);
        }(std::make_index_sequence<N>{});

        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((obj |= static_cast<UOut>(
                  static_cast<UOut>(static_cast<UIn>(value[I]) &
                                    static_cast<UIn>(detail::low_mask(Spans[I].end - Spans[I].begin)))
                  << Spans[I].begin)),
             ...);
        }(std::make_index_sequence<N>{});

        dst = static_cast<OutputT>(obj);
    }

} // namespace cvm::tools
