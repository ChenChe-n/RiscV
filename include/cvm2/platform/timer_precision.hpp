#pragma once

/// Request the best documented user-mode timer precision while a VM is alive.
/// Windows has a process-wide timer-period request; Linux timer slack belongs to
/// the calling thread, so VM construction and destruction should stay on the same
/// thread. Other platforms intentionally use a no-op implementation.

#include <atomic>
#include <utility>

#if defined(_WIN32)
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#    include <mmsystem.h>
#elif defined(__linux__)
#    include <sys/prctl.h>
#endif

namespace cvm2::platform {

    namespace detail {

#if defined(_WIN32)
        struct precision_state {
            std::atomic_flag gate = ATOMIC_FLAG_INIT;
            unsigned references = 0;
            bool active = false;
        };

        inline precision_state& process_state() noexcept {
            // Intentionally retain this tiny state until process exit. It avoids
            // static destruction ordering and stays balanced across late VM teardown.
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

        inline bool acquire_precision() noexcept {
            auto& state = process_state();
            state_lock lock{state};
            if (state.references == 0) {
                // timeBeginPeriod(1) is the documented minimum-resolution request.
                // Windows 10 2004+ applies it per process; Windows 11 may ignore it
                // for fully occluded/minimized processes, per the platform contract.
                if (timeBeginPeriod(1) != TIMERR_NOERROR)
                    return false;
                state.active = true;
            }
            ++state.references;
            return true;
        }

        inline void release_precision() noexcept {
            auto& state = process_state();
            state_lock lock{state};
            if (state.references == 0)
                return;
            if (--state.references == 0 && state.active) {
                timeEndPeriod(1);
                state.active = false;
            }
        }

        inline unsigned precision_reference_count() noexcept {
            auto& state = process_state();
            state_lock lock{state};
            return state.references;
        }
#elif defined(__linux__)
        struct thread_precision_state {
            unsigned references = 0;
            unsigned long previous_slack = 0;
            bool restore = false;
        };

        inline thread_precision_state& thread_state() noexcept {
            static thread_local thread_precision_state state;
            return state;
        }

        inline bool acquire_precision() noexcept {
            auto& state = thread_state();
            if (state.references == 0) {
                const long previous = prctl(PR_GET_TIMERSLACK, 0, 0, 0, 0);
                if (previous < 0)
                    return false;
                state.previous_slack = static_cast<unsigned long>(previous);
                state.restore = previous != 1;
                if (state.restore && prctl(PR_SET_TIMERSLACK, 1ul, 0, 0, 0) != 0) {
                    state.restore = false;
                    return false;
                }
            }
            ++state.references;
            return true;
        }

        inline void release_precision() noexcept {
            auto& state = thread_state();
            if (state.references == 0)
                return;
            if (--state.references == 0) {
                if (state.restore)
                    prctl(PR_SET_TIMERSLACK, state.previous_slack, 0, 0, 0);
                state.restore = false;
            }
        }

        inline unsigned precision_reference_count() noexcept {
            return thread_state().references;
        }
#else
        inline bool acquire_precision() noexcept {
            return true;
        }
        inline void release_precision() noexcept {}
        inline unsigned precision_reference_count() noexcept {
            return 0;
        }
#endif

    } // namespace detail

    /// Move-only reference-counted lifetime for the platform timer request.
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
