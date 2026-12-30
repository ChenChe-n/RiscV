#pragma once

/// 客户机物理内存：按页组织、两级索引、稀疏。
/// 未映射的页读零、写时分配，地址上限因此只约束可寻址范围，不决定占用。
/// 三种地址模式共用这一份存储，换模式不动存储层。
///
/// 页有两种来源：内部页池切分，或挂在宿主缓冲上（不拷贝、不拥有）。
/// 两者在访存路径上同构——登记项存的是「页基址减页内偏移」，
/// 任意对齐的宿主缓冲都能套同一个算式。
///
/// 保护策略是编译期参数：启用监督 / 用户模式才有条目，其余配置下是空类型，
/// 判定与状态一起消失，访存路径回到纯搬运。

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

#include "cvm2/core/port.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/memory/pmp.hpp"
#include "cvm2/memory/window.hpp"

namespace cvm2::detail::memory {

    namespace storage_detail {
        CVM_FORCE_INLINE void reverse_bytes(std::byte* bytes, std::size_t size) noexcept {
            for (std::size_t i = 0; i < size / 2; ++i) {
                const std::byte tmp = bytes[i];
                bytes[i] = bytes[size - 1 - i];
                bytes[size - 1 - i] = tmp;
            }
        }

        /// Typed RAM values are guest little-endian. On little-endian hosts these
        /// compile to the existing memcpy path; tests can force the big-endian branch.
        template <class T, bool HostBigEndian = (std::endian::native != std::endian::little)>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE T load_guest(const std::byte* src) noexcept {
            T value;
            std::memcpy(&value, src, sizeof(T));
            if constexpr (HostBigEndian && (std::is_arithmetic_v<T> || std::is_enum_v<T>))
                reverse_bytes(reinterpret_cast<std::byte*>(&value), sizeof(T));
            return value;
        }

        template <class T, bool HostBigEndian = (std::endian::native != std::endian::little)>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE void store_guest(std::byte* dst, T value) noexcept {
            if constexpr (HostBigEndian && (std::is_arithmetic_v<T> || std::is_enum_v<T>))
                reverse_bytes(reinterpret_cast<std::byte*>(&value), sizeof(T));
            std::memcpy(dst, &value, sizeof(T));
        }

        // Staging area for page-split typed accesses. Bytes stay in guest address
        // order; only conversion to or from T depends on host byte order.
        template <class T, bool HostBigEndian = (std::endian::native != std::endian::little)>
            requires std::is_trivially_copyable_v<T>
        struct guest_byte_array {
            std::array<std::byte, sizeof(T)> bytes{};

            CVM_FORCE_INLINE void set(std::size_t index, std::byte value) noexcept {
                bytes[index] = value;
            }
            CVM_FORCE_INLINE std::byte get(std::size_t index) const noexcept {
                return bytes[index];
            }
            CVM_FORCE_INLINE T value() const noexcept {
                return load_guest<T, HostBigEndian>(bytes.data());
            }
            static CVM_FORCE_INLINE guest_byte_array from_value(T value) noexcept {
                guest_byte_array out{};
                store_guest<T, HostBigEndian>(out.bytes.data(), value);
                return out;
            }
        };
    } // namespace storage_detail

    /// 一页的登记项。指针不一定页对齐（块映射要减去页内偏移），
    /// 所以只读标志不能塞进指针低位
    struct page_ref {
        std::byte* ptr      = nullptr;
        bool       readonly = false;
    };

    /// 存储层：所有地址模式共用。Protect 是保护策略，Window 是设备窗口策略，
    /// 两者未启用时都是空类型、零状态
    template <class Protect, class Window = no_window>
    class storage {
        static constexpr bool guarded  = Protect::present;
        static constexpr bool windowed = Window::present;

    public:
        /// 页粒度从翻译层引用：两处必须同一个值
        static constexpr std::uint64_t page_bits  = memory::page_bits;
        static constexpr std::uint64_t page_size  = memory::page_size;
        static constexpr std::uint64_t index_bits = 9;
        static constexpr std::uint64_t index_mask = (1ull << index_bits) - 1;
        static constexpr std::uint64_t span_bits  = page_bits + index_bits;
        static constexpr std::uint64_t span_size  = 1ull << span_bits;

