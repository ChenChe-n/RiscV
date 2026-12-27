#pragma once

/// virtio-mmio 传输层上的 virtio-net 设备（modern split ring，virtio 1.0）。
///
/// 两条队列：0 号接收、1 号发送，与 Linux 的 virtio_net 驱动约定一致。
/// 特性只给三项——VERSION_1、MAC、STATUS。少开一项就少一整条要维护的路径，
/// 而且每一项都直接决定下面这些常量，改之前先回到规范核对：
///   不开 MRG_RXBUF  ⇒ 一帧占一个缓冲，num_buffers 恒零；但 VERSION_1
///                      的头仍恒 12 字节，两个方向都按 12 字节读写
///   不开 CSUM/GSO   ⇒ 设备既不验校验和也不分段，帧原样进出宿主
///
/// 两个方向不对称，这是与块设备最大的差别，也是引入它最容易踩的坑：
///
///   TX 与 blk 同构：客户机敲门铃 → 设备同步取帧 → 交宿主 → 写 used。
///   RX 不能照抄。客户机挂好缓冲、notify 一次之后就不会再敲铃，而帧什么
///   时候到由宿主网络决定，可能一分钟以后。所以设备自带一段有界暂存，
///   宿主在主循环里调 pump()：先从后端拉帧进暂存，再投进已经挂好的缓冲。
///   把 RX 也写成 kick 驱动的话，表现是 ping 永远不通，而且一个错误都不报。
///
/// 队列是数组（两条），不是 blk/rng 那种单队列：协议上 RX 与 TX 必须分开，
/// 合成一条会让驱动的 get_buf 认错方向。
///
/// 本机单核单访问者：寄存器写入在 store 里当场生效，数据面全部经 DMA。
/// 与其余设备一样，这里不认识内存子系统类型，宿主把物理读写入口挂进来。

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>

#include "cvm2/core/trap.hpp"
#include "cvm2/devices/virtio_network/backend.hpp"

namespace cvm2 {

    class virtio_net {
    public:
        // ---- 平台参数：窗口位置与宽度（熵源 0x1000'1000 之后）----
        static constexpr std::uint64_t base_addr   = 0x1000'2000;
        static constexpr std::uint64_t window_size = 0x1000;
        /// PLIC 的中断源号；没有控制器时这个号码不参与任何判定
        static constexpr unsigned irq_source = 4;
        /// 仅作标识，与其余虚拟设备一致
        static constexpr std::uint32_t vendor_id = 0x6376'6d76;
        /// virtio 设备号：1 = network
        static constexpr std::uint32_t device_id = 1;

        static constexpr std::uint32_t queue_num_max = 256;
        static constexpr std::uint32_t queue_count   = 2;
        static constexpr std::uint32_t queue_rx      = 0;
        static constexpr std::uint32_t queue_tx      = 1;

        /// virtio_net_hdr_v1：flags(1) gso_type(1) hdr_len(2) gso_size(2)
        /// csum_start(2) csum_offset(2) num_buffers(2)。VERSION_1 设备的
        /// 头恒 12 字节（num_buffers 无条件存在，位形与带 MRG_RXBUF 的
        /// 旧布局一致）；本设备不开 MRG_RXBUF，num_buffers 恒零但不许少——
        /// 少这 2 字节，客户机的帧就整体错位 2 字节，全部包被静默丢弃
        static constexpr std::uint32_t hdr_size = 12;

        // ---- 寄存器偏移（virtio 1.0 §4.2.2，与其余 virtio 设备同一张表）----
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
        static constexpr std::uint32_t reg_config              = 0x100;

        /// 配置区：mac(6) status(2) max_virtqueue_pairs(2) mtu(2)。
        /// 后两项只在协商了 MQ / MTU 特性时才该被读，填上是为了让驱动
        /// 万一读了也拿到合理值，而不是零
        static constexpr std::uint32_t config_size = 12;

        // ---- 设备状态位（§2.1）----
        static constexpr std::uint32_t st_acknowledge = 1u << 0;
        static constexpr std::uint32_t st_driver      = 1u << 1;
        static constexpr std::uint32_t st_driver_ok   = 1u << 2;
        static constexpr std::uint32_t st_features_ok = 1u << 3;
        static constexpr std::uint32_t st_failed      = 1u << 7;

