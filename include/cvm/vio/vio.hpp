#pragma once

/// 设备总线：形态由扩展清单唯一确定。
///
/// 基础形态只有定时器比较值——平台把它放在内存映射的设备里，没有设备窗口时
/// 由宿主写这个字段扮演固件，与「宿主就是机器模式」这条分工一致。
/// 清单里出现设备标签时，每个标签对应一台设备、一个编译期固定的窗口：
/// 定时器那两个标签把比较值变成客户机可写的寄存器、把时基变成可读的寄存器，
/// 而比较值本身始终只有总线里这一份。
/// 设备逻辑都在本目录各设备自己的文件里，内存子系统只负责把落在窗口里的
/// 访存转发过来——保护先行，窗口其次，RAM 最后。
///
/// 设备清单是唯一真值：总线形态、窗口表、中断线遍历都由它推导，
/// 不另写一份地址或设备清单。将来给客户机的设备树是这份表的序列化视图，
/// 不是反过来解析设备树来搭窗口。

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/isa.hpp"
#include "cvm/vio/mtime.hpp"
#include "cvm/vio/msip.hpp"
#include "cvm/vio/plic.hpp"
#include "cvm/vio/uart.hpp"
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
        template <>
        struct device_of<isa::vio_mtime> {
            using type = ::cvm::mtime;
        };
        template <>
        struct device_of<isa::vio_mtimecmp> {
            using type = ::cvm::mtimecmp;
        };
        template <>
        struct device_of<isa::vio_uart> {
            using type = ::cvm::uart;
        };
        template <>
        struct device_of<isa::vio_plic> {
            using type = ::cvm::plic;
        };
        template <>
        struct device_of<isa::vio_msip> {
            using type = ::cvm::msip;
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

            /// 装配时把需要总线状态的设备绑上来
            machine_of() noexcept {
                bind();
            }
            // 设备窗口与比较值窗口都引用对象内部的状态，搬走之后指针会指向旧对象；
            // 与需要 DMA 的设备一样，带设备的总线不许复制或移动
            machine_of(const machine_of&)            = delete;
            machine_of& operator=(const machine_of&) = delete;
            machine_of(machine_of&&)                 = delete;
            machine_of& operator=(machine_of&&)      = delete;

            /// 平台时基的读值：只有挂了时基设备的总线才有这个成员。
            /// CSR 的 time 与定时器判定都从它取值，未挂载时这一层整块不存在
            std::uint64_t mtime() const noexcept
                requires (std::is_same_v<D, ::cvm::mtime> || ...)
            {
                return get<isa::vio_mtime>().read();
            }

            /// 外部中断控制器：机器把各设备的中断线按源号登记进来，
            /// 两个 context 各自决定要不要拉起对应级的外部中断位
            void plic_set_line(unsigned src, bool level) noexcept
                requires (std::is_same_v<D, ::cvm::plic> || ...)
            {
                get<isa::vio_plic>().set_line(src, level);
            }
            bool plic_m_irq() const noexcept
                requires (std::is_same_v<D, ::cvm::plic> || ...)
            {
                return get<isa::vio_plic>().m_irq();
            }
            bool plic_s_irq() const noexcept
                requires (std::is_same_v<D, ::cvm::plic> || ...)
            {
                return get<isa::vio_plic>().s_irq();
            }

            /// 软件中断：写寄存器置起，机器逐拍采样
            bool msip() const noexcept
                requires (std::is_same_v<D, ::cvm::msip> || ...)
            {
                return get<isa::vio_msip>().irq_line();
            }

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

        private:
            /// 比较值只有一个真值，就在基础总线里；带窗口的设备拿到的是它的视图。
            /// 按能力绑定，加设备不必改这里
            void bind() noexcept {
                for_each([this](auto& d) {
                    if constexpr (requires {
                                      d.attach_compare(static_cast<std::uint64_t*>(nullptr));
                                  })
                        d.attach_compare(&this->mtimecmp);
                });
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

        /// 总线挂没挂外部中断控制器与软件中断：按能力识别，
        /// 机器的采样逻辑据此决定外部中断走控制器还是直连
        template <class Io>
        concept has_plic = requires(Io& io, unsigned src, bool level) {
            { io.plic_set_line(src, level) };
            { io.plic_m_irq() } -> std::convertible_to<bool>;
            { io.plic_s_irq() } -> std::convertible_to<bool>;
        };
        template <class Io>
        concept has_msip = requires(const Io& io) {
            { io.msip() } -> std::convertible_to<bool>;
        };

    } // namespace detail

} // namespace cvm
