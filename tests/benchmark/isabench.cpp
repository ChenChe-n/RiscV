// ISA 开关组合下的单步吞吐：所有配置跑同一段 10 条/圈的 RV32I ALU 程序，
// 用来量化「未启用的扩展零开销」与「启用 C 的取指代价」。
// 程序相同才能横比；表体积与对象体积一并列出。
//
// 编译：g++ -std=c++23 -O2 -I include test/isabench.cpp

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

// 版本串要能进 printf，所以数字宏得先转成字符串：MSVC 只给 _MSC_FULL_VER
#define CVM_STR_(x) #x
#define CVM_STR(x)  CVM_STR_(x)
#if defined(__clang__)
#    define COMPILER_TAG "clang " __clang_version__
#elif defined(_MSC_VER)
#    define COMPILER_TAG "msvc " CVM_STR(_MSC_FULL_VER)
#elif defined(__GNUC__)
#    define COMPILER_TAG "gcc " __VERSION__
#else
#    define COMPILER_TAG "unknown"
#endif

namespace {

    namespace ci  = cvm2::detail::exec;
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;

    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x8000;
    // 每轮步数按「一轮不少于小半秒」定：这支基准横比十几份实例，总时长
    // 是步数的十几倍，所以取够热的下限而不是越长越好
    constexpr std::uint64_t steps     = 40'000'000;
    constexpr int           rounds    = 2;  ///< 每遍取 2 轮最好
    constexpr int           passes    = 3;  ///< 整个矩阵跑 3 遍，正反序交替以抵消频率漂移

    std::uint64_t g_sink = 0;

    /// 编译器屏障：阻止整段循环被归约掉。不生成指令
    template <class T>
    inline void keep(T& v) {
#if defined(__GNUC__) || defined(__clang__)
        asm volatile("" : "+r"(v));
#else
        // 没有空内联汇编时退回一次 volatile 读，同上
        const volatile T* sink = &v;
        (void)*sink;
#endif
    }

    struct Timing {
        double        seconds = 0;
        std::uint64_t ops     = 0;
    };

    /// 计时：先不计时跑四分之一的工作量，把「icode 未进 L2、分支预测器未训练、
    /// 宿主频率还没爬到稳态」这三笔账付掉，再取 rounds 轮最好。
    ///
    /// 这支基准横比十几份模板实例，每份的代码布局都不同：冷态那一笔账
    /// 与布局混在一起，最容易把布局差异记成开关的代价
    template <class F>
    Timing measure(std::uint64_t ops, int rounds, F f) {
        f(ops / 4);
        double best = 1e18;
        for (int r = 0; r < rounds; ++r) {
            const auto t0 = clock_::now();
            f(ops);
            const auto t1 = clock_::now();
            best          = std::min(best, std::chrono::duration<double>(t1 - t0).count());
        }
        return {best, ops};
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
    constexpr std::uint32_t sw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return enc::S::encode(0x23, 0x2, rs1, rs2, imm);
    }

    /// 与 test/bench.cpp 的 prog_alu 逐条相同：8 条算术 + 计数 + 回跳
    std::vector<std::uint32_t> prog_alu() {
        return {
            addi(5, 5, 1),
            add(6, 6, 7),
            xr(8, 6, 9),
            andi(10, 8, 255),
            slli(11, 10, 2),
            srli(12, 11, 1),
            orr(13, 12, 6),
            sub(14, 13, 5),
            addi(1, 1, -1),
            bne(1, 0, -36),
        };
    }

