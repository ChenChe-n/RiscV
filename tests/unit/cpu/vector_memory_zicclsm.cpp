#include "vector_memory_sv39_common.hpp"

CVMT_CASE(zicclsm_vector_unaligned_halfword_access) {
    vm64_zicclsm m{0x4000};
    configure(m, 1u << 3, 2); // e16,m1
    m.regs().x.st(3, 0x2001); // deliberately unaligned
    m.mem().template store<std::uint8_t>(0x2001, 0x34);
    m.mem().template store<std::uint8_t>(0x2002, 0x12);
    m.mem().template store<std::uint8_t>(0x2003, 0xCD);
    m.mem().template store<std::uint8_t>(0x2004, 0xAB);
    check(!execute(m, vle16(8, 3)), "Zicclsm vector load accepts unaligned unit-stride halfwords");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xCD && get_byte(m.regs().v.reg, 8, 3) == 0xAB,
          "unaligned vector halfwords are loaded with the expected little-endian bytes");

    m.regs().x.st(3, 0x2101);
    check(!execute(m, vse16(8, 3)), "Zicclsm vector store accepts unaligned halfwords");
    check(m.mem().template load<std::uint8_t>(0x2101).value == 0x34 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0x12 &&
              m.mem().template load<std::uint8_t>(0x2103).value == 0xCD &&
              m.mem().template load<std::uint8_t>(0x2104).value == 0xAB,
          "unaligned vector halfwords are stored at the expected byte addresses");

    configure(m, 2u << 3, 1); // e32,m1
    m.regs().x.st(3, 0x2201);
    m.mem().template store<std::uint32_t>(0x2201, 0x12345678u);
    check(!execute(m, vle32(8, 3)), "Zicclsm vector word load accepts an unaligned base");
    m.regs().x.st(3, 0x2301);
    check(!execute(m, vse32(8, 3)), "Zicclsm vector word store accepts an unaligned base");
    check(m.mem().template load<std::uint32_t>(0x2301).value == 0x12345678u,
          "unaligned vector word store preserves its value");

    configure(m, 3u << 3, 1); // e64,m1
    m.regs().x.st(3, 0x2401);
    m.mem().template store<std::uint64_t>(0x2401, 0x0123456789ABCDEFull);
    check(!execute(m, vle64(8, 3)), "Zicclsm vector doubleword load accepts an unaligned base");
    m.regs().x.st(3, 0x2501);
    check(!execute(m, vse64(8, 3)), "Zicclsm vector doubleword store accepts an unaligned base");
    check(m.mem().template load<std::uint64_t>(0x2501).value == 0x0123456789ABCDEFull,
          "unaligned vector doubleword store preserves its value");
}

CVMT_CASE(zicclsm_vector_unaligned_strided_halfword_access) {
    vm64_zicclsm m{0x4000};
    configure(m, 1u << 3, 2); // e16,m1; two strided halfword lanes.
    m.regs().x.st(3, 0x2601); // Both element addresses remain unaligned.
    m.regs().x.st(4, 4);
    m.mem().template store<std::uint8_t>(0x2601, 0x34);
    m.mem().template store<std::uint8_t>(0x2602, 0x12);
    m.mem().template store<std::uint8_t>(0x2605, 0xCD);
    m.mem().template store<std::uint8_t>(0x2606, 0xAB);
    check(!execute(m, strided(16, false, 8, 3, 4)),
          "Zicclsm strided load accepts unaligned halfword element addresses");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xABCD,
          "strided halfword load returns little-endian values from both unaligned addresses");

    set_vector_element(m.regs().v.reg, 8, 0, 16, 0x5678);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0x9ABC);
    check(!execute(m, strided(16, true, 8, 3, 4)),
          "Zicclsm strided store accepts unaligned halfword element addresses");
    check(m.mem().template load<std::uint8_t>(0x2601).value == 0x78 &&
              m.mem().template load<std::uint8_t>(0x2602).value == 0x56 &&
              m.mem().template load<std::uint8_t>(0x2605).value == 0xBC &&
              m.mem().template load<std::uint8_t>(0x2606).value == 0x9A,
          "strided halfword store writes little-endian bytes at both unaligned addresses");
}

