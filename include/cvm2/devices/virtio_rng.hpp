#pragma once

/// virtio-mmio 传输层上的 virtio-entropy 设备（modern split ring，virtio 1.0）。
///
/// 控制面与 virtio_blk 同一套寄存器布局；差异只在设备号（4）与请求服务：
/// 协议没有配置区，驱动把一块可写缓冲挂上队列，设备把随机字节填满即完成。
/// 随机源是宿主 std::random_device（Linux 上落到 getrandom），
/// 请求频率低、缓冲小，系统调用的成本可忽略。
///
/// 引入它的动机：解释器执行下 jent_entropy_init 之类靠测执行抖动收熵的
/// 初始化要耗分钟级墙钟，而 CRNG 没就绪还会卡住后续 getrandom 的用户态。
/// 有这个设备，内核初始化 CRNG 直接走 hwrng，两类延迟一起消失。
///
/// 本机单核单访问者：请求服务在敲门铃的 store 里同步完成，与块设备一致。

#include <bit>
#include <cstdint>
#include <cstring>
#include <random>

#include "cvm2/core/trap.hpp"

namespace cvm2 {

    class virtio_rng {
    public:
        // ---- 平台参数：窗口位置与宽度（块设备 0x1000'0000，本机紧随其后）----
        static constexpr std::uint64_t base_addr   = 0x1000'1000;
        static constexpr std::uint64_t window_size = 0x1000;
        /// PLIC 的中断源号；没有控制器时这个号码不参与任何判定
        static constexpr unsigned irq_source = 3;
        /// 仅作标识，无语义
        static constexpr std::uint32_t vendor_id = 0x6376'6d76;

        // ---- 寄存器偏移（virtio 1.0 §4.2.2，与块设备同一张表）----
        static constexpr std::uint32_t reg_magic_value         = 0x000;
        static constexpr std::uint32_t reg_version             = 0x004;
        static constexpr std::uint32_t reg_device_id           = 0x008;
        static constexpr std::uint32_t reg_vendor_id           = 0x00c;
        static constexpr std::uint32_t reg_device_features     = 0x010;
        static constexpr std::uint32_t reg_device_features_sel = 0x014;
        static constexpr std::uint32_t reg_driver_features     = 0x020;
        static constexpr std::uint32_t reg_driver_features_sel = 0x024;
        static constexpr std::uint32_t reg_queue_sel           = 0x030;
        static constexpr std::uint32_t reg_queue_num_max       = 0x034;
        static constexpr std::uint32_t reg_queue_num           = 0x038;
        static constexpr std::uint32_t reg_queue_ready         = 0x044;
        static constexpr std::uint32_t reg_queue_notify        = 0x050;
        static constexpr std::uint32_t reg_interrupt_status    = 0x060;
        static constexpr std::uint32_t reg_interrupt_ack       = 0x064;
        static constexpr std::uint32_t reg_status              = 0x070;
        static constexpr std::uint32_t reg_queue_desc_low      = 0x080;
        static constexpr std::uint32_t reg_queue_desc_high     = 0x084;
        static constexpr std::uint32_t reg_queue_avail_low     = 0x090;
        static constexpr std::uint32_t reg_queue_avail_high    = 0x094;
        static constexpr std::uint32_t reg_queue_used_low      = 0x0a0;
        static constexpr std::uint32_t reg_queue_used_high     = 0x0a4;
        static constexpr std::uint32_t reg_config_generation   = 0x0fc;

        static constexpr std::uint32_t queue_num_max = 8;

        // ---- 设备状态位（§2.1）----
        static constexpr std::uint32_t st_acknowledge = 1u << 0;
        static constexpr std::uint32_t st_driver      = 1u << 1;
        static constexpr std::uint32_t st_driver_ok   = 1u << 2;
        static constexpr std::uint32_t st_features_ok = 1u << 3;
        static constexpr std::uint32_t st_failed      = 1u << 7;

        // ---- 特性位：只提供 VERSION_1，其余一律不可协商 ----
        static constexpr std::uint64_t f_version_1 = 1ull << 32;

        // ---- 描述符标志 ----
        static constexpr std::uint16_t d_next  = 1u << 0;
        static constexpr std::uint16_t d_write = 1u << 1;

        using dma_read_fn  = trap_ptr (*)(void*, std::uint64_t, void*, std::uint64_t);
        using dma_write_fn = trap_ptr (*)(void*, std::uint64_t, const void*, std::uint64_t);

        static_assert(std::endian::native == std::endian::little,
                      "virtio 环结构按小端布局，本模块假定宿主与客户机同为小端");

        virtio_rng() = default;
        virtio_rng(const virtio_rng&)            = delete;
        virtio_rng& operator=(const virtio_rng&) = delete;

        // ---- 宿主侧装配 ----

        void attach_dma(void* self, dma_read_fn r, dma_write_fn w) noexcept {
            dma_self_  = self;
            dma_read_  = r;
            dma_write_ = w;
        }

        /// 中断线电平：有未应答的中断位就拉高。轮询与接中断线共用这一个真值
        bool irq_line() const noexcept {
            return int_status_ != 0;
        }

