#pragma once

/// virtio-mmio 传输层上的 virtio-blk 设备（modern split ring，virtio 1.0）。
///
/// 控制面与数据面分开：寄存器窗口里只有控制，数据交换全部经 DMA——
/// 设备通过宿主挂进来的读写函数直接访问客户机物理内存，CPU 不搬数据。
/// DMA 只发生在请求服务里，频率与请求同阶，不走访存热路径。
///
/// 本机是单核单访问者，设备操作在敲门铃的 store 里同步完成：
/// 服务完请求、写完 used 环、置起中断位，然后才轮到下一条指令。
/// 字节序按小端（客户机与宿主一致），无障栅可用。

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/types.h>
#endif

#include "cvm2/core/trap.hpp"

namespace cvm2 {

    class virtio_blk {
    public:
        // ---- 平台参数：窗口位置与宽度 ----
        static constexpr std::uint64_t base_addr   = 0x1000'0000;
        static constexpr std::uint64_t window_size = 0x1000;
        /// PLIC 的中断源号；没有控制器时这个号码不参与任何判定
        static constexpr unsigned irq_source = 2;
        static constexpr std::uint32_t sector_size = 512;
        /// 仅作标识，无语义
        static constexpr std::uint32_t vendor_id   = 0x6376'6d76;

        // ---- 寄存器偏移（virtio 1.0 §4.2.2）----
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
        static constexpr std::uint32_t reg_config              = 0x100; ///< 块配置：容量在 0 偏移

        /// 一台设备一个队列，够裸机驱动与 Linux 早期的单队列用途
        static constexpr std::uint32_t queue_num_max = 256;

        // ---- 设备状态位（§2.1）----
        static constexpr std::uint32_t st_acknowledge = 1u << 0;
        static constexpr std::uint32_t st_driver      = 1u << 1;
        static constexpr std::uint32_t st_driver_ok   = 1u << 2;
        static constexpr std::uint32_t st_features_ok = 1u << 3;
        static constexpr std::uint32_t st_failed      = 1u << 7;

        // ---- 特性位：只提供 VERSION_1，其余一律不可协商 ----
        static constexpr std::uint64_t f_version_1 = 1ull << 32;

        // ---- 块请求（§5.2.6）----
        static constexpr std::uint32_t t_in    = 0;
        static constexpr std::uint32_t t_out   = 1;
        static constexpr std::uint32_t t_flush = 4;
        static constexpr std::uint8_t  s_ok     = 0;
        static constexpr std::uint8_t  s_ioerr  = 1;
        static constexpr std::uint8_t  s_unsupp = 2;

        // ---- 描述符标志 ----
        static constexpr std::uint16_t d_next  = 1u << 0;
        static constexpr std::uint16_t d_write = 1u << 1;

        /// DMA 函数指针：设备不认识内存子系统类型，宿主（vm）把客户机
        /// 物理读写的入口挂进来。挂进去的函数走宿主视图——DMA 不过翻译
        /// 不过保护，与真实设备看物理地址一致
        using dma_read_fn  = trap_ptr (*)(void*, std::uint64_t, void*, std::uint64_t);
        using dma_write_fn = trap_ptr (*)(void*, std::uint64_t, const void*, std::uint64_t);

        static_assert(std::endian::native == std::endian::little,
                      "virtio 环结构按小端布局，本模块假定宿主与客户机同为小端");

        virtio_blk() = default;
        virtio_blk(const virtio_blk&)            = delete;
        virtio_blk& operator=(const virtio_blk&) = delete;
        ~virtio_blk() {
            if (file_ != nullptr)
                std::fclose(file_);
        }

        // ---- 宿主侧装配 ----

        void attach_dma(void* self, dma_read_fn r, dma_write_fn w) noexcept {
            dma_self_  = self;
            dma_read_  = r;
            dma_write_ = w;
        }

        /// 关联宿主文件：记录容量并按请求直接读写文件，不把整盘载入内存；
        /// 写请求穿写到文件，落盘请求刷宿主缓冲。文件不存在则建空盘。
        /// 应先关联文件再定容量；关联后手工改背板不会同步到文件
        bool attach_file(const std::string& path) {
            std::FILE* f = std::fopen(path.c_str(), "r+b");
            if (f == nullptr)
                f = std::fopen(path.c_str(), "w+b");
            if (f == nullptr)
                return false;
            // 盘长必须按 64 位取：Windows 的 long 只有 32 位，ftell 越过
            // 2 GiB 会把大根盘报成 0 扇区，客户机便认为块设备未就绪
            std::error_code ec;
            const auto      n = std::filesystem::file_size(path, ec);
            if (ec) {
                std::fclose(f);
                return false;
            }
            if (file_ != nullptr)
                std::fclose(file_);
            file_ = f;
            file_bytes_ = n;
            disk_.clear(); // 文件背板按需读写，不把整张大盘常驻宿主内存
            return true;
        }

