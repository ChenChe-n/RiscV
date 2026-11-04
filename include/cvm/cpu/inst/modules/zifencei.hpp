#pragma once

/// Zifencei：FENCE.I 一条指令（opcode 0x0F / funct3=1）。
/// 2.1 版规范把它从 I 拆成独立扩展；未启用时这条编码应落到非法指令。
///
/// 取指与数据共用同一块内存，没有指令缓存要同步，所以功能上是空操作；
/// 但「写入的代码随后被取到」这条顺序在多 hart 并行下仍需屏障，
/// 否则别的 hart 可能先看到取指、后看到那次 store

#include <atomic>
#include <cstdint>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::cpu::inst {

    namespace zifencei {

        struct fence_i {
            template <class Regs>
            static void exec(Regs& c, vram&, vio&, std::uint32_t) {
                std::atomic_thread_fence(std::memory_order_acq_rel);
                c.pc += 4;
            }
        };

    } // namespace zifencei

    inline constexpr auto zifencei_set =
        merge(register_function<zifencei::fence_i, inst_info{0x0F, 0x1, any}>());

    template <>
    struct inst_set_of<::cvm::detail::isa::zifencei> {
        static constexpr auto value = zifencei_set;
    };

} // namespace cvm::cpu::inst
