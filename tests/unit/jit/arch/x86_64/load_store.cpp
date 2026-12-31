#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

#include "cvm2/jit/arch/x86-64/translate.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    using cvm2::jit::exit_access_boundary;
    using cvm2::jit::exit_store_retired;
    using cvm2::jit::exit_tlb_miss;
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;
    using cvm2::jit::va_table;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::decode;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::x86_64::emitter;
    using cvm2::jit::x86_64::translate::load_store;
    namespace translate = cvm2::jit::x86_64::translate;

    constexpr std::size_t kPage = 4096;
    constexpr std::uint64_t kVa = 0x12345000;
    constexpr std::uint64_t kPpn = 0x5000;
    constexpr std::uint64_t kVersion = 7;
    constexpr std::uint8_t kRwx = static_cast<std::uint8_t>(
        va_table::read | va_table::write | va_table::execute);
    // Small physical page numbers so the page_code_flags byte array stays small.
    constexpr std::uint64_t kDataPpn = 3;
    constexpr std::uint64_t kLoadVa = kVa + 0x1000;
    constexpr std::uint64_t kLoadPpn = 9;

    struct aligned_page {
        std::byte* p = nullptr;
        aligned_page()
            : p(static_cast<std::byte*>(::operator new(kPage, std::align_val_t{kPage}))) {
            std::memset(p, 0, kPage);
        }
        ~aligned_page() { ::operator delete(p, std::align_val_t{kPage}); }
        aligned_page(const aligned_page&)            = delete;
        aligned_page& operator=(const aligned_page&) = delete;
        std::byte* data() const noexcept { return p; }
        std::byte& operator[](std::size_t i) noexcept { return p[i]; }
        const std::byte& operator[](std::size_t i) const noexcept { return p[i]; }
    };

    // Guest page mapping used by most tests: VA 0x12345000 -> physical page
    // 0x500000 (ppn 0x5000), deliberately unrelated to the host pointer.
    struct env {
        aligned_page page;
        va_table vt{64};
        std::uint64_t x[32]{};
        std::array<std::uint8_t, kPpn + 1> page_flags{};
        jit_run_context ctx{};
        env() {
            page_flags.fill(1);
            ctx.x = x;
            insert(kVa, kPpn << 12, kVersion, kRwx, page.data());
            ctx.tlb_entries = vt.data();
            ctx.tlb_count = vt.size();
            ctx.tlb_mask = vt.mask();
            ctx.tlb_version = kVersion;
            ctx.va_page_base = kVa;
            ctx.page_code_flags = page_flags.data();
            ctx.page_code_flag_count = page_flags.size();
        }
        void insert(std::uint64_t va, std::uint64_t pa, std::uint64_t epoch,
                    std::uint8_t permissions, std::byte* host) {
            vt.insert(va, pa, ctx.context_id, epoch, permissions, host, false, 0, 12);
        }
        std::size_t slot_index() const noexcept {
            return static_cast<std::size_t>(((kVa >> 12) + ctx.context_id) & vt.mask());
        }
        va_table::entry& slot() noexcept { return vt.data()[slot_index()]; }
    };

    // Remap the test VA to a small physical page number (kDataPpn) so that the
    // page_code_flags array only needs a handful of bytes.
    void map_small_data_page(env& e) {
        e.insert(kVa, kDataPpn << 12, kVersion, kRwx, e.page.data());
    }

    decoded_instruction load_inst(std::uint8_t funct3, unsigned rd, std::int64_t imm,
                                  unsigned rs1 = 1) {
        decoded_instruction in{};
        in.op = guest_op::load;
        in.funct3 = funct3;
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.imm = imm;
        in.length = 4;
        return in;
    }

    decoded_instruction store_inst(std::uint8_t funct3, unsigned rs2, std::int64_t imm,
                                   unsigned rs1 = 1) {
        decoded_instruction in{};
        in.op = guest_op::store;
        in.funct3 = funct3;
        in.rs2 = static_cast<std::uint8_t>(rs2);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.imm = imm;
        in.length = 4;
        return in;
    }

    decoded_instruction addi_inst(unsigned rd, unsigned rs1, std::int64_t imm) {
        decoded_instruction in{};
        in.op = guest_op::addi;
        in.rd = static_cast<std::uint8_t>(rd);
        in.rs1 = static_cast<std::uint8_t>(rs1);
        in.imm = imm;
        in.length = 4;
        return in;
    }

    void fill_pattern(aligned_page& pg) {
        for (std::size_t i = 0; i < kPage; ++i)
            pg[i] = static_cast<std::byte>((i * 37 + 11) & 0xff);
    }
    void fill_byte(aligned_page& pg, unsigned v) {
        for (std::size_t i = 0; i < kPage; ++i)
            pg[i] = static_cast<std::byte>(v);
    }

    std::uint64_t expected_load(const aligned_page& pg, std::size_t offset, unsigned width,
                                bool sign_extend) {
        std::uint64_t v = 0;
        for (unsigned i = 0; i < width; ++i)
            v |= std::uint64_t(std::to_integer<unsigned>(pg[offset + i])) << (8 * i);
        if (sign_extend && width < 8) {
            const unsigned shift = 64 - 8 * width;
            v = static_cast<std::uint64_t>(static_cast<std::int64_t>(v << shift) >> shift);
        }
        return v;
    }

    void begin_block(emitter& e) {
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
    }
    void end_block(emitter& e, std::uint64_t next_guest_offset) {
        e.exit_stub(offsetof(jit_run_context, va_page_base),
                    offsetof(jit_run_context, guest_pc),
                    offsetof(jit_run_context, retired), next_guest_offset);
    }

    bool run_block(emitter& e, jit_run_context& ctx) {
        jit_code_allocator allocator;
        const auto slot = allocator.allocate(e.size());
        if (!slot.valid())
            return false;
        std::memcpy(slot.rw, e.bytes().data(), e.size());
        allocator.flush(slot, e.size());
        using entry_fn = void (*)(jit_run_context*);
        reinterpret_cast<entry_fn>(slot.rx)(&ctx);
        return true;
    }

    // Block shape: addi x5,x0,1 @0 ; <inst> @inst_off ; addi x6,x0,1 @inst_off+4.
    // The first addi is the "prior retired instruction"; the last one must not
    // run when <inst> exits JIT, and x6 checks that.
    void run_scenario(env& e, const decoded_instruction& inst, std::uint64_t inst_off) {
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, addi_inst(5, 0, 1)), "scenario prior addi emits");
        code.set_guest_offset(inst_off);
        check(translate::emit(code, inst), "scenario instruction emits");
        code.set_guest_offset(inst_off + 4);
        check(translate::emit(code, addi_inst(6, 0, 1)), "scenario trailing addi emits");
        end_block(code, inst_off + 8);
        check(run_block(code, e.ctx), "scenario block allocates and executes");
    }

    void check_load_bailed(const env& e, std::uint64_t expected_reason) {
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before failing load");
        check_eq(e.x[6], std::uint64_t{0}, "instruction after failing load did not execute");
        check_eq(e.x[3], std::uint64_t{0}, "failing load did not write rd");
        check_eq(e.ctx.retired, std::uint64_t{1}, "failing load is not counted in retired");
        check_eq(e.ctx.guest_pc, kVa + 4, "guest_pc is the failing load's own VA");
        check_eq(e.ctx.exit_reason, expected_reason, "load bail exit reason");
    }

    void check_store_bailed(const env& e, std::uint64_t expected_reason,
                            const std::array<std::byte, kPage>& before) {
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before failing store");
        check_eq(e.x[6], std::uint64_t{0}, "instruction after failing store did not execute");
        check_eq(e.ctx.retired, std::uint64_t{1}, "failing store is not counted in retired");
        check_eq(e.ctx.guest_pc, kVa + 4, "guest_pc is the failing store's own VA");
        check_eq(e.ctx.exit_reason, expected_reason, "store bail exit reason");
        check_eq(e.ctx.store_len, std::uint64_t{0}, "failed store records no store length");
        check_eq(e.ctx.store_pa, std::uint64_t{0}, "failed store records no store PA");
        check(std::memcmp(e.page.data(), before.data(), kPage) == 0,
              "failed store leaves guest memory untouched");
    }

    std::array<std::byte, kPage> snapshot(const aligned_page& pg) {
        std::array<std::byte, kPage> copy{};
        std::memcpy(copy.data(), pg.data(), kPage);
        return copy;
    }
} // namespace