    /// 写密度程序：8 条 store + 计数 + 回跳。只用来量 A 的写监视钩子
    std::vector<std::uint32_t> prog_store() {
        return {
            sw(5, 7, 0),  sw(5, 7, 8),  sw(5, 7, 16), sw(5, 7, 24),
            sw(5, 7, 32), sw(5, 7, 40), sw(5, 7, 48), sw(5, 7, 56),
            addi(1, 1, -1),
            bne(1, 0, -36),
        };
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
    void reset(VM& vm) {
        vm.cpu()     = typename VM::cpu_t{};
        vm.regs().pc = static_cast<decltype(vm.regs().pc)>(code_base);
        vm.regs().x.st(1, 0x40000000u);
        vm.regs().x.st(5, 1);
        vm.regs().x.st(6, 0);
        vm.regs().x.st(7, static_cast<std::uint32_t>(data_base));
        vm.regs().x.st(9, 0x12345678u);
    }

    // ------------------------------------------------------------ 配置矩阵

    struct Result {
        const char*  name;
        std::size_t  cpu_bytes;
        std::size_t  table_bytes;
        double       ns;
        double       mops;
    };

    template <class... Ext>
    Result run(const char* name, int reps, const std::vector<std::uint32_t>& code = prog_alu()) {
        using VM  = cvm2::test_vm<Ext...>;
        using Cpu = typename VM::cpu_t;

        const std::size_t cpu_sz = sizeof(Cpu);
        const std::size_t tab_sz = sizeof(decltype(Cpu::inst_map));

        VM vm(mem_size);
        load(vm, code);
        reset(vm);

        const Timing t = measure(steps, reps, [&](std::uint64_t n) {
            reset(vm);
            for (std::uint64_t i = 0; i < n; ++i)
                vm.step();
            std::uint64_t acc = vm.regs().x.ld(5);
            keep(acc);
            g_sink += acc;
        });

        const double ns = t.seconds * 1e9 / static_cast<double>(steps);
        return {name, cpu_sz, tab_sz, ns, 1e9 / ns / 1e6};
    }

    /// 单独量取指：同一片 32 位代码，HasC 决定是否多读一次半字
    template <bool HasC>
    double bench_fetch() {
        using VM = cvm2::test_vm<isa::rv32i>;
        VM vm(mem_size);
        load(vm, prog_alu());

        const Timing t = measure(steps, rounds, [&](std::uint64_t n) {
            std::uint64_t acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                const std::uint64_t a = code_base + (i & 15u) * 4u;
                acc += ci::fetch<HasC>(vm.mem(), a).inst;
                keep(acc);
            }
            g_sink += acc;
        });
        return t.seconds * 1e9 / static_cast<double>(steps);
    }

} // namespace

