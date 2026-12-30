// riscv-tests 差分：同一份 ELF 分别交给 cvm 与 qemu 执行，停在同一个 test_end，
// 再逐字节比对物理内存。装载走库的 cvm2::load，单步循环走库的 cvm2::debug——
// 差分驱动只负责编译用例、起 qemu 与判卷。
//
// 停靠点由 tests/guest/rvtests/env/riscv_test.h 定义的 test_end 决定（测试末尾的死循环）：
//   cvm：pc 落到 test_end 即停，直接读 memory；
//   qemu：gdb 在 test_end 下断点，断下后 monitor pmemsave 导出同一段物理地址。
//
// 每个套件除了基准配置外再用一组超集配置复跑 cvm 侧，与同一份 qemu 快照比对：
// 扩展清单加料不得改变任何结果，这是「裁切正交」的直接证据。
//
// 判据分三档：
//   PASS         基准与超集都停在 test_end，内存逐字节相同，且 TESTNUM（gp）= 1
//   FAIL         停在 test_end 但 TESTNUM ≠ 1，或内存与 qemu 不同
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

#include "cvm2/cvm2.hpp"
#include "cvm2/debug/debug.hpp"
#include "framework/framework.hpp"

namespace {

    // riscv-tests 的 p 系列链接在 0x8000_0000
    constexpr std::uint64_t kBase     = 0x8000'0000;
    constexpr std::uint64_t kDumpSize = 0x1'0000; // 64 KiB，覆盖 .text.init/.tohost/.text/.data/.bss
    constexpr std::uint64_t kMemSize  = kBase + kDumpSize;
    constexpr std::uint64_t kMaxSteps = 2'000'000;

    // ---------------- cvm 侧 ----------------

    enum class Verdict { pass, fail, unsupported };

    struct Result {
        Verdict                verdict = Verdict::unsupported;
        std::uint64_t          steps   = 0;
        std::uint64_t          testnum = 0;
        std::string            note;
        std::vector<std::byte> mem;
    };

    using isa32     = cvm2::isa::rv32i;
    using isa64     = cvm2::isa::rv64i;
    using isa_c     = cvm2::isa::c;
    using isa_zicsr = cvm2::isa::zicsr;
    using isa_zicntr = cvm2::isa::zicntr;
    using isa_sv32   = cvm2::isa::sv32;
    using isa_sv39   = cvm2::isa::sv39;
    using isa_m     = cvm2::isa::m;
    using isa_f     = cvm2::isa::f;
    using isa_d     = cvm2::isa::d;
    using isa_a     = cvm2::isa::a;
    using isa_u     = cvm2::isa::mode_u;
    using isa_s     = cvm2::isa::mode_s;
    // p 系列的链接骨架里有 fence.i，Zifencei 独立后每个配置都得挂上
    using isa_zif   = cvm2::isa::zifencei;

    // 超集：一位宽一组，基准配置里有的它都有，用来证明「多启用不改变结果」
    // 超集只在基准配置上加「不改解码宽度」的扩展：C 会改变指令流的
    // 取指宽度，对含裸字写入的镜像（如 icache-alias）不是正交增量，
    // 所以默认超集不带 C；带 C 的版本专供压缩指令套件复跑
    using all32 = cvm2::test_vm<isa32, isa_m, isa_a, isa_f, isa_d, isa_zicsr, isa_zif>;
    using all64 = cvm2::test_vm<isa64, isa_m, isa_a, isa_f, isa_d, isa_zicsr, isa_zif>;
    using all32c = cvm2::test_vm<isa32, isa_m, isa_a, isa_f, isa_d, isa_c, isa_zicsr, isa_zif>;
    using all64c = cvm2::test_vm<isa64, isa_m, isa_a, isa_f, isa_d, isa_c, isa_zicsr, isa_zif>;

    enum class IsaKind {
        rv32i, rv32ic, rv32im, rv32ia, rv32mi, rv32si, rv32f, rv32d,
        rv64i, rv64ic, rv64im, rv64ia, rv64mi, rv64si, rv64f, rv64d,
        rv32all, rv64all,
        rv32allsu, rv64allsu, // 超集再带 S+U：特权套件复跑要用
        rv32allc, rv64allc,   // 超集再带 C：只给压缩指令套件用
        rv32ma, rv64ma,       // 超集只加 M+A：自写 CSR 用例探测 mstatus 的 WARL 字段，
                              // F/D 的存在会合法地改变 FS 读值，裸内存比对不适用
    };