CVMT_CASE(zicclsm_sv39_unit_segment_field_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; each segment field is 16 bits.
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // field 0 at 8FFD; field 1 starts at 8FFF.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1234});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x56});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xBBBB);

    auto trap = execute_vector_handler(m, segment(16, 2, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "segment load reports the missing second page while one field crosses the boundary");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xBBBB,
          "segment load keeps the completed field and leaves the faulting field unchanged");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x78});
    check(!execute_vector_handler(m, segment(16, 2, false, 8, 3)),
          "segment load restarts the lane after the crossing field's page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x7856,
          "segment restart replays the prior field and assembles the crossing field");
}

CVMT_CASE(zicclsm_sv39_unit_segment_nonzero_vstart_cross_page_fault_mask_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b010, 0}; // lane 1 active; lane 2 masked.
    m.regs().x.st(3, sv39_va1 - 7); // lane 1 starts at 8FFD; field 1 crosses at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA0A0);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xB0B0);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xA1A1);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB1B1);
    set_vector_element(m.regs().v.reg, 8, 2, 16, 0xA2A2);
    set_vector_element(m.regs().v.reg, 9, 2, 16, 0xB2B2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x1122});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});

    const auto inst = segment(16, 2, false, 8, 3, false);
    const auto trap = execute_vector_handler(m, inst);
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "nonzero-vstart segment reports the missing page in the active lane's crossing field");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "segment fault preserves the active segment index and instruction PC");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA0A0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xB0B0 &&
              get_vector_element(m.regs().v.reg, 8, 2, 16) == 0xA2A2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 16) == 0xB2B2,
          "prestart and masked segments retain their destination values across the fault");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x44});
    check(!execute_vector_handler(m, inst),
          "unit segment restarts from nonzero vstart after mapping the crossing field");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "restarted unit segment clears vstart and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA0A0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xB0B0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0x4433 &&
              get_vector_element(m.regs().v.reg, 8, 2, 16) == 0xA2A2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 16) == 0xB2B2,
          "restart completes the active segment while preserving prestart and masked segments");
}

CVMT_CASE(zicclsm_sv39_unit_segment_store_field_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; each segment field is 16 bits.
    m.regs().v.csr.vl = 1;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // field 0 at 8FFD; field 1 starts at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0x1234);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xABCD);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

    auto trap = execute_vector_handler(m, segment(16, 2, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "segment store reports the missing second page inside a field");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                  0x1234 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                  0xCD,
          "store keeps the completed field and the mapped byte of the crossing field");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, segment(16, 2, true, 8, 3)),
          "segment store restarts after the crossing field's page is mapped");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                  0x1234 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                  0xCD &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xAB,
          "restart rewrites the faulting field and retires with both pages updated");
}

CVMT_CASE(zicclsm_sv39_unit_segment_store_nonzero_vstart_cross_page_fault_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b010, 0}; // lane 1 active; lanes 0 and 2 are skipped.
    m.regs().x.st(3, sv39_va1 - 7); // lane 1 field 0 at 8FFD; field 1 starts at 8FFF.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA0A0);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xB0B0);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xA1A1);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB1B1);
    set_vector_element(m.regs().v.reg, 8, 2, 16, 0xA2A2);
    set_vector_element(m.regs().v.reg, 9, 2, 16, 0xB2B2);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

    const auto inst = segment(16, 2, true, 8, 3, false);
    const auto trap = execute_vector_handler(m, inst);
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
          "nonzero-vstart segment store faults when the active lane's second field crosses VPN 9");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "segment store fault records lane 1 and leaves the instruction unretired");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value,
                      std::uint16_t{0xA1A1},
                      "segment store commits lane 1 field 0 before the later field faults");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0xB1},
                      "cross-page segment store commits the mapped byte of lane 1 field 1");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0xEE});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xE1}); // lane 2 field 0 sentinel.
    store_sv39_pa(m, sv39_data1 + 3, std::uint8_t{0xE3}); // lane 2 field 1 sentinel.
    check(!execute_vector_handler(m, inst),
          "segment store replays lane 1 after mapping its crossing field page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "segment store restart clears vstart and retires the instruction");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value == 0xA1A1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xB1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB1,
          "restart replays lane 1 field 0 and completes both bytes of field 1");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0xE1 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 3).value == 0xE3,
          "masked lane 2 remains untouched after the page is mapped and the instruction replays");
}

