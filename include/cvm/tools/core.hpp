#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace cvm::tools {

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

} // namespace cvm::tools
