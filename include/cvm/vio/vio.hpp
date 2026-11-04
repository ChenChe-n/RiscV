#pragma once

/// 机器级共享状态：留给设备后的 I/O 与跨 hart 协作。
/// handler 拿到的只有 vram / vio，拿不到别的 hart 的 regs，
/// 所以「哪块内存被谁写过」「现在谁独占执行」这类跨 hart 事实只能寄存在这里。

#include "cvm/vio/exclusive.hpp"
#include "cvm/vio/reservation.hpp"

namespace cvm {

    class vio {
    public:
        /// LR/SC 的共享写监视
        reservation_monitor& resv() noexcept {
            return resv_;
        }
        const reservation_monitor& resv() const noexcept {
            return resv_;
        }

        /// LR/SC 的独占区仲裁
        exclusive_region& excl() noexcept {
            return excl_;
        }
        const exclusive_region& excl() const noexcept {
            return excl_;
        }

    private:
        reservation_monitor resv_;
        exclusive_region    excl_;
    };

} // namespace cvm
