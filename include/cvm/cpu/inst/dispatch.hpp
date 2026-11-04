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

    namespace detail {

        /// 压缩指令：象限加压缩功能码，两级到底
        template <class Regs, class Mem, class Io, std::size_t NFunct7Rows>
        constexpr handler_fn<Regs, Mem, Io> resolve_compressed(const table<Regs, Mem, Io, NFunct7Rows, true>& tab,
                                                               std::uint32_t inst) noexcept {
            return tab.by_quadrant[quadrant_of(inst)][compressed_funct3_of(inst)].fn;
        }

        /// 标准指令：操作码到功能码，需要区分高位功能码的再下一级。
        /// 操作码去掉了低两位，所以「32 位指令低两位恒为固定值」是这张表成立的
        /// 前提：16 位编码绝不能进来，否则会撞上另一个合法操作码
        template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC>
        constexpr handler_fn<Regs, Mem, Io> resolve_wide(const table<Regs, Mem, Io, NFunct7Rows, HasC>& tab,
                                                         std::uint32_t inst) noexcept {
            if (is_compressed(inst))
                return nullptr;
            const cell<Regs, Mem, Io>& slot = tab.by_opcode[opcode_of(inst)][funct3_of(inst)];
            if (slot.is_end())
                return slot.fn;
            return tab.by_funct7[slot.funct7_row][funct7_of(inst)];
        }

    } // namespace detail

    /// 两条并列的解码路径：压缩指令固定两级，标准指令两到三级。
    /// 判据只有指令低两位：不是全 1 就是 16 位编码，启用压缩才查压缩表；
    /// 未启用时压缩表不存在，标准路径也拒绝 16 位编码，于是落到非法指令。
    /// 返回空表示该编码未注册
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC>
    constexpr handler_fn<Regs, Mem, Io> lookup(const table<Regs, Mem, Io, NFunct7Rows, HasC>& tab,
                                               std::uint32_t inst) noexcept {
        if constexpr (HasC) {
            if (is_compressed(inst))
                return detail::resolve_compressed(tab, inst);
        }
        return detail::resolve_wide(tab, inst);
    }

    /// 查表并执行；未注册即报非法指令。
    /// 寄存器组由表类型推导，传机器对象会推导冲突——指令层只接触寄存器组。
    /// 返回空指针表示本条指令已退休
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC>
    trap_ptr execute(const table<Regs, Mem, Io, NFunct7Rows, HasC>& tab,
                     Regs&                                         regs,
                     Mem&                                          mem,
                     Io&                                           io,
                     std::uint32_t                                 inst) {
        const handler_fn<Regs, Mem, Io> fn = lookup(tab, inst);
        if (!fn) [[unlikely]]
            return make_trap(illegal_instruction{inst});
        return fn(regs, mem, io, inst);
    }

    template <class Regs, class Mem, class Io, class B>
    struct decoder : decoder<Regs, Mem, Io, std::remove_cv_t<B>> {}; // 吸收 decltype(常量) 带来的 cv

    /// 按 bundle 现场组装分派表的解码器
    template <class Regs, class Mem, class Io, class... Es>
    struct decoder<Regs, Mem, Io, bundle<Es...>> {
        static constexpr auto tab = make_table<Regs, Mem, Io, Es...>();

        static trap_ptr exec(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
            return execute(tab, regs, mem, io, inst);
        }
    };

    /// 便捷入口：dispatch(regs, mem, io, isa{}, inst)
    template <class Regs, class Mem, class Io, class... Es>
    trap_ptr dispatch(Regs& regs, Mem& mem, Io& io, bundle<Es...>, std::uint32_t inst) {
        return decoder<Regs, Mem, Io, bundle<Es...>>::exec(regs, mem, io, inst);
    }

    /// 只看该编码是否已注册；Regs 只用于确定表类型，需显式写出
    template <class Regs, class Mem, class Io, class... Es>
    constexpr bool registered(bundle<Es...>, std::uint32_t inst) noexcept {
        return lookup(decoder<Regs, Mem, Io, bundle<Es...>>::tab, inst) != nullptr;
    }

} // namespace cvm::cpu::inst
