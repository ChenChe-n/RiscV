#include "vector_memory_sv39_common.hpp"

CVMT_CASE(supm_vector_unit_stride_masks_tagged_pointer) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().v.csr.vtype = 0;
    m.regs().v.csr.vl = 2;
    m.mem().template store<std::uint8_t>(0x2000, 0xA6);
    m.mem().template store<std::uint8_t>(0x2001, 0x5C);
    check(!execute(m, vle8(4, 3)), "Supm vector load masks an MPRV-selected U pointer");
    check(get_byte(m.regs().v.reg, 4, 0) == 0xA6 && get_byte(m.regs().v.reg, 4, 1) == 0x5C,
          "tagged vector load reaches bytes at the masked address");

    m.regs().x.st(3, 0xFE00'0000'0000'2100ull);
    check(!execute(m, vse8(4, 3)), "Supm vector store masks the same tagged pointer");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0xA6 &&
              m.mem().template load<std::uint8_t>(0x2101).value == 0x5C,
          "tagged vector store writes through the masked address");
}

CVMT_CASE(supm_vector_indexed_segment_masks_each_tagged_field_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 2); // e8,m1; two fields and two indexed segments.
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 8);
    m.mem().template store<std::uint8_t>(0x2000, 0x31);
    m.mem().template store<std::uint8_t>(0x2001, 0x32);
    m.mem().template store<std::uint8_t>(0x2008, 0x41);
    m.mem().template store<std::uint8_t>(0x2009, 0x42);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16)),
          "Supm indexed segment load masks each tagged field address");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x32 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x42,
          "tagged indexed segment load resolves all fields through their masked addresses");
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x51);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x52);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x61);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x62);
    check(!execute(m, indexed_segment(8, 2, true, true, 8, 3, 16)),
          "Supm ordered indexed segment store masks each tagged field address");
    check(m.mem().template load<std::uint8_t>(0x2000).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2001).value == 0x52 &&
              m.mem().template load<std::uint8_t>(0x2008).value == 0x61 &&
              m.mem().template load<std::uint8_t>(0x2009).value == 0x62,
          "tagged indexed segment store writes fields through their masked addresses");
}

CVMT_CASE(supm_vector_strided_masks_each_tagged_element_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 3);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().x.st(4, 2);
    m.regs().v.reg[0] = {0b0101, 0};
    m.mem().template store<std::uint8_t>(0x2000, 0xA1);
    m.mem().template store<std::uint8_t>(0x2002, 0xA3);
    m.mem().template store<std::uint8_t>(0x2004, 0xA5);
    m.regs().v.reg[4][0] = 0xCCBBCC;
    check(!execute(m, strided(8, false, 4, 3, 4, false)),
          "Supm strided load masks each tagged element address");
    check(get_byte(m.regs().v.reg, 4, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 4, 1) == 0xBB &&
              get_byte(m.regs().v.reg, 4, 2) == 0xA5,
          "Supm strided load honors mask and preserves the inactive lane");

    m.regs().x.st(3, 0xFE00'0000'0000'2100ull);
    m.regs().v.reg[4][0] = 0x00332211;
    m.mem().template store<std::uint8_t>(0x2100, 0);
    m.mem().template store<std::uint8_t>(0x2102, 0xEE);
    m.mem().template store<std::uint8_t>(0x2104, 0);
    check(!execute(m, strided(8, true, 4, 3, 4, false)),
          "Supm strided store masks each tagged element address");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0x11 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0xEE &&
              m.mem().template load<std::uint8_t>(0x2104).value == 0x33,
          "Supm strided store honors mask and leaves inactive memory unchanged");
}

