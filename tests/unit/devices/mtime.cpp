// 平台时基设备验收：两个标签的编译期裁切与窗口布局、MMIO 时基走真实时间、
// CSR time 的映射与旧路径、比较值客户机可写且与宿主同源、定时器交付。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/mtime.cpp

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <thread>
#include <type_traits>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;
    namespace enc = cvm2::detail::decode;


    constexpr std::uint64_t mem_size = 1ull << 20;
    constexpr std::uint64_t code     = 0x1000;
    constexpr std::uint64_t trap_vec = 0x3000;

    constexpr std::uint16_t csr_mstatus = 0x300;
    constexpr std::uint16_t csr_mie     = 0x304;
    constexpr std::uint16_t csr_mtvec   = 0x305;
    constexpr std::uint16_t csr_mcause  = 0x342;
    constexpr std::uint16_t csr_time    = 0xC01;
    constexpr std::uint16_t csr_timeh   = 0xC81;

    using plain_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr>;
    using time_t  = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::vio_mtime>;
    using cmp_t   = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::vio_mtimecmp>;
    /// 清单顺序故意与地址顺序相反：布局表仍该按基址排
    using both_t   = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr,
                             isa::vio_mtime, isa::vio_mtimecmp>;
    using both32_t = cvm2::test_vm<isa::rv32i, isa::zicsr, isa::zicntr,
                             isa::vio_mtime, isa::vio_mtimecmp>;
    /// 定时器中断要有可交付的特权级
    using priv_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_u,
                           isa::vio_mtime, isa::vio_mtimecmp>;
    using sstc_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr,
                           isa::mode_s, isa::mode_u, isa::sv39,
                           isa::vio_mtime, isa::vio_mtimecmp>;
    using interp_sstc_t = cvm2::vm<isa::rv64i, isa::zicsr, isa::zicntr,
                             isa::mode_s, isa::mode_u, isa::sv39,
                             isa::vio_mtime, isa::vio_mtimecmp>;
    using interp_priv_t = cvm2::vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_u,
                             isa::vio_mtime, isa::vio_mtimecmp>;
    using priv_cmp_t = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::mode_u,
                               isa::vio_mtimecmp>;

    template <class M>
    concept has_layout = requires { M::window_layout(); };

    static_assert(!cvm2::detail::has_mtime<plain_t::vio_t>);
    static_assert(!cvm2::detail::has_mtime<cmp_t::vio_t>);
    static_assert(cvm2::detail::has_mtime<time_t::vio_t>);
    static_assert(cvm2::detail::has_mtime<both_t::vio_t>);
    static_assert(!plain_t::windowed);
    static_assert(time_t::windowed && cmp_t::windowed && both_t::windowed);
    static_assert(!has_layout<plain_t::memory_t>);
    static_assert(time_t::memory_t::window_layout().size() == 1);
    static_assert(both_t::memory_t::window_layout().size() == 2);
    static_assert(both_t::memory_t::window_layout()[0].base == cvm2::mtimecmp::base_addr);
    static_assert(both_t::memory_t::window_layout()[1].base == cvm2::mtime::base_addr);
    static_assert(cvm2::mtime::freq_hz == 1'000'000);

    template <class VM>
    void put(VM& m, std::uint64_t addr, std::initializer_list<std::uint32_t> insts) {
        std::uint64_t a = addr;
        for (const std::uint32_t i : insts) {
            m.mem().write(a, &i, sizeof(i));
            a += 4;
        }
    }

    std::uint32_t csrrs(std::uint8_t rd, std::uint16_t csr) {
        return enc::I::encode(0x73, rd, 2, 0, csr);
    }
    std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x13, rd, 0, rs1, imm);
    }

    /// 用真实指令读一次 CSR，返回 rd 里的值
    template <class VM>
    std::uint64_t read_csr(VM& m, std::uint16_t csr, std::uint8_t rd) {
        put(m, code, {csrrs(rd, csr)});
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        const cvm2::trap_ptr t = m.step();
        check(!t, "读时间 CSR 不该失败");
        return static_cast<std::uint64_t>(m.regs().x.ld(rd));
    }

    template <class T, class VM>
    T mmio_read(VM& m, std::uint64_t pa) {
        cvm2::load_result<T> r = m.mem().template load<T>(pa);
        check(!r.err, "MMIO 读不该失败");
        return r.value;
    }

    template <class T, class VM>
    cvm2::trap_ptr mmio_store(VM& m, std::uint64_t pa, T v) {
        return m.mem().template store<T>(pa, v);
    }

    template <class VM>
    void enable_mtip(VM& m) {
        m.regs().csr.write(csr_mtvec, trap_vec);
        m.regs().csr.write(csr_mie, std::uint64_t{1} << 7);
        m.regs().csr.write(csr_mstatus, std::uint64_t{1} << 3);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
    }

    template <class VM>
    std::uint64_t mcause_of(VM& m) {
        std::uint64_t v = 0;
        m.regs().csr.read(csr_mcause, v);
        return v;
    }

    // ---------------------------------------------------------------- 真实时间