        // ---- 特性位 ----
        static constexpr std::uint64_t f_mac       = 1ull << 5;
        static constexpr std::uint64_t f_status    = 1ull << 16;
        static constexpr std::uint64_t f_version_1 = 1ull << 32;
        static constexpr std::uint64_t features    = f_mac | f_status | f_version_1;

        // ---- 描述符标志 ----
        static constexpr std::uint16_t d_next  = 1u << 0;
        static constexpr std::uint16_t d_write = 1u << 1;

        using dma_read_fn  = trap_ptr (*)(void*, std::uint64_t, void*, std::uint64_t);
        using dma_write_fn = trap_ptr (*)(void*, std::uint64_t, const void*, std::uint64_t);

        static_assert(std::endian::native == std::endian::little,
                      "virtio 环结构按小端布局，本模块假定宿主与客户机同为小端");

        virtio_net() = default;
        virtio_net(const virtio_net&)            = delete;
        virtio_net& operator=(const virtio_net&) = delete;

        // ---- 宿主侧装配 ----

        void attach_dma(void* self, dma_read_fn r, dma_write_fn w) noexcept {
            dma_self_  = self;
            dma_read_  = r;
            dma_write_ = w;
        }

        /// 挂宿主网络后端。挂上即链路 up；不挂时设备照样能握手、能建队列，
        /// 但收发全不通、配置区 status 报链路 down——这正是「未启用即不存在」
        /// 该有的样子：不给它后端，它就不该假装网络在
        void attach_backend(const net_backend& b) noexcept {
            backend_ = b;
            ++config_gen_;
        }

        void detach_backend() noexcept {
            backend_ = net_backend{};
            ++config_gen_;
        }

        bool link_up() const noexcept {
            return backend_.attached();
        }

        /// MAC 由宿主任定（真实网卡也读自硬件），默认取 QEMU 的前缀段，
        /// 便于和习惯里的 52:54:00 对上
        void set_mac(const std::uint8_t mac[6]) noexcept {
            std::memcpy(mac_, mac, 6);
            ++config_gen_;
        }
        const std::uint8_t* mac() const noexcept {
            return mac_;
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

        /// 上电复位：寄存器与队列清空，MAC 与后端保持（它们属于装配，不是
        /// 机器状态）。统计计数也保留——宿主诊断要看的是整台机器的累计值
        void reset() noexcept {
            status_           = 0;
            dev_features_sel_ = 0;
            drv_features_sel_ = 0;
            driver_features_  = 0;
            queue_sel_        = 0;
            int_status_       = 0;
            q_                = {};
            shadow_           = queue_state{};
            refresh_irq();
        }

        // ---- 宿主主循环的入口 ----
        //
        // 接收方向只能由宿主来推：设备自己不知道帧什么时候到。调用频率
        // 由宿主定（console 里是每若干步一次），不在 vm::step() 里，
        // 否则每条指令都多一次后端探测。发送暂存的重试也在这里做
        void pump() {
            drain_tx();
            fill_rx();
        }

        /// 累计计数，宿主诊断与测试判据用
        std::uint64_t tx_frames() const noexcept { return tx_sent_; }
        std::uint64_t tx_dropped() const noexcept { return tx_dropped_; }
        std::uint64_t rx_frames() const noexcept { return rx_sent_; }
        std::uint64_t rx_dropped() const noexcept { return rx_dropped_; }
        /// 缓冲装不下而被归还的次数（帧本身仍在暂存里等下一个缓冲）
        std::uint64_t rx_short() const noexcept { return rx_short_; }

        // ---- 窗口访问（存储层转发；off 相对窗口基址）----

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            if (off >= reg_config) {
                const std::uint64_t c = off - reg_config;
                if (w > 4 || c + w > config_size)
                    return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
                std::uint32_t v = 0;
                for (std::uint32_t i = 0; i < w; ++i)
                    v |= static_cast<std::uint32_t>(config_byte(static_cast<std::uint32_t>(c + i)))
                         << (8 * i);
                return {static_cast<T>(v), trap_ptr{}};
            }
            if (w != 4 || (off & 3) != 0)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read_reg(static_cast<std::uint32_t>(off))), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            // 配置区没有可写字段：本设备不开 MQ / MTU，MAC 由宿主给
            if (sizeof(T) != 4 || (off & 3) != 0 || off >= reg_config)
                return make_trap(memory_fault{off, sizeof(T), memory_fault::access::store});
            write_reg(static_cast<std::uint32_t>(off), static_cast<std::uint32_t>(v));
            return nullptr;
        }

