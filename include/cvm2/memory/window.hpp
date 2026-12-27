#pragma once

/// 设备窗口：物理地址空间里划给设备的若干段。
/// 访存命中某个窗口就转发给那台设备，都不命中照走 RAM。
/// 窗口是存储层的编译期策略：设备清单由扩展列表唯一确定，
/// 没有设备的配置用空类型，判定与转发一起消失，访存路径回到纯搬运。
///
/// 三道闸门的次序固定：保护先行（PMP 管全部物理内存，含 I/O），
/// 窗口其次，地址空间判定最后。取指不分发——设备窗口里没有代码。
///
/// 查找分两级：先用编译期算出的总范围做一次判断，范围外（也就是绝大多数
/// RAM 访问）直接放行，与设备数无关的常数时间；范围内才进查找。查找按
/// 基址排序后的窗口表走二分，递归模板在编译期展开成决策树——没有循环、
/// 没有间接调用、没有类型擦除，分支目标全是编译期常量。未命中要探完整条
/// 路径，命中是路径长度级，两者都只与「落在总范围内的访问」有关。
///
/// 槽位种类是编译期定的，设备对象是运行期挂的：换设备、延迟装配、
/// 换背板都不改窗口表。排序让探测、重叠检查与布局都不受扩展列表书写顺序影响。

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

#include "cvm2/core/trap.hpp"

namespace cvm2::detail::memory {

    /// 没有设备的配置：零状态占位
    struct no_window {
        static constexpr bool present = false;
    };

    /// 一段窗口的布局。宿主据此拼设备树，不必另写一份地址清单
    struct window_region {
        std::uint64_t base = 0;
        std::uint64_t size = 0;
    };

    namespace window_detail {
        /// 编译期把槽位下标按基址排好；设备数是个位数，插排足够
        template <std::size_t N>
        constexpr std::array<std::size_t, N> sorted_order(
            const std::array<std::uint64_t, N>& b) noexcept {
            std::array<std::size_t, N> a{};
            for (std::size_t i = 0; i < N; ++i)
                a[i] = i;
            for (std::size_t i = 1; i < N; ++i) {
                const std::size_t key = a[i];
                std::size_t       j   = i;
                while (j > 0 && b[a[j - 1]] > b[key]) {
                    a[j] = a[j - 1];
                    --j;
                }
                a[j] = key;
            }
            return a;
        }
    } // namespace window_detail

    /// Dev 提供 base_addr / window_size 与模板 load<T> / store<T>。
    /// 访存以「窗口内偏移」交给设备，设备看到的陷入值因此也是偏移——
    /// 设备访问出错时软件看到的是寄存器偏移，不是物理地址，这反而更好定位
    template <class... Devs>
    struct window_set {
        static constexpr bool        present = true;
        static constexpr std::size_t count   = sizeof...(Devs);
        using dev_tuple = std::tuple<Devs...>;

    private:
        static constexpr std::array<std::uint64_t, count> bases{{Devs::base_addr...}};
        static constexpr std::array<std::uint64_t, count> sizes{{Devs::window_size...}};

        /// 按基址升序的槽位下标；清单顺序与地址顺序不一致时由它抹平
        static constexpr std::array<std::size_t, count> order =
            window_detail::sorted_order<count>(bases);

        static_assert(((Devs::window_size != 0) && ...), "设备窗口大小不能为零");

        /// 所有窗口的并集范围，用闭区间末端记：base + (size - 1) 在地址空间
        /// 顶端也不会回绕。范围是一次判断，不是逐台探测
        static constexpr std::uint64_t min_base = [] {
            std::uint64_t v = ~std::uint64_t{0};
            for (std::size_t i = 0; i < count; ++i)
                if (bases[i] < v)
                    v = bases[i];
            return count == 0 ? std::uint64_t{0} : v;
        }();
        static constexpr std::uint64_t max_last = [] {
            std::uint64_t v = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint64_t last = bases[i] + (sizes[i] - 1);
                if (last > v)
                    v = last;
            }
            return v;
        }();

        /// 排序之后只需检查相邻两项，不用两两比
        static constexpr bool disjoint() noexcept {
            for (std::size_t i = 1; i < count; ++i) {
                const std::size_t p = order[i - 1];
                const std::size_t c = order[i];
                // 排序保证 bases[c] >= bases[p]；减法写法避开 base + size 的溢出
                if (sizes[p] > bases[c] - bases[p])
                    return false;
            }
            return true;
        }
        static_assert(disjoint(), "设备窗口两两不得重叠");

