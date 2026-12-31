// RV64C integer loads/stores through the existing x86-64 inline TLB fast path:
//   * direct emitter tests for length-2 instructions (loads, conservative and
//     continuing stores, unaligned/page-cross boundary exits, length guard);
//   * end-to-end jit_vm<rv64i, c> tests on mixed compressed/32-bit programs,
//     including SP-relative forms and unaligned compressed accesses handled by
//     the interpreter fallback (normal load/store have no alignment requirement).

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/arch/x86-64/translate.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "cvm2/jit/frontend/riscv/instruction.hpp"
#include "cvm2/jit/jit_vm.hpp"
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

    using jvm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, cvm2::isa::rv64i, cvm2::isa::c>;
    using ref_vm = cvm2::vm<cvm2::isa::rv64i, cvm2::isa::c>;

    // ------------------------------------------------------------ encoders
    constexpr std::uint16_t c_q0(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 0u);
    }
    constexpr std::uint16_t c_q2(unsigned funct3) {
        return static_cast<std::uint16_t>((funct3 << 13) | 2u);
    }
    // Q0 C.LW / C.SW with compact rd'/rs2' and rs1'.
    constexpr std::uint16_t c_lw_sw(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(c_q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0x04u) << 4) | ((off & 0x40u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    // Q0 C.LD / C.SD.
    constexpr std::uint16_t c_ld_sd(unsigned funct3, unsigned reg_prime,
                                    unsigned base_prime, unsigned off) {
        return static_cast<std::uint16_t>(c_q0(funct3) | ((off & 0x38u) << 7) |
                                          ((off & 0xC0u) >> 1) |
                                          (((base_prime - 8u) & 7u) << 7) |
                                          (((reg_prime - 8u) & 7u) << 2));
    }
    constexpr std::uint16_t c_lw(unsigned rd_prime, unsigned base_prime, unsigned off) {
        return c_lw_sw(2, rd_prime, base_prime, off);
    }
    constexpr std::uint16_t c_sw(unsigned base_prime, unsigned rs2_prime, unsigned off) {
        return c_lw_sw(6, rs2_prime, base_prime, off);
    }
    constexpr std::uint16_t c_ld(unsigned rd_prime, unsigned base_prime, unsigned off) {
        return c_ld_sd(3, rd_prime, base_prime, off);
    }
    constexpr std::uint16_t c_sd(unsigned base_prime, unsigned rs2_prime, unsigned off) {
        return c_ld_sd(7, rs2_prime, base_prime, off);
    }
    // Q2 stack forms: imm is the final scaled byte offset.
    constexpr std::uint16_t stack_load(unsigned funct3, unsigned rd, unsigned imm,
                                       bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x18u) << 2) | ((imm & 0x20u) << 7) | ((imm & 0x1C0u) >> 4))
            : (((imm & 0x1Cu) << 2) | ((imm & 0x20u) << 7) | ((imm & 0xC0u) >> 4));
        return static_cast<std::uint16_t>(c_q2(funct3) | off | ((rd & 0x1Fu) << 7));
    }
    constexpr std::uint16_t stack_store(unsigned funct3, unsigned rs2, unsigned imm,
                                        bool doubleword) {
        const unsigned off = doubleword
            ? (((imm & 0x38u) << 7) | ((imm & 0x1C0u) << 1))
            : (((imm & 0x3Cu) << 7) | ((imm & 0xC0u) << 1));
        return static_cast<std::uint16_t>(c_q2(funct3) | off | ((rs2 & 0x1Fu) << 2));
    }
    constexpr std::uint16_t c_lwsp(unsigned rd, unsigned imm) {
        return stack_load(2, rd, imm, false);
    }
    constexpr std::uint16_t c_swsp(unsigned rs2, unsigned imm) {
        return stack_store(6, rs2, imm, false);
    }
    constexpr std::uint16_t c_ldsp(unsigned rd, unsigned imm) {
        return stack_load(3, rd, imm, true);
    }
    constexpr std::uint16_t c_sdsp(unsigned rs2, unsigned imm) {
        return stack_store(7, rs2, imm, true);
    }

    // 32-bit RV64I / C.ADDI encoders used to build mixed programs.
    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) {
        return (imm20 << 12) | (rd << 7) | 0x37;
    }
    constexpr std::uint32_t lw(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfff) << 20) | (rs1 << 15) | (2u << 12) |
               (rd << 7) | 0x03;
    }
    constexpr std::uint32_t c_addi(unsigned rd, int imm) {
        const auto v = static_cast<std::uint32_t>(imm) & 0x3f;
        return (((v >> 5) & 1) << 12) | (rd << 7) | ((v & 0x1f) << 2) | 1u;
    }

    // ------------------------------------------------- direct emitter fixture
    constexpr std::size_t kPage = 4096;
    constexpr std::uint64_t kVa = 0x12345000;
    constexpr std::uint64_t kPpn = 0x5000;
    constexpr std::uint64_t kVersion = 7;
    constexpr std::uint8_t kRwx = static_cast<std::uint8_t>(
        va_table::read | va_table::write | va_table::execute);
    constexpr std::uint64_t kDataPpn = 3;

    struct aligned_page {
        std::byte* p = nullptr;
        aligned_page()
            : p(static_cast<std::byte*>(::operator new(kPage, std::align_val_t{kPage}))) {
            std::memset(p, 0, kPage);
        }
        ~aligned_page() { ::operator delete(p, std::align_val_t{kPage}); }
        aligned_page(const aligned_page&) = delete;
        aligned_page& operator=(const aligned_page&) = delete;
        std::byte* data() const noexcept { return p; }
        std::byte& operator[](std::size_t i) noexcept { return p[i]; }
        const std::byte& operator[](std::size_t i) const noexcept { return p[i]; }
    };

    struct env {
        aligned_page page;
        va_table vt{64};
        std::uint64_t x[32]{};
        std::array<std::uint8_t, kPpn + 1> page_flags{};
        jit_run_context ctx{};
        env() {
            page_flags.fill(1);
            ctx.x = x;
            vt.insert(kVa, kPpn << 12, ctx.context_id, kVersion, kRwx, page.data(),
                      false, 0, 12);
            ctx.tlb_entries = vt.data();
            ctx.tlb_count = vt.size();
            ctx.tlb_mask = vt.mask();
            ctx.tlb_version = kVersion;
            ctx.va_page_base = kVa;
            ctx.page_code_flags = page_flags.data();
            ctx.page_code_flag_count = page_flags.size();
        }
    };

    void map_small_data_page(env& e) {
        e.vt.insert(kVa, kDataPpn << 12, e.ctx.context_id, kVersion, kRwx, e.page.data(),
                    false, 0, 12);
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
    std::array<std::byte, kPage> snapshot(const aligned_page& pg) {
        std::array<std::byte, kPage> copy{};
        std::memcpy(copy.data(), pg.data(), kPage);
        return copy;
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

    // Block shape: addi x5,x0,1 @0 ; <C load/store> @4 (length 2) ;
    // addi x6,x0,1 @6 (length 4). The block tail would be at offset 10.
    void run_length2_scenario(env& e, const decoded_instruction& inst) {
        check(inst.length == 2, "scenario instruction is a 16-bit encoding");
        emitter code;
        begin_block(code);
        code.set_guest_offset(0);
        check(translate::emit(code, addi_inst(5, 0, 1)), "scenario prior addi emits");
        code.set_guest_offset(4);
        check(translate::emit(code, inst), "scenario C memory op emits");
        code.set_guest_offset(6);
        check(translate::emit(code, addi_inst(6, 0, 1)), "scenario trailing addi emits");
        end_block(code, 10);
        check(run_block(code, e.ctx), "scenario block allocates and executes");
    }

    struct mem_case {
        const char* name;
        std::uint16_t raw;
        bool sp;
        bool store;
        unsigned width;
        unsigned offset;
    };
    // Base register is kVa + 0x100, so the effective offset is 0x100 + imm.
    const mem_case mem_cases[] = {
        {"C.LW x10, 0x44(x8)", c_lw(10, 8, 0x44), false, false, 4, 0x144},
        {"C.LD x10, 0xD8(x8)", c_ld(10, 8, 0xD8), false, false, 8, 0x1D8},
        {"C.LWSP x10, 0x44(sp)", c_lwsp(10, 0x44), true, false, 4, 0x144},
        {"C.LDSP x10, 0xD8(sp)", c_ldsp(10, 0xD8), true, false, 8, 0x1D8},
        {"C.SW x9, 0x44(x8)", c_sw(8, 9, 0x44), false, true, 4, 0x144},
        {"C.SD x9, 0xD8(x8)", c_sd(8, 9, 0xD8), false, true, 8, 0x1D8},
        {"C.SWSP x9, 0x44(sp)", c_swsp(9, 0x44), true, true, 4, 0x144},
        {"C.SDSP x9, 0xD8(sp)", c_sdsp(9, 0xD8), true, true, 8, 0x1D8},
    };

    // Wait: the direct emitter tests use one shared kVa page for both data and
    // instruction context; only the mapping entry matters, not where code lives.
    void prepare_base(env& e, const mem_case& c, std::uint64_t base_offset) {
        if (c.sp)
            e.x[2] = kVa + base_offset;
        else
            e.x[8] = kVa + base_offset;
        e.x[9] = 0x1122334455667788ULL;
        e.x[10] = 0xdeadbeefdeadbeefULL;
    }

    // ------------------------------------------------------ end-to-end helpers
    template <class M>
    void put32(M& m, std::uint64_t pc, std::uint32_t word) {
        check(!m.mem().store(pc, word), "store test instruction word");
    }
    template <class M>
    void put16(M& m, std::uint64_t pc, std::uint16_t half) {
        check(!m.mem().store(pc, half), "store test instruction halfword");
    }
    template <class M>
    std::uint32_t read_u32(const M& m, std::uint64_t pa) {
        std::uint32_t v = 0;
        check(!m.mem().read(pa, &v, sizeof(v)), "read physical word");
        return v;
    }
    template <class M>
    std::uint64_t read_u64(const M& m, std::uint64_t pa) {
        std::uint64_t v = 0;
        check(!m.mem().read(pa, &v, sizeof(v)), "read physical doubleword");
        return v;
    }

    struct snapshot_state {
        std::uint64_t pc = 0;
        std::uint64_t x[32]{};
    };
    std::vector<snapshot_state> run_ref(ref_vm& ref, unsigned n) {
        std::vector<snapshot_state> out;
        out.reserve(n);
        for (unsigned i = 0; i < n; ++i) {
            check(!ref.step(), "interpreter step");
            snapshot_state s;
            s.pc = ref.pc();
            for (unsigned k = 0; k < 32; ++k)
                s.x[k] = ref.regs().x.x[k];
            out.push_back(s);
        }
        return out;
    }
    void matches(const snapshot_state& s, const jvm& jit) {
        check(s.pc == jit.pc(), "pc equivalence");
        for (unsigned i = 0; i < 32; ++i)
            check(s.x[i] == jit.regs().x.x[i], "register equivalence");
    }
    template <class M>
    void clear_regs(M& m) {
        for (unsigned i = 0; i < 32; ++i)
            m.regs().x.x[i] = 0;
    }
} // namespace

CVMT_CASE(jit_x64_cload_loads_use_inline_fast_path) {
    for (const auto& c : mem_cases) {
        if (c.store)
            continue;
        env e;
        fill_pattern(e.page);
        prepare_base(e, c, 0x100);
        const auto in = decode(c.raw);
        check(in.length == 2 && in.jit_able && in.op == guest_op::load,
              "C load decodes as JIT-able length-2 load");
        run_length2_scenario(e, in);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before inline C load");
        check_eq(e.x[6], std::uint64_t{1},
                 "instruction after inline C load executes in-block");
        check_eq(e.x[10], expected_load(e.page, c.offset, c.width, true),
                 "inline C load value/extension");
        check_eq(e.ctx.retired, std::uint64_t{3},
                 "prior addi, C load and trailing addi retire once each");
        check_eq(e.ctx.guest_pc, kVa + 10, "normal block exit pc after 2-byte load");
        check_eq(e.ctx.exit_reason, std::uint64_t{0}, "C load leaves exit_block_end");
        (void)c.name;
    }
}

CVMT_CASE(jit_x64_cload_store_exit_uses_length2_delta) {
    for (const auto& c : mem_cases) {
        if (!c.store)
            continue;
        env e;
        fill_byte(e.page, 0xaa);
        prepare_base(e, c, 0x100);
        const auto in = decode(c.raw);
        check(in.length == 2 && in.jit_able && in.op == guest_op::store,
              "C store decodes as JIT-able length-2 store");
        run_length2_scenario(e, in);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before C store");
        check_eq(e.x[6], std::uint64_t{0}, "C store exits before the trailing addi");
        check_eq(e.ctx.retired, std::uint64_t{2}, "prior addi and C store retire once");
        check_eq(e.ctx.guest_pc, kVa + 6,
                 "C store exit pc is its own VA + its 2-byte length");
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_store_retired},
                 "C store conservative exit reason");
        check_eq(e.ctx.store_pa, (kPpn << 12) | c.offset, "C store PA");
        check_eq(e.ctx.store_len, std::uint64_t{c.width}, "C store length");
        for (unsigned i = 0; i < c.width; ++i)
            check(e.page[c.offset + i] ==
                      static_cast<std::byte>((0x1122334455667788ULL >> (8 * i)) & 0xff),
                  "C store wrote the source bytes");
        check(e.page[c.offset - 1] == static_cast<std::byte>(0xaa),
              "C store does not touch the byte before the EA");
        check(e.page[c.offset + c.width] == static_cast<std::byte>(0xaa),
              "C store does not touch the byte after the EA");
        (void)c.name;
    }
}

