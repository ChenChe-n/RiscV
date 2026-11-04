#pragma once

/// 跨 hart 共享的写监视表：A 扩展的 SC 靠它判断「保留集在 LR 与 SC 之间是否被写过」。
///
/// 一个槽只跟踪一个块：槽里存块基址与该块的写事件计数。计数是事件数而不是内存值
/// 快照，因此写出去又写回来的 ABA 一样会被抓到，哈希碰撞漏检的问题也不存在——
/// 保留集就是「这个 8 字节块」，块内任何写都会撞上，块外一律无关。
///
/// 门控：没有任何 hart 持保留时，写路径只多一次读 + 一个不可达分支。这个
/// 「读到没有就跳过」在单步交错模型下严格正确；真并行时它有一个窗口（写者读到 0
/// 之后、LR 才登记，这次写就不会被计数），要等 LR/SC 外的独占区才能关掉。

#if !defined(CVM_NOINLINE)
#    if defined(__GNUC__) || defined(__clang__)
#        define CVM_NOINLINE [[gnu::noinline]]
#    else
#        define CVM_NOINLINE
#    endif
#endif

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace cvm {

    class reservation_monitor {
    public:
        /// 同时可跟踪的 hart 数；宿主为每个 hart 分配一个不同的槽
        static constexpr std::size_t max_harts = 8;
        /// 保留集粒度：Zalrsc 只要求覆盖寻址字的全部字节，8 字节块严于该要求
        static constexpr std::uint64_t granule = 8;

        static_assert(std::has_single_bit(granule), "granule 须为 2 的幂");
        static_assert(std::has_single_bit(max_harts), "max_harts 须为 2 的幂");

        /// 地址所在的保留块基址
        static constexpr std::uint64_t block_of(std::uint64_t addr) noexcept {
            return addr & ~(granule - 1);
        }

        /// 快路径：没有任何 hart 持保留时写路径只剩这一次读与一个分支
        bool idle() const noexcept {
            return live_.load(std::memory_order_acquire) == 0;
        }

        /// 客户机每次写内存（普通 store / AMO / SC）都要通知；宿主装载镜像不通知。
        /// 访存宽度最大 8 B，跨块时最多覆盖两个块，故按块区间逐个比较。
        /// 独立成不内联的函数：内联进 store 会让热函数重新背上栈帧与非叶子开销
        CVM_NOINLINE void note_store(std::uint64_t addr, std::uint64_t len) noexcept {
            const std::uint32_t live = live_.load(std::memory_order_acquire);
            if (live == 0)
                return;
            const std::uint64_t first = block_of(addr);
            const std::uint64_t last  = block_of(addr + (len - 1));
            for (std::uint32_t m = live; m != 0; m &= m - 1) {
                const auto i = static_cast<unsigned>(std::countr_zero(m));
                for (std::uint64_t b = first; b <= last; b += granule)
                    if (slots_[i].block.load(std::memory_order_relaxed) == b)
                        slots_[i].epoch.fetch_add(1, std::memory_order_relaxed);
            }
        }

        /// LR：把槽挂到 block 上，返回该块当前的写事件计数。
        /// 顺序是「写块 → 读计数 → 置活跃位」，写侧「读活跃位 → 读块」与之配对
        std::uint64_t arm(unsigned slot, std::uint64_t block) {
            slot_t& s = slots_[checked(slot)];
            s.block.store(block, std::memory_order_relaxed);
            const std::uint64_t epoch = s.epoch.load(std::memory_order_relaxed);
            live_.fetch_or(std::uint32_t{1} << slot, std::memory_order_release);
            return epoch;
        }

        /// SC 结束时一律解除（规范：无论成败都让本 hart 的保留失效）
        void disarm(unsigned slot) {
            live_.fetch_and(~(std::uint32_t{1} << checked(slot)), std::memory_order_release);
        }

        /// 仍在保留集内且期间没有写事件
        bool unchanged(unsigned slot, std::uint64_t block, std::uint64_t epoch) const {
            const slot_t& s = slots_[checked(slot)];
            return s.block.load(std::memory_order_relaxed) == block &&
                   s.epoch.load(std::memory_order_relaxed) == epoch;
        }

        /// 清空全部槽；复位时用——陷入前留下的活跃位不该永远留在快路径上
        void clear() noexcept {
            for (auto& s : slots_) {
                s.block.store(0, std::memory_order_relaxed);
                s.epoch.store(0, std::memory_order_relaxed);
            }
            live_.store(0, std::memory_order_release);
        }

        /// 当前活跃槽位掩码，供测试与诊断
        std::uint32_t live() const noexcept {
            return live_.load(std::memory_order_acquire);
        }

    private:
        struct slot_t {
            std::atomic<std::uint64_t> block{0};
            std::atomic<std::uint64_t> epoch{0};
        };

        /// 槽位越界即宿主配置错误（每 hart 一个槽没分配好），不留静默混叠
        [[nodiscard]] static unsigned checked(unsigned slot) {
            if (slot >= max_harts)
                throw std::out_of_range("reservation_monitor: slot 超出 max_harts");
            return slot;
        }

        std::array<slot_t, max_harts> slots_{};
        std::atomic<std::uint32_t>    live_{0};
    };

} // namespace cvm
