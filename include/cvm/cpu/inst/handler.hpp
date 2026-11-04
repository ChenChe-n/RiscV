#pragma once

#include <concepts>
#include <cstdint>
#include <utility>

namespace cvm::cpu::inst {

    /// 处理器统一签名。第一个参数是寄存器组，后两个是内存与设备总线的抽象，
    /// 都是模板参数，指令层只依赖它们提供的访存能力。
    template <class Regs, class Mem, class Io>
    using handler_fn = void (*)(Regs&, Mem&, Io&, std::uint32_t);

    /// 处理器约定：static void exec<Regs, Mem, Io>(Regs&, Mem&, Io&, std::uint32_t)
    template <class Func, class Regs, class Mem, class Io>
    concept handler = requires(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        Func::template exec<Regs, Mem, Io>(regs, mem, io, inst);
    };

    /// 把处理器的模板版 exec 落成某个具体寄存器组与内存类型的函数指针
    template <class Regs, class Mem, class Io, class Func>
    constexpr void thunk(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
        Func::template exec<Regs, Mem, Io>(regs, mem, io, inst);
    }

    /// 处理器操作的寄存器宽度，随寄存器组的 xlen 变化
    template <class Regs>
    using xreg_t = decltype(std::declval<Regs&>().x.ld(std::uint8_t{0}));

} // namespace cvm::cpu::inst
