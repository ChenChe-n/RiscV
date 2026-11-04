#pragma once

/// 一台虚拟机：一份处理器状态、一份内存、一份设备总线。
/// 只提供单步；批量执行、断点、限额交给宿主的循环。
///
/// 单核单访问者：一台机器只有一份状态，没有并发握手。
/// 内存侧的一切（地址翻译、原子扩展的保留集）都在内存子系统里，
/// 设备侧的将来进总线，指令层把两者都当作透明的访存来源。

#include <chrono>
#include <cstdint>

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/inst.hpp"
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

        explicit vm(std::uint64_t mem_size)
            : mem_(mem_size) {
            init();
        }

        /// 复位：pc 与通用寄存器清零，计数器纪元重取，保留集失效；内存内容保持
        void reset() noexcept {
            init();
            if constexpr (::cvm::detail::isa::has<::cvm::detail::isa::a, Ext...>) {
                mem_.resv().clear();
            }
        }

        /// 一次单步就是一个模拟周期：周期先走，再取指、查表、分派。
        /// 返回空指针表示本条指令已退休；否则是要求宿主处理的原因，
        /// 此时寄存器组与 pc 都停在这条指令执行前的状态。
        /// 周期计数在失败时照走，退休计数只在成功退休后走
        trap_ptr step() {
            // 指令层只认寄存器组，显式取基类引用挡住派生→基类的隐式推导
            regs_t& r = regs_;
            detail::reg::tick_cycle(r);

            cpu::inst::fetch_result f = cpu::inst::fetch<cpu_t::compressed>(mem_, r.pc);
            if (f.err) [[unlikely]]
                return std::move(f.err);

            trap_ptr err = cpu::inst::execute(cpu_t::inst_map, r, mem_, io_, f.inst);
            if (!err)
                detail::reg::tick_instret(r);
            return err;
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
        }

        cpu_t  regs_{};
        vram_t mem_;
        vio_t  io_{};
    };

    /// RV32I 的最小可用配置
    using vm32 = vm<detail::isa::rv32i>;

} // namespace cvm
