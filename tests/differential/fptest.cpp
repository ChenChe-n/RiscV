/// 浮点指令差分测试：同一段汇编交给 qemu-user 与本机 cvm 各跑一遍，
/// 逐字节比对结果区（每条用例 8 字节结果 + 4 字节 fflags + 4 字节补齐）。
/// 不逐条执行——浮点指令要先装载操作数，整段跑完才能让两边自然复现。

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/test_vm.hpp"

namespace {

    constexpr std::uint64_t kBase    = 0x8000'0000; ///< .text
    constexpr std::uint64_t kData    = 0x8010'0000; ///< .data（RES 在最前，故 RES == kData）
    constexpr std::uint64_t kMemSize = 0x8020'0000;

    constexpr std::size_t kResSlot = 16; ///< 8 结果 + 4 fflags + 4 补齐
    constexpr std::size_t kDatSlot = 32; ///< 三个操作数，64 位时正好占满

    // ------------------------------------------------------------ 用例

    /// 一条浮点用例：f10/f11/f12（或 x5）装入操作数，执行 inst，结果落 f13 或 a0
    struct FCase {
        const char*   inst;
        std::uint64_t a;
        std::uint64_t b     = 0;
        bool          in_d  = false; ///< 输入用 fld，否则 flw
        bool          out_d = false; ///< 输出用 fsd，否则 fsw
        bool          int_out = false; ///< 结果在 a0，否则在 f13
        bool          int_in  = false; ///< 操作数从 x5 取
        std::uint8_t  nf      = 2;     ///< 用到的浮点源操作数个数
        std::uint8_t  frm     = 0;     ///< 非 0 时先写 frm，用完复位，测 rm=dyn 的路径
        std::uint64_t c       = 0;     ///< 第三个操作数（融合乘加的 addend）

        /// 目的寄存器：a0 或 f13
        bool to_int() const noexcept { return int_out; }
    };

