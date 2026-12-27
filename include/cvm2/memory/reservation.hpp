#pragma once

/// 原子扩展的保留集：加载保留立下「这块内存没被写过」的承诺，
/// 条件存储兑现。它是内存的写监视，不是设备状态，所以归内存子系统。
///
/// 记的是物理地址：分页后两个虚拟地址可以落在同一页，按虚拟地址记会漏掉
/// 别名写。调用方必须先翻译再进来，本类不认识虚拟地址。
///
/// 任何写落在保留块内即失效，与「有几个写者」无关：客户机写、宿主写、
/// 将来的设备写与陷入进入都走同一个失效入口。

#include <cstdint>

namespace cvm2::detail::memory {

    class reservation {
    public:
        /// Za64rs 允许保留集到 64 字节；取更小的粒度更严，也更省
        static constexpr std::uint64_t granule = 8;

        static constexpr std::uint64_t block_of(std::uint64_t pa) noexcept {
            return pa & ~(granule - 1);
        }

        /// LR：登记保留块（物理地址）
        void arm(std::uint64_t pa) noexcept {
            block_ = block_of(pa);
            valid_ = true;
        }

        /// 一次写覆盖 [pa, pa + len)：与保留块相交即失效。
        /// 两段无符号减法判相交——反向减会回绕成大值，「不在区间内」自然成立，
        /// 既不用先比大小，也不会溢出
        void note_store(std::uint64_t pa, std::uint64_t len) noexcept {
            if (!valid_)
                return;
            if (block_ - pa < len || pa - block_ < granule)
                valid_ = false;
        }

        /// SC：同块且仍有效才成功，无论成败都解除
        bool commit(std::uint64_t pa) noexcept {
            const bool ok = valid_ && block_ == block_of(pa);
            valid_ = false;
            return ok;
        }

        /// 陷入、复位、设备写共用的失效入口
        void clear() noexcept {
            valid_ = false;
        }

        /// 没有活跃保留——写路径靠它跳过「翻译成物理地址」这一步
        bool idle() const noexcept {
            return !valid_;
        }

        bool valid() const noexcept {
            return valid_;
        }
        std::uint64_t block() const noexcept {
            return block_;
        }

    private:
        std::uint64_t block_ = 0;
        bool          valid_ = false;
    };

} // namespace cvm2::detail::memory
