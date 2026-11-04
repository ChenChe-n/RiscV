// 指令循环基准：同一段裸机程序（gcc -O2）在两种机器配置下各跑一遍。
//
// rv32i 是最小机器；rv64gc+usm 是完整机器（M/A/F/D/C + Zicsr + 三级特权）。
// 后者再拆两行：进监督模式但不开分页（量特权级自身的代价），
// 与 Sv39 四 KB 恒等映射（量「无翻译缓存、每访存遍历页表」的代价）。
//
// 正确性由宿主独立筛一遍判定：三份输出逐个比对，个数与每一个质数都要一致。
//
// 编译：g++ -std=c++23 -O2 -I include test/primebench.cpp -o test/.build/primebench-run

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "cvm/cvm.hpp"

namespace {

    namespace isa = cvm::detail::isa;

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

    // ---------------------------------------------------------------- ELF

    struct Segment {
        std::uint64_t addr = 0, offset = 0, filesz = 0;
    };

    struct Image {
        std::vector<std::byte> bytes;
        std::uint64_t          entry = 0;
        std::uint64_t          stop  = 0;
        std::vector<Segment>   segs;
    };

    template <class T>
    T le(const std::vector<std::byte>& b, std::size_t off) {
        if (off + sizeof(T) > b.size())
            throw std::runtime_error("ELF 越界读取");
        T v;
        std::memcpy(&v, b.data() + off, sizeof(T));
        return v;
    }

    /// 拷 PT_LOAD 段，找 _stop 符号做停表点。宿主写不翻译、不过保护
    Image load_elf(const std::string& path) {
        std::ifstream f{path, std::ios::binary};
        if (!f)
            throw std::runtime_error("打不开 " + path);

        Image img;
        const auto size = std::filesystem::file_size(path);
        img.bytes.resize(static_cast<std::size_t>(size));
        f.read(reinterpret_cast<char*>(img.bytes.data()), static_cast<std::streamsize>(size));
        if (img.bytes.size() < 64 || std::memcmp(img.bytes.data(), "\x7f""ELF", 4) != 0)
            throw std::runtime_error("不是 ELF: " + path);

        const auto&    b      = img.bytes;
        const bool     is64   = static_cast<unsigned char>(b[4]) == 2;
        constexpr int  kPtLoad = 1, kSymtab = 2;

        img.entry = is64 ? le<std::uint64_t>(b, 24) : le<std::uint32_t>(b, 24);

        const std::size_t   phoff     = is64 ? le<std::uint64_t>(b, 32) : le<std::uint32_t>(b, 28);
        const std::size_t   shoff     = is64 ? le<std::uint64_t>(b, 40) : le<std::uint32_t>(b, 32);
        const std::uint16_t phentsize = le<std::uint16_t>(b, is64 ? 54 : 42);
        const std::uint16_t phnum     = le<std::uint16_t>(b, is64 ? 56 : 44);
        const std::uint16_t shentsize = le<std::uint16_t>(b, is64 ? 58 : 46);
        const std::uint16_t shnum     = le<std::uint16_t>(b, is64 ? 60 : 48);

        for (std::uint16_t i = 0; i < phnum; ++i) {
            const std::size_t o = phoff + static_cast<std::size_t>(i) * phentsize;
            if (le<std::uint32_t>(b, o) != kPtLoad)
                continue;
            Segment s{};
            if (is64) {
                s.offset = le<std::uint64_t>(b, o + 8);
                s.addr   = le<std::uint64_t>(b, o + 16);
                s.filesz = le<std::uint64_t>(b, o + 32);
            } else {
                s.offset = le<std::uint32_t>(b, o + 4);
                s.addr   = le<std::uint32_t>(b, o + 8);
                s.filesz = le<std::uint32_t>(b, o + 16);
            }
            img.segs.push_back(s);
        }

        for (std::uint16_t i = 0; i < shnum; ++i) {
            const std::size_t o = shoff + static_cast<std::size_t>(i) * shentsize;
            if (le<std::uint32_t>(b, o + 4) != kSymtab)
                continue;
            const std::size_t sym_off  = is64 ? le<std::uint64_t>(b, o + 24) : le<std::uint32_t>(b, o + 16);
            const std::size_t sym_size = is64 ? le<std::uint64_t>(b, o + 32) : le<std::uint32_t>(b, o + 20);
            const std::size_t str_sh   = le<std::uint32_t>(b, o + (is64 ? 40 : 24));
            const std::size_t so       = shoff + str_sh * shentsize;
            const std::size_t str_off  = is64 ? le<std::uint64_t>(b, so + 24) : le<std::uint32_t>(b, so + 16);

            const std::size_t ent = is64 ? 24 : 16;
            for (std::size_t p = sym_off; p + ent <= sym_off + sym_size; p += ent) {
                const std::size_t name = le<std::uint32_t>(b, p);
                const auto*       cs   = reinterpret_cast<const char*>(b.data() + str_off + name);
                if (std::strcmp(cs, "_stop") != 0)
                    continue;
                img.stop = is64 ? le<std::uint64_t>(b, p + 8) : le<std::uint32_t>(b, p + 4);
                break;
            }
            break;
        }
        if (img.stop == 0)
            throw std::runtime_error("符号表里没有 _stop: " + path);
        return img;
    }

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

