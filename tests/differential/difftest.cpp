// 差分测试：以 qemu-riscv32/64 为语义基准，比对本项目的执行结果。
//
// 流程：按用例表生成 .s → WSL 内 GCC 汇编链接 → objdump 取每条被测指令的
// 权威机器码与地址 → qemu 执行并 dump 寄存器/内存 → 本项目执行同一机器码 →
// 逐字段比对。编码与语义两个层面都由外部真工具给出答案，不存在自证。

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "cvm2/cvm2.hpp"

namespace {

    constexpr std::uint32_t text_base    = 0x10000;
    constexpr std::uint32_t data_base    = 0x20000;
    constexpr std::uint32_t data_size    = 0x1000;
    constexpr std::uint32_t sample_off   = 0x30; ///< 采样区起点在 data 内的偏移
    constexpr std::uint32_t sample_size  = 96;   ///< 采样区字节数，覆盖正负小偏移
    constexpr std::uint32_t base_in_data = 0x40; ///< 基址寄存器指向 data_base + 该偏移
    constexpr std::uint64_t taken_mark   = 0x5A5A5A5AULL; ///< 分支命中的标记值

    /// 一条被测指令及其初值
    struct Case {
        std::string                   text;      ///< 汇编形式
        std::array<std::uint64_t, 31> init{};    ///< x0..x30 初值
        bool                          branch    = false; ///< 会改变 pc，dump 前需汇合
        int                           base_reg   = 0;    ///< 非零表示该寄存器指向 data 区
        bool                          rvc        = false; ///< 用 2 字节压缩指令
        bool                          skip_qemu  = false; ///< 会真陷入外部环境，只本地执行
        int                           target_reg = 0;    ///< 非零表示该寄存器存分支目标地址
    };

    /// 每条用例在输出区占用的字节数：31 个寄存器 + pc + 采样区
    struct Layout {
        std::uint32_t w;    ///< 寄存器宽度
        std::uint32_t regs; ///< 31 个寄存器的字节数
        std::uint32_t slot; ///< 单例字节数
    };

    constexpr Layout layout_of(std::uint32_t w) {
        const std::uint32_t regs = 31 * w;
        const std::uint32_t raw  = regs + w + sample_size;
        return {w, regs, (raw + 31) / 32 * 32};
    }

    std::string to_wsl(std::string p) {
        for (auto& c : p)
            if (c == '\\')
                c = '/';
        if (p.size() > 1 && p[1] == ':') {
            const char d = static_cast<char>(std::tolower(static_cast<unsigned char>(p[0])));
            return std::format("/mnt/{}{}", d, p.substr(2));
        }
        return p;
    }

