#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "cvm/tools/core.hpp"

namespace cvm::tools {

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

} // namespace cvm::tools
