#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/cpu/inst/registry.hpp"
#include "cvm/cpu/inst/table.hpp"
#include "cvm/trap.hpp"

namespace cvm::cpu::inst {

    /// 三级查表：quadrant → (opcode, funct3) → funct7
    /// 返回 nullptr 表示该编码未注册；执行路径不走这个返回值，见 execute
    template <class Regs, std::size_t NSub>
    constexpr handler_fn<Regs> lookup(const table<Regs, NSub>& t, std::uint32_t inst) noexcept {
        if (is_compressed(inst))
            return t.cmp[quadrant_of(inst)][cfunct3_of(inst)].fn;

        const cell<Regs>& c = t.op32[op_of(inst)][funct3_of(inst)];
        return c.sub == no_sub ? c.fn : t.f7[c.sub][funct7_of(inst)];
    }

    /// 查表并执行；未注册即抛 illegal_instruction
    /// Regs 由表推导，传 vcpu 会推导冲突：指令层只接触寄存器组
    /// 不接返回值：错误一律异常穿透，处理器内部同样如此
    template <class Regs, std::size_t NSub>
    void execute(const table<Regs, NSub>& t,
                 Regs&                    regs,
                 vram&                    mem,
                 vio&                     io,
                 std::uint32_t            inst) {
        const handler_fn<Regs> fn = lookup(t, inst);
        if (!fn)
            throw illegal_instruction(inst, regs.pc);
        fn(regs, mem, io, inst);
    }

    template <class Regs, class B>
    struct decoder : decoder<Regs, std::remove_cv_t<B>> {}; // 吸收 decltype(常量) 带来的 cv

    /// 按 bundle 现场组装分派表的解码器
    template <class Regs, class... Es>
    struct decoder<Regs, bundle<Es...>> {
        static constexpr auto tab = make_table<Regs, Es...>();

        static void exec(Regs& regs, vram& mem, vio& io, std::uint32_t inst) {
            execute(tab, regs, mem, io, inst);
        }
    };

    /// 便捷入口：dispatch(regs, mem, io, isa{}, inst)
    template <class Regs, class... Es>
    void dispatch(Regs& regs, vram& mem, vio& io, bundle<Es...>, std::uint32_t inst) {
        decoder<Regs, bundle<Es...>>::exec(regs, mem, io, inst);
    }

    /// 只看该编码是否已注册；Regs 只用于确定表类型，需显式写出
    template <class Regs, class... Es>
    constexpr bool registered(bundle<Es...>, std::uint32_t inst) noexcept {
        return lookup(decoder<Regs, bundle<Es...>>::tab, inst) != nullptr;
    }

} // namespace cvm::cpu::inst
