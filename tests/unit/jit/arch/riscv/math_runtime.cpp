// Standalone RV64 runtime verification for plan 3C pure-computation helper
// calls (M and Zbb) on the RISC-V host backend. Build for riscv64-linux-gnu
// with -static and run under qemu-riscv64; it avoids cvm2/cvm2.hpp so no
// SoftFloat library is needed. Returns 77 when not built for a Linux RISC-V
// host.
//
// Every generated block calls the actual math_helpers C++ functions compiled
// for RV64 Linux. Expected values come from an independent oracle written in
// this test (unsigned __int128 products, guarded native division, std::rotl /
// std::rotr, std::countl_zero / ...), so a shared bug in the helper formulas
// and the translator would be caught too.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(__linux__) && defined(__riscv)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/mman.h>
#endif

#include "cvm2/isa/isa.hpp"
#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/control/math_helpers.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"

#if defined(__linux__) && defined(__riscv)
namespace {
    using namespace cvm2::jit;
    using frontend::riscv::decoded_instruction;
    using frontend::riscv::guest_op;
    using riscv::emitter;

    // Independent of jit_run_context: only the offsets passed to the emitter
    // matter, and every one is taken with offsetof on this exact struct.
    struct run_context {
        std::uint64_t* x;
        void* tlb;
        std::uint64_t va_page_base;
        std::uint64_t guest_pc;
        std::uint64_t retired;
    };

    int failures = 0;
    int checks = 0;

