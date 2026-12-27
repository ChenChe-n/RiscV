#pragma once

// RISC-V execution adapter for Berkeley SoftFloat 3e. All values cross this
// interface as integer bit patterns; no host floating-point type is used.

#include <cstdint>
#include <type_traits>

extern "C" {
#include <softfloat.h>
}

namespace cvm2::detail::exec::softfp {

    inline constexpr std::uint32_t flags_mask = 0x1Fu;

    inline std::uint_fast8_t rounding_mode(std::uint32_t rm) noexcept {
        switch (rm) {
        case 1: return softfloat_round_minMag;
        case 2: return softfloat_round_min;
        case 3: return softfloat_round_max;
        case 4: return softfloat_round_near_maxMag;
        default: return softfloat_round_near_even;
        }
    }

    class environment {
      public:
        explicit environment(std::uint32_t rm) noexcept
            : old_round_(softfloat_roundingMode), old_tininess_(softfloat_detectTininess),
              old_flags_(softfloat_exceptionFlags) {
            softfloat_roundingMode     = rounding_mode(rm);
            softfloat_detectTininess   = softfloat_tininess_afterRounding;
            softfloat_exceptionFlags   = 0;
        }

        environment(const environment&)            = delete;
        environment& operator=(const environment&) = delete;

        ~environment() {
            softfloat_roundingMode   = old_round_;
            softfloat_detectTininess = old_tininess_;
            softfloat_exceptionFlags = old_flags_;
        }

        std::uint32_t flags() const noexcept {
            return static_cast<std::uint32_t>(softfloat_exceptionFlags) & flags_mask;
        }

      private:
        std::uint_fast8_t old_round_;
        std::uint_fast8_t old_tininess_;
        std::uint_fast8_t old_flags_;
    };

    template <class Fn>
    std::uint32_t with_round(std::uint32_t rm, Fn&& fn) {
        environment env{rm};
        fn();
        return env.flags();
    }

    template <class Fn>
    std::uint32_t with_round_odd(Fn&& fn) {
        environment env{0};
        softfloat_roundingMode = softfloat_round_odd;
        fn();
        return env.flags();
    }

    template <int Bits>
    struct api;

    template <>
    struct api<16> {
        using raw = std::uint16_t;

        static float16_t value(raw x) noexcept { return float16_t{x}; }
        static raw bits(float16_t x) noexcept { return x.v; }
    };

    template <>
    struct api<32> {
        using raw = std::uint32_t;

        static float32_t value(raw x) noexcept { return float32_t{x}; }
        static raw bits(float32_t x) noexcept { return x.v; }

        static raw add(raw a, raw b) noexcept { return bits(f32_add(value(a), value(b))); }
        static raw sub(raw a, raw b) noexcept { return bits(f32_sub(value(a), value(b))); }
        static raw mul(raw a, raw b) noexcept { return bits(f32_mul(value(a), value(b))); }
        static raw div(raw a, raw b) noexcept { return bits(f32_div(value(a), value(b))); }
        static raw sqrt(raw a) noexcept { return bits(f32_sqrt(value(a))); }
        static raw mul_add(raw a, raw b, raw c) noexcept {
            return bits(f32_mulAdd(value(a), value(b), value(c)));
        }
        static bool eq(raw a, raw b) noexcept { return f32_eq(value(a), value(b)); }
        static bool lt(raw a, raw b) noexcept { return f32_lt(value(a), value(b)); }
        static bool le(raw a, raw b) noexcept { return f32_le(value(a), value(b)); }

        template <class I>
        static raw from_int(I x) noexcept {
            if constexpr (std::is_signed_v<I>) {
                if constexpr (sizeof(I) <= sizeof(std::int32_t))
                    return bits(i32_to_f32(static_cast<std::int32_t>(x)));
                else
                    return bits(i64_to_f32(static_cast<std::int64_t>(x)));
            } else {
                if constexpr (sizeof(I) <= sizeof(std::uint32_t))
                    return bits(ui32_to_f32(static_cast<std::uint32_t>(x)));
                else
                    return bits(ui64_to_f32(static_cast<std::uint64_t>(x)));
            }
        }