CVMT_CASE(supm_vector_indexed_ei8_ei16_masks_tagged_element_addresses) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    constexpr std::uint64_t mstatus_mprv = (1ull << 17) | (3ull << 9); // Keep VS enabled in vector cases.
    constexpr std::uint64_t mstatus_mpp_u = 0ull << 11;
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       mstatus_mprv | mstatus_mpp_u);

    for (const unsigned index_eew : {8u, 16u}) {
        configure(m, 0, 3); // e8,m1; EI8/EI16 index groups are legal.
        // Adding active offsets 0x40 and 0x50 wraps bit 57. Masking the
        // resulting element addresses reaches physical 0x10 and 0x20.
        constexpr std::uint64_t tagged_base = 0xFFFF'FFFF'FFFF'FFD0ull;
        m.regs().x.st(3, tagged_base);
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0x40);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 0x50);
        set_vector_element(m.regs().v.reg, 16, 2, index_eew, 0x10);
        m.regs().v.reg[0] = {0b011, 0}; // lane 2 is masked; its VA is outside RAM.
        m.regs().v.reg[8][0] = 0x00CCBBAA;
        m.mem().template store<std::uint8_t>(0x10, 0xA1);
        m.mem().template store<std::uint8_t>(0x20, 0xB2);

        check(!execute(m, indexed(index_eew, false, 8, 3, 16, false)),
              "Supm EI8/EI16 indexed load masks each tagged element address");
        check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
                  get_byte(m.regs().v.reg, 8, 1) == 0xB2 &&
                  get_byte(m.regs().v.reg, 8, 2) == 0xCC,
              "tagged indexed load reads wrapped physical lanes and preserves the masked lane");

        m.regs().v.reg[8][0] = 0x00332211;
        check(!execute(m, indexed(index_eew, true, 8, 3, 16, false)),
              "Supm EI8/EI16 indexed store masks each tagged element address");
        check(m.mem().template load<std::uint8_t>(0x10).value == 0x11 &&
                  m.mem().template load<std::uint8_t>(0x20).value == 0x22,
              "tagged indexed store writes to the masked physical locations");
    }
}

CVMT_CASE(supm_vector_strided_segment_masks_each_tagged_field_address) {
    vm64_supm m{0x4000};
    m.regs().upm.set_pmlen(7);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mstatus,
                       cvm2::detail::reg::status_bits::mprv | cvm2::detail::reg::status_bits::vs);
    configure(m, 0, 2);
    m.regs().x.st(3, 0xFE00'0000'0000'2000ull);
    m.regs().x.st(4, 8);
    m.mem().template store<std::uint8_t>(0x2000, 0x31);
    m.mem().template store<std::uint8_t>(0x2001, 0x32);
    m.mem().template store<std::uint8_t>(0x2008, 0x41);
    m.mem().template store<std::uint8_t>(0x2009, 0x42);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)),
          "Supm strided segment load masks every tagged field address");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x31 && get_byte(m.regs().v.reg, 9, 0) == 0x32 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x41 && get_byte(m.regs().v.reg, 9, 1) == 0x42,
          "tagged segment fields resolve to their masked addresses");
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x51);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x52);
    check(!execute(m, strided_segment(8, 2, true, 8, 3, 4)),
          "Supm strided segment store masks every tagged field address");
    check(m.mem().template load<std::uint8_t>(0x2000).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2001).value == 0x52,
          "tagged segment store writes each field at its masked address");
}

CVMT_CASE(supm_sv39_cross_page_vector_element_fault_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "cross-page vector element user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA55A);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    check(!m.mem().template store_phys<std::uint32_t>(code, vle16(8, 3)),
          "cross-page e16 load instruction is installed physically");
    check(!m.mem().template store_phys<std::uint32_t>(code + 4, vse16(8, 3)),
          "cross-page e16 store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "cross-page e16 load faults on its unmapped second byte");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0,
          "cross-page e16 load reports the exact faulting byte and keeps element vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA55A,
          "cross-page e16 load does not partially commit a faulting vector element");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "cross-page e16 load restarts after mapping the second byte");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234,
          "cross-page e16 load retry commits the complete element and retires");

    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second page is unmapped before testing the crossing store");
    m.mem().bump_version();
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xBEEF);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code + 4;
    check(!m.step(), "cross-page e16 store faults on its unmapped second byte");
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code + 4 &&
              m.regs().v.csr.vstart == 0,
          "cross-page e16 store reports the exact faulting byte and keeps element vstart");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xEF,
          "cross-page e16 store exposes the first byte written before the second-byte fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code + 4;
    check(!m.step(), "cross-page e16 store restarts after mapping the second byte");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 8 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xEF &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xBE,
          "cross-page e16 store retry completes the element across both physical pages and retires");
}