    std::string read_file(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    void write_file(const std::string& path, const std::string& s) {
        std::ofstream out(path, std::ios::binary);
        out << s;
    }

    std::string trim(std::string s) {
        const auto not_space = [](unsigned char c) { return !std::isspace(c); };
        s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
        s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
        return s;
    }

    std::string out_addr(std::size_t k, const Layout& L) {
        return std::format("{}", data_base + data_size + k * L.slot);
    }

    // ---------------------------------------------------------------- 汇编生成

    std::string fill_loop() {
        return std::format(
            "    la   x5, DATA_BASE+0\n"
            "    li   x7, {}\n"
            "    li   x28, 0\n"
            "1:  slli x29, x28, 5\n"
            "    slli x30, x28, 2\n"
            "    add  x29, x29, x30\n"
            "    add  x29, x29, x28\n"
            "    addi x29, x29, 11\n"
            "    andi x29, x29, 255\n"
            "    sb   x29, 0(x5)\n"
            "    addi x5, x5, 1\n"
            "    addi x28, x28, 1\n"
            "    blt  x28, x7, 1b\n",
            data_size);
    }

    /// 紧贴被测指令之后记录 pc，故 x30 原值先落盘再被 auipc 覆盖
    std::string dump_block(std::size_t k, const Layout& L) {
        (void)k;
        const char* st = L.w == 4 ? "sw" : "sd";
        const char* ld = L.w == 4 ? "lw" : "ld";

        std::string s = std::format("    {}   x30, {}(x31)\n", st, 30 * L.w);
        s += "    auipc x30, 0\n";
        s += std::format("    {}   x30, {}(x31)\n", st, L.regs);
        for (std::uint32_t r = 0; r <= 29; ++r)
            s += std::format("    {}   x{}, {}(x31)\n", st, r, r * L.w);
        s += std::format(
            "    la   x29, DATA_BASE+{:#x}\n"
            "    addi x30, x31, {}\n"
            "    li   x28, {}\n"
            "2:  {}   x27, 0(x29)\n"
            "    {}   x27, 0(x30)\n"
            "    addi x29, x29, {}\n"
            "    addi x30, x30, {}\n"
            "    addi x28, x28, -1\n"
            "    bnez x28, 2b\n",
            sample_off, L.regs + L.w, sample_size / L.w, ld, st, L.w, L.w);
        return s;
    }

    std::string gen_asm(const std::vector<Case>& cases, const Layout& L) {
        std::string              s = "    .section .text\n    .globl _start\n_start:\n";
        std::vector<std::size_t> deferred; // 会真陷入外部环境的指令，放到退出之后
        s += fill_loop();

        for (std::size_t k = 0; k < cases.size(); ++k) {
            const Case& c = cases[k];
            if (c.skip_qemu) {
                deferred.push_back(k);
                continue;
            }
            s += std::format("\n    .option {}\n    la   x31, {}\n", c.rvc ? "rvc" : "norvc", out_addr(k, L));
            for (std::uint32_t r = 1; r <= 30; ++r) {
                if (c.base_reg != 0 && r == static_cast<std::uint32_t>(c.base_reg))
                    s += std::format("    la   x{}, DATA_BASE+{:#x}\n", r, base_in_data);
                else if (c.target_reg != 0 && r == static_cast<std::uint32_t>(c.target_reg))
                    s += std::format("    la   x{}, case_{}_taken\n", r, k);
                else
                    s += std::format("    li   x{}, {:#x}\n", r, c.init[r]);
            }

            // 分支目标用占位符，生成时才知道用例序号
            std::string       body  = c.text;
            const std::string taken = std::format("case_{}_taken", k);
            for (auto p = body.find("{T}"); p != std::string::npos; p = body.find("{T}", p))
                body.replace(p, 3, taken);

            // 标签必须紧贴被测指令，objdump 只列标签后的第一条，解析靠它定位
            s += std::format("case_{}:\n    {}\n", k, body);

            if (c.branch)
                s += std::format(
                    "    j    case_{0}_join\ncase_{0}_taken:\n    li   x1, {1:#x}\ncase_{0}_join:\n",
                    k, taken_mark);
            s += dump_block(k, L);
        }

        s += std::format(
            "    li   a0, 1\n"
            "    la   a1, {}\n"
            "    li   a2, {}\n"
            "    li   a7, 64\n"
            "    ecall\n"
            "    li   a0, 0\n"
            "    li   a7, 93\n"
            "    ecall\n",
            data_base + data_size, cases.size() * L.slot);

        // 执行不到的区段：只为让 objdump 给出权威编码
        for (const std::size_t k : deferred)
            s += std::format("\n    .option {}\ncase_{}:\n    {}\n",
                             cases[k].rvc ? "rvc" : "norvc", k, cases[k].text);

        s += std::format("\n    .section .data\n    .align 4\nDATA_BASE:\n    .space {}\n",
                         data_size + cases.size() * L.slot);
        return s;
    }

    // ---------------------------------------------------------------- 外部工具

    struct Dis {
        std::uint64_t addr = 0;
        std::uint32_t raw  = 0;
        std::uint32_t len  = 0;
    };

    struct Parsed {
        std::map<std::size_t, Dis>           inst;  ///< 每条用例的被测指令
        std::map<std::size_t, std::uint64_t> taken; ///< case_n_taken 的地址
    };

    /// 解析 objdump -d。标签行形如 `000124e6 <case_22>:`，指令行形如
    /// `   124e6:\t123452b7\tlui t0,0x12345`；后者可能带 `<case_22+0x88>` 注释，
    /// 故用「标签的 < 是否在行内第一个冒号之前」来区分，再按地址回查指令。
    Parsed parse_dis(const std::string& text) {
        Parsed                               out;
        std::map<std::uint64_t, Dis>         insns;
        std::map<std::size_t, std::uint64_t> label;
        std::size_t                          pos = 0;

        while (pos < text.size()) {
            const std::size_t eol  = text.find('\n', pos);
            const std::string line = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            pos                    = eol == std::string::npos ? text.size() : eol + 1;

            const std::size_t colon = line.find(':');
            const std::size_t tag   = line.find("<case_");

            if (tag != std::string::npos && (colon == std::string::npos || tag < colon)) {
                std::size_t p = tag + 6;
                std::size_t n = 0;
                while (p < line.size() && std::isdigit(static_cast<unsigned char>(line[p])))
                    n = n * 10 + static_cast<std::size_t>(line[p++] - '0');
                if (p >= line.size())
                    continue;
                if (line[p] != '>' && line[p] != '_')
                    continue;

                const std::uint64_t addr = std::stoull(trim(line.substr(0, tag)), nullptr, 16);
                if (line[p] == '_') {
                    // 只有 case_n_taken 有效；case_n_join 与它同址，不能覆盖
                    if (line.compare(p + 1, 5, "taken") == 0)
                        out.taken[n] = addr;
                } else {
                    label[n] = addr;
                }
                continue;
            }

            if (colon == std::string::npos)
                continue;
            const std::string addr_s = trim(line.substr(0, colon));
            const std::string rest   = trim(line.substr(colon + 1));
            const std::size_t sp     = rest.find_first_of(" \t");
            const std::string bytes  = trim(rest.substr(0, sp));
            if (addr_s.empty() || bytes.empty() || !std::isxdigit(static_cast<unsigned char>(bytes[0])))
                continue;

            Dis d;
            d.addr              = std::stoull(addr_s, nullptr, 16);
            d.raw               = static_cast<std::uint32_t>(std::stoull(bytes, nullptr, 16));
            d.len               = static_cast<std::uint32_t>(bytes.size() / 2);
            insns[d.addr]       = d;
        }

        for (const auto& [k, addr] : label) {
            const auto it = insns.find(addr);
            if (it != insns.end())
                out.inst[k] = it->second;
        }
        return out;
    }

    // ---------------------------------------------------------------- 模拟侧

    template <class Vram>
    void fill_mem(Vram& mem) {
        for (std::uint32_t i = 0; i < data_size; ++i)
            mem.template store<std::uint8_t>(data_base + i, static_cast<std::uint8_t>((i * 37 + 11) & 0xFF));
    }

    template <class T>
    T load_as(const std::string& buf, std::size_t off) {
        T v{};
        for (std::size_t i = 0; i < sizeof(T); ++i)
            v |= static_cast<T>(static_cast<unsigned char>(buf[off + i])) << (8 * i);
        return v;
    }


} // namespace

// ==================================================================== 用例表

namespace {

    constexpr std::uint64_t seed_of(std::uint32_t i, std::uint32_t w) {
        const std::uint64_t mask = w == 4 ? 0xFFFFFFFFULL : ~0ULL;
        return (0x9E3779B97F4A7C15ULL * (i + 1) + 0x12345678ULL) & mask;
    }

    Case mk(std::string text, std::uint32_t w) {
        Case c;
        c.text = std::move(text);
        for (std::uint32_t i = 0; i <= 30; ++i)
            c.init[i] = seed_of(i, w);
        return c;
    }

    /// RV32I 全表；初值刻意取非平凡值，保证符号 / 无符号 / 溢出都能区分
    std::vector<Case> cases_rv32i() {
        constexpr std::uint64_t NEG = 0xFFFFFFFBULL; // -5
        constexpr std::uint64_t POS = 0x00000007ULL;  // 7
        constexpr std::uint64_t MIN = 0x80000000ULL;  // INT32_MIN
        constexpr std::uint64_t FF  = 0xFFFFFFFFULL;  // -1
        std::vector<Case>       v;

        const auto iarith = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c = mk(t, 4);
            c.init[6] = a;
            c.init[7] = b;
            v.push_back(c);
        };
        const auto rarith = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c = mk(t, 4);
            c.init[6] = a;
            c.init[7] = b;
            v.push_back(c);
        };

