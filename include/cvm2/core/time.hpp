#pragma once

/// 平台时基：把宿主的单调时钟换算成固定频率的计数值。
///
/// 全库只有这一处读真实时间。它不随模拟步数推进，也没有可变的全局状态：
/// 纪元与基值都在各自的设备或计数器实例里，多台机器互不干扰。
/// CSR 的 time 与内存映射的 mtime 是同一个量的两个视图，换算因此只写一次。

#include <chrono>
#include <concepts>
#include <cstdint>

namespace cvm2 {

    /// 平台时基的标称频率：1 MHz。64 位可以覆盖几十万年，
    /// 设备树里的 timebase-frequency 写的就是它
    inline constexpr std::uint64_t timebase_freq_hz = 1'000'000;

} // namespace cvm2

namespace cvm2::detail {

    inline constexpr std::uint64_t time_freq_hz = ::cvm2::timebase_freq_hz;
    inline constexpr std::uint64_t ns_per_tick  = 1'000'000'000ull / time_freq_hz;
    static_assert(ns_per_tick * time_freq_hz == 1'000'000'000ull,
                  "时基频率须整除 1 GHz，才能用整数换算");

    /// 纪元之后走过的真实时间，单位时基格。还没走满一格就是零
    inline std::uint64_t elapsed_ticks(std::chrono::steady_clock::time_point epoch) noexcept {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - epoch)
                            .count();
        if (ns <= 0)
            return 0;
        return static_cast<std::uint64_t>(ns) / ns_per_tick;
    }

    /// 总线有没有挂时基设备。按能力识别，两个用时的地方都不必认识设备类型；
    /// 没挂载的总线连这个成员都不存在，判定在编译期收干
    template <class Io>
    concept has_mtime = requires(const Io& io) {
        { io.mtime() } -> std::convertible_to<std::uint64_t>;
    };

} // namespace cvm2::detail
