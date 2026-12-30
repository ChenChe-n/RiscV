// 编译参数吞吐基准：同一份源码在不同 -O / -march / 编译器下的单步成本。
// 只输出一行机器可读结果，由 tests/benchmark/flagbench.sh 汇总；绝对值不与其他基准横比。
//
// 编译：g++ -std=c++23 -O2 -I include tests/benchmark/flagbench.cpp

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

namespace {

    namespace ci  = cvm2::detail::exec;
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;

    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t steps     = 10'000'000;
    constexpr int           rounds    = 2;

    std::uint64_t g_sink  = 0;
    bool          g_error = false;

    /// 编译器屏障：阻止整段循环被归约掉。不生成指令
    template <class T>
    inline void keep(T& v) {
#if defined(__GNUC__)
        asm volatile("" : "+r"(v));
#endif
    }

    template <class F>
    double measure(F f) {
        double best = 1e18;
        for (int r = 0; r < rounds; ++r) {
            const auto t0 = clock_::now();
            f();
            const auto t1 = clock_::now();
            best          = std::min(best, std::chrono::duration<double>(t1 - t0).count());
        }
        return best * 1e9 / static_cast<double>(steps);
    }

    // ------------------------------------------------------------ 测试程序

    constexpr std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x13, rd, 0x0, rs1, imm);
    }
    constexpr std::uint32_t add(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return enc::R::encode(0x33, rd, 0x0, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t sub(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return enc::R::encode(0x33, rd, 0x0, rs1, rs2, 0x20);
    }
    constexpr std::uint32_t xr(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return enc::R::encode(0x33, rd, 0x4, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t orr(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return enc::R::encode(0x33, rd, 0x6, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t andi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return enc::I::encode(0x13, rd, 0x7, rs1, imm);
    }
    constexpr std::uint32_t slli(std::uint8_t rd, std::uint8_t rs1, std::int32_t sh) {
        return enc::I::encode(0x13, rd, 0x1, rs1, sh);
    }
    constexpr std::uint32_t srli(std::uint8_t rd, std::uint8_t rs1, std::int32_t sh) {
        return enc::I::encode(0x13, rd, 0x5, rs1, sh);
    }
    constexpr std::uint32_t bne(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return enc::B::encode(0x63, 0x1, rs1, rs2, imm);
    }
    /// FADD.S：funct5=0 左移 2 位后仍是 0，rm 落在 funct3
    constexpr std::uint32_t fadd_s(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return enc::R::encode(0x53, rd, 0x0, rs1, rs2, 0x00);
    }

    /// 与 test/bench.cpp 的 prog_alu 逐条相同：8 条算术 + 计数 + 回跳
    std::vector<std::uint32_t> prog_alu() {
        return {addi(5, 5, 1),   add(6, 6, 7),    xr(8, 6, 9),  andi(10, 8, 255),
                slli(11, 10, 2), srli(12, 11, 1), orr(13, 12, 6), sub(14, 13, 5),
                addi(1, 1, -1),  bne(1, 0, -36)};
    }

    std::vector<std::uint32_t> prog_fadd() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fadd_s(5, 6, 7));
        v.push_back(addi(1, 1, -1));
        v.push_back(bne(1, 0, -4 * static_cast<std::int32_t>(v.size())));
        return v;
    }

    // ------------------------------------------------------------ 夹具

    template <class VM>
    void load(VM& vm, const std::vector<std::uint32_t>& code) {
        std::uint64_t a = code_base;
        for (const std::uint32_t w : code) {
            vm.mem().template store<std::uint32_t>(a, w);
            a += 4;
        }
    }

    template <class VM>
    void reset_x(VM& vm) {
        vm.cpu()     = typename VM::cpu_t{};
        vm.regs().pc = static_cast<decltype(vm.regs().pc)>(code_base);
        vm.regs().x.st(1, 0x40000000u);
        vm.regs().x.st(5, 1);
        vm.regs().x.st(9, 0x12345678u);
    }

    template <class VM>
    void reset_f(VM& vm) {
        reset_x(vm);
        ci::f::fp::value<32>::store_bits(vm.regs().f, 6, 0x3F80'0000u); // 1.0
        ci::f::fp::value<32>::store_bits(vm.regs().f, 7, 0x4000'0000u); // 2.0
    }

    /// 完整单步：取指 → 查表 → 处理器，异常一律视为夹具坏了
    template <class VM, class Reset>
    double run_step(VM& vm, const std::vector<std::uint32_t>& code, Reset reset) {
        load(vm, code);
        return measure([&] {
            reset(vm);
            for (std::uint64_t i = 0; i < steps; ++i)
                if (vm.step()) {
                    g_error = true;
                    break;
                }
            std::uint64_t acc = vm.regs().x.ld(5);
            keep(acc);
            g_sink += acc;
        });
    }

    /// 只取指：同一片 32 位代码，无 C 时一次整字读
    double run_fetch() {
        cvm2::test_vm<isa::rv32i> vm(mem_size);
        load(vm, prog_alu());
        return measure([&] {
            std::uint64_t acc = 0;
            for (std::uint64_t i = 0; i < steps; ++i) {
                acc += ci::fetch<false>(vm.mem(), code_base + (i & 15u) * 4u).inst;
                keep(acc);
            }
            g_sink += acc;
        });
    }

    /// 只查表：两级解码，间接调用目标地址的取数成本
    double run_lookup() {
        using Cpu = cvm2::vcpu<isa::rv32i>;
        const auto& tab = Cpu::inst_map;
        const auto  mix = prog_alu();
        return measure([&] {
            std::uintptr_t acc = 0;
            for (std::uint64_t i = 0; i < steps; ++i) {
                acc ^= reinterpret_cast<std::uintptr_t>(ci::lookup(tab, mix[i & 7u]));
                keep(acc);
            }
            g_sink += acc;
        });
    }

} // namespace

int main() {
    cvm2::test_vm<isa::rv32i>    vm_i(mem_size);
    cvm2::test_vm<isa::rv32i, isa::f> vm_f(mem_size);

    const double t_int    = run_step(vm_i, prog_alu(), [](auto& vm) { reset_x(vm); });
    const double t_fp     = run_step(vm_f, prog_fadd(), [](auto& vm) { reset_f(vm); });
    const double t_fetch  = run_fetch();
    const double t_lookup = run_lookup();

    if (g_error) {
        std::printf("ERR 指令执行抛异常\n");
        return 1;
    }
    std::printf("RESULT %.4f %.4f %.4f %.4f %llu\n", t_int, t_fp, t_fetch, t_lookup,
                static_cast<unsigned long long>(g_sink));
    return 0;
}