CVMT_CASE(jit_x64_cload_store_continues_on_data_page) {
    for (const auto& c : mem_cases) {
        if (!c.store)
            continue;
        env e;
        fill_byte(e.page, 0xaa);
        map_small_data_page(e);
        prepare_base(e, c, 0x100);
        std::array<std::uint8_t, 16> flags{};
        e.ctx.page_code_flags = flags.data();
        e.ctx.page_code_flag_count = flags.size();
        const auto in = decode(c.raw);
        run_length2_scenario(e, in);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before C store");
        check_eq(e.x[6], std::uint64_t{1},
                 "instruction after data-page C store executes in-block");
        check_eq(e.ctx.retired, std::uint64_t{3},
                 "data-page C store and trailing addi retire exactly once");
        check_eq(e.ctx.guest_pc, kVa + 10, "C store continued to the block tail");
        check_eq(e.ctx.exit_reason, std::uint64_t{0},
                 "data-page C store leaves exit_block_end");
        check_eq(e.ctx.store_len, std::uint64_t{0}, "continued C store clears store_len");
        check_eq(e.ctx.store_pa, std::uint64_t{0}, "continued C store records no PA");
        for (unsigned i = 0; i < c.width; ++i)
            check(e.page[c.offset + i] ==
                      static_cast<std::byte>((0x1122334455667788ULL >> (8 * i)) & 0xff),
                  "continued C store wrote the source bytes");
        (void)c.name;
    }
}

