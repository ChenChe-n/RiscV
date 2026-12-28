#pragma once

/// Goldfish RTC：与 QEMU virt 同址的墙上时钟设备，给客户机一个可信的
/// 初始实时钟（Linux 的 rtc-goldfish 驱动在启动时据此设置系统时间）。
/// 时间以纳秒计，取宿主 system_clock（Unix 纪元）加整体偏移；寄存器只接受
/// 4 字节访问，低位读会锁存高位供随后的高位读使用，定时写分半更新。
/// 闹钟在每次寄存器访问或宿主轮询到期时置挂起位，经中断线通知 PLIC。

#include <chrono>
#include <cstdint>

#include "cvm2/core/trap.hpp"

namespace cvm2 {

    class goldfish_rtc {
    public:
        static constexpr std::uint64_t base_addr   = 0x0010'1000;
        static constexpr std::uint64_t window_size = 0x1000;
        static constexpr unsigned      irq_source  = 5;

        /// 宿主当前 Unix 纪元纳秒；客户机看到的墙上时间在它之上叠加偏移
        static std::uint64_t host_now_ns() noexcept {
            using namespace std::chrono;
            return static_cast<std::uint64_t>(
                duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count());
        }
        std::uint64_t now_ns() const noexcept {
            return host_now_ns() + offset_ns_;
        }

        /// 把客户机当前墙上时间设为指定 Unix 纳秒（供测试或宿主校准）
        void set_time_ns(std::uint64_t ns) noexcept {
            offset_ns_ = ns - host_now_ns();
        }

        /// 中断线电平：闹钟挂起且被使能时才拉高
        bool irq_line() const noexcept {
            return irq_pending_ != 0 && irq_enabled_ != 0;
        }
        void attach_irq_lines(std::uint64_t* word, unsigned bit) noexcept {
            irq_word_ = word;
            irq_mask_ = std::uint64_t{1} << bit;
            refresh_irq();
        }

        /// 宿主在定时器采样点调用：闹钟到期即置起中断。没有闹钟在计时时只是
        /// 一次宿主时钟比较；到期点由武装时锁定，之后客户机校时不会重定闹钟。
        void poll() noexcept {
            refresh_alarm();
        }

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || (off & 3u) != 0 || off >= window_size)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            refresh_alarm();
            std::uint32_t value = 0;
            switch (off) {
                case 0x00: { // TIME_LOW：读它时顺带锁存高位，保证 64 位读数不撕裂
                    const std::uint64_t now = now_ns();
                    time_high_ = static_cast<std::uint32_t>(now >> 32);
                    value = static_cast<std::uint32_t>(now);
                    break;
                }
                case 0x04: value = time_high_; break;
                case 0x08: value = static_cast<std::uint32_t>(alarm_next_); break;
                case 0x0C: value = static_cast<std::uint32_t>(alarm_next_ >> 32); break;
                case 0x10: value = irq_enabled_; break;
                case 0x18: value = alarm_running_; break;
                default: break; // 只写寄存器（CLEAR_ALARM/CLEAR_INTERRUPT）与保留偏移读 0
            }
            return {static_cast<T>(value), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            constexpr std::uint32_t w = sizeof(T);
            if (w != 4 || (off & 3u) != 0 || off >= window_size)
                return make_trap(memory_fault{off, w, memory_fault::access::store});
            const std::uint32_t value = static_cast<std::uint32_t>(v);
            switch (off) {
                case 0x00: { // 只替换低 32 位，保持高半部不动
                    const std::uint64_t now = now_ns();
                    const std::uint64_t next = (now & 0xFFFF'FFFF'0000'0000ull) | value;
                    offset_ns_ += next - now;
                    break;
                }
                case 0x04: {
                    const std::uint64_t now = now_ns();
                    const std::uint64_t next =
                        (now & 0x0000'0000'FFFF'FFFFull) | (static_cast<std::uint64_t>(value) << 32);
                    offset_ns_ += next - now;
                    break;
                }
                case 0x08:
                    alarm_next_ = (alarm_next_ & 0xFFFF'FFFF'0000'0000ull) | value;
                    set_alarm();
                    break;
                case 0x0C:
                    alarm_next_ = (alarm_next_ & 0x0000'0000'FFFF'FFFFull) |
                                  (static_cast<std::uint64_t>(value) << 32);
                    break;
                case 0x10:
                    irq_enabled_ = value & 1u;
                    refresh_irq();
                    break;
                case 0x14: // CLEAR_ALARM：撤销计时中的闹钟，不清挂起位
                    alarm_running_ = 0;
                    break;
                case 0x1C: // CLEAR_INTERRUPT：清挂起位
                    irq_pending_ = 0;
                    refresh_irq();
                    break;
                default: break;
            }
            return nullptr;
        }

    private:
        void refresh_alarm() const noexcept {
            if (alarm_running_ == 0 || host_now_ns() < alarm_host_deadline_)
                return;
            alarm_running_ = 0;
            irq_pending_   = 1;
            refresh_irq();
        }
        void set_alarm() noexcept {
            alarm_running_ = 0;
            const std::uint64_t host  = host_now_ns();
            const std::uint64_t guest = host + offset_ns_;
            if (alarm_next_ <= guest) {
                irq_pending_ = 1;
                refresh_irq();
                return;
            }
            alarm_running_ = 1;
            // 对应 QEMU 的 timer_mod(event - tick_offset)：截止点落在宿主时钟上，
            // 客户机随后写 TIME_LOW/HIGH 改变 offset 不会移动这个截止点
            alarm_host_deadline_ = host + (alarm_next_ - guest);
        }
        void refresh_irq() const noexcept {
            if (irq_word_ == nullptr)
                return;
            if (irq_line())
                *irq_word_ |= irq_mask_;
            else
                *irq_word_ &= ~irq_mask_;
        }

        std::uint64_t offset_ns_   = 0;
        mutable std::uint32_t time_high_ = 0;
        std::uint64_t alarm_next_  = 0;
        std::uint64_t alarm_host_deadline_ = 0;
        mutable std::uint32_t alarm_running_ = 0;
        mutable std::uint32_t irq_pending_   = 0;
        std::uint32_t irq_enabled_   = 0;
        std::uint64_t* irq_word_     = nullptr;
        std::uint64_t  irq_mask_     = 0;
    };

} // namespace cvm2
