#pragma once

/// 可选内存观测策略的空实现。调试统计类型按结构满足同一策略接口；
/// 默认策略不保存指针，也不在访问路径上增加状态。

namespace cvm2::detail::memory {

    struct no_debug_state {
        static constexpr bool has_translate = false;
        static constexpr bool has_memory = false;
        static constexpr bool has_protection = false;
        static constexpr bool has_interrupt = false;
        static constexpr bool has_trap = false;
        static constexpr bool has_decode = false;
        static constexpr bool has_context_diag = false;
    };

    struct no_debug_pointer {};

} // namespace cvm2::detail::memory