CVMT_CASE(zicclsm_sv39_indexed_access_cross_page_fault_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
    m.regs().v.csr.vl = 2;
    m.regs().x.st(3, sv39_va1 - 2); // Index 0 is mapped; index 1 crosses into VPN 9.
    set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 16, 1);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint16_t{0x1234});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xBBBB);

    auto trap = execute_vector_handler(m, indexed(16, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap),
          "unordered indexed load reports a fault on the second byte across an unmapped page");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xBBBB,
          "indexed load commits the prior lane and preserves the faulting lane for restart");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x56});
    check(!execute_vector_handler(m, indexed(16, false, 8, 3, 16)),
          "unordered indexed load resumes at vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5612,
          "indexed load restart assembles the cross-page element and retires");

    // Ordered indexed operations use the same cross-page element translation
    // while retaining their distinct instruction encoding and dispatch path.
    set_vector_element(m.regs().v.reg, 18, 0, 16, 0);
    set_vector_element(m.regs().v.reg, 18, 1, 16, 1);
    check(!execute_vector_handler(m, ordered_indexed(16, false, 12, 3, 18)),
          "ordered indexed load reads an element spanning two mapped pages");
    check(get_vector_element(m.regs().v.reg, 12, 1, 16) == 0x5612,
          "ordered indexed load assembles both bytes from their physical pages");

    set_vector_element(m.regs().v.reg, 20, 0, 16, 0xA1B2);
    set_vector_element(m.regs().v.reg, 20, 1, 16, 0xC3D4);
    check(!execute_vector_handler(m, indexed(16, true, 20, 3, 16)),
          "unordered indexed store writes an element spanning two mapped pages");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xD4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xC3,
          "indexed store writes cross-page bytes to the correct physical pages");

    set_vector_element(m.regs().v.reg, 22, 0, 16, 0xE5F6);
    set_vector_element(m.regs().v.reg, 22, 1, 16, 0x0718);
    check(!execute_vector_handler(m, ordered_indexed(16, true, 22, 3, 16)),
          "ordered indexed store writes an element spanning two mapped pages");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x18 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x07,
          "ordered indexed store writes cross-page bytes to the correct physical pages");
}

CVMT_CASE(zicclsm_sv39_indexed_store_cross_page_fault_and_restart) {
    for (const bool ordered : {false, true}) {
        vm64_zicclsm_sv39 m{0x40000};
        init_sv39_vector_machine(m, false); // VPN 8 is mapped; VPN 9 is missing.
        m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 0;
        m.regs().x.st(3, sv39_va1 - 6); // lane 0 at 8FFA; lane 1 starts at 8FFF.
        set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 16, 5);
        set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1B2);
        set_vector_element(m.regs().v.reg, 8, 1, 16, 0xC3D4);
        store_sv39_pa(m, sv39_data0 + 0xFFA, std::uint16_t{0xEEEE});
        store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});

        const auto inst = ordered ? ordered_indexed(16, true, 8, 3, 16)
                                  : indexed(16, true, 8, 3, 16);
        auto trap = execute_vector_handler(m, inst);
        check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
                  std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
                  std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
              ordered ? "ordered indexed store faults on the second byte across an unmapped page"
                      : "unordered indexed store faults on the second byte across an unmapped page");
        check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFA).value ==
                      0xA1B2 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                      0xD4,
              ordered ? "ordered indexed store preserves lane 0 and the first byte of faulting lane 1"
                      : "unordered indexed store preserves lane 0 and the first byte of faulting lane 1");

        set_sv39_page(m, 9, sv39_data1);
        check(!execute_vector_handler(m, inst),
              ordered ? "ordered indexed store restarts after mapping the missing page"
                      : "unordered indexed store restarts after mapping the missing page");
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFA).value ==
                      0xA1B2 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                      0xD4 &&
                  load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xC3,
              ordered ? "ordered indexed restart completes the crossing store and retires"
                      : "unordered indexed restart completes the crossing store and retires");
    }
}