CVMT_CASE(supm_sv39_strided_e16_cross_page_fault_partial_commit_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "strided e16 user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // lane 0 at 8FFD; lane 1 crosses at 8FFF.
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xC3D4);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1122});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});
    const auto load_inst = strided(16, false, 8, 3, 4);
    check(!m.mem().template store_phys<std::uint32_t>(code, load_inst),
          "strided e16 load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided e16 load faults on the unmapped second page");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "strided e16 load reports the faulting byte and lane precisely");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xC3D4,
          "strided e16 load commits the prior lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 load restarts at the faulting lane");
    check(m.regs().v.csr.vstart == 0 && static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x4433,
          "strided e16 load restart preserves the prior lane and completes the faulting lane");

    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second page is unmapped before the strided e16 store");
    m.mem().bump_version();
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2);
    m.regs().v.csr.vstart = 0;
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xE5F6);
    const auto store_inst = strided(16, true, 8, 3, 4);
    check(!m.mem().template store_phys<std::uint32_t>(code, store_inst),
          "strided e16 store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 store faults on the unmapped second page");
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "strided e16 store reports the faulting byte and lane precisely");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xB2 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xA1 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xF6,
          "strided e16 store commits prior lane and first byte of the faulting lane");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided e16 store restarts at the faulting lane");
    check(m.regs().v.csr.vstart == 0 && static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xE5,
          "strided e16 store restart completes the faulting lane and retires");
}

CVMT_CASE(supm_sv39_fp_payload_vector_load_fault_and_restart) {
    using vm64_supm_fp_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                      isa::sv39, isa::supm, isa::v, isa::f>;
    vm64_supm_fp_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm FP payload page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm vector data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());

    constexpr std::uint64_t payload0 = 0x7FF8000000000042ull;
    constexpr std::uint64_t payload1 = 0xFFF0000000000001ull;
    constexpr std::uint64_t payload2 = 0x0000000000000001ull;
    m.regs().v.csr.vtype = 3u << 3; // e64,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FF8ull);
    store_sv39_pa(m, sv39_data0 + 0xFF8, payload0);
    check(!m.mem().template store_phys<std::uint32_t>(code, vle64(8, 3)),
          "ordinary vle64 instruction is installed physically");
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "later-lane Supm page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "payload load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "payload load fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "payload load page fault reports cause 13 and mtval 0x9000");
    cvm2test::check_eq(get_vector_element(m.regs().v.reg, 8, 0, 64), payload0,
                      "completed floating-point payload bits survive the later-lane fault");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, payload1);
    store_sv39_pa(m, sv39_data1 + 8, payload2);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U after trap return setup.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "payload load restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 64) == payload0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 64) == payload1 &&
              get_vector_element(m.regs().v.reg, 8, 2, 64) == payload2,
          "restarted ordinary vector load preserves prior and loads remaining payload bits");
}

CVMT_CASE(supm_sv39_unit_segment_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for segment data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x42});
    const auto inst = segment(8, 2, false, 8, 3);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "segment instruction is installed through physical memory while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "segment load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "segment fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "segment Supm page fault reports the masked field VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2,
          "completed segment remains committed and faulting segment remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x51});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "segment load restarts after mapping the missing masked page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x51 &&
              get_byte(m.regs().v.reg, 9, 1) == 0x52,
          "segment restart loads every field in the previously faulting segment");
}

