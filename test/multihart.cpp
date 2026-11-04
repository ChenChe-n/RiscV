// 多 hart 契约测试。
//
// 前半部分直接调 cpu::inst::execute 绕开 vm 的按值持有，用两个独立的 regs_t 共享
// 一份 vram：既验证同一线程内逐条交错，也验证每 hart 独占一个 std::thread。
// 后半部分用 basic_vm<N, ...> 跑真并行，钉住 A 扩展的独占区（LR/SC 的线性化点）
// 与 AMO 的原子读改写；串行轮转则在关掉并发握手后验证结果一致。
// 单 hart 的 A 用例在 test/amo.cpp。

#include <array>
#include <bit>
#include <cfenv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <thread>
#include <type_traits>

#include "cvm/cvm.hpp"

namespace {

    namespace ci  = cvm::cpu::inst;
    namespace enc = cvm::inst;
    namespace isa = cvm::detail::isa;

    using cpu_t  = cvm::vcpu<isa::rv32i, isa::f, isa::zicsr>;
    using regs_t = cpu_t::regs_t;

    int fails = 0;

    void check(bool ok, const char* what) {
        std::printf("%s  %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok)
            ++fails;
    }

    constexpr std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x13, rd, 0, rs1, imm);
    }
    constexpr std::uint32_t sw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return enc::S::encode(0x23, 2, rs1, rs2, imm);
    }
    constexpr std::uint32_t lw(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x03, rd, 2, rs1, imm);
    }
    constexpr std::uint32_t op_fp(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2,
                                  std::uint8_t funct7, std::uint8_t fmt, std::uint8_t rm) {
        return enc::R::encode(0x53, rd, rm, rs1, rs2,
                              static_cast<std::uint8_t>(funct7 | fmt));
    }

    constexpr std::uint64_t box32(std::uint32_t b) {
        return 0xFFFF'FFFF'0000'0000ull | b;
    }

    /// 一步 = 取指（本表的对齐规则）+ 查表 + 执行，全部状态由参数给出
    void step(regs_t& h, cvm::vram& mem, cvm::vio& io) {
        ci::execute(cpu_t::inst_map, h, mem, io,
                    ci::fetch<cpu_t::compressed>(mem, h.pc));
    }

    void static_checks() {
        static_assert(std::is_const_v<std::remove_reference_t<decltype(cpu_t::inst_map)>>,
                      "分派表必须是只读静态常量，多 hart 共享不能有动态初始化");
        static_assert(std::is_trivially_copyable_v<regs_t>,
                      "寄存器组必须是纯状态，不能藏指针/引用/静态成员");
        check(true, "编译期：inst_map 只读、regs_t 是可逐字节复制的纯状态");
    }

    void integer_and_memory(cvm::vram& mem, cvm::vio& io) {
        regs_t h0{}, h1{};
        h0.pc = 0x1000;
        h1.pc = 0x2000;
        mem.store<std::uint32_t>(0x1000, addi(1, 0, 11));
        mem.store<std::uint32_t>(0x1004, sw(1, 0, 0));  // [0] = 11
        mem.store<std::uint32_t>(0x1008, addi(1, 0, 22));
        mem.store<std::uint32_t>(0x2000, lw(2, 0, 0));  // x2 = [0]
        mem.store<std::uint32_t>(0x2004, addi(2, 2, 1));

        step(h0, mem, io);
        step(h0, mem, io);
        step(h1, mem, io);
        step(h1, mem, io);
        check(h0.x.ld(1) == 11 && h1.x.ld(1) == 0, "整数寄存器按 hart 隔离");
        check(h1.x.ld(2) == 12, "共享内存写入对另一 hart 立即可见");
        check(h0.pc == 0x1008 && h1.pc == 0x2008, "pc 按 hart 独立推进");
        step(h0, mem, io);
        check(h0.x.ld(1) == 22 && h1.x.ld(1) == 0 && h1.x.ld(2) == 12,
              "继续推进后另一侧状态不受影响");
    }

    void fp_interleaved(cvm::vram& mem, cvm::vio& io) {
        constexpr std::uint32_t fadd_rup = op_fp(13, 10, 11, 0x00, 0, 3);
        constexpr std::uint32_t fadd_rne = op_fp(13, 10, 11, 0x00, 0, 0);
        mem.store<std::uint32_t>(0x3000, fadd_rup);
        mem.store<std::uint32_t>(0x4000, fadd_rne);
        mem.store<std::uint32_t>(0x5000, op_fp(13, 5, 0, 0x68, 0, 0)); // fcvt.s.w

        regs_t h0{}, h1{};
        h0.f.st(10, box32(0x3F80'0000u)); // 1.0f
        h0.f.st(11, box32(0x3380'0000u)); // 2^-24
        h1.f.st(10, box32(0x3F80'0000u));
        h1.f.st(11, box32(0x3380'0000u));

        bool rup_ok = true;
        bool rne_ok = true;
        for (int i = 0; i < 100; ++i) {
            h0.pc = 0x3000;
            h1.pc = 0x4000;
            h0.f.fcsr = 0;
            h1.f.fcsr = 0;
            step(h0, mem, io);
            step(h1, mem, io);
            rup_ok &= static_cast<std::uint32_t>(h0.f.ld(13)) == 0x3F80'0001u;
            rne_ok &= static_cast<std::uint32_t>(h1.f.ld(13)) == 0x3F80'0000u;
        }
        check(rup_ok, "交错 100 轮：hart0 的 rup 结果未被 hart1 污染");
        check(rne_ok, "交错 100 轮：hart1 的 rne 结果未被 hart0 污染");
        check(h0.f.fcsr != 0 && (h1.f.fcsr & 0x1Fu) == (h0.f.fcsr & 0x1Fu),
              "两侧 fflags 各自只反映自己的运算");

        // 宿主 fenv 是线程级隐式状态：外部残留 RUP 也不该改变任何一条 RNE 指令
        std::fesetround(FE_UPWARD);
        h1.pc = 0x4000;
        h1.f.fcsr = 0;
        step(h1, mem, io);
        check(static_cast<std::uint32_t>(h1.f.ld(13)) == 0x3F80'0000u,
              "MXCSR 路径自己复位 RC，不吃宿主舍入模式");

        // fcvt.*.from.int 走 x87/fenv：2^24+1 在 RNE 下必须是 0x4B80_0000
        h1.x.st(5, 16777217u);
        h1.pc = 0x5000;
        step(h1, mem, io);
        check(static_cast<std::uint32_t>(h1.f.ld(13)) == 0x4B80'0000u,
              "宿主 fenv 残留 RUP 时 fcvt.s.w 的 RNE 仍正确（舍入模式已复位）");
        std::fesetround(FE_TONEAREST);
    }

    void fp_threaded(cvm::vram& mem, cvm::vio& io) {
        // 每个线程独享 regs_t，共享只读表与一份 vram；写各自的结果变量，无数据竞争
        constexpr std::uint32_t base_rup = 0x6000;
        constexpr std::uint32_t base_rne = 0x7000;
        mem.store<std::uint32_t>(base_rup, op_fp(13, 10, 11, 0x00, 0, 3));
        mem.store<std::uint32_t>(base_rne, op_fp(13, 10, 11, 0x00, 0, 0));

        bool p0_ok = true;
        bool p1_ok = true;
        auto worker = [&](bool use_rup, bool& ok) {
            regs_t h{};
            h.f.st(10, box32(0x3F80'0000u));
            h.f.st(11, box32(0x3380'0000u));
            for (int i = 0; i < 2000; ++i) {
                h.pc     = use_rup ? base_rup : base_rne;
                h.f.fcsr = 0;
                step(h, mem, io);
                const auto r = static_cast<std::uint32_t>(h.f.ld(13));
                ok &= (r == (use_rup ? 0x3F80'0001u : 0x3F80'0000u));
            }
        };
        {
            std::thread a(worker, true, std::ref(p0_ok));
            std::thread b(worker, false, std::ref(p1_ok));
            a.join();
            b.join();
        }
        check(p0_ok && p1_ok, "双线程真并行：舍入模式与 fcsr 不串、只读表可共享");
    }

    // ------------------------------------------------ basic_vm 多 hart 真并行

    constexpr std::uint32_t src_lr(std::uint8_t rd, std::uint8_t rs1) {
        return enc::R::encode(0x2F, rd, 2, rs1, 0, 0x02 << 2);
    }
    constexpr std::uint32_t src_sc(std::uint8_t rd, std::uint8_t rs2, std::uint8_t rs1) {
        return enc::R::encode(0x2F, rd, 2, rs1, rs2, 0x03 << 2);
    }
    constexpr std::uint32_t src_amo(std::uint8_t funct5, std::uint8_t rd, std::uint8_t rs1,
                                    std::uint8_t rs2) {
        return enc::R::encode(0x2F, rd, 2, rs1, rs2, static_cast<std::uint8_t>(funct5 << 2));
    }
    constexpr std::uint32_t src_bne(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return enc::B::encode(0x63, 0x1, rs1, rs2, imm);
    }
    constexpr std::uint32_t src_fence() {
        return enc::I::encode(0x0F, 0, 0, 0, 0xFF);
    }
    constexpr std::uint32_t src_ecall() {
        return enc::I::encode(0x73, 0, 0, 0, 0);
    }

    /// 跑到 ECALL 为止；false 表示撞上别的异常或超步数
    template <class VM>
    bool run_until_ecall(VM& m, std::size_t hart, std::uint64_t limit = 40'000'000) {
        try {
            for (std::uint64_t n = 0; n < limit; ++n)
                m.step(hart);
        } catch (const cvm::environment_call&) {
            return true;
        } catch (const std::exception& e) {
            std::printf("       hart %zu 撞上异常：%s\n", hart, e.what());
            return false;
        }
        std::printf("       hart %zu 超出步数上限\n", hart);
        return false;
    }

    /// LR/SC 自增循环：lr.w / addi / sc.w / 失败重试 / 计数 / ecall
    void fill_lrsc_prog(cvm::vram& mem, std::uint32_t base) {
        const std::uint32_t prog[] = {
            src_lr(7, 8),      // x7 = [x8]
            addi(7, 7, 1),     // x7 += 1
            src_sc(28, 7, 8),  // 写回；失败时 x28 = 1
            src_bne(28, 0, -12),
            addi(5, 5, -1),
            src_bne(5, 0, -20),
            src_ecall(),
        };
        for (std::uint32_t i = 0; i < 7; ++i)
            mem.store<std::uint32_t>(base + i * 4, prog[i]);
    }

    /// 两个 hart 各做 N 次 LR/SC 自增；丢一次更新计数器就对不上
    void parallel_lrsc() {
        constexpr std::uint32_t iterations = 200;
        constexpr std::uint32_t counter    = 0x3000;
        using machine_t                    = cvm::basic_vm<2, isa::rv32i, isa::a>;

        machine_t m{1u << 20};
        fill_lrsc_prog(m.mem(), 0x1000);
        fill_lrsc_prog(m.mem(), 0x2000);
        m.mem().store<std::uint32_t>(counter, 0);

        for (std::size_t h = 0; h < 2; ++h) {
            m.regs(h).x.st(8, counter);
            m.regs(h).x.st(5, iterations);
            m.regs(h).pc = h == 0 ? 0x1000u : 0x2000u;
        }

        bool ok0 = false;
        bool ok1 = false;
        {
            std::thread a([&] {
                ok0 = run_until_ecall(m, 0);
                m.halt_hart(0);
            });
            std::thread b([&] {
                ok1 = run_until_ecall(m, 1);
                m.halt_hart(1);
            });
            a.join();
            b.join();
        }
        check(ok0 && ok1, "真并行 LR/SC：两个 hart 都跑到 ECALL");
        check(m.mem().load<std::uint32_t>(counter) == 2 * iterations,
              "真并行 LR/SC：计数器没有丢更新");
    }

    /// 四个 hart 同时对同一字做 amoadd
    void parallel_amo() {
        constexpr std::uint32_t iterations = 2000;
        constexpr std::uint32_t counter    = 0x4000;
        using machine_t                    = cvm::basic_vm<4, isa::rv32i, isa::a>;

        machine_t m{1u << 20};
        const std::uint32_t prog[] = {
            src_amo(0x00, 7, 8, 6), // amoadd.w x7, x6, (x8)
            addi(5, 5, -1),
            src_bne(5, 0, -8),
            src_ecall(),
        };
        constexpr std::uint32_t bases[4] = {0x1000, 0x2000, 0x3000, 0x5000};
        for (const std::uint32_t base : bases)
            for (std::uint32_t i = 0; i < 4; ++i)
                m.mem().store<std::uint32_t>(base + i * 4, prog[i]);
        m.mem().store<std::uint32_t>(counter, 0);

        for (std::size_t h = 0; h < 4; ++h) {
            m.regs(h).x.st(8, counter);
            m.regs(h).x.st(6, 1);
            m.regs(h).x.st(5, iterations);
            m.regs(h).pc = bases[h];
        }

        std::array<bool, 4>        ok{};
        std::array<std::thread, 4> pool;
        for (std::size_t h = 0; h < 4; ++h)
            pool[h] = std::thread([&, h] {
                ok[h] = run_until_ecall(m, h);
                m.halt_hart(h);
            });
        for (auto& t : pool)
            t.join();

        check(ok[0] && ok[1] && ok[2] && ok[3], "四 hart AMO：都跑到 ECALL");
        check(m.mem().load<std::uint32_t>(counter) == 4 * iterations,
              "四 hart AMO：自增总数正确（fetch_add 是原子读改写）");
    }

    /// amoswap 自旋锁保护一段非原子的读改写：锁失效就会丢更新
    void parallel_lock() {
        constexpr std::uint32_t iterations = 500;
        constexpr std::uint32_t lock_base  = 0x5000;
        using machine_t                    = cvm::basic_vm<2, isa::rv32i, isa::a>;

        machine_t m{1u << 20};
        const std::uint32_t prog[] = {
            addi(6, 0, 1),          // 0: 换锁时写回 1
            src_amo(0x01, 7, 8, 6), // 4: amoswap.w x7, x6, (x8)
            src_bne(7, 0, -4),      // 8: 旧值非 0 说明锁在别人手里
            src_fence(),            // 12
            lw(9, 8, 4),            // 16: 临界区，非原子读改写
            addi(9, 9, 1),          // 20
            sw(9, 8, 4),            // 24
            src_amo(0x01, 0, 8, 0), // 28: 放锁：amoswap.w x0, x0, (x8)
            addi(5, 5, -1),         // 32
            src_bne(5, 0, -32),     // 36
            src_ecall(),            // 40
        };
        for (const std::uint32_t base : {0x1000u, 0x2000u})
            for (std::uint32_t i = 0; i < 11; ++i)
                m.mem().store<std::uint32_t>(base + i * 4, prog[i]);
        m.mem().store<std::uint32_t>(lock_base, 0);
        m.mem().store<std::uint32_t>(lock_base + 4, 0);

        for (std::size_t h = 0; h < 2; ++h) {
            m.regs(h).x.st(8, lock_base);
            m.regs(h).x.st(5, iterations);
            m.regs(h).pc = h == 0 ? 0x1000u : 0x2000u;
        }

        bool ok0 = false;
        bool ok1 = false;
        {
            std::thread a([&] {
                ok0 = run_until_ecall(m, 0);
                m.halt_hart(0);
            });
            std::thread b([&] {
                ok1 = run_until_ecall(m, 1);
                m.halt_hart(1);
            });
            a.join();
            b.join();
        }
        check(ok0 && ok1, "真并行自旋锁：两个 hart 都跑到 ECALL");
        check(m.mem().load<std::uint32_t>(lock_base + 4) == 2 * iterations,
              "真并行自旋锁：临界区互斥，非原子读改写没有丢更新");
        check(m.mem().load<std::uint32_t>(lock_base) == 0, "真并行自旋锁：结束时锁是放的");
    }

    /// 同一份程序改成一线程内轮转：关掉并发握手后结果必须一致
    void serial_two_harts() {
        constexpr std::uint32_t iterations = 100;
        constexpr std::uint32_t counter    = 0x3000;
        using machine_t                    = cvm::basic_vm<2, isa::rv32i, isa::a>;

        machine_t m{1u << 20};
        m.set_concurrent(false);
        fill_lrsc_prog(m.mem(), 0x1000);
        fill_lrsc_prog(m.mem(), 0x2000);
        m.mem().store<std::uint32_t>(counter, 0);

        for (std::size_t h = 0; h < 2; ++h) {
            m.regs(h).x.st(8, counter);
            m.regs(h).x.st(5, iterations);
            m.regs(h).pc = h == 0 ? 0x1000u : 0x2000u;
        }

        bool done[2] = {false, false};
        for (std::uint64_t n = 0; n < 4'000'000 && !(done[0] && done[1]); ++n) {
            for (std::size_t h = 0; h < 2; ++h) {
                if (done[h])
                    continue;
                try {
                    m.step(h);
                } catch (const cvm::environment_call&) {
                    done[h] = true;
                }
            }
        }
        check(done[0] && done[1], "串行轮转：两个 hart 都跑到 ECALL");
        check(m.mem().load<std::uint32_t>(counter) == 2 * iterations,
              "串行轮转：LR/SC 结果与真并行一致");
    }

} // namespace

int main() {
    static_checks();
    cvm::vram mem{1u << 20};
    cvm::vio  io;
    integer_and_memory(mem, io);
    fp_interleaved(mem, io);
    fp_threaded(mem, io);
    parallel_lrsc();
    parallel_amo();
    parallel_lock();
    serial_two_harts();
    std::printf("%s（%d 项失败）\n", fails == 0 ? "全部通过" : "存在失败", fails);
    return fails != 0;
}