CVMT_CASE(zicclsm_sv39_indexed_segment_field_cross_page_fault_restart_and_mask) {
    for (const bool ordered : {false, true}) {
        for (const bool store : {false, true}) {
            vm64_zicclsm_sv39 m{0x40000};
            init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 and VPN 10 missing.
            m.regs().v.csr.vtype = 1u << 3; // e16,m1; index EEW=16.
            m.regs().v.csr.vl = 3;
            m.regs().v.csr.vstart = 0;
            m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 targets VPN 10 but is masked.
            m.regs().x.st(3, sv39_va1 - 7); // lane 1 field 1 starts at 0x8FFF and crosses pages.
            set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
            set_vector_element(m.regs().v.reg, 16, 1, 16, 4);
            set_vector_element(m.regs().v.reg, 16, 2, 16, 0x2000);
            store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0x1122});
            store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0x3344});
            store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
            store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x77});
            if (store) {
                set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA1A2);
                set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA3A4);
                set_vector_element(m.regs().v.reg, 8, 1, 16, 0xB1B2);
                set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB3B4);
                store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0xEEEE});
                store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xEE});
            } else {
                set_vector_element(m.regs().v.reg, 8, 0, 16, 0xCCCC);
                set_vector_element(m.regs().v.reg, 9, 0, 16, 0xDDDD);
                set_vector_element(m.regs().v.reg, 8, 1, 16, 0xEEEE);
                set_vector_element(m.regs().v.reg, 9, 1, 16, 0xFFFF);
            }

            const auto inst = indexed_segment(16, 2, store, ordered, 8, 3, 16, false);
            auto trap = execute_vector_handler(m, inst);
            check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
                      std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1,
                  store ? "indexed segment store faults on the second page of a field"
                        : "indexed segment load faults on the second page of a field");
            check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
                  store ? "indexed segment store records the faulting lane and keeps PC"
                        : "indexed segment load records the faulting lane and keeps PC");
            if (store) {
                const auto lane0_field0 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFF9).value;
                const auto lane0_field1 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFB).value;
                const auto lane1_field0 = load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value;
                const auto lane1_field1_low = load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value;
                check(lane0_field0 == 0xA1A2 && lane0_field1 == 0xA3A4 &&
                          lane1_field0 == 0xB1B2 && lane1_field1_low == 0xB4,
                      std::format("ordered={} store partial values {:04x} {:04x} {:04x} {:02x}",
                                  ordered, lane0_field0, lane0_field1, lane1_field0, lane1_field1_low));
            } else {
                check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
                          get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344 &&
                          get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5566 &&
                          get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
                      "indexed segment load commits earlier fields and preserves the faulting field");
            }

            set_sv39_page(m, 9, sv39_data1);
            store_sv39_pa(m, sv39_data1, static_cast<std::uint8_t>(store ? 0xB4 : 0x88));
            store_sv39_pa(m, sv39_data1 + 1, static_cast<std::uint8_t>(store ? 0xB3 : 0x99));
            check(!execute_vector_handler(m, inst),
                  store ? "indexed segment store restarts after mapping the crossing field"
                        : "indexed segment load restarts after mapping the crossing field");
            check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
                  store ? "indexed segment store restart clears vstart and retires"
                        : "indexed segment load restart clears vstart and retires");
            if (store) {
                check(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data0 + 0xFFD).value ==
                          0xB1B2 &&
                          load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value ==
                          0xB4 &&
                          load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0xB3,
                      "indexed segment store replays the faulting lane across both pages");
            } else {
                check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
                          get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344 &&
                          get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5566 &&
                          get_vector_element(m.regs().v.reg, 9, 1, 16) == 0x8877,
                      "indexed segment load replays the whole faulting lane across both pages");
            }
            check(m.mem().template load_phys<std::uint64_t>(
                      sv39_l0 + 10 * sizeof(std::uint64_t)).value == 0,
                  "masked indexed segment lane remains unmapped through fault and restart");
        }
    }
}

