#pragma once

#include <concepts>
#include <cstdint>
#include <utility>

#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

    /// 处理器统一签名；Regs 是寄存器组（含 x 与 pc），与 vcpu 解耦
    /// nullptr 表示该编码未注册
    template <class Regs>
    using handler_fn = void (*)(Regs&, vram&, vio&, std::uint32_t);

    /// 处理器约定：static void exec<Regs>(Regs&, vram&, vio&, std::uint32_t)
    template <class Func, class Regs>
    concept handler = requires(Regs& regs, vram& mem, vio& io, std::uint32_t inst) {
        Func::template exec<Regs>(regs, mem, io, inst);
    };

    /// 把处理器的模板版 exec 落成某个具体寄存器组的函数指针
    template <class Regs, class Func>
    constexpr void thunk(Regs& regs, vram& mem, vio& io, std::uint32_t inst) {
        Func::template exec<Regs>(regs, mem, io, inst);
    }

    /// 处理器操作的寄存器宽度，随寄存器组的 xlen 变化
    template <class Regs>
    using xreg_t = decltype(std::declval<Regs&>().x.ld(std::uint8_t{0}));

} // namespace cvm::cpu::inst
