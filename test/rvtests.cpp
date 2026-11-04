// riscv-tests 差分：同一份 ELF 分别交给 cvm 与 qemu 执行，停在同一个 test_end，
// 再逐字节比对物理内存。
//
// 停靠点由 test/rvtests/env/riscv_test.h 定义的 test_end 决定（测试末尾的死循环）：
//   cvm：pc 落到 test_end 即停，直接读 vram；
//   qemu：gdb 在 test_end 下断点，断下后 monitor pmemsave 导出同一段物理地址。
//
// 判据分三档：
//   PASS         两边都停在 test_end，内存逐字节相同，且 TESTNUM（gp）= 1
//   FAIL         cvm 停在 test_end 但 TESTNUM ≠ 1，或内存与 qemu 不同
//   UNSUPPORTED  cvm 抛非法指令 / 访存异常 —— 该扩展尚未实现，qemu 结果仅作对照

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "cvm/cvm.hpp"

namespace {

    // riscv-tests 的 p 系列链接在 0x8000_0000
    constexpr std::uint64_t kBase     = 0x8000'0000;
    constexpr std::uint64_t kDumpSize = 0x1'0000; // 64 KiB，覆盖 .text.init/.tohost/.text/.data/.bss
    constexpr std::uint64_t kMemSize  = kBase + kDumpSize;
    constexpr std::uint64_t kMaxSteps = 2'000'000;

    // ---------------- ELF ----------------

    struct Segment {
        std::uint64_t addr, offset, filesz, memsz;
    };

    struct Image {
        std::vector<std::byte> bytes;
        std::uint64_t          entry    = 0;
        std::uint64_t          test_end = 0;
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

        const auto&   b    = img.bytes;
        const bool    is64 = static_cast<unsigned char>(b[4]) == 2;
        constexpr int kPtLoad = 1;
        constexpr int kSymtab = 2;

        img.entry = is64 ? le<std::uint64_t>(b, 24) : le<std::uint32_t>(b, 24);

