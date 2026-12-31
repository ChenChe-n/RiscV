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
#include <utility>

#include "cvm2/core/port.hpp"
#include "cvm2/debug/stats.hpp"
#include "cvm2/cpu/cpu.hpp"
#include "cvm2/cpu/exec/keys.hpp"
#include "cvm2/cpu/exec/exec.hpp"
#include "cvm2/cpu/deliver.hpp"
#include "cvm2/cpu/reg/counters.hpp"
#include "cvm2/devices/devices.hpp"
#include "cvm2/memory/memory.hpp"
#include "cvm2/platform/timer_precision.hpp"

namespace cvm2 {

    template <class... Ext>
    class vm {
    public:
        using cpu_t  = vcpu<Ext...>;
        using regs_t = typename cpu_t::regs_t;
        using memory_t = typename cpu_t::memory_t;
        using vio_t  = typename cpu_t::vio_t;
        using debug_t = detail::debug::state<Ext...>;

        /// 有没有特权级可分；没有时单步与陷入的一切都由宿主经手
        static constexpr bool privileged = detail::deliver::enabled<regs_t>;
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
            if constexpr (::cvm2::isa::has<::cvm2::isa::a, Ext...>)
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
        CVM_FORCE_INLINE trap_ptr step() {
            if constexpr (debug_t::has_steps)
                ++debug_.steps.value.attempted;
            // 指令层只认寄存器组，显式取基类引用挡住派生→基类的隐式推导
            regs_t& r = regs_;

            if constexpr (privileged) {
                if (r.csr.waiting()) {
                    const bool woke = r.csr.consume_wake();
                    // 等待期间每拍都查时间：WFI 等的正是定时器，摊薄的采样
                    // 周期在这里会把响应推后整整一个周期
                    timer_countdown_ = 1;
                    sample_irqs(r);
                    if (!r.csr.irq_requested() && !woke) {
                        if constexpr (debug_t::has_steps)
                            ++debug_.steps.value.waits;
                        return nullptr;
                    }
                    finish_wait(r);
                    return nullptr;
                }
            }

            detail::reg::tick_cycle(r);

            detail::exec::fetch_result f = detail::exec::fetch<cpu_t::compressed>(mem_, r.pc);
            if (f.err) [[unlikely]] {
                if constexpr (debug_t::has_steps)
                    ++debug_.steps.value.traps;
                if constexpr (debug_t::has_trap) {
                    ++debug_.trap.value.fetch_faults;
                    if constexpr (privileged)
                        ++debug_.trap.value.delivered;
                }
                if constexpr (privileged)
                    return detail::deliver::deliver(r, mem_, std::move(f.err));
                else
                    return std::move(f.err);
            }

            return execute_after_fetch(f.inst);
        }

        /// Execute an instruction word whose fetch has already been validated
        /// by the JIT's executable code-page lookup. This keeps the interpreter
        /// dispatch, trap delivery, WFI completion, retirement and IRQ behavior
        /// identical to step(), while avoiding a second memory fetch.
        /// Call only when not waiting and when the instruction is wholly within
        /// the validated executable page; fetch faults must use step().
        CVM_FORCE_INLINE trap_ptr jit_step_fetched(std::uint32_t inst_word) {
            if constexpr (debug_t::has_steps)
                ++debug_.steps.value.attempted;
            // jit_vm routes WFI through step(), so this entry point always
            // starts at an ordinary instruction boundary.
            detail::reg::tick_cycle(regs_);
            return execute_after_fetch(inst_word);
        }