        /// 页池一次切出的页数
        static constexpr std::size_t slab_pages = 16;

        explicit storage(std::uint64_t limit)
            : index_(static_cast<std::size_t>((limit / span_size) + 1))
            , limit_(limit) {}

        storage(const storage&)                = delete;
        storage& operator=(const storage&)     = delete;
        storage(storage&&) noexcept            = default;
        storage& operator=(storage&&) noexcept = default;
        ~storage()                             = default;

        /// 物理内存保护；未装配保护时不存在
        auto& pmp() noexcept
            requires guarded
        {
            return prot_.file();
        }
        const auto& pmp() const noexcept
            requires guarded
        {
            return prot_.file();
        }

        /// 有效特权级：取指与数据可能不同（MPRV），由控制状态寄存器一侧同步进来。
        /// 只影响保护判定，不影响翻译——翻译的上下文在分页策略里另有一份
        void set_priv(mode code, mode data) noexcept
            requires guarded
        {
            prot_.set_priv(code, data);
        }

        /// 设备窗口装配：按设备类型填槽位。写成成员模板是因为
        /// 空窗口策略下这些声明仍要能被安全丢弃
        template <class D>
            requires windowed
        void set_window(D& d) noexcept {
            win_.template attach<D>(d);
        }

        /// 翻译后的物理访问仍要过保护判定；未装配保护时恒允许。
        /// 翻译缓存的命中路径绕过了页表遍历，靠它保住「保护做在物理地址上」
        bool allows(std::uint64_t pa, pmp_access acc, bool as_code) const noexcept {
            if constexpr (guarded)
                return prot_.allows(pa, acc, as_code);
            else
                return true;
        }

        /// 保护判定的代数：判定结果被按页缓存时，靠它决定缓存还作不作数。
        /// 未装配保护时判定恒真，代数也就恒为零
        std::uint64_t pmp_generation() const noexcept {
            if constexpr (guarded)
                return prot_.file().generation();
            else
                return 0;
        }

        /// JIT 失效代数：映射/解除映射、宿主写入、栅栏、上下文与特权级变化由
        /// memory 门面递增；JIT TLB 条目按它（连同 pmp_generation）作废。
        /// 计数器放在存储基类而不是 memory 门面：MSVC 14.51 给门面追加数据成员
        /// 时会把成员错排到偏移 0，覆盖这里的第一项 index_。
        std::uint64_t jit_generation() const noexcept {
            return jit_generation_;
        }
        void jit_bump_generation() noexcept {
            ++jit_generation_;
        }

        /// 本存储实例的稳定标识，用于写通知的来源过滤（同一进程里多个 VM
        /// 实例互不作废对方的 JIT 代码缓存）。地址在对象有生之年不变。
        const void* jit_source_id() const noexcept {
            return this;
        }

        /// 可寻址的物理地址上界
        std::uint64_t limit() const noexcept {
            return limit_;
        }

        /// JIT inspection only: return a direct pointer for a resident RAM byte,
        /// rejecting device windows and out-of-range addresses without allocating.
        std::byte* jit_host_ptr(std::uint64_t pa) const noexcept {
            if (!in_range(pa, 1))
                return nullptr;
            if constexpr (windowed) {
                for (const auto& region : Window::layout)
                    if (pa >= region.base && pa - region.base < region.size)
                        return nullptr;
            }
            const page_ref* r = find_raw(pa);
            return r != nullptr ? r->ptr + (pa & (page_size - 1)) : nullptr;
        }

        bool jit_ram_page(std::uint64_t pa_page) const noexcept {
            if ((pa_page & (page_size - 1)) != 0 || !in_range(pa_page, page_size))
                return false;
            if constexpr (windowed) {
                for (const auto& region : Window::layout) {
                    if (pa_page < region.base + region.size && region.base < pa_page + page_size)
                        return false;
                }
            }
            return find_raw(pa_page) != nullptr;
        }