CVMT_CASE(jit_x64_load_widths_and_extension) {
    struct load_case {
        std::uint8_t funct3;
        unsigned width;
        bool sign_extend;
    };
    const load_case cases[] = {
        {0, 1, true},  // LB
        {1, 2, true},  // LH
        {2, 4, true},  // LW
        {3, 8, false}, // LD
        {4, 1, false}, // LBU
        {5, 2, false}, // LHU
        {6, 4, false}, // LWU
    };
    for (const auto& c : cases) {
        env e;
        fill_pattern(e.page);
        const std::size_t offset = 0x48;
        e.x[1] = kVa + offset;
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, load_inst(c.funct3, 3, 0)), "load routes through translate::emit");
        code.set_guest_offset(4);
        check(translate::emit(code, addi_inst(4, 0, 5)), "following addi emits");
        end_block(code, 8);
        check(run_block(code, e.ctx), "block allocates and executes");
        check_eq(e.x[3], expected_load(e.page, offset, c.width, c.sign_extend),
                 "load value and sign/zero extension");
        check_eq(e.x[4], std::uint64_t{5}, "instruction after load executes in-block");
        check_eq(e.ctx.retired, std::uint64_t{2}, "load and following addi retire");
        check_eq(e.ctx.guest_pc, kVa + 8, "normal block exit guest pc");
        check_eq(e.ctx.exit_reason, std::uint64_t{0}, "normal exit keeps exit_block_end");
    }
}

