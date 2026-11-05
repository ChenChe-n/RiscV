#pragma once

/// 设备窗口：物理地址空间里划给设备的若干段。
/// 访存命中某个窗口就转发给那台设备，都不命中照走 RAM。
/// 窗口是存储层的编译期策略：设备清单由扩展列表唯一确定，
/// 没有设备的配置用空类型，判定与转发一起消失，访存路径回到纯搬运。
///
/// 三道闸门的次序固定：保护先行（PMP 管全部物理内存，含 I/O），
/// 窗口其次，地址空间判定最后。取指不分发——设备窗口里没有代码。
///
/// 槽位种类是编译期定的，设备对象是运行期挂的：换设备、延迟装配、
/// 换背板都不改窗口表。设备数量是个位数，线性探测展开成直线比较
/// 比区间树便宜，也没有类型擦除与堆容器。

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

#include "cvm/trap.hpp"

namespace cvm::detail::vram {

    /// 没有设备的配置：零状态占位
    struct no_window {
        static constexpr bool present = false;
    };

    /// 一段窗口的布局。宿主据此拼设备树，不必另写一份地址清单
    struct window_region {
        std::uint64_t base = 0;
        std::uint64_t size = 0;
    };

    /// Dev 提供 base_addr / window_size 与模板 load<T> / store<T>。
    /// 访存以「窗口内偏移」交给设备，设备看到的陷入值因此也是偏移——
    /// 设备访问出错时软件看到的是寄存器偏移，不是物理地址，这反而更好定位
    template <class... Devs>
    struct window_set {
        static constexpr bool        present = true;
        static constexpr std::size_t count   = sizeof...(Devs);

        /// 编译期布局表；设备树是它的序列化视图，不是反过来
        static constexpr std::array<window_region, count> layout{
            {{Devs::base_addr, Devs::window_size}...}};

    private:
        static constexpr bool disjoint() noexcept {
            constexpr std::array<std::uint64_t, count> b{{Devs::base_addr...}};
            constexpr std::array<std::uint64_t, count> s{{Devs::window_size...}};
            for (std::size_t i = 0; i < count; ++i)
                for (std::size_t j = i + 1; j < count; ++j)
                    // 按减法判交叠，避开 base + size 的溢出
                    if (b[i] < b[j] ? s[i] > b[j] - b[i] : s[j] > b[i] - b[j])
                        return false;
            return true;
        }
        static_assert(disjoint(), "设备窗口两两不得重叠");

        std::tuple<Devs*...> slots_{};

        template <class T, class D>
        static bool probe_load(D* p, std::uint64_t pa, load_result<T>& out) {
            if (p == nullptr || pa < D::base_addr || pa - D::base_addr >= D::window_size)
                return false;
            const std::uint64_t off = pa - D::base_addr;
            // 命中即定论：设备寄存器访问不能拆，未对齐或跨出窗口一律报失败，
            // 不能让半截落进 RAM。窗口判定在对齐之前，所以这条必须在这里拦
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
            if (p == nullptr || pa < D::base_addr || pa - D::base_addr >= D::window_size)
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
        /// 运行期把设备对象挂进槽位；未装配的槽位保持空指针，一律不命中
        template <class D>
        void attach(D& d) noexcept {
            static_assert((std::is_same_v<D, Devs> || ...), "设备不在窗口清单里");
            std::get<D*>(slots_) = &d;
        }

        /// 命中即短路：返回真表示结果已由设备填好，调用方不再走 RAM
        template <class T>
        bool try_load(std::uint64_t pa, load_result<T>& out) const {
            return std::apply(
                [&]<class... D>(D*... p) { return (probe_load<T>(p, pa, out) || ...); }, slots_);
        }

        template <class T>
        bool try_store(std::uint64_t pa, T value, trap_ptr& out) {
            return std::apply(
                [&]<class... D>(D*... p) {
                    return (probe_store<T>(p, pa, value, out) || ...);
                },
                slots_);
        }

        /// 窗口层对外查询：某个物理地址是否落在已装配设备的领地。
        /// 访存路径不用它——命中一律由 try_load / try_store 收下
        bool in_range(std::uint64_t pa) const noexcept {
            return std::apply(
                [&]<class... D>(D*... p) {
                    return ((p != nullptr && pa >= D::base_addr &&
                             pa - D::base_addr < D::window_size) ||
                            ...);
                },
                slots_);
        }
    };

} // namespace cvm::detail::vram