        // I 型算术 / 逻辑 / 移位
        iarith("addi  x5, x6, -1234", 0x00001000ULL, POS);
        iarith("slti  x5, x6, -1000", NEG, POS);
        iarith("slti  x5, x6, 1000", NEG, POS);
        iarith("sltiu x5, x6, -1000", NEG, POS);
        iarith("sltiu x5, x6, 1000", POS, POS);
        iarith("xori  x5, x6, -1", MIN, POS);
        iarith("ori   x5, x6, 0x7ff", MIN, POS);
        iarith("andi  x5, x6, -256", NEG, POS);
        iarith("slli  x5, x6, 31", 0x00000003ULL, POS);
        iarith("srli  x5, x6, 4", MIN, POS);
        iarith("srai  x5, x6, 4", MIN, POS);
        iarith("srai  x5, x6, 31", NEG, POS);

        // R 型算术 / 逻辑 / 移位
        rarith("add  x5, x6, x7", MIN, FF);
        rarith("sub  x5, x6, x7", MIN, 1);
        rarith("sll  x5, x6, x7", 0x00000003ULL, 33);
        rarith("slt  x5, x6, x7", NEG, POS);
        rarith("sltu x5, x6, x7", NEG, POS);
        rarith("xor  x5, x6, x7", MIN, FF);
        rarith("srl  x5, x6, x7", MIN, 4);
        rarith("sra  x5, x6, x7", MIN, 4);
        rarith("or   x5, x6, x7", 0x0000FFFFULL, 0x00FF00FFULL);
        rarith("and  x5, x6, x7", 0x0000FFFFULL, 0x00FF00FFULL);

        // 高位立即数
        v.push_back(mk("lui   x5, 0x12345", 4));
        v.push_back(mk("auipc x5, 0x12345", 4));

        // 跳转
        {
            Case c = mk("jal   x5, {T}", 4);
            c.branch  = true;
            v.push_back(c);
        }
        {
            Case c = mk("jalr  x5, x6, 0", 4);
            c.branch = true;
            c.target_reg = 6;
            v.push_back(c);
        }