    /// 访存失败的三种类别，报告里按它写「读 / 写 / 取指」
    constexpr const char* acc_name(cvm2::memory_fault::access a) noexcept {
        return a == cvm2::memory_fault::access::store         ? "写"
               : a == cvm2::memory_fault::access::instruction ? "取指"
                                                             : "读";
    }

    /// 把陷入对象翻成一行现场说明
    std::string note_of(const cvm2::trap& t, std::uint64_t pc) {
        if (const auto* e = std::get_if<cvm2::illegal_instruction>(&t))
            return std::format("非法指令 {:#010x} @ {:#x}", e->inst, pc);
        if (const auto* e = std::get_if<cvm2::memory_fault>(&t))
            return std::format("{}访问 {:#x} 长 {}", acc_name(e->kind), e->addr, e->len);
        if (const auto* e = std::get_if<cvm2::misaligned_access>(&t))
            return std::format("{}地址 {:#x} 未对齐", e->store ? "写" : "读", e->addr);
        if (const auto* e = std::get_if<cvm2::page_fault>(&t))
            return std::format("页错误 @ {:#x}", e->vaddr);
        if (const auto* e = std::get_if<cvm2::environment_call>(&t))
            return std::format("主动陷入 长度 {}", e->len);
        return std::format("取指地址未对齐 @ {:#x}", pc);
    }

    /// 装载 + 单步到停靠点 + 导出比对区。装载与运行全走库的工具
    template <class VM>
    Result run_machine(const std::string& elf) {
        Result r;
        VM machine{kMemSize};
        auto loaded = cvm2::load::load_vm(cvm2::raw_vm(machine), elf, false);
        if (loaded.err.state != cvm2::load::load_fault::kind::none) {
            r.note = std::format("装载失败（kind={}）", static_cast<int>(loaded.err.state));
            return r;
        }
        const auto rep = cvm2::debug::run_until(machine, loaded.img.stop, kMaxSteps);
        switch (rep.how) {
        case cvm2::debug::stop::reached:
            r.verdict = Verdict::pass;
            break;
        case cvm2::debug::stop::trap:
            r.verdict = Verdict::unsupported;
            r.note    = note_of(*rep.err, machine.pc());
            break;
        case cvm2::debug::stop::budget:
            r.verdict = Verdict::fail;
            r.note    = std::format("超出 {} 步仍未到 test_end", kMaxSteps);
            break;
        default:
            r.verdict = Verdict::fail;
            r.note    = "停在 WFI 上";
            break;
        }
        r.steps   = rep.steps;
        r.testnum = machine.regs().x.ld(3); // TESTNUM = gp
        r.mem.resize(kDumpSize);
        machine.mem().read(kBase, r.mem.data(), kDumpSize);
        return r;
    }

