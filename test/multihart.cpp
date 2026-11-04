// 多 hart 契约测试：可变状态必须全部落在显式传入的 Regs / vram / vio 里。
//
// 直接调 cpu::inst::execute 绕开 vm 的按值持有，用两个独立的 regs_t 共享一份
// vram。既验证同一线程内逐条交错，也验证每 hart 独占一个 std::thread。
// A 扩展的 LR/SC 用例可以接在下面，届时把共享的 reservation 监视挂到 vio/vram。

#include <bit>
#include <cfenv>
#include <cstdint>
#include <cstdio>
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

} // namespace

int main() {
    static_checks();
    cvm::vram mem{1u << 20};
    cvm::vio  io;
    integer_and_memory(mem, io);
    fp_interleaved(mem, io);
    fp_threaded(mem, io);
    std::printf("%s（%d 项失败）\n", fails == 0 ? "全部通过" : "存在失败", fails);
    return fails != 0;
}