        /// 装配时由总线按源号分一位过来；状态一变就自己置位
        void attach_irq_lines(std::uint64_t* word, unsigned bit) noexcept {
            irq_word_ = word;
            irq_mask_ = std::uint64_t{1} << bit;
        }

        /// 上电复位：寄存器状态清空
        void reset() noexcept {
            status_           = 0;
            dev_features_sel_ = 0;
            drv_features_sel_ = 0;
            driver_features_  = 0;
            queue_sel_        = 0;
            queue_num_        = 0;
            queue_ready_      = 0;
            desc_             = 0;
            avail_            = 0;
            used_             = 0;
            last_avail_       = 0;
            int_status_       = 0;
            refresh_irq();
        }

        // ---- 窗口访问（存储层转发；off 相对窗口基址）。无配置区 ----

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if (off >= reg_config_generation)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            if (w != 4 || (off & 3) != 0)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read_reg(static_cast<std::uint32_t>(off))), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            if (sizeof(T) != 4 || (off & 3) != 0 || off >= reg_config_generation)
                return make_trap(memory_fault{off, sizeof(T), memory_fault::access::store});
            write_reg(static_cast<std::uint32_t>(off), static_cast<std::uint32_t>(v));
            return nullptr;
        }

    private:
        /// 把中断线同步到总线那一位：完成通知与应答都会改 int_status_
        void refresh_irq() noexcept {
            if (irq_word_ == nullptr)
                return;
            if (int_status_ != 0)
                *irq_word_ |= irq_mask_;
            else
                *irq_word_ &= ~irq_mask_;
        }

        // ---- 寄存器读 ----
        std::uint32_t read_reg(std::uint32_t off) const {
            switch (off) {
                case reg_magic_value:      return 0x7472'6976; // "virt"
                case reg_version:          return 2;           // modern
                case reg_device_id:        return 4;           // entropy source
                case reg_vendor_id:        return vendor_id;
                case reg_device_features:  return dev_features_sel_ == 0
                                               ? static_cast<std::uint32_t>(f_version_1)
                                               : static_cast<std::uint32_t>(f_version_1 >> 32);
                case reg_queue_num_max:    return queue_num_max;
                case reg_queue_ready:      return queue_ready_;
                case reg_interrupt_status: return int_status_;
                case reg_status:           return status_;
                case reg_config_generation: return 0;
                default:                   return 0;
            }
        }

        // ---- 寄存器写：与块设备同一套控制面，只差队列号判定 ----
        void write_reg(std::uint32_t off, std::uint32_t v) {
            switch (off) {
                case reg_device_features_sel: dev_features_sel_ = v & 1; break;
                case reg_driver_features_sel: drv_features_sel_ = v & 1; break;
                case reg_driver_features:
                    if (drv_features_sel_ == 0)
                        driver_features_ = (driver_features_ & ~0xFFFF'FFFFull) | v;
                    else
                        driver_features_ = (driver_features_ & 0xFFFF'FFFFull) |
                                           (static_cast<std::uint64_t>(v) << 32);
                    break;
                case reg_queue_sel:      queue_sel_ = v; break;
                case reg_queue_num:      if (queue_sel_ == 0) queue_num_ = v; break;
                case reg_queue_ready:    if (queue_sel_ == 0) queue_ready_ = v & 1; break;
                case reg_queue_notify:   if (v == 0) serve_queue(); break;
                case reg_interrupt_ack:  int_status_ &= ~v; refresh_irq(); break;
                case reg_status:         write_status(v); break;
                case reg_queue_desc_low:  desc_ = (desc_ & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_desc_high: desc_ = (desc_ & 0xFFFF'FFFFull) |
                                           (static_cast<std::uint64_t>(v) << 32); break;
                case reg_queue_avail_low:  avail_ = (avail_ & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_avail_high: avail_ = (avail_ & 0xFFFF'FFFFull) |
                                            (static_cast<std::uint64_t>(v) << 32); break;
                case reg_queue_used_low:   used_ = (used_ & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_used_high:  used_ = (used_ & 0xFFFF'FFFFull) |
                                            (static_cast<std::uint64_t>(v) << 32); break;
                default: break; // 只读寄存器：写被忽略
            }
        }

        void write_status(std::uint32_t v) {
            if (v == 0) { // 写零即整台设备复位
                reset();
                return;
            }
            const bool was_ok = (status_ & st_features_ok) != 0;
            status_           = v;
            if ((v & st_features_ok) != 0 && !was_ok &&
                (driver_features_ & f_version_1) == 0)
                status_ |= st_failed;
        }

        // ---- DMA 封装 ----
        bool dma_in(std::uint64_t pa, void* dst, std::uint64_t len) {
            return dma_read_ != nullptr && dma_read_(dma_self_, pa, dst, len) == nullptr;
        }
        bool dma_out(std::uint64_t pa, const void* src, std::uint64_t len) {
            return dma_write_ != nullptr && dma_write_(dma_self_, pa, src, len) == nullptr;
        }

        template <class T>
        static T le_get(const std::byte* p) noexcept {
            T v;
            std::memcpy(&v, p, sizeof v);
            return v;
        }
        template <class T>
        static void le_put(std::byte* p, T v) noexcept {
            std::memcpy(p, &v, sizeof v);
        }

        // ---- 描述符与请求服务 ----
        struct descriptor {
            std::uint64_t addr  = 0;
            std::uint32_t len   = 0;
            std::uint16_t flags = 0;
            std::uint16_t next  = 0;
        };

        bool read_desc(std::uint16_t i, descriptor& d) {
            std::byte b[16];
            if (!dma_in(desc_ + 16ull * i, b, 16))
                return false;
            d.addr  = le_get<std::uint64_t>(b);
            d.len   = le_get<std::uint32_t>(b + 8);
            d.flags = le_get<std::uint16_t>(b + 12);
            d.next  = le_get<std::uint16_t>(b + 14);
            return true;
        }

        /// 填一块宿主缓冲：随机源按 4 字节一取，余数单独补。
        /// 缓冲小（内核 hwrng 每次至多几百字节），系统调用成本可忽略
        static void fill_random(std::byte* p, std::uint64_t n) {
            std::random_device&              dev = source();
            while (n >= 4) {
                const std::uint32_t r = dev();
                std::memcpy(p, &r, 4);
                p += 4;
                n -= 4;
            }
            if (n != 0) {
                const std::uint32_t r = dev();
                std::memcpy(p, &r, static_cast<std::size_t>(n));
            }
        }

        static std::random_device& source() {
            static std::random_device dev;
            return dev;
        }

        /// 服务一条描述符链：链上每个可写描述符填满随机字节。
        /// 语义按 §5.5.6：设备把缓冲填满，读到的就是收到的长度
        struct served {
            std::uint32_t len    = 0;
            std::uint8_t  status = 0;
        };

        served serve_one(std::uint16_t head) {
            served out{};
            std::uint32_t filled = 0;
            std::uint16_t i      = head;
            for (unsigned n = 0; n < 16; ++n) {
                descriptor d;
                if (!read_desc(i, d))
                    break;
                if ((d.flags & d_write) != 0 && d.len != 0) {
                    std::byte buf[256];
                    std::uint64_t left = d.len;
                    std::uint64_t at   = d.addr;
                    while (left != 0) {
                        const std::uint64_t chunk = left < sizeof buf ? left : sizeof buf;
                        fill_random(buf, chunk);
                        if (!dma_out(at, buf, chunk))
                            return out; // DMA 失败：不写 used 环，驱动按超时处理
                        at += chunk;
                        left -= chunk;
                    }
                    filled += d.len;
                }
                if ((d.flags & d_next) == 0)
                    break;
                i = d.next;
            }
            out.len = filled;
            return out;
        }

        void serve_queue() {
            if (queue_ready_ == 0 || queue_num_ == 0 || (status_ & st_driver_ok) == 0)
                return;
            if (desc_ == 0 || avail_ == 0 || used_ == 0)
                return;
            std::byte b[2];
            if (!dma_in(avail_ + 2, b, 2))
                return;
            const std::uint16_t avail_idx = le_get<std::uint16_t>(b);
            while (static_cast<std::uint16_t>(last_avail_) != avail_idx) {
                const std::uint16_t slot = static_cast<std::uint16_t>(last_avail_ % queue_num_);
                if (!dma_in(avail_ + 4 + 2ull * slot, b, 2))
                    return;
                const std::uint16_t head = le_get<std::uint16_t>(b);
                const served       s    = serve_one(head);
                push_used(head, s.len);
                ++last_avail_;
            }
            int_status_ |= 1; // used ring 更新通知
            refresh_irq();
        }

        void push_used(std::uint16_t id, std::uint32_t len) {
            std::byte b[2];
            if (!dma_in(used_ + 2, b, 2))
                return;
            const std::uint16_t idx = le_get<std::uint16_t>(b);
            std::byte           e[8];
            le_put<std::uint32_t>(e, id);
            le_put<std::uint32_t>(e + 4, len);
            if (!dma_out(used_ + 4 + 8ull * (idx % queue_num_), e, 8))
                return;
            le_put<std::uint16_t>(b, static_cast<std::uint16_t>(idx + 1));
            dma_out(used_ + 2, b, 2);
        }

        // ---- 状态 ----
        std::uint32_t status_           = 0;
        std::uint32_t dev_features_sel_ = 0;
        std::uint32_t drv_features_sel_ = 0;
        std::uint64_t driver_features_  = 0;
        std::uint32_t queue_sel_        = 0;
        std::uint32_t queue_num_        = 0;
        std::uint32_t queue_ready_      = 0;
        std::uint32_t int_status_       = 0;
        /// 总线中断位图里属于本设备的那一位；未装配时为空
        std::uint64_t* irq_word_ = nullptr;
        std::uint64_t  irq_mask_ = 0;
        std::uint64_t desc_             = 0;
        std::uint64_t avail_            = 0;
        std::uint64_t used_             = 0;
        std::uint32_t last_avail_       = 0;

        void*         dma_self_  = nullptr;
        dma_read_fn   dma_read_  = nullptr;
        dma_write_fn  dma_write_ = nullptr;
    };

} // namespace cvm2
