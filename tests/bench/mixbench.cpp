// 每步固定开销的分档拆解：同一段 ALU 程序，逐项打开特权级、定时器设备、
// 外部中断控制器与其余设备，看每一档各自吃掉多少吞吐。
// 单看总吞吐看不出该砍哪里，分档才能定位到具体那一段。
//
// 编译：g++ -std=c++23 -O2 -I include tests/bench/mixbench.cpp

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "cvm/cvm.hpp"

namespace isa = cvm::isa;
namespace enc = cvm::detail::decode;

namespace {

    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x8000;
    /// 每档步数与计时轮数。下限不是「算得准不准」，而是「够不够热」：
    /// 第 1 次跑这段代码要付 icode 未进 L2、分支预测器未训练、宿主频率
    /// 还没爬到稳态三笔账。2000 万步（一轮约 0.15 秒）实测能给出三成以上的
    /// 假差异——不是代码变了，是计时窗口落在了冷态里
    constexpr std::uint64_t steps  = 200'000'000;
    constexpr int           rounds = 3;
    /// 预热步数：不计时，只把上面那三笔账付掉
    constexpr std::uint64_t warmup = steps / 4;

    std::uint64_t g_sink = 0;

    /// 编译器屏障：阻止把整段循环归约成一条算式。不生成指令
    template <class T>
    inline void keep(T& v) {
#if defined(__GNUC__) || defined(__clang__)
        asm volatile("" : "+r"(v));
#else
        // 没有空内联汇编时退回一次 volatile 读：让编译器看得见这个值被外部用掉，
        // 循环也就归约不掉了
        const volatile T* sink = &v;
        (void)*sink;
#endif
    }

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

    /// 与 isabench 逐条相同的 10 条/圈，纯寄存器运算，不碰内存也不碰设备
    std::vector<std::uint32_t> prog_alu() {
        return {
            addi(5, 5, 1), add(6, 6, 7), xr(8, 6, 9), andi(10, 8, 255),
            slli(11, 10, 2), srli(12, 11, 1), orr(13, 12, 6), sub(14, 13, 5),
            addi(1, 1, -1), bne(1, 0, -36),
        };
    }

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

    struct Result {
        const char* name;
        double      mops;
    };

    template <class... Ext>
    Result run(const char* name) {
        using VM = cvm::vm<Ext...>;
        VM vm(mem_size);
        load(vm, prog_alu());

        // 比较值设成永不匹配。初始 0 会让每一次定时器采样都置起 mtip，
        // 而中断的频率由宿主墙钟决定——跑得快的轮次墙钟更短、中断更少、
        // 于是更快，形成正反馈。分档要测的是采样本身的固定开销，不是
        // 中断频率，所以先把这路输入按死
        if constexpr (requires { vm.io().mtimecmp; })
            vm.io().mtimecmp = ~std::uint64_t{0};

        // 预热不计时。取 min 只能保证「有一轮是热的」，显式预热之后
        // 三轮都在同一状态，轮间离散度小一个量级
        reset(vm);
        for (std::uint64_t i = 0; i < warmup; ++i)
            vm.step();

        double best = 1e18;
        for (int r = 0; r < rounds; ++r) {
            reset(vm);
            const auto t0 = clock_::now();
            for (std::uint64_t i = 0; i < steps; ++i)
                vm.step();
            const auto t1 = clock_::now();
            best          = std::min(best, std::chrono::duration<double>(t1 - t0).count());
            std::uint64_t acc = vm.regs().x.ld(5);
            keep(acc);
            g_sink += acc;
        }
        const double ns = best * 1e9 / static_cast<double>(steps);
        return {name, 1e9 / ns / 1e6};
    }

} // namespace

int main() {
    const Result base = run<isa::rv64i>("无特权 无设备");
    const Result priv = run<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u>("+特权级（无设备）");
    const Result tm   = run<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
                           isa::vio_mtimecmp>("+平台时基");
    const Result pl   = run<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
                           isa::vio_mtimecmp, isa::vio_uart, isa::vio_msip, isa::vio_plic>(
        "+串口+软中断+PLIC");
    const Result full = run<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
                            isa::vio_mtimecmp, isa::vio_uart, isa::vio_msip, isa::vio_plic,
                            isa::vio_virtio_blk, isa::vio_virtio_rng>("+virtio 两件（全设备）");

    const Result noplic =
        run<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime, isa::vio_mtimecmp,
            isa::vio_uart, isa::vio_msip, isa::vio_virtio_blk, isa::vio_virtio_rng>(
            "全设备 无PLIC（直连）");

    const Result* all[] = {&base, &priv, &tm, &pl, &full, &noplic};
    std::printf("%-24s %10s %10s %10s\n", "配置", "Mops", "相对上档", "相对基线");
    const Result* prev = &base;
    for (const Result* r : all) {
        std::printf("%-24s %10.3f %+9.1f%% %+9.1f%%\n", r->name, r->mops,
                    100.0 * (r->mops / prev->mops - 1.0), 100.0 * (r->mops / base.mops - 1.0));
        prev = r;
    }
    std::printf("sink=%llu\n", static_cast<unsigned long long>(g_sink));
    return 0;
}
