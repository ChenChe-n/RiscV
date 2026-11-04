#pragma once

/// 客户机物理内存：按页组织、两级索引、稀疏。
/// 未映射的页读零、写时分配，地址上限因此只约束可寻址范围，不决定占用。
/// 三种地址模式共用这一份存储，换模式不动存储层。
///
/// 页有两种来源：内部页池切分，或挂在宿主缓冲上（不拷贝、不拥有）。
/// 两者在访存路径上同构——登记项存的是「页基址减页内偏移」，
/// 任意对齐的宿主缓冲都能套同一个算式。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "cvm/trap.hpp"

namespace cvm::detail::vram {

    /// 一页的登记项。指针不一定页对齐（块映射要减去页内偏移），
    /// 所以只读标志不能塞进指针低位
    struct page_ref {
        std::byte* ptr      = nullptr;
        bool       readonly = false;
    };

    class storage {
    public:
        static constexpr std::uint64_t page_bits  = 12;
        static constexpr std::uint64_t page_size  = 1ull << page_bits;
        static constexpr std::uint64_t index_bits = 9;
        static constexpr std::uint64_t index_mask = (1ull << index_bits) - 1;
        static constexpr std::uint64_t span_bits  = page_bits + index_bits;
        static constexpr std::uint64_t span_size  = 1ull << span_bits;

        /// 页池一次切出的页数
        static constexpr std::size_t slab_pages = 16;

        explicit storage(std::uint64_t limit);

        storage(const storage&)            = delete;
        storage& operator=(const storage&) = delete;
        storage(storage&&) noexcept;
        storage& operator=(storage&&) noexcept;
        ~storage();

        /// 可寻址的物理地址上界
        std::uint64_t limit() const noexcept {
            return limit_;
        }

        /// [pa, pa + len) 是否完整落在地址空间内；先判 pa 避免下溢
        constexpr bool in_range(std::uint64_t pa, std::uint64_t len) const noexcept {
            return pa <= limit_ && len <= limit_ - pa;
        }

        /// 自然对齐且整段在地址空间内。对齐的 T 必落在单页内，快路径不用再判跨页。
        /// 越界分两步判：先看起点在界内，再看余量够。不要合成一次减法——
        /// 极大地址减出来会回绕成小正数，被判成「在界内」
        constexpr bool access_ok(std::uint64_t pa, std::uint64_t len) const noexcept {
            return ((pa & (len - 1)) == 0) & (pa <= limit_) & (len <= limit_ - pa);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load_phys(std::uint64_t pa) const {
            if (!access_ok(pa, sizeof(T))) [[unlikely]]
                return load_slow<T>(pa);
            const page_ref* r = find(pa);
            if (r == nullptr) [[unlikely]]
                return {T{}, {}};
            T v;
            std::memcpy(&v, r->ptr + (pa & (page_size - 1)), sizeof(T));
            return {v, {}};
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        [[gnu::always_inline]] trap_ptr store_phys(std::uint64_t pa, T value) {
            if (!access_ok(pa, sizeof(T))) [[unlikely]]
                return store_slow(pa, value);
            const page_ref& r = page_for_write(pa);
            if (r.readonly) [[unlikely]]
                return make_trap(memory_fault{pa, sizeof(T), true});
            std::memcpy(r.ptr + (pa & (page_size - 1)), &value, sizeof(T));
            return nullptr;
        }

        /// 任意长度的字节块；宿主视图
        trap_ptr read(std::uint64_t pa, void* buf, std::uint64_t len) const;
        /// 任意长度的字节块；宿主视图。落在只读区域时返回原因
        trap_ptr write(std::uint64_t pa, const void* buf, std::uint64_t len);

        /// 块映射：把 [pa, pa + len) 挂到宿主缓冲上，不拷贝、不拥有。
        /// host 可任意对齐——登记项减掉了页内偏移。覆盖已有映射时旧页留
        /// 在页池里不复用；host 的生命周期须覆盖整个映射期
        trap_ptr map_borrowed(std::uint64_t pa, std::byte* host, std::uint64_t len, bool readonly);

        /// 解除映射；块映射的宿主缓冲仍归调用方
        trap_ptr unmap(std::uint64_t pa, std::uint64_t len);

        /// 页池已切出的页数与二级表数，供诊断与占用测试
        std::size_t pages() const noexcept {
            return used_;
        }
        std::size_t tables() const noexcept;

    protected:
        /// 页登记项；未映射返回 nullptr
        const page_ref* find(std::uint64_t pa) const noexcept {
            const auto i1 = pa >> span_bits;
            if (i1 >= index_.size() || !index_[i1])
                return nullptr;
            const page_ref& r = index_[i1][(pa >> page_bits) & index_mask];
            return r.ptr != nullptr ? &r : nullptr;
        }

        /// 页登记项；未映射则分配一页。只读检查留给调用方——它才知道访问宽度
        [[gnu::always_inline]] page_ref& page_for_write(std::uint64_t pa) {
            auto& tab = index_[pa >> span_bits];
            if (!tab) [[unlikely]]
                tab = add_table();
            page_ref& r = tab[(pa >> page_bits) & index_mask];
            if (r.ptr == nullptr) [[unlikely]]
                r.ptr = add_page();
            return r;
        }

        /// 页登记项；只建表不建页，供块映射与诊断用
        page_ref& ref_page(std::uint64_t pa) {
            auto& tab = index_[pa >> span_bits];
            if (!tab) [[unlikely]]
                tab = add_table();
            return tab[(pa >> page_bits) & index_mask];
        }

    private:
        template <class T>
        load_result<T> load_slow(std::uint64_t pa) const {
            if (!in_range(pa, sizeof(T))) [[unlikely]]
                return {T{}, make_trap(memory_fault{pa, sizeof(T), false})};
            T v;
            copy_out(pa, &v, sizeof(T));
            return {v, {}};
        }

        template <class T>
        trap_ptr store_slow(std::uint64_t pa, T value) {
            if (!in_range(pa, sizeof(T))) [[unlikely]]
                return make_trap(memory_fault{pa, sizeof(T), true});
            return copy_in(pa, &value, sizeof(T));
        }

        /// 逐页拷贝：跨页时每页分别取，未映射的页按零处理
        void copy_out(std::uint64_t pa, void* dst, std::uint64_t len) const;
        trap_ptr copy_in(std::uint64_t pa, const void* src, std::uint64_t len);

        std::unique_ptr<page_ref[]> add_table();
        std::byte*                  add_page();

        /// 二级表由 unique_ptr 持有，保证每张表都随容器析构
        std::vector<std::unique_ptr<page_ref[]>>   index_;
        std::vector<std::unique_ptr<std::byte[]>>  slabs_;
        std::size_t                                used_  = 0;
        std::uint64_t                              limit_ = 0;
    };

    inline storage::storage(std::uint64_t limit)
        : index_(static_cast<std::size_t>((limit / span_size) + 1))
        , limit_(limit) {}

    inline storage::storage(storage&&) noexcept            = default;
    inline storage& storage::operator=(storage&&) noexcept = default;
    inline storage::~storage()                             = default;

    inline std::size_t storage::tables() const noexcept {
        std::size_t n = 0;
        for (const auto& t : index_)
            n += t != nullptr ? 1 : 0;
        return n;
    }

    /// make_unique 的值初始化同时把整表清零，省掉单独的 memset
    inline std::unique_ptr<page_ref[]> storage::add_table() {
        return std::make_unique<page_ref[]>(1ull << index_bits);
    }

    /// 页池：一块 slab 是 slab_pages 页，值初始化即全零，省掉逐页 memset
    inline std::byte* storage::add_page() {
        const std::size_t idx = used_++;
        if (idx % slab_pages == 0)
            slabs_.push_back(std::make_unique<std::byte[]>(slab_pages * page_size));
        return slabs_.back().get() + (idx % slab_pages) * page_size;
    }

    inline trap_ptr storage::map_borrowed(std::uint64_t pa, std::byte* host, std::uint64_t len,
                                          bool readonly) {
        if (len == 0)
            return nullptr;
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, true});