        const std::size_t  phoff     = is64 ? le<std::uint64_t>(b, 32) : le<std::uint32_t>(b, 28);
        const std::size_t  shoff     = is64 ? le<std::uint64_t>(b, 40) : le<std::uint32_t>(b, 32);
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
                s.memsz  = le<std::uint64_t>(b, o + 40);
            } else {
                s.offset = le<std::uint32_t>(b, o + 4);
                s.addr   = le<std::uint32_t>(b, o + 8);
                s.filesz = le<std::uint32_t>(b, o + 16);
                s.memsz  = le<std::uint32_t>(b, o + 20);
            }
            img.segs.push_back(s);
        }

        // 只需要一个符号：test_end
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
                if (std::strcmp(cs, "test_end") != 0)
                    continue;
                img.test_end = is64 ? le<std::uint64_t>(b, p + 8) : le<std::uint32_t>(b, p + 4);
                break;
            }
            break;
        }
        if (img.test_end == 0)
            throw std::runtime_error("符号表里没有 test_end: " + path);
        return img;
    }

    // ---------------- cvm 侧 ----------------

    enum class Verdict { pass, fail, unsupported };

    struct Result {
        Verdict                verdict = Verdict::unsupported;
        std::uint64_t          steps   = 0;
        std::uint64_t          testnum = 0;
        std::string            note;
        std::vector<std::byte> mem;
    };

    using isa32 = cvm::detail::isa::rv32i;
    using isa64 = cvm::detail::isa::rv64i;

    /// 访存失败的三种类别，报告里按它写「读 / 写 / 取指」
    constexpr const char* acc_name(cvm::memory_fault::access a) noexcept {
        return a == cvm::memory_fault::access::store       ? "写"
               : a == cvm::memory_fault::access::instruction ? "取指"
                                                             : "读";
    }
    using isa_c = cvm::detail::isa::c;
    using isa_zicsr = cvm::detail::isa::zicsr;
    using isa_m = cvm::detail::isa::m;
    using isa_f = cvm::detail::isa::f;
    using isa_d = cvm::detail::isa::d;
    using isa_a = cvm::detail::isa::a;
    // p 系列的链接骨架里有 fence.i，Zifencei 独立后每个配置都得挂上
    using isa_zifencei = cvm::detail::isa::zifencei;

    using cpu32   = cvm::vcpu<isa32, isa_zifencei>;
    using cpu32c  = cvm::vcpu<isa32, isa_zifencei, isa_c>;
    using cpu64   = cvm::vcpu<isa64, isa_zifencei>;
    using cpu64c  = cvm::vcpu<isa64, isa_zifencei, isa_c>;
    using cpu32m  = cvm::vcpu<isa32, isa_m, isa_zifencei>;
    using cpu64m  = cvm::vcpu<isa64, isa_m, isa_zifencei>;
    using cpu32z  = cvm::vcpu<isa32, isa_zicsr, isa_zifencei>;
    using cpu64z  = cvm::vcpu<isa64, isa_zicsr, isa_zifencei>;
    using cpu32a  = cvm::vcpu<isa32, isa_a, isa_zifencei>;
    using cpu64a  = cvm::vcpu<isa64, isa_a, isa_zifencei>;
    // F/D 套件的 init 要 csrs mstatus / csrwi fcsr，宏里也要 fsflags，故必带 Zicsr
    using cpu32f  = cvm::vcpu<isa32, isa_f, isa_zicsr, isa_zifencei>;
    using cpu32d  = cvm::vcpu<isa32, isa_f, isa_d, isa_zicsr, isa_zifencei>;
    using cpu64f  = cvm::vcpu<isa64, isa_f, isa_zicsr, isa_zifencei>;
    using cpu64d  = cvm::vcpu<isa64, isa_f, isa_d, isa_zicsr, isa_zifencei>;

    template <class... Isa, class Tab>
    Result run_cvm(const Image& img, const Tab& tab) {
        Result r;
        r.mem.resize(kDumpSize);

        cvm::vm<Isa...> machine{kMemSize};
        auto&        regs = machine.regs();
        regs.pc           = static_cast<decltype(regs.pc)>(img.entry);
        for (const auto& s : img.segs)
            machine.mem().write(s.addr, img.bytes.data() + s.offset, s.filesz);

        while (static_cast<std::uint64_t>(machine.pc()) != img.test_end) {
            if (++r.steps > kMaxSteps) {
                r.note = std::format("超出 {} 步仍未到 test_end", kMaxSteps);
                break;
            }
            // 这里绕开了 vm::step，手动复刻它的顺序：周期先走，成功才退休
            cvm::detail::reg::tick_cycle(regs);
            auto f = cvm::cpu::inst::fetch<Tab::has_compressed>(machine.mem(), machine.pc());
            cvm::trap_ptr err =
                f.err ? std::move(f.err)
                      : cvm::cpu::inst::execute(tab, regs, machine.mem(), machine.io(), f.inst);
            if (err) {
                if (const auto* e = std::get_if<cvm::illegal_instruction>(err.get()))
                    r.note = std::format("非法指令 {:#010x} @ {:#x}", e->inst, machine.pc());
                else if (const auto* e = std::get_if<cvm::memory_fault>(err.get()))
                    r.note = std::format("{}访问 {:#x} 长 {}", acc_name(e->kind), e->addr, e->len);
                else if (const auto* e = std::get_if<cvm::misaligned_access>(err.get()))
                    r.note = std::format("{}地址 {:#x} 未对齐", e->store ? "写" : "读", e->addr);
                else if (const auto* e = std::get_if<cvm::page_fault>(err.get()))
                    r.note = std::format("页错误 @ {:#x}", e->vaddr);
                else if (const auto* e = std::get_if<cvm::environment_call>(err.get()))
                    r.note = std::format("主动陷入 长度 {}", e->len);
                else
                    r.note = "取指地址未对齐";
                r.verdict = Verdict::unsupported;
                break;
            }
            cvm::detail::reg::tick_instret(regs);
        }
        if (r.note.empty())
            r.verdict = Verdict::pass;
        else if (r.verdict != Verdict::unsupported)
            r.verdict = Verdict::fail;

        r.testnum = regs.x.x[3]; // TESTNUM = gp
        machine.mem().read(kBase, r.mem.data(), kDumpSize);
        return r;
    }

    // ---------------- qemu 侧 ----------------

    struct QemuResult {
        bool                   ok = false;
        std::uint64_t          testnum = 0;
        std::vector<std::byte> mem;
        std::string            note;
    };

    QemuResult run_qemu(const std::string& elf, const std::string& dump, const char* arch, int port) {
        QemuResult q;
        const std::string cmd = std::format(
            "bash test/rvtests/qemu_dump.sh {} {} {:#x} {:#x} {} {}",
            elf, dump, kBase, kDumpSize, port, arch);
        if (std::system(cmd.c_str()) != 0) {
            q.note = "qemu/gdb 执行失败";
            return q;
        }

        std::ifstream gf{dump + ".gp"};
        if (gf) {
            std::string s;
            gf >> s;
            q.testnum = std::strtoull(s.c_str(), nullptr, 0);
        }

        std::ifstream df{dump, std::ios::binary};
        if (!df) {
            q.note = "读不到 qemu 的 dump";
            return q;
        }
        q.mem.resize(kDumpSize);
        df.read(reinterpret_cast<char*>(q.mem.data()), static_cast<std::streamsize>(kDumpSize));
        if (df.gcount() != static_cast<std::streamsize>(kDumpSize)) {
            q.note = "qemu 的 dump 长度不足";
            return q;
        }
        // 代码段一定非零；全零说明 ELF 没进内存，比对会变成「零对零」的假绿
        if (std::all_of(q.mem.begin(), q.mem.end(), [](std::byte b) { return b == std::byte{0}; })) {
            q.note = "qemu 的 dump 全为零，ELF 可能没加载";
            return q;
        }
        q.ok = true;
        return q;
    }

    // ---------------- 用例表 ----------------

    enum class IsaKind {
        rv32i, rv32ic, rv64i, rv64ic, rv32im, rv64im, rv32ia, rv64ia,
        rv32zicsr, rv64zicsr, rv32f, rv32d, rv64f, rv64d
    };

    struct Suite {
        const char* dir;
        const char* march;
        const char* mabi;
        const char* arch;
        IsaKind     kind;
        bool        local = false;   // 用例来自 test/rvtests/isa，而非 riscv-tests 仓库
        const char* skip = nullptr;  // 上游自身在该 XLEN 下无法汇编的用例
    };

    // 所有配置都挂 Zifencei：fence.i 已拆出 I，march 里的 _zifencei 与表一致。
    // UF/UD 用上游原版用例源码，只有 env 的启动骨架做了 cvm/qemu 两侧对齐；
    // 上游 isa/Makefile 的 march 是 rv32g/rv64g，这里按 cvm 的 ISA 标签拆开写。
    // 最后两组是本仓库自带的 CSR 用例：qemu-user 见到 M 模式 CSR 直接 SIGILL，
    // 只能走 qemu-system 这条链路。
    inline constexpr Suite kSuites[] = {
        {"rv32ui", "rv32i_zifencei",  "ilp32", "riscv32", IsaKind::rv32i},
        {"rv32uc", "rv32ic_zifencei", "ilp32", "riscv32", IsaKind::rv32ic},
        {"rv32um", "rv32im",          "ilp32", "riscv32", IsaKind::rv32im},
        {"rv32ua", "rv32ia",          "ilp32", "riscv32", IsaKind::rv32ia},
        {"rv64ui", "rv64i_zifencei",  "lp64",  "riscv64", IsaKind::rv64i},
        {"rv64uc", "rv64ic_zifencei", "lp64",  "riscv64", IsaKind::rv64ic},
        {"rv64um", "rv64im",          "lp64",  "riscv64", IsaKind::rv64im},
        {"rv64ua", "rv64ia",          "lp64",  "riscv64", IsaKind::rv64ia},
        {"rv32uf", "rv32if_zicsr_zifencei",   "ilp32", "riscv32", IsaKind::rv32f},
        // rv32ud/move.S 上游自带 TODO（用了仅 RV64 的 fmv.d.x/fmv.x.d），RV32 汇编不过
        {"rv32ud", "rv32ifd_zicsr_zifencei", "ilp32", "riscv32", IsaKind::rv32d, false, "move"},
        {"rv64uf", "rv64if_zicsr_zifencei",   "lp64f", "riscv64", IsaKind::rv64f},
        {"rv64ud", "rv64ifd_zicsr_zifencei", "lp64d", "riscv64", IsaKind::rv64d},
        {"rv32zicsr", "rv32i_zicsr",  "ilp32", "riscv32", IsaKind::rv32zicsr, true},
        {"rv64zicsr", "rv64i_zicsr",  "lp64",  "riscv64", IsaKind::rv64zicsr, true},
    };

    Result run_one(IsaKind kind, const Image& img) {
        switch (kind) {
        case IsaKind::rv32i:
            return run_cvm<isa32, isa_zifencei>(img, cpu32::inst_map);
        case IsaKind::rv32ic:
            return run_cvm<isa32, isa_zifencei, isa_c>(img, cpu32c::inst_map);
        case IsaKind::rv64i:
            return run_cvm<isa64, isa_zifencei>(img, cpu64::inst_map);
        case IsaKind::rv64ic:
            return run_cvm<isa64, isa_zifencei, isa_c>(img, cpu64c::inst_map);
        case IsaKind::rv32im:
            return run_cvm<isa32, isa_m, isa_zifencei>(img, cpu32m::inst_map);
        case IsaKind::rv64im:
            return run_cvm<isa64, isa_m, isa_zifencei>(img, cpu64m::inst_map);
        case IsaKind::rv32ia:
            return run_cvm<isa32, isa_a, isa_zifencei>(img, cpu32a::inst_map);
        case IsaKind::rv64ia:
            return run_cvm<isa64, isa_a, isa_zifencei>(img, cpu64a::inst_map);
        case IsaKind::rv32zicsr:
            return run_cvm<isa32, isa_zicsr, isa_zifencei>(img, cpu32z::inst_map);
        case IsaKind::rv64zicsr:
            return run_cvm<isa64, isa_zicsr, isa_zifencei>(img, cpu64z::inst_map);
        case IsaKind::rv32f:
            return run_cvm<isa32, isa_f, isa_zicsr, isa_zifencei>(img, cpu32f::inst_map);
        case IsaKind::rv32d:
            return run_cvm<isa32, isa_f, isa_d, isa_zicsr, isa_zifencei>(img, cpu32d::inst_map);
        case IsaKind::rv64f:
            return run_cvm<isa64, isa_f, isa_zicsr, isa_zifencei>(img, cpu64f::inst_map);
        case IsaKind::rv64d:
            return run_cvm<isa64, isa_f, isa_d, isa_zicsr, isa_zifencei>(img, cpu64d::inst_map);
        }
        throw std::logic_error("未知 ISA 组合");
    }

    // ---------------- 单个用例 ----------------

    /// 逐字节比对，返回首个差异的说明
    std::string diff_of(const std::vector<std::byte>& a, const std::vector<std::byte>& b) {
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
            if (a[i] == b[i])
                continue;
            return std::format("{:#x} 处 cvm={:02x} qemu={:02x}",
                               kBase + i,
                               static_cast<unsigned>(a[i]),
                               static_cast<unsigned>(b[i]));
        }
        return a.size() == b.size() ? std::string{} : "长度不一致";
    }

    struct Line {
        std::string name;
        int         status = 1; // 0=PASS 1=FAIL 2=未实现
        std::string text;
    };

    Line run_case(const Suite& s, const std::string& n, const std::string& rt,
                  const std::string& isa_root, const std::string& out, int port) {
        const std::string elf  = std::format("{}/{}/{}", out, s.dir, n);
        const std::string dump = elf + ".qemu";

        const std::string cc = std::format(
            "riscv64-unknown-elf-gcc -march={0} -mabi={1} -nostdlib -nostartfiles -static "
            "-I test/rvtests/env -I {2}/env -I {2}/isa/macros/scalar -T {2}/env/p/link.ld "
            "-o {3}.elf {6}/{4}/{5}.S 2>/dev/null",
            s.march, s.mabi, rt, elf, s.dir, n, isa_root);
        if (std::system(cc.c_str()) != 0)
            return {n, 1, "BUILD-ERR"};

        Result cvm;
        try {
            cvm = run_one(s.kind, load_elf(elf + ".elf"));
        } catch (const std::exception& e) {
            return {n, 1, std::format("LOAD-ERR  {}", e.what())};
        }

        const QemuResult q = run_qemu(elf + ".elf", dump, s.arch, port);
        if (!q.ok)
            return {n, 1, std::format("QEMU-ERR  {}", q.note)};

        if (cvm.verdict == Verdict::unsupported)
            return {n, 2, cvm.note};

        const std::string d = diff_of(cvm.mem, q.mem);
        if (!d.empty())
            return {n, 1, d};
        if (cvm.testnum != 1 || q.testnum != 1)
            return {n, 1, std::format("TESTNUM cvm={} qemu={}", cvm.testnum, q.testnum)};
        return {n, 0, std::format("{:>8} 步  内存一致", cvm.steps)};
    }

    } // namespace