CVMT_CASE(supm_sv39_unit_segment_nf3_field2_fault_partial_writeback_and_restart) {
    const auto map_user_page = [](auto& m, unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "NF=3 segment user page-table leaf is stored");
        m.mem().bump_version();
    };

    // This checks CVM's current sequential field-access behavior. RVV records
    // vstart per segment, but does not require a particular partial-field order.
    {
        vm64_supm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false);
        m.regs().upm.set_pmlen(7);
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
              "MPRV with MPP=U enables Supm for NF=3 loads");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        map_user_page(m, 8, sv39_data0);
        m.regs().v.csr.vtype = 0; // e8,m1
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, 0xFE00'0000'0000'8FFBull);
        for (unsigned field = 0; field < 3; ++field) {
            set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0xD0 + field);
            set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0xE0 + field);
        }
        for (unsigned offset = 0; offset < 5; ++offset)
            store_sv39_pa(m, sv39_data0 + 0xFFB + offset,
                          static_cast<std::uint8_t>(0x41 + offset));
        const auto inst = segment(8, 3, false, 8, 3);
        check(!m.mem().template store_phys<std::uint32_t>(code, inst),
              "NF=3 segment load instruction is installed physically");
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
        m.regs().pc = code;

        check(!m.step(), "NF=3 third-field load fault is delivered to M mode");
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        check(mcause == 13, "NF=3 load reports a load page fault");
        check(mtval == sv39_va1, std::format("NF=3 load reports third field address (got {:#x})", mtval));
        check(mepc == code, "NF=3 load reports the segment instruction PC");
        check(m.regs().v.csr.vstart == 1,
              "NF=3 load reports the faulting segment in vstart");
        check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
                  get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
                  get_byte(m.regs().v.reg, 10, 0) == 0x43 &&
                  get_byte(m.regs().v.reg, 8, 1) == 0x44 &&
                  get_byte(m.regs().v.reg, 9, 1) == 0x45 &&
                  get_byte(m.regs().v.reg, 10, 1) == 0xE2,
              "NF=3 load commits earlier fields and preserves the faulting field");

        map_user_page(m, 9, sv39_data1);
        store_sv39_pa(m, sv39_data1, std::uint8_t{0x46});
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        m.regs().pc = code;
        check(!m.step() && m.regs().v.csr.vstart == 0 &&
                  static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
                  get_byte(m.regs().v.reg, 10, 1) == 0x46,
              "NF=3 load restart completes the remaining field and retires");
    }

    {
        vm64_supm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false);
        m.regs().upm.set_pmlen(7);
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
              "MPRV with MPP=U enables Supm for NF=3 stores");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        map_user_page(m, 8, sv39_data0);
        m.regs().v.csr.vtype = 0; // e8,m1
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, 0xFE00'0000'0000'8FFBull);
        for (unsigned field = 0; field < 3; ++field) {
            set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0x51 + field);
            set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0x61 + field);
        }
        const auto inst = segment(8, 3, true, 8, 3);
        check(!m.mem().template store_phys<std::uint32_t>(code, inst),
              "NF=3 segment store instruction is installed physically");
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
        m.regs().pc = code;

        check(!m.step(), "NF=3 third-field store fault is delivered to M mode");
        std::uint64_t mcause = 0, mtval = 0, mepc = 0;
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
        m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
        check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
                  m.regs().v.csr.vstart == 1,
              "NF=3 store reports the third field page fault and segment vstart");
        for (unsigned offset = 0; offset < 5; ++offset) {
            const auto value = load_sv39_pa<decltype(m), std::uint8_t>(m, sv39_data0 + 0xFFB + offset);
            const std::uint8_t expected = offset < 3
                                              ? static_cast<std::uint8_t>(0x51 + offset)
                                              : static_cast<std::uint8_t>(0x61 + offset - 3);
            check(!value.err && value.value == expected,
                  std::format("NF=3 store field offset {} expected {:#x}, got {:#x}",
                              offset, expected, value.value));
        }

        map_user_page(m, 9, sv39_data1);
        m.regs().csr.write(sv39_mstatus, mstatus_mprv);
        cvm2::detail::deliver::sync(m.regs(), m.mem());
        m.regs().pc = code;
        check(!m.step() && m.regs().v.csr.vstart == 0 &&
                  static_cast<std::uint64_t>(m.regs().pc) == code + 4,
              "NF=3 store restart completes the remaining field and retires");
        const auto last = load_sv39_pa<decltype(m), std::uint8_t>(m, sv39_data1);
        check(!last.err && last.value == 0x63,
              "NF=3 store restart writes the previously faulting field");
    }
}

CVMT_CASE(supm_sv39_unit_segment_load_nonzero_field_fault_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-segment-load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDu);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xD1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xD2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xD3);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xD4);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xD5);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xD6);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xA1}); // lane 0, field 0
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xA2}); // lane 0, field 1
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB1}); // lane 1, field 0
    const auto inst = segment(8, 2, false, 8, 3, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "unit-segment load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-segment load field page fault is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "unit-segment load reports field VA, load-page-fault cause, and failing lane");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xD4 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xD5 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xD6,
          "unit-segment load commits prior fields, preserves the faulting field, and skips the masked lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xB2});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0xE2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-segment load restarts after mapping the missing field page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "unit-segment load restart clears vstart and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xD5 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xD6,
          "unit-segment restart completes the faulting lane and leaves the masked lane undisturbed");
}

