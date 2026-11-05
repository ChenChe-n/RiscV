#pragma once

/// 一台虚拟机：一份处理器状态、一份内存、一份设备总线。
/// 只提供单步；批量执行、断点、限额交给宿主的循环。
///
/// 单核单访问者：一台机器只有一份状态，没有并发握手。
/// 内存侧的一切（地址翻译、原子扩展的保留集）都在内存子系统里，
/// 设备侧在总线上，指令层把两者都当作透明的访存来源。
/// WFI 让单步可以跨越多步：等待期间机器停在指令上，宿主据此让出 CPU。

#include <chrono>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/priv.hpp"
#include "cvm/cpu/reg/zicntr.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm {

    template <class... Ext>
    class vm {
    public:
        using cpu_t  = vcpu<Ext...>;
        using regs_t = typename cpu_t::regs_t;
        using vram_t = typename cpu_t::vram_t;
        using vio_t  = typename cpu_t::vio_t;

        /// 有没有特权级可分；没有时单步与陷入的一切都由宿主经手
        static constexpr bool privileged = detail::privilege::enabled<regs_t>;
        /// 有没有设备窗口；没有时内存子系统里连判定代码都不存在
        static constexpr bool windowed = vio_t::has_devices;

        explicit vm(std::uint64_t mem_size)
            : mem_(mem_size) {
            init();
        }

        /// 复位：pc 与通用寄存器清零，计数器纪元重取，保留集与保护条目失效；
        /// 内存内容保持
        void reset() noexcept {
            init();
            if constexpr (::cvm::detail::isa::has<::cvm::detail::isa::a, Ext...>)
                mem_.resv().clear();
        }

        /// 一次单步就是一个模拟周期：周期先走，再取指、查表、分派，退休之后判定中断。
        ///
        /// 中断的边界在退休之后：这一条已经落地，此时交付陷入，现场写进目标级、
        /// 特权级切换、pc 指向向量，这一条单步就结束在那里。判定若挪到取指之前，
        /// 交付完还得再执行处理器第一条指令——那一条已经不属于这条单步了。
        ///
        /// 唯一的例外是 WFI：它把处理器留在指令上等中断，等待期间不取指、
        /// 不推进周期与退休计数，每一次单步只重新采样中断源。唤醒时 WFI 才
        /// 退休，pc 落到下一条，中断的恢复点因此是 WFI 之后。
        ///
        /// 返回空指针表示本条已结束——要么正常退休，要么它引起的陷入已经交付完毕。
        /// 返回非空表示宿主必须接手，此时寄存器组与 pc 都停在这条指令执行前的状态。
        ///
        /// 目前只有机器模式的环境调用会交给宿主：宿主就是机器模式的固件，
        /// ECALL 的语义只存在于机器之外。其余陷入一律按委派位落到 M 或 S 的向量上。
        ///
        /// 周期计数在失败时照走，退休计数只在成功退休后走；等待期间两者都不走
        trap_ptr step() {
            // 指令层只认寄存器组，显式取基类引用挡住派生→基类的隐式推导
            regs_t& r = regs_;

            if constexpr (privileged) {
                if (r.csr.waiting()) {
                    const bool woke = r.csr.consume_wake();
                    sample_irqs(r);
                    if (!r.csr.irq_requested() && !woke)
                        return nullptr;
                    finish_wait(r);
                    return nullptr;
                }
            }

            detail::reg::tick_cycle(r);

            cpu::inst::fetch_result f = cpu::inst::fetch<cpu_t::compressed>(mem_, r.pc);
            if (f.err) [[unlikely]] {
                if constexpr (privileged)
                    return detail::privilege::deliver(r, mem_, std::move(f.err));
                else
                    return std::move(f.err);
            }

            trap_ptr err = cpu::inst::execute(cpu_t::inst_map, r, mem_, io_, f.inst);
            if (err) {
                if constexpr (privileged)
                    return detail::privilege::deliver(r, mem_, std::move(err));
                else
                    return err;
            }

            // 刚执行的可能是 WFI：它不推进 pc，是否立刻完成取决于这一刻的中断
            if constexpr (privileged) {
                if (r.csr.waiting()) {
                    const bool woke = r.csr.consume_wake();
                    sample_irqs(r);
                    if (!r.csr.irq_requested() && !woke)
                        return nullptr;
                    finish_wait(r);
                    return nullptr;
                }
            }

            detail::reg::tick_instret(r);
            if constexpr (privileged) {
                sample_irqs(r);
                detail::privilege::take_interrupt(r, mem_);
            }
            return nullptr;
        }

        /// 是否停在 WFI 上等中断。宿主的循环看到真值就该让出 CPU，
        /// 而不是继续空转调用 step——库不替宿主决定等多久
        bool waiting() const noexcept {
            if constexpr (privileged)
                return regs_.csr.waiting();
            else
                return false;
        }

        /// 宿主注入一次唤醒：设备事件、宿主定时器或调试请求都走这里。
        /// 规范允许 WFI 因任何原因结束，下一次单步会让它退休。
        /// 只在等待态接受，免得提前调用留下的标志误唤醒后面某条 WFI
        void wake() noexcept {
            if constexpr (privileged) {
                if (regs_.csr.waiting())
                    regs_.csr.request_wake();
            }
        }

        cpu_t& cpu() noexcept {
            return regs_;
        }
        const cpu_t& cpu() const noexcept {
            return regs_;
        }

        /// 寄存器组视图；指令层只认识这一层
        regs_t& regs() noexcept {
            return regs_;
        }
        const regs_t& regs() const noexcept {
            return regs_;
        }

        vram_t& mem() noexcept {
            return mem_;
        }
        const vram_t& mem() const noexcept {
            return mem_;
        }

        vio_t& io() noexcept {
            return io_;
        }

        std::uint64_t pc() const noexcept {
            return regs_.pc;
        }

    private:
        /// 重新采样全部中断源：定时器、外部中断与软件中断，每次单步恰好一次
        void sample_irqs(regs_t& r) noexcept {
            if constexpr (privileged) {
                detail::privilege::refresh_timer(r, io_);
                if constexpr (detail::has_plic<vio_t>) {
                    // 外部中断线先进控制器：设备按自报的源号登记电平，
                    // 两个 context 各自仲裁，M / S 的外部中断位分开驱动
                    io_.for_each([&](auto& d) {
                        if constexpr (requires { d.irq_line(); d.irq_source; })
                            io_.plic_set_line(d.irq_source, d.irq_line());
                    });
                    r.csr.set_pending(detail::reg::irq_bits::meip, io_.plic_m_irq());
                    if constexpr (detail::privilege::csr_t<regs_t>::has_s)
                        r.csr.set_pending(detail::reg::irq_bits::seip, io_.plic_s_irq());
                } else if constexpr (windowed) {
                    // 没有控制器时外部中断线直连机器外部中断位——电平语义，
                    // 每步遍历全部设备重算，应答后自然落下。
                    // 没有中断线的设备自动跳过，加设备不必改这里
                    bool ext = false;
                    io_.for_each([&](auto& d) {
                        if constexpr (requires { d.irq_line(); }) {
                            if (d.irq_line())
                                ext = true;
                        }
                    });
                    r.csr.set_pending(detail::reg::irq_bits::meip, ext);
                }
                if constexpr (detail::has_msip<vio_t>)
                    r.csr.set_pending(detail::reg::irq_bits::msip, io_.msip());
            }
        }

        /// WFI 结束：清等待、指令退休、把这一刻的中断交付掉。
        /// pc 先落到下一条，中断现场里的恢复点才是 WFI 之后
        void finish_wait(regs_t& r) noexcept {
            r.csr.clear_wait();
            r.pc += 4;
            detail::reg::tick_instret(r);
            detail::privilege::take_interrupt(r, mem_);
        }

        void init() noexcept {
            regs_ = cpu_t{};
            // 平台时基挂在总线上，不随处理器复位重取纪元：它是设备，不是 hart 状态
            if constexpr (detail::reg::has_counters<regs_t>::value)
                regs_.ctr.epoch = std::chrono::steady_clock::now();
            // 保护条目是机器级状态，跟寄存器一起复位；内存内容不受影响
            if constexpr (detail::vram::has_pmp<vram_t>)
                mem_.pmp().clear();
            // 设备窗口装配：内存子系统把落在窗口里的访存转发给设备；
            // DMA 入口一并挂上——设备经宿主视图读写客户机物理内存，
            // 不过翻译不过保护，与真实设备看物理地址一致
            if constexpr (windowed) {
                mem_.attach(io_);
                // 需要 DMA 的设备挂上宿主视图入口；不认内存子系统类型，
                // 由无捕获函数指针转发。没有 DMA 的设备自动跳过
                io_.for_each([this](auto& d) {
                    using dev_t = std::remove_cvref_t<decltype(d)>;
                    if constexpr (detail::dma_device<dev_t>) {
                        d.attach_dma(
                            &mem_,
                            [](void* s, std::uint64_t pa, void* dst, std::uint64_t len) {
                                return static_cast<vram_t*>(s)->read(pa, dst, len);
                            },
                            [](void* s, std::uint64_t pa, const void* src, std::uint64_t len) {
                                return static_cast<vram_t*>(s)->write(pa, src, len);
                            });
                    }
                });
            }
            if constexpr (privileged)
                detail::privilege::sync(regs_, mem_);
        }

        cpu_t  regs_{};
        vram_t mem_;
        vio_t  io_{};
    };

    /// RV32I 的最小可用配置
    using vm32 = vm<detail::isa::rv32i>;

} // namespace cvm