CVMT_CASE(jit_x64_load_zero_destination_suppressed) {
    env e;
    e.page[0x20] = static_cast<std::byte>(0xab);
    e.x[1] = kVa + 0x20;
    e.x[3] = 0x12345678;
    emitter code;
    begin_block(code);
    code.set_guest_offset(0);
    check(translate::emit(code, load_inst(4, 0, 0)), "LBU to x0 emits");
    end_block(code, 4);
    check(run_block(code, e.ctx), "block allocates and executes");
    check_eq(e.x[0], std::uint64_t{0}, "x0 remains zero");
    check_eq(e.x[3], std::uint64_t{0x12345678}, "unrelated guest register untouched");
    check_eq(e.ctx.retired, std::uint64_t{1}, "load to x0 still retires");
    check_eq(e.ctx.guest_pc, kVa + 4, "guest pc after load to x0");
}

CVMT_CASE(jit_x64_load_store_classification) {
    emitter e;
    const auto before = e.size();
    check(!load_store(e, addi_inst(1, 0, 1)), "non-memory instruction rejected");
    check(!load_store(e, load_inst(7, 3, 0)), "load funct3 7 rejected");
    check(!load_store(e, store_inst(4, 2, 0)), "store funct3 4 rejected");
    check_eq(e.size(), before, "rejected instructions emit no bytes");
    check(translate::emit(e, load_inst(3, 3, 0)), "translate::emit routes load");
    check(translate::emit(e, store_inst(3, 2, 0)), "translate::emit routes store");
}

CVMT_CASE(jit_x64_load_tlb_miss_exits_at_instruction) {
    { // version mismatch
        env e;
        e.slot().version = kVersion + 1;
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_load_bailed(e, exit_tlb_miss);
    }
    { // invalid entry
        env e;
        e.slot().valid = false;
        e.slot().load_ok = false;
        e.slot().store_ok = false;
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_load_bailed(e, exit_tlb_miss);
    }
    { // read permission denied (write|execute only)
        env e;
        e.insert(kVa, kPpn << 12, kVersion,
                    static_cast<std::uint8_t>(va_table::write | va_table::execute), e.page.data());
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_load_bailed(e, exit_tlb_miss);
    }
    { // read-only entry is accepted by load permission byte
        env e;
        e.insert(kVa, kPpn << 12, kVersion, va_table::read, e.page.data());
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_eq(e.x[3], expected_load(e.page, 0x40, 8, false),
                 "read-only TLB entry permits load fast path");
        check_eq(e.ctx.retired, std::uint64_t{3}, "read-only TLB load retires with setup instructions");
    }
    { // index collision with a different VPN in the same slot
        env e;
        e.insert(kVa + (std::uint64_t{64} << 12), kPpn << 12, kVersion, kRwx, e.page.data());
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_load_bailed(e, exit_tlb_miss);
    }
    { // empty TLB (tlb_count == 0): must miss instead of indexing out of bounds
        env e;
        e.ctx.tlb_count = 0;
        e.ctx.tlb_mask = 0;
        va_table::entry dummy{};
        e.ctx.tlb_entries = &dummy;
        e.x[1] = kVa + 0x40;
        run_scenario(e, load_inst(3, 3, 0), 4);
        check_load_bailed(e, exit_tlb_miss);
    }
}