CVMT_CASE(jit_x64_cload_access_boundary_bails_at_instruction) {
    for (const auto& c : mem_cases) {
        env e;
        fill_pattern(e.page);
        prepare_base(e, c, 0x102); // makes the aligned compressed offset unaligned
        const auto before = snapshot(e.page);
        const auto in = decode(c.raw);
        run_length2_scenario(e, in);
        check_eq(e.x[5], std::uint64_t{1}, "prior addi retired before boundary C op");
        check_eq(e.x[6], std::uint64_t{0}, "trailing addi did not execute after boundary");
        check_eq(e.ctx.retired, std::uint64_t{1},
                 "boundary C op is not counted as retired");
        check_eq(e.ctx.guest_pc, kVa + 4,
                 "boundary C op bail pc is its own VA without adding its length");
        check_eq(e.ctx.exit_reason, std::uint64_t{exit_access_boundary},
                 "boundary C op exit reason");
        check_eq(e.ctx.store_len, std::uint64_t{0}, "boundary C store records no length");
        check_eq(e.ctx.store_pa, std::uint64_t{0}, "boundary C store records no PA");
        check(std::memcmp(e.page.data(), before.data(), kPage) == 0,
              "boundary C access leaves guest memory untouched");
        if (!c.store)
            check_eq(e.x[10], std::uint64_t{0xdeadbeefdeadbeefULL},
                     "boundary C load does not write rd");
        (void)c.name;
    }
}