    std::vector<FCase> cases_s() {
        constexpr std::uint64_t one   = 0x3F80'0000;
        constexpr std::uint64_t two   = 0x4000'0000;
        constexpr std::uint64_t neg   = 0xBF80'0000;
        constexpr std::uint64_t zero  = 0x0000'0000;
        constexpr std::uint64_t nzero = 0x8000'0000;
        constexpr std::uint64_t nan   = 0x7FC0'0000;
        constexpr std::uint64_t inf   = 0x7F80'0000;
        constexpr std::uint64_t snan  = 0x7F80'0001;
        constexpr std::uint64_t qnan_payload = 0x7FC1'2345;

        return {
            {"fadd.s f13, f10, f11", one, two},
            {"fadd.s f13, f10, f11", nan, one},
            {"fadd.s f13, f10, f11", 0x3F00'0000, 0x3586'37BD}, // 0.5 + 1e-6 舍入
            {"fsub.s f13, f10, f11", one, two},
            {"fsub.s f13, f10, f11", inf, inf}, // 无效运算
            {"fmul.s f13, f10, f11", two, two},
            {"fmul.s f13, f10, f11", zero, inf},
            {"fmul.s f13, f10, f11", 0x0000'0001, 0x3F00'0000}, // inexact underflow to zero
            {"fmul.s f13, f10, f11", 0x0000'0001, 0x3F80'0000}, // exact subnormal
            {"fmul.s f13, f10, f11", 0x7F7F'FFFF, two}, // overflow
            {"fadd.s f13, f10, f11", snan, one},
            {"fadd.s f13, f10, f11", qnan_payload, one},
            {"fdiv.s f13, f10, f11", one, zero},        // 除零
            {"fdiv.s f13, f10, f11", one, 0x4040'0000}, // 1/3
            {"fdiv.s f13, f10, f11", zero, zero},
            {"fsqrt.s f13, f10", two, 0, false, false, false, false, 1},
            {"fsqrt.s f13, f10", neg, 0, false, false, false, false, 1},
            {"fsgnj.s f13, f10, f11", one, neg},
            {"fsgnjn.s f13, f10, f11", one, neg},
            {"fsgnjx.s f13, f10, f11", one, neg},
            {"fmin.s f13, f10, f11", one, two},
            {"fmax.s f13, f10, f11", one, two},
            {"fmin.s f13, f10, f11", zero, nzero}, // -0 与 +0 的定序
            {"fmax.s f13, f10, f11", zero, nzero},
            {"fmin.s f13, f10, f11", nan, one}, // NaN 时取另一侧
            {"fmin.s f13, f10, f11", snan, one}, // sNaN raises NV
            {"fmax.s f13, f10, f11", nan, qnan_payload}, // two NaNs become canonical
            {"feq.s a0, f10, f11", one, one, false, false, true},
            {"feq.s a0, f10, f11", snan, one, false, false, true},
            {"feq.s a0, f10, f11", qnan_payload, one, false, false, true},
            {"flt.s a0, f10, f11", qnan_payload, one, false, false, true},
            {"flt.s a0, f10, f11", neg, one, false, false, true},
            {"fle.s a0, f10, f11", nan, one, false, false, true},
            {"fclass.s a0, f10", nan, 0, false, false, true, false, 1},
            {"fclass.s a0, f10", nzero, 0, false, false, true, false, 1},
            {"fcvt.w.s a0, f10", 0x4020'0000, 0, false, false, true, false, 1},
            {"fcvt.w.s a0, f10", nan, 0, false, false, true, false, 1},
            {"fcvt.w.s a0, f10", snan, 0, false, false, true, false, 1},
            {"fcvt.wu.s a0, f10", inf, 0, false, false, true, false, 1},
            {"fcvt.wu.s a0, f10", neg, 0, false, false, true, false, 1},
            {"fmv.x.w a0, f10", one, 0, false, false, true, false, 1},
            {"fcvt.s.w f13, x5", 3, 0, false, false, false, true, 0},
            {"fcvt.s.wu f13, x5", 0xFFFF'FFFB, 0, false, false, false, true, 0},
            {"fmv.w.x f13, x5", one, 0, false, false, false, true, 0},
            {"fmadd.s f13, f10, f11, f12", one, two, false, false, false, false, 3},
            {"fmsub.s f13, f10, f11, f12", one, two, false, false, false, false, 3},
            {"fnmsub.s f13, f10, f11, f12", one, two, false, false, false, false, 3},
            {"fnmadd.s f13, f10, f11, f12", one, two, false, false, false, false, 3},

            // 2^-24 正好是 1.0 与其后继的中点，五种舍入模式各不相同
            {"fadd.s f13, f10, f11, rne", one, 0x3380'0000},
            {"fadd.s f13, f10, f11, rtz", one, 0x3380'0000},
            {"fadd.s f13, f10, f11, rdn", one, 0x3380'0000},
            {"fadd.s f13, f10, f11, rup", one, 0x3380'0000},
            {"fadd.s f13, f10, f11, rdn", neg, 0xB380'0000}, // -1 + -2^-24
            {"fadd.s f13, f10, f11, rup", neg, 0xB380'0000},
            {"fadd.s f13, f10, f11, dyn", one, 0x3380'0000, false, false, false, false, 2, 2},

            // RMM：平局远离零。摆在 2.5 个 ulp 处——RNE 取偶、RMM 取绝对值大的那个
            // （ulp = 2^-23，故 2.5 ulp = 5*2^-24 = 0x34A0_0000）
            {"fadd.s f13, f10, f11, rmm", one, 0x34A0'0000}, // → 0x3F80_0003
            {"fadd.s f13, f10, f11, rne", one, 0x34A0'0000}, // 对照 → 0x3F80_0002
            {"fadd.s f13, f10, f11, dyn", one, 0x34A0'0000, false, false, false, false, 2, 4},
            {"fsub.s f13, f10, f11, rmm", neg, 0x34A0'0000}, // 负侧 → 0xBF80_0003
            {"fmul.s f13, f10, f11, rmm", 0x3FC0'0000, 0x3F80'0001}, // 1.5 + 1.5ulp，RNE 已经在远侧
            {"fmul.s f13, f10, f11, rne", 0x3FC0'0000, 0x3F80'0001},
            // 除法与开方构造不出精确平局（商要 25 位有效位，操作数只有 24 位），
            // 这两条只负责走一遍 rm=4 的残差分支
            {"fdiv.s f13, f10, f11, rmm", 0x4B80'0002, 0x4100'0000},
            {"fsqrt.s f13, f10, rmm", two, 0, false, false, false, false, 1},
            {"fmadd.s f13, f10, f11, f12, rmm", one, one, false, false, false, false, 3, 0, 0x3380'0000},
            {"fcvt.s.w f13, x5, rmm", 16777217, 0, false, false, false, true, 0},  // 2^24+1
            {"fcvt.s.w f13, x5, rmm", 0xFEFF'FFFF, 0, false, false, false, true, 0}, // -(2^24+1)

            // 转整数：中点与符号
            {"fcvt.w.s a0, f10, rtz", 0x4020'0000, 0, false, false, true, false, 1}, // 2.5
            {"fcvt.w.s a0, f10, rmm", 0x4020'0000, 0, false, false, true, false, 1},
            {"fcvt.w.s a0, f10, rdn", 0xC020'0000, 0, false, false, true, false, 1}, // -2.5
            {"fcvt.wu.s a0, f10, rup", 0x4020'0000, 0, false, false, true, false, 1},
            {"fcvt.w.s a0, f10", 0x4F00'0000, 0, false, false, true, false, 1}, // 2^31 饱和

            // 未按单精度 NaN-box 的值读作规范 NaN，且不置标志（fld 才能写出这种值，
            // 故这条只能在带 D 的机器上跑，见 cases_d）
            // fmv.x.w 在 RV64 上符号扩展
            {"fmv.x.w a0, f10", 0x8000'0000, 0, false, false, true, false, 1},
        };
    }

    std::vector<FCase> cases_d() {
        constexpr std::uint64_t one  = 0x3FF0'0000'0000'0000;
        constexpr std::uint64_t two  = 0x4000'0000'0000'0000;
        constexpr std::uint64_t neg  = 0xBFF0'0000'0000'0000;
        constexpr std::uint64_t zero = 0;
        constexpr std::uint64_t nan  = 0x7FF8'0000'0000'0000;
        constexpr std::uint64_t snan = 0x7FF0'0000'0000'0001;

        return {
            {"fadd.d f13, f10, f11", one, two, true, true},
            {"fsub.d f13, f10, f11", one, two, true, true},
            {"fmul.d f13, f10, f11", two, two, true, true},
            {"fdiv.d f13, f10, f11", one, two, true, true},
            {"fmul.d f13, f10, f11", 0x0000'0000'0000'0001, 0x3FE0'0000'0000'0000, true, true},
            {"fmul.d f13, f10, f11", 0x7FEF'FFFF'FFFF'FFFF, 0x4000'0000'0000'0000, true, true},
            {"fadd.d f13, f10, f11", snan, one, true, true},
            {"fsqrt.d f13, f10", two, 0, true, true, false, false, 1},
            {"fsgnj.d f13, f10, f11", one, neg, true, true},
            {"fsgnjn.d f13, f10, f11", one, neg, true, true},
            {"fsgnjx.d f13, f10, f11", one, neg, true, true},
            {"fmin.d f13, f10, f11", one, two, true, true},
            {"fmin.d f13, f10, f11", snan, one, true, true},
            {"fmax.d f13, f10, f11", one, two, true, true},
            {"fadd.d f13, f10, f11", zero, neg, true, true}, // -0 + -0
            {"feq.d a0, f10, f11", one, one, true, false, true},
            {"flt.d a0, f10, f11", neg, one, true, false, true},
            {"fle.d a0, f10, f11", nan, one, true, false, true},
            {"fclass.d a0, f10", nan, 0, true, false, true, false, 1},
            {"fcvt.s.d f13, f10", one, 0, true, false, false, false, 1},
            {"fcvt.s.d f13, f10", snan, 0, true, false, false, false, 1},
            {"fcvt.d.s f13, f10", 0x3F80'0000, 0, false, true, false, false, 1},
            {"fcvt.w.d a0, f10", 0x4008'0000'0000'0000, 0, true, false, true, false, 1},
            {"fcvt.d.w f13, x5", 7, 0, false, true, false, true, 0},
            {"fmv.d.x f13, x5", one, 0, false, true, false, true, 0},
            {"fmadd.d f13, f10, f11, f12", one, two, true, true, false, false, 3},
            {"fnmadd.d f13, f10, f11, f12", one, two, true, true, false, false, 3},

            // 64 位转换路径
            {"fcvt.l.d a0, f10", 0x4008'0000'0000'0000, 0, true, false, true, false, 1},
            {"fcvt.l.d a0, f10, rtz", 0xC008'0000'0000'0000, 0, true, false, true, false, 1},
            {"fcvt.lu.d a0, f10", 0x43F0'0000'0000'0000, 0, true, false, true, false, 1},
            {"fcvt.d.l f13, x5", 5, 0, false, true, false, true, 0},
            {"fcvt.w.d a0, f10, rtz", 0x4004'0000'0000'0000, 0, true, false, true, false, 1},

            // 高 32 位不是全 1：按单精度读作规范 NaN，且不置 nv
            {"fadd.s f13, f10, f11", 0x0000'0000'3F80'0000, 0xFFFF'FFFF'4000'0000, true, false},

            // RMM 平局（双精度 ulp = 2^-52，2.5 ulp = 5*2^-53 = 0x3CC4_...）
            {"fadd.d f13, f10, f11, rmm", one, 0x3CC4'0000'0000'0000, true, true}, // 1 + 2.5ulp
            {"fadd.d f13, f10, f11, rne", one, 0x3CC4'0000'0000'0000, true, true},
            {"fsub.d f13, f10, f11, rmm", neg, 0x3CC4'0000'0000'0000, true, true},
            {"fmul.d f13, f10, f11, rmm", 0x3FF8'0000'0000'0000, 0x3FF0'0000'0000'0001, true, true},
            {"fdiv.d f13, f10, f11, rmm", 0x4340'0000'0000'0002, 0x4020'0000'0000'0000, true, true},
            {"fmadd.d f13, f10, f11, f12, rmm", 0x3FF0'0000'0000'0000, 0x3FF0'0000'0000'0000, true, true, false, false, 3, 0, 0x3CA0'0000'0000'0000},
            {"fcvt.d.l f13, x5, rmm", 9007199254740993, 0, false, true, false, true, 0},  // 2^53+1
            {"fcvt.d.l f13, x5, rmm", 0xFFDF'FFFF'FFFF'FFFF, 0, false, true, false, true, 0}, // -(2^53+1)
            // 1 + 2^-24 在 f64 里精确，转 f32 时正好落在中点
            {"fcvt.s.d f13, f10, rmm", 0x3FF0'0000'1000'0000, 0, true, false, false, false, 1},
        };
    }

    // ------------------------------------------------------------ 汇编生成

    std::string gen_asm(const std::vector<FCase>& cases, bool xlen64) {
        const char* st = xlen64 ? "sd" : "sw";
        const char* lx = xlen64 ? "ld" : "lw";
        // 操作数在 .data 里的槽宽；单精度用例在 RV64 上也占 8 字节槽，
        // 但只用 flw 读低 4 字节——故步进按槽宽算，与读取宽度无关
        const std::size_t olen = xlen64 ? 8 : 4;

        // gp 必须先指向 __global_pointer$，否则链接器把 `la` 松弛成 gp 相对寻址
        // 后会算出一个野地址（没有 crt 帮我们初始化 gp）
        std::string s = "    .section .text\n    .globl _start\n_start:\n";
        s += "    .option push\n    .option norelax\n";
        s += "    la   gp, __global_pointer$\n";
        s += "    .option pop\n";
        s += "    la   s0, RES\n";
        s += "    la   s1, DATA\n";

        for (const FCase& c : cases) {
            const char* fl = c.in_d ? "fld" : "flw";

            if (c.int_in) {
                s += std::format("    {}   x5, 0(s1)\n", lx);
            } else {
                s += std::format("    {0}  f10, 0(s1)\n", fl);
                if (c.nf >= 2)
                    s += std::format("    {0}  f11, {1}(s1)\n", fl, olen);
                if (c.nf >= 3)
                    s += std::format("    {0}  f12, {1}(s1)\n", fl, 2 * olen);
            }

            if (c.frm != 0)
                s += std::format("    csrwi frm, {}\n", c.frm);

            s += std::format("    {}\n", c.inst);

            if (c.frm != 0)
                s += "    csrwi frm, 0\n";

            if (c.to_int())
                s += std::format("    {}   a0, 0(s0)\n", st);
            else
                s += std::format("    {0}  f13, 0(s0)\n", c.out_d ? "fsd" : "fsw");

            s += "    csrr t1, fflags\n";
            s += "    sw   t1, 8(s0)\n";
            s += "    csrwi fflags, 0\n";
            s += std::format("    addi s0, s0, {}\n", kResSlot);
            s += std::format("    addi s1, s1, {}\n", kDatSlot);
        }

        // 本地模拟器停在这里；qemu 继续走系统调用把结果区吐到 stdout
        s += std::format(
            "end_loop:\n"
            "    la   a1, RES\n"
            "    li   a0, 1\n"
            "    li   a2, {}\n"
            "    li   a7, 64\n"
            "    ecall\n"
            "    li   a0, 0\n"
            "    li   a7, 93\n"
            "    ecall\n",
            cases.size() * kResSlot);

        // RES 放在 .data 最前，64 字节对齐后其地址即 kData
        s += "    .section .data\n    .align 6\nRES:\n";
        s += std::format("    .space {}\n", cases.size() * kResSlot);
        s += "    .align 6\nDATA:\n";

        for (const FCase& c : cases) {
            for (std::uint64_t v : {c.a, c.b, c.c}) {
                if (xlen64)
                    s += std::format("    .dword {:#x}\n", v);
                else
                    s += std::format("    .word  {:#x}\n", static_cast<std::uint32_t>(v));
            }
            s += std::format("    .space {}\n", kDatSlot - 3 * olen);
        }
        return s;
    }

    // -------------------------------------------------- 压缩浮点访存用例

    /// inst 是若干行汇编：先用 C 存、再用 C 取，最终值落在 f13 由框架写进结果区。
    /// 偏移特意取到各格式的最大值，否则 uimm 高位拼错也测不出来。
    std::vector<FCase> cases_c(bool with_d) {
        if (!with_d)
            return {
                {"c.fsw f10, 4(a3)\n c.flw f13, 4(a3)", 0x3F80'0000},
                {"c.fsw f10, 124(a3)\n c.flw f13, 124(a3)", 0x7FC0'0000},
                {"c.fswsp f10, 252(sp)\n c.flwsp f13, 252(sp)", 0xBF80'0000},
                {"c.fsw f10, 8(a3)\n c.flwsp f13, 8(sp)", 0xC020'0000},
            };
        return {
            {"c.fsd f10, 8(a3)\n c.fld f13, 8(a3)", 0x3FF0'0000'0000'0000},
            {"c.fsd f10, 248(a3)\n c.fld f13, 248(a3)", 0x7FF8'0000'0000'0001},
            {"c.fsdsp f10, 504(sp)\n c.fldsp f13, 504(sp)", 0xC009'21FB'5444'2D18},
            {"c.fsd f10, 64(a3)\n c.fldsp f13, 64(sp)", 0xDEAD'BEEF'CAFE'F00D},
        };
    }

    /// 把带换行的被测指令逐行缩进后接在汇编里
    void append_lines(std::string& s, const char* inst) {
        const std::string body{inst};
        std::size_t       p = 0;
        while (p < body.size()) {
            const std::size_t q    = body.find('\n', p);
            const std::string line = body.substr(p, q == std::string::npos ? q : q - p);
            const std::size_t first = line.find_first_not_of(" \t");
            if (first != std::string::npos)
                s += "    " + line.substr(first) + "\n";
            if (q == std::string::npos)
                break;
            p = q + 1;
        }
    }

    /// 每例独占 512 字节数据槽，SP 形式的最大偏移也不会踩到下一例
    std::string gen_asm_c(const std::vector<FCase>& cases, bool xlen64, bool with_d) {
        constexpr std::size_t slot = 512;
        const std::size_t     olen = (with_d || xlen64) ? 8 : 4;
        const char*           ld   = with_d ? "fld" : "flw";
        const char*           st   = with_d ? "fsd" : "fsw";

        std::string s = "    .section .text\n    .globl _start\n_start:\n";
        s += "    .option push\n    .option norelax\n    la   gp, __global_pointer$\n    .option pop\n";
        s += "    la   s0, RES\n    la   s1, DATA\n";

        for (std::size_t k = 0; k < cases.size(); ++k) {
            const FCase& c = cases[k];
            // a3 = x13 与 sp 都落在压缩指令可用的基址范围
            s += std::format("    addi a3, s1, {}\n", k * slot);
            s += "    addi sp, a3, 0\n";
            s += std::format("    {}  f10, 0(a3)\n", ld);
            append_lines(s, c.inst);
            s += std::format("    {}  f13, {}(s0)\n", st, k * kResSlot);
        }

        s += std::format(
            "end_loop:\n"
            "    la   a1, RES\n"
            "    li   a0, 1\n"
            "    li   a2, {}\n"
            "    li   a7, 64\n"
            "    ecall\n"
            "    li   a0, 0\n"
            "    li   a7, 93\n"
            "    ecall\n",
            cases.size() * kResSlot);

        s += "    .section .data\n    .align 6\nRES:\n";
        s += std::format("    .space {}\n", cases.size() * kResSlot);
        s += "    .align 6\nDATA:\n";
        for (const FCase& c : cases) {
            if (olen == 8)
                s += std::format("    .dword {:#x}\n", c.a);
            else
                s += std::format("    .word  {:#x}\n", static_cast<std::uint32_t>(c.a));
            s += std::format("    .space {}\n", slot - olen);
        }
        return s;
    }

    /// 段地址与 C++ 侧共用同一组常量，避免两边各写一份
    std::string run_script() {
        return std::format(
            "set -e\n"
            "cd \"$(dirname \"$0\")\"\n"
            "riscv64-unknown-elf-gcc -pipe -march=$1 -mabi=$2 -nostdlib -static \\\n"
            "    -Wl,-Ttext={:#x} -Wl,--section-start=.data={:#x} case.s -o case.elf\n"
            "riscv64-unknown-elf-objcopy -O binary --only-section=.text case.elf text.bin\n"
            "riscv64-unknown-elf-objcopy -O binary --only-section=.data case.elf data.bin\n"
            "\"$3\" ./case.elf > res.bin\n"
            "riscv64-unknown-elf-nm case.elf | awk '$3==\"end_loop\"{{print $1}}' > end.txt\n",
            kBase, kData);
    }

    // ------------------------------------------------------------ 工具

    std::string read_file(const std::string& p) {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    void write_file(const std::string& p, const std::string& s) {
        std::ofstream out(p, std::ios::binary);
        out << s;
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

    /// 已经在 WSL 内就直接调 bash：再套一层 wsl.exe 要走一次 Windows 往返
    const char* shell_prefix() {
        return std::getenv("WSL_DISTRO_NAME") != nullptr ? "bash" : "wsl.exe -e bash";
    }

    /// 把镜像装进内存，停在 end_loop，再取回结果区
    template <class... Ext>
    std::string run_machine(const std::string& text,
                            const std::string& data,
                            std::uint64_t      end_pc,
                            std::size_t        out_len) {
        cvm2::test_vm<Ext...> machine{kMemSize};
        machine.mem().write(kBase, text.data(), text.size());
        machine.mem().write(kData, data.data(), data.size());
        machine.regs().pc = kBase;

        for (std::uint64_t i = 0; i < 4'000'000 && machine.pc() != end_pc; ++i) {
            if (cvm2::trap_ptr t = machine.step()) {
                if (const auto* e = std::get_if<cvm2::illegal_instruction>(t.get()))
                    std::printf("  未实现指令 inst=0x%08x pc=0x%llx\n", e->inst,
                                static_cast<unsigned long long>(machine.pc()));
                break;
            }
        }

        std::string out(out_len, '\0');
        machine.mem().read(kData, out.data(), out_len);
        return out;
    }

    /// 返回失败条数
    int report(const char*       name,
               const std::string& got,
               const std::string& want,
               const std::vector<FCase>& cases) {
        if (got.size() != want.size()) {
            std::printf("[%s] 长度不一致 %zu vs %zu\n", name, got.size(), want.size());
            return 1;
        }
        int bad = 0;
        for (std::size_t k = 0; k < cases.size(); ++k) {
            const std::size_t i = k * kResSlot;
            if (std::memcmp(got.data() + i, want.data() + i, kResSlot) == 0)
                continue;
            if (bad < 8) {
                std::uint64_t x = 0, y = 0;
                std::memcpy(&x, got.data() + i, 8);
                std::memcpy(&y, want.data() + i, 8);
                std::printf("  [%02zu] %-30s 期望 %016llx/ff=%02x  实际 %016llx/ff=%02x\n",
                            k, cases[k].inst,
                            static_cast<unsigned long long>(y), static_cast<unsigned>(want[i + 8]),
                            static_cast<unsigned long long>(x), static_cast<unsigned>(got[i + 8]));
            }
            ++bad;
        }
        std::printf("[%s] %zu 条用例，%d 条失败\n", name, cases.size(), bad);
        return bad;
    }

} // namespace

int main(int argc, char** argv) {
    const bool only32 = argc > 1 && std::string{argv[1]} == "32";

    struct Job {
        const char*        name;
        std::vector<FCase> cases;
        bool               xlen64;
        bool               with_d;
        const char*        march;
        const char*        mabi;
        const char*        qemu;
        bool               compressed = false; ///< 用 gen_asm_c 生成压缩访存专用程序
    };

    std::vector<Job> jobs{
        {"rv32f", cases_s(), false, false, "rv32if_zicsr", "ilp32f", "qemu-riscv32"},
        {"rv32fc", cases_c(false), false, false, "rv32ifc_zicsr", "ilp32f", "qemu-riscv32", true},
    };
    if (!only32) {
        jobs.push_back({"rv64f", cases_s(), true, false, "rv64if_zicsr", "lp64f", "qemu-riscv64"});
        jobs.push_back({"rv64d", cases_d(), true, true, "rv64ifd_zicsr", "lp64d", "qemu-riscv64"});
        // F 的压缩访存只有 RV32 有；RV64 的 Q0/3、7 与 Q2/3、7 是 C.LD* / C.SD*
        jobs.push_back({"rv32fdc", cases_c(true), false, true, "rv32ifdc_zicsr", "ilp32d", "qemu-riscv32", true});
        jobs.push_back({"rv64fdc", cases_c(true), true, true, "rv64ifdc_zicsr", "lp64d", "qemu-riscv64", true});
    }

    int fails = 0;
    for (const Job& j : jobs) {
        const std::filesystem::path local_dir =
            std::filesystem::path(CVM_TEST_OUTPUT_DIR) / "differential-fp" / j.name;
        const std::string rel = local_dir.string();
        std::filesystem::create_directories(local_dir);

        write_file(rel + "/case.s",
                   j.compressed ? gen_asm_c(j.cases, j.xlen64, j.with_d) : gen_asm(j.cases, j.xlen64));
        write_file(rel + "/run.sh", run_script());

        const std::string dir = to_wsl(local_dir.string());
        const std::string cmd =
            std::format("{} {}/run.sh {} {} {}", shell_prefix(), dir, j.march, j.mabi, j.qemu);
        if (std::system(cmd.c_str()) != 0) {
            std::printf("[%s] 外部工具链失败\n", j.name);
            ++fails;
            continue;
        }

        const std::string text = read_file(rel + "/text.bin");
        const std::string data = read_file(rel + "/data.bin");
        const std::string want = read_file(rel + "/res.bin");
        const std::string ends = read_file(rel + "/end.txt");
        if (text.empty() || data.empty() || want.empty() || ends.empty()) {
            std::printf("[%s] 镜像或参考输出为空\n", j.name);
            ++fails;
            continue;
        }

        const std::uint64_t end = std::stoull(ends, nullptr, 16);
        auto                run = [&]() -> std::string {
            if (j.compressed) {
                if (!j.xlen64 && !j.with_d)
                    return run_machine<cvm2::isa::rv32i,
                                       cvm2::isa::f,
                                       cvm2::isa::c,
                                       cvm2::isa::zicsr>(text, data, end, want.size());
                if (!j.xlen64)
                    return run_machine<cvm2::isa::rv32i,
                                       cvm2::isa::f,
                                       cvm2::isa::d,
                                       cvm2::isa::c,
                                       cvm2::isa::zicsr>(text, data, end, want.size());
                return run_machine<cvm2::isa::rv64i,
                                   cvm2::isa::f,
                                   cvm2::isa::d,
                                   cvm2::isa::c,
                                   cvm2::isa::zicsr>(text, data, end, want.size());
            }
            if (!j.xlen64)
                return run_machine<cvm2::isa::rv32i,
                                   cvm2::isa::f,
                                   cvm2::isa::zicsr>(text, data, end, want.size());
            if (j.with_d)
                return run_machine<cvm2::isa::rv64i,
                                   cvm2::isa::f,
                                   cvm2::isa::d,
                                   cvm2::isa::zicsr>(text, data, end, want.size());
            return run_machine<cvm2::isa::rv64i,
                               cvm2::isa::f,
                               cvm2::isa::zicsr>(text, data, end, want.size());
        };

        fails += report(j.name, run(), want, j.cases) == 0 ? 0 : 1;
    }

    return fails == 0 ? 0 : 1;
}
