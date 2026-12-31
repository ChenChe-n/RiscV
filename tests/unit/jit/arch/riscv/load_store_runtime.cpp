// Standalone RV64 runtime verification for the RISC-V JIT load/store fast path.
// Build for riscv64-linux-gnu with -static and run under qemu-riscv64.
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
#include "cvm2/jit/memory/va_table.hpp"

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

    decoded_instruction load_insn(unsigned funct3, unsigned rd, unsigned rs1,
                                  std::int64_t imm = 0) {
        decoded_instruction in{};
        in.op = guest_op::load;
        in.length = 4;
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.funct3 = static_cast<std::uint8_t>(funct3);
        in.imm = imm;
        in.jit_able = true;
        return in;
    }

    decoded_instruction store_insn(unsigned funct3, unsigned rs2, unsigned rs1,
                                   std::int64_t imm = 0) {
        decoded_instruction in{};
        in.op = guest_op::store;
        in.length = 4;
        in.rs2 = static_cast<std::uint8_t>(rs2);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.funct3 = static_cast<std::uint8_t>(funct3);
        in.imm = imm;
        in.jit_able = true;
        return in;
    }

    decoded_instruction alu_insn(guest_op op, unsigned rd, unsigned rs1,
                                 unsigned rs2 = 0, std::int64_t imm = 0) {
        decoded_instruction in{};
        in.op = op;
        in.length = 4;
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.rs2 = static_cast<std::uint8_t>(rs2);
        in.imm = imm;
        in.jit_able = true;
        return in;
    }

    constexpr std::uint64_t k_va_base = 0x40000;
    constexpr std::uint64_t k_ppn = 0x5000;
    constexpr std::uint64_t k_pa_page = k_ppn << 12;
    constexpr std::uint64_t k_version = 0x5a5a;

    void put_le(std::uint8_t* p, std::uint64_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            p[i] = static_cast<std::uint8_t>(v >> (8 * i));
    }

    struct fixture {
        alignas(4096) std::uint8_t host[4096];
        std::uint64_t x[32];
        va_table table;
        jit_run_context ctx;

        fixture() : table(16) {
            std::memset(host, 0, sizeof(host));
            std::memset(x, 0, sizeof(x));
            ctx = {};
            ctx.x = x;
            ctx.va_page_base = k_va_base;
            ctx.tlb = table.data();
            ctx.tlb_entries = table.data();
            ctx.tlb_count = table.size();
            ctx.tlb_version = k_version;
        }

        void map_page(std::uint64_t va, std::uint64_t ppn, std::uint8_t permissions) {
            table.insert(va, ppn << 12, k_version, permissions,
                         reinterpret_cast<std::byte*>(host), 12);
        }
        void map_default() {
            map_page(k_va_base, k_ppn,
                     va_table::read | va_table::write | va_table::execute);
        }
    };

    void start(emitter& e) {
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
    }

    void finish(emitter& e, std::uint64_t next_guest_offset) {
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), next_guest_offset);
    }

    bool emit_at(emitter& e, std::uint64_t guest_offset, const decoded_instruction& in) {
        e.set_guest_offset(guest_offset);
        return riscv::backend::emit_instruction(e, in);
    }

    class code_page {
    public:
        explicit code_page(const emitter& e) : size_(e.size()) {
            void* p = mmap(nullptr, size_, PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p != MAP_FAILED) {
                page_ = p;
                std::memcpy(page_, e.bytes().data(), size_);
                __builtin___clear_cache(static_cast<char*>(page_),
                                        static_cast<char*>(page_) + size_);
            }
        }
        ~code_page() {
            if (page_ != nullptr) munmap(page_, size_);
        }
        bool ok() const { return page_ != nullptr; }
        std::uint64_t address(std::size_t offset) const {
            return reinterpret_cast<std::uint64_t>(static_cast<std::uint8_t*>(page_) + offset);
        }
        void run(jit_run_context* ctx) const {
            using entry = void (*)(jit_run_context*);
            reinterpret_cast<entry>(page_)(ctx);
        }
    private:
        void* page_ = nullptr;
        std::size_t size_ = 0;
    };

    void test_load_widths() {
        fixture f;
        f.x[1] = k_va_base;
        put_le(f.host + 0, 0x0123456789abcdefULL, 8);
        put_le(f.host + 8, 0x80000001ULL, 4);
        put_le(f.host + 12, 0xfedcba98ULL, 4);
        f.host[16] = 0x80;
        f.host[17] = 0x81;
        put_le(f.host + 18, 0x8001ULL, 2);
        put_le(f.host + 20, 0x8002ULL, 2);
        f.map_default();

        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, load_insn(3, 2, 1, 0));     // ld
        ok = ok && emit_at(e, 4, load_insn(2, 3, 1, 8));     // lw
        ok = ok && emit_at(e, 8, load_insn(6, 4, 1, 12));    // lwu
        ok = ok && emit_at(e, 12, load_insn(0, 5, 1, 16));   // lb
        ok = ok && emit_at(e, 16, load_insn(4, 6, 1, 17));   // lbu
        ok = ok && emit_at(e, 20, load_insn(1, 7, 1, 18));   // lh
        ok = ok && emit_at(e, 24, load_insn(5, 8, 1, 20));   // lhu
        ok = ok && emit_at(e, 28, alu_insn(guest_op::addi, 9, 0, 0, 40));
        ok = ok && emit_at(e, 32, alu_insn(guest_op::add, 10, 9, 9));
        finish(e, 36);
        check(ok, "load-width block translates");
        code_page code(e);
        check(code.ok(), "load-width code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.x[2] == 0x0123456789abcdefULL, "LD reads 8 bytes");
        check(f.x[3] == 0xffffffff80000001ULL, "LW sign-extends");
        check(f.x[4] == 0x00000000fedcba98ULL, "LWU zero-extends");
        check(f.x[5] == 0xffffffffffffff80ULL, "LB sign-extends");
        check(f.x[6] == 0x81ULL, "LBU zero-extends");
        check(f.x[7] == 0xffffffffffff8001ULL, "LH sign-extends");
        check(f.x[8] == 0x8002ULL, "LHU zero-extends");
        check(f.x[9] == 40 && f.x[10] == 80, "ADD/ADDI after loads still execute");
        check(f.ctx.retired == 9, "all hit loads and following ALU retire");
        check(f.ctx.guest_pc == k_va_base + 36, "block falls through to next PC");
        check(f.ctx.exit_reason == exit_block_end, "fallthrough keeps block-end reason");
    }

    void test_load_to_x0() {
        fixture f;
        f.x[1] = k_va_base;
        f.host[0] = 0x7f;
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, load_insn(0, 0, 1, 0));                  // lb x0, 0(x1)
        ok = ok && emit_at(e, 4, alu_insn(guest_op::addi, 4, 0, 0, 7));
        finish(e, 8);
        check(ok, "load-to-x0 block translates");
        code_page code(e);
        check(code.ok(), "load-to-x0 code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.x[0] == 0, "load with rd=x0 leaves x0 zero");
        check(f.x[4] == 7, "instruction after load-to-x0 executes");
        check(f.ctx.retired == 2, "load with rd=x0 still retires");
        check(f.ctx.guest_pc == k_va_base + 8, "load-to-x0 block falls through");
    }

    enum class load_miss_kind { empty, wrong_version, no_read, wrong_vpn };

    void test_load_tlb_miss(load_miss_kind kind) {
        fixture f;
        f.x[1] = k_va_base;
        f.x[4] = 0x1234;
        const char* label = "";
        switch (kind) {
        case load_miss_kind::empty:
            label = "load miss (empty table)";
            break;
        case load_miss_kind::wrong_version:
            f.map_default();
            f.ctx.tlb_version = k_version + 1;
            label = "load miss (stale version)";
            break;
        case load_miss_kind::no_read:
            f.map_page(k_va_base, k_ppn, va_table::write | va_table::execute);
            label = "load miss (read permission absent)";
            break;
        case load_miss_kind::wrong_vpn:
            f.map_page(k_va_base + 0x10000, k_ppn,
                       va_table::read | va_table::write | va_table::execute);
            label = "load miss (same slot, different VPN)";
            break;
        }

        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, alu_insn(guest_op::addi, 3, 0, 0, 5));  // addi x3,x0,5
        ok = ok && emit_at(e, 4, load_insn(3, 2, 1, 0));                 // ld x2,0(x1)
        ok = ok && emit_at(e, 8, alu_insn(guest_op::addi, 4, 0, 0, 9));
        finish(e, 12);
        check(ok, label);
        code_page code(e);
        check(code.ok(), label);
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.ctx.exit_reason == exit_tlb_miss, label);
        check(f.ctx.guest_pc == k_va_base + 4, "miss PC is the load instruction VA");
        check(f.ctx.retired == 1, "miss retires only instructions before the load");
        check(f.x[3] == 5, "instruction before the miss executed");
        check(f.x[2] == 0, "missed load does not update rd");
        check(f.x[4] == 0x1234, "instruction after the miss does not execute");
    }

    void test_load_boundary_unaligned() {
        fixture f;
        f.x[1] = k_va_base + 1;
        f.x[2] = 0xdeadbeefULL;
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, load_insn(3, 2, 1, 0));  // ld from odd VA
        ok = ok && emit_at(e, 4, alu_insn(guest_op::addi, 4, 0, 0, 9));
        finish(e, 8);
        check(ok, "unaligned load block translates");
        code_page code(e);
        check(code.ok(), "unaligned load code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.ctx.exit_reason == exit_access_boundary, "unaligned LD exits access_boundary");
        check(f.ctx.guest_pc == k_va_base, "unaligned LD PC is its own VA");
        check(f.ctx.retired == 0, "unaligned LD is not retired");
        check(f.x[2] == 0xdeadbeefULL, "unaligned LD leaves rd untouched");
        check(f.x[4] == 0, "instruction after unaligned LD does not execute");
    }

    void test_load_page_cross() {
        fixture f;
        f.x[1] = k_va_base + 4094;
        f.x[2] = 0xdeadbeefULL;
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, load_insn(2, 2, 1, 0));  // lw at page offset 4094
        ok = ok && emit_at(e, 4, alu_insn(guest_op::addi, 4, 0, 0, 9));
        finish(e, 8);
        check(ok, "page-crossing load block translates");
        code_page code(e);
        check(code.ok(), "page-crossing load code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.ctx.exit_reason == exit_access_boundary, "page-crossing LW exits access_boundary");
        check(f.ctx.guest_pc == k_va_base, "page-crossing LW PC is its own VA");
        check(f.ctx.retired == 0, "page-crossing LW is not retired");
        check(f.x[2] == 0xdeadbeefULL, "page-crossing LW leaves rd untouched");
        check(f.x[4] == 0, "instruction after page-crossing LW does not execute");
    }

    void test_load_page_end_hits() {
        fixture f;
        f.x[1] = k_va_base + 4088;
        put_le(f.host + 4088, 0x0011223344556677ULL, 8);
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, load_insn(3, 2, 1, 0));  // LD at 4088, ends exactly at 4096
        ok = ok && emit_at(e, 4, load_insn(2, 3, 1, 4));  // LW at 4092, ends exactly at 4096
        finish(e, 8);
        check(ok, "page-end load block translates");
        code_page code(e);
        check(code.ok(), "page-end load code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        check(f.x[2] == 0x0011223344556677ULL, "LD ending at page boundary hits");
        check(f.x[3] == 0x00112233ULL, "LW ending at page boundary hits");
        check(f.ctx.retired == 2 && f.ctx.guest_pc == k_va_base + 8,
              "page-end loads retire and fall through");
    }

    void check_store_width(unsigned funct3, unsigned width, std::size_t page_off) {
        fixture f;
        for (auto& b : f.host) b = 0xaa;
        f.x[1] = k_va_base + page_off;
        f.x[2] = 0x1122334455667788ULL;
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, alu_insn(guest_op::addi, 9, 0, 0, 1));
        ok = ok && emit_at(e, 4, store_insn(funct3, 2, 1, 0));
        ok = ok && emit_at(e, 8, alu_insn(guest_op::addi, 10, 0, 0, 99));
        finish(e, 12);
        check(ok, "store block translates");
        code_page code(e);
        check(code.ok(), "store code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        bool bytes_ok = true;
        for (std::size_t i = 0; i < sizeof(f.host); ++i) {
            const bool in_range = i >= page_off && i < page_off + width;
            const auto expected = in_range
                ? static_cast<std::uint8_t>(0x1122334455667788ULL >> (8 * (i - page_off)))
                : static_cast<std::uint8_t>(0xaa);
            if (f.host[i] != expected) {
                bytes_ok = false;
                break;
            }
        }
        check(bytes_ok, "store writes exactly its width and leaves neighbours intact");
        check(f.ctx.store_pa == (k_pa_page | page_off), "store records store_pa = ppn<<12 | offset");
        check(f.ctx.store_len == width, "store records store_len");
        check(f.ctx.retired == 2, "retired includes the completed store");
        check(f.ctx.exit_reason == exit_store_retired, "store exits store_retired");
        check(f.ctx.guest_pc == k_va_base + 8, "store exit PC is the following instruction");
        check(f.x[9] == 1 && f.x[10] == 0, "instruction after store does not execute");
    }

    enum class store_miss_kind { empty, no_write, wrong_version };

    void test_store_tlb_miss(store_miss_kind kind) {
        fixture f;
        for (auto& b : f.host) b = 0xaa;
        f.x[1] = k_va_base + 0x100;
        f.x[2] = 0x1122334455667788ULL;
        const char* label = "";
        switch (kind) {
        case store_miss_kind::empty:
            label = "store miss (empty table)";
            break;
        case store_miss_kind::no_write:
            f.map_page(k_va_base, k_ppn, va_table::read | va_table::execute);
            label = "store miss (write permission absent)";
            break;
        case store_miss_kind::wrong_version:
            f.map_default();
            f.ctx.tlb_version = k_version + 1;
            label = "store miss (stale version)";
            break;
        }

        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, alu_insn(guest_op::addi, 9, 0, 0, 1));
        ok = ok && emit_at(e, 4, store_insn(3, 2, 1, 0));  // sd x2, 0(x1)
        ok = ok && emit_at(e, 8, alu_insn(guest_op::addi, 10, 0, 0, 99));
        finish(e, 12);
        check(ok, label);
        code_page code(e);
        check(code.ok(), label);
        if (!code.ok()) return;
        code.run(&f.ctx);
        bool untouched = true;
        for (auto b : f.host) if (b != 0xaa) untouched = false;
        check(untouched, "missed store leaves host memory untouched");
        check(f.ctx.exit_reason == exit_tlb_miss, label);
        check(f.ctx.guest_pc == k_va_base + 4, "missed store PC is the store instruction VA");
        check(f.ctx.retired == 1, "missed store retires only prior instructions");
        check(f.ctx.store_pa == 0 && f.ctx.store_len == 0, "missed store leaves store record clear");
        check(f.x[9] == 1 && f.x[10] == 0, "instruction after missed store does not execute");
    }

    void test_store_boundary() {
        fixture f;
        for (auto& b : f.host) b = 0xaa;
        f.x[1] = k_va_base + 0x103;  // misaligned SD
        f.x[2] = 0x1122334455667788ULL;
        f.map_default();
        emitter e;
        start(e);
        bool ok = true;
        ok = ok && emit_at(e, 0, alu_insn(guest_op::addi, 9, 0, 0, 1));
        ok = ok && emit_at(e, 4, store_insn(3, 2, 1, 0));
        ok = ok && emit_at(e, 8, alu_insn(guest_op::addi, 10, 0, 0, 99));
        finish(e, 12);
        check(ok, "unaligned store block translates");
        code_page code(e);
        check(code.ok(), "unaligned store code is executable");
        if (!code.ok()) return;
        code.run(&f.ctx);
        bool untouched = true;
        for (auto b : f.host) if (b != 0xaa) untouched = false;
        check(untouched, "unaligned store leaves host memory untouched");
        check(f.ctx.exit_reason == exit_access_boundary, "unaligned store exits access_boundary");
        check(f.ctx.guest_pc == k_va_base + 4, "unaligned store PC is its own VA");
        check(f.ctx.retired == 1, "unaligned store is not retired");
        check(f.ctx.store_pa == 0 && f.ctx.store_len == 0,
              "unaligned store leaves store record clear");
        check(f.x[9] == 1 && f.x[10] == 0, "instruction after unaligned store does not execute");
    }

    void test_prologue_dispatch_entry() {
        fixture f;
        f.x[1] = k_va_base;
        put_le(f.host, 0x123456789abcdef0ULL, 8);
        f.map_default();
        emitter e;
        e.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                            offsetof(jit_run_context, entry_host));
        const std::size_t body = e.size();
        bool ok = emit_at(e, 0, load_insn(3, 2, 1, 0));
        finish(e, 4);
        check(ok, "prologue_dispatch block translates");
        code_page code(e);
        check(code.ok(), "prologue_dispatch code is executable");
        if (!code.ok()) return;
        f.ctx.entry_host = code.address(body);
        code.run(&f.ctx);
        check(f.x[2] == 0x123456789abcdef0ULL, "prologue_dispatch reaches the entry_host body");
        check(f.ctx.retired == 1 && f.ctx.guest_pc == k_va_base + 4,
              "load hit entered through prologue_dispatch retires and falls through");
        check(f.ctx.exit_reason == exit_block_end, "prologue_dispatch entry keeps block-end reason");
    }
} // namespace
#endif

int main() {
#if defined(__linux__) && defined(__riscv)
    test_load_widths();
    test_load_to_x0();
    test_load_tlb_miss(load_miss_kind::empty);
    test_load_tlb_miss(load_miss_kind::wrong_version);
    test_load_tlb_miss(load_miss_kind::no_read);
    test_load_tlb_miss(load_miss_kind::wrong_vpn);
    test_load_boundary_unaligned();
    test_load_page_cross();
    test_load_page_end_hits();
    check_store_width(0, 1, 0x101);  // SB
    check_store_width(1, 2, 0x202);  // SH
    check_store_width(2, 4, 0x304);  // SW
    check_store_width(3, 8, 0x408);  // SD
    test_store_tlb_miss(store_miss_kind::empty);
    test_store_tlb_miss(store_miss_kind::no_write);
    test_store_tlb_miss(store_miss_kind::wrong_version);
    test_store_boundary();
    test_prologue_dispatch_entry();
    std::printf("riscv load/store runtime: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
#else
    std::printf("skip: requires Linux RISC-V (build with a riscv64 cross compiler)\n");
    return 77;
#endif
}