    Result run_one(IsaKind kind, const std::string& elf) {
        switch (kind) {
        case IsaKind::rv32i:   return run_machine<cvm2::test_vm<isa32, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32ic:  return run_machine<cvm2::test_vm<isa32, isa_c, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32im:  return run_machine<cvm2::test_vm<isa32, isa_m, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32ia:  return run_machine<cvm2::test_vm<isa32, isa_a, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32mi:  return run_machine<cvm2::test_vm<isa32, isa_c, isa_zicsr, isa_zicntr, isa_sv32, isa_s, isa_u, isa_zif>>(elf);
        case IsaKind::rv32si:  return run_machine<cvm2::test_vm<isa32, isa_c, isa_zicsr, isa_zicntr, isa_sv32, isa_s, isa_u, isa_zif>>(elf);
        case IsaKind::rv32f:   return run_machine<cvm2::test_vm<isa32, isa_f, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32d:   return run_machine<cvm2::test_vm<isa32, isa_f, isa_d, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv32all: return run_machine<all32>(elf);
        case IsaKind::rv32allc: return run_machine<all32c>(elf);
        case IsaKind::rv32ma: return run_machine<cvm2::test_vm<isa32, isa_m, isa_a, isa_zicsr,
                                                   isa_zif>>(elf);
        case IsaKind::rv32allsu: return run_machine<cvm2::test_vm<isa32, isa_m, isa_a, isa_f, isa_d,
                                                     isa_c, isa_zicsr, isa_zicntr, isa_sv32,
                                                     isa_zif, isa_s, isa_u>>(elf);
        case IsaKind::rv64i:   return run_machine<cvm2::test_vm<isa64, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64ic:  return run_machine<cvm2::test_vm<isa64, isa_c, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64im:  return run_machine<cvm2::test_vm<isa64, isa_m, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64ia:  return run_machine<cvm2::test_vm<isa64, isa_a, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64mi:  return run_machine<cvm2::test_vm<isa64, isa_c, isa_zicsr, isa_zicntr, isa_sv39, isa_s, isa_u, isa_zif>>(elf);
        case IsaKind::rv64si:  return run_machine<cvm2::test_vm<isa64, isa_c, isa_zicsr, isa_zicntr, isa_sv39, isa_s, isa_u, isa_zif>>(elf);
        case IsaKind::rv64f:   return run_machine<cvm2::test_vm<isa64, isa_f, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64d:   return run_machine<cvm2::test_vm<isa64, isa_f, isa_d, isa_zicsr, isa_zif>>(elf);
        case IsaKind::rv64all: return run_machine<all64>(elf);
        case IsaKind::rv64allc: return run_machine<all64c>(elf);
        case IsaKind::rv64ma: return run_machine<cvm2::test_vm<isa64, isa_m, isa_a, isa_zicsr,
                                                   isa_zif>>(elf);
        case IsaKind::rv64allsu: return run_machine<cvm2::test_vm<isa64, isa_m, isa_a, isa_f, isa_d,
                                                     isa_c, isa_zicsr, isa_zicntr, isa_sv39,
                                                     isa_zif, isa_s, isa_u>>(elf);
        }
        throw std::logic_error("未知 ISA 组合");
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
            "bash tests/guest/rvtests/qemu_dump.sh {} {} {:#x} {:#x} {} {}",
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

    struct Suite {
        const char* dir;
        const char* march;
        const char* mabi;
        const char* arch;
        IsaKind     kind;
        IsaKind     superset;
        const char* defines = "-DCVM_TRAPS"; // 骨架的条件编译：陷入向量 / PMP / 委派
        bool        local = false;  // 用例来自 tests/guest/rvtests/isa，而非 riscv-tests 仓库
        // 跳过名单：上游无法汇编的、或依赖本库未实现扩展的用例。
        // 默认初值必须显式值初始化：MSVC 不接受 initializer_list 的花括号默认初值
        // （C2797），而 gcc 在聚合初始化漏项时又要求成员自带默认值才不报 -Wmissing-field-initializers
        std::initializer_list<const char*> skips = std::initializer_list<const char*>();
        bool tolerant = false;      // p 环境骨架跑不全上游用例：qemu 自己不过的计 N/A
    };

    // 所有配置都挂 Zicsr + Zifencei：陷入骨架要写 mtvec，fence.i 已拆出 I。
    // mi 套件要陷入交付（交付层随监督/用户标签出现），配置挂 mode_u；
    // si 套件再挂 mode_s，骨架里放开 PMP。
    // UF/UD 用上游原版用例源码，只有 env 的启动骨架做了 cvm2/qemu 两侧对齐；
    // 上游 isa/Makefile 的 march 是 rv32g/rv64g，这里按 cvm 的 ISA 标签拆开写。
    // rv32ud/move.S 上游自带 TODO（用了仅 RV64 的 fmv.d.x/fmv.x.d），RV32 汇编不过。
    // 最后两组是本仓库自带的 CSR 用例（qemu 侧走 system 链路，同其余套件）。
    inline constexpr Suite kSuites[] = {
        {"rv32ui", "rv32i_zicsr_zifencei",  "ilp32", "riscv32", IsaKind::rv32i, IsaKind::rv32all},
        {"rv32uc", "rv32ic_zicsr_zifencei", "ilp32", "riscv32", IsaKind::rv32ic, IsaKind::rv32allc},
        {"rv32um", "rv32im_zicsr",          "ilp32", "riscv32", IsaKind::rv32im, IsaKind::rv32all},
        {"rv32ua", "rv32ia_zicsr",          "ilp32", "riscv32", IsaKind::rv32ia, IsaKind::rv32all},
        {"rv32mi", "rv32ic_zicsr",     "ilp32", "riscv32", IsaKind::rv32mi, IsaKind::rv32allsu,
         "-DCVM_TRAPS -DCVM_PMP", false, {"breakpoint"}, true},
        {"rv32si", "rv32ic_zicsr",     "ilp32", "riscv32", IsaKind::rv32si, IsaKind::rv32allsu,
         "-DCVM_TRAPS -DCVM_PMP -DCVM_SUPERVISOR", false, {}, true},
        {"rv64ui", "rv64i_zicsr_zifencei",  "lp64",  "riscv64", IsaKind::rv64i, IsaKind::rv64all},
        {"rv64uc", "rv64ic_zicsr_zifencei", "lp64",  "riscv64", IsaKind::rv64ic, IsaKind::rv64allc},
        {"rv64um", "rv64im_zicsr",          "lp64",  "riscv64", IsaKind::rv64im, IsaKind::rv64all},
        {"rv64ua", "rv64ia_zicsr",          "lp64",  "riscv64", IsaKind::rv64ia, IsaKind::rv64all},
        {"rv64mi", "rv64ic_zicsr",     "lp64",  "riscv64", IsaKind::rv64mi, IsaKind::rv64allsu,
         "-DCVM_TRAPS -DCVM_PMP", false, {"breakpoint"}, true},
        {"rv64si", "rv64ic_zicsr",     "lp64",  "riscv64", IsaKind::rv64si, IsaKind::rv64allsu,
         "-DCVM_TRAPS -DCVM_PMP -DCVM_SUPERVISOR", false, {}, true},
        {"rv32uf", "rv32if_zicsr_zifencei",  "ilp32", "riscv32", IsaKind::rv32f, IsaKind::rv32all},
        {"rv32ud", "rv32ifd_zicsr_zifencei", "ilp32", "riscv32", IsaKind::rv32d, IsaKind::rv32all,
         "-DCVM_TRAPS", false, {"move"}},
        {"rv64uf", "rv64if_zicsr_zifencei",  "lp64f", "riscv64", IsaKind::rv64f, IsaKind::rv64all},
        {"rv64ud", "rv64ifd_zicsr_zifencei", "lp64d", "riscv64", IsaKind::rv64d, IsaKind::rv64all},
        {"rv32zicsr", "rv32i_zicsr", "ilp32", "riscv32", IsaKind::rv32i, IsaKind::rv32ma,
         "-DCVM_TRAPS", true},
        {"rv64zicsr", "rv64i_zicsr", "lp64",  "riscv64", IsaKind::rv64i, IsaKind::rv64ma,
         "-DCVM_TRAPS", true},
    };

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
            "-I tests/guest/rvtests/env -I {2}/env -I {2}/isa/macros/scalar -T {2}/env/p/link.ld "
            "-o {3}.elf {6} {7}/{4}/{5}.S 2>/dev/null",
            s.march, s.mabi, rt, elf, s.dir, n, s.defines, isa_root);
        const int cc_rc = std::system(cc.c_str());
        if (cc_rc != 0)
            return {n, 1, std::format("BUILD-ERR rc={} cmd={}", cc_rc, cc)};