        template <class I>
        static I to_int(raw x, std::uint32_t rm) noexcept {
            const float32_t v = value(x);
            if constexpr (std::is_signed_v<I>) {
                if constexpr (sizeof(I) <= sizeof(std::int32_t))
                    return static_cast<I>(f32_to_i32(v, rounding_mode(rm), true));
                else
                    return static_cast<I>(f32_to_i64(v, rounding_mode(rm), true));
            } else {
                if constexpr (sizeof(I) <= sizeof(std::uint32_t))
                    return static_cast<I>(f32_to_ui32(v, rounding_mode(rm), true));
                else
                    return static_cast<I>(f32_to_ui64(v, rounding_mode(rm), true));
            }
        }
    };

    template <>
    struct api<64> {
        using raw = std::uint64_t;

        static float64_t value(raw x) noexcept { return float64_t{x}; }
        static raw bits(float64_t x) noexcept { return x.v; }

        static raw add(raw a, raw b) noexcept { return bits(f64_add(value(a), value(b))); }
        static raw sub(raw a, raw b) noexcept { return bits(f64_sub(value(a), value(b))); }
        static raw mul(raw a, raw b) noexcept { return bits(f64_mul(value(a), value(b))); }
        static raw div(raw a, raw b) noexcept { return bits(f64_div(value(a), value(b))); }
        static raw sqrt(raw a) noexcept { return bits(f64_sqrt(value(a))); }
        static raw mul_add(raw a, raw b, raw c) noexcept {
            return bits(f64_mulAdd(value(a), value(b), value(c)));
        }
        static bool eq(raw a, raw b) noexcept { return f64_eq(value(a), value(b)); }
        static bool lt(raw a, raw b) noexcept { return f64_lt(value(a), value(b)); }
        static bool le(raw a, raw b) noexcept { return f64_le(value(a), value(b)); }

        template <class I>
        static raw from_int(I x) noexcept {
            if constexpr (std::is_signed_v<I>) {
                if constexpr (sizeof(I) <= sizeof(std::int32_t))
                    return bits(i32_to_f64(static_cast<std::int32_t>(x)));
                else
                    return bits(i64_to_f64(static_cast<std::int64_t>(x)));
            } else {
                if constexpr (sizeof(I) <= sizeof(std::uint32_t))
                    return bits(ui32_to_f64(static_cast<std::uint32_t>(x)));
                else
                    return bits(ui64_to_f64(static_cast<std::uint64_t>(x)));
            }
        }

        template <class I>
        static I to_int(raw x, std::uint32_t rm) noexcept {
            const float64_t v = value(x);
            if constexpr (std::is_signed_v<I>) {
                if constexpr (sizeof(I) <= sizeof(std::int32_t))
                    return static_cast<I>(f64_to_i32(v, rounding_mode(rm), true));
                else
                    return static_cast<I>(f64_to_i64(v, rounding_mode(rm), true));
            } else {
                if constexpr (sizeof(I) <= sizeof(std::uint32_t))
                    return static_cast<I>(f64_to_ui32(v, rounding_mode(rm), true));
                else
                    return static_cast<I>(f64_to_ui64(v, rounding_mode(rm), true));
            }
        }
    };

    template <int From, int To>
    auto convert(typename api<From>::raw x) noexcept -> typename api<To>::raw {
        if constexpr (From == To) {
            return x;
        } else if constexpr (From == 16 && To == 32) {
            return api<32>::bits(f16_to_f32(api<16>::value(x)));
        } else if constexpr (From == 16 && To == 64) {
            return api<64>::bits(f16_to_f64(api<16>::value(x)));
        } else if constexpr (From == 32 && To == 16) {
            return api<16>::bits(f32_to_f16(api<32>::value(x)));
        } else if constexpr (From == 64 && To == 16) {
            return api<16>::bits(f64_to_f16(api<64>::value(x)));
        } else if constexpr (From == 32 && To == 64) {
            return api<64>::bits(f32_to_f64(api<32>::value(x)));
        } else {
            return api<32>::bits(f64_to_f32(api<64>::value(x)));
        }
    }

} // namespace cvm2::detail::exec::softfp