int main() {
    std::printf("=== ISA 开关组合下的单步吞吐（同一段 10 条/圈 ALU 程序，%llu 步/轮，%d 遍×%d 轮取最小）===\n",
                static_cast<unsigned long long>(steps), passes, rounds);
    std::printf("编译器：%s\n\n", COMPILER_TAG);

    using Job = std::function<Result(int)>;
    const std::vector<Job> jobs{
        [](int n) { return run<isa::rv32i>("rv32i", n); },
        [](int n) { return run<isa::rv32i, isa::c>("rv32ic", n); },
        [](int n) { return run<isa::rv64i>("rv64i", n); },
        [](int n) { return run<isa::rv64i, isa::c>("rv64ic", n); },
        [](int n) { return run<isa::rv32i, isa::zicsr>("rv32i_zicsr", n); },
        [](int n) { return run<isa::rv32i, isa::c, isa::zicsr>("rv32ic_zicsr", n); },
        [](int n) { return run<isa::rv32i, isa::f>("rv32if", n); },
        [](int n) { return run<isa::rv32i, isa::f, isa::d>("rv32ifd", n); },
        [](int n) { return run<isa::rv32i, isa::f, isa::d, isa::zicsr>("rv32ifd_zicsr", n); },
        [](int n) { return run<isa::rv32i, isa::c, isa::f, isa::d, isa::zicsr>("rv32ifdc_zicsr", n); },
        [](int n) { return run<isa::rv64i, isa::c, isa::f, isa::d, isa::zicsr>("rv64ifdc_zicsr", n); },
        [](int n) { return run<isa::rv32i, isa::m>("rv32im", n); },
        [](int n) { return run<isa::rv32i, isa::a>("rv32ia", n); },
        [](int n) { return run<isa::rv64i, isa::m>("rv64im", n); },
        [](int n) { return run<isa::rv32i, isa::c, isa::m, isa::f, isa::d, isa::zicsr>("rv32imfdc_zicsr", n); },
        // Zifencei 只多一条表项；Zicntr 每步要推进两个 64 位计数，量一下这份代价
        [](int n) { return run<isa::rv32i, isa::zifencei, isa::zicntr>("rv32i_zif_zicntr", n); },
        [](int n) { return run<isa::rv32i, isa::zifencei>("rv32i_zifencei", n); },
        [](int n) {
            return run<isa::rv32i, isa::c, isa::m, isa::f, isa::d, isa::zicsr,
                       isa::zifencei, isa::zicntr>("rv32gc_zicntr", n);
        },
    };

    std::vector<Result> rs;
    // 一遍正序初始化，之后正反序交替，每个配置取自己历遍的最小值
        for (const Job& j : jobs)
            rs.push_back(j(rounds));
        for (int pass = 1; pass < passes; ++pass) {
            const bool rev = (pass & 1) != 0;
            for (std::size_t k = 0; k < jobs.size(); ++k) {
                const std::size_t i = rev ? jobs.size() - 1 - k : k;
                const Result      r = jobs[i](rounds);
                if (r.ns < rs[i].ns) {
                    rs[i].ns   = r.ns;
                    rs[i].mops = r.mops;
                }
            }
        }

    const double base = rs.front().ns;
    std::printf("%-20s %9s %11s %11s %9s %8s\n", "配置", "vcpu B", "inst_map B", "Mop/s", "ns/op", "相对");
    for (const Result& r : rs)
        std::printf("%-20s %9zu %11zu %11.2f %9.3f %8.3f\n", r.name, r.cpu_bytes, r.table_bytes,
                    r.mops, r.ns, base / r.ns);

    // 写路径：A 的钩子是「读一次活跃掩码 + 一个恒不跳的分支」，在写密度程序上量
    const auto code_store = prog_store();
    Result     st_off{"rv32i", 0, 0, 1e18, 0};
    Result     st_on{"rv32ia", 0, 0, 1e18, 0};
    for (int p = 0; p < passes; ++p) {
        const Result r_off = run<isa::rv32i>("rv32i", rounds, code_store);
        const Result r_on  = run<isa::rv32i, isa::a>("rv32ia", rounds, code_store);
        if (r_off.ns < st_off.ns) st_off = r_off;
        if (r_on.ns < st_on.ns) st_on = r_on;
    }
    std::printf("\n-- 写密度程序（8 store + 计数 + 回跳，%llu 步/轮，交错取最小）--\n",
                static_cast<unsigned long long>(steps));
    std::printf("rv32i   %9.3f ns/步\nrv32ia  %9.3f ns/步\n钩子    %+9.3f ns/步\n",
                st_off.ns, st_on.ns, st_on.ns - st_off.ns);

    std::printf("\n-- 取指单独拆解（同一片 32 位代码，20M 次取指，交错取最小）--\n");
    double f_noc = 1e18;
    double f_c   = 1e18;
    for (int p = 0; p < passes; ++p) {
        if ((p & 1) != 0) {
            f_c   = std::min(f_c, bench_fetch<true>());
            f_noc = std::min(f_noc, bench_fetch<false>());
        } else {
            f_noc = std::min(f_noc, bench_fetch<false>());
            f_c   = std::min(f_c, bench_fetch<true>());
        }
    }
    std::printf("fetch<false>  %.3f ns/次\nfetch<true>   %.3f ns/次（启用 C 后多一次半字读）\n", f_noc, f_c);
    std::printf("差值          %+.3f ns/次\n", f_c - f_noc);

    std::printf("\n（g_sink=%llu，仅用于阻止循环被优化掉）\n", static_cast<unsigned long long>(g_sink));
    return 0;
}