        /// Interpreter fast path for control transfers (branches/JAL/JALR and
        /// compressed jumps/branches): invokes the exact interpreter handler's
        /// exec() directly without dispatch-table lookup/thunk. Handler source
        /// code is unchanged; post-execution tail matches execute_after_fetch.
        /// Sets handled=false (and touches nothing) for non-supported opcodes.
        CVM_FORCE_INLINE trap_ptr jit_exec_control_fast(std::uint32_t raw, bool& handled) {
            handled = false;
            if constexpr (!::cvm2::isa::has<::cvm2::isa::rv64i, Ext...>)
                return nullptr;
            const auto q2 = raw & 3u;
            const auto maj = raw & 0x7fu;
            const auto f3 = (raw >> 12) & 7u;
            const auto cf3 = (raw >> 13) & 7u;
            const bool branch = q2 == 3u && maj == 0x63u;
            const bool supported = branch
                ? (f3 == 0u || f3 == 1u || (f3 >= 4u && f3 <= 7u))
                : (q2 == 3u
                       ? (maj == 0x6fu || (maj == 0x67u && f3 == 0u))
                       : ((q2 == 1u && (cf3 == 5u || cf3 == 6u || cf3 == 7u)) ||
                          (q2 == 2u && cf3 == 4u)));
            if (!supported)
                return nullptr;

            handled = true;
            if constexpr (debug_t::has_steps)
                ++debug_.steps.value.attempted;
            regs_t& r = regs_;
            detail::reg::tick_cycle(r);

            trap_ptr err;
            if (branch) {
                namespace r32 = ::cvm2::detail::exec::rv32i;
                switch (f3) {
                case 0: err = r32::beq::exec(r, mem_, io_, raw); break;
                case 1: err = r32::bne::exec(r, mem_, io_, raw); break;
                case 4: err = r32::blt::exec(r, mem_, io_, raw); break;
                case 5: err = r32::bge::exec(r, mem_, io_, raw); break;
                case 6: err = r32::bltu::exec(r, mem_, io_, raw); break;
                case 7: err = r32::bgeu::exec(r, mem_, io_, raw); break;
                default: break;
                }
            } else if (q2 == 3u && maj == 0x6fu) {
                err = ::cvm2::detail::exec::rv32i::jal::exec(r, mem_, io_, raw);
            } else if (q2 == 3u) {
                err = ::cvm2::detail::exec::rv32i::jalr::exec(r, mem_, io_, raw);
            } else {
                namespace rc = ::cvm2::detail::exec::rv32i_c;
                if (q2 == 2u) err = rc::stack::exec(r, mem_, io_, raw);
                else if (cf3 == 5u) err = rc::j::exec(r, mem_, io_, raw);
                else if (cf3 == 6u) err = rc::beqz::exec(r, mem_, io_, raw);
                else err = rc::bnez::exec(r, mem_, io_, raw);
            }

            if (err) [[unlikely]] {
                if constexpr (debug_t::has_steps)
                    ++debug_.steps.value.traps;
                if constexpr (debug_t::has_trap) {
                    ++debug_.trap.value.execute_faults;
                    if constexpr (privileged)
                        ++debug_.trap.value.delivered;
                }
                if constexpr (privileged)
                    return detail::deliver::deliver(r, mem_, std::move(err));
                return err;
            }
            if constexpr (debug_t::has_steps)
                ++debug_.steps.value.retired;
            detail::reg::tick_instret(r);
            if constexpr (privileged) {
                // JIT block-boundary deferred IRQ policy (plan 21A): avoid
                // touching PLIC/CSR lines on every branch when nothing is pending;
                // still poll timer periodically and immediately when pending.
                // Leave the final 1->0 decrement to sample_irqs itself so its
                // internal `--timer_countdown_ == 0` reset always fires and the
                // counter can never underflow into negative values (which used
                // to stop refresh_timer permanently after ~2 timer periods).
                if (r.csr.pending() != 0) {
                    sample_irqs(r);
                    detail::deliver::take_interrupt(r, mem_);
                } else if (timer_countdown_ <= 1 || r.csr.timer_dirty()) {
                    sample_irqs(r);
                } else {
                    --timer_countdown_;
                }
            }
            return nullptr;
        }