        bool file_backed() const noexcept {
            return file_ != nullptr;
        }

        /// 背板容量，单位扇区。分配即清零
        void set_sectors(std::uint64_t n) {
            disk_.assign(static_cast<std::size_t>(n) * sector_size, std::byte{0});
            file_bytes_ = disk_.size();
        }
        std::uint64_t sectors() const noexcept {
            return (file_ != nullptr && disk_.empty() ? file_bytes_ : disk_.size()) /
                   sector_size;
        }
        /// 背板直接视图：显式请求时才把文件背板物化到内存；正常块请求不调用它
        std::vector<std::byte>& disk() {
            if (file_ != nullptr && disk_.empty() && file_bytes_ != 0) {
                disk_.resize(static_cast<std::size_t>(file_bytes_));
                seek_file(0);
                const std::size_t bytes = disk_.size();
                const std::size_t got = std::fread(disk_.data(), 1, bytes, file_);
                if (got < bytes)
                    std::fill(disk_.begin() + static_cast<std::ptrdiff_t>(got), disk_.end(),
                              std::byte{0});
            }
            return disk_;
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

        /// 上电复位：寄存器状态清空，背板内容保持（盘不因机器复位而消失）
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

        // ---- 窗口访问（存储层转发；off 相对窗口基址）----

        template <class T>
        load_result<T> load(std::uint64_t off) const {
            constexpr std::uint32_t w = sizeof(T);
            // 配置区：容量 64 位，按半也能读
            if (off >= reg_config) {
                const std::uint64_t c = off - reg_config;
                if (w == 8 && c == 0)
                    return {static_cast<T>(sectors()), trap_ptr{}};
                if (w == 4 && c == 0)
                    return {static_cast<T>(sectors() & 0xFFFF'FFFFu), trap_ptr{}};
                if (w == 4 && c == 4)
                    return {static_cast<T>(sectors() >> 32), trap_ptr{}};
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            }
            if (w != 4 || (off & 3) != 0)
                return {T{}, make_trap(memory_fault{off, w, memory_fault::access::load})};
            return {static_cast<T>(read_reg(static_cast<std::uint32_t>(off))), trap_ptr{}};
        }

        template <class T>
        trap_ptr store(std::uint64_t off, T v) {
            if (sizeof(T) != 4 || (off & 3) != 0 || off >= reg_config)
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
                case reg_device_id:        return 2;           // block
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
                default: break; // 只读寄存器：写被忽略，这是规范的未定义区，从严或从宽皆可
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

        // ---- DMA 封装：成败归成 bool，失败向上传导成 IOERR ----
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

        /// 文件偏移一律按 64 位定位：Windows 的 fseek 把偏移截成 32 位，
        /// 超过 2 GiB 的写请求会落到盘头而不是目标扇区，直接毁掉文件系统
        bool seek_file(std::uint64_t off) noexcept {
#ifdef _WIN32
            return ::_fseeki64(file_, static_cast<__int64>(off), SEEK_SET) == 0;
#else
            return ::fseeko(file_, static_cast<off_t>(off), SEEK_SET) == 0;
#endif
        }

        /// 穿写背板区间到宿主文件；未关联文件时无事可做。
        /// 偏移超出文件现长时按需扩展——中间的空隙读作零
        bool write_back(std::uint64_t off, const void* data, std::uint64_t len) {
            if (file_ == nullptr || len == 0)
                return true;
            return seek_file(off) &&
                   std::fwrite(data, 1, static_cast<std::size_t>(len), file_) == len;
        }

        bool read_back(std::uint64_t off, void* data, std::uint64_t len) {
            return file_ != nullptr && seek_file(off) &&
                   std::fread(data, 1, static_cast<std::size_t>(len), file_) == len;
        }

        void flush_file() {
            if (file_ != nullptr)
                std::fflush(file_);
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

        /// 请求头：类型、保留字、起始扇区
        struct request_header {
            std::uint32_t type    = 0;
            std::uint32_t reserved = 0;
            std::uint64_t sector  = 0;
        };

        /// 服务一条描述符链。返回写进 used 环的长度与状态字节
        struct served {
            std::uint32_t len    = 0;
            std::uint8_t  status = s_ioerr;
        };

        served serve_one(std::uint16_t head) {
            served out{};
            // 收链：链长上限防环，读到没有 NEXT 的那个为止
            descriptor    descs[16];
            unsigned      n = 0;
            std::uint16_t i = head;
            for (;;) {
                if (n == 16 || !read_desc(i, descs[n]))
                    return out;
                ++n;
                if ((descs[n - 1].flags & d_next) == 0)
                    break;
                i = descs[n - 1].next;
            }
            if (n < 2)
                return out; // 至少要有头和状态两个描述符

            request_header h{};
            {
                std::byte b[16];
                if (!dma_in(descs[0].addr, b, 16) || descs[0].len < 16)
                    return out;
                h.type    = le_get<std::uint32_t>(b);
                h.reserved = le_get<std::uint32_t>(b + 4);
                h.sector  = le_get<std::uint64_t>(b + 8);
            }
            // 中间是数据，最后一个必须是可写的状态字节
            const unsigned data_first = 1, data_last = n - 2;
            const descriptor& status = descs[n - 1];
            if ((status.flags & d_write) == 0 || status.len < 1)
                return out;

            const std::uint64_t disk_bytes = file_ != nullptr && disk_.empty()
                                                 ? file_bytes_
                                                 : disk_.size();
            std::uint64_t       pos        = h.sector * sector_size;
            out.status                     = s_ok;

            switch (h.type) {
                case t_in:
                    for (unsigned k = data_first; k <= data_last && out.status == s_ok; ++k) {
                        const descriptor& d = descs[k];
                        if ((d.flags & d_write) == 0 || pos + d.len > disk_bytes)
                            out.status = s_ioerr;
                        else if (file_ != nullptr && disk_.empty()) {
                            std::array<std::byte, 64 * 1024> chunk{};
                            std::uint32_t copied = 0;
                            while (copied < d.len) {
                                const auto count = static_cast<std::uint32_t>(
                                    std::min<std::uint64_t>(chunk.size(), d.len - copied));
                                if (!read_back(pos + copied, chunk.data(), count) ||
                                    !dma_out(d.addr + copied, chunk.data(), count)) {
                                    out.status = s_ioerr;
                                    break;
                                }
                                copied += count;
                            }
                        } else if (!dma_out(d.addr, disk_.data() + pos, d.len)) {
                            out.status = s_ioerr;
                        }
                        pos += d.len;
                    }
                    out.len = static_cast<std::uint32_t>(pos - h.sector * sector_size);
                    break;
                case t_out:
                    for (unsigned k = data_first; k <= data_last && out.status == s_ok; ++k) {
                        const descriptor& d = descs[k];
                        if ((d.flags & d_write) != 0 || pos + d.len > disk_bytes)
                            out.status = s_ioerr;
                        else if (file_ != nullptr && disk_.empty()) {
                            std::array<std::byte, 64 * 1024> chunk{};
                            std::uint32_t copied = 0;
                            while (copied < d.len) {
                                const auto count = static_cast<std::uint32_t>(
                                    std::min<std::uint64_t>(chunk.size(), d.len - copied));
                                if (!dma_in(d.addr + copied, chunk.data(), count) ||
                                    !write_back(pos + copied, chunk.data(), count)) {
                                    out.status = s_ioerr;
                                    break;
                                }
                                copied += count;
                            }
                        } else if (!dma_in(d.addr, disk_.data() + pos, d.len) ||
                                   !write_back(pos, disk_.data() + pos, d.len)) {
                            out.status = s_ioerr;
                        }
                        pos += d.len;
                    }
                    break;
                case t_flush:
                    flush_file(); // 落盘动作在单核同步模型里就是刷宿主缓冲
                    break;
                default:
                    out.status = s_unsupp;
                    break;
            }
            if (!dma_out(status.addr, &out.status, 1))
                out.status = s_ioerr;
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

        /// 宿主文件背板；未关联时为空，背板只是内存
        std::FILE*             file_ = nullptr;
        std::uint64_t          file_bytes_ = 0;
        std::vector<std::byte> disk_;
    };

} // namespace cvm2
