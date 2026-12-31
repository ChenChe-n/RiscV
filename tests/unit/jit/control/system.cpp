#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/frontend/riscv/decode.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    namespace isa = cvm2::isa;
    using ref_vm = cvm2::vm<isa::rv64i, isa::zicsr, isa::sv39, isa::mode_s, isa::mode_u>;
    using jit_vm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend,
                                     isa::rv64i, isa::zicsr, isa::sv39,
                                     isa::mode_s, isa::mode_u>;
    namespace csr = cvm2::detail::reg::csr_addr;
    namespace status = cvm2::detail::reg::status_bits;

    constexpr std::uint64_t start = 0x1000;
    constexpr std::uint32_t csrrw(unsigned rd, unsigned rs1, unsigned address) {
        return (address << 20) | (rs1 << 15) | (1u << 12) | (rd << 7) | 0x73u;
    }
    constexpr std::uint32_t csrrwi(unsigned rd, unsigned imm, unsigned address) {
        return (address << 20) | (imm << 15) | (5u << 12) | (rd << 7) | 0x73u;
    }
    constexpr std::uint32_t csrrs(unsigned rd, unsigned rs1, unsigned address) {
        return (address << 20) | (rs1 << 15) | (2u << 12) | (rd << 7) | 0x73u;
    }
    constexpr std::uint32_t sfence(unsigned rd = 0, unsigned rs1 = 0, unsigned rs2 = 0) {
        return 0x12000073u | (rs2 << 20) | (rs1 << 15) | (rd << 7);
    }
    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((std::uint32_t(imm) & 0xfffu) << 20) | (rs1 << 15) | (rd << 7) | 0x13u;
    }
    constexpr std::uint32_t jal(unsigned rd, int offset) {
        const auto u = static_cast<std::uint32_t>(offset);
        return (((u >> 20) & 1u) << 31) | (((u >> 1) & 0x3ffu) << 21) |
               (((u >> 11) & 1u) << 20) | (((u >> 12) & 0xffu) << 12) |
               (rd << 7) | 0x6fu;
    }

    template <class M>
    void put_program(M& m, std::uint64_t pc, const std::vector<std::uint32_t>& words) {
        for (std::size_t i = 0; i < words.size(); ++i)
            check(!m.mem().store(pc + i * 4, words[i]), "write system regression instruction");
    }

    template <class M>
    std::uint64_t read_csr(const M& m, std::uint16_t addr) {
        std::uint64_t v = 0;
        check(m.regs().csr.read(addr, v), "read architectural CSR");
        return v;
    }

    template <class M>
    void set_level(M& m, cvm2::mode level, bool tvm = false) {
        if (tvm)
            check(m.regs().csr.write(csr::mstatus, status::tvm), "set TVM in M mode");
        m.regs().csr.set_level(level);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
    }

    void same_arch(const ref_vm& ref, const jit_vm& jit) {
        check_eq(static_cast<std::uint64_t>(jit.pc()),
                 static_cast<std::uint64_t>(ref.pc()), "PC equivalence");
        check_eq(jit.regs().csr.satp_value(), ref.regs().csr.satp_value(), "satp equivalence");
        check_eq(static_cast<std::uint8_t>(jit.regs().csr.level()),
                 static_cast<std::uint8_t>(ref.regs().csr.level()), "privilege equivalence");
        for (unsigned i = 0; i < 32; ++i)
            check_eq(jit.regs().x.x[i], ref.regs().x.x[i], "GPR equivalence");
    }

    void prepare(ref_vm& ref, jit_vm& jit, const std::vector<std::uint32_t>& words,
                 cvm2::mode level = cvm2::mode_m, bool tvm = false) {
        put_program(ref, start, words);
        put_program(jit, start, words);
        using pmp = cvm2::detail::memory::pmp_file;
        ref.mem().pmp().set_addr(0, ~std::uint64_t{0});
        ref.mem().pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));
        jit.mem().pmp().set_addr(0, ~std::uint64_t{0});
        jit.mem().pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));
        set_level(ref, level, tvm);
        set_level(jit, level, tvm);
        ref.regs().pc = start;
        jit.regs().pc = start;
    }

    constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8,
                            pte_a = 64, pte_d = 128;
    constexpr std::uint64_t table_pte(std::uint64_t pa) { return ((pa >> 12) << 10) | pte_v; }
    constexpr std::uint64_t leaf_pte(std::uint64_t pa, std::uint64_t flags) {
        return ((pa >> 12) << 10) | flags;
    }

    template <class M>
    void map_two_pages(M& m, std::uint64_t root, std::uint64_t l1, std::uint64_t l0,
                       std::uint64_t page_1, std::uint64_t page_2) {
        m.mem().template store_phys<std::uint64_t>(root, table_pte(l1));
        m.mem().template store_phys<std::uint64_t>(l1, table_pte(l0));
        const auto rwx = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        m.mem().template store_phys<std::uint64_t>(l0 + 1 * 8, leaf_pte(page_1, rwx));
        m.mem().template store_phys<std::uint64_t>(l0 + 2 * 8, leaf_pte(page_2, rwx));
    }

    template <class M>
    void seed_pages(M& m) {
        constexpr std::uint32_t nop = 0x00000013;
        for (const auto pa : {0xA000ull, 0xB000ull, 0xC000ull, 0xD000ull, 0xE000ull})
            check(!m.mem().template store_phys<std::uint32_t>(pa, nop), "make executable physical page resident");
    }
}

