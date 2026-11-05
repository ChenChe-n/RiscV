#pragma once

/// 一台虚拟机：一份处理器状态、一份内存、一份设备总线。
/// 只提供单步；批量执行、断点、限额交给宿主的循环。
///
/// 单核单访问者：一台机器只有一份状态，没有并发握手。
/// 内存侧的一切（地址翻译、原子扩展的保留集）都在内存子系统里，
/// 设备侧的将来进总线，指令层把两者都当作透明的访存来源。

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
        /// 返回空指针表示本条已结束——要么正常退休，要么它引起的陷入已经交付完毕。
        /// 返回非空表示宿主必须接手，此时寄存器组与 pc 都停在这条指令执行前的状态。
        ///
        /// 目前只有机器模式的环境调用会交给宿主：宿主就是机器模式的固件，
        /// ECALL 的语义只存在于机器之外。其余陷入一律按委派位落到 M 或 S 的向量上。
        ///
        /// 周期计数在失败时照走，退休计数只在成功退休后走
        trap_ptr step() {
            // 指令层只认寄存器组，显式取基类引用挡住派生→基类的隐式推导
            regs_t& r = regs_;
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
            detail::reg::tick_instret(r);

            // 退休之后才判定中断：定时器与外部设备都在这一刻被重新采样
            if constexpr (privileged) {
                detail::privilege::refresh_timer(r, io_);
                if constexpr (windowed) {
                    // 外部中断线是电平：每步遍历全部设备重算，应答后自然落下。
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
                detail::privilege::take_interrupt(r, mem_);
            }
            return nullptr;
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
        void init() noexcept {
            regs_ = cpu_t{};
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
