// Goldfish RTC 验收：宿主墙上时间读值、分半写与低位锁存高位、闹钟挂起与
// 中断线、MMIO 窗口访问、寄存器总线形态与设备树节点。

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <thread>
#include <vector>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    namespace isa = cvm2::isa;

    using rtc_t = cvm2::goldfish_rtc;
    using plain_t = cvm2::test_vm<isa::rv64i>;
    using vm_t    = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::zicntr, isa::vio_goldfish_rtc>;

    constexpr std::uint64_t kSecond = 1'000'000'000ull;

    /// 1 秒 = 1e9 纳秒；多等 1 秒不改变秒值，只吸收两次读之间的经过时间
    constexpr std::uint64_t kOneSecondNs = kSecond;

    std::uint32_t rd32(const rtc_t& r, std::uint64_t off) {
        auto v = r.load<std::uint32_t>(off);
        check(!v.err, "RTC 合法偏移的 4 字节读应成功");
        return v.value;
    }
    void wr32(rtc_t& r, std::uint64_t off, std::uint32_t v) {
        auto err = r.store<std::uint32_t>(off, v);
        check(!err, "RTC 合法偏移的 4 字节写应成功");
    }
    std::uint64_t read_time(const rtc_t& r) {
        const auto lo = rd32(r, 0x00);
        const auto hi = rd32(r, 0x04);
        return (static_cast<std::uint64_t>(hi) << 32) | lo;
    }
    bool contains(const std::vector<std::byte>& blob, std::string_view needle) {
        const auto* b = reinterpret_cast<const std::byte*>(needle.data());
        return std::search(blob.begin(), blob.end(), b, b + needle.size()) != blob.end();
    }
    /// cvm2::dt::generate takes the interpreter vm<Ext...>&; under the JIT test
    /// alias unwrap the wrapped vm, under the plain alias pass the VM itself.
    template <class M>
    std::vector<std::byte> device_tree(M& m) {
        if constexpr (cvm2::cvm_test_jit_enabled)
            return cvm2::dt::generate(m.inner());
        else
            return cvm2::dt::generate(m);
    }

} // namespace