CVMT_CASE(jit_system_satp_write_sfence_and_fallback_readback) {
    const std::vector<std::uint32_t> program = {
        csrrw(0, 5, 0x180),       // csrw satp, x5
        sfence(),
        csrrwi(0, 7, 0x180),      // csrwi satp, 7
        sfence(0, 5, 6),          // ASID + VA scoped; does not bump global epoch
        csrrs(6, 0, 0x180),       // read-only CSR form remains interpreter fallback
        csrrw(8, 5, 0x180),       // rd!=0 readback remains interpreter fallback
        jal(0, 0),
    };
    ref_vm ref(0x40000);
    jit_vm jit(0x40000);
    prepare(ref, jit, program);
    const std::uint64_t satp = (std::uint64_t{8} << 60) | 1;
    ref.regs().x.st(5, satp);
    jit.regs().x.st(5, satp);
    ref.regs().x.st(6, 0xabcdef);
    jit.regs().x.st(6, 0xabcdef);
    // T2 mapping epochs and context ids are independently allocated by each
    // memory object's registry. Compare deltas from an initialized baseline.
    const auto ref_epoch0 = ref.mem().jit_version();
    const auto jit_epoch0 = jit.mem().jit_version();
    const auto ref_context0 = ref.mem().jit_context_id();
    const auto jit_context0 = jit.mem().jit_context_id();
    auto ref_context = ref_context0;
    auto jit_context = jit_context0;

    for (unsigned i = 0; i < 6; ++i) {
        check(!ref.step(), "interpreter system sequence step");
        check(!jit.jit_step(), "JIT system sequence step");
        same_arch(ref, jit);
        if (i < 4)
            check_eq(jit.last_steps(), std::uint64_t{1}, "fast system operation retires once");
        if (i == 0 || i == 1 || i == 2 || i == 3)
            check_eq(jit.jit_fallbacks(), std::uint64_t{0}, "approved SYSTEM op avoids fallback");
        const std::uint64_t sfence_count = i == 0 ? 0 : 1;
        check_eq(ref.mem().jit_version(), ref_epoch0 + sfence_count,
                 "interpreter mapping epoch advances once per valid SFENCE");
        check_eq(jit.mem().jit_version(), jit_epoch0 + sfence_count,
                 "JIT mapping epoch advances once per valid SFENCE");
        const auto next_ref_context = ref.mem().jit_context_id();
        const auto next_jit_context = jit.mem().jit_context_id();
        if (i == 0 || i == 2 || i == 5) {
            check(next_ref_context != ref_context,
                  "interpreter SATP change selects a new context");
            check(next_jit_context != jit_context,
                  "JIT SATP change selects a new context");
        } else {
            check_eq(next_ref_context, ref_context,
                     "interpreter non-SATP operation keeps context identity");
            check_eq(next_jit_context, jit_context,
                     "JIT SFENCE/CSR read keeps context identity");
        }
        ref_context = next_ref_context;
        jit_context = next_jit_context;
    }
    check_eq(jit.regs().x.x[6], std::uint64_t{7}, "CSRRS readback observes CSRRWI satp value");
    check_eq(jit.regs().x.x[8], std::uint64_t{7}, "CSRRW rd!=0 reads back old satp in fallback");
    check_eq(jit.jit_fallbacks(), std::uint64_t{2}, "other CSR forms remain interpreter fallback");
}

