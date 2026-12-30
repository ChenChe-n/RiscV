#pragma once

/// 写失效回调的全局登记表（memory → jit_vm 的窄接口）。
///
/// 客户机物理内存被成功修改时，内存侧以 `notify_write_from(来源, pa, len)`
/// 通知（来源未知时可用等价的广播 `notify_write(pa, len)`）；JIT 侧在构造时
/// 登记、析构时注销，用物理地址范围让代码缓存作废相交的块。
/// 最多 8 个监听槽位。全部是头文件内联的函数与变量，因此同一程序里的
/// 各个翻译单元共享同一张表；不包含任何操作系统头。
///
/// 发布协议：登记先用 CAS 占住槽位，写入 ctx / 来源标识，再以 release
/// 写入 fn；注销先以 exchange 清空 fn，再释放槽位。ctx 与来源标识在注销后
/// 保留旧值而不清空——否则已取得旧 fn 的并发通知者会读到空 ctx。通知路径
/// 在空表时只做一次原子 load 与分支。
///
/// 来源过滤：每个监听者可选绑定一个来源标识（通常是某个 storage 对象的
/// 地址）。带来源的通知只发给「未绑定来源的监听者」「来源为未知（空）的
/// 广播通知」和「来源标识相同的监听者」。同一进程里并存的参考解释器与
/// JIT VM 因此不会互相作废对方的代码缓存。

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace cvm2::jit {

    /// 写通知回调：ctx 是登记时传入的宿主对象，[pa, pa + len) 是实际被写的
    /// 客户机物理字节范围。
    using write_hook_fn = void (*)(void*, std::uint64_t, std::uint64_t);

    namespace detail::write_hooks {
        inline constexpr int capacity = 8;

        struct slot {
            std::atomic<void*>          ctx{nullptr};
            /// 监听者绑定的来源；空表示广播监听者（接收所有来源）。
            /// 在 fn 发布之前写入，通知方靠 fn 的 acquire 看到它。
            std::atomic<const void*>    source_id{nullptr};
            std::atomic<write_hook_fn>  fn{nullptr};
            /// 槽位占用标志。只由登记/注销路径碰，通知路径不看它。
            std::atomic<bool>           claimed{false};
        };

        inline slot                   slots[capacity]{};
        /// 非空 fn 的槽数：空表快路径只读这一个原子量
        inline std::atomic<std::size_t> active{0};

        /// 登记实现：source_id 为空是广播监听者，非空只接收同来源或未知来源的通知
        inline int register_slot(void* ctx, write_hook_fn fn, const void* source_id) noexcept {
            if (fn == nullptr)
                return -1;
            for (int i = 0; i < capacity; ++i) {
                auto& s        = slots[i];
                bool  expected = false;
                if (s.claimed.load(std::memory_order_relaxed))
                    continue;
                if (!s.claimed.compare_exchange_strong(expected, true, std::memory_order_acq_rel,
                                                       std::memory_order_relaxed))
                    continue;
                // 槽位已独占：先写 ctx 与来源，再以 release 发布 fn
                s.ctx.store(ctx, std::memory_order_relaxed);
                s.source_id.store(source_id, std::memory_order_relaxed);
                s.fn.store(fn, std::memory_order_release);
                active.fetch_add(1, std::memory_order_release);
                return i;
            }
            return -1;
        }
    } // namespace detail::write_hooks

    /// 登记一个广播监听者（接收所有来源）。返回槽号 0..7；表满或 fn 为空返回 -1。
    inline int register_write_hook(void* ctx, write_hook_fn fn) noexcept {
        return detail::write_hooks::register_slot(ctx, fn, nullptr);
    }

    /// 登记一个只监听某一来源的监听者；source_id 为空等价于 register_write_hook。
    /// 来源标识在监听期间须保持有效（storage::jit_source_id() 在实例有生之年不变）。
    inline int register_write_hook_filtered(void* ctx, write_hook_fn fn,
                                            const void* source_id) noexcept {
        return detail::write_hooks::register_slot(ctx, fn, source_id);
    }

    /// 注销槽位；越界、未登记或重复注销都是无害的空操作。
    inline void unregister_write_hook(int slot) noexcept {
        if (slot < 0 || slot >= detail::write_hooks::capacity)
            return;
        auto& s = detail::write_hooks::slots[slot];
        // 先撤销发布：并发通知者此后要么看不到 fn，要么已拿到旧的 fn+ctx 对
        if (s.fn.exchange(nullptr, std::memory_order_acq_rel) != nullptr) {
            s.claimed.store(false, std::memory_order_release);
            // ctx 不清空：仍可能被已经读到旧 fn 的通知者使用，由登记方保证其寿命
            detail::write_hooks::active.fetch_sub(1, std::memory_order_release);
        }
    }

    /// 按来源通知监听者：客户机物理范围 [pa, pa + len) 被成功写入。
    /// source_id 为空表示来源未知（广播）：所有监听者都收到，最大程度保守。
    /// 零长度范围不通知；pa 为零是合法的物理地址，照常通知。
    inline void notify_write_from(const void* source_id, std::uint64_t pa,
                                  std::uint64_t len) noexcept {
        if (len == 0)
            return;
        if (detail::write_hooks::active.load(std::memory_order_acquire) == 0)
            return;
        for (auto& s : detail::write_hooks::slots) {
            const write_hook_fn fn = s.fn.load(std::memory_order_acquire);
            if (fn == nullptr)
                continue;
            const void* const listener_source = s.source_id.load(std::memory_order_relaxed);
            // 未绑定来源的监听者收全部；来源未知的通知广播给所有监听者；
            // 否则只发给绑定同一来源的监听者
            if (listener_source != nullptr && source_id != nullptr &&
                listener_source != source_id)
                continue;
            void* const ctx = s.ctx.load(std::memory_order_relaxed);
            // 复查 fn 是否仍由同一次登记发布：注销并重新登记会让 fn 改变或变空
            if (s.fn.load(std::memory_order_acquire) != fn)
                continue;
            fn(ctx, pa, len);
        }
    }

    /// 来源未知的广播通知；等价于 notify_write_from(nullptr, pa, len)。
    inline void notify_write(std::uint64_t pa, std::uint64_t len) noexcept {
        notify_write_from(nullptr, pa, len);
    }

    /// 当前有效的监听者数量。
    inline std::size_t active_write_hooks() noexcept {
        return detail::write_hooks::active.load(std::memory_order_acquire);
    }

} // namespace cvm2::jit