        const std::uint64_t off   = pa & (page_size - 1);
        std::uint64_t       first = pa - off;
        std::byte*          p     = host - off;
        for (std::uint64_t left = len + off; left != 0; left = left > page_size ? left - page_size : 0) {
            page_ref& r = ref_page(first);
            r.ptr       = p;
            r.readonly  = readonly;
            first += page_size;
            p += page_size;
        }
        return nullptr;
    }

    inline trap_ptr storage::unmap(std::uint64_t pa, std::uint64_t len) {
        if (len == 0)
            return nullptr;
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, false});

        std::uint64_t first = pa & ~(page_size - 1);
        for (std::uint64_t left = len + (pa & (page_size - 1)); left != 0;
             left            = left > page_size ? left - page_size : 0) {
            const auto i1 = first >> span_bits;
            if (i1 < index_.size() && index_[i1] != nullptr)
                index_[i1][(first >> page_bits) & index_mask] = page_ref{};
            first += page_size;
        }
        return nullptr;
    }

    inline trap_ptr storage::read(std::uint64_t pa, void* buf, std::uint64_t len) const {
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, false});
        copy_out(pa, buf, len);
        return nullptr;
    }

    inline trap_ptr storage::write(std::uint64_t pa, const void* buf, std::uint64_t len) {
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, true});
        return copy_in(pa, buf, len);
    }

    inline void storage::copy_out(std::uint64_t pa, void* dst, std::uint64_t len) const {
        auto* out = static_cast<std::byte*>(dst);
        while (len != 0) {
            const std::uint64_t off  = pa & (page_size - 1);
            const std::uint64_t room = page_size - off;
            const std::uint64_t n    = room < len ? room : len;
            const page_ref*     r    = find(pa);
            if (r == nullptr)
                std::memset(out, 0, static_cast<std::size_t>(n));
            else
                std::memcpy(out, r->ptr + off, static_cast<std::size_t>(n));
            out += n;
            pa += n;
            len -= n;
        }
    }

    inline trap_ptr storage::copy_in(std::uint64_t pa, const void* src, std::uint64_t len) {
        auto* in = static_cast<const std::byte*>(src);
        while (len != 0) {
            const std::uint64_t off  = pa & (page_size - 1);
            const std::uint64_t room = page_size - off;
            const std::uint64_t n    = room < len ? room : len;
            const page_ref&     r    = page_for_write(pa);
            if (r.readonly) [[unlikely]]
                return make_trap(memory_fault{pa, n, true});
            std::memcpy(r.ptr + off, in, static_cast<std::size_t>(n));
            in += n;
            pa += n;
            len -= n;
        }
        return nullptr;
    }

} // namespace cvm::detail::vram