CVMT_CASE(real_time) {
        std::printf("-- 时基走真实时间 --\n");
        both_t m{mem_size};

        const auto t0 = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
        const auto h0 = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        const auto h1 = std::chrono::steady_clock::now();
        const auto t1 = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);

        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(h1 - h0).count();
        // 标称 1 MHz，一微秒一格。睡过的这段真实时间必须原样反映在时基上
        const auto expected = static_cast<std::uint64_t>(ns) / 1000;
        check(t1 > t0, "时基应随真实时间推进，而不是指令计数或常数");
        check(t1 - t0 >= expected, "时基推进不应慢于真实时间");
        check(t1 - t0 <= expected * 4 + 1'000'000, "时基推进不应凭空多出一大截");

        const auto bus = m.io().mtime();
        const auto reg = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
        check(bus >= t1 && bus - t1 < 1'000'000, "总线读值与窗口读值应同源");
        check(reg >= bus && reg - bus < 1'000'000, "连续两次窗口读应单调不减");

        // 基值只作整体平移，读值仍按真实速率走
        auto& dev = m.io().get<isa::vio_mtime>();
        check(dev.base() == 0, "基值默认零");
        dev.set_base(1'000'000);
        const auto shifted = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
        check(shifted >= reg + 1'000'000, "注入基值应整体平移时基");
    }

    // ---------------------------------------------------------------- CSR 时基

