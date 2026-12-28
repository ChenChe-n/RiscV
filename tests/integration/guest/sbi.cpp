// SBI 固件验收：M 模式固件布好 PMP/委派/Sstc 门，经环境调用服务监督级
// 负载；异步串口一路走 PLIC 中断——宿主在负载 WFI 时注入字符，靠
// 唤醒、SEI 认领、回显收尾。这是给 Linux 启动铺路的固件骨架的
// 第一层验收：SBI 服务面 + 中断驱动的控制台收发。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include -I tests tests/integration/guest/sbi.cpp

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"

#include "framework/framework.hpp"
#include "support/guest.hpp"

namespace {

    namespace isa = cvm2::isa;
    using cvm2test::check;

    // RAM 要盖住 DTB 约定地址 0x8010_0000：固件无条件探测那里的魔数，
    // 没树时读到零、校验自然落空——本测试走的就是无树路径
    constexpr std::uint64_t kMemSize = 0x8100'0000ull;

    /// SBI 跑在机器模式、负载在监督级：设备全家桶——控制台、控制器、
    /// CLINT 三件套都在清单里，SBI 的服务面就是围绕它们搭的
    using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::zifencei, isa::mode_s, isa::mode_u,
                         isa::vio_uart, isa::vio_plic, isa::vio_msip,
                         isa::vio_mtime, isa::vio_mtimecmp>;
    static_assert(vm_t::windowed);

    /// 负载停在 WFI 上时，宿主的事件要靠「注入唤醒 + 一步退休」递进去：
    /// wake 只置一次性标志，下一次 step 让 WFI 退休并把此刻的中断交付掉
    template <class VM>
    cvm2::debug::report pump(VM& m, std::uint64_t stop, std::uint64_t budget) {
        if (m.waiting()) {
            m.wake();
            m.step();
        }
        return cvm2::debug::run_until(m, stop, budget);
    }

} // namespace

CVMT_CASE(sbi_async_serial) {
    cvm2test::require_tool("riscv64-unknown-elf-gcc");
    const std::string out = std::string(CVM_TEST_OUTPUT_DIR) + "/guest/sbi";

    guest::target t{"rv64imac_zicsr_zifencei", "lp64", "tests/guest/sbi/start.S",
                    "tests/guest/sbi/sbi.ld", "sbi.elf"};
    t.extra = "tests/guest/sbi/sbi.c tests/guest/sbi/payload.c";  // 追加源文件
    guest::build(t, out);

    vm_t m{kMemSize};
    auto r = cvm2::load::load_vm(cvm2::raw_vm(m), out + "/sbi.elf");
    if (r.err.state != cvm2::load::load_fault::kind::none)
        throw std::runtime_error("装载失败：sbi.elf");

    auto& uart = m.io().get<isa::vio_uart>();
    const std::string& tx = uart.output();

    // 阶段一：SBI 布完机器，负载经 SBI 打横幅、探版本、走 IPI 链路
    //（msip → 机器级转发 → SSIP），然后停在 WFI 上等中断
    auto rep = cvm2::debug::run_until(m, r.img.stop, 100'000);
    check(rep.how == cvm2::debug::stop::wait, "负载应停在 WFI 上等中断");
    check(tx.find("sbi-payload ready") != std::string::npos,
          "横幅应经 SBI 的环境调用到达宿主");
    check(tx.find("v2") != std::string::npos, "BASE 探测应报规格版本 2");
    check(tx.find('I') != std::string::npos, "IPI 链路应打 'I'");

    // 阶段二：定时器。SBI set_timer 走平台时基，2 ms 后 STI 打 'T'；
    // 宿主按真实时间等它，每次唤醒一拍让 WFI 退休
    for (int i = 0; i < 100 && tx.find('T') == std::string::npos; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        rep = pump(m, r.img.stop, 100'000);
        if (rep.how == cvm2::debug::stop::reached)
            break;
    }
    check(tx.find('T') != std::string::npos, "SBI set_timer 到点应打 'T'");

    // 阶段三：异步注入。注入时负载在 WFI，字符靠 PLIC 的 SEI 唤醒认领
    for (const char c : {'a', 'b'}) {
        uart.put_input(c);
        rep = pump(m, r.img.stop, 100'000);
        check(rep.how == cvm2::debug::stop::wait, "回显后应回 WFI");
        check(tx.find(c) != std::string::npos, "注入的字符应被中断驱动的回显送出");
    }

    // 收尾：'q' → 回显 → 置 gp → test_end，宿主停表读 gp
    uart.put_input('q');
    rep = pump(m, r.img.stop, 400'000);
    check(rep.how == cvm2::debug::stop::reached, "收到 q 后负载应走到 test_end");
    check(m.regs().x.ld(3) == 1, "gp 应为 1");
    check(tx.find('q') != std::string::npos, "最后的字符也要回显");
    check(tx.find('q') > tx.find('b'), "回显次序应与注入一致");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