        // 条件分支：每条都造「成立」与「不成立」两种
        const auto br = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c = mk(t, 4);
            c.init[6] = a;
            c.init[7] = b;
            c.branch = true;
            v.push_back(c);
        };
        br("beq  x6, x7, {T}", POS, POS);
        br("beq  x6, x7, {T}", POS, NEG);
        br("bne  x6, x7, {T}", POS, NEG);
        br("bne  x6, x7, {T}", POS, POS);
        br("blt  x6, x7, {T}", NEG, POS);
        br("blt  x6, x7, {T}", POS, NEG);
        br("bge  x6, x7, {T}", POS, NEG);
        br("bge  x6, x7, {T}", NEG, POS);
        br("bltu x6, x7, {T}", POS, NEG);
        br("bltu x6, x7, {T}", NEG, POS);
        br("bgeu x6, x7, {T}", NEG, POS);
        br("bgeu x6, x7, {T}", POS, NEG);

        // 加载：偏移 4 / 8 处的字节高位为 1，专门区分符号扩展
        const auto load = [&](const char* t) {
            Case c   = mk(t, 4);
            c.base_reg = 6;
            v.push_back(c);
        };
        load("lb  x5, 4(x6)");
        load("lb  x5, 0(x6)");
        load("lh  x5, 4(x6)");
        load("lw  x5, 8(x6)");
        load("lbu x5, 4(x6)");
        load("lhu x5, 4(x6)");

        // 存储
        const auto store = [&](const char* t) {
            Case c     = mk(t, 4);
            c.base_reg = 6;
            c.init[7]  = 0xDEADBEEFULL;
            v.push_back(c);
        };
        store("sb x7, 8(x6)");
        store("sh x7, 10(x6)");
        store("sw x7, 12(x6)");

        // 内存序与环境
        v.push_back(mk("fence", 4));
        v.push_back(mk("fence.i", 4));
        {
            Case c  = mk("ecall", 4);
            c.skip_qemu = true;
            v.push_back(c);
        }
        {
            Case c  = mk("ebreak", 4);
            c.skip_qemu = true;
            v.push_back(c);
        }
        return v;
    }


    /// RV32C；压缩寄存器组固定在 x8–x15，访存用例的基址也随之切换
    std::vector<Case> cases_rv32c() {
        std::vector<Case> v;
        const auto        add = [&](const char* t, int base = 0) {
            Case c     = mk(t, 4);
            c.rvc      = true;
            c.base_reg = base;
            v.push_back(c);
        };

        add("c.addi4spn x8, sp, 60");
        // 散布位 inst[5] 与 inst[6] 对应 nzuimm[3] 与 [2]，两者取值不同的
        // 偏移才能暴露这两位写反的错误（60 的两位同为 1，交换后结果不变）
        add("c.addi4spn x8, sp, 4");
        add("c.addi4spn x8, sp, 8");
        add("c.addi4spn x8, sp, 20");
        add("c.addi4spn x8, sp, 24");
        add("c.lw   x8, 4(x9)", 9);
        {
            Case c     = mk("c.sw x8, 8(x9)", 4);
            c.rvc      = true;
            c.base_reg = 9;
            c.init[8]  = 0xDEADBEEFULL;
            v.push_back(c);
        }
        add("c.nop");
        add("c.addi x8, 3");
        add("c.li   x8, -5");
        add("c.addi16sp sp, 32");
        add("c.lui  x8, 0x12");
        add("c.srli x8, 3");
        add("c.srai x8, 3");
        add("c.andi x8, -8");
        add("c.sub  x8, x9");
        add("c.xor  x8, x9");
        add("c.or   x8, x9");
        add("c.and  x8, x9");
        add("c.slli x8, 3");
        add("c.lwsp x8, 8(sp)", 2);
        {
            Case c     = mk("c.swsp x8, 8(sp)", 4);
            c.rvc      = true;
            c.base_reg = 2;
            c.init[8]  = 0xCAFEBABEULL;
            v.push_back(c);
        }
        add("c.mv   x8, x9");
        add("c.add  x8, x9");

        const auto br = [&](const char* t, std::uint64_t a) {
            Case c   = mk(t, 4);
            c.rvc    = true;
            c.branch = true;
            c.init[8] = a;
            v.push_back(c);
        };
        br("c.j    {T}", 0);
        br("c.jal  {T}", 0);
        br("c.beqz x8, {T}", 0);
        br("c.beqz x8, {T}", 7);
        br("c.bnez x8, {T}", 7);
        br("c.bnez x8, {T}", 0);
        {
            Case c       = mk("c.jr   x8", 4);
            c.rvc        = true;
            c.branch     = true;
            c.target_reg = 8;
            v.push_back(c);
        }
        {
            Case c       = mk("c.jalr x8", 4);
            c.rvc        = true;
            c.branch     = true;
            c.target_reg = 8;
            v.push_back(c);
        }
        return v;
    }

    /// RV64I：初值取 64 位非平凡值，*W 指令专门用高位有值的操作数
    std::vector<Case> cases_rv64i() {
        constexpr std::uint64_t NEG = 0xFFFFFFFFFFFFFFFBULL; // -5
        constexpr std::uint64_t POS = 0x0000000000000007ULL; // 7
        constexpr std::uint64_t MIN = 0x8000000000000000ULL; // INT64_MIN
        constexpr std::uint64_t FF  = 0xFFFFFFFFFFFFFFFFULL; // -1
        constexpr std::uint64_t HI  = 0x123456789ABCDEF0ULL; // 高位非零
        std::vector<Case>       v;

        const auto rr = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c    = mk(t, 8);
            c.init[6] = a;
            c.init[7] = b;
            v.push_back(c);
        };

        rr("addi  x5, x6, -1234", 0x000000001000ULL, POS);
        rr("slti  x5, x6, -1000", NEG, POS);
        rr("sltiu x5, x6, -1000", NEG, POS);
        rr("xori  x5, x6, -1", HI, POS);
        rr("ori   x5, x6, 0x7ff", HI, POS);
        rr("andi  x5, x6, -256", NEG, POS);
        // 移位量 6 位：40 只在 RV64 合法，RV32 会丢掉高位
        rr("slli  x5, x6, 40", HI, POS);
        rr("srli  x5, x6, 40", 0xFF00000000000000ULL, POS);
        rr("srai  x5, x6, 40", 0xFF00000000000000ULL, POS);
        rr("slli  x5, x6, 63", 0x0000000000000003ULL, POS);
        rr("srai  x5, x6, 63", MIN, POS);

        rr("add  x5, x6, x7", MIN, FF);
        rr("sub  x5, x6, x7", MIN, 1);
        rr("sll  x5, x6, x7", 0x0000000000000003ULL, 65);
        rr("slt  x5, x6, x7", NEG, POS);
        rr("sltu x5, x6, x7", NEG, POS);
        rr("xor  x5, x6, x7", HI, FF);
        rr("srl  x5, x6, x7", MIN, 4);
        rr("sra  x5, x6, x7", MIN, 4);
        rr("or   x5, x6, x7", 0x00000000FFFFFFFFULL, HI);
        rr("and  x5, x6, x7", 0x00000000FFFFFFFFULL, HI);

        // *W：结果只保留低 32 位并符号扩展
        rr("addiw  x5, x6, -1", 0x000000007FFFFFFFULL, POS);
        rr("slliw  x5, x6, 3", 0x0000000012345678ULL, POS);
        rr("srliw  x5, x6, 3", 0x00000000F0000000ULL, POS);
        rr("sraiw  x5, x6, 3", 0x00000000F0000000ULL, POS);
        rr("addw   x5, x6, x7", 0x000000007FFFFFFFULL, 1);
        rr("subw   x5, x6, x7", 0x0000000000000000ULL, 1);
        rr("sllw   x5, x6, x7", 0x0000000012345678ULL, 3);
        rr("srlw   x5, x6, x7", 0x00000000F0000000ULL, 3);
        rr("sraw   x5, x6, x7", 0x00000000F0000000ULL, 3);

        v.push_back(mk("lui   x5, 0x12345", 8));
        v.push_back(mk("auipc x5, 0x12345", 8));

        {
            Case c   = mk("jal   x5, {T}", 8);
            c.branch = true;
            v.push_back(c);
        }
        {
            Case c       = mk("jalr  x5, x6, 0", 8);
            c.branch     = true;
            c.target_reg = 6;
            v.push_back(c);
        }

        const auto br = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c    = mk(t, 8);
            c.init[6] = a;
            c.init[7] = b;
            c.branch  = true;
            v.push_back(c);
        };
        br("beq  x6, x7, {T}", POS, POS);
        br("beq  x6, x7, {T}", POS, NEG);
        br("bne  x6, x7, {T}", POS, NEG);
        br("bne  x6, x7, {T}", POS, POS);
        br("blt  x6, x7, {T}", NEG, POS);
        br("blt  x6, x7, {T}", POS, NEG);
        br("bge  x6, x7, {T}", POS, NEG);
        br("bge  x6, x7, {T}", NEG, POS);
        br("bltu x6, x7, {T}", POS, NEG);
        br("bltu x6, x7, {T}", NEG, POS);
        br("bgeu x6, x7, {T}", NEG, POS);
        br("bgeu x6, x7, {T}", POS, NEG);

        const auto load = [&](const char* t) {
            Case c     = mk(t, 8);
            c.base_reg = 6;
            v.push_back(c);
        };
        load("lb  x5, 4(x6)");
        load("lb  x5, 0(x6)");
        load("lh  x5, 4(x6)");
        load("lw  x5, 8(x6)");
        load("ld  x5, 8(x6)");
        load("lbu x5, 4(x6)");
        load("lhu x5, 4(x6)");
        load("lwu x5, 8(x6)");

        const auto store = [&](const char* t) {
            Case c     = mk(t, 8);
            c.base_reg = 6;
            c.init[7]  = 0xDEADBEEFCAFEBABEULL;
            v.push_back(c);
        };
        store("sb x7, 8(x6)");
        store("sh x7, 10(x6)");
        store("sw x7, 12(x6)");
        store("sd x7, 16(x6)");

        v.push_back(mk("fence", 8));
        v.push_back(mk("fence.i", 8));
        {
            Case c      = mk("ecall", 8);
            c.skip_qemu = true;
            v.push_back(c);
        }
        {
            Case c      = mk("ebreak", 8);
            c.skip_qemu = true;
            v.push_back(c);
        }
        return v;
    }

    /// RV64C：Q1 funct3=1 是 C.ADDIW（RV32 那里是 C.JAL），并多一组 64 位访存
    std::vector<Case> cases_rv64c() {
        std::vector<Case> v;
        const auto        add = [&](const char* t, int base = 0) {
            Case c     = mk(t, 8);
            c.rvc      = true;
            c.base_reg = base;
            v.push_back(c);
        };

        add("c.addi4spn x8, sp, 60");
        // 散布位 inst[5] 与 inst[6] 对应 nzuimm[3] 与 [2]，两者取值不同的
        // 偏移才能暴露这两位写反的错误（60 的两位同为 1，交换后结果不变）
        add("c.addi4spn x8, sp, 4");
        add("c.addi4spn x8, sp, 8");
        add("c.addi4spn x8, sp, 20");
        add("c.addi4spn x8, sp, 24");
        add("c.lw   x8, 4(x9)", 9);
        add("c.ld   x8, 8(x9)", 9);
        {
            Case c     = mk("c.sw x8, 8(x9)", 8);
            c.rvc      = true;
            c.base_reg = 9;
            c.init[8]  = 0xDEADBEEFCAFEBABEULL;
            v.push_back(c);
        }
        {
            Case c     = mk("c.sd x8, 16(x9)", 8);
            c.rvc      = true;
            c.base_reg = 9;
            c.init[8]  = 0x0123456789ABCDEFULL;
            v.push_back(c);
        }
        add("c.nop");
        add("c.addi x8, 3");
        add("c.addiw x8, 3");
        add("c.li   x8, -5");
        add("c.addi16sp sp, 32");
        add("c.lui  x8, 0x12");
        add("c.srli x8, 3");
        add("c.srai x8, 3");
        add("c.andi x8, -8");
        add("c.sub  x8, x9");
        add("c.xor  x8, x9");
        add("c.or   x8, x9");
        add("c.and  x8, x9");
        add("c.slli x8, 3");
        add("c.lwsp x8, 8(sp)", 2);
        add("c.ldsp x8, 16(sp)", 2);
        // 大偏移才动到 uimm 的高位：小偏移看不出 C.LDSP 的立即数拼装错误
        add("c.ldsp x8, 64(sp)", 2);
        add("c.ldsp x8, 504(sp)", 2);
        {
            Case c     = mk("c.swsp x8, 8(sp)", 8);
            c.rvc      = true;
            c.base_reg = 2;
            c.init[8]  = 0xCAFEBABEDEADBEEFULL;
            v.push_back(c);
        }
        {
            Case c     = mk("c.sdsp x8, 24(sp)", 8);
            c.rvc      = true;
            c.base_reg = 2;
            c.init[8]  = 0xFEDCBA9876543210ULL;
            v.push_back(c);
        }
        {
            Case c     = mk("c.sdsp x8, 504(sp)", 8);
            c.rvc      = true;
            c.base_reg = 2;
            c.init[8]  = 0x0123456789ABCDEFULL;
            v.push_back(c);
        }
        add("c.mv   x8, x9");
        add("c.add  x8, x9");

        const auto br = [&](const char* t, std::uint64_t a) {
            Case c    = mk(t, 8);
            c.rvc     = true;
            c.branch  = true;
            c.init[8] = a;
            v.push_back(c);
        };
        br("c.j    {T}", 0);
        br("c.beqz x8, {T}", 0);
        br("c.beqz x8, {T}", 7);
        br("c.bnez x8, {T}", 7);
        br("c.bnez x8, {T}", 0);
        {
            Case c       = mk("c.jr   x8", 8);
            c.rvc        = true;
            c.branch     = true;
            c.target_reg = 8;
            v.push_back(c);
        }
        {
            Case c       = mk("c.jalr x8", 8);
            c.rvc        = true;
            c.branch     = true;
            c.target_reg = 8;
            v.push_back(c);
        }
        return v;
    }

    /// RV32M：符号/无符号高位、向零截断、除零、MIN/-1 溢出都要覆盖
    std::vector<Case> cases_rv32m() {
        constexpr std::uint64_t MIN = 0x8000'0000ULL;
        constexpr std::uint64_t NEG = 0xFFFF'FFFBULL;
        constexpr std::uint64_t FF  = 0xFFFF'FFFFULL;
        constexpr std::uint64_t BIG = 0x1234'5678ULL;
        constexpr std::uint64_t ODD = 0x8765'4321ULL;
        std::vector<Case>       v;
        const auto              op = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c   = mk(t, 4);
            c.init[6] = a;
            c.init[7] = b;
            v.push_back(c);
        };

        op("mul    x5, x6, x7", BIG, ODD);
        op("mul    x5, x6, x7", MIN, 2);
        op("mul    x5, x6, x7", NEG, 7);

        op("mulh   x5, x6, x7", MIN, FF); // 2^31，高位为 0
        op("mulh   x5, x6, x7", MIN, 2);  // -2^32，高位全 1
        op("mulh   x5, x6, x7", NEG, BIG);

        op("mulhsu x5, x6, x7", MIN, FF);
        op("mulhsu x5, x6, x7", NEG, ODD);
        op("mulhsu x5, x6, x7", 7, BIG);

        op("mulhu  x5, x6, x7", FF, FF);
        op("mulhu  x5, x6, x7", BIG, ODD);
        op("mulhu  x5, x6, x7", 7, 7);

        op("div    x5, x6, x7", NEG, 3);  // 向零截断
        op("div    x5, x6, x7", MIN, FF); // 溢出回被除数
        op("div    x5, x6, x7", 20, 0);   // 除零

        op("divu   x5, x6, x7", FF, 2);
        op("divu   x5, x6, x7", 20, 0);

        op("rem    x5, x6, x7", NEG, 3);
        op("rem    x5, x6, x7", MIN, FF); // 溢出余数 0
        op("rem    x5, x6, x7", 20, 0);

        op("remu   x5, x6, x7", FF, 3);
        op("remu   x5, x6, x7", 20, 0);
        return v;
    }

    /// RV64M：基础八条用 64 位边界值，再测五条 *W 忽略高 32 位与符号扩展
    std::vector<Case> cases_rv64m() {
        constexpr std::uint64_t MIN = 0x8000'0000'0000'0000ULL;
        constexpr std::uint64_t NEG = 0xFFFF'FFFF'FFFF'FFFBULL;
        constexpr std::uint64_t FF  = 0xFFFF'FFFF'FFFF'FFFFULL;
        constexpr std::uint64_t BIG = 0x0123'4567'89AB'CDEFULL;
        constexpr std::uint64_t ODD = 0xFEDC'BA98'7654'3210ULL;
        constexpr std::uint64_t HI  = 0x1234'5678'0000'0000ULL;
        std::vector<Case>       v;
        const auto              op = [&](const char* t, std::uint64_t a, std::uint64_t b) {
            Case c   = mk(t, 8);
            c.init[6] = a;
            c.init[7] = b;
            v.push_back(c);
        };

        op("mul    x5, x6, x7", BIG, ODD);
        op("mul    x5, x6, x7", MIN, 2);
        op("mul    x5, x6, x7", NEG, 7);

        op("mulh   x5, x6, x7", MIN, FF);
        op("mulh   x5, x6, x7", MIN, 2);
        op("mulh   x5, x6, x7", NEG, BIG);

        op("mulhsu x5, x6, x7", MIN, FF);
        op("mulhsu x5, x6, x7", NEG, ODD);
        op("mulhsu x5, x6, x7", 7, BIG);

        op("mulhu  x5, x6, x7", FF, FF);
        op("mulhu  x5, x6, x7", BIG, ODD);
        op("mulhu  x5, x6, x7", 7, 7);

        op("div    x5, x6, x7", NEG, 3);
        op("div    x5, x6, x7", MIN, FF);
        op("div    x5, x6, x7", 20, 0);

        op("divu   x5, x6, x7", FF, 2);
        op("divu   x5, x6, x7", 20, 0);

        op("rem    x5, x6, x7", NEG, 3);
        op("rem    x5, x6, x7", MIN, FF);
        op("rem    x5, x6, x7", 20, 0);

        op("remu   x5, x6, x7", FF, 3);
        op("remu   x5, x6, x7", 20, 0);

        // *W：高 32 位是噪声，结果按 32 位算完再符号扩展
        op("mulw   x5, x6, x7", HI | 0x9ABC'DEF0ULL, HI | 0x1111'2222ULL);
        op("mulw   x5, x6, x7", 0x0000'0000'8000'0000ULL, 2);
        op("mulw   x5, x6, x7", 0x0000'0000'FFFF'FFFFULL, 3);

        op("divw   x5, x6, x7", HI | 0x8000'0000ULL, FF); // 溢出
        op("divw   x5, x6, x7", NEG, 3);
        op("divw   x5, x6, x7", 7, 0);

        op("divuw  x5, x6, x7", HI | 0xFFFF'FFFFULL, 2);
        op("divuw  x5, x6, x7", 7, 0);

        op("remw   x5, x6, x7", HI | 0x8000'0000ULL, FF); // 溢出余数 0
        op("remw   x5, x6, x7", NEG, 3);
        op("remw   x5, x6, x7", 7, 0);

        op("remuw  x5, x6, x7", HI | 0xFFFF'FFFFULL, 3);
        op("remuw  x5, x6, x7", 7, 0);
        return v;
    }

} // namespace

// ==================================================================== 主流程

namespace {

    struct Outcome {
        std::array<std::uint64_t, 31>         regs{};
        std::uint64_t                         pc = 0;
        std::array<std::uint8_t, sample_size> sample{};
    };

    using cpu32   = cvm2::vcpu<cvm2::isa::rv32i>;
    using regs32  = typename cpu32::regs_t;
    using cpu64   = cvm2::vcpu<cvm2::isa::rv64i>;
    using regs64  = typename cpu64::regs_t;

    // 用例里有 fence.i，而它已拆到 Zifencei；六张表都挂上该标签
    using fence = cvm2::isa::zifencei;
    // 差分只验指令语义：没有分页、没有 A，裸存储就够，不必套 ISA 相关的 memory
    using bare_mem = cvm2::detail::memory::base<cvm2::detail::memory::no_protect>;
    constexpr auto table_rv32i =
        cvm2::detail::exec::make_inst_map<regs32, bare_mem, cvm2::vio, 32, cvm2::isa::rv32i, fence>();
    constexpr auto table_rv64i =
        cvm2::detail::exec::make_inst_map<regs64, bare_mem, cvm2::vio, 64, cvm2::isa::rv64i, fence>();
    // 走 isa::c 标签，与手动拼接完全等价
    constexpr auto table_rv32ic =
        cvm2::detail::exec::make_inst_map<regs32, bare_mem, cvm2::vio, 32, cvm2::isa::rv32i, fence, cvm2::isa::c>();
    constexpr auto table_rv64ic =
        cvm2::detail::exec::make_inst_map<regs64, bare_mem, cvm2::vio, 64, cvm2::isa::rv64i, fence, cvm2::isa::c>();
    constexpr auto table_rv32im =
        cvm2::detail::exec::make_inst_map<regs32, bare_mem, cvm2::vio, 32, cvm2::isa::rv32i, fence, cvm2::isa::m>();
    constexpr auto table_rv64im =
        cvm2::detail::exec::make_inst_map<regs64, bare_mem, cvm2::vio, 64, cvm2::isa::rv64i, fence, cvm2::isa::m>();

    // 编译期裁切自检：未启用 C 时没有 by_quadrant，取指也不走 16 位
    static_assert(!decltype(table_rv32i)::has_compressed);
    static_assert(decltype(table_rv32ic)::has_compressed);
    static_assert(sizeof(table_rv32ic) ==
                  sizeof(table_rv32i) + sizeof(decltype(table_rv32ic)::by_quadrant));
    static_assert(!cvm2::vcpu<cvm2::isa::rv32i>::compressed);
    static_assert(cvm2::vcpu<cvm2::isa::rv32i, cvm2::isa::c>::compressed);
    // 未启用 C：16 位编码一律未注册，不能撞到 opcode 相同的 32 位格子上
    static_assert(cvm2::detail::exec::lookup(table_rv32i, 0x0000'0001u) == nullptr); // c.nop
    static_assert(cvm2::detail::exec::lookup(table_rv32ic, 0x0000'0001u) != nullptr);
    static_assert(cvm2::detail::exec::lookup(table_rv32i, 0x0000'0093u) != nullptr); // addi x1
    // 判据纯粹是 inst[1:0]：同一个编码把低两位置成 0b11 就是合法的 32 位 lb
    constexpr cvm2::detail::exec::handler_fn<regs32, bare_mem, cvm2::vio> lb_handler =
        &cvm2::detail::exec::thunk<regs32, bare_mem, cvm2::vio, cvm2::detail::exec::rv32i::lb>;
    static_assert(cvm2::detail::exec::lookup(table_rv32i, 0x0000'0003u) == lb_handler);
    static_assert(cvm2::detail::exec::lookup(table_rv32ic, 0x0000'0003u) == lb_handler);
    // M 未启用时乘除法不在表里；启用后 RV64 才多出 *W
    constexpr std::uint32_t mul_code  = cvm2::detail::decode::R::encode(0x33, 5, 0, 6, 7, 0x01);
    constexpr std::uint32_t mulw_code = cvm2::detail::decode::R::encode(0x3B, 5, 0, 6, 7, 0x01);
    constexpr cvm2::detail::exec::handler_fn<regs32, bare_mem, cvm2::vio> mul_handler =
        &cvm2::detail::exec::thunk<regs32, bare_mem, cvm2::vio, cvm2::detail::exec::m::mul>;
    constexpr cvm2::detail::exec::handler_fn<regs64, bare_mem, cvm2::vio> mulw_handler =
        &cvm2::detail::exec::thunk<regs64, bare_mem, cvm2::vio, cvm2::detail::exec::rv64m::mulw>;
    static_assert(cvm2::detail::exec::lookup(table_rv32i, mul_code) == nullptr);
    static_assert(cvm2::detail::exec::lookup(table_rv32im, mul_code) == mul_handler);
    static_assert(cvm2::detail::exec::lookup(table_rv64i, mulw_code) == nullptr);
    static_assert(cvm2::detail::exec::lookup(table_rv32im, mulw_code) == nullptr);
    static_assert(cvm2::detail::exec::lookup(table_rv64im, mulw_code) == mulw_handler);

    /// 段地址与 C++ 侧共用同一组常量，避免两边各写一份
    std::string run_script() {
        return std::format(
            "set -e\n"
            "cd \"$(dirname \"$0\")\"\n"
            "riscv64-unknown-elf-gcc -pipe -march=$1 -mabi=$2 -nostdlib -static \\\n"
            "    -Wl,-Ttext={:#x} -Wl,--section-start=.data={:#x} case.s -o case.elf\n"
            "riscv64-unknown-elf-objdump -d case.elf > case.dis\n"
            "\"$3\" ./case.elf > dump.bin\n",
            text_base, data_base);
    }

    /// 一组用例的外部基准：objdump 反汇编与 qemu 的寄存器/内存转储
    struct Reference {
        Parsed      parsed;
        std::string dump;
        std::string error; ///< 非空表示这一组没准备好
    };

    /// 已经在 WSL 内运行就直接调 bash：再套一层 wsl.exe 要走一次 Windows 往返，
    /// 每组多花约 0.4 s。Windows 原生运行时才需要 wsl.exe。
    const char* shell_prefix() {
        return std::getenv("WSL_DISTRO_NAME") != nullptr ? "bash" : "wsl.exe -e bash";
    }

    /// 生成汇编、调外部工具链、解析结果；不碰本地模拟器，可并发
    Reference prepare(const char*               name,
                      const std::vector<Case>& cases,
                      const Layout&             L,
                      const char*               march,
                      const char*               mabi,
                      const char*               qemu) {
        const std::filesystem::path local_dir =
            std::filesystem::path(CVM_TEST_OUTPUT_DIR) / "differential" / name;
        const std::string dir = to_wsl(local_dir.string());
        std::filesystem::create_directories(local_dir);
        write_file((local_dir / "case.s").string(), gen_asm(cases, L));
        write_file((local_dir / "run.sh").string(), run_script());

        Reference r;
        const std::string cmd = std::format("{} {}/run.sh {} {} {}", shell_prefix(), dir, march, mabi, qemu);
        if (std::system(cmd.c_str()) != 0) {
            r.error = "外部工具链失败";
            return r;
        }

        r.parsed = parse_dis(read_file((local_dir / "case.dis").string()));
        r.dump   = read_file((local_dir / "dump.bin").string());
        if (r.parsed.inst.size() != cases.size())
            r.error = std::format("反汇编解析到 {} 条，期望 {} 条", r.parsed.inst.size(), cases.size());
        else if (r.dump.size() < cases.size() * L.slot)
            r.error = std::format("转储 {} 字节，不足 {} 字节", r.dump.size(), cases.size() * L.slot);
        return r;
    }

} // namespace

/// 跑一组用例：拿外部工具给出的基准，本地执行同一机器码后逐字段比对
template <class Regs, class Tab>
int run_suite(const char*               name,
              const std::vector<Case>& cases,
              const Layout&             L,
              const Reference&          ref,
              const Tab&                tab) {
    if (!ref.error.empty()) {
        std::printf("[%s] %s\n", name, ref.error.c_str());
        return 2;
    }
    const Parsed&      parsed = ref.parsed;
    const std::string& dump   = ref.dump;

    using xval = decltype(std::declval<Regs&>().x.ld(0));

    int fails = 0;

    // 外部程序连续执行整段代码，内存状态跨用例累积，本地也必须如此
    bare_mem  mem(0x100000);
    fill_mem(mem);
    cvm2::vio io;

    for (std::size_t k = 0; k < cases.size(); ++k) {
        const Case& c = cases[k];
        const Dis&  d = parsed.inst.at(k);

        Regs r{};
        for (std::uint32_t i = 1; i <= 30; ++i) {
            if (c.base_reg != 0 && i == static_cast<std::uint32_t>(c.base_reg))
                r.x.st(static_cast<std::uint8_t>(i), static_cast<xval>(data_base + base_in_data));
            else if (c.target_reg != 0 && i == static_cast<std::uint32_t>(c.target_reg))
                r.x.st(static_cast<std::uint8_t>(i), static_cast<xval>(parsed.taken.at(k)));
            else
                r.x.st(static_cast<std::uint8_t>(i), static_cast<xval>(c.init[i]));
        }
        r.pc = static_cast<xval>(d.addr);

        if (const cvm2::trap_ptr t = cvm2::detail::exec::execute(tab, r, mem, io, d.raw)) {
            const auto* e = std::get_if<cvm2::environment_call>(t.get());
            if (e == nullptr) {
                std::printf("[%02zu] %-26s 返回了非主动陷入的原因\n", k, c.text.c_str());
                ++fails;
                continue;
            }
            // ECALL / EBREAK 会真陷入外部环境，故不与 qemu 比对；
            // 精确异常下 pc 没有漂移，恢复点由长度算出
            if (!c.skip_qemu) {
                std::printf("[%02zu] %-26s 不在期望陷入的用例里却陷入了\n", k, c.text.c_str());
                ++fails;
            }
            r.pc = static_cast<xval>(static_cast<std::uint64_t>(r.pc) + e->len);
            continue;
        }

        if (c.skip_qemu)
            continue;

        Outcome e{};
        const std::size_t base = k * L.slot;
        for (std::uint32_t i = 0; i <= 30; ++i)
            e.regs[i] = L.w == 4 ? load_as<std::uint32_t>(dump, base + i * L.w)
                                 : load_as<std::uint64_t>(dump, base + i * L.w);
        e.pc = L.w == 4 ? load_as<std::uint32_t>(dump, base + L.regs)
                        : load_as<std::uint64_t>(dump, base + L.regs);
        for (std::uint32_t i = 0; i < sample_size; ++i)
            e.sample[i] = static_cast<std::uint8_t>(dump[base + L.regs + L.w + i]);

        bool ok = true;
        for (std::uint32_t i = 0; i <= 30; ++i) {
            // 分支用例的 x1 由跳转目标里的标记指令写入，本地只跑一条，不参与比对
            if (c.branch && i == 1)
                continue;
            const auto got = static_cast<std::uint64_t>(r.x.ld(static_cast<std::uint8_t>(i)));
            if (got != e.regs[i]) {
                if (ok)
                    std::printf("[%s][%02zu] %-24s 失败\n", name, k, c.text.c_str());
                std::printf("      x%-2u 期望 %016llx 实际 %016llx\n",
                            i,
                            static_cast<unsigned long long>(e.regs[i]),
                            static_cast<unsigned long long>(got));
                ok = false;
            }
        }

        // auipc 前还压了一条 sw/sd x30（恒 4 字节），故被测指令后的 pc 是它减 4
        const std::uint64_t want_pc = e.pc - 4;
        if (c.branch) {
            const bool qemu_taken = e.regs[1] == taken_mark;
            const bool own_taken  = static_cast<std::uint64_t>(r.pc) != d.addr + d.len;
            if (qemu_taken != own_taken) {
                if (ok)
                    std::printf("[%s][%02zu] %-24s 失败\n", name, k, c.text.c_str());
                std::printf("      跳转 期望 %s 实际 %s\n", qemu_taken ? "是" : "否", own_taken ? "是" : "否");
                ok = false;
            }
        } else if (static_cast<std::uint64_t>(r.pc) != want_pc) {
            if (ok)
                std::printf("[%s][%02zu] %-24s 失败\n", name, k, c.text.c_str());
            std::printf("      pc  期望 %08llx 实际 %08llx\n",
                        static_cast<unsigned long long>(want_pc),
                        static_cast<unsigned long long>(r.pc));
            ok = false;
        }

        for (std::uint32_t i = 0; i < sample_size; ++i) {
            const std::uint8_t got =
                mem.template load<std::uint8_t>(data_base + sample_off + i).value;
            if (got != e.sample[i]) {
                if (ok)
                    std::printf("[%s][%02zu] %-24s 失败\n", name, k, c.text.c_str());
                std::printf("      mem[%02x] 期望 %02x 实际 %02x\n", sample_off + i, e.sample[i], got);
                ok = false;
            }
        }
        if (!ok)
            ++fails;
    }

    std::printf("[%s] %zu 条用例，%d 条失败\n", name, cases.size(), fails);
    return fails == 0 ? 0 : 1;
}

int main() {
    struct Job {
        const char*       name;
        const char*       march;
        const char*       mabi;
        const char*       qemu;
        std::vector<Case> cases;
        Layout            L;
    };

    std::array<Job, 6> jobs = {{
        {"rv32i", "rv32i_zifencei", "ilp32", "qemu-riscv32", cases_rv32i(), layout_of(4)},
        {"rv32c", "rv32ic_zifencei", "ilp32", "qemu-riscv32", cases_rv32c(), layout_of(4)},
        {"rv64i", "rv64i_zifencei", "lp64", "qemu-riscv64", cases_rv64i(), layout_of(8)},
        {"rv64c", "rv64ic_zifencei", "lp64", "qemu-riscv64", cases_rv64c(), layout_of(8)},
        {"rv32m", "rv32imc_zifencei", "ilp32", "qemu-riscv32", cases_rv32m(), layout_of(4)},
        {"rv64m", "rv64imc_zifencei", "lp64", "qemu-riscv64", cases_rv64m(), layout_of(8)},
    }};

    // 六组用例彼此独立，外部工具链并发跑；比对仍按固定顺序，输出可重现
    std::array<Reference, 6>   refs;
    std::array<std::thread, 6> workers;
    for (std::size_t i = 0; i < jobs.size(); ++i)
        workers[i] = std::thread([&refs, &jobs, i] {
            refs[i] = prepare(jobs[i].name, jobs[i].cases, jobs[i].L, jobs[i].march, jobs[i].mabi, jobs[i].qemu);
        });
    for (auto& w : workers)
        w.join();

    int rc = 0;
    rc |= run_suite<regs32>("rv32i", jobs[0].cases, jobs[0].L, refs[0], table_rv32i);
    rc |= run_suite<regs32>("rv32c", jobs[1].cases, jobs[1].L, refs[1], table_rv32ic);
    rc |= run_suite<regs64>("rv64i", jobs[2].cases, jobs[2].L, refs[2], table_rv64i);
    rc |= run_suite<regs64>("rv64c", jobs[3].cases, jobs[3].L, refs[3], table_rv64ic);
    rc |= run_suite<regs32>("rv32m", jobs[4].cases, jobs[4].L, refs[4], table_rv32im);
    rc |= run_suite<regs64>("rv64m", jobs[5].cases, jobs[5].L, refs[5], table_rv64im);
    return rc;
}