    private:
        struct queue_state {
            std::uint32_t num        = 0;
            std::uint32_t ready      = 0;
            std::uint64_t desc       = 0;
            std::uint64_t avail      = 0;
            std::uint64_t used       = 0;
            std::uint32_t last_avail = 0;
        };

        struct descriptor {
            std::uint64_t addr  = 0;
            std::uint32_t len   = 0;
            std::uint16_t flags = 0;
            std::uint16_t next  = 0;
        };

        /// 宿主与设备之间搬运的一帧，约 1.5 KB。收发各留一条深队列，
        /// 宿主内存不是约束；设备对象由宿主堆分配，深度不占栈
        struct frame_buffer {
            std::uint32_t len  = 0;
            std::uint8_t  data[net_frame_max] = {};
        };

        static constexpr unsigned backlog_depth = 4096;
        static constexpr unsigned chain_limit   = 256;

        /// 描述符链上限与 queue_num_max 对齐：再多按损坏处理，避免环里
        /// 自指时死循环
        enum class delivery { ok, no_buffer, too_small, failed };

        // ---- 中断 ----
        void refresh_irq() noexcept {
            if (irq_word_ == nullptr)
                return;
            if (int_status_ != 0)
                *irq_word_ |= irq_mask_;
            else
                *irq_word_ &= ~irq_mask_;
        }

        /// used 环一推进就置中断位，单点收口，免得各处漏置
        void note_used() noexcept {
            int_status_ |= 1;
            refresh_irq();
        }

        // ---- 寄存器读 ----
        std::uint32_t read_reg(std::uint32_t off) const {
            switch (off) {
                case reg_magic_value:      return 0x7472'6976; // "virt"
                case reg_version:          return 2;           // modern
                case reg_device_id:        return device_id;
                case reg_vendor_id:        return vendor_id;
                case reg_device_features:  return dev_features_sel_ == 0
                                               ? static_cast<std::uint32_t>(features)
                                               : static_cast<std::uint32_t>(features >> 32);
                case reg_queue_num_max:    return queue_num_max;
                case reg_queue_ready:      return selected().ready;
                case reg_interrupt_status: return int_status_;
                case reg_status:           return status_;
                case reg_config_generation: return config_gen_;
                default:                   return 0;
            }
        }

