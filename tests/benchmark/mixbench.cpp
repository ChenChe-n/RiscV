// 每步固定开销的分档拆解：同一段 ALU 程序，逐项打开特权级、定时器设备、
// 外部中断控制器与其余设备，看每一档各自吃掉多少吞吐。
// 单看总吞吐看不出该砍哪里，分档才能定位到具体那一段。
//
// 编译：g++ -std=c++23 -O2 -I include tests/benchmark/mixbench.cpp

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

namespace isa = cvm2::isa;
namespace enc = cvm2::detail::decode;

namespace {

    using clock_ = std::chrono::steady_clock;

    constexpr std::uint64_t mem_size  = 1u << 20;
    constexpr std::uint64_t code_base = 0x1000;
    constexpr std::uint64_t data_base = 0x8000;
    /// 每档计时窗口保持在 100ms 到 1s；慢主机可通过编译宏缩小步数。
#    ifdef CVM_MIXBENCH_STEPS
    constexpr std::uint64_t steps = CVM_MIXBENCH_STEPS;
#    else
    constexpr std::uint64_t steps = 80'000'000;
#    endif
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
        // 分页档的 satp 与当前特权级都存在寄存器组里，整组清零会把它们一并抹掉，
        // 循环第一轮就退回机器模式、翻译随之关掉。所以只清执行状态，留住控制状态
        if constexpr (requires { vm.regs().csr; }) {
            const auto csr = vm.regs().csr;
            vm.cpu()       = typename VM::cpu_t{};
            vm.regs().csr  = csr;
        } else {
            vm.cpu() = typename VM::cpu_t{};
        }
        vm.regs().pc = static_cast<decltype(vm.regs().pc)>(code_base);
        vm.regs().x.st(1, 0x40000000u);
        vm.regs().x.st(5, 1);
        vm.regs().x.st(6, 0);
        vm.regs().x.st(7, static_cast<std::uint32_t>(data_base));
        vm.regs().x.st(9, 0x12345678u);
    }

    // ------------------------------------------------- Sv39 那一档的夹具

    /// 页表与返回指令放在内存顶端，避开代码与数据
    constexpr std::uint64_t pt_root   = 0x0F0'000;
    constexpr std::uint64_t pt_mid    = 0x0E0'000;
    constexpr std::uint64_t pt_leaf   = 0x0D0'000;
    constexpr std::uint64_t mret_site = 0x0C0'000;

    /// 4 KiB 恒等映射覆盖整段内存：根表与中间表各只填第 0 格，叶表逐页填。
    /// 恒等映射让「虚拟地址等于物理地址」，客户机程序不必知道自己被翻译过
    template <class VM>
    void build_identity_map(VM& vm) {
        constexpr std::uint64_t v = 1, r = 2, w = 4, x = 8, a = 1ull << 6, d = 1ull << 7;
        const auto              pte = [](std::uint64_t pa, std::uint64_t flags) {
            return ((pa >> 12) << 10) | flags;
        };
        vm.mem().template store<std::uint64_t>(pt_root, pte(pt_mid, v));
        vm.mem().template store<std::uint64_t>(pt_mid, pte(pt_leaf, v));
        for (std::uint64_t i = 0; i < mem_size / 4096; ++i)
            vm.mem().template store<std::uint64_t>(pt_leaf + i * 8,
                                                   pte(i * 4096, v | r | w | x | a | d));
    }

    /// 进监督模式并开分页。启用 S 之后每次访存都要被条目放行，
    /// 所以先把整段物理空间放出来——不放，第一条指令就拦下
    template <class VM>
    void enter_paged(VM& vm) {
        auto& pmp = vm.mem().pmp();
        pmp.set_addr(0, ((mem_size / 2) - 1) >> 2); // NAPOT：基址 0，长度一整段
        pmp.set_cfg(0, 0x1F);                       // r | w | x | napot

        build_identity_map(vm);
        const std::uint32_t j_self = 0x0000'006Fu;
        vm.mem().template store<std::uint32_t>(mret_site + 0x1000, j_self);
        const std::uint32_t mret = 0x3020'0073u;
        vm.mem().template store<std::uint32_t>(mret_site, mret);

        namespace ca = cvm2::detail::reg::csr_addr;
        auto*      cs = &vm.regs().csr;
        cs->write(ca::mtvec, mret_site + 0x1000); // 陷入即死循环：正常路径不该走到
        cs->write(ca::mepc, code_base);
        cs->write(ca::mstatus, 1ull << 11);       // MPP = 监督模式
        cs->write(ca::satp, (8ull << 60) | (pt_root >> 12));
        vm.regs().pc = static_cast<decltype(vm.regs().pc)>(mret_site);
        vm.step(); // 返回监督模式，翻译上下文一并下发
    }

    struct Result {
        const char* name;
        double      mops;
    };

    /// Paged 为真时进监督模式并开分页再跑。分页这一档与不分页那一档跑的是
    /// 同一段程序、同一个循环次数：两行相减就是「翻译与保护判定」的净成本，
    /// 而同一档在两次构建之间对比，量的是取指快路径本身
    template <bool Paged, class... Ext>
    Result run(const char* name) {
        using VM = cvm2::test_vm<Ext...>;
        VM vm(mem_size);
        load(vm, prog_alu());
        if constexpr (Paged)
            enter_paged(vm);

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
    const Result base = run<false, isa::rv64i>("无特权 无设备");
    const Result priv =
        run<false, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u>("+特权级（无设备）");
    const Result page = run<true, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::sv39>(
        "+Sv39 分页（恒等映射）");
    const Result tm = run<false, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                          isa::vio_mtime, isa::vio_mtimecmp>("+平台时基");
    const Result pl = run<false, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
                          isa::vio_mtimecmp, isa::vio_uart, isa::vio_msip, isa::vio_plic>(
        "+串口+软中断+PLIC");
    const Result full = run<false, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
                            isa::vio_mtimecmp, isa::vio_uart, isa::vio_msip, isa::vio_plic,
                            isa::vio_virtio_blk, isa::vio_virtio_rng>("+virtio 两件（全设备）");

    const Result noplic =
        run<false, isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::vio_mtime,
            isa::vio_mtimecmp, isa::vio_uart, isa::vio_msip, isa::vio_virtio_blk,
            isa::vio_virtio_rng>("全设备 无PLIC（直连）");

    const Result* all[] = {&base, &priv, &page, &tm, &pl, &full, &noplic};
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
