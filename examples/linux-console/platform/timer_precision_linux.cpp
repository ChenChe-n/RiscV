#include "cvm2/platform/timer_precision.hpp"

#include <sys/prctl.h>

namespace cvm2::platform::detail {
namespace {

    struct thread_precision_state {
        unsigned references = 0;
        unsigned long previous_slack = 0;
        bool restore = false;
    };

    thread_precision_state& thread_state() noexcept {
        static thread_local thread_precision_state state;
        return state;
    }

} // namespace

    bool acquire_precision() noexcept {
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

    void release_precision() noexcept {
        auto& state = thread_state();
        if (state.references == 0)
            return;
        if (--state.references == 0) {
            if (state.restore)
                prctl(PR_SET_TIMERSLACK, state.previous_slack, 0, 0, 0);
            state.restore = false;
        }
    }

    unsigned precision_reference_count() noexcept {
        return thread_state().references;
    }

} // namespace cvm2::platform::detail