CVMT_CASE(jit_x64_cload_length_guard) {
    emitter e;
    decoded_instruction in{};
    in.op = guest_op::load;
    in.funct3 = 2;
    in.rd = 10;
    in.rs1 = 8;
    in.imm = 0;
    in.length = 4;
    const auto before = e.size();
    for (std::uint8_t bad : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{3},
                             std::uint8_t{5}, std::uint8_t{8}}) {
        in.length = bad;
        check(!load_store(e, in), "non-2/4-byte load/store length is rejected");
    }
    check_eq(e.size(), before, "rejected lengths emit no bytes");
    in.length = 2;
    check(load_store(e, in), "2-byte load is accepted");
    const auto after2 = e.size();
    in.length = 4;
    check(load_store(e, in), "4-byte load is accepted");
    check(e.size() > after2, "both accepted lengths emit code");
}

// Mixed program: 32-bit LUI setup, a 32-bit LW that warms the data-page TLB,
// then C.SW/C.SWSP/C.SD/C.SDSP and C.LW/C.LWSP/C.LD/C.LDSP, C.ADDI, and a
// 32-bit ADDI. The negative 32-bit value checks C.LW sign extension.
CVMT_CASE(jit_x64_jit_vm_mixed_compressed_load_store) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x2000;
    jvm jit(0x10000);
    ref_vm ref(0x10000);
    auto both32 = [&](std::uint64_t pc, std::uint32_t word) {
        put32(ref, pc, word);
        put32(jit, pc, word);
    };
    auto both16 = [&](std::uint64_t pc, std::uint32_t half) {
        put16(ref, pc, static_cast<std::uint16_t>(half));
        put16(jit, pc, static_cast<std::uint16_t>(half));
    };

    both32(start + 0, lui(8, 2));              // x8 = 0x2000
    both32(start + 4, lui(2, 2));              // sp = 0x2000
    both32(start + 8, lui(9, 0x80000));        // x9 = 0xffffffff80000000
    both32(start + 12, lw(6, 8, 0));           // x6 = mem[0x2000]; warms data TLB
    both16(start + 16, c_sw(8, 9, 0x10));      // mem[0x2010] = 0x80000000
    both16(start + 18, c_swsp(9, 0x20));       // mem[0x2020] = 0x80000000
    both16(start + 20, c_sd(8, 9, 0x18));      // mem[0x2018] = x9
    both16(start + 22, c_sdsp(9, 0x28));       // mem[0x2028] = x9
    both16(start + 24, c_lw(10, 8, 0x10));     // x10 = sext32(mem[0x2010])
    both16(start + 26, c_lwsp(11, 0x20));      // x11 = sext32(mem[0x2020])
    both16(start + 28, c_ld(12, 8, 0x18));     // x12 = mem[0x2018]
    both16(start + 30, c_ldsp(13, 0x28));      // x13 = mem[0x2028]
    both16(start + 32, c_addi(10, 1));         // x10 += 1
    both32(start + 34, addi(14, 10, 1));       // x14 = x10 + 1
    both32(start + 38, 0x00000063);            // self branch (interpreter)
    constexpr unsigned straight = 14;
    constexpr std::uint64_t branch_pc = start + 38;
    // Make the data page resident before the JIT runs: jit_query_page only
    // accepts resident RAM pages, so this is what lets the 32-bit LW resolve and
    // publish the data-TLB entry that the compressed accesses then hit.
    check(!jit.mem().store<std::uint32_t>(data + 0x100, 0), "touch data page");

    auto reset_regs = [&](auto& m) {
        clear_regs(m);
        m.regs().x.x[2] = data;
        m.regs().x.x[8] = data;
        m.regs().x.x[9] = 0xffffffff80000000ULL;
        m.regs().pc = start;
    };

    reset_regs(ref);
    const auto expect = run_ref(ref, straight + 1);
    reset_regs(jit);
    for (unsigned i = 0; i <= straight; ++i) {
        check(!jit.step(), "JIT compressed memory warm-up step");
        matches(expect[i], jit);
    }
    check_eq(jit.blocks_created(), std::uint64_t{1},
             "mixed program builds one block");
    check_eq(jit.instructions_translated(), std::uint64_t{straight + 1},
             "all compressed loads/stores, ALU instructions and terminal branch were translated");
    check_eq(jit.jit_fallbacks(), std::uint64_t{0}, "native terminal branch does not fall back");
    check(jit.pc() == branch_pc, "warm-up reached the branch");
    check_eq(jit.regs().x.x[6], std::uint64_t{0}, "warm-up LW read initial zero");
    check_eq(jit.regs().x.x[10], 0xFFFFFFFF80000001ULL,
             "C.LW sign-extended and C.ADDI incremented");
    check_eq(jit.regs().x.x[11], 0xFFFFFFFF80000000ULL, "C.LWSP sign-extended");
    check_eq(jit.regs().x.x[12], 0xFFFFFFFF80000000ULL, "C.LD loaded the full doubleword");
    check_eq(jit.regs().x.x[13], 0xFFFFFFFF80000000ULL, "C.LDSP loaded the full doubleword");
    check_eq(jit.regs().x.x[14], 0xFFFFFFFF80000002ULL, "32-bit ADDI after C.ADDI");
    check_eq(read_u32(jit, data + 0x10), 0x80000000u, "C.SW stored low word");
    check_eq(read_u32(jit, data + 0x20), 0x80000000u, "C.SWSP stored low word");
    check_eq(read_u64(jit, data + 0x18), 0xFFFFFFFF80000000ULL, "C.SD stored doubleword");
    check_eq(read_u64(jit, data + 0x28), 0xFFFFFFFF80000000ULL, "C.SDSP stored doubleword");

    // Full cached-block run. Reset only registers: both memories are already in
    // the same post-pass state, and no host data write bumps the JIT version.
    const auto fallbacks_before = jit.jit_fallbacks();
    reset_regs(ref);
    const auto again = run_ref(ref, straight);
    reset_regs(jit);
    jit.set_jit_stop_pc(branch_pc);
    check(!jit.jit_step(), "cached mixed compressed/32-bit block runs");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check_eq(jit.last_steps(), std::uint64_t{straight + 1},
             "compressed stores, loads, ALU and native branch retire in one JIT entry");
    check_eq(jit.last_total_steps(), std::uint64_t{straight + 1},
             "full block including native branch used no interpreter fallback");
    check(jit.pc() == branch_pc, "cached block ends at the terminal branch");
    check_eq(jit.jit_fallbacks(), fallbacks_before, "inline C memory ops never fall back");
    check_eq(jit.blocks_created(), std::uint64_t{1}, "cached block was reused");
    matches(again.back(), jit);
    check_eq(read_u64(jit, data + 0x18), read_u64(ref, data + 0x18),
             "C.SD memory matches interpreter");
    check_eq(read_u64(jit, data + 0x28), read_u64(ref, data + 0x28),
             "C.SDSP memory matches interpreter");
    check_eq(read_u32(jit, data + 0x10), read_u32(ref, data + 0x10),
             "C.SW memory matches interpreter");
    check_eq(read_u32(jit, data + 0x20), read_u32(ref, data + 0x20),
             "C.SWSP memory matches interpreter");
}