CVMT_CASE(jit_x64_load_access_boundary_exits_at_instruction) {
    struct boundary_case {
        std::uint8_t funct3;
        std::uint64_t ea;
        const char* what;
    };
    const boundary_case cases[] = {
        {1, kVa + 3, "unaligned LH"},
        {2, kVa + 2, "unaligned LW"},
        {3, kVa + 4, "unaligned LD"},
        {3, kVa + 4092, "LD crosses page"},
        {2, kVa + 4094, "LW crosses page"},
    };
    for (const auto& c : cases) {
        env e;
        fill_pattern(e.page);
        e.x[1] = c.ea;
        run_scenario(e, load_inst(c.funct3, 3, 0), 4);
        check_load_bailed(e, exit_access_boundary);
        (void)c.what;
    }
}

CVMT_CASE(jit_x64_load_aligned_page_end_succeeds) {
    { // LD at 4088 touches exactly through byte 4095.
        env e;
        fill_pattern(e.page);
        e.x[1] = kVa + 4088;
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, load_inst(3, 3, 0)), "LD at page end emits");
        end_block(code, 4);
        check(run_block(code, e.ctx), "LD at page end runs");
        check_eq(e.x[3], expected_load(e.page, 4088, 8, false), "LD at 4088 value");
        check_eq(e.ctx.retired, std::uint64_t{1}, "LD at 4088 retires");
        check_eq(e.ctx.guest_pc, kVa + 4, "LD at 4088 exits normally");
    }
    { // LW at 4092.
        env e;
        fill_pattern(e.page);
        e.x[1] = kVa + 4092;
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, load_inst(2, 3, 0)), "LW at page end emits");
        end_block(code, 4);
        check(run_block(code, e.ctx), "LW at page end runs");
        check_eq(e.x[3], expected_load(e.page, 4092, 4, true), "LW at 4092 value");
        check_eq(e.ctx.retired, std::uint64_t{1}, "LW at 4092 retires");
        check_eq(e.ctx.exit_reason, std::uint64_t{0}, "LW at 4092 exits normally");
    }
    { // LH at 4094.
        env e;
        e.page[4094] = static_cast<std::byte>(0xcd);
        e.page[4095] = static_cast<std::byte>(0xab);
        e.x[1] = kVa + 4094;
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, load_inst(1, 3, 0)), "LH at page end emits");
        end_block(code, 4);
        check(run_block(code, e.ctx), "LH at page end runs");
        check_eq(e.x[3], std::uint64_t{0xffffffffffffabcdULL}, "LH sign extends across page end");
        check_eq(e.ctx.retired, std::uint64_t{1}, "LH at 4094 retires");
    }
}

CVMT_CASE(jit_x64_store_writes_pa_len_and_exits) {
    const std::uint64_t data = 0x1122334455667788ULL;
    for (std::uint8_t f3 = 0; f3 < 4; ++f3) {
        const unsigned width = 1u << f3;
        env e;
        fill_byte(e.page, 0xaa);
        e.x[1] = kVa + 0x120;
        e.x[2] = data;
        run_scenario(e, store_inst(f3, 2, 0), 4);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before store");
        check_eq(e.x[6], std::uint64_t{0}, "store exits before the following instruction");
        check_eq(e.ctx.retired, std::uint64_t{2}, "prior addi and store retire exactly once");
        check_eq(e.ctx.guest_pc, kVa + 8, "store exit guest pc is the next instruction");
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired}, "store exit reason");
        check_eq(e.ctx.store_pa, (kPpn << 12) | 0x120, "store PA uses e.ppn, not host pointer");
        check_eq(e.ctx.store_len, std::uint64_t{width}, "store length");
        for (std::size_t i = 0; i < kPage; ++i) {
            const auto expected =
                (i >= 0x120 && i < 0x120 + width)
                    ? static_cast<std::byte>((data >> (8 * (i - 0x120))) & 0xff)
                    : static_cast<std::byte>(0xaa);
            check(e.page[i] == expected, "store writes exactly width bytes at the EA");
        }
    }
}

