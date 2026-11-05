#pragma once

/// 位操作原语：取字段、写字段、按位段搬运、符号扩展。
/// 判据很简单：这是在「读编码」还是在「算数值」——前者必须走这里。
/// 全库只有这一处做位段运算，bool 一律拒绝。

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace cvm::detail::bits {

#include <concepts>
#include <cstdint>


    /// 半开位区间 [begin, end)，LSB = 0
    struct bit_span {
        std::uint64_t begin;
        std::uint64_t end;
    };

    namespace detail {

        /// 类型位宽
        template <class T>
        inline constexpr std::uint64_t width_v = sizeof(T) * 8;

        /// bool 的位运算语义不清，统一拒绝
        template <class... T>
        constexpr void no_bool() noexcept {
            static_assert((!std::is_same_v<T, bool> && ...), "tools: bool not supported");
        }

        /// 低 n 位全 1，n >= 64 时不再移位
        constexpr std::uint64_t low_mask(std::uint64_t n) noexcept {
            return n >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << n) - 1;
        }

        /// span 对应的掩码，已按 begin 移好位并按 OutT 截断
        template <std::integral OutT, bit_span Span>
        constexpr std::make_unsigned_t<OutT> span_mask() noexcept {
            using UOut           = std::make_unsigned_t<OutT>;
            constexpr auto slice = Span.end - Span.begin;

            if constexpr (slice >= width_v<OutT>) {
                return static_cast<UOut>(~std::uint64_t{0});
            } else {
                return static_cast<UOut>(((std::uint64_t{1} << slice) - 1) << Span.begin);
            }
        }

        /// offsets[i] 为 Spans[0..i-1] 的宽度和，末项 offsets[N] 即总宽
        template <std::size_t N, std::array<bit_span, N> Spans>
        constexpr std::array<std::uint64_t, N + 1> pack_offsets() noexcept {
            std::array<std::uint64_t, N + 1> s{};
            for (std::size_t i = 0; i < N; ++i)
                s[i + 1] = s[i] + (Spans[i].end - Spans[i].begin);
            return s;
        }

    } // namespace detail

#include <concepts>
#include <cstdint>
#include <utility>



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

#include <concepts>
#include <cstdint>
#include <utility>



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

#include <cstdint>



    /// 把 value 低 InputLen 位按有符号数扩展到 OutputLen 位
    template <std::integral InputT,
              std::integral OutputT,
              std::uint64_t InputLen,
              std::uint64_t OutputLen>
    constexpr OutputT sign_extend(InputT value) noexcept {
        detail::no_bool<InputT, OutputT>();
        static_assert(InputLen >= 1 && InputLen <= detail::width_v<InputT>,
                      "sign_extend: invalid InputLen");
        static_assert(InputLen <= OutputLen && OutputLen <= detail::width_v<OutputT>,
                      "sign_extend: invalid OutputLen");
        if constexpr (std::is_signed_v<OutputT>)
            static_assert(OutputLen == detail::width_v<OutputT>,
                          "sign_extend: signed OutputT requires OutputLen == full width");

        using SIn  = std::make_signed_t<InputT>;
        using UIn  = std::make_unsigned_t<InputT>;
        using UOut = std::make_unsigned_t<OutputT>;

        SIn s;
        if constexpr (InputLen == detail::width_v<InputT>) {
            s = static_cast<SIn>(value);
        } else {
            constexpr auto shift = detail::width_v<InputT> - InputLen;
            s                    = static_cast<SIn>(static_cast<UIn>(value) << shift) >> shift;
        }

        if constexpr (std::is_signed_v<OutputT>) {
            return static_cast<OutputT>(s);
        } else {
            const UOut v = static_cast<UOut>(s) & static_cast<UOut>(detail::low_mask(OutputLen));
            return static_cast<OutputT>(v);
        }
    }

#include <concepts>
#include <cstdint>
#include <utility>

#include "cvm/bits/bits.hpp"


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

} // namespace cvm::detail::bits