        Result base;
        try {
            base = run_one(s.kind, elf + ".elf");
        } catch (const std::exception& e) {
            return {n, 1, std::format("LOAD-ERR  {}", e.what())};
        }

        // 本地快速档（CVM_RVTESTS_MODE=local）：跳过 qemu，只验证本库侧
        // 与超集复跑都通过；完整差分（默认）再与 qemu 快照逐字节比对
        const bool local_only = [] {
            const char* m = std::getenv("CVM_RVTESTS_MODE");
            return m != nullptr && std::string_view{m} == "local";
        }();

        QemuResult q;
        if (!local_only) {
            q = run_qemu(elf + ".elf", dump, s.arch, port);
            if (!q.ok)
                return {n, s.tolerant ? 2 : 1, std::format("QEMU-ERR  {}", q.note)};

            if (base.verdict == Verdict::unsupported)
                return {n, 2, base.note};

            // p 环境骨架与上游 m 环境不完全等价：qemu 自己都到不了通过状态的
            // 用例计 N/A，不冤枉任何一侧
            if (q.testnum != 1)
                return {n, s.tolerant ? 2 : 1,
                        std::format("上游环境不适用（qemu gp={:#x}）", q.testnum)};

            const std::string d = diff_of(base.mem, q.mem);
            if (!d.empty())
                return {n, 1, d};
            if (base.testnum != 1 || q.testnum != 1)
                return {n, 1, std::format("TESTNUM cvm={} qemu={}", base.testnum, q.testnum)};
        } else if (base.verdict == Verdict::unsupported) {
            return {n, 2, base.note};
        }

