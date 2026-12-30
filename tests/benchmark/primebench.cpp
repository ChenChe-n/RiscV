// 指令循环基准：同一段裸机程序（gcc -O2）在两种机器配置下各跑一遍。
//
// rv32i 是最小机器；rv64gc+usm 是完整机器（M/A/F/D/C + Zicsr + 三级特权）。
// 后者再拆两行：进监督模式但不开分页（量特权级自身的代价），
// 与 Sv39 四 KB 恒等映射（量翻译缓存命中路径的代价）。
//
// 正确性由宿主独立筛一遍判定：三份输出逐个比对，个数与每一个质数都要一致。
// ELF 装载走库侧的自动化接口，编译与停表循环是客户机测试骨架，不进库。
//
// 编译：g++ -std=c++23 -O2 -I include -I tests tests/benchmark/primebench.cpp

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"
#include "support/guest.hpp"

namespace {

    namespace isa = cvm2::isa;

    constexpr std::uint64_t kBase      = 0x8000'0000;
    constexpr std::uint64_t kMemSize   = 1ull << 26;      // 64 MiB；物理上界是 kBase + kMemSize
    constexpr std::uint64_t kMemLimit  = kBase + kMemSize;
    constexpr std::uint32_t kLimit     = 1u << 24;
    constexpr std::uint64_t kOutBase   = 0x8200'0000;
    constexpr std::uint64_t kCountSlot = 1'500'000;
    constexpr std::uint64_t kPtRoot    = 0x8110'0000;     // 页表区，避开筛缓冲
    constexpr std::uint64_t kTrapLoop  = 0x8120'0000;     // 陷入落点：死循环
    constexpr std::uint64_t kMretCode  = 0x8120'0010;
    constexpr std::uint64_t kMaxSteps  = 4'000'000'000ull;

    constexpr std::uint32_t kPteV = 1u << 0, kPteR = 1u << 1, kPteW = 1u << 2, kPteX = 1u << 3;
    constexpr std::uint32_t kPteA = 1u << 6, kPteD = 1u << 7;

    // ------------------------------------------------------- 宿主参考答案

    /// 独立筛一遍，作为三份客户机输出的比对基准
    std::vector<std::uint32_t> reference() {
        std::vector<std::uint8_t> sv(static_cast<std::size_t>(kLimit) + 1, 0);
        for (std::uint32_t p = 2; p * p <= kLimit; ++p)
            if (sv[p] == 0)
                for (std::uint64_t j = static_cast<std::uint64_t>(p) * p; j <= kLimit; j += p)
                    sv[j] = 1;
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 2; i <= kLimit; ++i)
            if (sv[i] == 0)
                out.push_back(i);
        return out;
    }

    template <class VM>
    void poke64(VM& m, std::uint64_t pa, std::uint64_t v) {
        if (auto e = m.mem().write(pa, &v, sizeof(v)))
            throw std::runtime_error("宿主写失败");
    }

    /// 4KB 恒等映射覆盖整段内存。叶项不带用户位：监督页；
    /// A/D 由软件置（Svade 语义），硬件只检查
    template <class VM>
    void build_identity_map(VM& m) {
        constexpr std::uint64_t kPteBranch = kPteV;
        constexpr std::uint64_t kPteLeaf   = kPteV | kPteR | kPteW | kPteX | kPteA | kPteD;
        constexpr std::uint64_t kL1        = kPtRoot + 0x1000;
        constexpr std::uint64_t kL0        = kPtRoot + 0x2000; // 每张叶表 4KB，共 32 张
        constexpr unsigned      kMid       = 512;               // 一张中间表覆盖 1GB

        const auto pte_of = [](std::uint64_t next_pa, std::uint64_t flags) {
            return ((next_pa >> 12) << 10) | flags;
        };
        poke64(m, kPtRoot + 8 * 2, pte_of(kL1, kPteBranch)); // 64MB 全落在 vpn2=2 那一格
        constexpr unsigned kMids = static_cast<unsigned>(kMemSize / (2ull << 20));
        for (unsigned k = 0; k < kMids; ++k)
            poke64(m, kL1 + 8 * k, pte_of(kL0 + 0x1000 * k, kPteBranch));
        for (unsigned k = 0; k < kMids; ++k)
            for (unsigned j = 0; j < kMid; ++j) {
                const std::uint64_t pa = kBase + (static_cast<std::uint64_t>(k) * kMid + j) * 0x1000;
                poke64(m, kL0 + 0x1000 * k + 8 * j, pte_of(pa, kPteLeaf));
            }
    }

    template <class VM>
    std::vector<std::uint32_t> read_output(VM& m) {
        std::vector<std::uint32_t> got(static_cast<std::size_t>(kCountSlot) + 1);
        if (auto e = m.mem().read(kOutBase, got.data(), got.size() * sizeof(std::uint32_t)))
            throw std::runtime_error("读输出区失败");
        return got;
    }

    template <class VM>
    void check_output(VM& m, const std::vector<std::uint32_t>& ref, const char* name) {
        const auto got = read_output(m);
        if (got[kCountSlot] != ref.size())
            throw std::runtime_error(std::string(name) + " 的质数个数不对：得到 " +
                                     std::to_string(got[kCountSlot]) + "，应为 " +
                                     std::to_string(ref.size()));
        for (std::size_t i = 0; i < ref.size(); ++i)
            if (got[i] != ref[i])
                throw std::runtime_error(std::string(name) + " 第 " + std::to_string(i) +
                                         " 个质数不一致");
    }

    /// 库侧装载：段与 pc 一次到位，返回镜像只为拿停表点
    template <class VM>
    cvm2::load::image load(VM& m, const std::string& path) {
        cvm2::load::loaded r = cvm2::load::load_vm(cvm2::raw_vm(m), path);
        if (r.err.state != cvm2::load::load_fault::kind::none)
            throw std::runtime_error("装载失败：" + path);
        return std::move(r.img);
    }

    // ---------------------------------------------------------------- 运行

    struct Outcome {
        const char*   name  = "";
        std::uint64_t steps = 0;
        double        sec   = 0;
        std::string   err;
    };

    Outcome finish(const char* name, guest::run_result r) {
        return {name, r.steps, r.sec, std::move(r.err)};
    }

    Outcome run_rv32(const std::string& path) {
        using vm_t = cvm2::test_vm<isa::rv32i>;
        vm_t m{kMemLimit};
        const auto img = load(m, path);
        Outcome o = finish("rv32i", guest::run_until_stop(m, img.stop, 0, kMaxSteps));
        check_output(m, reference(), o.name);
        return o;
    }

    /// 三级特权配置。paging 决定进监督模式后翻不翻译——两行数字把
    /// 「特权级自身」与「翻译缓存命中路径」这两件事拆开
    Outcome run_rv64(const std::string& path, bool paging) {
        using vm_t = cvm2::test_vm<isa::rv64i, isa::m, isa::a, isa::f, isa::d, isa::c, isa::zicsr,
                             isa::zifencei, isa::mode_s, isa::mode_u, isa::mode_m, isa::sv39>;
        vm_t m{kMemLimit};
        const auto img = load(m, path);

        // 启用监督模式之后 S 模式的每次访问都要被条目放行：先放开整段物理空间。
        // NAPOT 的地址编码是「基址加半长再减一」，基址不能丢——丢了条目就只剩几字节
        m.mem().pmp().set_addr(0, (kBase + kMemSize / 2 - 1) >> 2);
        m.mem().pmp().set_cfg(0, 0x1F);
        if (paging)
            build_identity_map(m);

        // 陷入落点放死循环；MRET 在空闲区，落进监督模式后 pc 指向程序入口
        const std::uint32_t j_self = 0x0000'006Fu;
        if (auto e = m.mem().write(kTrapLoop, &j_self, sizeof(j_self)))
            throw std::runtime_error("写陷阱落点失败");
        const std::uint32_t mret = 0x3020'0073u;
        if (auto e = m.mem().write(kMretCode, &mret, sizeof(mret)))
            throw std::runtime_error("写返回指令失败");

        namespace ca  = cvm2::detail::reg::csr_addr;
        auto*      cs = &m.regs().csr;
        cs->write(ca::mtvec, kTrapLoop);
        cs->write(ca::mepc, img.entry);
        cs->write(ca::mstatus, 1ull << 11); // MPP = 监督模式
        if (paging)
            cs->write(ca::satp, (8ull << 60) | (kPtRoot >> 12));
        m.regs().pc = static_cast<decltype(m.regs().pc)>(kMretCode);
        m.step(); // 返回指令把级别与翻译上下文一并下发

        m.regs().pc = static_cast<decltype(m.regs().pc)>(img.entry);
        Outcome o   = finish(paging ? "rv64gc+usm  Sv39(4KB)" : "rv64gc+usm  裸地址",
                             guest::run_until_stop(m, img.stop, kTrapLoop, kMaxSteps));
        check_output(m, reference(), o.name);
        return o;
    }

} // namespace