    private:
        CVM_FORCE_INLINE trap_ptr execute_after_fetch(std::uint32_t inst_word) {
            regs_t& r = regs_;
            if constexpr (debug_t::has_decode) {
                if (detail::exec::is_compressed(inst_word)) {
                    const unsigned key = ((inst_word & 0x3u) << 3) | ((inst_word >> 13) & 0x7u);
                    ++debug_.decode.value.compressed[key];
                    ++debug_.decode.value.compressed_total;
                } else {
                    const unsigned key = ((inst_word & 0x7Fu) << 10) |
                                         (((inst_word >> 12) & 0x7u) << 7) |
                                         ((inst_word >> 25) & 0x7Fu);
                    ++debug_.decode.value.standard[key];
                    ++debug_.decode.value.standard_total;
                }
            }

            trap_ptr err = detail::exec::execute(cpu_t::inst_map, r, mem_, io_, inst_word);
            if (err) {
                if constexpr (debug_t::has_steps)
                    ++debug_.steps.value.traps;
                if constexpr (debug_t::has_trap) {
                    ++debug_.trap.value.execute_faults;
                    if constexpr (privileged)
                        ++debug_.trap.value.delivered;
                }
                if constexpr (privileged)
                    return detail::deliver::deliver(r, mem_, std::move(err));
                else
                    return err;
            }

            // 刚执行的可能是 WFI：它不推进 pc，是否立刻完成取决于这一刻的中断
            if constexpr (privileged) {
                if (r.csr.waiting()) {
                    const bool woke = r.csr.consume_wake();
                    timer_countdown_ = 1;
                    sample_irqs(r);
                    if (!r.csr.irq_requested() && !woke) {
                        if constexpr (debug_t::has_steps)
                            ++debug_.steps.value.waits;
                        return nullptr;
                    }
                    finish_wait(r);
                    return nullptr;
                }
            }

            if constexpr (debug_t::has_steps)
                ++debug_.steps.value.retired;
            detail::reg::tick_instret(r);
            if constexpr (privileged) {
                sample_irqs(r);
                const auto irq_pc = r.pc;
                if constexpr (debug_t::has_interrupt) {
                    if (r.csr.pending() != 0)
                        ++debug_.interrupt.value.pending;
                }
                detail::deliver::take_interrupt(r, mem_);
                if constexpr (debug_t::has_interrupt) {
                    if (r.pc != irq_pc)
                        ++debug_.interrupt.value.delivered;
                }
            }
            return nullptr;
        }

    public:

        /// 是否停在 WFI 上等中断。宿主的循环看到真值就该让出 CPU，
        /// 而不是继续空转调用 step——库不替宿主决定等多久
        bool waiting() const noexcept {
            if constexpr (privileged)
                return regs_.csr.waiting();
            else
                return false;
        }