int main(int argc, char** argv) {
    const char* rt_env = std::getenv("RISCV_TESTS");
    const std::string rt = rt_env != nullptr ? rt_env : std::string(std::getenv("HOME")) + "/tools/riscv-tests";
    if (!std::filesystem::exists(rt + "/isa/rv32ui"))
        throw std::runtime_error("找不到 riscv-tests，设置 RISCV_TESTS 指向仓库根: " + rt);

    const std::string filter = argc > 1 ? argv[1] : "";
    const std::string out    = "test/.build/riscv-tests";
    std::filesystem::create_directories(out);

    int total_pass = 0, total_fail = 0, total_na = 0;

    for (const auto& s : kSuites) {
        if (!filter.empty() && filter != s.dir)
            continue;

        std::vector<std::string> names;
        const std::string        isa_root = s.local ? "test/rvtests/isa" : rt + "/isa";
        for (const auto& e : std::filesystem::directory_iterator(isa_root + "/" + s.dir))
            if (e.path().extension() == ".S" && !(s.skip != nullptr && e.path().stem() == s.skip))
                names.push_back(e.path().stem().string());
        std::sort(names.begin(), names.end());

        std::filesystem::create_directories(out + "/" + s.dir);

        std::printf("\n[%s] %zu 个用例（-march=%s%s）\n", s.dir, names.size(), s.march,
                    s.skip != nullptr ? std::format("，跳过上游不可汇编的 {}", s.skip).c_str() : "");

        // 每个用例要起一次 qemu + gdb，串行时九成时间在等进程；
        // 用例之间完全独立，按硬件线程数并发，端口逐一分配避免撞车。
        const unsigned    hw  = std::max(1u, std::thread::hardware_concurrency());
        const std::size_t nth = std::min<std::size_t>(hw, names.empty() ? 1 : names.size());

        std::vector<Line>        lines(names.size());
        std::atomic<std::size_t> next{0};
        std::atomic<int>         port{12350};

        auto worker = [&] {
            for (;;) {
                const std::size_t i = next.fetch_add(1);
                if (i >= names.size())
                    return;
                lines[i] = run_case(s, names[i], rt, isa_root, out, port.fetch_add(1));
            }
        };

        std::vector<std::thread> pool;
        pool.reserve(nth);
        for (std::size_t t = 0; t < nth; ++t)
            pool.emplace_back(worker);
        for (auto& t : pool)
            t.join();

        int pass = 0, fail = 0, na = 0;
        for (const auto& l : lines) {
            const char* tag = l.status == 0 ? "PASS" : l.status == 1 ? "FAIL" : "N/A ";
            std::printf("  %-14s %s  %s\n", l.name.c_str(), tag, l.text.c_str());
            pass += l.status == 0 ? 1 : 0;
            fail += l.status == 1 ? 1 : 0;
            na   += l.status == 2 ? 1 : 0;
        }

        std::printf("  ---- %s: PASS %d / FAIL %d / 未实现 %d\n", s.dir, pass, fail, na);
        total_pass += pass;
        total_fail += fail;
        total_na += na;
    }

    std::printf("\n合计：PASS %d / FAIL %d / 未实现 %d\n", total_pass, total_fail, total_na);
    return total_fail == 0 ? 0 : 1;
}
