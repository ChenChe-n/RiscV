// 回归测试：JIT 控制流快路径的中断节流计数器绝不能下溢/回绕。
// 旧实现分支路径执行 `--timer_countdown_ <= 0` 后又调用内部自带
// `--timer_countdown_ == 0` 的 sample_irqs，导致跨过 1 时少自减一次检查，
// 无符号计数器下溢回绕到极大值，随后几十亿步内不再调用 refresh_timer，
// 定时器在 Linux 启动自旋等待 jiffies 时永久停摆。
#include <cstdint>

#include "cvm2/cvm2.hpp"
#if defined(__x86_64__) || defined(_M_X64)
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#endif
#include "framework/framework.hpp"

namespace {
#if defined(__x86_64__) || defined(_M_X64)
    namespace isa = cvm2::isa;
    using test_jit_vm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
        isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_u,
        isa::vio_mtime, isa::vio_mtimecmp>;

    constexpr std::uint64_t mem_size = 1ull << 20;
    constexpr std::uint64_t code = 0x1000;
    constexpr std::uint64_t trap_vec = 0x3000;
    constexpr std::uint16_t csr_mtvec = 0x305;
    constexpr std::uint16_t csr_mie = 0x304;
    constexpr std::uint16_t csr_mstatus = 0x300;
    constexpr std::uint16_t csr_mcause = 0x342;
#endif
}

CVMT_CASE(jit_branch_throttle_keeps_periodic_timer_refreshing) {
#if defined(__x86_64__) || defined(_M_X64)
    using cvm2test::check;
    // 多种预跑相位确保覆盖计数器不同模周期起点
    for (int pre_branches : {140, 300, 600}) {
        test_jit_vm m{mem_size};
        m.regs().csr.write(csr_mtvec, trap_vec);
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 7);      // MTIE
        m.regs().csr.write(csr_mstatus, std::uint64_t{1} << 3);  // MIE
        cvm2::detail::deliver::sync(m.regs(), m.mem());

        // 比较值先设为永不触发（纯 MMIO 写，不置 csr.timer_dirty）
        check(!m.mem().template store<std::uint64_t>(cvm2::mtimecmp::base_addr,
                                                     ~std::uint64_t{0}),
              "write far-future mtimecmp via MMIO");

        // 放一条普通 ALU 指令执行一次普通解释器采样，消耗初始 timer_dirty
        const std::uint32_t addi_w = 0x00100513u;  // addi x10, x0, 1
        m.mem().write(code, &addi_w, sizeof(addi_w));
        m.regs().pc = code;
        check(!m.step(), "initial ALU step");
        check(!m.regs().csr.timer_dirty(), "timer_dirty consumed by initial step");

        // 自旋分支 beq x0, x0, 0：每次都走 jit_exec_control_fast 分支节流路径
        const std::uint32_t beq_self = 0x00000063u;
        m.mem().write(code, &beq_self, sizeof(beq_self));
        m.regs().pc = code;
        for (int i = 0; i < pre_branches; ++i) {
            check(!m.step(), "pre-loop branch step");
        }
        check(m.pc() == code, "self branch loops at code");
        check(!m.regs().csr.timer_dirty(), "MMIO/branch loop left timer_dirty clear");
        check(m.regs().csr.pending() == 0, "no interrupt pending before arming timer");

        // 经 MMIO 把比较值设为早已到点（绕过 CSR timer_dirty）
        check(!m.mem().template store<std::uint64_t>(cvm2::mtimecmp::base_addr,
                                                     std::uint64_t{0}),
              "arm past-due mtimecmp via MMIO");

        // 修复后的计数器在 [1, 128] 区间内，最多 128 步完成 refresh_timer 置位 MTIP，
        // 下一分支步 pending()!=0 调 take_interrupt 交付到 trap_vec。
        bool delivered = false;
        for (int i = 0; i < 134; ++i) {
            check(!m.step(), "branch step after arming timer must not host-trap");
            if (m.pc() == trap_vec) {
                delivered = true;
                break;
            }
        }
        std::uint64_t cause = 0;
        m.regs().csr.read(csr_mcause, cause);
        check(delivered, "timer interrupt still delivered after many throttled branches");
        check(cause == ((std::uint64_t{1} << 63) | 7u), "mcause is machine timer interrupt 7");
    }
#else
    return 77;
#endif
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