CVMT_CASE(rtc_reads_host_wall_clock_at_reset) {
    rtc_t r;
    const std::uint64_t before = rtc_t::host_now_ns();
    const std::uint64_t t      = read_time(r);
    const std::uint64_t after  = rtc_t::host_now_ns();
    check(t >= before && t <= after, "RTC 复位后读值等于宿主 Unix 纪元纳秒");
    check(t > 1'700'000'000ull * kSecond, "RTC 不是从 1970 纪元起点开始");
    const std::uint64_t t2 = read_time(r);
    check(t2 >= t, "RTC 读值单调不减");
}

CVMT_CASE(rtc_time_high_snapshot_and_split_writes) {
    rtc_t r;
    // 固定在一个低位为 0、高位为 1 的时刻，再分别改写高半与低半
    r.set_time_ns(0x0000'0001'0000'0000ull);
    (void)rd32(r, 0x00); // TIME_LOW 读会锁存高位
    check(rd32(r, 0x04) == 1u, "TIME_LOW 读后锁存的高位是 1");

    // 只写高位：低半不变，高半变 2；此时直接读高位，仍返回上次锁存值 1
    wr32(r, 0x04, 0x0000'0002u);
    check(rd32(r, 0x04) == 1u, "未经 TIME_LOW 重新锁存，TIME_HIGH 仍返回旧快照");
    const std::uint32_t lo = rd32(r, 0x00);
    check(rd32(r, 0x04) == 2u, "再读 TIME_LOW 后 TIME_HIGH 更新为新半部");

    // 分半写完整 64 位值；读回在容许的经过时间内匹配
    wr32(r, 0x04, 0x1234'5678u);
    wr32(r, 0x00, 0x9ABC'DEF0u);
    const std::uint32_t lo2 = rd32(r, 0x00);
    const std::uint32_t hi2 = rd32(r, 0x04);
    check(hi2 == 0x1234'5678u, "分半写的 TIME_HIGH 写回一致");
    check(lo2 >= 0x9ABC'DEF0u && lo2 < 0x9ABC'DEF0u + 1'000'000u,
          "分半写的 TIME_LOW 写回一致（容许微秒级经过）");
    (void)lo;
}

CVMT_CASE(rtc_set_time_roundtrip) {
    rtc_t r;
    const std::uint64_t target = 1'767'225'600ull * kSecond + 12345u; // 2026-01-01T00:00:00Z
    r.set_time_ns(target);
    const std::uint64_t t = read_time(r);
    check(t >= target && t < target + kOneSecondNs, "宿主校准设定时间后读回目标时刻");
    // 写 TIME_LOW 只替换低半，高半保持
    const std::uint32_t high_before = static_cast<std::uint32_t>(t >> 32);
    wr32(r, 0x00, 0x0000'002Au);
    const std::uint32_t lo = rd32(r, 0x00);
    check(rd32(r, 0x04) == high_before, "TIME_LOW 写不动高半部");
    check(lo >= 0x2Au && lo < 0x2Au + 1'000'000u, "TIME_LOW 写替换低半部");
}

CVMT_CASE(rtc_alarm_status_pending_and_irq_line) {
    rtc_t r;
    std::uint64_t lines = 0;
    r.attach_irq_lines(&lines, rtc_t::irq_source);

    const std::uint64_t now   = r.now_ns();
    const std::uint64_t alarm = now + 5 * kSecond; // 远期闹钟用于验证未到期/校时语义
    wr32(r, 0x0C, static_cast<std::uint32_t>(alarm >> 32));
    wr32(r, 0x08, static_cast<std::uint32_t>(alarm));
    check(rd32(r, 0x18) == 1u, "未来闹钟置 running");
    check((lines & (1ull << rtc_t::irq_source)) == 0, "闹钟未到不拉高中断线");

    wr32(r, 0x10, 1u); // 使能闹钟中断
    check(!r.irq_line(), "未到点且使能也不置挂起");
    // 客户机向前校时：QEMU 的 timer_mod 把截止点锁在宿主时钟上，不随之提前
    r.set_time_ns(alarm + kSecond);
    r.poll();
    check(rd32(r, 0x18) == 1u && !r.irq_line(),
          "客户机校时不移动已锁定的宿主闹钟截止点");
    // 重新武装一个短闹钟，以有界轮询等待宿主时钟到点（避免并行负载下固定睡眠竞态）
    const std::uint64_t soon = r.now_ns() + 5'000'000ull;
    wr32(r, 0x0C, static_cast<std::uint32_t>(soon >> 32));
    wr32(r, 0x08, static_cast<std::uint32_t>(soon));
    bool fired = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        r.poll();
        if (r.irq_line()) {
            fired = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(fired && rd32(r, 0x18) == 0u, "宿主时钟到点并轮询后闹钟挂起且不再 running");
    check(r.irq_line() && (lines & (1ull << rtc_t::irq_source)) != 0,
          "轮询到点后中断线拉高");
    check(rd32(r, 0x18) == 0u, "状态读不清挂起位");

    wr32(r, 0x1C, 1u); // CLEAR_INTERRUPT
    check(!r.irq_line() && (lines & (1ull << rtc_t::irq_source)) == 0,
          "清中断后线落下");

    // 已过期的闹钟写入低半部即触发挂起；CLEAR_ALARM 可撤销未来闹钟
    wr32(r, 0x0C, 0u);
    wr32(r, 0x08, 0u);
    check(r.irq_line(), "写入已过期闹钟即置挂起并拉线");
    wr32(r, 0x14, 1u); // CLEAR_ALARM 不清挂起位
    check(rd32(r, 0x18) == 0u && r.irq_line(), "CLEAR_ALARM 只撤销运行态，不清挂起");
    wr32(r, 0x1C, 1u);
    // 未使能时到期只置挂起；之后使能应立即拉线
    wr32(r, 0x10, 0u);
    wr32(r, 0x0C, 0u);
    wr32(r, 0x08, 0u);
    check(rd32(r, 0x18) == 0u && !r.irq_line(), "未使能到期的闹钟不拉线");
    wr32(r, 0x10, 1u);
    check(r.irq_line() && (lines & (1ull << rtc_t::irq_source)) != 0,
          "使能中断后已挂起闹钟立即拉线");
    wr32(r, 0x1C, 1u);
    wr32(r, 0x0C, static_cast<std::uint32_t>((r.now_ns() + 10 * kSecond) >> 32));
    wr32(r, 0x08, static_cast<std::uint32_t>(r.now_ns() + 10 * kSecond));
    check(rd32(r, 0x18) == 1u, "再次设置未来闹钟");
    wr32(r, 0x14, 1u);
    check(rd32(r, 0x18) == 0u, "CLEAR_ALARM 撤销未来闹钟");
}

CVMT_CASE(rtc_rejects_bad_access_width_and_alignment) {
    rtc_t r;
    auto wide = r.load<std::uint64_t>(0x00);
    check(static_cast<bool>(wide.err), "8 字节访问应报 memory_fault");
    auto mis = r.load<std::uint32_t>(0x02);
    check(static_cast<bool>(mis.err), "未对齐访问应报 memory_fault");
    auto bad = r.store<std::uint16_t>(0x00, 1);
    check(static_cast<bool>(bad), "2 字节写应报 memory_fault");
    auto outside = r.load<std::uint32_t>(rtc_t::window_size);
    check(static_cast<bool>(outside.err), "窗口外访问应报 memory_fault");
    check(rd32(r, 0x1C) == 0u && rd32(r, 0x14) == 0u, "只写寄存器读回 0");
}

CVMT_CASE(rtc_mmio_window_and_bus_poll) {
    vm_t m{0x4000};
    auto& r = m.io().get<isa::vio_goldfish_rtc>();
    r.set_time_ns(1'767'225'600ull * kSecond);
    const auto lo = m.mem().template load<std::uint32_t>(rtc_t::base_addr);
    const auto hi = m.mem().template load<std::uint32_t>(rtc_t::base_addr + 4);
    check(!lo.err && !hi.err, "经内存窗口读 RTC 寄存器应成功");
    const std::uint64_t t = (static_cast<std::uint64_t>(hi.value) << 32) | lo.value;
    check(t >= 1'767'225'600ull * kSecond && t < 1'767'225'600ull * kSecond + kOneSecondNs,
          "窗口读到的是设备时间");

    std::uint64_t lines = 0;
    r.attach_irq_lines(&lines, rtc_t::irq_source);
    const std::uint64_t alarm = r.now_ns() + 5 * kSecond;
    m.mem().template store<std::uint32_t>(rtc_t::base_addr + 0x0C,
                                          static_cast<std::uint32_t>(alarm >> 32));
    m.mem().template store<std::uint32_t>(rtc_t::base_addr + 0x08,
                                          static_cast<std::uint32_t>(alarm));
    m.mem().template store<std::uint32_t>(rtc_t::base_addr + 0x10, 1u); // IRQ enable
    check(!r.irq_line(), "总线轮询前未到点");
    const std::uint64_t soon = r.now_ns() + 5'000'000ull;
    m.mem().template store<std::uint32_t>(rtc_t::base_addr + 0x0C,
                                          static_cast<std::uint32_t>(soon >> 32));
    m.mem().template store<std::uint32_t>(rtc_t::base_addr + 0x08,
                                          static_cast<std::uint32_t>(soon));
    bool fired = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        m.io().poll_devices();
        if (r.irq_line()) {
            fired = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(fired && (lines & (1ull << rtc_t::irq_source)) != 0,
          "总线轮询把到期闹钟置为挂起并拉线");
    const auto status = m.mem().template load<std::uint32_t>(rtc_t::base_addr + 0x18);
    check(!status.err && status.value == 0u, "窗口读闹钟状态为 0");
}

CVMT_CASE(rtc_device_tree_node_follows_device_presence) {
    static_assert(plain_t::vio_t::has_devices == false);
    plain_t p{0x4000};
    const auto no_rtc = device_tree(p);
    check(!contains(no_rtc, "goldfish-rtc"), "未挂 RTC 时不生成 RTC 节点");
    vm_t m{0x4000};
    const auto blob = device_tree(m);
    check(contains(blob, "rtc@101000"), "设备树含 rtc@101000 节点");
    check(contains(blob, "google,goldfish-rtc"), "RTC 节点兼容串正确");
    check(!contains(no_rtc, "rtc@101000"), "未挂 RTC 时不出现 rtc@101000 节点");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
