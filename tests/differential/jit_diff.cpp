// Standalone differential runner for the x86-64 JIT (RV64IMAC bare-metal guests).
//
// For every guest ELF this program runs:
//   1. cvm2::vm        (interpreter reference)
//   2. cvm2::jit::jit_vm<x86_64::backend>   (same ISA tag list)
//   3. qemu-system-riscv64 -M virt via qemu_state.sh (gdb breakpoint at `_stop`)
// and compares final GPRs x0..x31, the PC and a 48 KiB physical memory window
// (data page, result page, patch/self-modifying-code page) byte for byte.
//
// Suite B additionally contains a host-driven Sv39 alias test: the guest text
// page is mapped at VA 0x10000 and at VA 0x40010000 (same PA) and a function
// containing AUIPC is called through both VAs.  It compares interpreter and JIT
// state directly and checks that the two aliases actually produced different
// AUIPC values 0x40000000 apart.
//
// Usage:
//   jit_diff --root out/session/jit-diff [--suite all|a|b] [--count 300]
//            [--jobs 8] [--filter substr] [--no-qemu] [--json results.jsonl]
//
// Exit code: 0 when every selected case passed, 1 when any case failed, 2 on
// command line error.  Host-side run loop / QEMU helper are intentionally
// independent of tests/framework.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/jit_vm.hpp"

namespace {

    namespace fs = std::filesystem;

    constexpr std::uint64_t kDumpBase  = 0x8000'8000;
    constexpr std::uint64_t kDumpSize  = 0xC000; // data + result + patch pages
    constexpr std::uint64_t kGuestMem  = 0x8002'0000;
    constexpr std::uint64_t kMaxSteps  = 5'000'000;

    namespace isa    = cvm2::isa;
    using GuestVm    = cvm2::vm<isa::rv64i, isa::m, isa::c, isa::zifencei>;
    using GuestJit   = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, isa::rv64i, isa::m, isa::c,
                                         isa::zifencei>;

    // ------------------------------------------------------------ common state

    struct State {
        std::string                           how  = "not-run"; // reached|trap|budget|wait|load|snapshot
        std::string                           note;
        std::array<std::uint64_t, 32>         x{};
        std::uint64_t                         pc             = 0;
        std::uint64_t                         steps          = 0;
        std::uint64_t                         jit_steps      = 0;
        std::uint64_t                         fallback_steps = 0;
        std::uint64_t                         blocks         = 0;
        std::uint64_t                         translated     = 0;
        std::uint64_t                         entries        = 0;
        std::uint64_t                         fallback_calls = 0;
        std::vector<std::uint8_t>             mem;
    };

    std::string trap_note(const cvm2::trap& t, std::uint64_t pc) {
        if (const auto* e = std::get_if<cvm2::illegal_instruction>(&t))
            return std::format("illegal instruction {:#010x} @ {:#x}", e->inst, pc);
        if (const auto* e = std::get_if<cvm2::memory_fault>(&t))
            return std::format("memory fault kind={} addr={:#x} len={} @ {:#x}",
                               static_cast<int>(e->kind), e->addr, e->len, pc);
        if (const auto* e = std::get_if<cvm2::misaligned_access>(&t))
            return std::format("misaligned access addr={:#x} @ {:#x}", e->addr, pc);
        if (const auto* e = std::get_if<cvm2::page_fault>(&t))
            return std::format("page fault vaddr={:#x} @ {:#x}", e->vaddr, pc);
        if (const auto* e = std::get_if<cvm2::environment_call>(&t))
            return std::format("environment call len={} @ {:#x}", e->len, pc);
        return std::format("trap @ {:#x}", pc);
    }

