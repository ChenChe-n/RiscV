#pragma once

#include <concepts>
#include <cstdint>
#include <utility>

#include "cvm/trap.hpp"

namespace cvm::cpu::inst {

    /// 处理器统一签名。第一个参数是寄存器组，后两个是内存与设备总线的抽象，
    /// 都是模板参数，指令层只依赖它们提供的访存能力。
    /// 返回空指针表示成功；出错时返回原因，寄存器组与 pc 保持本条指令执行前的状态
    template <class Regs, class Mem, class Io>
    using handler_fn = trap_ptr (*)(Regs&, Mem&, Io&, std::uint32_t);

    /// 处理器约定
    template <class Func, class Regs, class Mem, class Io>
    concept handler = requires(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        { Func::template exec<Regs, Mem, Io>(regs, mem, io, inst) } -> std::convertible_to<trap_ptr>;
    };

    /// 把处理器的模板版 exec 落成某个具体寄存器组与内存类型的函数指针
    template <class Regs, class Mem, class Io, class Func>
    constexpr trap_ptr thunk(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        return Func::template exec<Regs, Mem, Io>(regs, mem, io, inst);
    }

    /// 处理器操作的寄存器宽度，随寄存器组的 xlen 变化
    template <class Regs>
    using xreg_t = decltype(std::declval<Regs&>().x.ld(std::uint8_t{0}));

} // namespace cvm::cpu::inst