CVMT_CASE(zicclsm_sv39_vector_cross_page_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, true);

    m.regs().v.csr.vtype = 1u << 3; // e16,m1
    m.regs().v.csr.vl = 3;
    m.regs().x.st(3, sv39_va1 - 1); // first e16 element itself crosses pages
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    store_sv39_pa(m, sv39_data1 + 1, std::uint16_t{0x5678});
    store_sv39_pa(m, sv39_data1 + 3, std::uint16_t{0x9ABC});
    check(!execute_vector_handler(m, vle16(8, 3)),
          "Zicclsm vector e16 load crosses a translated Sv39 page boundary");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "cross-page e16 load assembles bytes from both physical pages");
    m.regs().x.st(3, sv39_va1 - 1);
    check(!execute_vector_handler(m, vse16(8, 3)),
          "Zicclsm vector e16 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x34 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x12 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data1 + 1).value == 0x5678,
          "cross-page e16 store writes through both translated pages");

    m.regs().v.csr.vtype = 2u << 3; // e32,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3); // first e32 element crosses the page boundary
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0xEF});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xCD});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xAB});
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x78});
    store_sv39_pa(m, sv39_data1 + 1, std::uint32_t{0x12345678});
    check(!execute_vector_handler(m, vle32(12, 3)),
          "Zicclsm vector e32 load crosses a translated Sv39 page boundary");
    check(get_byte(m.regs().v.reg, 12, 0) == 0xEF && get_byte(m.regs().v.reg, 12, 1) == 0xCD &&
              get_byte(m.regs().v.reg, 12, 2) == 0xAB && get_byte(m.regs().v.reg, 12, 3) == 0x78,
          "cross-page e32 load assembles bytes from both physical pages");
    m.regs().x.st(3, sv39_va1 - 3);
    check(!execute_vector_handler(m, vse32(12, 3)),
          "Zicclsm vector e32 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFD).value == 0xEF &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0xCD &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0xAB &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x78,
          "cross-page e32 store writes each byte to the correct physical page");

    m.regs().v.csr.vtype = 3u << 3; // e64,m1
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 7); // first e64 element crosses with one byte in VPN 9
    for (unsigned i = 0; i < 7; ++i)
        store_sv39_pa(m, sv39_data0 + 0xFF9 + i, static_cast<std::uint8_t>(i + 1));
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x08});
    store_sv39_pa(m, sv39_data1 + 1, std::uint64_t{0x1122334455667788ull});
    check(!execute_vector_handler(m, vle64(16, 3)),
          "Zicclsm vector e64 load crosses a translated Sv39 page boundary");
    const auto vector_u64 = [&](unsigned index) {
        std::uint64_t value = 0;
        for (unsigned byte = 0; byte < 8; ++byte)
            value |= static_cast<std::uint64_t>(get_byte(m.regs().v.reg, 16, index * 8 + byte))
                     << (byte * 8);
        return value;
    };
    check(vector_u64(0) == 0x0807060504030201ull &&
              vector_u64(1) == 0x1122334455667788ull,
          "cross-page e64 load assembles both elements from their translated pages");
    m.regs().x.st(3, sv39_va1 - 7);
    check(!execute_vector_handler(m, vse64(16, 3)),
          "Zicclsm vector e64 store crosses a translated Sv39 page boundary");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 7 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 8 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint64_t>(m, sv39_data1 + 1).value ==
                  0x1122334455667788ull,
          "cross-page e64 store writes both elements through the page mapping");

    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 1u << 3;
    m.regs().v.csr.vl = 4;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 4); // elements 0-1 mapped; element 2 faults on VPN 9
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint16_t{0x1234});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint16_t{0x5678});
    auto trap = execute_vector_handler(m, vle16(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap),
          "vector load returns the page fault at the first missing element");
    if (trap && std::holds_alternative<cvm2::page_fault>(*trap)) {
        const auto& fault = std::get<cvm2::page_fault>(*trap);
        check(fault.kind == cvm2::page_fault::access::load && fault.vaddr == sv39_va1,
              "vector page fault reports load access and exact faulting VA");
    }
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "vector page fault records vstart and leaves PC at the faulting instruction");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "elements before the page fault remain committed");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint16_t{0x9ABC});
    store_sv39_pa(m, sv39_data1 + 2, std::uint16_t{0xDEF0});
    check(!execute_vector_handler(m, vle16(8, 3)),
          "vector load restarts at the saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 4) == 0xBC && get_byte(m.regs().v.reg, 8, 5) == 0x9A &&
              get_byte(m.regs().v.reg, 8, 6) == 0xF0 && get_byte(m.regs().v.reg, 8, 7) == 0xDE,
          "restarted vector load completes remaining elements and retires");
}

