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

        /// 压缩指令：quadrant → compressed_funct3，两级即到头
        template <class Regs, std::size_t NFunct7Rows>
        constexpr handler_fn<Regs> resolve_compressed(const table<Regs, NFunct7Rows, true>& tab,
                                                      std::uint32_t                       inst) noexcept {
            return tab.by_quadrant[quadrant_of(inst)][compressed_funct3_of(inst)].fn;
        }

        /// 32 位指令：opcode → funct3，需要区分 funct7 的再加一级。
        /// opcode_of 丢掉了低两位，故 32 位指令恒为 0b11 是这张表成立的前提：
        /// 低两位非 0b11 的编码绝不能进来，否则会撞上合法 opcode（如 0x01 撞 LOAD）。
        template <class Regs, std::size_t NFunct7Rows, bool HasC>
        constexpr handler_fn<Regs> resolve_wide(const table<Regs, NFunct7Rows, HasC>& tab,
                                                std::uint32_t                      inst) noexcept {
            if (is_compressed(inst))
                return nullptr;
            const cell<Regs>& slot = tab.by_opcode[opcode_of(inst)][funct3_of(inst)];
            if (slot.is_end())
                return slot.fn;
            return tab.by_funct7[slot.funct7_row][funct7_of(inst)];
        }

    } // namespace detail

    /// 两条并列的解码路径，各自 2~3 级：
    ///   16 位：by_quadrant[quadrant][cfunct3]                     固定两级
    ///   32 位：by_opcode[opcode][funct3] → 需要时再 by_funct7       两到三级
    /// 判据只有 inst[1:0]：非 0b11 必是 16 位编码，启用 C 才查压缩表；
    /// 未启用 C 时它没有处理器，resolve_wide 也拒绝它 → nullptr → illegal_instruction。
    /// 返回 nullptr 表示该编码未注册；执行路径不走这个返回值，见 execute
    template <class Regs, std::size_t NFunct7Rows, bool HasC>
    constexpr handler_fn<Regs> lookup(const table<Regs, NFunct7Rows, HasC>& tab,
                                      std::uint32_t                        inst) noexcept {
        if constexpr (HasC) {
            if (is_compressed(inst))
                return detail::resolve_compressed(tab, inst);
        }
        return detail::resolve_wide(tab, inst);
    }

    /// 查表并执行；未注册即抛 illegal_instruction
    /// Regs 由表推导，传 vcpu 会推导冲突：指令层只接触寄存器组
    /// 不接返回值：错误一律异常穿透，处理器内部同样如此
    template <class Regs, std::size_t NFunct7Rows, bool HasC>
    void execute(const table<Regs, NFunct7Rows, HasC>& tab,
                 Regs&                                 regs,
                 vram&                                 mem,
                 vio&                                  io,
                 std::uint32_t                         inst) {
        const handler_fn<Regs> fn = lookup(tab, inst);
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