CVMT_CASE(supm_sv39_unit_segment_store_field_fault_mtval_vstart_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-segment store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDu);
    for (unsigned lane = 0; lane < 3; ++lane) {
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xA0 + lane);
        set_vector_element(m.regs().v.reg, 9, lane, 8, 0xB0 + lane);
    }
    m.regs().v.reg[0] = {0b011, 0}; // lane 2 masked
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    const auto inst = segment(8, 2, true, 8, 3, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "unit-segment store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-segment store field page fault is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 1,
          "unit-segment store reports exact field VA, store-page-fault cause, and failing lane");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFD).value == 0xA0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFE).value == 0xB0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFF).value == 0xA1,
          "unit-segment store commits earlier fields and the first field before the fault");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0x61});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0x62});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-segment store restarts after mapping the missing field page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "unit-segment store restart clears vstart and retires");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFD).value == 0xA0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFE).value == 0xB0 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data0 + 0xFFF).value == 0xA1 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data1).value == 0xB1,
          "unit-segment store restart replays the faulting lane and preserves earlier writes");
    check(m.mem().template load_phys<std::uint8_t>(sv39_data1 + 1).value == 0x61 &&
              m.mem().template load_phys<std::uint8_t>(sv39_data1 + 2).value == 0x62,
          "unit-segment store skips the masked lane after restart");
}

CVMT_CASE(supm_sv39_indexed_load_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    check(cvm2::detail::exec::mask_user_data_pointer(m.regs(),
              m.regs().x.ld(3)) == sv39_va1 - 2,
          "Supm indexed base strips the tag to the expected Sv39 VA");
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 2); // masked VA 0x9000, VPN 9
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    auto mapped_probe = m.mem().template load<std::uint8_t>(sv39_va1 - 2);
    check(!mapped_probe.err && mapped_probe.value == 0x41,
          "VPN 8 mapping resolves the first indexed lane before the fault");
    check(!m.mem().template store_phys<std::uint32_t>(code, indexed(8, false, 8, 3, 16)),
          "indexed instruction is installed through physical memory while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed Supm page fault reports the masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41,
          "indexed element before the page fault remains committed");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U after trap return setup.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed load restarts after mapping the missing masked page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed restart retires the instruction");
    cvm2test::check_eq(static_cast<unsigned>(get_byte(m.regs().v.reg, 8, 1)), 0x52u,
                      "indexed restart loads the previously faulting lane");
}

CVMT_CASE(supm_sv39_ordered_indexed_load_fault_mtval_vstart_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "ordered indexed load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 2); // masked VA 0x9000
    set_vector_element(m.regs().v.reg, 16, 2, 8, 0x2000); // unmapped VA 0xAFFE
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xA1);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x51});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, ordered_indexed(8, false, 8, 3, 16, false)),
          "ordered indexed load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed load fault records the faulting element");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "ordered indexed load reports cause 13 and masked fault VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x51 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xA1,
          "ordered indexed load commits the completed lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x62});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv); // MPP=U for retried data access.
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x51 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x62,
          "ordered indexed restart loads the faulting lane and preserves the committed lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_ordered_indexed_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 commits in VPN 8, lane 1 faults in unmapped VPN 9, and masked
    // lane 2 points into unmapped VPN 10 and must remain unaccessed.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 1);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x1001);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, ordered_indexed(32, true, 8, 3, 16, false)),
          "ordered indexed store is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed store fault records lane 1 in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "ordered indexed store reports cause 15 and exact fault VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(
                          m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "ordered indexed store preserves lane 0 write before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0x52},
                      "ordered indexed store does not write faulting lane 1");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane 2 remains unmapped after the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed store restarts after mapping lane 1 page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed store restart advances PC");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "ordered indexed store restart writes lane 1");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked ordered indexed lane 2 remains unmapped after restart");
}

