#pragma once

#include <cstdint>

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/reg/zicntr.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm {

    /// 一台虚拟机：寄存器堆 + 内存 + IO
    /// 只提供单步；批量执行交给调用方的循环，便于设断点与限额
    template <class... Ext>
    class vm {
    public:
        using cpu_t  = vcpu<Ext...>;
        using regs_t = typename cpu_t::regs_t;

        explicit vm(std::uint64_t mem_size)
            : mem_(mem_size) {}

        /// 复位 CPU（pc 与通用寄存器清零），内存内容保持
        void reset() noexcept {
            cpu_ = cpu_t{};
        }

        /// 一次 step 就是一个模拟周期：周期先走时钟，再取指 → 查表 → 分派。
        /// CYCLE 与时钟同走（异常穿透也不停），INSTRET 只有指令退休才走；
        /// 未启用 Zicntr 时两处都是编译期空操作
        void step() {
            detail::reg::tick_cycle(regs());
            cpu::inst::execute(cpu_t::inst_map, regs(), mem_, io_,
                               cpu::inst::fetch<cpu_t::compressed>(mem_, pc()));
            detail::reg::tick_instret(regs());
        }

        cpu_t& cpu() noexcept {
            return cpu_;
        }
        const cpu_t& cpu() const noexcept {
            return cpu_;
        }

        /// 寄存器组视图；指令层只认识这一层
        regs_t& regs() noexcept {
            return cpu_;
        }
        const regs_t& regs() const noexcept {
            return cpu_;
        }

        vram& mem() noexcept {
            return mem_;
        }
        vio& io() noexcept {
            return io_;
        }

        std::uint64_t pc() const noexcept {
            return regs().pc;
        }

    private:
        cpu_t cpu_{};
        vram  mem_;
        vio   io_;
    };

    /// RV32I 的最小可用配置
    using vm32 = vm<detail::isa::rv32i>;

} // namespace cvm