// Unaligned compressed accesses must bail out at the offending instruction and
// let the interpreter execute them (plain RV64I load/store are byte-wise and
// have no alignment requirement). JIT and reference must end in the same state.
CVMT_CASE(jit_x64_jit_vm_unaligned_compressed_accesses_fall_back) {
    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint64_t data = 0x2000;
    jvm jit(0x10000);
    ref_vm ref(0x10000);
    auto both32 = [&](std::uint64_t pc, std::uint32_t word) {
        put32(ref, pc, word);
        put32(jit, pc, word);
    };
    auto both16 = [&](std::uint64_t pc, std::uint32_t half) {
        put16(ref, pc, static_cast<std::uint16_t>(half));
        put16(jit, pc, static_cast<std::uint16_t>(half));
    };
    auto fill_data = [&](auto& m) {
        for (std::uint64_t off = 0; off < 0x100; off += 8)
            check(!m.mem().template store<std::uint64_t>(
                      data + off, 0xA1B2C3D4E5F60718ULL ^ (off * 0x0101010101010101ULL)),
                  "initialize data pattern");
    };

    both32(start + 0, lui(8, 2));              // x8 = 0x2000
    both32(start + 4, lui(2, 2));              // sp = 0x2000
    both32(start + 8, lui(9, 0x12345));        // x9 = 0x12345000
    both32(start + 12, addi(9, 9, 0x678));     // x9 = 0x12345678
    both32(start + 16, lw(6, 8, 0));           // warm data TLB, aligned
    both16(start + 20, c_addi(8, 2));          // x8 = 0x2002 (now unaligned)
    both16(start + 22, c_lw(10, 8, 4));        // EA 0x2006, unaligned C.LW
    both16(start + 24, c_ld(11, 8, 8));        // EA 0x200A, unaligned C.LD
    both16(start + 26, c_sw(8, 9, 4));         // EA 0x2006, unaligned C.SW
    both16(start + 28, c_sd(8, 9, 8));         // EA 0x200A, unaligned C.SD
    both32(start + 30, addi(12, 10, 1));       // value from the unaligned load
    both32(start + 34, 0x00000063);            // self branch (interpreter)
    constexpr unsigned straight = 11;
    constexpr std::uint64_t branch_pc = start + 34;

    auto reset_regs = [&](auto& m) {
        clear_regs(m);
        m.regs().x.x[2] = data;
        m.regs().x.x[8] = data;
        m.regs().x.x[9] = 0x12345678ULL;
        m.regs().pc = start;
    };

    fill_data(ref);
    fill_data(jit);
    reset_regs(ref);
    const auto expect = run_ref(ref, straight + 1);

    reset_regs(jit);
    for (unsigned i = 0; i <= straight; ++i) {
        check(!jit.step(), "JIT unaligned compressed warm-up step");
        // The four unaligned C memory instructions are translated but executed
        // by the interpreter fallback after a precise access-boundary exit.
        if (i >= 6 && i <= 9) {
            check_eq(jit.last_steps(), std::uint64_t{0},
                     "unaligned C memory op did not retire in JIT");
            check_eq(jit.last_total_steps(), std::uint64_t{1},
                     "unaligned C memory op retired once in the interpreter");
        }
        matches(expect[i], jit);
    }
    check_eq(jit.blocks_created(), std::uint64_t{5},
             "each unaligned C memory boundary exit starts a fresh block");
    check_eq(jit.instructions_translated(), std::uint64_t{straight + 1},
             "all unaligned C memory instructions and native branch were translated");
    check_eq(jit.jit_fallbacks(), std::uint64_t{0}, "native terminal branch does not fall back");

    // Second pass: cached block runs up to the first unaligned load, then each
    // unaligned instruction is handed to the interpreter one at a time.
    reset_regs(ref);
    const auto again = run_ref(ref, straight + 1);
    reset_regs(jit);
    check(!jit.jit_step(), "first cached run stops at the unaligned C.LW");
    check_eq(jit.last_steps(), std::uint64_t{6},
             "six prior instructions retired in JIT before unaligned C.LW");
    check_eq(jit.last_total_steps(), std::uint64_t{7},
             "interpreter fallback retired the unaligned C.LW once");
    check(jit.pc() == start + 24, "pc advanced by the C.LW's 2-byte length");
    check(!jit.jit_step(), "unaligned C.LD falls back at its own VA");
    check_eq(jit.last_steps(), std::uint64_t{0}, "no JIT retirement for unaligned C.LD");
    check_eq(jit.last_total_steps(), std::uint64_t{1}, "C.LD retired once in interpreter");
    check(jit.pc() == start + 26, "pc advanced by the C.LD's 2-byte length");
    check(!jit.jit_step(), "unaligned C.SW falls back at its own VA");
    check_eq(jit.last_steps(), std::uint64_t{0}, "no JIT retirement for unaligned C.SW");
    check_eq(jit.last_total_steps(), std::uint64_t{1}, "C.SW retired once in interpreter");
    check(jit.pc() == start + 28, "pc advanced by the C.SW's 2-byte length");
    check(!jit.jit_step(), "unaligned C.SD falls back at its own VA");
    check_eq(jit.last_steps(), std::uint64_t{0}, "no JIT retirement for unaligned C.SD");
    check_eq(jit.last_total_steps(), std::uint64_t{1}, "C.SD retired once in interpreter");
    check(jit.pc() == start + 30, "pc advanced by the C.SD's 2-byte length");
    jit.set_jit_stop_pc(branch_pc);
    check(!jit.jit_step(), "ADDI and native self-branch execute in one native JIT chain");
    jit.set_jit_stop_pc(~std::uint64_t{0});
    check_eq(jit.last_steps(), std::uint64_t{2}, "following ADDI and native branch retire in JIT");
    check_eq(jit.last_total_steps(), std::uint64_t{2}, "native chain needs no interpreter fallback");
    check(jit.pc() == branch_pc, "chain stops exactly at terminal branch PC");
    matches(again.back(), jit);
    for (std::uint64_t off = 0; off < 0x100; off += 8)
        check_eq(read_u64(jit, data + off), read_u64(ref, data + off),
                 "unaligned compressed accesses leave identical memory");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