int main() {
    // 裸机客户机靠交叉 gcc 现编；工具链缺失时整档按跳过报告，
    // 不让「编译失败」冒充基准结果
    try {
        cvm2test::require_tool("riscv64-unknown-elf-gcc");
    } catch (const cvm2test::skipped& s) {
        std::printf("SKIP  %s\n", s.why.c_str());
        return 77;
    }

    const std::string out = std::string(CVM_TEST_OUTPUT_DIR) + "/benchmark/primebench";

    const guest::target t32{"rv32i", "ilp32", "tests/guest/primebench/prime.c",
                            "tests/guest/primebench/prime.ld", "prime32.elf"};
    const guest::target t64{"rv64gc", "lp64d", "tests/guest/primebench/prime.c",
                            "tests/guest/primebench/prime.ld", "prime64.elf"};
    guest::build(t32, out);
    guest::build(t64, out);

    const auto ref = reference();
    std::printf("=== 指令循环基准：筛 [2, %u]，%zu 个质数写入固定地址 ===\n\n", kLimit, ref.size());

    const std::string p32 = out + "/prime32.elf", p64 = out + "/prime64.elf";
    std::vector<Outcome> results;
    results.push_back(run_rv32(p32));
    results.push_back(run_rv64(p64, false));
    results.push_back(run_rv64(p64, true));

    const double base_mops = static_cast<double>(results[0].steps) / (results[0].sec * 1e6);
    std::printf("%-26s %16s %9s %9s %8s %7s\n", "配置", "指令数", "秒", "Mop/s", "ns/op", "相对");
    for (const auto& r : results) {
        if (!r.err.empty()) {
            std::printf("%-26s  失败：%s\n", r.name, r.err.c_str());
            continue;
        }
        const double mops = static_cast<double>(r.steps) / (r.sec * 1e6);
        const double ns   = r.sec / static_cast<double>(r.steps) * 1e9;
        std::printf("%-26s %16llu %9.3f %9.1f %8.2f %6.2fx\n", r.name,
                    static_cast<unsigned long long>(r.steps), r.sec, mops, ns, mops / base_mops);
    }
    return 0;
}