CVMT_CASE(jit_system_privilege_tvm_and_rd_traps_match_interpreter) {
    struct trial { cvm2::mode level; bool tvm; std::uint32_t raw; bool traps; };
    const trial cases[] = {
        {cvm2::mode_s, false, csrrw(0, 5, 0x180), false},
        {cvm2::mode_m, false, csrrw(0, 5, 0x180), false},
        {cvm2::mode_u, false, csrrw(0, 5, 0x180), true},
        {cvm2::mode_s, true, csrrw(0, 5, 0x180), true},
        {cvm2::mode_s, false, sfence(1), true},
        {cvm2::mode_u, false, sfence(), true},
        {cvm2::mode_s, true, sfence(), true},
        {cvm2::mode_m, true, sfence(), false},
    };
    for (const auto& c : cases) {
        ref_vm ref(0x40000);
        jit_vm jit(0x40000);
        prepare(ref, jit, {c.raw}, c.level, c.tvm);
        ref.regs().x.st(5, (std::uint64_t{8} << 60) | 2);
        jit.regs().x.st(5, (std::uint64_t{8} << 60) | 2);
        ref.regs().x.st(1, 0x1111);
        jit.regs().x.st(1, 0x1111);
        const auto satp_before = jit.regs().csr.satp_value();
        const auto ref_epoch_before = ref.mem().jit_version();
        const auto jit_epoch_before = jit.mem().jit_version();
        const auto ref_context_before = ref.mem().jit_context_id();
        const auto jit_context_before = jit.mem().jit_context_id();
        if (!c.traps)
            check(cvm2::jit::frontend::riscv::decode_for<isa::rv64i, isa::zicsr, isa::sv39,
                  isa::mode_s, isa::mode_u>(c.raw).jit_able,
                  "approved SYSTEM encoding is marked JIT-able");
        const auto ref_trap = ref.step();
        const auto jit_trap = jit.jit_step();
        (void)ref_trap;
        (void)jit_trap;
        if (c.traps) {
            check_eq(read_csr(ref, csr::mcause), std::uint64_t{2},
                     "interpreter delivers illegal-instruction cause in M mode");
            check_eq(read_csr(jit, csr::mcause), std::uint64_t{2},
                     "JIT delivers illegal-instruction cause in M mode");
            check_eq(read_csr(jit, csr::mtval), static_cast<std::uint64_t>(c.raw),
                     "illegal SYSTEM tval matches raw instruction");
        }
        same_arch(ref, jit);
        if (c.traps) {
            check_eq(jit.regs().csr.satp_value(), satp_before,
                     "trapping system instruction leaves satp unchanged");
        check_eq(read_csr(jit, csr::mtval), static_cast<std::uint64_t>(c.raw),
                     "illegal SYSTEM tval matches raw instruction");
            check_eq(jit.jit_fallbacks(), std::uint64_t{1},
                     "trap path falls back once for architectural delivery");
            check_eq(jit.last_steps(), std::uint64_t{0}, "trap path does not retire JIT instruction");
            check_eq(ref.mem().jit_version(), ref_epoch_before,
                     "interpreter trap does not invalidate mappings");
            check_eq(jit.mem().jit_version(), jit_epoch_before,
                     "JIT trap does not invalidate mappings");
        } else {
            check_eq(jit.jit_fallbacks(), std::uint64_t{0},
                     "legal M/S op executes without fallback raw=" + std::to_string(c.raw) +
                     " level=" + std::to_string(static_cast<unsigned>(c.level)) +
                     " tvm=" + std::to_string(c.tvm));
            check_eq(jit.last_steps(), std::uint64_t{1}, "legal operation retires once");
            const bool is_sfence = (c.raw & 0x0000707fu) == 0x00000073u;
            check_eq(ref.mem().jit_version(), ref_epoch_before + (is_sfence ? 1u : 0u),
                     "interpreter legal system operation has expected mapping epoch delta");
            check_eq(jit.mem().jit_version(), jit_epoch_before + (is_sfence ? 1u : 0u),
                     "JIT legal system operation has expected mapping epoch delta");
            if (is_sfence) {
                check_eq(ref.mem().jit_context_id(), ref_context_before,
                         "interpreter SFENCE preserves context identity");
                check_eq(jit.mem().jit_context_id(), jit_context_before,
                         "JIT SFENCE preserves context identity");
            } else {
                check(ref.mem().jit_context_id() != ref_context_before,
                      "interpreter SATP write selects a context");
                check(jit.mem().jit_context_id() != jit_context_before,
                      "JIT SATP write selects a context");
            }
        }
    }
}

