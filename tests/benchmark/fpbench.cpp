// 浮点吞吐基准：单双精度两条路径的单步成本，并把浮点标志存取这一固定开销单独量出来。
//
// 编译：g++ -std=c++23 -O2 -I include test/fpbench.cpp

#include <algorithm>
#include <bit>
#include <cfenv>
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
    namespace isa = cvm2::isa;

    using vm32_t = cvm2::test_vm<isa::rv32i, isa::f, isa::zicsr>;
    using vm64_t = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::zicsr>;
    using vmv_t  = cvm2::test_vm<isa::rv64i, isa::f, isa::d, isa::v>;
    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x8000;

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
    constexpr std::uint32_t s_type(std::uint8_t opcode,
                                   std::uint8_t funct3,
                                   std::uint8_t rs1,
                                   std::uint8_t rs2,
                                   std::int32_t imm) {
        return enc::S::encode(opcode, funct3, rs1, rs2, imm);
    }

    constexpr std::uint32_t addi(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x13, rd, 0x0, rs1, imm);
    }
    constexpr std::uint32_t add(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        return r_type(0x33, rd, 0x0, rs1, rs2, 0x00);
    }
    constexpr std::uint32_t bne(std::uint8_t rs1, std::uint8_t rs2, std::int32_t imm) {
        return enc::B::encode(0x63, 0x1, rs1, rs2, imm);
    }

    /// F：opcode 0x53，funct3 是 rm；D 只换 fmt（funct7 低两位）
    constexpr std::uint32_t op_fp(std::uint8_t rd,
                                  std::uint8_t rs1,
                                  std::uint8_t rs2,
                                  std::uint8_t funct7,
                                  std::uint8_t fmt,
                                  std::uint8_t rm = 0) {
        return r_type(0x53, rd, rm, rs1, rs2, static_cast<std::uint8_t>(funct7 | fmt));
    }
    constexpr std::uint32_t fadd_s(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, rs2, 0x00, 0x0, rm);
    }
    constexpr std::uint32_t fmul_s(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, rs2, 0x08, 0x0, rm);
    }
    constexpr std::uint32_t fdiv_s(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, rs2, 0x0C, 0x0, rm);
    }
    constexpr std::uint32_t fsqrt_s(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, 0, 0x2C, 0x0, rm);
    }
    constexpr std::uint32_t fadd_d(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, rs2, 0x00, 0x1, rm);
    }
    constexpr std::uint32_t fdiv_d(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, rs2, 0x0C, 0x1, rm);
    }
    /// fcvt.s.w / fcvt.d.l 一类：rs2 选源格式
    constexpr std::uint32_t fcvt_s_w(std::uint8_t rd, std::uint8_t rs1, std::uint8_t rm = 0) {
        return op_fp(rd, rs1, 0x0, 0x60, 0x0, rm); // 源为 W
    }
    constexpr std::uint32_t fmv_x_w(std::uint8_t rd, std::uint8_t rs1) {
        return op_fp(rd, rs1, 0, 0x70, 0x0);
    }
    /// 融合乘加：R4 的 inst[31:25] 就是 rs3[4:0]||fmt[1:0]，直接塞进 funct7
    constexpr std::uint32_t fmadd_s(std::uint8_t rd,
                                    std::uint8_t rs1,
                                    std::uint8_t rs2,
                                    std::uint8_t rs3,
                                    std::uint8_t rm = 0) {
        return r_type(0x43, rd, rm, rs1, rs2, static_cast<std::uint8_t>((rs3 << 2) | 0x0));
    }
    constexpr std::uint32_t flw(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x07, rd, 0x2, rs1, imm);
    }
    constexpr std::uint32_t fsw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return s_type(0x27, 0x2, rs1, rs2, imm);
    }
    constexpr std::uint32_t fld(std::uint8_t rd, std::uint8_t rs1, std::int32_t imm) {
        return i_type(0x07, rd, 0x3, rs1, imm);
    }

    // ------------------------------------------------------------ 测试程序

    /// 把一段循环体补上「计数 + 回跳」，凑成完整循环
    std::vector<std::uint32_t> loop_of(std::vector<std::uint32_t> body) {
        body.push_back(addi(1, 1, -1));
        body.push_back(bne(1, 0, -4 * static_cast<std::int32_t>(body.size())));
        return body;
    }

    std::vector<std::uint32_t> prog_fadd_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fadd_s(5, 6, 7));
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fmul_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fmul_s(5, 6, 7));
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fdiv_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fdiv_s(5, 6, 7));
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fsqrt_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fsqrt_s(5, 6));
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fmadd_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fmadd_s(5, 6, 7, 4));
        return loop_of(v);
    }
    /// Non-default guest rounding exercises the SoftFloat RUP path.
    std::vector<std::uint32_t> prog_fadd_s_rup() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fadd_s(5, 6, 7, 3));
        return loop_of(v);
    }
    /// 访存：4 条 flw + 4 条 fsw
    std::vector<std::uint32_t> prog_fmem_s() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 4; ++i) {
            v.push_back(flw(5, 7, i * 4));
            v.push_back(fsw(5, 7, 16 + i * 4));
        }
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fadd_d() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fadd_d(5, 6, 7));
        return loop_of(v);
    }
    std::vector<std::uint32_t> prog_fdiv_d() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(fdiv_d(5, 6, 7));
        return loop_of(v);
    }
    /// 整数对照：与 prog_alu 同规模的 8 条 add
    std::vector<std::uint32_t> prog_add() {
        std::vector<std::uint32_t> v;
        for (int i = 0; i < 8; ++i)
            v.push_back(add(5, 6, 7));
        return loop_of(v);
    }

    // ------------------------------------------------------------ 计时框架

    struct Timing {
        double        seconds = 0;
        std::uint64_t ops     = 0;
    };

    template <class T>
    inline void keep(T& v) {
#if defined(__GNUC__)
        asm volatile("" : "+r"(v));
#else
        (void)v;
#endif
    }

    /// 计时：先不计时跑四分之一的工作量，把「icode 未进 L2、分支预测器未训练、
    /// 宿主频率还没爬到稳态」这三笔账付掉，再取 rounds 轮最好。
    ///
    /// The fenv comparison below is a host-only baseline; guest F/D operations use
    /// SoftFloat. The callback runs identical work during warm-up and measurement.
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
        std::printf("%-30s %10.2f Mop/s %8.2f ns/op\n", name, mops, nsop);
    }

    template <class VM>
    void load_code(VM& vm, std::uint64_t base, const std::vector<std::uint32_t>& code) {
        std::uint64_t a = base;
        for (const std::uint32_t w : code) {
            vm.mem().template store<std::uint32_t>(a, w);
            a += 4;
        }
    }

    /// 只复位整数侧（pc / 计数器 / 访存基址）
    template <class VM>
    void reset_x(VM& vm, std::uint64_t pc) {
        vm.cpu()     = typename VM::cpu_t{};
        vm.regs().pc = static_cast<std::uint32_t>(pc);
        vm.regs().x.st(1, 0x40000000u);
        vm.regs().x.st(7, static_cast<std::uint32_t>(data_base));
    }

    /// 再放好单精度操作数（必须按 NaN-box 存，否则读出来是规范 NaN）
    template <class VM>
    void reset_f32(VM& vm, std::uint64_t pc) {
        reset_x(vm, pc);
        ci::f::fp::value<32>::store_bits(vm.regs().f, 4, 0x3FC0'0000u); // 1.5
        ci::f::fp::value<32>::store_bits(vm.regs().f, 6, 0x3F80'0000u); // 1.0
        ci::f::fp::value<32>::store_bits(vm.regs().f, 7, 0x4000'0000u); // 2.0
        vm.mem().template store<std::uint32_t>(static_cast<std::uint64_t>(data_base), 0x3F80'0000u);
    }

    template <class VM>
    void reset_f64(VM& vm, std::uint64_t pc) {
        reset_x(vm, pc);
        ci::f::fp::value<64>::store_bits(vm.regs().f, 4, 0x3FF8'0000'0000'0000ull); // 1.5
        ci::f::fp::value<64>::store_bits(vm.regs().f, 6, 0x3FF0'0000'0000'0000ull); // 1.0
        ci::f::fp::value<64>::store_bits(vm.regs().f, 7, 0x4000'0000'0000'0000ull); // 2.0
    }

    /// 跑一整段循环，计时口径是「每条指令」
    template <class VM, class Reset>
    Timing bench_loop(const char* name, VM& vm, const std::vector<std::uint32_t>& code, Reset reset,
                      std::uint64_t steps, int rounds) {
        load_code(vm, code_base, code);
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

    /// 只调处理器：绕开取指与查表，把「解码 + 执行」单独量出来
    template <class VM, class Func, class Reset>
    Timing bench_handler(VM& vm, std::uint32_t inst, Reset reset, std::uint64_t ops, int rounds) {
        reset(vm, code_base);
        const ci::handler_fn<typename VM::regs_t, typename VM::memory_t, typename VM::vio_t> fn =
            &ci::thunk<typename VM::regs_t, typename VM::memory_t, typename VM::vio_t, Func>;
        const Timing t = measure(ops, rounds, [&](std::uint64_t n) {
            typename VM::regs_t& r = vm.regs();
            typename VM::memory_t& m = vm.mem();
            typename VM::vio_t&  o = vm.io();
            for (std::uint64_t i = 0; i < n; ++i)
                fn(r, m, o, inst);
        });
        g_sink += vm.regs().f.ld(5);
        return t;
    }

    template <class VM, class Func, class Reset>
    Timing bench_vector_handler(VM& vm, std::uint32_t inst, Reset reset, std::uint64_t calls,
                                std::uint64_t lanes, unsigned eew, int rounds) {
        reset(vm, code_base);
        const ci::handler_fn<typename VM::regs_t, typename VM::memory_t, typename VM::vio_t> fn =
            &ci::thunk<typename VM::regs_t, typename VM::memory_t, typename VM::vio_t, Func>;
        const Timing t = measure(calls, rounds, [&](std::uint64_t n) {
            typename VM::regs_t& r = vm.regs();
            typename VM::memory_t& m = vm.mem();
            typename VM::vio_t&  o = vm.io();
            for (std::uint64_t i = 0; i < n; ++i)
                fn(r, m, o, inst);
        });
        g_sink += cvm2::detail::exec::vector::element(vm.regs().v, 4, 0, eew);
        return {t.seconds, t.ops * lanes};
    }

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // Keep this CTest microbenchmark below one second; long-run throughput is measured separately.
    constexpr std::uint64_t steps  = 200'000;
    constexpr std::uint64_t fenv_steps = 40'000;
    constexpr int           rounds = 1;

    std::printf("=== cvm 浮点吞吐基准（1 MiB 内存，%llu 步/轮，取 %d 轮最好）===\n",
                static_cast<unsigned long long>(steps), rounds);
    std::printf("编译器：%s\n\n", COMPILER_TAG);

    vm32_t vm32(mem_size);
    vm64_t vm64(mem_size);

    std::printf("-- 完整单步（RV32IF：取指 → 查表 → 处理器）--\n");
    const Timing t_add    = bench_loop("整数 add（对照，10 条/圈）", vm32, prog_add(), reset_x<vm32_t>, steps, rounds);
    const Timing t_fadd   = bench_loop("fadd.s（10 条/圈）", vm32, prog_fadd_s(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_fmul   = bench_loop("fmul.s（10 条/圈）", vm32, prog_fmul_s(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_fdiv   = bench_loop("fdiv.s（10 条/圈）", vm32, prog_fdiv_s(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_fsqrt  = bench_loop("fsqrt.s（10 条/圈）", vm32, prog_fsqrt_s(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_fmadd  = bench_loop("fmadd.s（10 条/圈）", vm32, prog_fmadd_s(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_frup   = bench_loop("fadd.s rup（10 条/圈）", vm32, prog_fadd_s_rup(), reset_f32<vm32_t>, steps, rounds);
    const Timing t_fmem   = bench_loop("flw/fsw 各半（10 条/圈）", vm32, prog_fmem_s(), reset_f32<vm32_t>, steps, rounds);

    std::printf("\n-- 完整单步（RV64IFD）--\n");
    const Timing t_faddd = bench_loop("fadd.d（10 条/圈）", vm64, prog_fadd_d(), reset_f64<vm64_t>, steps, rounds);
    const Timing t_fdivd = bench_loop("fdiv.d（10 条/圈）", vm64, prog_fdiv_d(), reset_f64<vm64_t>, steps, rounds);

    std::printf("\n-- 只调处理器（绕开取指与查表）--\n");
    report("add（整数对照）", bench_handler<vm32_t, ci::rv32i::add>(vm32, add(5, 6, 7), reset_x<vm32_t>, steps, rounds));
    report("fadd.s", bench_handler<vm32_t, ci::f::fadd_s>(vm32, fadd_s(5, 6, 7), reset_f32<vm32_t>, steps, rounds));
    report("fmul.s", bench_handler<vm32_t, ci::f::fmul_s>(vm32, fmul_s(5, 6, 7), reset_f32<vm32_t>, steps, rounds));
    report("fdiv.s", bench_handler<vm32_t, ci::f::fdiv_s>(vm32, fdiv_s(5, 6, 7), reset_f32<vm32_t>, steps, rounds));
    report("fsqrt.s", bench_handler<vm32_t, ci::f::fsqrt_s>(vm32, fsqrt_s(5, 6), reset_f32<vm32_t>, steps, rounds));
    report("fmadd.s", bench_handler<vm32_t, ci::f::fmadd_s>(vm32, fmadd_s(5, 6, 7, 4), reset_f32<vm32_t>, steps, rounds));
    report("fadd.s rup", bench_handler<vm32_t, ci::f::fadd_s>(vm32, fadd_s(5, 6, 7, 3), reset_f32<vm32_t>, steps, rounds));
    report("fcvt.s.w", bench_handler<vm32_t, ci::f::fcvt_from_int_s>(vm32, fcvt_s_w(5, 6), reset_f32<vm32_t>, steps, rounds));
    report("fmv.x.w", bench_handler<vm32_t, ci::f::fmv_x_w>(vm32, fmv_x_w(5, 6), reset_f32<vm32_t>, steps, rounds));
    report("flw", bench_handler<vm32_t, ci::f::flw>(vm32, flw(5, 7, 0), reset_f32<vm32_t>, steps, rounds));
    report("fsw", bench_handler<vm32_t, ci::f::fsw>(vm32, fsw(5, 7, 0), reset_f32<vm32_t>, steps, rounds));
    report("fadd.d", bench_handler<vm64_t, ci::d::fadd_d>(vm64, fadd_d(5, 6, 7), reset_f64<vm64_t>, steps, rounds));
    report("fdiv.d", bench_handler<vm64_t, ci::d::fdiv_d>(vm64, fdiv_d(5, 6, 7), reset_f64<vm64_t>, steps, rounds));
    report("fld", bench_handler<vm64_t, ci::d::fld>(vm64, fld(5, 7, 0), reset_f64<vm64_t>, steps, rounds));

    std::printf("\n-- Vector FP handler (lane throughput) --\n");
    vmv_t vmv(mem_size);
    const auto reset_vf = [](vmv_t& m, std::uint64_t pc) {
        reset_x(m, pc);
        m.regs().v.csr.vtype = 2u << 3; // SEW=32, LMUL=1
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = 0;
        for (unsigned lane = 0; lane < 4; ++lane) {
            cvm2::detail::exec::vector::set_element(m.regs().v, 2, lane, 32, 0x3FC0'0000u);
            cvm2::detail::exec::vector::set_element(m.regs().v, 3, lane, 32, 0x4000'0000u);
        }
    };
    constexpr std::uint32_t vfadd_vv_inst = (1u << 25) | (2u << 20) | (3u << 15) | (1u << 12) |
                                             (4u << 7) | 0x57u;
    report("vfadd.vv e32 (4 lanes)",
           bench_vector_handler<vmv_t,
                                ci::vector_float::vf_arithmetic<ci::vector_float::arith_op::add,
                                                                ci::vector_float::arith_form::vv>>(
               vmv, vfadd_vv_inst, reset_vf, steps / 4, 4, 32, rounds));
    const auto reset_vd = [](vmv_t& m, std::uint64_t pc) {
        reset_x(m, pc);
        m.regs().v.csr.vtype = 3u << 3; // SEW=64, LMUL=1
        m.regs().v.csr.vl = 4;
        m.regs().v.csr.vstart = 0;
        m.regs().f.fcsr = 0;
        for (unsigned lane = 0; lane < 4; ++lane) {
            cvm2::detail::exec::vector::set_element(m.regs().v, 2, lane, 64,
                                                   0x3FF8'0000'0000'0000ull);
            cvm2::detail::exec::vector::set_element(m.regs().v, 3, lane, 64,
                                                   0x4000'0000'0000'0000ull);
        }
    };
    report("vfadd.vv e64 (4 lanes)",
           bench_vector_handler<vmv_t,
                                ci::vector_float::vf_arithmetic<ci::vector_float::arith_op::add,
                                                                ci::vector_float::arith_form::vv>>(
               vmv, vfadd_vv_inst, reset_vd, steps / 4, 4, 64, rounds));

    // Host-only fenv baseline; this is not part of the guest SoftFloat path.
    std::printf("\n-- fenv 固定开销（命中宿主管线，不含解释器）--\n");
    {
        float       a = 1.0f, b = 2.0f, c = 0.0f;
        std::uint64_t acc = 0;
        const Timing  bare = measure(fenv_steps, rounds, [&](std::uint64_t n) {
            acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                c = a * b;
                keep(c);
                acc += static_cast<std::uint32_t>(std::bit_cast<std::uint32_t>(c) & 1u);
            }
        });
        report("  单精度乘（裸，仅下限）", bare);
        const Timing fenced = measure(fenv_steps, rounds, [&](std::uint64_t n) {
            acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                std::feclearexcept(FE_ALL_EXCEPT);
                c = a * b;
                keep(c);
                acc += static_cast<std::uint32_t>(std::fetestexcept(FE_ALL_EXCEPT));
            }
        });
        report("  + feclearexcept/fetestexcept", fenced);
        const Timing rounded = measure(fenv_steps, rounds, [&](std::uint64_t n) {
            acc = 0;
            for (std::uint64_t i = 0; i < n; ++i) {
                const int saved = std::fegetround();
                std::fesetround(FE_UPWARD);
                std::feclearexcept(FE_ALL_EXCEPT);
                c = a * b;
                keep(c);
                acc += static_cast<std::uint32_t>(std::fetestexcept(FE_ALL_EXCEPT));
                std::fesetround(saved);
            }
        });
        report("  + 两次 fesetround", rounded);
        g_sink += acc;

        const double ns   = 1e9 / static_cast<double>(fenv_steps);
        const double base = bare.seconds * ns;
        std::printf("\nfenv 清/读各一次 = %.2f ns，两次 fesetround 再加 %.2f ns\n",
                    (fenced.seconds - bare.seconds) * ns, (rounded.seconds - fenced.seconds) * ns);
        std::printf("宿主单精度乘本身是 %.2f ns 量级（循环会被部分折叠，只作下限），"
                    "该段只用于测宿主 fenv 对照开销\n",
                    base);
    }

    std::printf("\n-- 与整数对照的差距（完整单步）--\n");
    const double ns = 1e9 / static_cast<double>(steps);
    std::printf("整数 10 条/圈 %.2f ns/op，fadd.s 10 条/圈 %.2f ns/op，每条多 %.2f ns\n",
                t_add.seconds * ns, t_fadd.seconds * ns, (t_fadd.seconds - t_add.seconds) * ns);
    std::printf("fdiv.s %.2f ns/op，fsqrt.s %.2f ns/op（宿主除/开方本身只占几点 ns）\n",
                t_fdiv.seconds * ns, t_fsqrt.seconds * ns);
    std::printf("fmul.s %.2f / fmadd.s %.2f / rup %.2f / 访存 %.2f ns/op\n", t_fmul.seconds * ns,
                t_fmadd.seconds * ns, t_frup.seconds * ns, t_fmem.seconds * ns);
    std::printf("fadd.d %.2f ns/op，fdiv.d %.2f ns/op\n", t_faddd.seconds * ns, t_fdivd.seconds * ns);

    std::printf("\n(sink=%llu)\n", static_cast<unsigned long long>(g_sink));
    return 0;
}
