#pragma once

#include <type_traits>

#include "cvm2/isa/isa.hpp"

namespace cvm2::detail::reg {

    /// 扩展引入的寄存器组；未特化表示该扩展不带状态。
    /// 带上整个扩展列表，是因为同一个寄存器组的内容可能取决于别的标签——
    /// 控制状态寄存器文件里 S 模式那一半只随 isa::mode_s 出现，它本身却由 isa::zicsr 引入
    template <class E, class... Ext>
    struct reg_groups_of {
        static constexpr bool present = false;
    };

    /// EBO 占位；带 E 参数以区分类型，避免同类空基类重复
    template <class E>
    struct empty {};

    /// present 时继承寄存器组，否则继承空占位
    template <class E, class... Ext>
    struct slot
        : std::conditional_t<reg_groups_of<E, Ext...>::present,
                             reg_groups_of<E, Ext...>,
                             empty<E>> {};

    /// 按扩展列表拼出的完整寄存器堆
    template <class... Ext>
    struct bank : slot<Ext, Ext...>... {
        // Instruction alignment is an ISA property. Keeping it as a static
        // constant lets control-transfer handlers reject misaligned targets
        // without adding a runtime extension check to other instructions.
        static constexpr bool has_compressed = isa::has<isa::c, Ext...>;
    };
} // namespace cvm2::detail::reg