        // 超集复跑：只跑 cvm 侧，与同一份 qemu 快照比对
        Result sup;
        try {
            sup = run_one(s.superset, elf + ".elf");
        } catch (const std::exception& e) {
            return {n, 1, std::format("超集装载失败 {}", e.what())};
        }
        if (sup.verdict != Verdict::pass)
            return {n, 1, std::format("超集{}：{}",
                                      sup.verdict == Verdict::unsupported ? "未实现" : "失败", sup.note)};
        if (local_only)
            return {n, 0, std::format("{:>8} 步  本地与超集通过（gp={}）", base.steps, base.testnum)};

        const std::string sd = diff_of(sup.mem, q.mem);
        if (!sd.empty())
            return {n, 1, std::format("超集 {}", sd)};
        if (sup.testnum != 1)
            return {n, 1, std::format("超集 TESTNUM={}", sup.testnum)};

        return {n, 0, std::format("{:>8} 步  内存与超集一致", base.steps)};
    }

    } // namespace

int main(int argc, char** argv) {
    // HOME 在 Windows 上通常不存在，USERPROFILE 才是本机主目录；两者都缺就当作
    // 「没装 riscv-tests」，而不是拿空指针去构造 string
    const std::string rt = [] {
        if (const char* e = std::getenv("RISCV_TESTS"))
            return std::string{e};
        for (const char* name : {"HOME", "USERPROFILE"})
            if (const char* h = std::getenv(name))
                return std::string{h} + "/tools/riscv-tests";
        return std::string{};
    }();
    if (rt.empty() || !std::filesystem::exists(rt + "/isa/rv32ui")) {
        std::printf("SKIP  找不到 riscv-tests，设置 RISCV_TESTS 指向仓库根: %s\n", rt.c_str());
        return 77;
    }

    // 用例逐个靠交叉 gcc 现编；工具链缺失时整档跳过，不逐条报编译失败
    try {
        cvm2test::require_tool("riscv64-unknown-elf-gcc");
    } catch (const cvm2test::skipped& s) {
        std::printf("SKIP  %s\n", s.why.c_str());
        return 77;
    }

    const std::string filter = argc > 1 ? argv[1] : "";
    const std::string out    = std::string(CVM_TEST_OUTPUT_DIR) + "/differential/riscv-tests";
    std::filesystem::create_directories(out);

    int total_pass = 0, total_fail = 0, total_na = 0;

    for (const auto& s : kSuites) {
        if (!filter.empty() && filter != s.dir)
            continue;

        std::vector<std::string> names;
        const std::string        isa_root = s.local ? "tests/guest/rvtests/isa" : rt + "/isa";
        for (const auto& e : std::filesystem::directory_iterator(isa_root + "/" + s.dir)) {
            const std::string stem = e.path().stem().string();
            if (e.path().extension() == ".S" &&
                std::ranges::find(s.skips, stem) == s.skips.end())
                names.push_back(stem);
        }
        std::sort(names.begin(), names.end());

        std::filesystem::create_directories(out + "/" + s.dir);

        std::printf("\n[%s] %zu 个用例（-march=%s%s）\n", s.dir, names.size(), s.march,
                    s.skips.size() == 0 ? "" : std::format("，跳过 {}", std::string_view{*s.skips.begin()}).c_str());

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
