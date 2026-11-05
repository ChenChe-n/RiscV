#pragma once

/// 设备总线：形态由扩展清单唯一确定。
///
/// 基础形态只有定时器比较值——平台把它放在内存映射的设备里，没有设备窗口时
/// 由宿主写这个字段扮演固件，与「宿主就是机器模式」这条分工一致。
/// 清单里出现设备标签时，每个标签对应一台设备、一个编译期固定的窗口：
/// 设备逻辑都在本目录各设备自己的文件里，内存子系统只负责把落在窗口里的
/// 访存转发过来——保护先行，窗口其次，RAM 最后。
///
/// 设备清单是唯一真值：总线形态、窗口表、中断线遍历都由它推导，
/// 不另写一份地址或设备清单。将来给客户机的设备树是这份表的序列化视图，
/// 不是反过来解析设备树来搭窗口。

#include <cstdint>
#include <type_traits>

#include "cvm/cpu/isa.hpp"
#include "cvm/vio/virtio_blk.hpp"

namespace cvm {

    class vio {
    public:
        /// 基础形态没有设备
        static constexpr bool has_devices = false;

        /// 机器级定时器比较值：当前时间到达它就置起 MTIP。
        /// 初值为最大值，等于「永不触发」
        std::uint64_t mtimecmp = ~std::uint64_t{0};
    };

    namespace detail {

        /// 设备类型清单：编译期定长，是「这台机器有哪些设备」的唯一真值
        template <class... D>
        struct device_list {};

        /// 标签 → 设备类型。未登记的标签映射到 void，拼接时自动跳过；
        /// 加设备只需在这里补一条特化
        template <class Tag>
        struct device_of {
            using type = void;
        };
        template <>
        struct device_of<isa::vio_virtio_blk> {
            using type = ::cvm::virtio_blk;
        };

        namespace device_detail {
            template <class List, class... T>
            struct collect;
            template <class... D>
            struct collect<device_list<D...>> {
                using type = device_list<D...>;
            };
            template <class... D, class T, class... R>
            struct collect<device_list<D...>, T, R...>
                : std::conditional_t<std::is_void_v<T>, collect<device_list<D...>, R...>,
                                     collect<device_list<D..., T>, R...>> {};
        } // namespace device_detail

        template <class... Ext>
        using device_list_of =
            typename device_detail::collect<device_list<>, typename device_of<Ext>::type...>::type;

        /// 一台设备一个槽位。多重继承让每台设备保留完整类型：
        /// 没有类型擦除，也没有运行时容器
        template <class D>
        struct device_slot {
            D value{};
        };

        /// 需要 DMA 的设备自报 attach_dma；装配时按能力分派，不必逐台点名
        template <class D>
        concept dma_device = requires(D& d) { d.attach_dma(nullptr, nullptr, nullptr); };

        template <class List>
        struct machine_of;

        template <class... D>
        struct machine_of<device_list<D...>> : vio, device_slot<D>... {
            static constexpr bool has_devices = sizeof...(D) != 0;

            /// 按扩展标签取设备：标签与设备一一对应，写错标签编译期就拦下
            template <class Tag>
            auto& get() noexcept {
                using dev = typename device_of<Tag>::type;
                static_assert((std::is_same_v<dev, D> || ...), "该标签的设备不在本配置里");
                return static_cast<device_slot<dev>&>(*this).value;
            }
            template <class Tag>
            const auto& get() const noexcept {
                using dev = typename device_of<Tag>::type;
                static_assert((std::is_same_v<dev, D> || ...), "该标签的设备不在本配置里");
                return static_cast<const device_slot<dev>&>(*this).value;
            }

            /// 遍历全部设备：窗口装配、DMA 入口、中断线采样都从这一处出发。
            /// 空清单时折叠为空，没有任何运行时开销
            template <class F>
            void for_each([[maybe_unused]] F&& f) {
                (f(static_cast<device_slot<D>&>(*this).value), ...);
            }
            template <class F>
            void for_each([[maybe_unused]] F&& f) const {
                (f(static_cast<const device_slot<D>&>(*this).value), ...);
            }
        };

        /// 没有设备时总线就是基础形态本身，不额外套一层派生类：
        /// 宿主一直可以直接用 cvm::vio，配置变化不改变这个对外类型
        template <class List>
        struct machine_selector {
            using type = machine_of<List>;
        };
        template <>
        struct machine_selector<device_list<>> {
            using type = vio;
        };

        /// 形态选择是内部机制：宿主按扩展清单写 vm<...>，
        /// 配置设备时用 io() 视图，不需要点名这个别名
        template <class... Ext>
        using vio_of = typename machine_selector<device_list_of<Ext...>>::type;

    } // namespace detail

} // namespace cvm