CVMT_CASE(supm_sv39_indexed_unordered_store_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 commits through VPN 8, lane 1 faults in VPN 9, and masked lane 2
    // points into the still-unmapped VPN 10.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 1);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    check(!m.mem().template store_phys<std::uint32_t>(code, indexed(32, true, 8, 3, 16, false)),
          "indexed-unordered store is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed-unordered store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed-unordered store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed-unordered store fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "indexed-unordered store page fault reports cause 15 and exact masked VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "indexed-unordered store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed-unordered store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed-unordered store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed-unordered store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "indexed-unordered store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed store lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_store_nonzero_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed segment-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 writes fields at VA 0x8FFD and 0x8FFE. Lane 1's field 0
    // writes at 0x8FFF; its field 1 faults at 0x9000 (unmapped VPN 9).
    // Masked lane 2 points at VPN 10 and must not be accessed.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, true, false, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment-store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed segment-store field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment-store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed segment-store fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "indexed segment-store fault reports cause 15 and exact masked field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1},
                      "indexed segment store preserves lane 0 field 0 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2},
                      "indexed segment store preserves lane 0 field 1 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "indexed segment store commits lane 1 field 0 before field 1 faults");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment store restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment-store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment-store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "indexed segment-store restart correctly replays lane 1 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "indexed segment-store restart writes the faulting field at VPN 9");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_ordered_indexed_segment_store_later_lane_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed segment-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 writes fields at VA 0x8FFD and 0x8FFE. Lane 1's field 0
    // writes at 0x8FFF; its field 1 faults at 0x9000 (unmapped VPN 9).
    // Masked lane 2 points at VPN 10 and must not be accessed.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, true, true, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "ordered indexed segment-store instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed segment-store field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed segment-store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "ordered indexed segment-store fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "ordered indexed segment-store fault reports cause 15 and exact masked field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1},
                      "ordered indexed segment store preserves lane 0 field 0 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2},
                      "ordered indexed segment store preserves lane 0 field 1 before the fault");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "ordered indexed segment store commits lane 1 field 0 before field 1 faults");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed segment store restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment-store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed segment-store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "ordered indexed segment-store restart correctly replays lane 1 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "ordered indexed segment-store restart writes the faulting field at VPN 9");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_load_later_lane_field_fault_restarts_and_skips_masked_lane) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables indexed segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "indexed segment-load user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 loads fields at 0x8FFD/0x8FFE. Lane 1 loads field 0 at
    // 0x8FFF, then faults on field 1 at 0x9000. Masked lane 2 targets VPN 10.
    m.regs().v.csr.vtype = 0; // data SEW=e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFDull);
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked
    set_vector_element(m.regs().v.reg, 16, 0, 32, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 32, 2);
    set_vector_element(m.regs().v.reg, 16, 2, 32, 0x2000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x43});
    const auto inst = indexed_segment(32, 2, false, false, 8, 3, 16, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment-load instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "later indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment-load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "indexed segment-load fault records the failing nonzero lane");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed segment-load fault reports cause 13 and exact masked field VA");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x43 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2,
          "completed lane and first field commit while faulting field stays unchanged");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment-load restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment-load restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x42 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x43 &&
              get_byte(m.regs().v.reg, 9, 1) == 0x52,
          "restart replays the faulting lane and completes both segment fields");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked indexed segment lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_indexed_segment_field_fault_reports_masked_mtval_and_restarts) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for indexed segment accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm indexed segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0); // fields address VA 0x8FFF and 0x9000.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = indexed_segment(8, 2, false, false, 8, 3, 16);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "indexed segment instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "indexed segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment field fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "indexed segment field page fault reports exact masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2,
          "mapped field commits while the faulting field remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "indexed segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "indexed segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x52,
          "indexed segment restart completes both fields");
}

CVMT_CASE(supm_sv39_ordered_indexed_segment_field_fault_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for ordered indexed segment accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm ordered indexed segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0); // fields address VA 0x8FFF and 0x9000.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = indexed_segment(8, 2, false, true, 8, 3, 16);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "ordered indexed segment instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "ordered indexed segment field page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "ordered indexed segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment field fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "ordered indexed segment field page fault reports exact masked VA in mtval");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xA2,
          "mapped field commits while the faulting field remains untouched");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "ordered indexed segment load restarts after mapping the missing field page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "ordered indexed segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "ordered indexed segment restart retires the instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 &&
              get_byte(m.regs().v.reg, 9, 0) == 0x52,
          "ordered indexed segment restart completes both fields");
}

CVMT_CASE(supm_sv39_fault_only_first_suppression_mtval_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for fault-only-first data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm fault-only-first user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFEull);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x41});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x42});
    check(!m.mem().template store_phys<std::uint32_t>(code, vleff(8, 8, 3)),
          "fault-only-first instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "later Sv39 page fault is suppressed by fault-only-first");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "Sv39 suppressed fault trims vl, clears vstart, and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x41 && get_byte(m.regs().v.reg, 8, 1) == 0x42,
          "Sv39 fault-only-first commits elements before the missing page");

    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'9000ull);
    m.regs().pc = code;
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    check(!m.step(), "fault on FOF element zero is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0,
          "Supm element-zero page fault reports masked mtval and retains vstart zero");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x53});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "FOF element-zero load restarts after mapping the masked page");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0x53,
          "restarted FOF load completes and retires with the original vl");
}