CVMT_CASE(sv39_vlm_vsm_fault_and_restart_across_page_boundary) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 0; // e8,m1; vlm/vsm use packed bytes.
    m.regs().v.csr.vl = 24; // three packed bytes, with the last two on unmapped VPN 9.
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xA5});
    check(!m.mem().template store_phys<std::uint32_t>(code, vlm(8, 3)),
          "Sv39 vlm instruction is installed physically");
    auto trap = execute_vector_handler(m, vlm(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vlm page fault reports the first missing packed byte and restart index");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA5,
          "vlm retains packed bytes before the page fault");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x5A});
    store_sv39_pa(m, sv39_data1 + 1, std::uint8_t{0xC3});
    check(!execute_vector_handler(m, vlm(8, 3)),
          "vlm restarts at saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xA5 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              get_byte(m.regs().v.reg, 8, 2) == 0xC3,
          "vlm restart completes remaining packed bytes and preserves the first byte");

    init_sv39_vector_machine(m, false);
    m.regs().v.csr.vtype = 0;
    m.regs().v.csr.vl = 24;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x11);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x22);
    set_vector_element(m.regs().v.reg, 8, 2, 8, 0x33);
    check(!m.mem().template store_phys<std::uint32_t>(code, vsm(8, 3)),
          "Sv39 vsm instruction is installed physically");
    trap = execute_vector_handler(m, vsm(8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vsm page fault reports the first missing packed byte and restart index");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x11,
          "vsm retains packed bytes stored before the page fault");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, vsm(8, 3)),
          "vsm restarts at saved vstart after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x22 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0x33,
          "vsm restart completes remaining packed bytes in address order");
}

CVMT_CASE(sv39_whole_register_nonzero_vstart_cross_page_element_fault_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().x.st(3, sv39_va1 - 10); // Lane 2 starts at VA1-2 and crosses into VPN 9.
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A00000u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0xD4});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0xC3});

    auto trap = execute_vector_handler(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load reports the second-page fault VA at nonzero vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xA0A00000u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xA0A00001u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u,
          "cross-page load fault preserves prestart lanes and does not partially write its element");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint16_t{0xB2A1});
    check(!execute_vector_handler(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts the cross-page element after mapping its second page");
    check(m.regs().v.csr.vstart == 0 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xA0A00000u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xA0A00001u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xB2A1C3D4u,
          "restarted cross-page load preserves prestart lanes and assembles the full element");

    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 10);
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0x11223340u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x55});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x66});
    store_sv39_pa(m, sv39_data1, std::uint16_t{0x8877});

    trap = execute_vector_handler(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store reports the second-page fault VA at nonzero vstart");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value,
                      std::uint8_t{0x42}, "cross-page store commits the first byte before the page fault");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value,
                      std::uint8_t{0x33}, "cross-page store commits the second byte before the page fault");
    cvm2test::check_eq(load_sv39_pa<vm64_zicclsm_sv39, std::uint16_t>(m, sv39_data1).value,
                      std::uint16_t{0x8877}, "cross-page store preserves mapped second-page bytes");

    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts the cross-page element after mapping its second page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFE).value == 0x42 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data0 + 0xFFF).value == 0x33 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1).value == 0x22 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint8_t>(m, sv39_data1 + 1).value == 0x11,
          "restarted cross-page store writes every byte of the element and retires");
}

