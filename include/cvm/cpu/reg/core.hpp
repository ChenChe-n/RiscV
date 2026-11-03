#pragma once

#include <type_traits>

namespace cvm::detail::reg {

    /// 扩展引入的寄存器组；未特化表示该扩展不带状态
    template <class E>
    struct reg_groups_of {
        static constexpr bool present = false;
    };

    /// EBO 占位；带 E 参数以区分类型，避免同类空基类重复
    template <class E>
    struct empty {};

    /// present 时继承寄存器组，否则继承空占位
    template <class E>
    struct slot
        : std::conditional_t<reg_groups_of<E>::present,
                             reg_groups_of<E>,
                             empty<E>> {};

    /// 按扩展列表拼出的完整寄存器堆
    template <class... Ext>
    struct bank : slot<Ext>... {};
} // namespace cvm::detail::reg
