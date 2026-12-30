#pragma once

/// 设备清单与总线装配：形态由扩展清单唯一确定。
///
/// 设备清单是唯一真值：总线形态、窗口表、中断线遍历都由它推导，
/// 不另写一份地址或设备清单。将来给客户机的设备树是这份表的序列化视图，
/// 不是反过来解析设备树来搭窗口。
/// 没有设备时总线就是基础形态 cvm2::vio 本身，不额外套一层派生类，
/// 配置变化不改变这个对外类型。

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "cvm2/core/port.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/devices/irq_lines.hpp"
#include "cvm2/devices/mtime.hpp"
#include "cvm2/devices/msip.hpp"
#include "cvm2/devices/goldfish_rtc.hpp"
#include "cvm2/devices/plic.hpp"
#include "cvm2/devices/uart.hpp"
#include "cvm2/devices/devices.hpp"
#include "cvm2/devices/virtio_blk.hpp"
#include "cvm2/devices/virtio_network/net.hpp"
#include "cvm2/devices/virtio_rng.hpp"

namespace cvm2::detail {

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
        using type = ::cvm2::virtio_blk;
    };
    template <>
    struct device_of<isa::vio_virtio_rng> {
        using type = ::cvm2::virtio_rng;
    };
    template <>
    struct device_of<isa::vio_virtio_net> {
        using type = ::cvm2::virtio_net;
    };
    template <>
    struct device_of<isa::vio_mtime> {
        using type = ::cvm2::mtime;
    };
    template <>
    struct device_of<isa::vio_mtimecmp> {
        using type = ::cvm2::mtimecmp;
    };
    template <>
    struct device_of<isa::vio_uart> {
        using type = ::cvm2::uart;
    };
    template <>
    struct device_of<isa::vio_plic> {
        using type = ::cvm2::plic;
    };
    template <>
    struct device_of<isa::vio_msip> {
        using type = ::cvm2::msip;
    };
    template <>
    struct device_of<isa::vio_goldfish_rtc> {
        using type = ::cvm2::goldfish_rtc;
    };

    /// 清单顺序与书写顺序一致，void 项自动剔除
    template <class List, class... T>
    struct collect_devices;
    template <class... D>
    struct collect_devices<device_list<D...>> {
        using type = device_list<D...>;
    };
    template <class... D, class T, class... R>
    struct collect_devices<device_list<D...>, T, R...>
        : std::conditional_t<std::is_void_v<T>, collect_devices<device_list<D...>, R...>,
                             collect_devices<device_list<D..., T>, R...>> {};

    template <class... Ext>
    using device_list_of =
        typename collect_devices<device_list<>, typename device_of<Ext>::type...>::type;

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

        /// 中断线位图：宽度在编译期由设备清单的源号定死
        using irq_lines_t = irq_lines<irq_width<D...>()>;

        /// 退休后每步问一次「线翻了没有」。整张表与快照比较，一次就是全部开销；
        /// 上一次快照由总线自己留着，机器不必认识位图类型。
        ///
        /// 这里必须是 const：它会出现在每条指令的退休路径上，而调用点持有的是
        /// 可写的总线对象。非 const 会让编译器假设这一步可能改写总线里的任何
        /// 字段（时基缓存也在里面），于是后面所有读都得重新加载——实测这一条
        /// 就能吃掉四成吞吐
        CVM_FORCE_INLINE bool irq_lines_changed() const noexcept {
            if (lines_ == seen_)
                return false;
            seen_ = lines_;
            return true;
        }

        /// 当前线状态；PLIC 的挂起位图与源号对齐，直接吃这一个字
        std::uint32_t irq_lines_low32() const noexcept {
            return lines_.low32();
        }
        bool irq_lines_any() const noexcept {
            return lines_.any();
        }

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
            requires(std::is_same_v<D, ::cvm2::mtime> || ...)
        {
            return get<isa::vio_mtime>().read();
        }

        /// 兼容的摊薄采样视图；定时器中断判定在外层步数节流后改走 mtime()，
        /// 避免此处 64 次调用的缓存刷新再增加一层到期延迟
        std::uint64_t mtime_sampled() const noexcept
            requires(std::is_same_v<D, ::cvm2::mtime> || ...)
        {
            return get<isa::vio_mtime>().sample();
        }

        /// 外部中断控制器：机器把各设备的中断线按源号登记进来，
        /// 两个 context 各自决定要不要拉起对应级的外部中断位
        void plic_set_line(unsigned src, bool level) noexcept
            requires(std::is_same_v<D, ::cvm2::plic> || ...)
        {
            get<isa::vio_plic>().set_line(src, level);
        }

        /// 整字送进控制器：位图的位号就是源号，一次覆盖全部源
        void plic_set_lines(std::uint32_t word) noexcept
            requires(std::is_same_v<D, ::cvm2::plic> || ...)
        {
            get<isa::vio_plic>().set_lines(word);
        }
        /// 一次取回两个 context 的输出，位 0 机器级、位 1 监督级
        CVM_FORCE_INLINE unsigned plic_irq_mask() const noexcept
            requires(std::is_same_v<D, ::cvm2::plic> || ...)
        {
            return get<isa::vio_plic>().irq_mask();
        }

        bool plic_m_irq() const noexcept
            requires(std::is_same_v<D, ::cvm2::plic> || ...)
        {
            return get<isa::vio_plic>().m_irq();
        }
        bool plic_s_irq() const noexcept
            requires(std::is_same_v<D, ::cvm2::plic> || ...)
        {
            return get<isa::vio_plic>().s_irq();
        }

        /// 软件中断：写寄存器置起，机器逐拍采样
        bool msip() const noexcept
            requires(std::is_same_v<D, ::cvm2::msip> || ...)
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

        /// 带宿主定时器的设备（如 RTC 闹钟）在定时器采样点获得一次轮询机会
        void poll_devices() noexcept {
            for_each([](auto& d) {
                if constexpr (requires { d.poll(); })
                    d.poll();
            });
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
            // 中断线：有源号的设备各占一位，状态变化时自己置位。
            // 位号就是源号，PLIC 那边不必再做一次翻译
            for_each([this](auto& d) {
                using dev = std::remove_cvref_t<decltype(d)>;
                if constexpr (irq_source_of<dev>::present && requires {
                                  d.attach_irq_lines(static_cast<std::uint64_t*>(nullptr), 0u);
                              }) {
                    constexpr unsigned bit = irq_source_of<dev>::value;
                    d.attach_irq_lines(lines_.word_ptr(bit), bit % 64);
                }
            });
        }

        irq_lines_t          lines_{};
        mutable irq_lines_t  seen_{};
    };

    /// 没有设备时总线就是基础形态本身，不额外套一层派生类：
    /// 宿主一直可以直接用 cvm2::vio，配置变化不改变这个对外类型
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
    concept has_plic = requires(Io& io, unsigned src, bool level, std::uint32_t word) {
        { io.plic_set_line(src, level) };
        { io.plic_set_lines(word) };
        { io.plic_irq_mask() } -> std::convertible_to<unsigned>;
        { io.plic_m_irq() } -> std::convertible_to<bool>;
        { io.plic_s_irq() } -> std::convertible_to<bool>;
    };
    template <class Io>
    concept has_msip = requires(const Io& io) {
        { io.msip() } -> std::convertible_to<bool>;
    };

} // namespace cvm2::detail