        bool jit_writable_page(std::uint64_t pa_page) const noexcept {
            if ((pa_page & (page_size - 1)) != 0 || !in_range(pa_page, page_size))
                return false;
            const page_ref* r = find_raw(pa_page);
            return r != nullptr && !r->readonly;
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

        /// 原子操作只对普通主存有定义；设备窗口必须在读写前整体拒绝。
        trap_ptr validate_atomic_range(std::uint64_t pa, std::uint64_t len,
                                       std::uint64_t fault_addr) const {
            if (!in_range(pa, len)) [[unlikely]]
                return make_trap(memory_fault{fault_addr, len, memory_fault::access::store});
            if constexpr (windowed) {
                for (std::uint64_t i = 0; i < len; ++i) {
                    const std::uint64_t cur = pa + i;
                    for (const auto& region : Window::layout)
                        if (cur >= region.base && cur - region.base < region.size) [[unlikely]]
                            return make_trap(memory_fault{fault_addr, len, memory_fault::access::store});
                }
            }
            return nullptr;
        }

        /// CMO 对物理范围的预检。必须在写入前覆盖整段，避免只读页、PMP
        /// 边界或设备窗口导致 CBO.ZERO 部分修改。management 允许 PMP 读或写。
        trap_ptr validate_cmo_range(std::uint64_t pa, std::uint64_t len,
                                    bool require_write, std::uint64_t fault_addr,
                                    bool check_readonly = true) const {
            const auto store_fault = [=] {
                return make_trap(memory_fault{fault_addr, len, memory_fault::access::store});
            };
            if (!in_range(pa, len)) [[unlikely]]
                return store_fault();

            if constexpr (windowed) {
                // 用静态窗口布局检查，与设备是否已 attach 无关；避免 CMO
                // 在设备窗口未装配时把 MMIO 地址误当作普通 RAM。
                for (const auto& region : Window::layout) {
                    const bool starts_in_window = len != 0 && pa >= region.base &&
                        pa - region.base < region.size;
                    const bool window_starts_in_range = len != 0 && pa < region.base &&
                        region.base - pa < len;
                    if (starts_in_window || window_starts_in_range) [[unlikely]]
                        return store_fault();
                }
            }

            if constexpr (guarded) {
                const bool allowed = require_write
                    ? prot_.allows_range(pa, len, pmp_access::write, false)
                    : prot_.allows_read_or_write_range(pa, len, false);
                if (!allowed) [[unlikely]]
                    return store_fault();
            }

            if (check_readonly) {
                std::uint64_t cur = pa;
                std::uint64_t remaining = len;
                while (remaining != 0) {
                    const page_ref* r = find_raw(cur);
                    if (r != nullptr && r->readonly) [[unlikely]]
                        return store_fault();
                    const std::uint64_t page_remaining =
                        page_size - (cur & (page_size - 1));
                    const std::uint64_t step = remaining < page_remaining
                        ? remaining : page_remaining;
                    remaining -= step;
                    if (remaining != 0)
                        cur += step;
                }
            }
            return nullptr;
        }

        /// 读：按数据访存的有效特权级过保护，失败原因是读类访存失败
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load_phys(std::uint64_t pa) const {
            return load_at<T>(pa, false, memory_fault::access::load);
        }

        /// 取指：走的是另一条有效特权级，失败原因也是取指类——MPRV 只降数据一侧
        template <class T>
            requires std::is_trivially_copyable_v<T>
        load_result<T> load_code(std::uint64_t pa) const {
            return load_at<T>(pa, true, memory_fault::access::instruction);
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        CVM_FORCE_INLINE trap_ptr store_phys(std::uint64_t pa, T value) {
            if constexpr (guarded) {
                if (!prot_.allows(pa, pmp_access::write, false)) [[unlikely]]
                    return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
            }
            // 设备窗口：保护之后、地址空间之前。敲门铃这类有副作用的写从这里进设备
            if constexpr (windowed) {
                trap_ptr from_dev;
                if (win_.template try_store<T>(pa, value, from_dev)) [[unlikely]]
                    return from_dev;
            }
            if (!access_ok(pa, sizeof(T))) [[unlikely]]
                return store_slow(pa, value);
            const page_ref& r = page_for_write(pa);
            if (r.readonly) [[unlikely]]
                return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
            storage_detail::store_guest(r.ptr + (pa & (page_size - 1)), value);
            return nullptr;
        }

        /// 任意长度的字节块；宿主视图。宿主访问不过保护——那是外部观察者视角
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
            // Sv32/Sv39 cache this pointer and memcpy typed values through it.
            // On big-endian hosts, hide direct RAM pages so those accesses fall
            // back through load_phys/store_phys and apply guest little-endian rules.
            if constexpr (std::endian::native != std::endian::little)
                return nullptr;
            return find_raw(pa);
        }

        const page_ref* find_raw(std::uint64_t pa) const noexcept {
            const auto i1 = pa >> span_bits;
            if (i1 >= index_.size() || !index_[i1])
                return nullptr;
            const page_ref& r = index_[i1][(pa >> page_bits) & index_mask];
            return r.ptr != nullptr ? &r : nullptr;
        }

        /// 页登记项；未映射则分配一页。只读检查留给调用方——它才知道访问宽度
        CVM_FORCE_INLINE page_ref& page_for_write(std::uint64_t pa) {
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
        /// 保护判定之后才是设备窗口与地址空间判定：保护是架构的闸门，
        /// 窗口是设备的领地，越界是存储的上限。
        /// 取指查的是执行权、不分发设备——设备窗口里没有代码
        template <class T>
        load_result<T> load_at(std::uint64_t pa, bool as_code, memory_fault::access acc) const {
            if constexpr (guarded) {
                const pmp_access need = as_code ? pmp_access::execute : pmp_access::read;
                if (!prot_.allows(pa, need, as_code)) [[unlikely]]
                    return {T{}, make_trap(memory_fault{pa, sizeof(T), acc})};
            }
            if constexpr (windowed) {
                if (!as_code) {
                    load_result<T> from_dev{};
                    if (win_.template try_load<T>(pa, from_dev)) [[unlikely]]
                        return from_dev;
                }
            }
            if (!access_ok(pa, sizeof(T))) [[unlikely]]
                return load_slow<T>(pa, acc);
            const page_ref* r = find_raw(pa);
            if (r == nullptr) [[unlikely]]
                return {T{}, {}};
            T v = storage_detail::load_guest<T>(r->ptr + (pa & (page_size - 1)));
            return {v, {}};
        }

        template <class T>
        load_result<T> load_slow(std::uint64_t pa, memory_fault::access acc) const {
            // 数据侧的窗口命中已被 try_load 收下，这里剩的是取指路径：
            // 设备窗口里没有代码，落在里面的取指一律报失败，不读 RAM
            if constexpr (windowed) {
                if (win_.in_range(pa)) [[unlikely]]
                    return {T{}, make_trap(memory_fault{pa, sizeof(T), acc})};
            }
            if (!in_range(pa, sizeof(T))) [[unlikely]]
                return {T{}, make_trap(memory_fault{pa, sizeof(T), acc})};
            std::byte bytes[sizeof(T)];
            copy_out(pa, bytes, sizeof(T));
            T v = storage_detail::load_guest<T>(bytes);
            return {v, {}};
        }

        template <class T>
        trap_ptr store_slow(std::uint64_t pa, T value) {
            // 与读侧对称的兜底：已装配窗口的宽访问由 try_store 收下，
            // 这里是防线，保证任何路径都不会把窗口地址当 RAM 搬运
            if constexpr (windowed) {
                if (win_.in_range(pa)) [[unlikely]]
                    return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
            }
            if (!in_range(pa, sizeof(T))) [[unlikely]]
                return make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
            std::byte bytes[sizeof(T)];
            storage_detail::store_guest(bytes, value);
            return copy_in(pa, bytes, sizeof(T));
        }

        /// 逐页拷贝：跨页时每页分别取，未映射的页按零处理
        void copy_out(std::uint64_t pa, void* dst, std::uint64_t len) const;
        trap_ptr copy_in(std::uint64_t pa, const void* src, std::uint64_t len);

        std::unique_ptr<page_ref[]> add_table();
        std::byte*                  add_page();

        /// 二级表由 unique_ptr 持有，保证每张表都随容器析构
        std::vector<std::unique_ptr<page_ref[]>>  index_;
        std::vector<std::unique_ptr<std::byte[]>> slabs_;
        std::size_t                               used_  = 0;
        std::uint64_t                             limit_ = 0;

        /// 保护策略与设备窗口；未启用时都是空类型，被空基类优化抹成零字节
        CVM_NO_UNIQUE_ADDRESS Protect prot_{};
        CVM_NO_UNIQUE_ADDRESS Window  win_{};

        /// JIT 失效代数，见 jit_generation()
        std::uint64_t jit_generation_ = 1;
    };

    template <class Protect, class Window>
    inline std::size_t storage<Protect, Window>::tables() const noexcept {
        std::size_t n = 0;
        for (const auto& t : index_)
            n += t != nullptr ? 1 : 0;
        return n;
    }

    /// make_unique 的值初始化同时把整表清零，省掉单独的 memset
    template <class Protect, class Window>
    inline std::unique_ptr<page_ref[]> storage<Protect, Window>::add_table() {
        return std::make_unique<page_ref[]>(1ull << index_bits);
    }

    /// 页池：一块 slab 是 slab_pages 页，值初始化即全零，省掉逐页 memset
    template <class Protect, class Window>
    inline std::byte* storage<Protect, Window>::add_page() {
        const std::size_t idx = used_++;
        if (idx % slab_pages == 0)
            slabs_.push_back(std::make_unique<std::byte[]>(slab_pages * page_size));
        return slabs_.back().get() + (idx % slab_pages) * page_size;
    }

    template <class Protect, class Window>
    inline trap_ptr storage<Protect, Window>::map_borrowed(std::uint64_t pa, std::byte* host,
                                                           std::uint64_t len, bool readonly) {
        if (len == 0)
            return nullptr;
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, memory_fault::access::store});

