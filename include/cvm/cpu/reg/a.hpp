#pragma once

/// A 扩展（Zalrsc 的 LR/SC + Zaamo 的 11 条 AMO）的 per-hart 状态：
/// 一条 LR 建立的保留，最多只有一个（Zalrsc：后一条 LR 直接覆盖前一条）。
/// 保留集被定义为「含寻址字的 8 字节自然对齐块」，比规范要求的「含寻址字的全部字节」
/// 更严也更小；块的写事件计数在 vio 的共享监视表里，这里只放本 hart 的快照。

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/core.hpp"

namespace cvm::detail::reg {

    struct reservation {
        std::uint64_t block = 0; ///< 保留块基址，与监视表同粒度对齐
        std::uint64_t epoch = 0; ///< LR 时刻该块的写事件计数
        bool          valid = false;
        /// 共享监视表里的槽位；宿主须为每个 hart 分配不同的槽（0 起）
        std::uint8_t slot = 0;
    };

    template <>
    struct reg_groups_of<isa::a> {
        static constexpr bool present = true;
        reservation           resv;
    };

    /// 寄存器组是否带保留槽——写路径用它决定要不要通知共享监视表
    template <class Regs, class = void>
    struct has_a : std::false_type {};
    template <class Regs>
    struct has_a<Regs, std::void_t<decltype(std::declval<Regs&>().resv)>> : std::true_type {};

} // namespace cvm::detail::reg
