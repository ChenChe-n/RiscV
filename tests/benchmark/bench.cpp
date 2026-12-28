// cvm 指令吞吐基准：用真实编码的 RV32I 程序驱动 vm::step，
// 再把单步拆成「取指 / 查表 / 处理器执行」三段分别测，定位瓶颈。
//
// 编译：g++ -std=c++23 -O2 -I include test/bench.cpp

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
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

    using vm_t   = cvm2::vm32;
    using regs_t = typename vm_t::regs_t;
    using mem_t  = typename vm_t::memory_t;
    using io_t   = typename vm_t::vio_t;
    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x8000;

    /// 防止整个基准循环被当成死代码删掉
    std::uint64_t g_sink = 0;

    // ------------------------------------------------------------ 编码辅助

    constexpr std::uint32_t i_type(std::uint8_t opcode,
                                   std::uint8_t rd,
                                   std::uint8_t funct3,
                                   std::uint8_t rs1,
                                   std::int32_t imm) {
        return enc::I::encode(opcode, rd, funct3, rs1, imm);
    }

    constexpr std::uint32_t r_type(std::uint8_t opcode,
                                   std::uint8_t rd,
                                   std::uint8_t funct3,
                                   std::uint8_t rs1,
                                   std::uint8_t rs2,
                                   std::uint8_t funct7) {
        return enc::R::encode(opcode, rd, funct3, rs1, rs2, funct7);
    }

    constexpr std::uint32_t s_type(std::uint8_t funct3,
                                   std::uint8_t rs1,
                                   std::uint8_t rs2,
                                   std::int32_t imm) {
        return enc::S::encode(0x23, funct3, rs1, rs2, imm);
    }

    constexpr std::uint32_t b_type(std::uint8_t funct3,
                                   std::uint8_t rs1,
                                   std::uint8_t rs2,
                                   std::int32_t imm) {
        return enc::B::encode(0x63, funct3, rs1, rs2, imm);
    }

    constexpr std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x13, rd, 0x0, rs1, imm);
    }
    constexpr std::uint32_t andi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x13, rd, 0x7, rs1, imm);
    }
    constexpr std::uint32_t slli(std::uint8_t rd, std::uint8_t rs1, std::uint32_t sh) {
        return i_type(0x13, rd, 0x1, rs1, static_cast<std::int32_t>(sh));
    }
    constexpr std::uint32_t srli(std::uint8_t rd, std::uint8_t rs1, std::uint32_t sh) {
        return i_type(0x13, rd, 0x5, rs1, static_cast<std::int32_t>(sh));
    }
    constexpr std::uint32_t lw(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x03, rd, 0x2, rs1, imm);
    }
    constexpr std::uint32_t sw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return s_type(0x2, rs1, rs2, imm);
    }
    constexpr std::uint32_t add(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return r_type(0x33, rd, 0x0, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t sub(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return r_type(0x33, rd, 0x0, rs1, rs2, 0x20);
    }
    constexpr std::uint32_t xr(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return r_type(0x33, rd, 0x4, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t orr(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return r_type(0x33, rd, 0x6, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t bne(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return b_type(0x1, rs1, rs2, imm);
    }

    // ------------------------------------------------------------ 测试程序

    /// 纯 ALU：8 条算术 + 计数 + 回跳，共 10 条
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

    /// 访存：两条 load + 一条 store，地址在 [base, base+1020] 内回绕，共 9 条
    std::vector<std::uint32_t> prog_mem() {
        return {
            add(9, 7, 6),
            lw(5, 9, 0),
            lw(10, 9, 4),
            add(11, 5, 10),
            sw(11, 9, 8),
            addi(6, 6, 4),
            andi(6, 6, 1020),
            addi(1, 1, -1),
            bne(1, 0, -32),
        };
    }

    /// 分支：6 条不成立的 bne + 计数 + 回跳，共 8 条
    /// 用「同一寄存器相比」保证条件恒不成立，不依赖初值
    std::vector<std::uint32_t> prog_branch() {
        return {
            bne(5, 5, 8),
            bne(5, 5, 8),
            bne(5, 5, 8),
            bne(5, 5, 8),
            bne(5, 5, 8),
            bne(5, 5, 8),
            addi(1, 1, -1),
            bne(1, 0, -28),
        };
    }

    /// 混合：访存 + ALU + 不成立分支，共 8 条
    std::vector<std::uint32_t> prog_mixed() {
        return {
            lw(5, 6, 0),
            addi(5, 5, 1),
            sw(5, 6, 0),
            slli(7, 5, 3),
            xr(8, 7, 5),
            bne(8, 8, 8),
            addi(1, 1, -1),
            bne(1, 0, -28),
        };
    }

    /// 生成 n 条 addi 的直线块 + 计数 + 回跳；用 jal 回跳以突破 B 型的 ±4KB 限制
    std::vector<std::uint32_t> prog_body(std::size_t n) {
        std::vector<std::uint32_t> v;
        v.reserve(n + 2);
        for (std::size_t i = 0; i < n; ++i)
            v.push_back(addi(5, 5, 1));
        v.push_back(addi(1, 1, -1));
        const auto back = static_cast<std::int32_t>(-static_cast<std::int32_t>((n + 1) * 4));
        v.push_back(enc::J::encode(0x6F, 0, back));
        return v;
    }

    /// 与 QEMU 参照程序逐条相同的循环体：n 条 addi + 计数 + bnez。
    /// 外部对照见 test/qemu_ref.sh——同一段源码由 riscv64-unknown-elf-gcc 汇编、
    /// qemu-riscv32 执行，两边程序完全一致才能直接比 ns/op。
    std::vector<std::uint32_t> prog_qemu_loop(int n) {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < n; ++i)
            v.push_back(addi(11, 11, 1));
        v.push_back(addi(10, 10, -1));
        v.push_back(b_type(0x1, 10, 0, static_cast<std::int32_t>(-4 * (n + 1))));
        return v;
    }

    // ------------------------------------------------------------ 计时框架

    struct Timing {
        double        seconds = 0;
        std::uint64_t ops     = 0;
    };

    /// 编译器屏障：阻止把整段循环归约成一条算式。不生成指令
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

    /// 计时：先不计时跑四分之一的工作量，把「icode 未进 L2、分支预测器未训练、
    /// 宿主频率还没爬到稳态」这三笔账付掉，再取 rounds 轮最好。
    ///
    /// 这三笔账若算进计时窗口，几个百分点的差别全被它盖住——每轮窗口只有
    /// 零点几秒时，冷态本身就值几个百分点。回调接一个步数参数，好让预热与
    /// 正式计时跑同一段代码、同一份状态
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

    void report(const char* name, Timing t) {
        const double mops = static_cast<double>(t.ops) / t.seconds / 1e6;
        const double nsop = t.seconds * 1e9 / static_cast<double>(t.ops);
        std::printf("%-26s %10.2f Mop/s %8.2f ns/op\n", name, mops, nsop);
    }

    template <class VM>
    void load(VM& vm, std::uint64_t base, const std::vector<std::uint32_t>& code) {
        std::uint64_t a = base;
        for (const std::uint32_t w : code) {
            vm.mem().template store<std::uint32_t>(a, w);
            a += 4;
        }
    }

    /// 复位寄存器并设置好测试用的初值
    template <class VM>
    void reset(VM& vm, std::uint64_t pc) {
        vm.cpu()     = typename VM::cpu_t{};
        vm.regs().pc = static_cast<decltype(vm.regs().pc)>(pc);
        vm.regs().x.st(1, 0x40000000u); // 循环计数，够跑到步数上限
        vm.regs().x.st(5, 1);
        vm.regs().x.st(6, 0);
        vm.regs().x.st(7, static_cast<std::uint32_t>(data_base));
        vm.regs().x.st(9, 0x12345678u);
    }

    Timing bench_program(const char*                       name,
                         const std::vector<std::uint32_t>& code,
                         std::uint64_t                     steps,
                         int                               rounds) {
        vm_t vm(mem_size);
        load(vm, code_base, code);
        reset(vm, code_base);

        const Timing t = measure(steps, rounds, [&](std::uint64_t n) {
            reset(vm, code_base);
            for (std::uint64_t i = 0; i < n; ++i) {
                if (cvm2::trap_ptr t = vm.step()) {
                    if (const auto* e = std::get_if<cvm2::illegal_instruction>(t.get()))
                        std::printf("  [%s] 非法指令 %08x @ pc=%05llx\n", name, e->inst,
                                    static_cast<unsigned long long>(vm.pc()));
                    break;
                }
            }
        });
        g_sink += vm.regs().x.ld(5);
        report(name, t);
        return t;
    }

    // ----------------------------------------------------------- 微基准

    /// 只取指：命中同一地址，测 fetch 本身的成本
    Timing bench_fetch(vm_t& vm, std::uint64_t ops, int rounds) {
        std::uint64_t acc = 0;
        const Timing  t   = measure(ops, rounds, [&](std::uint64_t n) {
            acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += ci::fetch<vm_t::cpu_t::compressed>(
                           vm.mem(), code_base + static_cast<std::uint64_t>(i & 15) * 4)
                           .inst;
                keep(acc);
            }
        });
        g_sink += acc;
        return t;
    }

    /// 只查表：用运行时的指令字，避免被常量折叠
    Timing bench_lookup(const std::vector<std::uint32_t>& mix, std::uint64_t ops, int rounds) {
        const auto&   tab = vm_t::cpu_t::inst_map;
        std::uint64_t acc = 0;
        const Timing  t   = measure(ops, rounds, [&](std::uint64_t n) {
            acc                    = 0;
            const std::uint32_t* p = mix.data();
            for (std::uint64_t i = 0; i < n; ++i) {
                acc += reinterpret_cast<std::uintptr_t>(ci::lookup(tab, p[i & 15])) != 0 ? 1u : 0u;
                keep(acc);
            }
        });
        g_sink += acc;
        return t;
    }

    /// 取指变体：一次读 4 字节，再用低两位判长度（32 位指令只读一次内存）
    Timing bench_fetch4(vm_t& vm, std::uint64_t ops, int rounds) {
        std::uint64_t acc = 0;
        const Timing  t   = measure(ops, rounds, [&](std::uint64_t n) {
            acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                const std::uint32_t w = vm.mem()
                                            .load<std::uint32_t>(
                                                code_base + static_cast<std::uint64_t>(i & 15) * 4)
                                            .value;
                acc += ci::is_compressed(w) ? (w & 0xFFFFu) : w;
                keep(acc);
            }
        });
        g_sink += acc;
        return t;
    }

    /// 查表变体：把 (op, funct3, funct7) 拍平成一张 32K 的单层表，只有一次加载
    Timing bench_lookup_flat(const std::vector<ci::handler_fn<regs_t, mem_t, io_t>>& flat,
                             const std::vector<std::uint32_t>&          mix,
                             std::uint64_t                              ops,
                             int                                        rounds) {
        std::uint64_t acc = 0;
        const Timing  t   = measure(ops, rounds, [&](std::uint64_t n) {
            acc                    = 0;
            const std::uint32_t* p = mix.data();
            for (std::uint64_t i = 0; i < n; ++i) {
                const std::uint32_t w = p[i & 15];
                const std::uint32_t k =
                    (ci::opcode_of(w) << 10) | (ci::funct3_of(w) << 7) | ci::funct7_of(w);
                acc += reinterpret_cast<std::uintptr_t>(flat[k]) != 0 ? 1u : 0u;
                keep(acc);
            }
        });
        g_sink += acc;
        return t;
    }

    /// 直接调用处理器（编译期可见，可内联），用来隔离函数指针调用的成本
    Timing bench_handler_inline(vm_t& vm, const std::vector<std::uint32_t>& mix, std::uint64_t ops, int rounds) {
        const Timing t = measure(ops, rounds, [&](std::uint64_t n) {
            regs_t&              r = vm.regs();
            mem_t&               m = vm.mem();
            io_t&                o = vm.io();
            const std::uint32_t* p = mix.data();
            for (std::uint64_t i = 0; i < n; ++i) {
                ci::thunk<regs_t, mem_t, io_t, ci::rv32i::add>(r, m, o, p[i & 15]);
                keep(r.pc);
            }
        });
        g_sink += vm.regs().x.ld(5);
        return t;
    }

    /// 只执行：按处理器类型分别测，把「调用开销」与「解码 + 执行」分开
    template <class Func>
    Timing bench_handler_of(vm_t& vm, const std::vector<std::uint32_t>& mix, std::uint64_t ops, int rounds) {
        const ci::handler_fn<regs_t, mem_t, io_t> fn = &ci::thunk<regs_t, mem_t, io_t, Func>;
        const Timing                 t  = measure(ops, rounds, [&](std::uint64_t n) {
            regs_t&              r = vm.regs();
            mem_t&               m = vm.mem();
            io_t&                o = vm.io();
            const std::uint32_t* p = mix.data();
            for (std::uint64_t i = 0; i < n; ++i) {
                fn(r, m, o, p[i & 15]);
                keep(r.pc);
            }
        });
        g_sink += vm.regs().x.ld(5);
        return t;
    }

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    /// 每轮步数按「一轮不少于半秒」定。这是够热的下限；再往上加不会更稳——
    /// 轮间跳动多半来自宿主调度，不是窗口长度，加长只换来更慢的整套
    // Keep routine CTest runs short while retaining three timed samples per case.
    constexpr std::uint64_t steps  = 500'000;
    constexpr int           rounds = 3;

    std::printf("=== cvm 指令吞吐基准（RV32I，1 MiB 内存，%llu 步/轮，取 %d 轮最好）===\n",
                static_cast<unsigned long long>(steps),
                rounds);
    std::printf("编译器：%s\n\n", COMPILER_TAG);

    std::printf("-- 完整单步（vm::step：取指 → 查表 → 处理器）--\n");
    bench_program("纯 ALU（10 条/圈）", prog_alu(), steps, rounds);
    bench_program("访存（9 条/圈）", prog_mem(), steps, rounds);
    bench_program("分支（8 条/圈）", prog_branch(), steps, rounds);
    bench_program("混合（8 条/圈）", prog_mixed(), steps, rounds);

    // 与 test/qemu_ref.sh 的程序逐条对应，两侧使用相同步数
    std::printf("\n-- 与 QEMU 同构的参照循环（n×addi + 计数 + bnez）--\n");
    bench_program("  5 条/圈", prog_qemu_loop(3), steps, rounds);
    bench_program("  10 条/圈", prog_qemu_loop(8), steps, rounds);

    std::printf("\n-- 代码规模对取指的影响（同样是一条 addi 直线块）--\n");
    bench_program("  256 B 循环体（L1 内）", prog_body(64), steps, rounds);
    bench_program("  4 KiB 循环体（L1 内）", prog_body(1024), steps, rounds);
    bench_program("  64 KiB 循环体（超 L1i）", prog_body(16384), steps / 4, rounds);

    std::printf("\n-- 分段拆解（同一条 add 指令反复执行）--\n");
    vm_t                       vm(mem_size);
    std::vector<std::uint32_t> mix(16, add(5, 6, 7));
    load(vm, code_base, mix);
    reset(vm, code_base);

    // 由现成的两级表展开成单层表，展开过程不计时
    const auto&                         tab = vm_t::cpu_t::inst_map;
    std::vector<ci::handler_fn<regs_t, mem_t, io_t>> flat(32768, nullptr);
    for (std::uint32_t op = 0; op < 32; ++op)
        for (std::uint32_t f3 = 0; f3 < 8; ++f3)
            for (std::uint32_t f7 = 0; f7 < 128; ++f7) {
                const std::uint32_t inst          = ((op << 2) | 0x3u) | (f3 << 12) | (f7 << 25);
                flat[(op << 10) | (f3 << 7) | f7] = ci::lookup(tab, inst);
            }

    const Timing tf     = bench_fetch(vm, steps, rounds);
    const Timing tf4    = bench_fetch4(vm, steps, rounds);
    const Timing tflat  = bench_lookup_flat(flat, mix, steps, rounds);
    const Timing tl     = bench_lookup(mix, steps, rounds);
    const Timing th     = bench_handler_of<ci::rv32i::add>(vm, mix, steps, rounds);
    const Timing tfence = bench_handler_of<ci::rv32i::fence>(vm, mix, steps, rounds);
    const Timing tlw    = bench_handler_of<ci::rv32i::lw>(vm, mix, steps, rounds);
    const Timing thi    = bench_handler_inline(vm, mix, steps, rounds);
    // 每步复位 pc：三段测的都是同一条 add，口径一致
    const Timing tfull = measure(steps, rounds, [&](std::uint64_t n) {
        for (std::uint64_t i = 0; i < n; ++i) {
            vm.regs().pc = static_cast<std::uint32_t>(code_base);
            vm.step();
        }
    });

    report("① 只取指 fetch（两段）", tf);
    report("①' 只取指 fetch（一次读 4B）", tf4);
    report("② 只查表 lookup（两级）", tl);
    report("②' 只查表 lookup（单层 32K）", tflat);
    report("③  handler add（指针调用）", th);
    report("③' handler add（直接调用）", thi);
    report("③\" handler fence（只推 pc）", tfence);
    report("③\" handler lw（含访存）", tlw);
    report("④ 完整 step", tfull);

    const double ns    = 1e9 / static_cast<double>(steps);
    const double sum   = tf.seconds + tl.seconds + th.seconds;
    const double saved = (tf.seconds - tf4.seconds) + (tl.seconds - tflat.seconds);
    std::printf("\n三段相加 %.2f ns/op，完整单步 %.2f ns/op，差 %.2f ns（外层调用开销）\n",
                sum * ns,
                tfull.seconds * ns,
                (tfull.seconds - sum) * ns);
    std::printf("若同时换用「一次读 4B 取指」与「单层表」，单步可降到约 %.2f ns/op（%.0f Mop/s）\n",
                (tfull.seconds - saved) * ns,
                1.0 / ((tfull.seconds - saved) * ns) * 1e3);

    std::printf("\n(sink=%llu)\n", static_cast<unsigned long long>(g_sink));
    return 0;
}
