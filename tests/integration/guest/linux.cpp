// Linux 适配器验收：设备树从机器清单导出，SBI 按启动约定放进 a1，
// 负载按内核的方式解析 FDT 发现设备，并用「发现的地址」做 earlycon。
// 这一整条通了，内核的第一条打印就只是换一个更大的负载。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include -I tests tests/integration/guest/linux.cpp

#include <bit>
#include <cstdio>
#include <cstring>
#include <string>

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "cvm2/machine/dtb.hpp"

#include "framework/framework.hpp"
#include "support/guest.hpp"

namespace {

    namespace isa = cvm2::isa;
    using cvm2test::check;

    /// Linux 配置要 16 MiB 的 DRAM：内核、DTB 与堆都在 0x8000_0000 以上
    constexpr std::uint64_t kMemSize  = 0x8100'0000ull;
    constexpr std::uint64_t kDtbAddr = 0x8010'0000ull;

    using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::c, isa::zicsr, isa::zicntr,
                         isa::zifencei, isa::sv39, isa::mode_s, isa::mode_u,
                         isa::vio_uart, isa::vio_plic, isa::vio_msip,
                         isa::vio_mtime, isa::vio_mtimecmp>;

    /// 结构块遍历（宿主侧）：核对 token 平衡、节点名与关键属性
    struct walker {
        const std::byte *b;
        std::uint32_t    struct_off, strings_off, total_size;

        static std::uint32_t be(const std::byte *p) {
            return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                   (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
        }
        std::string str_at(std::uint32_t off) const {
            const std::uint32_t base = strings_off + off;
            if (base >= total_size)
                return "<oob>";
            const char *s = reinterpret_cast<const char *>(b + base);
            return std::string(s, strnlen(s, total_size - base));
        }
        void run() {
            const std::byte *p   = b + struct_off;
            bool             in_uart = false;
            for (;;) {
                const std::uint32_t tok = be(p);
                p += 4;
                if (tok == 1) {
                    std::string name;
                    while (std::to_integer<unsigned char>(*p) != 0) {
                        name.push_back(static_cast<char>(std::to_integer<unsigned char>(*p)));
                        ++p;
                    }
                    ++p;
                    while (reinterpret_cast<std::uintptr_t>(p) % 4)
                        ++p;
                    if (name == "uart@10010000" || name == "cpus" || name == "soc")
                        seen_nodes.push_back(name);
                    in_uart = name == "uart@10010000";
                } else if (tok == 2) {
                    in_uart = false;
                } else if (tok == 3) {
                    const std::uint32_t len = be(p);
                    p += 4;
                    const std::string pname = str_at(be(p));
                    p += 4;
                    if (in_uart && pname == "reg" && len == 16) {
                        uart_reg_hi = be(p);
                        uart_reg_lo = be(p + 4);
                    }
                    if (pname == "timebase-frequency" && len == 4)
                        timebase = be(p);
                    p += len;
                    while (reinterpret_cast<std::uintptr_t>(p) % 4)
                        ++p;
                    props.push_back(pname);
                } else if (tok == 9) {
                    return;
                } else if (tok != 4) {
                    bad = true;
                    return;
                }
            }
        }

        std::vector<std::string> seen_nodes;
        std::vector<std::string> props;
        std::string              isa_str;
        std::uint32_t            uart_reg_hi = 1, uart_reg_lo = 0;
        std::uint32_t            timebase = 0;
        bool                     bad = false;
    };

} // namespace

CVMT_CASE(linux_adapter) {
    cvm2test::require_tool("riscv64-unknown-elf-gcc");
    const std::string out = std::string(CVM_TEST_OUTPUT_DIR) + "/guest/sbi";

    guest::target t{"rv64imac_zicsr_zifencei", "lp64", "tests/guest/sbi/start.S",
                    "tests/guest/sbi/sbi.ld", "sbi.elf"};
    t.extra = "tests/guest/sbi/sbi.c tests/guest/sbi/payload.c";
    guest::build(t, out);

    vm_t m{kMemSize};
    auto r = cvm2::load::load_vm(cvm2::raw_vm(m), out + "/sbi.elf");
    if (r.err.state != cvm2::load::load_fault::kind::none)
        throw std::runtime_error("装载失败：sbi.elf");

    // ---- 生成器：从这台机器的清单与布局导出 DTB ----------------------------
    const auto blob = cvm2::dt::generate(cvm2::raw_vm(m));
    check(blob.size() > 128 && blob.size() % 4 == 0, "DTB 尺寸应 4 字节对齐");
    check(blob[0] == std::byte{0xD0} && blob[1] == std::byte{0x0D} &&
              blob[2] == std::byte{0xFE} && blob[3] == std::byte{0xED},
          "魔数应为大端 d0 0d fe ed");

    // 宿主侧结构核对：token 平衡、节点齐全、属性值正确
    auto be_at = [&blob](std::size_t off) {
        std::uint32_t v = 0;
        std::memcpy(&v, blob.data() + off, 4);
        return std::byteswap(v);
    };
    walker w;
    w.b           = blob.data();
    w.struct_off  = be_at(8);
    w.strings_off = be_at(12);
    w.total_size  = be_at(4);
    w.run();
    check(!w.bad, "结构块应碰到 FDT_END 才结束");
    check(w.uart_reg_hi == 0 && w.uart_reg_lo == cvm2::uart::base_addr,
          "串口 reg 应来自设备自报的窗口基址");
    check(w.timebase == cvm2::timebase_freq_hz, "时间基准应来自平台常量");
    for (const char *n : {"uart@10010000", "cpus", "soc"})
        check(std::find(w.seen_nodes.begin(), w.seen_nodes.end(), n) !=
                  w.seen_nodes.end(),
              std::string("节点应存在：").append(n).c_str());
    for (const char *p : {"compatible", "riscv,isa", "riscv,svade", "stdout-path",
                          "interrupts-extended", "phandle"})
        check(std::find(w.props.begin(), w.props.end(), p) != w.props.end(),
              std::string("属性应存在：").append(p).c_str());
    // 这台配置没有 f/d：isa 串就该如实缺字母，多写一个都是撒谎
    check(std::search(blob.begin(), blob.end(),
                      reinterpret_cast<const std::byte *>("rv64imacsu"),
                      reinterpret_cast<const std::byte *>("rv64imacsu") + 10) !=
              blob.end(),
          "isa 串应如实列出实现的字母");
    check(std::search(blob.begin(), blob.end(),
                      reinterpret_cast<const std::byte *>("rv64imafdcsu"),
                      reinterpret_cast<const std::byte *>("rv64imafdcsu") + 12) ==
              blob.end(),
          "没实现的扩展不该出现在 isa 串里");

    // ---- 端到端：DTB 放进约定地址，SBI 递给负载，负载按内核的方式发现设备 -
    m.mem().write(kDtbAddr, blob.data(), blob.size());

    auto& uart = m.io().get<isa::vio_uart>();
    const std::string& tx = uart.output();

    auto rep = cvm2::debug::run_until(m, r.img.stop, 200'000);
    check(rep.how == cvm2::debug::stop::reached, "适配路径应走到 test_end");
    check(m.regs().x.ld(3) == 1, "gp 应为 1");
    check(tx.find("uart=0000000010010000") != std::string::npos,
          "负载应从树里发现串口基址");
    check(tx.find("tb=1000000") != std::string::npos, "时间基准应从树里发现");
    check(tx.find('L') != std::string::npos,
          "earlycon 应在发现的基址上打出 'L'");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
