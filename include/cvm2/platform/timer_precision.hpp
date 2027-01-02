#pragma once

/// VM 存活期间请求平台能提供的最高用户态计时器精度。
/// Windows 是进程级周期请求；Linux 的 timer slack 属于调用线程，
/// 因此 VM 应在构造它的线程上使用和析构。其他平台显式 no-op。
/// 平台实现放在宿主侧平台库（cvm_platform），本头文件不包含 OS 头。

#include <utility>

namespace cvm2::platform {

    namespace detail {
        bool acquire_precision() noexcept;
        void release_precision() noexcept;
        unsigned precision_reference_count() noexcept;
    } // namespace detail

    /// 只可移动的平台计时器精度作用域；引用计数保证嵌套 VM 正确配对。
    class timer_precision_scope {
    public:
        timer_precision_scope() noexcept : active_(detail::acquire_precision()) {}
        ~timer_precision_scope() {
            if (active_)
                detail::release_precision();
        }

        timer_precision_scope(const timer_precision_scope&) = delete;
        timer_precision_scope& operator=(const timer_precision_scope&) = delete;

        timer_precision_scope(timer_precision_scope&& other) noexcept
            : active_(std::exchange(other.active_, false)) {}

        timer_precision_scope& operator=(timer_precision_scope&& other) noexcept {
            if (this == &other)
                return *this;
            if (active_)
                detail::release_precision();
            active_ = std::exchange(other.active_, false);
            return *this;
        }

        bool active() const noexcept { return active_; }

    private:
        bool active_ = false;
    };

} // namespace cvm2::platform