CVMT_CASE(jit_x64_store_cached_x15_widths) {
    constexpr std::uint64_t data = 0x1122334455667788ULL;
    for (std::uint8_t f3 = 0; f3 < 4; ++f3) {
        const unsigned width = 1u << f3;
        env e;
        fill_byte(e.page, 0xaa);
        e.x[1] = kVa + 0x180;
        e.x[15] = data;
        run_scenario(e, store_inst(f3, 15, 0), 4);
        for (unsigned i = 0; i < width; ++i)
            check(e.page[0x180 + i] == static_cast<std::byte>((data >> (8 * i)) & 0xff),
                  "cached x15 stores each supported width correctly");
        check(e.page[0x180 + width] == static_cast<std::byte>(0xaa),
              "cached x15 store does not overwrite following byte");
    }
}

CVMT_CASE(jit_x64_store_zero_source_writes_zero) {
    env e;
    fill_byte(e.page, 0xaa);
    e.x[1] = kVa + 0x40;
    run_scenario(e, store_inst(0, 0, 0), 4);
    check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired}, "SB x0 exits as retired store");
    check_eq(e.ctx.store_pa, (kPpn << 12) | 0x40, "SB x0 PA");
    check_eq(e.ctx.store_len, std::uint64_t{1}, "SB x0 length");
    check_eq(e.ctx.retired, std::uint64_t{2}, "SB x0 retires");
    check(e.page[0x40] == std::byte{0}, "SB x0 writes zero");
    check(e.page[0x41] == static_cast<std::byte>(0xaa), "SB x0 writes only one byte");
}

CVMT_CASE(jit_x64_store_tlb_miss_is_atomic) {
    const std::uint64_t data = 0x1122334455667788ULL;
    auto prepare = [&](env& e) {
        fill_byte(e.page, 0xaa);
        e.x[1] = kVa + 0x120;
        e.x[2] = data;
    };
    { // version mismatch
        env e;
        prepare(e);
        const auto before = snapshot(e.page);
        e.slot().version = kVersion + 1;
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_store_bailed(e, exit_tlb_miss, before);
    }
    { // write permission denied (read|execute only)
        env e;
        prepare(e);
        const auto before = snapshot(e.page);
        e.insert(kVa, kPpn << 12, kVersion,
                    static_cast<std::uint8_t>(va_table::read | va_table::execute), e.page.data());
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_store_bailed(e, exit_tlb_miss, before);
    }
    { // invalid entry
        env e;
        prepare(e);
        const auto before = snapshot(e.page);
        e.slot().valid = false;
        e.slot().load_ok = false;
        e.slot().store_ok = false;
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_store_bailed(e, exit_tlb_miss, before);
    }
    { // empty TLB (tlb_count == 0)
        env e;
        prepare(e);
        const auto before = snapshot(e.page);
        e.ctx.tlb_count = 0;
        e.ctx.tlb_mask = 0;
        va_table::entry dummy{};
        e.ctx.tlb_entries = &dummy;
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_store_bailed(e, exit_tlb_miss, before);
    }
}

CVMT_CASE(jit_x64_store_access_boundary_is_atomic) {
    const std::uint64_t data = 0x1122334455667788ULL;
    struct boundary_case {
        std::uint8_t funct3;
        std::uint64_t ea;
    };
    const boundary_case cases[] = {
        {1, kVa + 4095}, // SH at odd address
        {2, kVa + 2},    // unaligned SW
        {3, kVa + 4},    // unaligned SD
        {3, kVa + 4092}, // SD crosses page
        {2, kVa + 4094}, // SW crosses page
    };
    for (const auto& c : cases) {
        env e;
        fill_byte(e.page, 0xaa);
        const auto before = snapshot(e.page);
        e.x[1] = c.ea;
        e.x[2] = data;
        run_scenario(e, store_inst(c.funct3, 2, 0), 4);
        check_store_bailed(e, exit_access_boundary, before);
    }
}

CVMT_CASE(jit_x64_store_aligned_page_end_succeeds) {
    struct edge_case {
        std::uint8_t funct3;
        std::size_t offset;
    };
    const edge_case cases[] = {
        {3, 4088}, // SD
        {2, 4092}, // SW
        {1, 4094}, // SH
        {0, 4095}, // SB
    };
    const std::uint64_t data = 0x1122334455667788ULL;
    for (const auto& c : cases) {
        const unsigned width = 1u << c.funct3;
        env e;
        fill_byte(e.page, 0xaa);
        e.x[1] = kVa + c.offset;
        e.x[2] = data;
        run_scenario(e, store_inst(c.funct3, 2, 0), 4);
        check_eq(e.x[6], std::uint64_t{0}, "store at page end still exits the block");
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired},
                 "store at page end exit reason");
        check_eq(e.ctx.guest_pc, kVa + 8, "store at page end guest pc");
        check_eq(e.ctx.store_pa, (kPpn << 12) | c.offset, "store at page end PA");
        check_eq(e.ctx.store_len, std::uint64_t{width}, "store at page end length");
        check_eq(e.ctx.retired, std::uint64_t{2}, "store at page end retires");
        for (unsigned i = 0; i < width; ++i) {
            check(e.page[c.offset + i] ==
                      static_cast<std::byte>((data >> (8 * i)) & 0xff),
                  "store at page end writes exact bytes");
        }
    }
}