CVMT_CASE(supm_sv39_segment_fault_only_first_later_lane_field_fault_is_suppressed) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 missing.
    m.regs().upm.set_pmlen(7);
    check(!m.mem().template store_phys<std::uint64_t>(
              sv39_l0 + 8 * sizeof(std::uint64_t),
              ((sv39_data0 >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u)),
          "mapped segment FOF page is marked U-accessible");
    m.mem().bump_version();
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with U effective privilege enables Supm segment FOF accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().v.csr.vtype = 0; // e8,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().v.reg[0] = {0b011u, 0}; // lanes 0 and 1 active; lane 2 masked.
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2u); // lane 1 field 1 is at VA 0x9000.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x41}); // lane 0 field 0
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x42}); // lane 0 field 1
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x51}); // lane 1 field 0
    for (unsigned field = 0; field < 2; ++field) {
        set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0xA0 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0xB0 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 2, 8, 0xC0 + field);
    }
    check(!m.mem().template store_phys<std::uint32_t>(code, segment_ff(8, 2, 8, 3, false)),
          "segment FOF instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "later-lane segment field page fault is suppressed by FOF");
    check(m.regs().v.csr.vl == 1, "suppressed field fault trims vl to lane 1");
    check(m.regs().v.csr.vstart == 0, "suppressed field fault clears vstart");
    check(static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "suppressed field fault retires and advances PC");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "segment FOF retains both fields completed in lane 0");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB1,
          "segment FOF retains lane 1 field 0 and leaves faulting field 1 unchanged");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xC0 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xC1,
          "masked lane 2 stays undisturbed and does not access the unmapped page");
}

CVMT_CASE(supm_sv39_segment_fault_only_first_partial_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with U effective privilege enables Supm segment data accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm segment fault-only-first page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x41});
    const auto inst = segment_ff(8, 2, 8, 3);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "segment fault-only-first instruction is installed physically");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "fault in the zeroth segment is delivered to M mode");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2,
          "faulting field reports its masked VA precisely and preserves vstart and vl");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2,
          "field before the zeroth-segment page fault may commit independently");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x52});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "segment fault-only-first restarts after the missing page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x41 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x52,
          "restarted zeroth segment reloads all fields and retires with original vl");
}

CVMT_CASE(supm_sv39_strided_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-store user page-table leaf is stored");
        m.mem().bump_version();
    };

    // Lane 0 is mapped, lane 1 faults at VPN 9, and masked lane 2 targets unmapped VPN 10.
    map_user_page(7, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'7FFFull);
    m.regs().x.st(4, 0x1001);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    const auto inst = strided(8, true, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided store fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "strided store page fault reports cause 15 and exact masked VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "strided store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xB2},
                      "strided store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off strided lane remains unmapped and does not fault");
}

CVMT_CASE(supm_sv39_unit_stride_store_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for unit-stride store accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm unit-stride-store user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 0 is mapped, masked lane 1 targets missing VPN 9, and lane 2 faults there.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x05); // lanes 0 and 2 active; lane 1 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC3);
    check(!m.mem().template store_phys<std::uint32_t>(code, vse8(8, 3, false)),
          "unit-stride store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "unit-stride store page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "unit-stride store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{2},
                      "unit-stride store fault records lane 2 in vstart after skipping masked lane 1");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 + 1 && mepc == code,
          "unit-stride store page fault reports cause 15 and exact masked VA 0x9001 in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xA1},
                      "unit-stride store preserves the element committed before the fault");

    map_user_page(9, sv39_data1);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "unit-stride store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "unit-stride store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "unit-stride store restart retires the instruction");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 1).value,
                      std::uint8_t{0xC3},
                      "unit-stride store restart writes the previously faulting lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 9 * sizeof(std::uint64_t)).value != 0,
                      true, "faulting unit-stride lane is mapped for restart");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0},
                      "masked-off unit-stride lane left its mapped byte unchanged on restart");
}

CVMT_CASE(supm_sv39_strided_load_fault_mtval_vstart_mask_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided load accesses");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-load user page-table leaf is stored");
        m.mem().bump_version();
    };

    // Lane 0 maps; lane 1 faults at VPN 9; masked lane 2 targets unmapped VPN 10.
    map_user_page(7, sv39_data0);
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'7FFFull);
    m.regs().x.st(4, 0x1001);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xCC);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xDD);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xEE);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xA1});
    const auto inst = strided(8, false, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided load instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided load page fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided load fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided load fault records the failing lane in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "strided load page fault reports cause 13 and exact masked VA in mtval");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xDD,
          "strided load commits earlier lane and preserves the faulting lane");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB2});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xA2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided load restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided load restart retires the instruction");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xEE,
          "strided restart resumes at vstart and skips the unmapped masked lane");
    cvm2test::check_eq(m.mem().template load_phys<std::uint64_t>(
                          sv39_l0 + 10 * sizeof(std::uint64_t)).value,
                      std::uint64_t{0},
                      "masked-off strided load lane remains unmapped without faulting");
}