        const std::uint64_t off   = pa & (page_size - 1);
        std::uint64_t       first = pa - off;
        std::byte*          p     = host - off;
        for (std::uint64_t left = len + off; left != 0;
             left            = left > page_size ? left - page_size : 0) {
            page_ref& r = ref_page(first);
            r.ptr       = p;
            r.readonly  = readonly;
            first += page_size;
            p += page_size;
        }
        return nullptr;
    }

    template <class Protect, class Window>
    inline trap_ptr storage<Protect, Window>::unmap(std::uint64_t pa, std::uint64_t len) {
        if (len == 0)
            return nullptr;
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, memory_fault::access::load});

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

    template <class Protect, class Window>
    inline trap_ptr storage<Protect, Window>::read(std::uint64_t pa, void* buf, std::uint64_t len) const {
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, memory_fault::access::load});
        copy_out(pa, buf, len);
        return nullptr;
    }

    template <class Protect, class Window>
    inline trap_ptr storage<Protect, Window>::write(std::uint64_t pa, const void* buf, std::uint64_t len) {
        if (!in_range(pa, len)) [[unlikely]]
            return make_trap(memory_fault{pa, len, memory_fault::access::store});
        return copy_in(pa, buf, len);
    }

    template <class Protect, class Window>
    inline void storage<Protect, Window>::copy_out(std::uint64_t pa, void* dst, std::uint64_t len) const {
        auto* out = static_cast<std::byte*>(dst);
        while (len != 0) {
            const std::uint64_t off  = pa & (page_size - 1);
            const std::uint64_t room = page_size - off;
            const std::uint64_t n    = room < len ? room : len;
            const page_ref*     r    = find_raw(pa);
            if (r == nullptr)
                std::memset(out, 0, static_cast<std::size_t>(n));
            else
                std::memcpy(out, r->ptr + off, static_cast<std::size_t>(n));
            out += n;
            pa += n;
            len -= n;
        }
    }

    template <class Protect, class Window>
    inline trap_ptr storage<Protect, Window>::copy_in(std::uint64_t pa, const void* src, std::uint64_t len) {
        auto* in = static_cast<const std::byte*>(src);
        while (len != 0) {
            const std::uint64_t off  = pa & (page_size - 1);
            const std::uint64_t room = page_size - off;
            const std::uint64_t n    = room < len ? room : len;
            const page_ref&     r    = page_for_write(pa);
            if (r.readonly) [[unlikely]]
                return make_trap(memory_fault{pa, n, memory_fault::access::store});
            std::memcpy(r.ptr + off, in, static_cast<std::size_t>(n));
            in += n;
            pa += n;
            len -= n;
        }
        return nullptr;
    }

} // namespace cvm2::detail::memory