CVMT_CASE(sv39_whole_register_fault_and_restart_across_page_boundary) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 8); // EEW=32: elements 0-1 mapped; element 2 faults.
    for (unsigned i = 0; i < 4; ++i)
        set_vector_element(m.regs().v.reg, 8, i, 32, 0xA0A00000u + i);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0x11223344u});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0x55667788u});

    auto trap = execute_vector_handler(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::load &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load page fault records the first missing element for restart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xA0A00003u,
          "whole-register load commits mapped elements and preserves the faulting tail");
    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint32_t{0x99AABBCCu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xDDEEFF00u});
    check(!execute_vector_handler(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0x99AABBCCu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xDDEEFF00u,
          "whole-register load restart preserves prior elements and completes the tail");

    init_sv39_vector_machine(m, false);
    m.regs().x.st(3, sv39_va1 - 8);
    for (unsigned i = 0; i < 4; ++i)
        set_vector_element(m.regs().v.reg, 8, i, 32, 0x10203040u + i);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0});
    store_sv39_pa(m, sv39_data1, std::uint32_t{0xDEADBEEFu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xCAFEBABEu});
    trap = execute_vector_handler(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::page_fault>(*trap) &&
              std::get<cvm2::page_fault>(*trap).kind == cvm2::page_fault::access::store &&
              std::get<cvm2::page_fault>(*trap).vaddr == sv39_va1 &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store page fault records the first missing element for restart");
    check(load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data0 + 0xFF8).value ==
              0x10203040u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data0 + 0xFFC).value ==
              0x10203041u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1).value ==
              0xDEADBEEFu &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1 + 4).value ==
              0xCAFEBABEu,
          "whole-register store commits mapped elements and leaves the unmapped tail untouched");
    set_sv39_page(m, 9, sv39_data1);
    check(!execute_vector_handler(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts after mapping the missing page");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1).value ==
                  0x10203042u &&
              load_sv39_pa<vm64_zicclsm_sv39, std::uint32_t>(m, sv39_data1 + 4).value ==
                  0x10203043u,
          "whole-register store restart writes the remaining elements and retires");
}

CVMT_CASE(sv39_whole_register_load_trap_csrs_and_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().x.st(3, sv39_va1 - 8); // vl1re32: elements 0-1 mapped; element 2 faults.
    m.regs().v.csr.vstart = 0;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A00000u + lane);
    store_sv39_pa(m, sv39_data0 + 0xFF8, std::uint32_t{0x11223344u});
    store_sv39_pa(m, sv39_data0 + 0xFFC, std::uint32_t{0x55667788u});
    check(!m.mem().template store_phys<std::uint32_t>(
              code, whole_register(32, 1, false, 8, 3)),
          "whole-register load instruction is installed physically for trap test");
    m.regs().csr.write(cvm2::detail::reg::csr_addr::mtvec, code + 0x100);
    m.regs().pc = code;

    check(!m.step(), "whole-register page fault is delivered through m.step");
    std::uint64_t mcause = 0, mtval = 0, mepc = 0;
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mcause, mcause);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mtval, mtval);
    m.regs().csr.read(cvm2::detail::reg::csr_addr::mepc, mepc);
    check(mcause == 13 && mtval == sv39_va1 && mepc == code &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 0x100 &&
              m.regs().v.csr.vstart == 2,
          "whole-register trap reports cause, exact mtval, mepc, handler PC, and vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA0A00002u,
          "whole-register trap preserves completed writes and the faulting element");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint32_t{0x99AABBCCu});
    store_sv39_pa(m, sv39_data1 + 4, std::uint32_t{0xDDEEFF00u});
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "whole-register retry restores MPRV supervisor translation");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code; // Resume the faulting instruction as a trap handler would via mepc.
    check(!m.step(), "whole-register load restarts through m.step after mapping the page");
    check(m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0x99AABBCCu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xDDEEFF00u,
          "whole-register trap retry clears vstart and completes the remaining elements");
}