CVMT_CASE(jit_x64_store_continues_on_data_page) {
    const std::uint64_t data = 0x1122334455667788ULL;
    for (std::uint8_t f3 = 0; f3 < 4; ++f3) {
        const unsigned width = 1u << f3;
        env e;
        fill_byte(e.page, 0xaa);
        map_small_data_page(e);
        e.x[1] = kVa + 0x120;
        e.x[2] = data;
        std::array<std::uint8_t, 16> flags{};
        flags.fill(1); // only the store's own page is data-only
        flags[kDataPpn] = 0;
        e.ctx.page_code_flags = flags.data();
        e.ctx.page_code_flag_count = flags.size();
        run_scenario(e, store_inst(f3, 2, 0), 4);

        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before data-page store");
        check_eq(e.x[6], std::uint64_t{1},
                 "instruction after data-page store executes in-block");
        check_eq(e.ctx.retired, std::uint64_t{3},
                 "data-page store and following addi retire exactly once");
        check_eq(e.ctx.guest_pc, kVa + 12, "data-page store continues to the block tail");
        check_eq(e.ctx.exit_reason, std::uint64_t{0},
                 "data-page store leaves exit_reason at exit_block_end");
        check_eq(e.ctx.store_len, std::uint64_t{0}, "data-page store clears store_len");
        check_eq(e.ctx.store_pa, std::uint64_t{0}, "data-page store records no store PA");
        for (std::size_t i = 0; i < kPage; ++i) {
            const auto expected =
                (i >= 0x120 && i < 0x120 + width)
                    ? static_cast<std::byte>((data >> (8 * (i - 0x120))) & 0xff)
                    : static_cast<std::byte>(0xaa);
            check(e.page[i] == expected, "data-page store writes exactly width bytes");
        }
    }
}

CVMT_CASE(jit_x64_store_exits_when_page_has_code) {
    const std::uint64_t data = 0x1122334455667788ULL;
    env e;
    fill_byte(e.page, 0xaa);
    map_small_data_page(e);
    e.x[1] = kVa + 0x120;
    e.x[2] = data;
    std::array<std::uint8_t, 16> flags{};
    flags[kDataPpn] = 1; // the stored page carries translated code
    e.ctx.page_code_flags = flags.data();
    e.ctx.page_code_flag_count = flags.size();
    run_scenario(e, store_inst(3, 2, 0), 4);

    check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before store");
    check_eq(e.x[6], std::uint64_t{0}, "store exits before the following instruction");
    check_eq(e.ctx.retired, std::uint64_t{2}, "store on code page retires exactly once");
    check_eq(e.ctx.guest_pc, kVa + 8, "store exit guest pc is the next instruction");
    check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired}, "store exit reason");
    check_eq(e.ctx.store_pa, (kDataPpn << 12) | 0x120, "store PA uses e.ppn");
    check_eq(e.ctx.store_len, std::uint64_t{8}, "store length");
    for (unsigned i = 0; i < 8; ++i) {
        check(e.page[0x120 + i] ==
                  static_cast<std::byte>((data >> (8 * i)) & 0xff),
              "store writes the data page before exiting");
    }
    check(e.page[0x11f] == static_cast<std::byte>(0xaa),
          "store does not touch the byte before the EA");
}

