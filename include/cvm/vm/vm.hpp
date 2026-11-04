#pragma once

/// 一台虚拟机：Harts 个 hart 的寄存器组 + 一份共享内存 + 一份共享 IO。
/// 只提供单步；批量执行交给调用方的循环，便于设断点与限额。
///
/// 线程模型：每个 hart 的状态都在各自的 regs_t 里，共享的只有 vram 与 vio。
/// 宿主给每个 hart 起一个线程反复调 step(h) 即为真并行；harts 之间的可见性由
/// vram 的原子访存 + A 的独占区负责，库内不持有任何线程。
/// Harts == 1 时停靠检查编译期消失，与单核版本同字节码。
///
/// step(h) 是唯一线程安全的入口。绕开它直接调 cpu::inst::execute（rvtests 为了
/// 自己控制计数就是这么做的）只能在单线程下用——那样 A 的独占区不会被停靠，
/// 真并行时会话不会报错但会失去原子性。

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

#include "cvm/cpu/cpu.hpp"
#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/reg/a.hpp"
#include "cvm/cpu/reg/zicntr.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm {

    template <std::size_t Harts, class... Ext>
    class basic_vm {
        static_assert(Harts >= 1, "basic_vm: 至少需要一个 hart");
        static_assert(Harts <= exclusive_region::max_harts,
                      "basic_vm: hart 数超过独占区与保留表的容量");

    public:
        using cpu_t  = vcpu<Ext...>;
        using regs_t = typename cpu_t::regs_t;

        /// 这台机器的 hart 数
        static constexpr std::size_t n_harts = Harts;

        explicit basic_vm(std::uint64_t mem_size)
            : mem_(mem_size) {
            const auto epoch = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < Harts; ++i)
                init_hart(i, epoch);
            // 多 hart 默认按真并行配好握手；串行轮转的宿主须调 set_concurrent(false)
            io_.excl().configure(static_cast<unsigned>(Harts), Harts > 1);
        }

        /// 复位全部 hart（pc 与通用寄存器清零），内存内容保持。
        /// 保留状态与计数器属于 hart，一并清零；共享监视表与独占区也清掉——
        /// 陷入前留下的活跃位否则会让后续每条 store 都走慢路径。
        /// 不得与运行中的 hart 并发调用
        void reset() noexcept {
            const auto epoch = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < Harts; ++i)
                init_hart(i, epoch);
            io_.resv().clear();
            io_.excl().clear();
        }

        /// 声明这些 hart 会不会被宿主线程真正并行地 step。
        /// 串行轮转（同一线程里按顺序 step 各个 hart）必须关掉，否则进独占区会互等
        void set_concurrent(bool on) noexcept {
            io_.excl().configure(static_cast<unsigned>(Harts), on);
        }

        /// 某个 hart 停止 step 后必须调用，否则别人的 LR/SC 会一直等它停靠。
        /// 调用点须保证该 hart 已不在 step() 里；重新开始时调 wake_hart
        void halt_hart(std::size_t h) noexcept {
            io_.excl().retire(static_cast<unsigned>(h));
        }
        void wake_hart(std::size_t h) noexcept {
            io_.excl().revive(static_cast<unsigned>(h));
        }

        /// 一次 step 就是一个模拟周期：周期先走时钟，再取指 → 查表 → 分派。
        /// CYCLE 与时钟同走（异常穿透也不停），INSTRET 只有指令退休才走；
        /// 未启用 Zicntr 时两处都是编译期空操作。
        /// 多 hart 时先在指令边界停靠（独占区），单 hart 时这段整个消失
        void step(std::size_t h = 0) {
            if constexpr (Harts > 1) {
                if (!io_.excl().free()) [[unlikely]]
                    io_.excl().gate(static_cast<unsigned>(h));
            }
            regs_t& r = harts_[h];
            detail::reg::tick_cycle(r);
            cpu::inst::execute(cpu_t::inst_map, r, mem_, io_,
                               cpu::inst::fetch<cpu_t::compressed>(mem_, r.pc));
            detail::reg::tick_instret(r);
        }

        cpu_t& cpu() noexcept {
            return harts_[0];
        }
        cpu_t& cpu(std::size_t h) noexcept {
            return harts_[h];
        }
        const cpu_t& cpu(std::size_t h) const noexcept {
            return harts_[h];
        }

        /// 寄存器组视图；指令层只认识这一层
        regs_t& regs() noexcept {
            return harts_[0];
        }
        regs_t& regs(std::size_t h) noexcept {
            return harts_[h];
        }
        const regs_t& regs(std::size_t h) const noexcept {
            return harts_[h];
        }

        vram& mem() noexcept {
            return mem_;
        }
        vio& io() noexcept {
            return io_;
        }

        std::uint64_t pc() const noexcept {
            return harts_[0].pc;
        }
        std::uint64_t pc(std::size_t h) const noexcept {
            return harts_[h].pc;
        }

    private:
        /// 每个 hart 的私有状态：保留槽按 hart 编号分配，TIME 纪元统一到同一时刻
        void init_hart(std::size_t i, std::chrono::steady_clock::time_point epoch) noexcept {
            harts_[i] = cpu_t{};
            if constexpr (detail::reg::has_a<regs_t>::value)
                harts_[i].resv.slot = static_cast<std::uint8_t>(i);
            if constexpr (detail::reg::has_counters<regs_t>::value)
                harts_[i].ctr.epoch = epoch;
        }

        std::array<cpu_t, Harts> harts_{};
        vram                     mem_;
        vio                      io_;
    };

    /// 单 hart 虚拟机的默认写法
    template <class... Ext>
    using vm = basic_vm<1, Ext...>;

    /// RV32I 的最小可用配置
    using vm32 = basic_vm<1, detail::isa::rv32i>;

} // namespace cvm