    // ---------------------------------------------------------------- 运行

    struct Outcome {
        const char*   name  = "";
        std::uint64_t steps = 0;
        double        sec   = 0;
        std::string   err;
    };

    /// 计时循环：到 _stop 停表。死循环落点与步数上限都是跑飞的保护
    template <class VM>
    Outcome loop(VM& m, std::uint64_t stop) {
        Outcome o{};
        const auto t0 = std::chrono::steady_clock::now();
        while (m.pc() != stop) {
            if (m.pc() == kTrapLoop) {
                o.err = "落进陷阱死循环";
                break;
            }
            if (m.step()) {
                o.err = "指令失败，陷入交还宿主";
                break;
            }
            if (++o.steps > kMaxSteps) {
                o.err = "超出步数上限";
                break;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        o.sec = std::chrono::duration<double>(t1 - t0).count();
        return o;
    }

    Outcome run_rv32(const Image& img) {
        using vm_t = cvm::vm<isa::rv32i>;
        vm_t m{kMemLimit};
        for (const auto& s : img.segs)
            if (auto e = m.mem().write(s.addr, img.bytes.data() + s.offset, s.filesz))
                throw std::runtime_error("加载段失败");
        m.regs().pc = static_cast<decltype(m.regs().pc)>(img.entry);

        Outcome o = loop(m, img.stop);
        o.name    = "rv32i";
        check_output(m, reference(), o.name);
        return o;
    }

    /// 三级特权配置。paging 决定进监督模式后翻不翻译——两行数字把
    /// 「特权级自身」与「每访存遍历页表」这两件事拆开
    Outcome run_rv64(const Image& img, bool paging) {
        using vm_t = cvm::vm<isa::rv64i, isa::m, isa::a, isa::f, isa::d, isa::c, isa::zicsr,
                             isa::zifencei, isa::mode_s, isa::mode_u, isa::mode_m, isa::sv39>;
        vm_t m{kMemLimit};
        for (const auto& s : img.segs)
            if (auto e = m.mem().write(s.addr, img.bytes.data() + s.offset, s.filesz))
                throw std::runtime_error("加载段失败");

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

        namespace ca  = cvm::detail::reg::csr_addr;
        auto*      cs = &m.regs().csr;
        cs->write(ca::mtvec, kTrapLoop);
        cs->write(ca::mepc, img.entry);
        cs->write(ca::mstatus, 1ull << 11); // MPP = 监督模式
        if (paging)
            cs->write(ca::satp, (8ull << 60) | (kPtRoot >> 12));
        m.regs().pc = static_cast<decltype(m.regs().pc)>(kMretCode);
        m.step(); // 返回指令把级别与翻译上下文一并下发

        m.regs().pc = static_cast<decltype(m.regs().pc)>(img.entry);
        Outcome o   = loop(m, img.stop);
        o.name      = paging ? "rv64gc+usm  Sv39(4KB)" : "rv64gc+usm  裸地址";
        check_output(m, reference(), o.name);
        return o;
    }

} // namespace

int main() {
    const std::string out = "test/.build/primebench";
    std::filesystem::create_directories(out);

    const auto build = [&](const char* march, const char* abi, const char* name) {
        const std::string cmd = std::string("riscv64-unknown-elf-gcc -O2 -march=") + march +
                                " -mabi=" + abi +
                                " -mcmodel=medany -ffreestanding -nostdlib -nostartfiles -static "
                                "-Wl,-T,test/primebench/prime.ld test/primebench/prime.c -o " +
                                out + "/" + name;
        if (std::system(cmd.c_str()) != 0)
            throw std::runtime_error("编译失败：" + cmd);
    };
    build("rv32i", "ilp32", "prime32.elf");
    build("rv64gc", "lp64d", "prime64.elf");

    const auto ref = reference();
    std::printf("=== 指令循环基准：筛 [2, %u]，%zu 个质数写入固定地址 ===\n\n", kLimit, ref.size());

    std::vector<Outcome> results;
    results.push_back(run_rv32(load_elf(out + "/prime32.elf")));
    const Image img64 = load_elf(out + "/prime64.elf");
    results.push_back(run_rv64(img64, false));
    results.push_back(run_rv64(img64, true));

    const double base_mops = results[0].steps / (results[0].sec * 1e6);
    std::printf("%-26s %16s %9s %9s %8s %7s\n", "配置", "指令数", "秒", "Mop/s", "ns/op", "相对");
    for (const auto& r : results) {
        if (!r.err.empty()) {
            std::printf("%-26s  失败：%s\n", r.name, r.err.c_str());
            continue;
        }
        const double mops = r.steps / (r.sec * 1e6);
        const double ns   = r.sec / static_cast<double>(r.steps) * 1e9;
        std::printf("%-26s %16llu %9.3f %9.1f %8.2f %6.2fx\n", r.name,
                    static_cast<unsigned long long>(r.steps), r.sec, mops, ns, mops / base_mops);
    }
    return 0;
}