CVMT_CASE(jit_x64_store_flag_lookup_uses_valid_contract) {
    const std::uint64_t data = 0x1122334455667788ULL;
    auto prepare = [&](env& e) {
        fill_byte(e.page, 0xaa);
        map_small_data_page(e);
        e.x[1] = kVa + 0x120;
        e.x[2] = data;
    };
    // Valid run contexts always provide a non-null flags array covering guest
    // RAM. The x86 store path intentionally ignores page_code_flag_count.
    { // A zero byte continues, while an all-ones byte takes the conservative exit.
        env e;
        std::array<std::uint8_t, 16> flags{};
        prepare(e);
        e.ctx.page_code_flags = flags.data();
        e.ctx.page_code_flag_count = 0; // companion count is not consulted by x86 fast path
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_eq(e.x[6], std::uint64_t{1}, "data-page store continues through following instruction");
        check_eq(e.ctx.retired, std::uint64_t{3}, "continued store retires exactly once");
        check_eq(e.ctx.store_len, std::uint64_t{0}, "continued store leaves store_len clear");
        check(e.page[0x120] == std::byte{0x88}, "continued store writes host memory");
    }
    {
        env e;
        std::array<std::uint8_t, 16> flags{};
        prepare(e);
        flags[kDataPpn] = 1;
        e.ctx.page_code_flags = flags.data();
        e.ctx.page_code_flag_count = flags.size();
        run_scenario(e, store_inst(3, 2, 0), 4);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before conservative store exit");
        check_eq(e.x[6], std::uint64_t{0}, "code-page store exits before following instruction");
        check_eq(e.ctx.retired, std::uint64_t{2}, "conservative store retires exactly once");
        check_eq(e.ctx.guest_pc, kVa + 8, "conservative store guest pc is next instruction");
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired}, "conservative store exit reason");
        check_eq(e.ctx.store_pa, (kDataPpn << 12) | 0x120, "conservative store PA");
        check_eq(e.ctx.store_len, std::uint64_t{8}, "conservative store length");
        check(e.page[0x120] == std::byte{0x88}, "conservative store still writes host memory");
    }
}

CVMT_CASE(jit_x64_store_continue_then_load_and_alu) {
    const std::uint64_t data = 0x0123456789abcdefULL;
    env e;
    fill_byte(e.page, 0xaa);
    map_small_data_page(e);
    aligned_page load_page;
    fill_pattern(load_page);
    e.insert(kLoadVa, kLoadPpn << 12, kVersion, kRwx, load_page.data());
    e.x[1] = kVa + 0x80;
    e.x[2] = data;
    e.x[4] = kLoadVa + 0x40;
    std::array<std::uint8_t, 16> flags{};
    e.ctx.page_code_flags = flags.data();
    e.ctx.page_code_flag_count = flags.size();

    emitter code;
    begin_block(code);
    code.set_guest_offset(0);
    check(translate::emit(code, addi_inst(5, 0, 1)), "prior addi emits");
    code.set_guest_offset(4);
    check(translate::emit(code, store_inst(3, 2, 0)), "data-page SD emits");
    code.set_guest_offset(8);
    check(translate::emit(code, load_inst(3, 3, 0, 4)), "LD after data-page store emits");
    code.set_guest_offset(12);
    check(translate::emit(code, addi_inst(6, 0, 7)), "trailing addi emits");
    end_block(code, 16);
    check(run_block(code, e.ctx), "block allocates and executes");

    check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before the store");
    check_eq(e.x[6], std::uint64_t{7}, "ALU after store+load executes in the same entry");
    check_eq(e.x[3], expected_load(load_page, 0x40, 8, false),
             "load after the store reads the other page");
    check_eq(e.ctx.retired, std::uint64_t{4},
             "store, load and both ALU instructions retire in one entry");
    check_eq(e.ctx.guest_pc, kVa + 16, "block tail guest pc");
    check_eq(e.ctx.exit_reason, std::uint64_t{0}, "normal block exit after store+load");
    check_eq(e.ctx.store_len, std::uint64_t{0}, "continued store leaves store_len clear");
    for (unsigned i = 0; i < 8; ++i) {
        check(e.page[0x80 + i] ==
                  static_cast<std::byte>((data >> (8 * i)) & 0xff),
              "data-page store wrote the expected bytes");
    }
}