CVMT_CASE(csr_source) {
        std::printf("-- CSR time 的时基来源 --\n");
        {
            plain_t m{mem_size};
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 0x1234'5678ull;
            check(read_csr(m, csr_time, 5) == 0x1234'5678ull,
                  "未挂 mtime 时 time 应读计数器组那份时基");
        }
        {
            cmp_t m{mem_size};
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 777;
            check(read_csr(m, csr_time, 5) == 777,
                  "只挂 mtimecmp 不该改变 time 的来源");
        }
        {
            both_t m{mem_size};
            // 冻结计数器组也不该影响 time：这份状态此刻不是时基
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 0xDEAD'BEEFull;
            const auto before = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
            const auto csr    = read_csr(m, csr_time, 5);
            const auto after  = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
            check(csr != 0xDEAD'BEEFull, "挂了 mtime 时 time 不应再读计数器组");
            check(csr >= before && csr <= after + 1'000'000,
                  "time 应与 MMIO 的 mtime 是同一个量");
        }
        {
            both32_t m{mem_size};
            const auto lo   = read_csr(m, csr_time, 5);
            const auto hi   = read_csr(m, csr_timeh, 6);
            const auto full = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
            const auto low_ref = full & 0xFFFF'FFFFull;
            check(hi == (full >> 32), "RV32 的 timeh 应读到时基高半部");
            check((lo >= low_ref ? lo - low_ref : low_ref - lo) < 1'000'000 ||
                      lo < 1'000'000,
                  "RV32 的 time 应读到时基低半部");
        }
    }

    // ---------------------------------------------------------------- 比较值

CVMT_CASE(compare_register) {
        std::printf("-- mtimecmp 客户机可写 --\n");
        both_t m{mem_size};
        constexpr std::uint64_t base = cvm2::mtimecmp::base_addr;
        check(m.io().mtimecmp == ~std::uint64_t{0}, "比较值初值应等于永不触发");

        check(!mmio_store<std::uint64_t>(m, base, 0x1122'3344'5566'7788ull),
              "客户机应能写整字比较值");
        check(m.io().mtimecmp == 0x1122'3344'5566'7788ull, "客户机写与宿主字段同源");
        check(mmio_read<std::uint64_t>(m, base) == 0x1122'3344'5566'7788ull,
              "MMIO 应读回刚写的值");
        check(m.io().get<isa::vio_mtimecmp>().read() == 0x1122'3344'5566'7788ull,
              "设备视图与总线字段同源");

        m.io().mtimecmp = 0xAABB'CCDD'EEFF'0011ull;
        check(mmio_read<std::uint64_t>(m, base) == 0xAABB'CCDD'EEFF'0011ull,
              "宿主写字段应经窗口对客户机可见");

        check(!mmio_store<std::uint32_t>(m, base, 0x1234'5678u), "应能写低半部");
        check((m.io().mtimecmp & 0xFFFF'FFFFull) == 0x1234'5678u, "低半部应为新值");
        check((m.io().mtimecmp >> 32) == 0xAABB'CCDDu, "写低半部不该清掉高半部");
        check(!mmio_store<std::uint32_t>(m, base + 4, 0xDEAD'BEEFu), "应能写高半部");
        check(m.io().mtimecmp == 0xDEAD'BEEF'1234'5678ull, "高低两个半部应合成同一个值");

        check(!!mmio_store<std::uint32_t>(m, base + 2, 1u),
              "窗口内未对齐的宽访问应报失败，不能拆进 RAM");
        // ACLINT MTIMER：MTIME 可写，写入即校准，读值从此继续前进
        check(mmio_store<std::uint64_t>(m, cvm2::mtime::base_addr, 0x1234'5678'9ABC'DEF0ull) ==
                  nullptr,
              "时基寄存器应可写（ACLINT 语义）");
        const auto after = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
        check(after >= 0x1234'5678'9ABC'DEF0ull, "写入后读值应从校准点起算");

        const auto full = mmio_read<std::uint64_t>(m, cvm2::mtime::base_addr);
        const auto lo   = mmio_read<std::uint32_t>(m, cvm2::mtime::base_addr);
        const auto hi   = mmio_read<std::uint32_t>(m, cvm2::mtime::base_addr + 4);
        check(hi == (full >> 32), "时基高半部 MMIO 视图应一致");
        check(lo >= (full & 0xFFFF'FFFFu), "时基低半部 MMIO 视图应单调不减");
    }

    // ---------------------------------------------------------------- 定时器交付

    CVMT_CASE(timer_delivery) {
        std::printf("-- 定时器中断 --\n");
        constexpr std::uint64_t base = cvm2::mtimecmp::base_addr;
        {
            priv_t m{mem_size};
            enable_mtip(m);
            // 时基自设备构造起就是真实时间，比较值归零等于「早已到点」
            check(!mmio_store<std::uint64_t>(m, base, std::uint64_t{0}),
                  "应能经窗口清零比较值");
            put(m, code, {addi(5, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
            check(!m.step(), "定时器中断应由机器自行交付");
            check(mcause_of(m) == (1ull << 63 | 7),
                  "机器定时器中断的原因号应为 7");
            check(m.pc() == trap_vec, "pc 应落在 mtvec");
        }
        {
            priv_t m{mem_size};
            enable_mtip(m);
            check(!mmio_store<std::uint64_t>(m, base, ~std::uint64_t{0}),
                  "应能经窗口写回永不触发");
            put(m, code, {addi(5, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
            check(!m.step() && m.pc() == code + 4, "未到点不该中断");
            check(mcause_of(m) == 0, "未到点不该写陷入原因");
        }
        {
            // 只挂比较值时，时基仍取计数器组那份（旧路径）
            priv_cmp_t m{mem_size};
            m.regs().ctr.time_frozen = true;
            m.regs().ctr.time_base   = 10;
            enable_mtip(m);
            check(!mmio_store<std::uint64_t>(m, base, std::uint64_t{5}),
                  "只挂比较值时也应能写窗口");
            put(m, code, {addi(5, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
            check(!m.step() && m.pc() == trap_vec, "旧时基下比较值到点也应交付中断");
            check(mcause_of(m) == (1ull << 63 | 0x7ull),
                  "旧时基下的中断原因号应为 7");
        }
    }

    CVMT_CASE(timer_dirty_refresh_uses_live_mtime) {
        constexpr auto csr_menvcfg = cvm2::detail::reg::csr_addr::menvcfg;
        constexpr auto csr_stimecmp = cvm2::detail::reg::csr_addr::stimecmp;
        auto verify = [&](auto& m) {
            check(m.regs().csr.write(csr_menvcfg, std::uint64_t{1} << 63),
                  "enable Sstc before programming stimecmp");
            check(m.regs().csr.write(csr_stimecmp, ~std::uint64_t{0}),
                  "set a future initial supervisor compare value");
            put(m, code, {addi(5, 0, 1), addi(6, 0, 1)});
            m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
            check(!m.step(), "consume initial timer-dirty refresh");
            check(!m.regs().csr.timer_dirty(), "initial compare write is sampled immediately");

            // Leave the compatibility sampled view behind the live clock. A dirty
            // compare write must bypass this cache and use current mtime on the next
            // instruction, regardless of the 128-step outer timer throttle.
            for (unsigned i = 0; i < cvm2::mtime::refresh_every; ++i)
                (void)m.io().mtime_sampled();
            const auto cached = m.io().mtime_sampled();
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            const auto now = m.io().mtime();
            check(now > cached, "compatibility sample is stale after the host delay");
            check(m.regs().csr.write(csr_stimecmp, now), "write a compare value already reached");
            check(m.regs().csr.timer_dirty(), "compare write marks timer state dirty");
            check(!m.step(), "next instruction remains executable after compare write");
            check(!m.regs().csr.timer_dirty(), "dirty compare is consumed on the next step");
            check((m.regs().csr.mip() & (std::uint64_t{1} << 5)) != 0,
                  "live timer refresh sets STIP immediately despite stale sampled cache");
        };
        interp_sstc_t interpreter{mem_size};
        verify(interpreter);
        sstc_t test_vm{mem_size};
        verify(test_vm); // interpreter in OFF builds, JIT mixed path in ON builds
    }

    CVMT_CASE(wfi_timer_expiry_is_sampled_each_poll) {
        auto verify = [&](auto& m) {
            enable_mtip(m);
            m.io().mtimecmp = m.io().mtime() + 2'000;
            put(m, code, {0x1050'0073u, addi(5, 0, 1)}); // WFI; then a visible successor
            m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
            check(!m.step() && m.waiting(), "WFI enters waiting before timer expiry");
            unsigned polls = 0;
            while (m.waiting() && polls < 8) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                check(!m.step(), "waiting poll does not host-trap");
                ++polls;
            }
            check(!m.waiting(), "WFI wakes within a small number of timer polls");
            check(m.pc() == trap_vec, "timer wake delivers the machine timer interrupt");
            check(mcause_of(m) == ((std::uint64_t{1} << 63) | 7u),
                  "WFI expiry reports machine timer interrupt cause 7");
        };
        interp_priv_t interpreter{mem_size};
        verify(interpreter);
        priv_t test_vm{mem_size};
        verify(test_vm); // interpreter in OFF builds, JIT WFI fallback in ON builds
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