    template <class VM>
    void run_loop(VM& m, std::uint64_t stop, State& st) {
        std::uint64_t steps = 0;
        for (;;) {
            if (steps >= kMaxSteps) {
                st.how = "budget";
                break;
            }
            if (m.waiting()) {
                st.how = "wait";
                break;
            }
            if (static_cast<std::uint64_t>(m.pc()) == stop) {
                st.how = "reached";
                break;
            }
            const std::uint64_t pc0 = static_cast<std::uint64_t>(m.pc());
            auto                t   = m.step();
            if (t) {
                st.how  = "trap";
                st.note = trap_note(*t, pc0);
                break;
            }
            if constexpr (requires { m.last_total_steps(); }) {
                std::uint64_t total = m.last_total_steps();
                std::uint64_t jit   = m.last_steps();
                if (jit > total)
                    jit = total;
                if (total == 0) // defensive progress accounting
                    total = 1;
                st.jit_steps += jit;
                st.fallback_steps += total - jit;
                steps += total;
            } else {
                ++steps;
            }
        }
        st.steps = steps;
    }

    template <class VM>
    void snapshot(VM& m, State& st, std::uint64_t base, std::uint64_t size) {
        for (std::size_t i = 0; i < 32; ++i)
            st.x[i] = static_cast<std::uint64_t>(m.regs().x.x[i]);
        st.pc = static_cast<std::uint64_t>(m.pc());
        st.mem.resize(static_cast<std::size_t>(size));
        if (m.mem().read(base, st.mem.data(), size)) {
            st.how  = "snapshot";
            st.note = std::format("physical memory read failed at {:#x} size {:#x}", base, size);
        }
    }

    // ------------------------------------------------------------ cvm runs

    State run_interpreter(const std::string& elf) {
        State   st;
        GuestVm m(kGuestMem);
        auto    loaded = cvm2::load::load_vm(m, elf, true);
        if (loaded.err.state != cvm2::load::load_fault::kind::none) {
            st.how  = "load";
            st.note = std::format("load_vm failed kind={} at {:#x}",
                                  static_cast<int>(loaded.err.state), loaded.err.at);
            return st;
        }
        run_loop(m, loaded.img.stop, st);
        snapshot(m, st, kDumpBase, kDumpSize);
        return st;
    }

    State run_jit(const std::string& elf) {
        State    st;
        GuestJit j(kGuestMem);
        auto     loaded = cvm2::load::load_vm(j.inner(), elf, true);
        if (loaded.err.state != cvm2::load::load_fault::kind::none) {
            st.how  = "load";
            st.note = std::format("load_vm failed kind={} at {:#x}",
                                  static_cast<int>(loaded.err.state), loaded.err.at);
            return st;
        }
        run_loop(j, loaded.img.stop, st);
        snapshot(j, st, kDumpBase, kDumpSize);
        st.blocks     = j.blocks_created();
        st.translated = j.instructions_translated();
        st.entries    = j.jit_entries();
        st.fallback_calls = j.jit_fallbacks();
        return st;
    }

    /// Empty string means exact equality; otherwise first difference.
    std::string compare_states(const State& a, const State& b, std::uint64_t base) {
        if (a.how != b.how)
            return std::format("how {} ({}) vs {} ({})", a.how, a.note, b.how, b.note);
        if (a.pc != b.pc)
            return std::format("pc {:#018x} vs {:#018x}", a.pc, b.pc);
        for (std::size_t i = 0; i < 32; ++i)
            if (a.x[i] != b.x[i])
                return std::format("x{} {:#018x} vs {:#018x}", i, a.x[i], b.x[i]);
        if (a.mem.size() != b.mem.size())
            return std::format("memory window size {} vs {}", a.mem.size(), b.mem.size());
        for (std::size_t i = 0; i < a.mem.size(); ++i)
            if (a.mem[i] != b.mem[i])
                return std::format("mem[{:#x}] {:#04x} vs {:#04x}", base + i,
                                   static_cast<unsigned>(a.mem[i]),
                                   static_cast<unsigned>(b.mem[i]));
        return {};
    }

    // ------------------------------------------------------------ host helpers

    std::string to_wsl(std::string p) {
        std::replace(p.begin(), p.end(), '\\', '/');
        if (p.size() > 1 && p[1] == ':') {
            const char d = static_cast<char>(std::tolower(static_cast<unsigned char>(p[0])));
            p            = std::string("/mnt/") + d + p.substr(2);
        }
        return p;
    }