CVMT_CASE(jit_x64_decoded_load_store_fields) {
    // LD x3, 16(x1): imm[11:0]=16, rs1=1, funct3=3, rd=3, opcode=0x03.
    const auto ld = decode(0x0100B183u);
    check(ld.op == guest_op::load, "frontend decodes LD");
    check_eq(unsigned(ld.funct3), 3u, "LD funct3");
    check_eq(unsigned(ld.rd), 3u, "LD rd");
    check_eq(unsigned(ld.rs1), 1u, "LD rs1");
    check_eq(ld.imm, std::int64_t{16}, "LD sign-extended I-immediate");
    {
        env e;
        fill_pattern(e.page);
        e.x[1] = kVa + 0x100;
        run_scenario(e, ld, 4);
        check_eq(e.x[3], expected_load(e.page, 0x110, 8, false), "decoded LD value");
        check_eq(e.x[6], std::uint64_t{1}, "decoded LD continues in-block");
        check_eq(e.ctx.retired, std::uint64_t{3}, "decoded LD retires with neighbours");
        check_eq(e.ctx.guest_pc, kVa + 12, "decoded LD normal block exit");
    }

    // SD x2, -8(x1): imm[11:5]=0x7f, rs2=2, rs1=1, funct3=3, imm[4:0]=0x18, opcode=0x23.
    const auto sd = decode(0xFE20BC23u);
    check(sd.op == guest_op::store, "frontend decodes SD");
    check_eq(unsigned(sd.funct3), 3u, "SD funct3");
    check_eq(unsigned(sd.rs2), 2u, "SD rs2");
    check_eq(unsigned(sd.rs1), 1u, "SD rs1");
    check_eq(sd.imm, std::int64_t{-8}, "SD S-immediate is sign-extended into imm");
    {
        env e;
        fill_byte(e.page, 0xaa);
        e.x[1] = kVa + 0x200;
        e.x[2] = 0x0102030405060708ULL;
        run_scenario(e, sd, 4);
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired},
                 "decoded SD exits as retired store");
        check_eq(e.ctx.guest_pc, kVa + 8, "decoded SD guest pc");
        check_eq(e.ctx.store_pa, (kPpn << 12) | 0x1f8, "decoded SD PA uses negative imm");
        check_eq(e.ctx.store_len, std::uint64_t{8}, "decoded SD length");
        for (unsigned i = 0; i < 8; ++i) {
            check(e.page[0x1f8 + i] ==
                      static_cast<std::byte>((0x0102030405060708ULL >> (8 * i)) & 0xff),
                  "decoded SD writes at x[rs1]+imm");
        }
        check(e.page[0x1f7] == static_cast<std::byte>(0xaa),
              "decoded SD does not touch the byte before");
    }
}

CVMT_CASE(jit_x64_load_store_immediate_boundaries) {
    {
        env e;
        fill_pattern(e.page);
        e.x[1] = kVa + 0x800;
        run_scenario(e, load_inst(0, 3, -2048), 4);
        check_eq(e.x[3], expected_load(e.page, 0, 1, true),
                 "minimum signed load immediate is sign-extended into EA");
    }
    {
        env e;
        fill_pattern(e.page);
        e.x[1] = kVa + 0x800;
        run_scenario(e, load_inst(0, 3, 2047), 4);
        check_eq(e.x[3], expected_load(e.page, 0xfff, 1, true),
                 "maximum positive load immediate is added to EA");
    }
}

CVMT_CASE(jit_x64_prologue_dispatch_jumps_to_entry_host) {
    env e;
    emitter code;
    code.prologue_dispatch(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb),
                           offsetof(jit_run_context, entry_host));
    code.set_guest_offset(0);
    check(translate::emit(code, addi_inst(7, 0, 1)), "skipped instruction emits");
    code.set_va_context(offsetof(jit_run_context, va_page_base));
    code.set_guest_offset(4);
    const std::size_t body_offset = code.size();
    check(translate::emit(code, addi_inst(8, 0, 1)), "dispatch target instruction emits");
    end_block(code, 8);

    jit_code_allocator allocator;
    const auto slot = allocator.allocate(code.size());
    check(slot.valid(), "dispatch block allocation");
    std::memcpy(slot.rw, code.bytes().data(), code.size());
    allocator.flush(slot, code.size());
    e.ctx.entry_host = reinterpret_cast<std::uint64_t>(slot.rx) + body_offset;
    using entry_fn = void (*)(jit_run_context*);
    reinterpret_cast<entry_fn>(slot.rx)(&e.ctx);
    check_eq(e.x[7], std::uint64_t{0}, "dispatch jumps over the skipped instruction");
    check_eq(e.x[8], std::uint64_t{1}, "dispatch reaches the target body");
    check_eq(e.ctx.retired, std::uint64_t{1}, "dispatch counts only the executed body");
    check_eq(e.ctx.guest_pc, kVa + 8, "dispatch block exits with the block tail pc");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
