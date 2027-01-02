#include "cvm2/platform/timer_precision.hpp"

namespace cvm2::platform::detail {

    bool acquire_precision() noexcept { return true; }
    void release_precision() noexcept {}
    unsigned precision_reference_count() noexcept { return 0; }

} // namespace cvm2::platform::detail