CVMT_CASE(zicclsm_sv39_fault_only_first_cross_page_element_restart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VPN 8 mapped; VPN 9 initially missing.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1, undisturbed tail.
    m.regs().v.csr.vl = 2;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 1); // element zero crosses into the missing page.
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA55A);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0x5AA5);
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x34});
    const auto inst = vleff(16, 8, 3);

    const auto first_fault = execute_vector_handler(m, inst);
    check(first_fault && std::holds_alternative<cvm2::page_fault>(*first_fault),
          "fault-only-first element-zero cross-page fault is not suppressed");
    if (first_fault && std::holds_alternative<cvm2::page_fault>(*first_fault)) {
        const auto& fault = std::get<cvm2::page_fault>(*first_fault);
        check(fault.kind == cvm2::page_fault::access::load && fault.vaddr == sv39_va1,
              "fault-only-first reports the missing second byte of element zero");
    }
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA55A,
          "faulting FOF element remains wholly undisturbed and restartable");

    set_sv39_page(m, 9, sv39_data1);
    store_sv39_pa(m, sv39_data1, std::uint8_t{0x12});
    store_sv39_pa(m, sv39_data1 + 1, std::uint16_t{0x5678});
    check(!execute_vector_handler(m, inst),
          "fault-only-first cross-page element restarts after mapping its second page");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1234 &&
              get_vector_element(m.regs().v.reg, 8, 1, 16) == 0x5678,
          "FOF restart commits both complete elements and retires");

    // Unmap VPN 9 again. Element zero is fully mapped; element one straddles
    // the page boundary and its later fault must be suppressed by FOF.
    check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
          "second FOF cross-page mapping is removed");
    m.mem().bump_version();
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, sv39_va1 - 3);
    for (unsigned lane = 0; lane < 3; ++lane)
        set_vector_element(m.regs().v.reg, 12, lane, 16, 0xA5A5);
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint8_t{0x11});
    store_sv39_pa(m, sv39_data0 + 0xFFE, std::uint8_t{0x22});
    store_sv39_pa(m, sv39_data0 + 0xFFF, std::uint8_t{0x33});
    m.regs().pc = code;
    check(!execute_vector_handler(m, vleff(16, 12, 3)),
          "later FOF cross-page element fault is suppressed");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 12, 0, 16) == 0x2211 &&
              get_vector_element(m.regs().v.reg, 12, 1, 16) == 0xA5A5,
          "suppressed cross-page fault truncates vl without partially writing the faulting element");
}

CVMT_CASE(zicclsm_sv39_segment_fof_e16_field_cross_page_fault_is_suppressed) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VA page 0x8000 is mapped; 0x9000 is not.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 0;
    m.regs().x.st(3, 0x8FF9);
    store_sv39_pa(m, sv39_data0 + 0xFF9, std::uint16_t{0x1122}); // lane 0, field 0
    store_sv39_pa(m, sv39_data0 + 0xFFB, std::uint16_t{0x3344}); // lane 0, field 1
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566}); // lane 1, field 0
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA001);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA002);
    set_vector_element(m.regs().v.reg, 8, 1, 16, 0xB001);
    set_vector_element(m.regs().v.reg, 9, 1, 16, 0xB002);
    check(!m.mem().template store_phys<std::uint32_t>(
              code, segment_ff(16, 2, 8, 3)),
          "Sv39 e16 segment FOF instruction is installed physically");
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "MPRV selects supervisor translation for the e16 segment FOF");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "Sv39 page fault in a later e16 segment is suppressed by FOF");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "cross-page field fault trims vl to its lane and retires the segment FOF");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0x1122 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0x3344,
          "fields completed before the cross-page fault remain loaded");
    // Lane 1 field writeback is intentionally unspecified when its segment faults.
}

CVMT_CASE(zicclsm_sv39_segment_fof_e16_cross_page_fault_after_vstart) {
    vm64_zicclsm_sv39 m{0x40000};
    init_sv39_vector_machine(m, false); // VA 0x8000 is mapped; VA 0x9000 is not.
    m.regs().v.csr.vtype = 1u << 3; // e16,m1; vma=0, vta=0.
    m.regs().v.csr.vl = 3;
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0010u, 0}; // Restarted lane 1 is active.
    m.regs().x.st(3, 0x8FF9); // Lane 1 field 1 begins at 0x8FFF and crosses the page.
    store_sv39_pa(m, sv39_data0 + 0xFFD, std::uint16_t{0x5566});
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xA001);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xA002);
    check(!m.mem().template store_phys<std::uint32_t>(
              code, segment_ff(16, 2, 8, 3, false)),
          "Sv39 restarted e16 segment FOF instruction is installed physically");
    check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
          "MPRV selects supervisor translation for restarted e16 segment FOF");
    cvm2::detail::deliver::sync(m.regs(), m.mem());
    m.regs().pc = code;

    check(!m.step(), "cross-page field fault at restarted segment lane one is suppressed");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              static_cast<std::uint64_t>(m.regs().pc) == code + 4,
          "restarted segment FOF trims vl to architectural lane one and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xA001 &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xA002,
          "restarted segment FOF preserves prestart lane fields");
    // Lane 1 field writes are unspecified when the segment faults.
}
