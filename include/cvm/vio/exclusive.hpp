#pragma once

/// 独占区：LR / SC 的「检查 + 提交」必须在没有其它 hart 执行时完成，
/// 否则会丢掉线性化点——SC 读完写事件计数、写内存之前能插进整条 store，
/// 这不是「允许伪失败」能兜住的（那只是失败，这里是该失败却成功）。
///
/// 做法与 QEMU 一致：请求者先把其它 hart 停在指令边界，做完那一条指令再放行。
/// 功能级模拟器一条指令就是一个周期，step() 天然是安全点，这是现成的优势。
/// 「都停了」这一事实同时给出宽限期：任何已经开始的 store 一定先做完，
/// 所以写监视表那条「读到没有就跳过」的窗口也被关掉。
///
/// 两条路径：
///   - 快路径：一次 acquire 读 + 一个恒不跳的分支，只在 Harts > 1 时存在；
///   - 慢路径：ticket 排队 + 停靠确认，两侧用 seq_cst。
///     「我停了」与「有人要求停」是一对 store-load 交叉，弱序会双双漏看；
///     好消息是这条路径只在真的进独占区时走，代价落在 LR/SC/AMO 上而非每步。

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace cvm {

    namespace detail {
        /// 自旋提示：先让出流水线，过一阵再让出时间片
        inline void cpu_relax() noexcept {
#if defined(__i386__) || defined(__x86_64__)
            __builtin_ia32_pause();
#elif defined(__aarch64__)
            asm volatile("yield" ::: "memory");
#endif
        }
    } // namespace detail

    class exclusive_region {
    public:
        /// hart 数上限，与 reservation_monitor 一致
        static constexpr unsigned max_harts = 8;
        /// 无人占用
        static constexpr std::uint32_t k_free = 0xFFFF'FFFFu;

        /// 由 vm 在构造时调用。harts 是真实 hart 数；concurrent 表示这些 hart
        /// 会被宿主线程真正并行地 step——串行轮转时必须关掉，否则进独占区会互等
        void configure(unsigned harts, bool concurrent) noexcept {
            n_  = harts < max_harts ? harts : max_harts;
            on_ = concurrent && n_ > 1;
        }

        /// 快路径唯一的一次读
        bool free() const noexcept {
            return want_.load(std::memory_order_acquire) == k_free;
        }

        /// 指令边界的停靠点；调用方已确认 free() 为假
        void gate(unsigned hart) noexcept {
            if (free())
                return;
            unsigned spins = 0;
            parked_[hart].store(true, std::memory_order_seq_cst);
            while (!free())
                relax(spins);
            // 先撤销停靠再复查：期间若又有人占了，停回去。
            // 这一步与外层的 want_ 写入构成 store-load 交叉，两侧都必须是 seq_cst
            for (;;) {
                parked_[hart].store(false, std::memory_order_seq_cst);
                if (free())
                    return;
                parked_[hart].store(true, std::memory_order_seq_cst);
                while (!free())
                    relax(spins);
            }
        }

        /// 进入独占区：排队 → 置位 → 等其它 hart 全部停靠
        void enter(unsigned hart) noexcept {
            if (!on_)
                return;
            unsigned            spins  = 0;
            const std::uint32_t ticket = next_.fetch_add(1, std::memory_order_relaxed);
            if (serving_.load(std::memory_order_acquire) != ticket) {
                parked_[hart].store(true, std::memory_order_seq_cst);
                while (serving_.load(std::memory_order_acquire) != ticket)
                    relax(spins);
                parked_[hart].store(false, std::memory_order_seq_cst);
            }
            want_.store(hart, std::memory_order_seq_cst);
            // 宽限期：从这一刻起，其它 hart 要么本来就没在跑，要么停在了指令边界
            for (unsigned i = 0; i < n_; ++i) {
                if (i == hart)
                    continue;
                while (!parked_[i].load(std::memory_order_seq_cst))
                    relax(spins);
            }
        }

        void leave() noexcept {
            if (!on_)
                return;
            want_.store(k_free, std::memory_order_seq_cst);
            serving_.fetch_add(1, std::memory_order_release);
        }

        /// 复位：清掉在途的停靠与排队；不得与运行中的 hart 并发调用
        void clear() noexcept {
            for (auto& p : parked_)
                p.store(false, std::memory_order_relaxed);
            want_.store(k_free, std::memory_order_release);
            serving_.store(next_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }

        /// 宿主不再 step 某个 hart 时调用。此后它一律被当作「已停靠」，
        /// 否则别人进独占区会一直等一个再也不会出现的指令边界。
        /// 调用点必须保证该 hart 不在 step() 里（宿主自己 join 完线程即可）
        void retire(unsigned hart) noexcept {
            parked_[hart].store(true, std::memory_order_seq_cst);
        }

        /// 该 hart 重新开始 step
        void revive(unsigned hart) noexcept {
            parked_[hart].store(false, std::memory_order_seq_cst);
        }

        /// 当前是否启用了真并行握手，供测试与诊断
        bool concurrent() const noexcept {
            return on_;
        }

        /// 当前持有者（k_free 表示空闲），供测试与诊断
        std::uint32_t owner() const noexcept {
            return want_.load(std::memory_order_acquire);
        }

    private:
        static void relax(unsigned& spins) noexcept {
            detail::cpu_relax();
            if ((++spins & 0x3F) == 0)
                std::this_thread::yield();
        }

        std::array<std::atomic<bool>, max_harts> parked_{};
        std::atomic<std::uint32_t>               want_{k_free};
        std::atomic<std::uint32_t>               next_{0};
        std::atomic<std::uint32_t>               serving_{0};
        unsigned                                 n_  = 1;
        bool                                     on_ = false;
    };

} // namespace cvm