        /// JIT 块在块尾统一退休 N 条普通指令后的中断采样；不改变现有 step() 路径。
        /// cycle/instret/steps 计数由调用方（jit_vm）按退休条数累加。
        void jit_block_sample_irqs() noexcept {
            if constexpr (privileged) {
                if (regs_.csr.waiting())
                    return;
                sample_irqs(regs_);
                if (regs_.csr.pending() != 0)
                    detail::deliver::take_interrupt(regs_, mem_);
            }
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

        memory_t& mem() noexcept {
            return mem_;
        }
        const memory_t& mem() const noexcept {
            return mem_;
        }

        vio_t& io() noexcept {
            return io_;
        }

        debug_t& debug() noexcept {
            return debug_;
        }
        const debug_t& debug() const noexcept {
            return debug_;
        }

        std::uint64_t pc() const noexcept {
            return regs_.pc;
        }

    private:
        /// 重新采样全部中断源：定时器、外部中断与软件中断。
        ///
        /// 定时器判定按步数摊薄：倒计时没到就不碰宿主时钟，比较位保持上次结果。
        /// 时间不会倒退，所以「上一次没到点」的结论在两次采样之间始终成立，
        /// 唯一的代价是到点最多晚 timer_period 步被发现。取 128 步：一亿步每秒
        /// 时约 1.3µs，对毫秒级的软件定时器不可见。CSR 的 time 读的是真值，
        /// 靠测抖动收熵的代码不受影响
        CVM_FORCE_INLINE void sample_irqs(regs_t& r) noexcept {
            if constexpr (privileged) {
                if constexpr (debug_t::has_interrupt)
                    ++debug_.interrupt.value.samples;
                // 软件刚改过比较值就立刻重算，其余时候按步数摊薄
                if (--timer_countdown_ == 0 || r.csr.timer_dirty()) {
                    timer_countdown_ = timer_period;
                    r.csr.clear_timer_dirty();
                    detail::deliver::refresh_timer(r, io_);
                    if constexpr (requires { io_.poll_devices(); })
                        io_.poll_devices();
                }
                sample_lines(r);
            }
        }

        /// 设备线走总线位图：设备状态一变就自己置位，这里每步只把整张位图
        /// 与快照比一次——判定成本与设备数量无关。线翻转时才把位图送进控制器；
        /// 软件改使能、优先级或阈值也能改变仲裁结果，那些改动会置控制器的脏标记，
        /// 所以两个输出每步照读，读的是缓存
        CVM_FORCE_INLINE void sample_lines(regs_t& r) noexcept {
            if constexpr (windowed) {
                const bool moved = io_.irq_lines_changed();
                if constexpr (debug_t::has_interrupt) {
                    if (moved)
                        ++debug_.interrupt.value.line_changes;
                }
                if constexpr (detail::has_plic<vio_t>) {
                    if (moved)
                        io_.plic_set_lines(io_.irq_lines_low32());
                } else if (moved) {
                    // 没有控制器时位图直连机器外部中断位
                    r.csr.set_pending(detail::reg::irq_bits::meip, io_.irq_lines_any());
                }
            }
            if constexpr (detail::has_plic<vio_t>) {
                const unsigned mask = io_.plic_irq_mask();
                r.csr.set_pending(detail::reg::irq_bits::meip, (mask & 1u) != 0);
                if constexpr (detail::deliver::csr_t<regs_t>::has_s)
                    r.csr.set_pending(detail::reg::irq_bits::seip, (mask & 2u) != 0);
            }
            if constexpr (detail::has_msip<vio_t>)
                r.csr.set_pending(detail::reg::irq_bits::msip, io_.msip());
        }

        /// WFI 结束：清等待、指令退休、把这一刻的中断交付掉。
        /// pc 先落到下一条，中断现场里的恢复点才是 WFI 之后
        void finish_wait(regs_t& r) noexcept {
            r.csr.clear_wait();
            r.pc += 4;
            detail::reg::tick_instret(r);
            detail::deliver::take_interrupt(r, mem_);
        }

        void init() noexcept {
            regs_ = cpu_t{};
            timer_countdown_ = 1;
            // 平台时基挂在总线上，不随处理器复位重取纪元：它是设备，不是 hart 状态
            if constexpr (detail::reg::has_counters<regs_t>::value)
                regs_.ctr.epoch = std::chrono::steady_clock::now();
            // 保护条目是机器级状态，跟寄存器一起复位；内存内容不受影响
            if constexpr (detail::memory::has_pmp<memory_t>)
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
                                return static_cast<memory_t*>(s)->read(pa, dst, len);
                            },
                            [](void* s, std::uint64_t pa, const void* src, std::uint64_t len) {
                                return static_cast<memory_t*>(s)->write_dma(pa, src, len);
                            });
                    }
                });
            }
            if constexpr (debug_t::has_translate || debug_t::has_memory || debug_t::has_context_diag)
                mem_.set_debug(&debug_);
            if constexpr (privileged)
                detail::deliver::sync(regs_, mem_);
        }

        cpu_t  regs_{};
        memory_t mem_;
        vio_t  io_{};
        CVM_NO_UNIQUE_ADDRESS debug_t debug_{};
        ::cvm2::platform::timer_precision_scope timer_precision_{};

        /// 定时器判定的步数倒计时；复位时置 1，让第一拍就采一次
        static constexpr unsigned timer_period = 128;
        unsigned                  timer_countdown_ = 1;
    };

    /// RV32I 的最小可用配置
    using vm32 = vm<cvm2::isa::rv32i>;

} // namespace cvm2