        // ---- 寄存器写 ----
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
                case reg_queue_sel:    queue_sel_ = v; break;
                case reg_queue_num:    selected().num = v; break;
                case reg_queue_ready:  selected().ready = v & 1; break;
                case reg_queue_notify: if (v < queue_count) serve(v); break;
                case reg_interrupt_ack: int_status_ &= ~v; refresh_irq(); break;
                case reg_status:       write_status(v); break;
                case reg_queue_desc_low:  selected().desc = (selected().desc & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_desc_high: selected().desc = (selected().desc & 0xFFFF'FFFFull) |
                                                            (static_cast<std::uint64_t>(v) << 32); break;
                case reg_queue_avail_low:  selected().avail = (selected().avail & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_avail_high: selected().avail = (selected().avail & 0xFFFF'FFFFull) |
                                                              (static_cast<std::uint64_t>(v) << 32); break;
                case reg_queue_used_low:   selected().used = (selected().used & ~0xFFFF'FFFFull) | v; break;
                case reg_queue_used_high:  selected().used = (selected().used & 0xFFFF'FFFFull) |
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
            // FEATURES_OK 是驱动与设备的约定点：没协商到 VERSION_1 就不许通过
            if ((v & st_features_ok) != 0 && !was_ok &&
                (driver_features_ & f_version_1) == 0)
                status_ |= st_failed;
        }

        queue_state& selected() noexcept {
            return queue_sel_ < queue_count ? q_[queue_sel_] : shadow_;
        }
        const queue_state& selected() const noexcept {
            return queue_sel_ < queue_count ? q_[queue_sel_] : shadow_;
        }

        // ---- 配置区 ----
        std::uint8_t config_byte(std::uint32_t i) const noexcept {
            switch (i) {
                case 0: case 1: case 2: case 3: case 4: case 5:
                    return mac_[i];
                case 6: return static_cast<std::uint8_t>(link_up() ? 1u : 0u);
                case 7: return 0;
                case 8: return 1; // max_virtqueue_pairs
                case 9: return 0;
                case 10: return static_cast<std::uint8_t>(mtu & 0xFFu);
                case 11: return static_cast<std::uint8_t>(mtu >> 8);
                default: return 0;
            }
        }

        // ---- DMA ----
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

        bool read_u16(std::uint64_t pa, std::uint16_t& out) {
            std::byte b[2];
            if (!dma_in(pa, b, 2))
                return false;
            out = le_get<std::uint16_t>(b);
            return true;
        }

        /// 描述符表基址由调用方给，不从 queue_sel_ 取：服务时两条队列可能
        /// 都挂着缓冲，寄存器的选择跟「正在服务哪一条」不是一回事
        bool read_desc(std::uint64_t base, std::uint16_t i, descriptor& d) {
            std::byte b[16];
            if (!dma_in(base + 16ull * i, b, 16))
                return false;
            d.addr  = le_get<std::uint64_t>(b);
            d.len   = le_get<std::uint32_t>(b + 8);
            d.flags = le_get<std::uint16_t>(b + 12);
            d.next  = le_get<std::uint16_t>(b + 14);
            return true;
        }

        bool chain_bytes(std::uint64_t base, std::uint16_t head, std::uint64_t& total,
                         bool& all_writable) {
            total        = 0;
            all_writable = true;
            std::uint16_t i = head;
            for (unsigned n = 0; n < chain_limit; ++n) {
                descriptor d;
                if (!read_desc(base, i, d))
                    return false;
                total += d.len;
                if ((d.flags & d_write) == 0)
                    all_writable = false;
                if ((d.flags & d_next) == 0)
                    return true;
                i = d.next;
            }
            return false;
        }

        /// 从链上 skip 字节处起读 len 字节到 dst，可以跨描述符
        bool read_chain(std::uint64_t base, std::uint16_t head, std::uint32_t skip,
                        std::uint8_t* dst, std::uint32_t len) {
            std::uint64_t skipped = 0;
            std::uint32_t done    = 0;
            std::uint16_t i       = head;
            for (unsigned n = 0; n < chain_limit; ++n) {
                descriptor d;
                if (!read_desc(base, i, d))
                    return false;
                std::uint32_t begin = 0;
                if (skipped < skip) {
                    const std::uint64_t need = skip - skipped;
                    if (need >= d.len) {
                        skipped += d.len;
                        begin = d.len; // 整段跳过
                    } else {
                        begin   = static_cast<std::uint32_t>(need);
                        skipped = skip;
                    }
                }
                if (begin < d.len && done < len) {
                    const std::uint32_t room = d.len - begin;
                    const std::uint32_t take = (len - done) < room ? (len - done) : room;
                    if (!dma_in(d.addr + begin, dst + done, take))
                        return false;
                    done += take;
                }
                if (done == len)
                    return true;
                if ((d.flags & d_next) == 0)
                    break;
                i = d.next;
            }
            return done == len;
        }

        bool write_chain(std::uint64_t base, std::uint16_t head, std::uint32_t skip,
                         const std::uint8_t* src, std::uint32_t len) {
            std::uint64_t skipped = 0;
            std::uint32_t done    = 0;
            std::uint16_t i       = head;
            for (unsigned n = 0; n < chain_limit; ++n) {
                descriptor d;
                if (!read_desc(base, i, d))
                    return false;
                std::uint32_t begin = 0;
                if (skipped < skip) {
                    const std::uint64_t need = skip - skipped;
                    if (need >= d.len) {
                        skipped += d.len;
                        begin = d.len;
                    } else {
                        begin   = static_cast<std::uint32_t>(need);
                        skipped = skip;
                    }
                }
                if (begin < d.len && done < len) {
                    const std::uint32_t room = d.len - begin;
                    const std::uint32_t take = (len - done) < room ? (len - done) : room;
                    if (!dma_out(d.addr + begin, src + done, take))
                        return false;
                    done += take;
                }
                if (done == len)
                    return true;
                if ((d.flags & d_next) == 0)
                    break;
                i = d.next;
            }
            return done == len;
        }

        bool push_used(queue_state& q, std::uint16_t id, std::uint32_t len) {
            if (q.used == 0 || q.num == 0)
                return false;
            std::uint16_t idx = 0;
            if (!read_u16(q.used + 2, idx))
                return false;
            std::byte e[8];
            le_put<std::uint32_t>(e, id);
            le_put<std::uint32_t>(e + 4, len);
            if (!dma_out(q.used + 4 + 8ull * (idx % q.num), e, 8))
                return false;
            std::byte b[2];
            le_put<std::uint16_t>(b, static_cast<std::uint16_t>(idx + 1));
            dma_out(q.used + 2, b, 2);
            note_used();
            return true;
        }

        /// 队列能不能服务：五样都齐才动。少一样就静默返回，驱动按超时处理
        bool queue_live(const queue_state& q) const noexcept {
            return q.ready != 0 && q.num != 0 && (status_ & st_driver_ok) != 0 && q.desc != 0 &&
                   q.avail != 0 && q.used != 0;
        }

        // ---- 发送方向：取帧、交后端、写 used ----
        void take_tx(std::uint64_t base, std::uint16_t head) {
            std::uint64_t total    = 0;
            bool          writable = true;
            if (!chain_bytes(base, head, total, writable)) {
                ++tx_dropped_;
                return;
            }
            if (total < hdr_size) {
                ++tx_dropped_;
                return;
            }
            const std::uint64_t payload = total - hdr_size;
            if (payload > net_frame_max) {
                ++tx_dropped_;
                return;
            }
            frame_buffer f;
            f.len = static_cast<std::uint32_t>(payload);
            if (f.len != 0 && !read_chain(base, head, hdr_size, f.data, f.len)) {
                ++tx_dropped_;
                return;
            }
            // 帧头里的 flags 只在协商了 CSUM / GSO 时才有意义，本设备两项都没开，
            // 驱动按规范必须清零。这里不检查：非零也照原样发，检查只会把驱动侧
            // 的一个 bug 变成设备侧的丢包，反而更难查
            if (backend_.attached() && tx_count_ == 0 &&
                backend_.transmit(backend_.self, f.data, f.len)) {
                ++tx_sent_;
                return;
            }
            tx_push(f);
        }

        void tx_push(const frame_buffer& f) {
            if (tx_count_ == backlog_depth) {
                ++tx_dropped_;
                return;
            }
            tx_backlog_[tx_tail_] = f;
            tx_tail_              = (tx_tail_ + 1) % backlog_depth;
            ++tx_count_;
        }

        void serve_tx() {
            queue_state& q = q_[queue_tx];
            if (!queue_live(q))
                return;
            std::uint16_t avail = 0;
            if (!read_u16(q.avail + 2, avail))
                return;
            while (static_cast<std::uint16_t>(q.last_avail) != avail) {
                const std::uint32_t slot = q.last_avail % q.num;
                std::uint16_t       head = 0;
                if (!read_u16(q.avail + 4 + 2ull * slot, head))
                    return;
                take_tx(q.desc, head);
                // TX 方向设备不往缓冲里写任何东西，used.len 按规范是 0
                push_used(q, head, 0);
                ++q.last_avail;
            }
        }

        void drain_tx() {
            if (!backend_.attached())
                return;
            while (tx_count_ != 0) {
                const frame_buffer& f = tx_backlog_[tx_head_];
                if (!backend_.transmit(backend_.self, f.data, f.len))
                    return; // 后端还满：留到下一轮，不算丢
                ++tx_sent_;
                tx_head_ = (tx_head_ + 1) % backlog_depth;
                --tx_count_;
            }
        }

        // ---- 接收方向：从后端拉、往缓冲投 ----

        /// 从后端取一帧进暂存。暂存满就丢新帧并计数——丢的是最新到的，
        /// 已经排队的帧优先级更高（客户机很可能等着它们）
        bool pull_rx() {
            if (!backend_.attached())
                return false;
            if (rx_count_ == backlog_depth) {
                ++rx_dropped_;
                return false;
            }
            frame_buffer f;
            const std::uint32_t n = backend_.receive(backend_.self, f.data, net_frame_max);
            if (n == 0)
                return false;
            if (n > net_frame_max) { // 后端违约：宁可丢也不越界
                ++rx_dropped_;
                return false;
            }
            f.len               = n;
            rx_backlog_[rx_tail_] = f;
            rx_tail_            = (rx_tail_ + 1) % backlog_depth;
            ++rx_count_;
            return true;
        }

        /// 把暂存队首那一帧投进 RX 队列
        delivery deliver_rx(queue_state& q, const frame_buffer& f) {
            if (!queue_live(q))
                return delivery::no_buffer;
            std::uint16_t avail = 0;
            if (!read_u16(q.avail + 2, avail))
                return delivery::failed;
            if (static_cast<std::uint16_t>(q.last_avail) == avail)
                return delivery::no_buffer;

            const std::uint32_t slot = q.last_avail % q.num;
            std::uint16_t       head = 0;
            if (!read_u16(q.avail + 4 + 2ull * slot, head))
                return delivery::failed;

            std::uint64_t total    = 0;
            bool          writable = true;
            if (!chain_bytes(q.desc, head, total, writable))
                return delivery::failed;

            const std::uint64_t need = hdr_size + static_cast<std::uint64_t>(f.len);
            if (!writable || total < need) {
                // 缓冲装不下这一帧。规范不允许截断——截断的帧在客户机里会变成
                // 校验和错误，比丢包难查。把这个缓冲按零长度归还，帧留在暂存
                // 等下一个：驱动重新挂上的缓冲通常就够大了
                ++rx_short_;
                push_used(q, head, 0);
                ++q.last_avail;
                return delivery::too_small;
            }

            // 头部全零：flags=0、gso_type=0，其余字段没人读
            const std::uint8_t hdr[hdr_size] = {};
            if (!write_chain(q.desc, head, 0, hdr, hdr_size))
                return delivery::failed;
            if (f.len != 0 && !write_chain(q.desc, head, hdr_size, f.data, f.len))
                return delivery::failed;
            if (!push_used(q, head, static_cast<std::uint32_t>(need)))
                return delivery::failed;
            ++q.last_avail;
            ++rx_sent_;
            return delivery::ok;
        }

        void fill_rx() {
            for (;;) {
                if (rx_count_ != 0) {
                    const delivery d = deliver_rx(q_[queue_rx], rx_backlog_[rx_head_]);
                    if (d == delivery::ok) {
                        rx_head_ = (rx_head_ + 1) % backlog_depth;
                        --rx_count_;
                        continue;
                    }
                    if (d == delivery::too_small)
                        continue; // 那个缓冲已归还，换下一个试；帧还在队首
                    break;        // 没缓冲或 DMA 坏了
                }
                if (!pull_rx())
                    break;
            }
            // 缓冲用完了，把后端剩下的帧尽量搬进暂存：后端往往只有很小的
            // 队列（socket 接收缓冲），让它长期积压就是在替客户机丢包
            while (rx_count_ < backlog_depth && pull_rx()) {
            }
        }

        void serve(std::uint32_t q) {
            if (q == queue_tx)
                serve_tx();
            else if (q == queue_rx)
                fill_rx();
        }

        // ---- 状态 ----
        std::uint32_t status_           = 0;
        std::uint32_t dev_features_sel_ = 0;
        std::uint32_t drv_features_sel_ = 0;
        std::uint64_t driver_features_  = 0;
        std::uint32_t queue_sel_        = 0;
        std::uint32_t int_status_       = 0;
        std::uint32_t config_gen_       = 0;
        std::array<queue_state, queue_count> q_{};
        /// queue_sel_ 越界时的落点：写进去就消失，不污染任何真队列
        queue_state shadow_{};

        std::uint8_t mac_[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
        static constexpr std::uint16_t mtu = 1500;

        /// 总线中断位图里属于本设备的那一位；未装配时为空
        std::uint64_t* irq_word_ = nullptr;
        std::uint64_t  irq_mask_ = 0;

        void*        dma_self_  = nullptr;
        dma_read_fn  dma_read_  = nullptr;
        dma_write_fn dma_write_ = nullptr;

        net_backend backend_{};

        std::array<frame_buffer, backlog_depth> tx_backlog_{};
        unsigned tx_head_ = 0;
        unsigned tx_tail_ = 0;
        unsigned tx_count_ = 0;
        std::array<frame_buffer, backlog_depth> rx_backlog_{};
        unsigned rx_head_ = 0;
        unsigned rx_tail_ = 0;
        unsigned rx_count_ = 0;

        std::uint64_t tx_sent_    = 0;
        std::uint64_t tx_dropped_ = 0;
        std::uint64_t rx_sent_    = 0;
        std::uint64_t rx_dropped_ = 0;
        std::uint64_t rx_short_   = 0;
    };

} // namespace cvm2
