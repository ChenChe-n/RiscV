#pragma once

/// 指令屏障：只有一条指令，规范把它从基础整数里拆出来成为独立扩展，
/// 未启用时这条编码落到非法指令。
///
/// 取指与数据共用同一块内存，没有指令缓存需要同步，所以功能上是空操作；
/// 但「写入的代码随后被取到」这条顺序仍要挡，编译器的重排与设备的观察
/// 都可能让新指令先于那次写出现。

#include <atomic>
#include <cstdint>

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::detail::exec {

    namespace zifencei {

        struct fence_i {
            template <class Regs, class Mem, class Io>
            CVM_FORCE_INLINE static trap_ptr exec(Regs& c, Mem&, Io&, std::uint32_t) {
                std::atomic_thread_fence(std::memory_order_acq_rel);
                c.pc += 4;
                            return nullptr;
            }
        };

    } // namespace zifencei

    inline constexpr auto zifencei_set =
        merge(register_function<zifencei::fence_i, inst_info{0x0F, 0x1, any}>());

    template <>
    struct inst_set_of<::cvm::isa::zifencei> {
        static constexpr auto value = zifencei_set;
    };

} // namespace cvm::detail::exec