    void check(bool ok, const char* what) {
        ++checks;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", what);
        }
    }

    std::uint64_t sext32(std::uint32_t v) {
        return static_cast<std::uint64_t>(
            static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
    }

    std::uint64_t sext8(std::uint64_t a) {
        const auto low = static_cast<std::uint8_t>(a);
        return static_cast<std::uint64_t>(
            (low & 0x80u) ? static_cast<std::int64_t>(low) - 0x100
                          : static_cast<std::int64_t>(low));
    }

    std::uint64_t sext16(std::uint64_t a) {
        const auto low = static_cast<std::uint16_t>(a);
        return static_cast<std::uint64_t>(
            (low & 0x8000u) ? static_cast<std::int64_t>(low) - 0x10000
                            : static_cast<std::int64_t>(low));
    }

    /// Independent semantic oracle for every plan 3C helper op.
    std::uint64_t reference(guest_op op, std::uint64_t a, std::uint64_t b) {
        const auto ua32 = static_cast<std::uint32_t>(a);
        const auto ub32 = static_cast<std::uint32_t>(b);
        const auto sa = static_cast<std::int64_t>(a);
        const auto sb = static_cast<std::int64_t>(b);
        switch (op) {
        case guest_op::mul:
            return a * b;
        case guest_op::mulh: {
            const __int128 p = static_cast<__int128>(sa) * static_cast<__int128>(sb);
            return static_cast<std::uint64_t>(static_cast<unsigned __int128>(p) >> 64);
        }
        case guest_op::mulhsu: {
            const __int128 p = static_cast<__int128>(sa) * static_cast<__int128>(b);
            return static_cast<std::uint64_t>(static_cast<unsigned __int128>(p) >> 64);
        }
        case guest_op::mulhu:
            return static_cast<std::uint64_t>(
                (static_cast<unsigned __int128>(a) * b) >> 64);
        case guest_op::div:
            if (b == 0) return ~std::uint64_t{0};
            if (a == (std::uint64_t{1} << 63) && b == ~std::uint64_t{0}) return a;
            return static_cast<std::uint64_t>(sa / sb);
        case guest_op::divu:
            return b == 0 ? ~std::uint64_t{0} : a / b;
        case guest_op::rem:
            if (b == 0) return a;
            if (a == (std::uint64_t{1} << 63) && b == ~std::uint64_t{0}) return 0;
            return static_cast<std::uint64_t>(sa % sb);
        case guest_op::remu:
            return b == 0 ? a : a % b;
        case guest_op::mulw:
            return sext32(ua32 * ub32);
        case guest_op::divw: {
            std::uint32_t r;
            if (ub32 == 0) r = 0xffffffffu;
            else if (ua32 == 0x80000000u && ub32 == 0xffffffffu) r = ua32;
            else r = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(ua32) / static_cast<std::int32_t>(ub32));
            return sext32(r);
        }
        case guest_op::divuw: {
            const std::uint32_t r = ub32 == 0 ? 0xffffffffu : ua32 / ub32;
            return sext32(r);
        }
        case guest_op::remw: {
            std::uint32_t r;
            if (ub32 == 0) r = ua32;
            else if (ua32 == 0x80000000u && ub32 == 0xffffffffu) r = 0;
            else r = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(ua32) % static_cast<std::int32_t>(ub32));
            return sext32(r);
        }
        case guest_op::remuw: {
            const std::uint32_t r = ub32 == 0 ? ua32 : ua32 % ub32;
            return sext32(r);
        }
        case guest_op::andn: return a & ~b;
        case guest_op::orn: return a | ~b;
        case guest_op::xnor: return ~(a ^ b);
        case guest_op::min_s: return sa < sb ? a : b;
        case guest_op::min_u: return a < b ? a : b;
        case guest_op::max_s: return sa < sb ? b : a;
        case guest_op::max_u: return a < b ? b : a;
        case guest_op::rol: return std::rotl(a, static_cast<int>(b & 63));
        case guest_op::ror:
        case guest_op::rori: return std::rotr(a, static_cast<int>(b & 63));
        case guest_op::clz: return static_cast<std::uint64_t>(std::countl_zero(a));
        case guest_op::ctz: return static_cast<std::uint64_t>(std::countr_zero(a));
        case guest_op::cpop: return static_cast<std::uint64_t>(std::popcount(a));
        case guest_op::sext_b: return sext8(a);
        case guest_op::sext_h: return sext16(a);
        case guest_op::zext_h:
            return static_cast<std::uint64_t>(static_cast<std::uint16_t>(a));
        case guest_op::rev8: return static_cast<std::uint64_t>(std::byteswap(a));
        case guest_op::orc_b: {
            std::uint64_t out = 0;
            for (unsigned sh = 0; sh < 64; sh += 8)
                if (((a >> sh) & 0xffu) != 0)
                    out |= std::uint64_t{0xff} << sh;
            return out;
        }
        default:
            return 0;
        }
    }

    /// One RWX mmap reused for every generated block. Each run copies the new
    /// block to offset 0 and flushes the instruction cache.
    class code_page {
    public:
        code_page() {
            page_ = mmap(nullptr, k_page_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        }
        ~code_page() {
            if (ok()) munmap(page_, k_page_size);
        }
        code_page(const code_page&) = delete;
        code_page& operator=(const code_page&) = delete;

        bool ok() const { return page_ != MAP_FAILED; }
        bool load(const emitter& e) {
            if (!ok() || e.size() > k_page_size) return false;
            std::memcpy(page_, e.bytes().data(), e.size());
            __builtin___clear_cache(static_cast<char*>(page_),
                                    static_cast<char*>(page_) + e.size());
            return true;
        }
        bool run(const emitter& e, run_context* ctx) {
            if (!load(e)) return false;
            using entry = void (*)(run_context*);
            reinterpret_cast<entry>(page_)(ctx);
            return true;
        }
        void* entry() const { return page_; }
    private:
        static constexpr std::size_t k_page_size = 65536;
        void* page_ = nullptr;
    };

    /// Emit one helper instruction at guest PC 0, run it, and compare every
    /// observable result with the independent oracle.
    void run_single(code_page& code, decoded_instruction in, std::uint64_t a,
                    std::uint64_t b) {
        if (in.op == guest_op::rori)
            in.imm = static_cast<std::int64_t>(b & 63);

        std::uint64_t x[32]{};
        x[1] = a;
        x[2] = b;
        run_context ctx{};
        ctx.x = x;

        emitter e;
        e.prologue(offsetof(run_context, x), offsetof(run_context, tlb));
        e.set_va_context(offsetof(run_context, va_page_base));
        e.set_guest_offset(0);
        const bool emitted = riscv::backend::emit_instruction(e, in);
        e.exit_stub(offsetof(run_context, va_page_base),
                    offsetof(run_context, guest_pc),
                    offsetof(run_context, retired), 4);
        if (!emitted) {
            check(false, "helper translation rejected");
            return;
        }
        if (!code.run(e, &ctx)) {
            check(false, "helper block failed to load or run");
            return;
        }

        const std::uint64_t expected = reference(in.op, a, b);
        const std::uint64_t got = in.rd == 0 ? x[0] : x[in.rd];
        const std::uint64_t got_expected = in.rd == 0 ? 0 : expected;
        ++checks;
        if (got != got_expected) {
            ++failures;
            std::fprintf(stderr,
                         "FAIL: op=%d rd=x%u a=%#llx b=%#llx got=%#llx expected=%#llx\n",
                         static_cast<int>(in.op), static_cast<unsigned>(in.rd),
                         static_cast<unsigned long long>(a),
                         static_cast<unsigned long long>(b),
                         static_cast<unsigned long long>(got),
                         static_cast<unsigned long long>(got_expected));
        }
        ++checks;
        if (ctx.retired != 1) {
            ++failures;
            std::fprintf(stderr, "FAIL: op=%d retired=%llu expected 1\n",
                         static_cast<int>(in.op),
                         static_cast<unsigned long long>(ctx.retired));
        }
        ++checks;
        if (ctx.guest_pc != 4) {
            ++failures;
            std::fprintf(stderr, "FAIL: op=%d guest_pc=%llu expected 4\n",
                         static_cast<int>(in.op),
                         static_cast<unsigned long long>(ctx.guest_pc));
        }
        ++checks;
        if (x[0] != 0) {
            ++failures;
            std::fprintf(stderr, "FAIL: x0 modified by op=%d\n",
                         static_cast<int>(in.op));
        }
    }

    /// Directly invoke each math_helpers function through its published address
    /// and compare with the independent oracle. This isolates helper formula
    /// bugs from JIT call/trampoline bugs when a failure is diagnosed.
    void test_helper_table() {
        using cvm2::jit::math_helpers::address_of;
        using cvm2::jit::math_helpers::fn_t;

        check(address_of(guest_op::invalid) == 0, "address_of(invalid) is zero");
        check(address_of(guest_op::add) == 0, "address_of(add) is zero");

        const std::uint64_t pairs[][2] = {
            {0x0123456789abcdefULL, 0xfedcba9876543210ULL},
            {0xffffffffffffffffULL, 2ULL},
            {0x8000000000000000ULL, 0xffffffffffffffffULL},
            {0ULL, 0ULL},
            {0xffffffff12345678ULL, 0x00000001ffffffffULL},
        };
        for (int v = static_cast<int>(guest_op::mul);
             v <= static_cast<int>(guest_op::orc_b); ++v) {
            const auto op = static_cast<guest_op>(v);
            const auto address = address_of(op);
            if (address == 0) {
                check(false, "math_helpers address missing");
                continue;
            }
            const auto fn = reinterpret_cast<fn_t>(address);
            for (const auto& p : pairs) {
                const auto got = fn(p[0], p[1]);
                const auto expected = reference(op, p[0], p[1]);
                ++checks;
                if (got != expected) {
                    ++failures;
                    std::fprintf(stderr,
                                 "FAIL: helper op=%d a=%#llx b=%#llx got=%#llx expected=%#llx\n",
                                 static_cast<int>(op),
                                 static_cast<unsigned long long>(p[0]),
                                 static_cast<unsigned long long>(p[1]),
                                 static_cast<unsigned long long>(got),
                                 static_cast<unsigned long long>(expected));
                }
            }
        }
    }

    /// All 31 helper ops over a cross product of edge operands, emitted through
    /// the public backend route (so the routing, not just math_ext, is covered).
    void test_all_ops(code_page& code) {
        const std::uint64_t a_values[] = {
            0ULL, 1ULL, 2ULL, 3ULL, 7ULL, 0x7fffffffULL, 0x80000000ULL,
            0xffffffffULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL,
            0xffffffffffffffffULL, 0x123456789abcdef0ULL, 0xdeadbeefcafebabeULL,
            0x8000000080000000ULL,
        };
        const std::uint64_t b_values[] = {
            0ULL, 1ULL, 2ULL, 3ULL, 7ULL, 31ULL, 32ULL, 63ULL, 64ULL, 65ULL,
            0x7ffffffdULL, 0x80000000ULL, 0xffffffffULL,
            0xfffffffffffffffeULL, 0xffffffffffffffffULL,
            0x123456789abcdef0ULL, 0xdeadbeefcafebabeULL, 0x100000000ULL,
        };
        const int first = static_cast<int>(guest_op::mul);
        const int last = static_cast<int>(guest_op::orc_b);
        for (int v = first; v <= last; ++v) {
            for (std::uint64_t a : a_values) {
                for (std::uint64_t b : b_values) {
                    decoded_instruction in{};
                    in.op = static_cast<guest_op>(v);
                    in.rd = 3;
                    in.rs1 = 1;
                    in.rs2 = 2;
                    in.jit_able = true;
                    run_single(code, in, a, b);
                }
            }
        }
    }

    void test_rd_zero(code_page& code) {
        const guest_op ops[] = {guest_op::mul, guest_op::divu, guest_op::andn,
                                guest_op::rori, guest_op::rev8};
        for (const auto op : ops) {
            decoded_instruction in{};
            in.op = op;
            in.rd = 0;
            in.rs1 = 1;
            in.rs2 = 2;
            in.jit_able = true;
            run_single(code, in, 0x123456789abcdef0ULL, 7);
        }
    }

    constexpr std::uint32_t enc_r(unsigned f7, unsigned rs2, unsigned rs1,
                                  unsigned f3, unsigned rd, unsigned opc) {
        return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }
    constexpr std::uint32_t enc_i(unsigned imm12, unsigned rs1, unsigned f3,
                                  unsigned rd, unsigned opc) {
        return ((imm12 & 0xfffu) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }

    /// Raw guest instruction -> decode_for<m, zbb> -> backend -> generated code.
    void test_decoded_ops(code_page& code) {
        using cvm2::isa::m;
        using cvm2::isa::zbb;

        struct raw_case {
            const char* name;
            std::uint32_t raw;
            guest_op op;
            std::uint64_t a, b;
        };
        const raw_case cases[] = {
            {"mul", enc_r(0x01, 2, 1, 0, 3, 0x33), guest_op::mul,
             0x0123456789abcdefULL, 0xfedcba9876543210ULL},
            {"divu", enc_r(0x01, 2, 1, 5, 3, 0x33), guest_op::divu, 1234567ULL, 89ULL},
            {"mulw", enc_r(0x01, 2, 1, 0, 3, 0x3B), guest_op::mulw,
             0x12345678ULL, 0x9abcdef0ULL},
            {"andn", enc_r(0x20, 2, 1, 7, 3, 0x33), guest_op::andn,
             0xff00ff00ff00ff00ULL, 0x0f0f0f0f0f0f0f0fULL},
            {"min_s", enc_r(0x05, 2, 1, 4, 3, 0x33), guest_op::min_s,
             static_cast<std::uint64_t>(-5), 7ULL},
            {"ror", enc_r(0x30, 2, 1, 5, 3, 0x33), guest_op::ror,
             0x0123456789abcdefULL, 13ULL},
            {"rori", enc_i((0x18u << 6) | 37u, 1, 5, 3, 0x13), guest_op::rori,
             0x0123456789abcdefULL, 37ULL},
            {"clz", enc_i(0x600, 1, 1, 3, 0x13), guest_op::clz,
             0x0001000000000000ULL, 0ULL},
            {"rev8", enc_i(0x6b8, 1, 5, 3, 0x13), guest_op::rev8,
             0x0123456789abcdefULL, 0ULL},
            {"zext_h", enc_r(0x04, 0, 1, 4, 3, 0x33), guest_op::zext_h,
             0xffffffffffffabcdULL, 1ULL},
        };
        for (const auto& c : cases) {
            const auto none = frontend::riscv::decode_for<>(c.raw);
            check(!none.jit_able && !frontend::riscv::is_math_helper(none.op),
                  "raw helper encoding stays non-JIT without extension tags");
            const auto d = frontend::riscv::decode_for<m, zbb>(c.raw);
            check(d.op == c.op && d.jit_able,
                  "decode_for<m, zbb> recognizes helper encoding");
            run_single(code, d, c.a, c.b);
        }
    }

    /// Call a generated block while capturing sp before and after the call. The
    /// ABI requires the block to return with exactly the incoming sp.
    __attribute__((noinline))
    std::uint64_t call_with_sp_capture(void (*entry)(run_context*), run_context* ctx,
                                       std::uint64_t* sp_after) {
        std::uint64_t sp_before = 0;
        __asm__ volatile("mv %0, sp" : "=r"(sp_before) :: "memory");
        entry(ctx);
        std::uint64_t after = 0;
        __asm__ volatile("mv %0, sp" : "=r"(after) :: "memory");
        *sp_after = after;
        return sp_before;
    }

    /// 120 helper calls back-to-back in one block: checks no stack drift across
    /// calls, exact retirement/PC accounting, and every destination result.
    void test_long_block(code_page& code) {
        constexpr int k_ops = 120;
        constexpr int k_first = static_cast<int>(guest_op::mul);
        constexpr int k_last = static_cast<int>(guest_op::orc_b);
        constexpr int k_span = k_last - k_first + 1;

        const std::uint64_t a = 0xfedcba9876543210ULL;
        const std::uint64_t b = 0x0123456789abcdefULL;
        std::uint64_t x[32]{};
        x[1] = a;
        x[2] = b;
        std::uint64_t expected[32]{};

        emitter e;
        e.prologue(offsetof(run_context, x), offsetof(run_context, tlb));
        e.set_va_context(offsetof(run_context, va_page_base));
        bool emitted = true;
        std::uint64_t off = 0;
        for (int i = 0; i < k_ops; ++i) {
            const auto op = static_cast<guest_op>(k_first + (i % k_span));
            decoded_instruction in{};
            in.op = op;
            // Every tenth helper (including the last) writes x0: an in-block
            // rd=x0 call must still retire and never write the zero register.
            in.rd = (i % 10 == 9)
                        ? 0
                        : static_cast<std::uint8_t>(10 + (i % 20)); // x10..x29
            in.rs1 = 1;
            in.rs2 = 2;
            in.imm = static_cast<std::int64_t>(i % 64);
            in.jit_able = true;
            e.set_guest_offset(off);
            emitted = emitted && riscv::backend::emit_instruction(e, in);
            off += 4;
            if (in.rd != 0)
                expected[in.rd] = reference(
                    op, a, op == guest_op::rori ? static_cast<std::uint64_t>(in.imm) : b);
        }
        const std::uint64_t next_off = off;
        e.exit_stub(offsetof(run_context, va_page_base),
                    offsetof(run_context, guest_pc),
                    offsetof(run_context, retired), next_off);
        check(emitted, "long block of 120 helper translations all emit");

        run_context ctx{};
        ctx.x = x;
        check(code.load(e), "long helper block fits and loads into the code page");
        std::uint64_t sp_after = 0;
        const auto sp_before = call_with_sp_capture(
            reinterpret_cast<void (*)(run_context*)>(code.entry()), &ctx, &sp_after);
        check(sp_before == sp_after, "sp is restored exactly after 120 helper calls");
        check(ctx.retired == static_cast<std::uint64_t>(k_ops),
              "long block retires all 120 helper ops");
        check(ctx.guest_pc == next_off,
              "long block advances guest PC by four for each helper op");

        int wrong_values = 0;
        for (int r = 10; r <= 29; ++r)
            if (x[r] != expected[r]) ++wrong_values;
        if (wrong_values != 0)
            std::fprintf(stderr, "FAIL: long block has %d wrong destination registers\n",
                         wrong_values);
        check(wrong_values == 0,
              "long block leaves every destination register at its last helper result");

        const int untouched[] = {0, 3, 4, 5, 6, 7, 8, 9, 30, 31};
        int changed_untouched = 0;
        for (int r : untouched)
            if (x[r] != 0) ++changed_untouched;
        check(changed_untouched == 0, "long block never writes unwritten guest registers");
        check(x[1] == a && x[2] == b, "long block leaves its source operands unchanged");
    }

    /// A helper call followed by base ALU instructions in the same block proves
    /// the block continues correctly after the helper returns.
    void test_helper_then_alu(code_page& code) {
        std::uint64_t x[32]{};
        x[1] = 6;
        x[2] = 7;
        run_context ctx{};
        ctx.x = x;

        emitter e;
        e.prologue(offsetof(run_context, x), offsetof(run_context, tlb));
        e.set_va_context(offsetof(run_context, va_page_base));
        bool ok = true;
        decoded_instruction in{};
        in.jit_able = true;

        in.op = guest_op::mul; in.rd = 3; in.rs1 = 1; in.rs2 = 2;
        ok = ok && riscv::backend::emit_instruction(e, in);
        in.op = guest_op::add; in.rd = 4; in.rs1 = 3; in.rs2 = 1;
        ok = ok && riscv::backend::emit_instruction(e, in);
        in.op = guest_op::clz; in.rd = 5; in.rs1 = 4; in.rs2 = 0; in.imm = 0;
        ok = ok && riscv::backend::emit_instruction(e, in);
        e.exit_stub(offsetof(run_context, va_page_base),
                    offsetof(run_context, guest_pc),
                    offsetof(run_context, retired), 12);
        check(ok, "helper + base ALU block translates");
        check(code.run(e, &ctx), "helper + base ALU block executes");
        check(x[3] == 42ULL, "MUL inside the mixed block");
        check(x[4] == 48ULL, "base ADD consumes the MUL helper result");
        check(x[5] == 58ULL, "CLZ helper consumes the ADD result");
        check(ctx.retired == 3, "mixed helper/base block retires each instruction once");
        check(ctx.guest_pc == 12, "mixed helper/base block falls through to the next PC");
    }
} // namespace
#endif

int main() {
#if defined(__linux__) && defined(__riscv)
    code_page code;
    check(code.ok(), "math test code page is executable");
    if (!code.ok()) {
        std::fprintf(stderr, "FAIL: cannot allocate executable code page\n");
        return 3;
    }
    test_helper_table();
    test_all_ops(code);
    test_rd_zero(code);
    test_decoded_ops(code);
    test_long_block(code);
    test_helper_then_alu(code);
    std::printf("math runtime: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
#else
    std::printf("skip: requires Linux RISC-V (build with a riscv64 cross compiler)\n");
    return 77;
#endif
}
