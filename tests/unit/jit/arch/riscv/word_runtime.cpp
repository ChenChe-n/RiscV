// Standalone RV64 runtime verification for RV64I word-size (*W) JIT operations.
// Build for riscv64-linux-gnu with -static and run under qemu-riscv64; it avoids
// cvm2/cvm2.hpp so no SoftFloat library is needed. Returns 77 when not built
// for a Linux RISC-V host.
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

#include "cvm2/jit/arch/riscv/backend.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"

#if defined(__linux__) && defined(__riscv)
namespace {
    using namespace cvm2::jit;
    using frontend::riscv::decoded_instruction;
    using frontend::riscv::guest_op;
    using riscv::emitter;

    int failures = 0;
    int checks = 0;

    void check(bool ok, const char* what) {
        ++checks;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", what);
        }
    }

    void check_value(bool ok, const char* what, unsigned rd,
                     std::uint64_t got, std::uint64_t expected) {
        ++checks;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s (x%u = %#llx, expected %#llx)\n",
                         what, rd, static_cast<unsigned long long>(got),
                         static_cast<unsigned long long>(expected));
        }
    }

    /// Sign-extend the low 32 bits of a value into 64 bits (RV64 *W result).
    std::uint64_t sext32(std::uint32_t v) {
        return static_cast<std::uint64_t>(
            static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
    }

    constexpr std::uint32_t enc_r(unsigned f7, unsigned rs2, unsigned rs1,
                                  unsigned f3, unsigned rd, unsigned opc) {
        return (f7 << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }
    constexpr std::uint32_t enc_i(unsigned imm12, unsigned rs1, unsigned f3,
                                  unsigned rd, unsigned opc) {
        return ((imm12 & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | opc;
    }

    decoded_instruction make_insn(guest_op op, unsigned rd, unsigned rs1,
                                  unsigned rs2 = 0, std::int64_t imm = 0) {
        decoded_instruction in{};
        in.op = op;
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.rs2 = static_cast<std::uint8_t>(rs2);
        in.imm = imm;
        return in;
    }

    class code_page {
    public:
        code_page() {
            page_ = mmap(nullptr, k_page_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        }
        ~code_page() {
            if (ok()) munmap(page_, k_page_size);
        }
        bool ok() const { return page_ != MAP_FAILED; }
        bool run(const emitter& e, jit_run_context* ctx) {
            if (!ok() || e.size() > k_page_size) return false;
            std::memcpy(page_, e.bytes().data(), e.size());
            __builtin___clear_cache(static_cast<char*>(page_),
                                    static_cast<char*>(page_) + e.size());
            using entry = void (*)(jit_run_context*);
            reinterpret_cast<entry>(page_)(ctx);
            return true;
        }
    private:
        static constexpr std::size_t k_page_size = 4096;
        void* page_ = nullptr;
    };

    // Expected semantics helpers, written independently of the JIT translators.
    std::uint64_t exp_addw(std::uint64_t a, std::uint64_t b) {
        return sext32(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
    }
    std::uint64_t exp_subw(std::uint64_t a, std::uint64_t b) {
        return sext32(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
    }
    std::uint64_t exp_sllw(std::uint64_t a, std::uint64_t b) {
        return sext32(static_cast<std::uint32_t>(a) << (b & 31));
    }
    std::uint64_t exp_srlw(std::uint64_t a, std::uint64_t b) {
        return sext32(static_cast<std::uint32_t>(a) >> (b & 31));
    }
    std::uint64_t exp_sraw(std::uint64_t a, std::uint64_t b) {
        const auto v = static_cast<std::int32_t>(static_cast<std::uint32_t>(a));
        return sext32(static_cast<std::uint32_t>(v >> (b & 31)));
    }

    /// Emit, execute and check a single word instruction placed at guest PC 0.
    bool run_word(code_page& code, const decoded_instruction& in,
                  std::uint64_t a, std::uint64_t b,
                  std::uint64_t expected, const char* what) {
        std::uint64_t x[32]{};
        x[1] = a;
        x[2] = b;
        jit_run_context ctx{};
        ctx.x = x;
        ctx.va_page_base = 0;

        emitter e;
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
        e.set_guest_offset(0);
        bool ok = riscv::backend::emit_instruction(e, in);
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), 4);
        if (!ok) {
            check(false, what);
            return false;
        }
        if (!code.run(e, &ctx)) {
            check(false, what);
            return false;
        }
        if (in.rd == 0)
            check_value(x[0] == 0, what, 0, x[0], 0);
        else
            check_value(x[in.rd] == expected, what, in.rd, x[in.rd], expected);
        check(x[0] == 0, "x0 remains zero");
        check(ctx.retired == 1, "single word op retires exactly once");
        check(ctx.guest_pc == 4, "single word op advances guest PC by four");
        return in.rd == 0 || x[in.rd] == expected;
    }

    void test_register_ops(code_page& code) {
        const std::uint64_t values[] = {
            0ULL, 1ULL, 2ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL,
            0x12345678ULL, 0x9abcdef0ULL, 0xffffffff80000000ULL,
            0x0000000080000001ULL, 0xdeadbeefcafebabeULL, 0xfffffffffffffff9ULL
        };
        const std::uint64_t add_operands[] = {
            0ULL, 1ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL,
            0xffffffffffffffffULL, 0x123456789abcdef0ULL
        };
        // Register shift counts: word ops use the low five bits only.
        const std::uint64_t counts[] = {
            0ULL, 1ULL, 31ULL, 32ULL, 33ULL, 63ULL, 64ULL,
            0xffffffffffffffe0ULL, 0xffffffffffffffffULL,
            0x8000000000000001ULL, 0x7fffffffffffffffULL
        };

        auto run_binary = [&](const char* name, std::uint32_t raw, guest_op op,
                              const std::uint64_t* rhs, std::size_t rhs_count,
                              std::uint64_t (*expected)(std::uint64_t, std::uint64_t)) {
            const auto d = frontend::riscv::decode(raw);
            check(d.op == op && d.jit_able, name);
            for (std::uint64_t a : values) {
                for (std::size_t i = 0; i < rhs_count; ++i) {
                    const std::uint64_t b = rhs[i];
                    char msg[160];
                    std::snprintf(msg, sizeof msg, "%s a=%#llx b=%#llx",
                                  name, static_cast<unsigned long long>(a),
                                  static_cast<unsigned long long>(b));
                    run_word(code, d, a, b, expected(a, b), msg);
                }
            }
        };

        run_binary("addw", enc_r(0, 2, 1, 0, 3, 0x3B), guest_op::addw,
                   add_operands, sizeof add_operands / sizeof add_operands[0], exp_addw);
        run_binary("subw", enc_r(0x20, 2, 1, 0, 3, 0x3B), guest_op::subw,
                   add_operands, sizeof add_operands / sizeof add_operands[0], exp_subw);
        run_binary("sllw", enc_r(0, 2, 1, 1, 3, 0x3B), guest_op::sllw,
                   counts, sizeof counts / sizeof counts[0], exp_sllw);
        run_binary("srlw", enc_r(0, 2, 1, 5, 3, 0x3B), guest_op::srlw,
                   counts, sizeof counts / sizeof counts[0], exp_srlw);
        run_binary("sraw", enc_r(0x20, 2, 1, 5, 3, 0x3B), guest_op::sraw,
                   counts, sizeof counts / sizeof counts[0], exp_sraw);
    }

    void test_immediate_ops(code_page& code) {
        const std::uint64_t values[] = {
            0ULL, 1ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL,
            0x12345678ULL, 0x9abcdef0ULL, 0xffffffff80000000ULL,
            0xdeadbeefcafebabeULL, 0xfffffffffffffff9ULL
        };
        const int immediates[] = {-2048, -1, 0, 1, 7, -123, 456, 2047};

        for (int imm : immediates) {
            const auto d = frontend::riscv::decode(
                enc_i(static_cast<unsigned>(imm) & 0xfff, 1, 0, 3, 0x1B));
            check(d.op == guest_op::addiw && d.jit_able && d.imm == imm,
                  "addiw decode with signed immediate");
            for (std::uint64_t a : values) {
                const std::uint64_t expected = sext32(
                    static_cast<std::uint32_t>(a) +
                    static_cast<std::uint32_t>(static_cast<std::int32_t>(imm)));
                char msg[160];
                std::snprintf(msg, sizeof msg, "addiw a=%#llx imm=%d",
                              static_cast<unsigned long long>(a), imm);
                run_word(code, d, a, 0, expected, msg);
            }
        }

        struct shift_case {
            const char* name;
            std::uint32_t raw;
            guest_op op;
            std::uint64_t (*expected)(std::uint64_t, std::uint64_t);
        };
        for (unsigned shamt = 0; shamt < 32; ++shamt) {
            const shift_case cases[] = {
                {"slliw", enc_r(0x00, shamt, 1, 1, 3, 0x1B), guest_op::slliw, exp_sllw},
                {"srliw", enc_r(0x00, shamt, 1, 5, 3, 0x1B), guest_op::srliw, exp_srlw},
                {"sraiw", enc_r(0x20, shamt, 1, 5, 3, 0x1B), guest_op::sraiw, exp_sraw},
            };
            for (const auto& c : cases) {
                const auto d = frontend::riscv::decode(c.raw);
                check(d.op == c.op && d.jit_able && d.imm == static_cast<std::int64_t>(shamt),
                      "immediate word shift decode with five-bit shamt");
                for (std::uint64_t a : values) {
                    char msg[160];
                    std::snprintf(msg, sizeof msg, "%s a=%#llx shamt=%u",
                                  c.name, static_cast<unsigned long long>(a), shamt);
                    run_word(code, d, a, 0, c.expected(a, shamt), msg);
                }
            }
        }
    }

    void test_register_shift_immediate_rejects_extra_count_bit() {
        // *W immediate shifts have only five shamt bits; bit 25 is funct7.
        for (std::uint32_t raw : {
                 enc_r(0x01, 1, 1, 1, 3, 0x1B),   // slliw with bit25 set
                 enc_r(0x01, 1, 1, 5, 3, 0x1B),   // srliw with bit25 set
                 enc_r(0x21, 1, 1, 5, 3, 0x1B),   // sraiw with bit25 set
             }) {
            const auto d = frontend::riscv::decode(raw);
            check(d.op == guest_op::invalid && !d.jit_able,
                  "word immediate shift rejects count bit 5");
        }
    }

    void test_x0_destinations(code_page& code) {
        const std::uint64_t a = 0xfffffffffffffff9ULL;
        const std::uint64_t b = 32ULL;
        const std::uint32_t raws[] = {
            enc_r(0, 2, 1, 0, 0, 0x3B),       // addw x0
            enc_r(0x20, 2, 1, 0, 0, 0x3B),    // subw x0
            enc_i(7, 1, 0, 0, 0x1B),          // addiw x0
            enc_r(0, 2, 1, 1, 0, 0x3B),       // sllw x0
            enc_r(0, 2, 1, 5, 0, 0x3B),       // srlw x0
            enc_r(0x20, 2, 1, 5, 0, 0x3B),    // sraw x0
            enc_r(0x00, 5, 1, 1, 0, 0x1B),    // slliw x0, 5
            enc_r(0x00, 5, 1, 5, 0, 0x1B),    // srliw x0, 5
            enc_r(0x20, 5, 1, 5, 0, 0x1B),    // sraiw x0, 5
        };
        for (std::uint32_t raw : raws) {
            const auto d = frontend::riscv::decode(raw);
            check(d.rd == 0 && frontend::riscv::is_word(d.op) && d.jit_able,
                  "word op with rd=x0 still decodes as JIT-able");
            run_word(code, d, a, b, 0, "word op with rd=x0");
        }
    }

    void test_mixed_block(code_page& code) {
        std::uint64_t x[32]{};
        x[1] = 0xfffffffffffffff9ULL; // low 32 = 0xfffffff9
        x[2] = 0xffffffff12345678ULL; // low 32 = 0x12345678, dirty upper bits
        x[3] = 1;
        jit_run_context ctx{};
        ctx.x = x;
        ctx.va_page_base = 0;

        emitter e;
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
        bool ok = true;
        std::uint64_t off = 0;
        const auto emit = [&](const decoded_instruction& in) {
            e.set_guest_offset(off);
            ok = ok && riscv::backend::emit_instruction(e, in);
            off += 4;
        };
        emit(make_insn(guest_op::addi, 4, 0, 0, 10));
        emit(make_insn(guest_op::addiw, 5, 4, 0, 7));
        emit(make_insn(guest_op::addw, 6, 4, 5));
        emit(make_insn(guest_op::addw, 0, 4, 5));
        emit(make_insn(guest_op::addiw, 7, 0, 0, 7));
        emit(make_insn(guest_op::sllw, 8, 2, 3));
        emit(make_insn(guest_op::srlw, 9, 2, 3));
        emit(make_insn(guest_op::sraw, 10, 2, 3));
        emit(make_insn(guest_op::srliw, 11, 1, 0, 0));
        emit(make_insn(guest_op::sraiw, 12, 2, 0, 4));
        emit(make_insn(guest_op::slliw, 13, 3, 0, 31));
        const std::uint64_t next_off = off;
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), next_off);
        check(ok, "mixed word block translates");
        check(code.run(e, &ctx), "mixed word block executes");
        check(x[4] == 10ULL, "ADDI in mixed block");
        check(x[5] == 17ULL, "ADDIW in mixed block");
        check(x[6] == 27ULL, "ADDW in mixed block");
        check(x[0] == 0ULL, "x0 destination suppressed in mixed block");
        check(x[7] == 7ULL, "ADDIW reading x0 in mixed block");
        check(x[8] == 0x2468acf0ULL, "SLLW in mixed block");
        check(x[9] == 0x091a2b3cULL, "SRLW in mixed block");
        check(x[10] == 0x091a2b3cULL, "SRAW in mixed block");
        check(x[11] == 0xfffffffffffffff9ULL, "SRLIW by zero sign-extends in mixed block");
        check(x[12] == 0x01234567ULL, "SRAIW in mixed block");
        check(x[13] == 0xffffffff80000000ULL, "SLLIW in mixed block");
        check(ctx.retired == 11, "mixed block retires all eleven instructions");
        check(ctx.guest_pc == next_off, "mixed block falls through to the next PC");
    }
} // namespace
#endif

int main() {
#if defined(__linux__) && defined(__riscv)
    code_page code;
    check(code.ok(), "word test code page is executable");
    if (!code.ok()) {
        std::fprintf(stderr, "FAIL: cannot allocate executable code page\n");
        return 3;
    }
    test_register_ops(code);
    test_immediate_ops(code);
    test_register_shift_immediate_rejects_extra_count_bit();
    test_x0_destinations(code);
    test_mixed_block(code);
    std::printf("riscv word runtime: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
#else
    std::printf("skip: requires Linux RISC-V (build with a riscv64 cross compiler)\n");
    return 77;
#endif
}