    std::string quote(const std::string& s) { return "\"" + s + "\""; }

    std::string wsl_command(const fs::path& root, const std::string& script,
                            const std::vector<std::string>& args) {
        const char* distro = std::getenv("JIT_DIFF_WSL_DISTRO");
        std::string cmd    = "wsl.exe -d ";
        cmd += distro != nullptr ? distro : "Debian";
        cmd += " -u root -- bash " + quote(to_wsl((root / script).string()));
        for (const auto& a : args)
            cmd += " " + quote(a);
        return cmd;
    }

    bool read_binary(const fs::path& p, std::vector<std::uint8_t>& out, std::size_t want) {
        std::ifstream in(p, std::ios::binary);
        if (!in)
            return false;
        out.resize(want);
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(want));
        return in.gcount() == static_cast<std::streamsize>(want);
    }

    bool parse_qemu_regs(const fs::path& path, State& st, std::string& err) {
        std::ifstream in(path);
        if (!in) {
            err = "register dump missing";
            return false;
        }
        std::uint32_t mask = 0;
        bool          pc   = false;
        std::string   line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.size() > 3 && line[0] == 'p' && line[1] == 'c' && line[2] == '=') {
                try {
                    st.pc = std::stoull(line.substr(3), nullptr, 0);
                } catch (...) {
                    continue;
                }
                pc = true;
            } else if (line.size() > 4 && line[0] == 'x' && line[1] >= '0' && line[1] <= '9') {
                const std::size_t eq = line.find('=');
                if (eq == std::string::npos || eq > 4)
                    continue;
                try {
                    const int idx = std::stoi(line.substr(1, eq - 1));
                    if (idx < 0 || idx >= 32)
                        continue;
                    st.x[static_cast<std::size_t>(idx)] = std::stoull(line.substr(eq + 1), nullptr, 0);
                    mask |= std::uint32_t{1} << idx;
                } catch (...) {
                    continue;
                }
            }
        }
        if (!pc || mask != 0xFFFF'FFFFu) {
            err = std::format("incomplete QEMU registers pc={} mask={:#x}", pc, mask);
            return false;
        }
        st.how = "reached";
        return true;
    }

    // ------------------------------------------------------------ job/result

    struct CaseJob {
        std::string suite;
        std::string kind; // random | directed | alias
        std::string name;
        std::string elf;
        int         seed = -1;
    };

    struct CaseResult {
        CaseJob       job;
        State         interp;
        State         jit;
        State         qemu;
        std::string   status = "FAIL";
        std::string   note;
        std::string   cmp_jit;
        std::string   cmp_qemu;
        bool          qemu_ran = false;
    };

    // ------------------------------------------------------------ QEMU

    void run_qemu(const fs::path& root, const CaseJob& job, int port, CaseResult& r) {
        const fs::path regs = root / "qemu" / (job.name + ".regs");
        const fs::path mem  = root / "qemu" / (job.name + ".mem");
        fs::create_directories(root / "qemu");
        std::error_code ec;
        fs::remove(regs, ec);
        fs::remove(mem, ec);
        fs::remove(regs.string() + ".log", ec);

        const std::string cmd =
            wsl_command(root, "qemu_state.sh",
                        {to_wsl(job.elf), to_wsl(regs.string()), to_wsl(mem.string()),
                         std::to_string(port)});
        const int rc = std::system(cmd.c_str());
        if (rc != 0) {
            r.note += std::format(" qemu_rc={}", rc);
            return;
        }
        std::string err;
        if (!parse_qemu_regs(regs, r.qemu, err)) {
            r.note += " qemu: " + err;
            return;
        }
        if (!read_binary(mem, r.qemu.mem, kDumpSize)) {
            r.note += " qemu: memory dump missing or short";
            return;
        }
        r.qemu_ran = true;
    }

    // ------------------------------------------------------------ failure artifacts

    void save_failure_artifacts(const fs::path& root, CaseResult& r) {
        std::error_code ec;
        const fs::path  faildir = root / "failures";
        fs::create_directories(faildir, ec);
        const fs::path elf = r.job.elf;
        const fs::path s   = fs::path(elf).replace_extension(".s");
        if (fs::exists(elf, ec))
            fs::copy_file(elf, faildir / (r.job.name + ".elf"),
                          fs::copy_options::overwrite_existing, ec);
        if (fs::exists(s, ec))
            fs::copy_file(s, faildir / (r.job.name + ".s"),
                          fs::copy_options::overwrite_existing, ec);
        if (fs::exists(elf, ec)) {
            const fs::path dis = faildir / (r.job.name + ".dis");
            const std::string cmd =
                wsl_command(root, "disasm.sh", {to_wsl(elf.string()), to_wsl(dis.string())});
            (void)std::system(cmd.c_str());
        }
    }

    // ------------------------------------------------------------ one normal case

    CaseResult run_case(const fs::path& root, const CaseJob& job, int port, bool no_qemu) {
        CaseResult r;
        r.job = job;

        r.interp = run_interpreter(job.elf);
        r.jit    = run_jit(job.elf);

        if (r.interp.how != "reached") {
            r.note = std::format("interp {} ({})", r.interp.how, r.interp.note);
            r.cmp_jit = r.cmp_qemu = "not-compared";
            save_failure_artifacts(root, r);
            return r;
        }
        if (r.jit.how != "reached") {
            r.note = std::format("jit {} ({})", r.jit.how, r.jit.note);
            r.cmp_jit = r.cmp_qemu = "not-compared";
            save_failure_artifacts(root, r);
            return r;
        }

        r.cmp_jit = compare_states(r.interp, r.jit, kDumpBase);
        if (!r.cmp_jit.empty())
            r.note += " interp/jit: " + r.cmp_jit;
        if (r.jit.translated == 0 || r.jit.entries == 0)
            r.note += std::format(" jit-not-exercised translated={} entries={}",
                                  r.jit.translated, r.jit.entries);

        if (no_qemu) {
            r.cmp_qemu = "skipped";
        } else {
            run_qemu(root, job, port, r);
            if (r.qemu_ran) {
                r.cmp_qemu = compare_states(r.interp, r.qemu, kDumpBase);
                if (!r.cmp_qemu.empty())
                    r.note += " qemu: " + r.cmp_qemu;
            } else {
                r.cmp_qemu = "qemu-error";
                if (r.note.empty())
                    r.note = "qemu did not produce a state";
            }
        }

        const bool ok = r.cmp_jit.empty() && (no_qemu || r.cmp_qemu.empty()) &&
                        r.jit.translated != 0 && r.jit.entries != 0;
        r.status = ok ? "PASS" : "FAIL";
        if (!ok)
            save_failure_artifacts(root, r);
        return r;
    }

    // ------------------------------------------------------------ Sv39 alias test

    using AliasVm  = cvm2::vm<isa::rv64i, isa::c, isa::zicsr, isa::zifencei, isa::sv39, isa::mode_u,
                              isa::mode_s>;
    using AliasJit = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, isa::rv64i, isa::c, isa::zicsr,
                                       isa::zifencei, isa::sv39, isa::mode_u, isa::mode_s>;

    constexpr std::uint64_t kAliasMem      = 0x200'0000; // 32 MiB, NAPOT PMP friendly
    constexpr std::uint64_t kAliasRoot     = 0x10'0000;
    constexpr std::uint64_t kAliasL1       = 0x10'1000;
    constexpr std::uint64_t kAliasL0       = 0x10'2000;
    constexpr std::uint64_t kAliasMret     = 0xC0'000;
    constexpr std::uint64_t kAliasDelta    = 0x4000'0000;
    constexpr std::uint64_t kAliasDumpBase = 0x2'0000;
    constexpr std::uint64_t kAliasDumpSize = 0x2000;
    constexpr std::uint64_t kAliasAliasBaseOfText = 0x10000 + kAliasDelta;

    template <class VM>
    bool prepare_alias(VM& m, const std::string& elf, std::uint64_t& stop, std::string& err) {
        auto loaded = cvm2::load::load_vm(m, elf, true);
        if (loaded.err.state != cvm2::load::load_fault::kind::none) {
            err = std::format("load_vm failed kind={}", static_cast<int>(loaded.err.state));
            return false;
        }
        stop = loaded.img.stop;
        if (loaded.img.entry != 0x1'0000) {
            err = std::format("alias guest entry {:#x} != 0x10000", loaded.img.entry);
            return false;
        }
        constexpr std::uint64_t V = 1 | 2 | 4 | 8 | (1ull << 6) | (1ull << 7); // V R W X A D
        constexpr std::uint64_t P = 1;
        const auto pte = [](std::uint64_t pa, std::uint64_t flags) {
            return ((pa >> 12) << 10) | flags;
        };
        bool bad = false;
        auto put64 = [&](std::uint64_t addr, std::uint64_t v) {
            if (m.mem().template store<std::uint64_t>(addr, v))
                bad = true;
        };
        put64(kAliasRoot + 0 * 8, pte(kAliasL1, P)); // VA 0x0000_0000 -> L1
        put64(kAliasRoot + 1 * 8, pte(kAliasL1, P)); // VA 0x4000_0000 -> same L1
        put64(kAliasL1 + 0 * 8, pte(kAliasL0, P));
        for (std::uint64_t i = 0; i < 512; ++i)
            put64(kAliasL0 + i * 8, pte(i << 12, V)); // identity + alias, 2 MiB window
        if (bad) {
            err = "page-table write failed";
            return false;
        }
        const auto set_csr = [&](std::uint16_t a, std::uint64_t v) {
            m.regs().csr.write(a, v);
        };
        namespace ca = cvm2::detail::reg::csr_addr;
        // PMP registers live in the memory subsystem; sync() only propagates
        // privilege/SATP, so program them through the authoritative PMP object.
        m.mem().pmp().set_addr(0, ((kAliasMem / 2) - 1) >> 2);
        m.mem().pmp().set_cfg(0, 0x1F); // R|W|X|NAPOT over the whole RAM
        set_csr(ca::mtvec, 0);
        set_csr(ca::mepc, loaded.img.entry);
        set_csr(ca::mstatus, 1ull << 11); // MPP = S
        set_csr(ca::satp, (8ull << 60) | (kAliasRoot >> 12));
        m.regs().x.x[10] = kAliasAliasBaseOfText;
        if (m.mem().template store<std::uint32_t>(static_cast<std::uint64_t>(kAliasMret), 0x30200073u)) {
            err = "mret store failed";
            return false;
        }
        m.regs().pc = kAliasMret;
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        return true;
    }

    CaseResult run_alias(const fs::path& root, const CaseJob& job) {
        CaseResult r;
        r.job = job;
        std::string err;
        std::uint64_t stop_ref = 0, stop_jit = 0;

        AliasVm ref(kAliasMem);
        if (!prepare_alias(ref, job.elf, stop_ref, err)) {
            r.note = "alias interp setup: " + err;
            save_failure_artifacts(root, r);
            return r;
        }
        run_loop(ref, stop_ref, r.interp);
        snapshot(ref, r.interp, kAliasDumpBase, kAliasDumpSize);

        AliasJit jit(kAliasMem);
        if (!prepare_alias(jit.inner(), job.elf, stop_jit, err)) {
            r.note = "alias jit setup: " + err;
            save_failure_artifacts(root, r);
            return r;
        }
        run_loop(jit, stop_jit, r.jit);
        snapshot(jit, r.jit, kAliasDumpBase, kAliasDumpSize);
        r.jit.blocks     = jit.blocks_created();
        r.jit.translated = jit.instructions_translated();
        r.jit.entries    = jit.jit_entries();
        r.jit.fallback_calls = jit.jit_fallbacks();

        if (r.interp.how != "reached") {
            r.note = std::format("alias interp {} ({})", r.interp.how, r.interp.note);
            r.cmp_jit = "not-compared";
            save_failure_artifacts(root, r);
            return r;
        }
        if (r.jit.how != "reached") {
            r.note = std::format("alias jit {} ({})", r.jit.how, r.jit.note);
            r.cmp_jit = "not-compared";
            save_failure_artifacts(root, r);
            return r;
        }

        r.cmp_jit = compare_states(r.interp, r.jit, kAliasDumpBase);
        if (!r.cmp_jit.empty())
            r.note += " interp/jit: " + r.cmp_jit;

        // Sanity: the alias really ran, AUIPC used the runtime VA, and the five
        // calls produced VA1, VA2, VA1, VA2, VA1 values 0x40000000 apart.
        const std::size_t res_off = 0x21000 - kAliasDumpBase;
        auto qw = [&](std::size_t i) -> std::uint64_t {
            std::uint64_t v = 0;
            if (res_off + i * 8 + 8 <= r.interp.mem.size())
                std::memcpy(&v, r.interp.mem.data() + res_off + i * 8, 8);
            return v;
        };
        const auto s0 = qw(0), s1 = qw(4), s2 = qw(8), s3 = qw(12), s4 = qw(16);
        const auto v0 = qw(2), v1 = qw(6), v3 = qw(14);
        bool alias_ok = (s1 - s0 == kAliasDelta) && (s2 == s0) && (s3 == s1) && (s4 == s0);
        // x17 itself carries the per-call offset (index * 32), hence +32 / +96.
        alias_ok = alias_ok && (v1 - (v0 + 32) == kAliasDelta) && (v3 - (v0 + 96) == kAliasDelta);
        alias_ok = alias_ok && (r.interp.x[5] == 5);
        if (!alias_ok)
            r.note += std::format(" alias-sanity failed: auipc {:#x},{:#x},{:#x},{:#x},{:#x} "
                                  "resultVA {:#x},{:#x} x5={}",
                                  s0, s1, s2, s3, s4, v0, v1, r.interp.x[5]);
        if (r.jit.translated == 0 || r.jit.entries == 0)
            r.note += std::format(" jit-not-exercised translated={} entries={}",
                                  r.jit.translated, r.jit.entries);

        const bool ok = r.cmp_jit.empty() && alias_ok && r.jit.translated != 0 &&
                        r.jit.entries != 0;
        r.status  = ok ? "PASS" : "FAIL";
        r.cmp_qemu = "n/a(host-Sv39)";
        if (!ok)
            save_failure_artifacts(root, r);
        return r;
    }

    // ------------------------------------------------------------ reporting

    std::string json_escape(std::string_view s) {
        std::string o;
        for (const char c : s) {
            switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                    o += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
                else
                    o += c;
            }
        }
        return o;
    }

    double jit_share(const State& s) {
        return s.steps != 0 ? static_cast<double>(s.jit_steps) / static_cast<double>(s.steps) : 0.0;
    }

    void write_json(std::ofstream& out, const CaseResult& r) {
        out << "{\"suite\":\"" << json_escape(r.job.suite) << "\",\"kind\":\""
            << json_escape(r.job.kind) << "\",\"name\":\"" << json_escape(r.job.name) << "\"";
        if (r.job.seed >= 0)
            out << ",\"seed\":" << r.job.seed;
        out << ",\"status\":\"" << r.status << "\",\"note\":\"" << json_escape(r.note)
            << "\",\"cmp_jit\":\"" << json_escape(r.cmp_jit) << "\",\"cmp_qemu\":\""
            << json_escape(r.cmp_qemu) << "\",\"steps\":" << r.jit.steps
            << ",\"jit_steps\":" << r.jit.jit_steps
            << ",\"fallback_steps\":" << r.jit.fallback_steps
            << std::format(",\"jit_share\":{:.6f}", jit_share(r.jit))
            << ",\"blocks\":" << r.jit.blocks << ",\"translated\":" << r.jit.translated
            << ",\"entries\":" << r.jit.entries << ",\"fallback_calls\":" << r.jit.fallback_calls
            << ",\"interp_steps\":" << r.interp.steps
            << ",\"interp_pc\":" << r.interp.pc << ",\"jit_pc\":" << r.jit.pc
            << ",\"qemu_ran\":" << (r.qemu_ran ? "true" : "false") << "}\n";
    }

    struct Summary {
        std::uint64_t cases = 0, pass = 0, fail = 0;
        std::uint64_t qemu_compared = 0, qemu_pass = 0;
        std::uint64_t steps = 0, jit_steps = 0, fallback_steps = 0;
        std::uint64_t blocks = 0, translated = 0, entries = 0, fallback_calls = 0;
    };

    void add_summary(Summary& s, const CaseResult& r) {
        ++s.cases;
        r.status == "PASS" ? ++s.pass : ++s.fail;
        if (r.qemu_ran) {
            ++s.qemu_compared;
            if (r.cmp_qemu.empty())
                ++s.qemu_pass;
        }
        s.steps += r.jit.steps;
        s.jit_steps += r.jit.jit_steps;
        s.fallback_steps += r.jit.fallback_steps;
        s.blocks += r.jit.blocks;
        s.translated += r.jit.translated;
        s.entries += r.jit.entries;
        s.fallback_calls += r.jit.fallback_calls;
    }

    struct Args {
        std::string root   = "out/session/jit-diff";
        std::string suite  = "all";
        std::string filter;
        std::string json;
        int         count  = 300;
        unsigned    jobs   = 8;
        int         port_base = 24000;
        bool        no_qemu = false;
    };

    bool parse_args(int argc, char** argv, Args& a) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view k = argv[i];
            auto need = [&](const char* name) -> const char* {
                if (i + 1 >= argc) {
                    std::cerr << "missing value for " << name << "\n";
                    return nullptr;
                }
                return argv[++i];
            };
            if (k == "--root") {
                if (const char* v = need("--root")) a.root = v; else return false;
            } else if (k == "--suite") {
                if (const char* v = need("--suite")) a.suite = v; else return false;
            } else if (k == "--filter") {
                if (const char* v = need("--filter")) a.filter = v; else return false;
            } else if (k == "--json") {
                if (const char* v = need("--json")) a.json = v; else return false;
            } else if (k == "--count") {
                if (const char* v = need("--count")) a.count = std::atoi(v); else return false;
            } else if (k == "--jobs") {
                if (const char* v = need("--jobs")) a.jobs = static_cast<unsigned>(std::atoi(v)); else return false;
            } else if (k == "--port-base") {
                if (const char* v = need("--port-base")) a.port_base = std::atoi(v); else return false;
            } else if (k == "--no-qemu") {
                a.no_qemu = true;
            } else if (k == "--help" || k == "-h") {
                std::cout << "jit_diff --root DIR [--suite all|a|b] [--count N] [--jobs N] "
                             "[--filter SUBSTR] [--no-qemu] [--json FILE]\n";
                std::exit(0);
            } else {
                std::cerr << "unknown argument " << k << "\n";
                return false;
            }
        }
        return a.suite == "all" || a.suite == "a" || a.suite == "b";
    }

} // namespace