CVMT_CASE(jit_system_satp_sfence_prevents_stale_next_page_code) {
    constexpr std::uint64_t va1 = 0x1000;
    constexpr std::uint64_t va2 = 0x2000;
    constexpr std::uint64_t va3 = 0x4000'0000;
    constexpr std::uint64_t root_a = 0x1000, l1_a = 0x2000, l0_a = 0x3000;
    constexpr std::uint64_t root_b = 0x4000, l1_b = 0x5000, l0_b = 0x6000;
    constexpr std::uint64_t l1_b_extra = 0x7000, l0_b_extra = 0x8000;
    constexpr std::uint64_t pa_a1 = 0xA000, pa_a2 = 0xB000;
    constexpr std::uint64_t pa_b1 = 0xC000, pa_b2 = 0xD000, pa_b3 = 0xE000, pa_b4 = 0xF000;
    constexpr std::uint64_t satp_b = (std::uint64_t{8} << 60) | (std::uint64_t{3} << 44) |
                                     (root_b >> 12);
    constexpr std::uint32_t sf = sfence(0, 1, 2);

    auto setup = [](auto& m) {
        seed_pages(m);
        map_two_pages(m, root_a, l1_a, l0_a, pa_a1, pa_a2);
        map_two_pages(m, root_b, l1_b, l0_b, pa_b1, pa_b2);
        m.mem().template store_phys<std::uint64_t>(root_b + 8,
            ((l1_b_extra >> 12) << 10) | pte_v);
        m.mem().template store_phys<std::uint64_t>(l1_b_extra,
            ((l0_b_extra >> 12) << 10) | pte_v);
        m.mem().template store_phys<std::uint64_t>(l0_b_extra,
            leaf_pte(pa_b3, pte_v | pte_r | pte_w | pte_x | pte_a | pte_d));
        m.mem().template store_phys<std::uint32_t>(pa_a1 + 0xffc, csrrw(0, 5, 0x180));
        m.mem().template store_phys<std::uint32_t>(pa_a2, addi(7, 0, 0x11));
        m.mem().template store_phys<std::uint32_t>(pa_a2 + 4, jal(0, 0));
        m.mem().template store_phys<std::uint32_t>(pa_b1 + 0xffc, addi(9, 0, 0x66));
        m.mem().template store_phys<std::uint32_t>(pa_b2, addi(7, 0, 0x22));
        m.mem().template store_phys<std::uint32_t>(pa_b2 + 4, sf);
        m.mem().template store_phys<std::uint32_t>(pa_b2 + 8, addi(8, 0, 0x33));
        m.mem().template store_phys<std::uint32_t>(pa_b2 + 12, jal(0, 0));
        m.mem().template store_phys<std::uint32_t>(pa_b3, addi(7, 0, 0x44));
        m.mem().template store_phys<std::uint32_t>(pa_b3 + 4, jal(0, 0));
        m.mem().template store_phys<std::uint32_t>(pa_b4, addi(7, 0, 0x55));
        m.mem().template store_phys<std::uint32_t>(pa_b4 + 4, jal(0, 0));
        using pmp = cvm2::detail::memory::pmp_file;
        m.mem().pmp().set_addr(0, ~std::uint64_t{0});
        m.mem().pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));
        m.regs().csr.set_level(cvm2::mode_m);
        check(m.regs().csr.write(csr::satp, (std::uint64_t{8} << 60) | (root_a >> 12)),
              "install first root before entering S mode");
        m.regs().csr.set_level(cvm2::mode_s);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
    };
    ref_vm ref(0x40000);
    setup(ref);

    // Complete the interpreter sequence first so its PTE writes cannot trigger
    // this process's JIT write hook.
    cvm2::memory<isa::rv64i, isa::zicsr, isa::sv39, isa::mode_s, isa::mode_u>::jit_page_info info{};
    check(ref.mem().jit_query_page(va2, info), "root A must resolve VA 0x2000");
    check_eq(info.pa_page, pa_a2, "root A resolves VA 0x2000 to physical B000");
    check_eq(ref.regs().csr.satp_value(), (std::uint64_t{8} << 60) | (root_a >> 12),
             "setup installed root A");
    ref.regs().x.st(5, satp_b);
    ref.regs().x.st(1, va2);
    ref.regs().x.st(2, 3);
    ref.regs().pc = va2;
    check(!ref.step(), "reference primes old next-page mapping");
    check_eq(ref.regs().x.x[7], std::uint64_t{0x11}, "root A maps VA 0x2000 to PA A2");
    ref.regs().pc = va1 + 0xffc;
    check(!ref.step(), "reference executes satp switch at page end");
    ref.regs().pc = va2;
    check(!ref.step(), "reference fetches code under the second satp root");
    check_eq(ref.regs().x.x[7], std::uint64_t{0x22}, "root switch selects second physical page");
    ref.regs().pc = va3;
    check(!ref.step(), "reference primes a VA outside the conservative fence range");
    check_eq(ref.regs().x.x[7], std::uint64_t{0x44}, "unrelated VA starts on PA B3");
    const auto new_leaf = leaf_pte(pa_b4, pte_v | pte_r | pte_w | pte_x | pte_a | pte_d);
    ref.mem().store_phys<std::uint64_t>(l0_b + 2 * 8, new_leaf);
    ref.mem().store_phys<std::uint64_t>(l0_b_extra, new_leaf);
    ref.regs().pc = va2 + 4;
    check(!ref.step(), "reference executes SFENCE on old mapped page");
    ref.regs().pc = va2;
    check(!ref.step(), "reference refetches code from remapped executable page");
    check_eq(ref.regs().x.x[7], std::uint64_t{0x55}, "reference observes new executable mapping");
    ref.regs().pc = va3;
    check(!ref.step(), "reference reuses unrelated VA after scoped fence");
    check_eq(ref.regs().x.x[7], std::uint64_t{0x44},
             "reference keeps unrelated out-of-range translation cached");

    jit_vm jit(0x40000);
    setup(jit);
    jit.set_eager_translation(false);
    jit.regs().x.st(5, satp_b);
    jit.regs().x.st(1, va2);
    jit.regs().x.st(2, 3);
    jit.regs().pc = va2;
    check(!jit.jit_step(), "JIT primes old next-page mapping");
    jit.regs().pc = va1 + 0xffc;
    const auto before_switch = jit.jit_entries();
    check(!jit.jit_step(), "JIT executes satp write and exits block at next page");
    check_eq(jit.pc(), va2, "satp write advances PC exactly once");
    check_eq(jit.last_steps(), std::uint64_t{1}, "satp write retires once");
    check(jit.jit_entries() > before_switch, "satp write executed in a native JIT entry");
    jit.regs().pc = va3;
    check(!jit.jit_step(), "JIT primes a VA outside the conservative fence range");
    check_eq(jit.regs().x.x[7], std::uint64_t{0x44}, "JIT unrelated VA starts on PA B3");

    // Change root B's next-page leaf while the old translation is cached, then
    // execute SFENCE.VMA from the old physical page and refetch VA 0x2000.
    jit.regs().pc = va2;
    check(!jit.jit_step(), "JIT fetches second address-space mapping");
    check_eq(jit.regs().x.x[7], std::uint64_t{0x22}, "root switch selects second physical page");
    jit.mem().store_phys<std::uint64_t>(l0_b + 2 * 8, new_leaf);
    jit.mem().store_phys<std::uint64_t>(l0_b_extra, new_leaf);
    jit.regs().pc = va2 + 4;
    check(!jit.jit_step(), "JIT executes global SFENCE and exits block");
    check_eq(jit.pc(), va2 + 8, "SFENCE advances PC once and exits");
    check_eq(jit.last_steps(), std::uint64_t{1}, "SFENCE retires once");
    jit.regs().pc = va2;
    check(!jit.jit_step(), "JIT refetches code after global SFENCE");
    check_eq(jit.regs().x.x[7], std::uint64_t{0x55}, "JIT observes new executable mapping");
    jit.regs().pc = va3;
    check(!jit.jit_step(), "JIT uses unrelated VA after scoped fence");
    check_eq(jit.regs().x.x[7], std::uint64_t{0x44},
             "JIT keeps unrelated out-of-range translation cached");
    same_arch(ref, jit);
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