CVMT_CASE(supm_sv39_strided_segment_load_field_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided segment loads");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-segment user page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 1 field 0 is mapped at 0x8FFF; its field 1 at 0x9000 faults.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // 0x8FFD
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xD1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xD2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xD3);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xD4);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xD5);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xD6);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xA1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xA2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xB1});
    const auto inst = strided_segment(8, 2, false, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided-segment load instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided-segment load field fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided-segment fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided-segment fault records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code,
          "strided-segment fault reports cause 13 and exact faulting-field VA in mtval");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xB1 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xD4,
          "strided-segment load commits prior fields and lanes before faulting field");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xC1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xC2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xC3});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xB2});
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided-segment load restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided-segment restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided-segment restart retires the instruction");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA1 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xC3 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB2 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xD5 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xD6,
          "restart replays the faulting segment, preserves completed segment, and skips masked lane");
}

CVMT_CASE(supm_sv39_strided_segment_store_field_fault_and_restart) {
    vm64_supm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().upm.set_pmlen(7);
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv),
          "MPRV with MPP=U enables Supm for strided segment stores");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    const auto map_user_page = [&](unsigned vpn, std::uint64_t pa) {
        const std::uint64_t pte = ((pa >> 12) << 10) | (sv39_leaf_rw_ad | 0x10u);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t), pte),
              "Supm strided-segment-store page-table leaf is stored");
        m.mem().bump_version();
    };
    map_user_page(8, sv39_data0);

    // Lane 1 field 0 stores at 0x8FFF; field 1 at 0x9000 faults.
    m.regs().v.csr.vtype = 0; // e8,m1
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0xFE00'0000'0000'8FFFull - 2); // 0x8FFD
    m.regs().x.st(4, 2);
    set_vector_element(m.regs().v.reg, 0, 0, 8, 0x03); // lanes 0 and 1 active; lane 2 masked off
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB1);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xB2);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0xC1);
    set_vector_element(m.regs().v.reg, 9, 2, 8, 0xC2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xD1});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xD2});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xD3});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xE0}); // Sentinel for the faulting field.
    const auto inst = strided_segment(8, 2, true, 8, 3, 4, false);
    check(!m.mem().template store_phys<std::uint32_t>(code, inst),
          "strided-segment store instruction is installed physically while MPRV is active");
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "strided-segment store field fault is delivered to M mode");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 0x100,
                      "strided-segment store fault redirects PC to mtvec");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{1},
                      "strided-segment store records the failing segment in vstart");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 15 && mtval == sv39_va1 && mepc == code,
          "strided-segment store fault reports cause 15 and exact faulting-field VA in mtval");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint8_t{0xA1}, "strided-segment store commits lane 0 field 0");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0xA2}, "strided-segment store commits lane 0 field 1");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1}, "strided-segment store commits lane 1 field 0 before field 1 faults");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value,
                      std::uint8_t{0xE0}, "strided-segment store leaves the faulting field unchanged");

    map_user_page(9, sv39_data1);
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1});
    store_sv39_pa(m, sv39_data1 + 2, std::uint8_t{0xE2});
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xC1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xC2);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xB3);
    m.regs().csr.write(sv39_mstatus, mstatus_mprv);
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;
    check(!m.step(), "strided-segment store restarts after mapping the missing page");
    cvm2test::check_eq(m.regs().v.csr.vstart, std::uint64_t{0},
                      "strided-segment store restart clears vstart");
    cvm2test::check_eq(static_cast<std::uint64_t>(m.regs().pc), code + 4,
                      "strided-segment store restart retires the instruction");
    check(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xA1 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xA2 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xB3 &&
              load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB2,
          "restart preserves completed lane, replays faulting segment, and stores its second field");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 1).value,
                      std::uint8_t{0xE1}, "masked lane skips its first field after restart");
    cvm2test::check_eq(load_sv39_pa<vm64_supm_sv39, std::uint8_t>(m, sv39_data1 + 2).value,
                      std::uint8_t{0xE2}, "masked lane skips its second field after restart");
}