int main(int argc, char** argv) {
    Args args;
    if (!parse_args(argc, argv, args)) {
        std::cerr << "usage: jit_diff --root DIR [--suite all|a|b] [--count N] [--jobs N]\n";
        return 2;
    }
    const auto t0 = std::chrono::steady_clock::now();

    std::error_code      ec;
    const fs::path       root = fs::absolute(args.root, ec);
    fs::create_directories(root / "qemu", ec);
    fs::create_directories(root / "failures", ec);

    std::vector<CaseJob> jobs;
    if (args.suite == "all" || args.suite == "a") {
        for (int i = 0; i < args.count; ++i) {
            char name[32];
            std::snprintf(name, sizeof(name), "seed_%04d", i);
            CaseJob j;
            j.suite = "A";
            j.kind  = "random";
            j.name  = name;
            j.seed  = i;
            j.elf   = (root / "guests" / (std::string(name) + ".elf")).string();
            jobs.push_back(std::move(j));
        }
    }
    if (args.suite == "all" || args.suite == "b") {
        std::vector<fs::path> elfs;
        if (fs::exists(root / "directed", ec)) {
            for (const auto& e : fs::directory_iterator(root / "directed", ec)) {
                if (!e.is_regular_file() || e.path().extension() != ".elf")
                    continue;
                const std::string stem = e.path().stem().string();
                if (stem.starts_with("alias_"))
                    continue;
                elfs.push_back(e.path());
            }
        }
        std::sort(elfs.begin(), elfs.end());
        for (const auto& p : elfs) {
            CaseJob j;
            j.suite = "B";
            j.kind  = "directed";
            j.name  = p.stem().string();
            j.elf   = p.string();
            jobs.push_back(std::move(j));
        }
    }
    if (!args.filter.empty()) {
        std::erase_if(jobs, [&](const CaseJob& j) { return j.name.find(args.filter) == std::string::npos; });
    }

    unsigned nthreads = std::clamp(args.jobs, 1u, 8u); // 8 write-hook slots per process
    std::vector<CaseResult> results(jobs.size());
    std::atomic<std::size_t> next{0};
    auto worker = [&](unsigned tid) {
        const int port = args.port_base + static_cast<int>(tid);
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= jobs.size())
                return;
            results[i] = run_case(root, jobs[i], port, args.no_qemu);
        }
    };
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < nthreads; ++t)
            pool.emplace_back(worker, t);
        for (auto& t : pool)
            t.join();
    }

    // Host-driven Sv39 alias test (Suite B).
    if (args.suite == "all" || args.suite == "b") {
        CaseJob j;
        j.suite = "B";
        j.kind  = "alias";
        j.name  = "alias_sv39";
        j.elf   = (root / "directed" / "alias_sv39.elf").string();
        if (args.filter.empty() || j.name.find(args.filter) != std::string::npos)
            results.push_back(run_alias(root, j));
    }

    const fs::path json_path = args.json.empty() ? root / "results.jsonl" : fs::path(args.json);
    std::ofstream  json(json_path, std::ios::binary | std::ios::trunc);
    if (!json) {
        std::cerr << "cannot write " << json_path.string() << "\n";
        return 2;
    }

    Summary all, sa, sb;
    for (const auto& r : results) {
        write_json(json, r);
        add_summary(all, r);
        add_summary(r.job.suite == "A" ? sa : sb, r);
        std::cout << std::format("{:<4} {:<3} {:<20} steps={:<8} jit={:<8} fallback={:<7} "
                                 "share={:5.1f}% xlate={:<6} blocks={:<5} entries={:<7} {}{}\n",
                                 r.status, r.job.suite, r.job.name, r.jit.steps, r.jit.jit_steps,
                                 r.jit.fallback_steps, jit_share(r.jit) * 100.0, r.jit.translated,
                                 r.jit.blocks, r.jit.entries,
                                 r.note.empty() ? "" : "note: ", r.note);
    }
    json.close();

    auto print_summary = [](const char* tag, const Summary& s) {
        const double share = s.steps != 0 ? 100.0 * double(s.jit_steps) / double(s.steps) : 0.0;
        std::cout << std::format(
            "[{}] cases={} pass={} fail={} qemu_compared={} qemu_match={}\n"
            "       guest_steps={} jit_steps={} fallback_steps={} jit_share={:.2f}% "
            "translated={} blocks={} jit_entries={} fallback_calls={}\n",
            tag, s.cases, s.pass, s.fail, s.qemu_compared, s.qemu_pass, s.steps, s.jit_steps,
            s.fallback_steps, share, s.translated, s.blocks, s.entries, s.fallback_calls);
    };
    print_summary("Suite A", sa);
    print_summary("Suite B", sb);
    print_summary("ALL", all);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << std::format("json: {}\nelapsed: {:.1f} s\n", json_path.string(), secs);
    return all.fail == 0 ? 0 : 1;
}
