#include "cvm2/platform/timer_precision.hpp"

#ifndef NOMINMAX
#    define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif

#include <atomic>
#include <windows.h>
#include <mmsystem.h>

namespace cvm2::platform::detail {
namespace {

    struct precision_state {
        std::atomic_flag gate = ATOMIC_FLAG_INIT;
        unsigned references = 0;
        bool active = false;
    };

    precision_state& process_state() noexcept {
        // 故意把这点状态留到进程退出：避免静态析构顺序问题，
        // 迟到的 VM 析构也仍能正确配对。
        static auto* state = new precision_state;
        return *state;
    }

    class state_lock {
    public:
        explicit state_lock(precision_state& state) noexcept : state_(state) {
            while (state_.gate.test_and_set(std::memory_order_acquire)) {}
        }
        ~state_lock() { state_.gate.clear(std::memory_order_release); }
        state_lock(const state_lock&) = delete;
        state_lock& operator=(const state_lock&) = delete;

    private:
        precision_state& state_;
    };

} // namespace

    bool acquire_precision() noexcept {
        auto& state = process_state();
        state_lock lock{state};
        if (state.references == 0) {
            // timeBeginPeriod(1) 是文档规定的最小分辨率请求。
            // Windows 10 2004+ 仅对本进程生效；Windows 11 对完全遮挡/
            // 最小化进程可能忽略，这是平台契约。
            if (timeBeginPeriod(1) != TIMERR_NOERROR)
                return false;
            state.active = true;
        }
        ++state.references;
        return true;
    }

    void release_precision() noexcept {
        auto& state = process_state();
        state_lock lock{state};
        if (state.references == 0)
            return;
        if (--state.references == 0 && state.active) {
            timeEndPeriod(1);
            state.active = false;
        }
    }

    unsigned precision_reference_count() noexcept {
        auto& state = process_state();
        state_lock lock{state};
        return state.references;
    }

} // namespace cvm2::platform::detail
