#pragma once

/// Zihintpause：PAUSE 是 FENCE W,0 的提示编码，可作为无操作执行。
/// 识别仅出现在该扩展开启时；未启用时走原有 FENCE 处理器。

#include "cvm2/cpu/exec/dispatch.hpp"

namespace cvm2::detail::exec::zihintpause {

    inline constexpr std::uint32_t pause_encoding = 0x0100000Fu;

    template <class Regs, class Mem, class Io>
    trap_ptr dispatcher::exec(Regs& c, Mem&, Io&, std::uint32_t) {
        c.pc += 4;
        return nullptr;
    }

} // namespace cvm2::detail::exec::zihintpause