        std::tuple<Devs*...> slots_{};

        static constexpr bool outside(std::uint64_t pa) noexcept {
            if constexpr (count == 0)
                return true;
            return pa < min_base || pa > max_last;
        }

        /// 在 [Lo, Hi) 上二分。Lo / Hi / Mid 都是编译期常量，递归实例
        /// 因此展开成一棵静态决策树；叶子把槽位指针交给动作，不再返回下标
        template <std::size_t Lo, std::size_t Hi, class F>
        bool search(std::uint64_t pa, F&& act) const {
            if constexpr (Lo >= Hi) {
                return false;
            } else {
                constexpr std::size_t Mid = Lo + (Hi - Lo) / 2;
                constexpr std::size_t idx = order[Mid];
                using D = std::tuple_element_t<idx, dev_tuple>;
                constexpr std::uint64_t b = D::base_addr;
                if (pa < b)
                    return search<Lo, Mid>(pa, act);
                // pa >= b，用减法判「是否越过末端」，避开 b + size 的回绕
                if (pa - b >= D::window_size)
                    return search<Mid + 1, Hi>(pa, act);
                return act(std::get<idx>(slots_));
            }
        }

        /// 落在窗口里之后的动作：设备寄存器访问不能拆，未对齐或跨出窗口
        /// 一律报失败，不能让半截落进 RAM。闸门在对齐之前，所以这条必须在这里拦
        template <class T, class D>
        static bool probe_load(D* p, std::uint64_t pa, load_result<T>& out) {
            if (p == nullptr)
                return false;
            const std::uint64_t off = pa - D::base_addr;
            if ((off & (sizeof(T) - 1)) != 0 || D::window_size < sizeof(T) ||
                off > D::window_size - sizeof(T)) {
                out = {T{}, make_trap(memory_fault{pa, sizeof(T), memory_fault::access::load})};
                return true;
            }
            out = p->template load<T>(off);
            return true;
        }

        template <class T, class D>
        static bool probe_store(D* p, std::uint64_t pa, T value, trap_ptr& out) {
            if (p == nullptr)
                return false;
            const std::uint64_t off = pa - D::base_addr;
            if ((off & (sizeof(T) - 1)) != 0 || D::window_size < sizeof(T) ||
                off > D::window_size - sizeof(T)) {
                out = make_trap(memory_fault{pa, sizeof(T), memory_fault::access::store});
                return true;
            }
            out = p->template store<T>(off, value);
            return true;
        }

    public:
        /// 编译期布局表，按基址升序；设备树是它的序列化视图，不是反过来
        static constexpr std::array<window_region, count> layout = [] {
            std::array<window_region, count> out{};
            for (std::size_t i = 0; i < count; ++i)
                out[i] = {bases[order[i]], sizes[order[i]]};
            return out;
        }();

        /// 运行期把设备对象挂进槽位；未装配的槽位保持空指针，一律不命中
        template <class D>
        void attach(D& d) noexcept {
            static_assert((std::is_same_v<D, Devs> || ...), "设备不在窗口清单里");
            std::get<D*>(slots_) = &d;
        }

        /// 返回真表示结果已由设备填好，调用方不再走 RAM
        template <class T>
        bool try_load(std::uint64_t pa, load_result<T>& out) const {
            // 范围外是常态：一次判断就把 RAM 访问挡在查找之外
            if (outside(pa)) [[likely]] {
                return false;
            }
            return search<0, count>(pa,
                                    [&]<class D>(D* p) { return probe_load<T>(p, pa, out); });
        }

        template <class T>
        bool try_store(std::uint64_t pa, T value, trap_ptr& out) {
            if (outside(pa)) [[likely]] {
                return false;
            }
            return search<0, count>(pa, [&]<class D>(D* p) {
                return probe_store<T>(p, pa, value, out);
            });
        }

        /// 窗口层对外查询：某个物理地址是否落在已装配设备的领地。
        /// 访存路径不用它——命中一律由 try_load / try_store 收下
        bool in_range(std::uint64_t pa) const noexcept {
            if (outside(pa))
                return false;
            return search<0, count>(pa, [](auto* p) { return p != nullptr; });
        }
    };

} // namespace cvm2::detail::memory
