#include "vector_memory_common.hpp"

CVMT_CASE(vector_whole_register_load_store_all_counts_and_widths) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned bytes = eew / 8u;
        for (const unsigned nregs : {1u, 2u, 4u, 8u}) {
            const unsigned base_reg = 8;
            const unsigned elements_per_reg = cvm2::detail::reg::vector_vlen_bits / eew;
            const unsigned elements = nregs * elements_per_reg;
            configure(m, 1u << 31, 0); // Whole-register memory ignores vill and vl.
            m.regs().v.csr.vstart = 0;
            m.regs().x.st(3, 0x2200);
            for (unsigned i = 0; i < elements; ++i) {
                const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
                set_vector_element(m.regs().v.reg, base_reg + i / elements_per_reg,
                                   i % elements_per_reg, eew, value);
            }
            check(!execute(m, whole_register(eew, nregs, true, base_reg, 3)),
                  "whole-register store accepts every legal count and EEW");
            for (unsigned i = 0; i < elements; ++i) {
                const auto stored = eew == 8 ? m.mem().template load<std::uint8_t>(0x2200 + i * bytes).value :
                    eew == 16 ? m.mem().template load<std::uint16_t>(0x2200 + i * bytes).value :
                    eew == 32 ? m.mem().template load<std::uint32_t>(0x2200 + i * bytes).value :
                                m.mem().template load<std::uint64_t>(0x2200 + i * bytes).value;
                const auto expected = eew == 8 ? (0x80u + i) & 0xFFu :
                    eew == 16 ? (0x7080u + i * 0x0101u) & 0xFFFFu :
                    eew == 32 ? (0x50607080u + i * 0x01010101u) & 0xFFFFFFFFu :
                                0x1020304050607080ull + i * 0x0101010101010101ull;
                check(stored == expected,
                      "whole-register store writes consecutive register-group bytes");
            }
            for (unsigned r = base_reg; r < base_reg + nregs; ++r)
                for (unsigned lane = 0; lane < elements_per_reg; ++lane)
                    set_vector_element(m.regs().v.reg, r, lane, eew, 0);
            check(!execute(m, whole_register(eew, nregs, false, base_reg, 3)),
                  "whole-register load accepts every legal count and EEW");
            for (unsigned i = 0; i < elements; ++i) {
                const auto expected = eew == 8 ? (0x80u + i) & 0xFFu :
                    eew == 16 ? (0x7080u + i * 0x0101u) & 0xFFFFu :
                    eew == 32 ? (0x50607080u + i * 0x01010101u) & 0xFFFFFFFFu :
                                0x1020304050607080ull + i * 0x0101010101010101ull;
                check(get_vector_element(m.regs().v.reg, base_reg + i / elements_per_reg,
                                         i % elements_per_reg, eew) == expected,
                      "whole-register load fills consecutive register-group elements");
            }
        }
    }
}

CVMT_CASE(vector_whole_register_alignment_encoding_and_fault_restart) {
    vm64 m{0x4000};
    configure(m, 1u << 31, 0);
    m.regs().x.st(3, 0x2200);
    auto trap = execute(m, whole_register(32, 2, false, 1, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects a register group misaligned to its count");
    trap = execute(m, whole_register(32, 3, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects a non-power-of-two register count");
    trap = execute(m, whole_register(32, 1, false, 8, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load requires vm=1");
    trap = execute(m, whole_register(32, 1, false, 8, 3, true, 9));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "whole-register load rejects reserved lumop");
    // EVL=4 for one 128-bit register at EEW=32. vstart >= EVL is reserved
    // by the current spec; this checks the implementation's existing no-op behavior.
    m.regs().v.csr.vstart = 4;
    m.regs().x.st(3, 0x4000); // Invalid address proves the body is skipped.
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xCAFEBABEu);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load with vstart at EVL completes as a no-op");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xCAFEBABEu,
          "whole-register no-op resets vstart without touching the register group");
    m.regs().v.csr.vstart = 4;
    m.regs().x.st(3, 0x4000); // A store must not attempt this invalid address.
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xDEADBEEFu);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store with vstart at EVL completes as a no-op");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "whole-register store no-op resets vstart without a memory fault");

    // EVL-1 is the final element that can transfer for this encoding.
    m.regs().v.csr.vstart = 3;
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xCAFEBABEu);
    m.mem().template store<std::uint32_t>(0x220C, 0x13579BDFu);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load resumes at the last legal element");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xCAFEBABEu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0x13579BDFu,
          "whole-register restart preserves prestart elements and loads the final element");

    m.regs().v.csr.vstart = 3;
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 3, 32, 0x2468ACE0u);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store resumes at the last legal element");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              m.mem().template load<std::uint32_t>(0x220C).value == 0x2468ACE0u,
          "whole-register restart stores the final element and retires");

    m.regs().x.st(3, 0x3FF8);
    m.mem().template store<std::uint32_t>(0x3FF8, 0x11223344u);
    m.mem().template store<std::uint32_t>(0x3FFC, 0x55667788u);
    set_vector_element(m.regs().v.reg, 8, 0, 32, 0xA0A0A0A0u);
    set_vector_element(m.regs().v.reg, 8, 1, 32, 0xB0B0B0B0u);
    trap = execute(m, whole_register(32, 1, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register load records the failing element for restart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u,
          "whole-register load preserves completed elements before a fault");
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint32_t>(0x2508, 0xAABBCCDDu);
    m.mem().template store<std::uint32_t>(0x250C, 0xEEFF0011u);
    check(!execute(m, whole_register(32, 1, false, 8, 3)),
          "whole-register load restarts at vstart after memory repair");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x55667788u &&
              get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xAABBCCDDu &&
              get_vector_element(m.regs().v.reg, 8, 3, 32) == 0xEEFF0011u,
          "whole-register restart preserves earlier data and completes the remaining elements");

    m.regs().x.st(3, 0x3FF8);
    for (unsigned lane = 0; lane < 4; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 32, 0xA0A0A000u + lane);
    trap = execute(m, whole_register(32, 1, true, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "whole-register store records the failing element for restart");
    check(m.mem().template load<std::uint32_t>(0x3FF8).value == 0xA0A0A000u &&
              m.mem().template load<std::uint32_t>(0x3FFC).value == 0xA0A0A001u,
          "whole-register store commits completed elements before a fault");
    m.regs().x.st(3, 0x2500);
    check(!execute(m, whole_register(32, 1, true, 8, 3)),
          "whole-register store restarts at saved vstart after memory repair");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              m.mem().template load<std::uint32_t>(0x2508).value == 0xA0A0A002u &&
              m.mem().template load<std::uint32_t>(0x250C).value == 0xA0A0A003u,
          "whole-register store restart writes only remaining elements and retires");
}

CVMT_CASE(vector_fault_only_first_widths_success_mask_and_tail) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew_code << 3, 3);
        m.regs().x.st(3, 0x2200);
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i;
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2200 + i, value);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2200 + 2 * i, value);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2200 + 4 * i, value);
            else m.mem().template store<std::uint64_t>(0x2200 + 8 * i, value);
        }
        check(!execute(m, vleff(eew, 8, 3)), "fault-only-first load succeeds for every EEW");
        check(m.regs().v.csr.vl == 3 && m.regs().v.csr.vstart == 0,
              "successful fault-only-first load preserves vl and clears vstart");
        check(get_vector_element(m.regs().v.reg, 8, 2, eew) ==
                  ((0x1020304050607080ull + 2) & (eew == 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << eew) - 1))),
              "fault-only-first load writes each selected-width element");
    }

    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1, vta/vma agnostic
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    m.regs().v.reg[0] = {0b0001, 0}; // lanes 1-3 masked, lane 4 is the first inaccessible address
    for (unsigned i = 0; i < 16; ++i) set_byte(m.regs().v.reg, 8, i, 0xCC);
    check(!execute(m, vleff(8, 8, 3, false)),
          "masked-off inaccessible lanes do not access memory or fault");
    check(m.regs().v.csr.vl == 4 && get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "successful masked load applies vma and retains original vl");
    check(get_byte(m.regs().v.reg, 8, 4) == 0xFF,
          "vta marks the original tail agnostic after successful load");
}

CVMT_CASE(vector_fault_only_first_element_zero_fault_preserves_vl) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 3); // e8,m1, vta=1, original vl=3.
    m.regs().x.st(3, 0x4000); // Element zero is outside RAM.
    set_byte(m.regs().v.reg, 8, 0, 0xA5);

    const auto trap = execute(m, vleff(8, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "fault-only-first load traps when architectural element zero faults");
    check(m.regs().v.csr.vl == 3 && m.regs().v.csr.vstart == 0 && m.regs().pc == code,
          "element-zero fault preserves vl and vstart and leaves the instruction unretired");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA5,
          "element-zero fault leaves the destination element unchanged");
}

CVMT_CASE(vector_fault_only_first_vstart_at_or_past_vl_skips_access) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 2u); // e8,m1, vta=1; no body elements at vstart=vl.
    m.regs().x.st(3, 0x5000); // Any attempted load must fault.
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 16; ++lane)
        set_byte(m.regs().v.reg, 8, lane, 0x40u + lane);

    check(!execute(m, vleff(8, 8, 3)),
          "fault-only-first load with vstart equal to vl skips memory access");
    bool unchanged = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        unchanged = unchanged && get_byte(m.regs().v.reg, 8, lane) == 0x40u + lane;
    check(unchanged && m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 &&
          m.regs().pc == code + 4,
          "empty fault-only-first load preserves the whole destination and retires");
}

CVMT_CASE(vector_fault_only_first_vstart_greater_than_vl_is_noop) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 2u); // e8,m1, vta=1; vstart=3 remains below VLMAX=16.
    m.regs().x.st(3, 0x5000); // Invalid base: any attempted access must fault.
    for (unsigned lane = 0; lane < 16; ++lane)
        set_byte(m.regs().v.reg, 8, lane, 0x40u + lane);
    m.regs().v.csr.vstart = 3;

    check(!execute(m, vleff(8, 8, 3)),
          "scalar fault-only-first load with vstart greater than vl performs no access");
    bool unchanged = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        unchanged = unchanged && get_byte(m.regs().v.reg, 8, lane) == 0x40u + lane;
    check(unchanged, "fault-only-first no-op preserves destination data, including tail");
    check(m.regs().v.csr.vstart == 0 && m.regs().v.csr.vl == 2 && m.regs().pc == code + 4,
          "fault-only-first no-op clears vstart, preserves vl, and advances PC");
}

CVMT_CASE(vector_fault_only_first_fault_suppression_vstart_and_gating) {
    vm64 m{0x4000};
    configure(m, 1u << 6, 4); // e8,m1, vta=1
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x11);
    m.regs().v.reg[0] = {0b0101, 0}; // lane 1 inactive; lane 2 faults
    set_byte(m.regs().v.reg, 8, 0, 0xAA);
    set_byte(m.regs().v.reg, 8, 1, 0xBB);
    auto trap = execute(m, vleff(8, 8, 3, false));
    check(!trap, "fault after element index zero is suppressed");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "suppressed fault trims vl to fault index, clears vstart, and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xBB,
          "completed element commits while masked destination remains undisturbed");
    check(get_byte(m.regs().v.reg, 8, 2) == 0xFF &&
              get_byte(m.regs().v.reg, 8, 3) == 0xFF,
          "after vl trims to fault index, vta applies from the new vl");

    configure(m, 0, 3);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.reg[0] = {0b110, 0}; // first active lane is index 1 and faults
    trap = execute(m, vleff(8, 9, 3, false));
    check(!trap && m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0,
          "fault on the first active lane is suppressed when its element index is nonzero");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.csr.vstart = 1;
    trap = execute(m, vleff(8, 10, 3));
    check(!trap && m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "fault at a nonzero restarted element is suppressed and retires");

    configure(m, 0, 1);
    m.regs().x.st(3, 0x4000);
    set_byte(m.regs().v.reg, 11, 0, 0xA5);
    trap = execute(m, vleff(8, 11, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code,
          "fault at architectural element zero traps and leaves instruction unretired");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x5A);
    check(!execute(m, vleff(8, 11, 3)) && get_byte(m.regs().v.reg, 11, 0) == 0x5A,
          "element-zero fault can be restarted after repairing the mapping");

    configure(m, 0, 1);
    m.regs().v.csr.vtype = std::uint64_t{1} << 63;
    trap = execute(m, vleff(8, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first rejects vill vtype");
    configure(m, 0, 1);
    trap = execute(m, vleff(64, 9, 3)); // e8,m1 gives EMUL=8; vd=9 is misaligned
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first validates EEW-derived EMUL alignment");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, vleff(8, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "fault-only-first encoding is illegal when V is disabled");
}

CVMT_CASE(vector_fault_only_first_masked_vstart_fault_trims_vl_precisely) {
    vm64 m{0x4000};
    configure(m, 1u << 7, 4); // e8,m1; vma=1, vta=0.
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1101u, 0}; // lane 1 masked; lanes 2 and 3 active.
    m.regs().x.st(3, 0x3FFE); // lane 2 faults at 0x4000.
    for (unsigned lane = 0; lane < 4; ++lane)
        set_byte(m.regs().v.reg, 8, lane, static_cast<std::uint8_t>(0xA0u + lane));

    check(!execute(m, vleff(8, 8, 3, false)),
          "fault after nonzero vstart is suppressed even when vstart lane is masked");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "suppressed fault trims vl to the active fault index and retires");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "prestart lane is preserved and masked vstart lane follows vma");
    check(get_byte(m.regs().v.reg, 8, 2) == 0xA2 &&
              get_byte(m.regs().v.reg, 8, 3) == 0xA3,
          "faulting body lane and tail remain undisturbed with vta clear");
}

CVMT_CASE(vlm_vsm_packed_mask_bytes_and_tail_agnostic) {
    vm64 m{0x4000};
    configure(m, 0, 17); // e8,m1; packed-mask length is ceil(17/8)=3 bytes.
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint8_t>(0x2200, 0x81);
    m.mem().template store<std::uint8_t>(0x2201, 0x42);
    m.mem().template store<std::uint8_t>(0x2202, 0xA5);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 0, i, 0x11);

    check(!execute(m, vlm(0, 3)), "vlm loads packed bytes into v0");
    check(get_byte(m.regs().v.reg, 0, 0) == 0x81 &&
              get_byte(m.regs().v.reg, 0, 1) == 0x42 &&
              get_byte(m.regs().v.reg, 0, 2) == 0xA5,
          "vlm copies ceil(vl/8) bytes in increasing address order");
    check(get_byte(m.regs().v.reg, 0, 3) == 0xFF &&
              get_byte(m.regs().v.reg, 0, 15) == 0xFF,
          "vlm tail bytes are agnostic even when vta is clear");

    set_byte(m.regs().v.reg, 0, 0, 0xD3);
    set_byte(m.regs().v.reg, 0, 1, 0x6C);
    set_byte(m.regs().v.reg, 0, 2, 0xF0);
    check(!execute(m, vsm(0, 3)), "vsm stores packed bytes from v0");
    check(m.mem().template load<std::uint8_t>(0x2200).value == 0xD3 &&
              m.mem().template load<std::uint8_t>(0x2201).value == 0x6C &&
              m.mem().template load<std::uint8_t>(0x2202).value == 0xF0,
          "vsm preserves packed mask byte order and contents");
}

CVMT_CASE(vlm_vsm_non_byte_aligned_vl_stops_at_packed_length) {
    vm64 m{0x4000};
    configure(m, 0, 9); // e8,m1, vta=0; ceil(vl/8) is two bytes.
    m.regs().x.st(3, 0x3FFE); // Exactly two bytes remain in RAM.
    m.mem().template store<std::uint8_t>(0x3FFE, 0x96);
    m.mem().template store<std::uint8_t>(0x3FFF, 0xA5);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 9, i, 0x11);

    check(!execute(m, vlm(9, 3)), "vlm with vl=9 reads exactly two packed bytes");
    check(get_byte(m.regs().v.reg, 9, 0) == 0x96 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xA5,
          "vlm preserves all bits of the final partially used packed byte");
    check(get_byte(m.regs().v.reg, 9, 2) == 0xFF &&
              get_byte(m.regs().v.reg, 9, 15) == 0xFF,
          "vlm makes bytes after ceil(vl/8) agnostic even when vta is clear");

    set_byte(m.regs().v.reg, 9, 0, 0x35);
    set_byte(m.regs().v.reg, 9, 1, 0x6A);
    check(!execute(m, vsm(9, 3)), "vsm with vl=9 writes exactly two packed bytes");
    check(m.mem().template load<std::uint8_t>(0x3FFE).value == 0x35 &&
              m.mem().template load<std::uint8_t>(0x3FFF).value == 0x6A,
          "vsm stores the complete final partially used packed byte");
}

CVMT_CASE(vlm_vsm_vstart_fault_restart_and_disabled_gate) {
    vm64 m{0x4000};
    configure(m, 0, 24); // three packed bytes
    m.regs().x.st(3, 0x3FFF);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x19);
    m.regs().v.csr.vstart = 1;
    set_byte(m.regs().v.reg, 9, 0, 0xAA);
    auto trap = execute(m, vlm(9, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "vlm reports a fault at the first unavailable packed byte");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code &&
              get_byte(m.regs().v.reg, 9, 0) == 0xAA,
          "vlm fault records byte-index vstart and preserves earlier state");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2401, 0x27);
    m.mem().template store<std::uint8_t>(0x2402, 0x38);
    check(!execute(m, vlm(9, 3)), "vlm restarts from the faulting byte");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xAA &&
              get_byte(m.regs().v.reg, 9, 1) == 0x27 &&
              get_byte(m.regs().v.reg, 9, 2) == 0x38 &&
              m.regs().v.csr.vstart == 0,
          "vlm restart preserves prestart bytes and completes remaining bytes");

    configure(m, 0, 16);
    m.regs().x.st(3, 0x3FFF);
    set_byte(m.regs().v.reg, 10, 0, 0x51);
    set_byte(m.regs().v.reg, 10, 1, 0x62);
    trap = execute(m, vsm(10, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "vsm fault records the failing byte and leaves PC unchanged");
    m.regs().x.st(3, 0x2500);
    check(!execute(m, vsm(10, 3)), "vsm resumes at its faulting byte");
    check(m.mem().template load<std::uint8_t>(0x3FFF).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x2501).value == 0x62 &&
              m.regs().v.csr.vstart == 0,
          "vsm restart preserves the completed byte and stores from saved vstart");

    configure(m, 0, 0);
    m.regs().x.st(3, 0x3FFF);
    set_byte(m.regs().v.reg, 11, 0, 0xA7);
    check(!execute(m, vlm(11, 3)), "vlm with vl=0 performs no access");
    check(get_byte(m.regs().v.reg, 11, 0) == 0xA7,
          "vlm with vl=0 leaves destination and tail unchanged");

    configure(m, 0, 8);
    m.regs().v.csr.vstart = 1; // vstart equals ceil(vl/8)
    set_byte(m.regs().v.reg, 11, 0, 0xB8);
    set_byte(m.regs().v.reg, 11, 1, 0xC9);
    check(!execute(m, vlm(11, 3)), "vlm with vstart at byte length performs no access");
    check(get_byte(m.regs().v.reg, 11, 0) == 0xB8 &&
              get_byte(m.regs().v.reg, 11, 1) == 0xC9,
          "vlm with vstart at byte length leaves destination and tail unchanged");

    configure(m, 0, 1);
    m.regs().v.csr.vtype = std::uint64_t{1} << 63; // vill for RV64
    set_byte(m.regs().v.reg, 12, 0, 0x5A);
    trap = execute(m, vlm(12, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              get_byte(m.regs().v.reg, 12, 0) == 0x5A,
          "vlm is illegal with vill and leaves its destination unchanged");
    trap = execute(m, vsm(12, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vsm is illegal with vill");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, vlm(1, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vlm is illegal when V is disabled");
    no_v.mem().template store<std::uint32_t>(code, vsm(1, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "vsm is illegal when V is disabled");
}

CVMT_CASE(vle8_vse8_round_trip_and_element_groups) {
    vm64 m{0x4000};
    configure(m, 0, 6); // e8,m1
    m.regs().x.st(3, 0x2000);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint8_t>(0x2000 + i, static_cast<std::uint8_t>(0x30 + i));
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 4, i, 0xA5);
    check(!execute(m, vle8(4, 3)), "vle8.v loads active bytes");
    for (unsigned i = 0; i < 6; ++i)
        check(get_byte(m.regs().v.reg, 4, i) == 0x30 + i, "vle8.v maps each byte into vd");

    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse8(4, 3)), "vse8.v stores bytes from vs3");
    for (unsigned i = 0; i < 6; ++i)
        check(m.mem().template load<std::uint8_t>(0x2100 + i).value == 0x30 + i,
              "vse8.v writes the matching byte to memory");

    // e16,m2 yields EMUL=1; bytes still map as consecutive 8-bit slices.
    configure(m, (1u << 3) | 2u, 4);
    m.regs().x.st(3, 0x2200);
    for (unsigned i = 0; i < 4; ++i)
        m.mem().template store<std::uint8_t>(0x2200 + i, static_cast<std::uint8_t>(0x80 + i));
    check(!execute(m, vle8(8, 3)), "vle8.v accepts a legal e16,m2 type with EMUL=1");
    for (unsigned i = 0; i < 4; ++i)
        check(get_byte(m.regs().v.reg, 8, i) == 0x80 + i,
              "e16,m2 byte elements use consecutive byte slices");

    // e8,mf8 yields EMUL=1/8 and must not impose integer-group alignment.
    configure(m, 5, 2);
    m.regs().x.st(3, 0x2300);
    m.mem().template store<std::uint8_t>(0x2300, 0xE1);
    m.mem().template store<std::uint8_t>(0x2301, 0xE2);
    check(!execute(m, vle8(7, 3)), "fractional EMUL byte load accepts any register index");
    check(get_byte(m.regs().v.reg, 7, 0) == 0xE1 && get_byte(m.regs().v.reg, 7, 1) == 0xE2,
          "fractional EMUL bytes are placed in the selected physical register");
}

CVMT_CASE(vle8_mask_vstart_and_tail_policy) {
    vm64 m{0x4000};
    configure(m, (1u << 7) | (1u << 6), 4); // e8,m1, vma=1, vta=1
    m.regs().x.st(3, 0x3FFD);
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b0101, 0}; // element 1 and 3 inactive
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 5, i, 0x5A);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x61);
    check(!execute(m, vle8(5, 3, false)), "masked load skips inactive addresses beyond RAM");
    check(get_byte(m.regs().v.reg, 5, 0) == 0x5A,
          "prestart elements remain unchanged");
    check(get_byte(m.regs().v.reg, 5, 1) == 0xFF,
          "inactive elements follow vma agnostic policy");
    check(get_byte(m.regs().v.reg, 5, 2) == 0x61,
          "active element is loaded after an inactive element");
    check(get_byte(m.regs().v.reg, 5, 3) == 0xFF,
          "masked-off active element follows vma agnostic policy");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "successful masked load clears vstart and advances PC");

    configure(m, (1u << 6) | 5u, 1); // e8,mf8, vta=1: tail reaches byte 16
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x19);
    for (unsigned i = 0; i < 16; ++i)
        set_byte(m.regs().v.reg, 6, i, 0x55);
    check(!execute(m, vle8(6, 3)), "fractional EMUL load applies tail policy");
    check(get_byte(m.regs().v.reg, 6, 0) == 0x19, "fractional EMUL loaded element is retained");
    for (unsigned i = 1; i < 16; ++i)
        check(get_byte(m.regs().v.reg, 6, i) == 0xFF,
              "fractional EMUL tail agnosticism covers the physical register tail");
}

CVMT_CASE(vector_unit_stride_address_wraps_at_xlen_during_restart) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; lane 1 wraps from UINT64_MAX to address 0.
    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[8][0] = 0x00A0;
    m.mem().template store<std::uint8_t>(0, 0x5A);
    check(!execute(m, vle8(8, 3)),
          "unit-stride load resumes at a lane whose XLEN address addition wraps");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped unit-stride load preserves prestart data and retires");

    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xC7);
    check(!execute(m, vse8(8, 3)),
          "unit-stride store resumes at a lane whose XLEN address addition wraps");
    check(m.mem().template load<std::uint8_t>(0).value == 0xC7 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped unit-stride store writes address zero and retires");
}

CVMT_CASE(vector_indexed_address_wraps_at_xlen_during_restart) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; lane 1's one-byte offset wraps UINT64_MAX to address zero.
    m.regs().x.st(3, ~std::uint64_t{0});
    set_vector_element(m.regs().v.reg, 16, 1, 8, 1);
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[8][0] = 0x00A0;
    m.mem().template store<std::uint8_t>(0, 0x5A);
    check(!execute(m, indexed(8, false, 8, 3, 16)),
          "indexed load resumes at a lane whose XLEN address addition wraps");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0x5A &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped indexed load preserves prestart data and retires");

    m.regs().x.st(3, ~std::uint64_t{0});
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xC7);
    check(!execute(m, indexed(8, true, 8, 3, 16)),
          "indexed store resumes at a lane whose XLEN address addition wraps");
    check(m.mem().template load<std::uint8_t>(0).value == 0xC7 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "wrapped indexed store writes address zero and retires");
}

CVMT_CASE(unit_stride_vstart_at_or_past_vl_suppresses_all_access_and_writes) {
    vm64 m{0x4000};
    configure(m, (1u << 6), 3); // e8,m1, vta=1
    m.regs().x.st(3, 0x5000); // outside RAM: any attempted access must fault

    for (const std::uint64_t start : {3u, 4u}) {
        m.regs().v.csr.vstart = start;
        for (unsigned i = 0; i < 16; ++i)
            set_byte(m.regs().v.reg, 5, i, static_cast<std::uint8_t>(0x40 + i));
        check(!execute(m, vle8(5, 3)), "vle8 with vstart at or beyond vl performs no memory access");
        bool unchanged = m.regs().pc == code + 4 && m.regs().v.csr.vstart == 0;
        for (unsigned i = 0; i < 16; ++i)
            unchanged = unchanged && get_byte(m.regs().v.reg, 5, i) == 0x40 + i;
        check(unchanged,
              "vle8 clears vstart and preserves every destination byte, including agnostic tail");

        m.regs().v.csr.vstart = start;
        for (unsigned i = 0; i < 16; ++i)
            set_byte(m.regs().v.reg, 6, i, static_cast<std::uint8_t>(0x80 + i));
        check(!execute(m, vse8(6, 3)), "vse8 with vstart at or beyond vl performs no memory access");
        check(m.regs().pc == code + 4 && m.regs().v.csr.vstart == 0,
              "vse8 with no body elements clears vstart and retires normally");
    }
}

CVMT_CASE(vector_memory_partial_fault_restart_and_store_mask) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFE);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x11);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x22);
    m.regs().v.csr.vstart = 0;
    auto trap = execute(m, vle8(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "load returns the original memory fault at the first invalid active element");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "partial load records the failing element and leaves PC unchanged");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 && get_byte(m.regs().v.reg, 8, 1) == 0x22,
          "partial load preserves elements completed before the fault");

    // Repair the effective base and restart at the saved element index.
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x2502, 0x33);
    m.mem().template store<std::uint8_t>(0x2503, 0x44);
    check(!execute(m, vle8(8, 3)), "restarted load resumes at vstart");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x11 && get_byte(m.regs().v.reg, 8, 1) == 0x22 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x33 && get_byte(m.regs().v.reg, 8, 3) == 0x44,
          "restart retains earlier elements and loads the remaining elements");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFF);
    m.regs().v.reg[0] = {0b01, 0}; // element 1 masked off
    set_byte(m.regs().v.reg, 9, 0, 0xA1);
    set_byte(m.regs().v.reg, 9, 1, 0xB2);
    check(!execute(m, vse8(9, 3, false)), "masked store skips invalid inactive address");
    check(m.mem().template load<std::uint8_t>(0x3FFF).value == 0xA1,
          "active store writes its source byte");
}

CVMT_CASE(vector_unit_stride_store_nonzero_vstart_fault_restart) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.csr.vstart = 1;
    for (unsigned lane = 0; lane < 4; ++lane)
        set_byte(m.regs().v.reg, 8, lane, static_cast<std::uint8_t>(0xA0 + lane));
    m.mem().template store<std::uint8_t>(0x3FFE, 0x51);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x52);

    auto trap = execute(m, vse8(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "unit-stride store faults when active lane 2 reaches the end of RAM");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "unit-stride store fault records lane 2 and leaves the instruction unretired");
    check(m.mem().template load<std::uint8_t>(0x3FFE).value == 0x51 &&
              m.mem().template load<std::uint8_t>(0x3FFF).value == 0xA1,
          "unit-stride store skips prestart lane 0 and commits lane 1 before the fault");

    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2400, 0x61);
    m.mem().template store<std::uint8_t>(0x2401, 0x62);
    check(!execute(m, vse8(8, 3)), "unit-stride store restarts at the saved faulting lane");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x61 &&
              m.mem().template load<std::uint8_t>(0x2401).value == 0x62 &&
              m.mem().template load<std::uint8_t>(0x2402).value == 0xA2 &&
              m.mem().template load<std::uint8_t>(0x2403).value == 0xA3,
          "unit-stride store restart preserves prestart memory and writes lanes 2 and 3");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "successful unit-stride store restart clears vstart and retires");
}

CVMT_CASE(vector_byte_load_rejects_nonordinary_encodings_and_bad_emul) {
    vm64 m{0x4000};
    configure(m, 0, 1);
    m.regs().x.st(3, 0x2000);
    // lumop=0x10 is vle8ff.v; the other fixed fields remain unit-stride.
    auto trap = execute(m, vle8(4, 3) | (0x10u << 20));
    check(!trap, "fault-only-first encoding routes to the dedicated handler");

    configure(m, (3u << 3), 1); // e64,m1 gives the minimum legal byte EMUL=1/8.
    trap = execute(m, vle8(4, 3));
    check(!trap, "minimum legal byte EMUL=1/8 is accepted");

    configure(m, 2u, 1); // e8,m2 -> byte EMUL=2
    trap = execute(m, vle8(3, 3)); // integer EMUL=2 requires even vd.
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "integer EMUL group alignment is checked before memory access");

    configure(m, 0, 1);
    trap = execute(m, vle8(0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked vector load with vd=v0 is rejected");
}

CVMT_CASE(vle16_vse16_round_trip_and_emul) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1 => EEW=16 gives EMUL=2.
    m.regs().x.st(3, 0x2000);
    m.mem().template store<std::uint8_t>(0x2000, 0x34);
    m.mem().template store<std::uint8_t>(0x2001, 0x12);
    m.mem().template store<std::uint8_t>(0x2002, 0xCD);
    m.mem().template store<std::uint8_t>(0x2003, 0xAB);
    check(!execute(m, vle16(8, 3)), "vle16.v accepts EMUL=2 when LMUL=1");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0xCD && get_byte(m.regs().v.reg, 8, 3) == 0xAB,
          "vle16.v maps loaded halfwords into little-endian vector bytes across the EMUL group");

    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse16(8, 3)), "vse16.v stores 16-bit elements");
    check(m.mem().template load<std::uint8_t>(0x2100).value == 0x34 &&
              m.mem().template load<std::uint8_t>(0x2101).value == 0x12 &&
              m.mem().template load<std::uint8_t>(0x2102).value == 0xCD &&
              m.mem().template load<std::uint8_t>(0x2103).value == 0xAB,
          "vse16.v writes each element in little-endian byte order at a two-byte stride");

    // e32,mf2 gives EMUL=1/4; tail reaches max(VLMAX=2, VLEN/16=8).
    configure(m, (2u << 3) | 7u | (1u << 6), 1);
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint16_t>(0x2200, 0xBEEF);
    for (unsigned i = 0; i < 8; ++i) {
        set_byte(m.regs().v.reg, 6, i * 2, 0x55);
        set_byte(m.regs().v.reg, 6, i * 2 + 1, 0x55);
    }
    check(!execute(m, vle16(6, 3)), "vle16.v accepts legal fractional EMUL");
    check(get_byte(m.regs().v.reg, 6, 0) == 0xEF && get_byte(m.regs().v.reg, 6, 1) == 0xBE,
          "fractional EMUL load writes its active element");
    for (unsigned i = 1; i < 8; ++i)
        check(get_byte(m.regs().v.reg, 6, i * 2) == 0xFF &&
                  get_byte(m.regs().v.reg, 6, i * 2 + 1) == 0xFF,
              "fractional EMUL tail policy covers the physical register tail");
}

CVMT_CASE(vle16_mask_and_partial_fault_restart) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1 => EMUL=2
    m.regs().x.st(3, 0x3FFC);
    m.mem().template store<std::uint16_t>(0x3FFC, 0x1234);
    m.mem().template store<std::uint16_t>(0x3FFE, 0x5678);
    auto trap = execute(m, vle16(8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "vle16.v returns the fault on the first inaccessible halfword");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "halfword load fault records element vstart and leaves PC unchanged");
    check(get_byte(m.regs().v.reg, 8, 0) == 0x34 && get_byte(m.regs().v.reg, 8, 1) == 0x12 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x78 && get_byte(m.regs().v.reg, 8, 3) == 0x56,
          "halfword load retains completed elements before the fault");

    m.regs().x.st(3, 0x2300);
    m.mem().template store<std::uint16_t>(0x2304, 0x9ABC);
    check(!execute(m, vle16(8, 3)), "vle16.v restarts at the saved element index");
    check(get_byte(m.regs().v.reg, 8, 4) == 0xBC && get_byte(m.regs().v.reg, 8, 5) == 0x9A,
          "restarted halfword load writes the element at vstart");

    configure(m, 0, 2);
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.reg[0] = {0b01, 0}; // element 1 is masked off
    check(!execute(m, vle16(8, 3, false)), "masked vle16.v skips inaccessible inactive element");
}

CVMT_CASE(vle32_vse32_and_vle64_vse64_round_trip_and_emul) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2000);

    // e8,m1 gives EMUL=4 for EEW=32; each word occupies four adjacent bytes.
    configure(m, 0, 2);
    m.mem().template store<std::uint32_t>(0x2000, 0x89ABCDEFu);
    m.mem().template store<std::uint32_t>(0x2004, 0x01234567u);
    check(!execute(m, vle32(8, 3)), "vle32.v loads words with EMUL=4 for e8,m1");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xEF &&
              get_byte(m.regs().v.reg, 8, 1) == 0xCD &&
              get_byte(m.regs().v.reg, 8, 2) == 0xAB &&
              get_byte(m.regs().v.reg, 8, 3) == 0x89 &&
              get_byte(m.regs().v.reg, 8, 4) == 0x67 &&
              get_byte(m.regs().v.reg, 8, 5) == 0x45 &&
              get_byte(m.regs().v.reg, 8, 6) == 0x23 &&
              get_byte(m.regs().v.reg, 8, 7) == 0x01,
          "vle32.v maps little-endian elements across the EMUL register group");
    m.regs().x.st(3, 0x2100);
    check(!execute(m, vse32(8, 3)), "vse32.v stores 32-bit elements");
    check(m.mem().template load<std::uint32_t>(0x2100).value == 0x89ABCDEFu &&
              m.mem().template load<std::uint32_t>(0x2104).value == 0x01234567u,
          "vse32.v round-trips words at four-byte strides");

    // e64,m1 gives EMUL=1 for EEW=64.
    configure(m, 3u << 3, 2);
    m.regs().x.st(3, 0x2200);
    m.mem().template store<std::uint64_t>(0x2200, 0xFEDCBA9876543210ull);
    m.mem().template store<std::uint64_t>(0x2208, 0x0123456789ABCDEFull);
    check(!execute(m, vle64(12, 3)), "vle64.v loads doublewords with EMUL=1 for e64,m1");
    for (unsigned i = 0; i < 8; ++i) {
        check(get_byte(m.regs().v.reg, 12, i) == ((0xFEDCBA9876543210ull >> (i * 8)) & 0xFF),
              "vle64.v maps the first little-endian element");
        check(get_byte(m.regs().v.reg, 12, 8 + i) == ((0x0123456789ABCDEFull >> (i * 8)) & 0xFF),
              "vle64.v maps the second little-endian element");
    }
    m.regs().x.st(3, 0x2300);
    check(!execute(m, vse64(12, 3)), "vse64.v stores 64-bit elements");
    check(m.mem().template load<std::uint64_t>(0x2300).value == 0xFEDCBA9876543210ull &&
              m.mem().template load<std::uint64_t>(0x2308).value == 0x0123456789ABCDEFull,
          "vse64.v round-trips doublewords at eight-byte strides");

    // e32,m1 changes EEW=32 to EMUL=1.
    configure(m, 2u << 3, 1);
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint32_t>(0x2400, 0xA1B2C3D4u);
    check(!execute(m, vle32(5, 3)), "vle32.v handles EMUL=1 when SEW matches EEW");
    check(get_byte(m.regs().v.reg, 5, 0) == 0xD4 &&
              get_byte(m.regs().v.reg, 5, 1) == 0xC3 &&
              get_byte(m.regs().v.reg, 5, 2) == 0xB2 &&
              get_byte(m.regs().v.reg, 5, 3) == 0xA1,
          "SEW=EEW maps one word into one physical register");
}

CVMT_CASE(vector_unordered_indexed_load_store_all_widths) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew_code << 3, 3);
        m.regs().x.st(3, 0x2200);
        for (unsigned i = 0; i < 3; ++i) {
            set_vector_element(m.regs().v.reg, 16, i, 8, i * 8);
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2200 + i * 8, 0x31 + i);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2200 + i * 8, 0x1230 + i);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2200 + i * 8, 0x12345670u + i);
            else m.mem().template store<std::uint64_t>(0x2200 + i * 8, 0x123456789ABCDEF0ull + i);
        }
        check(!execute(m, indexed(8, false, 8, 3, 16)), "vluxei load uses selected index/data EEW");
        const std::uint64_t expected = eew == 8 ? 0x33 : eew == 16 ? 0x1232 :
            eew == 32 ? 0x12345672u : 0x123456789ABCDEF2ull;
        check(get_vector_element(m.regs().v.reg, 8, 2, eew) == expected,
              "vluxei writes the indexed data lane");
        m.regs().x.st(3, 0x2300);
        check(!execute(m, indexed(8, true, 8, 3, 16)), "vsuxei store uses selected index/data EEW");
        std::uint64_t stored = 0;
        if (eew == 8) stored = m.mem().template load<std::uint8_t>(0x2310).value;
        else if (eew == 16) stored = m.mem().template load<std::uint16_t>(0x2310).value;
        else if (eew == 32) stored = m.mem().template load<std::uint32_t>(0x2310).value;
        else stored = m.mem().template load<std::uint64_t>(0x2310).value;
        check(stored == expected, "vsuxei writes the expected indexed value");
    }

    // Index EEW and data EEW are independent; index EMUL is fractional here.
    configure(m, 2u << 3, 2); // e32,m1, data EEW=32, index EEW=8
    m.regs().x.st(3, 0x2400);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 4);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 12);
    m.mem().template store<std::uint32_t>(0x2404, 0xAABBCCDDu);
    m.mem().template store<std::uint32_t>(0x240C, 0x10203040u);
    check(!execute(m, indexed(8, false, 8, 3, 16)), "vluxei accepts distinct index and data EEW");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xAABBCCDDu &&
              get_vector_element(m.regs().v.reg, 8, 1, 32) == 0x10203040u,
          "index offsets are zero extended and data lanes use data EEW");
}

CVMT_CASE(vector_unordered_indexed_all_index_ee_and_data_sew_combinations) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        for (const unsigned data_sew : {8u, 16u, 32u, 64u}) {
            const unsigned sew_code = data_sew == 8 ? 0u : data_sew == 16 ? 1u :
                                      data_sew == 32 ? 2u : 3u;
            configure(m, sew_code << 3, 1); // LMUL=1; every index EEW gives legal EMUL.
            const std::uint64_t expected = data_sew == 8 ? 0xA5u :
                data_sew == 16 ? 0xBEEF : data_sew == 32 ? 0x89ABCDEFu :
                0x0123456789ABCDEFull;
            set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0);
            if (data_sew == 8) m.mem().template store<std::uint8_t>(0x2200, expected);
            else if (data_sew == 16) m.mem().template store<std::uint16_t>(0x2200, expected);
            else if (data_sew == 32) m.mem().template store<std::uint32_t>(0x2200, expected);
            else m.mem().template store<std::uint64_t>(0x2200, expected);

            check(!execute(m, indexed(index_eew, false, 8, 3, 16)),
                  "vluxei width selects index EEW independently of data SEW");
            check(get_vector_element(m.regs().v.reg, 8, 0, data_sew) == expected,
                  "indexed load transfers the configured data SEW");
            m.regs().x.st(3, 0x2300);
            check(!execute(m, indexed(index_eew, true, 8, 3, 16)),
                  "vsuxei width selects index EEW independently of data SEW");
            std::uint64_t stored = 0;
            if (data_sew == 8) stored = m.mem().template load<std::uint8_t>(0x2300).value;
            else if (data_sew == 16) stored = m.mem().template load<std::uint16_t>(0x2300).value;
            else if (data_sew == 32) stored = m.mem().template load<std::uint32_t>(0x2300).value;
            else stored = m.mem().template load<std::uint64_t>(0x2300).value;
            check(stored == expected, "indexed store uses data SEW and the indexed address");
            m.regs().x.st(3, 0x2200);
        }
    }

    // Exercise fractional index EMUL with a wide index element.
    configure(m, (2u << 3) | 7u, 1); // e32,mf2; EI16 gives EMUL=1/4.
    set_vector_element(m.regs().v.reg, 16, 0, 16, 0);
    m.mem().template store<std::uint32_t>(0x2200, 0xFEDCBA98u);
    check(!execute(m, indexed(16, false, 8, 3, 16)),
          "EI16 accepts fractional EMUL=1/4");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0xFEDCBA98u,
          "fractional EI16 reads a 16-bit index element");

    configure(m, 2u, 1); // e8,m2; EI64 gives EMUL=16, which is reserved.
    auto trap = execute(m, indexed(64, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed load rejects EMUL greater than eight");
    trap = execute(m, indexed(64, true, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed store rejects EMUL greater than eight");

    configure(m, 3u << 3, 1); // e64,m1; EI8 gives EMUL=1/8.
    m.regs().x.st(3, 0x2400);
    for (unsigned i = 0; i < 128; ++i) {
        set_vector_element(m.regs().v.reg, 16, i, 8, i);
        m.mem().template store<std::uint8_t>(0x2400 + i, 255u - i);
    }
    m.regs().v.csr.vtype = 3u; // switch to e8,m8 for VLMAX=128
    m.regs().v.csr.vl = 128;
    // The EI8 snapshot has fixed capacity for the architectural VLMAX boundary.
    check(!execute(m, indexed(8, false, 8, 3, 16)),
          "EI8 indexed load handles VLMAX=128 without a heap snapshot");
    check(get_vector_element(m.regs().v.reg, 8, 127, 8) == 128,
          "EI8 indexed load snapshots the final VLMAX index");
}

CVMT_CASE(vector_unordered_indexed_wide_masks_and_fault_restart) {
    vm64 m{0x4000};
    for (const unsigned index_eew : {16u, 32u, 64u}) {
        configure(m, (2u << 3) | (1u << 7), 3); // e32,m1 with vma=1
        m.regs().x.st(3, 0x3FFC);
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 0);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 0x80);
        set_vector_element(m.regs().v.reg, 16, 2, index_eew, 8);
        m.regs().v.reg[0] = {0b0101, 0}; // lane 1 is masked; lane 2 faults.
        m.mem().template store<std::uint32_t>(0x3FFC, 0x11223344u);
        m.regs().v.csr.vstart = 1;
        auto trap = execute(m, indexed(index_eew, false, 8, 3, 16, false));
        check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
              "wide-index masked load reaches the first active fault");
        check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
              "wide-index fault saves the element vstart and faulting PC");
        check(get_vector_element(m.regs().v.reg, 8, 1, 32) == 0xFFFFFFFFu,
              "wide-index masked lane follows vma");

        m.regs().x.st(3, 0x2500);
        m.mem().template store<std::uint32_t>(0x2508, 0xA1B2C3D4u);
        check(!execute(m, indexed(index_eew, false, 8, 3, 16, false)),
              "wide-index load restarts from the recorded vstart");
        check(get_vector_element(m.regs().v.reg, 8, 2, 32) == 0xA1B2C3D4u &&
                  m.regs().v.csr.vstart == 0,
              "wide-index restart completes the faulting lane and clears vstart");
    }
}

CVMT_CASE(vector_unordered_indexed_mask_fault_restart_and_overlap) {
    vm64 m{0x4000};
    configure(m, (1u << 7) | (1u << 6), 4); // e8,m1, vma=1, vta=1
    m.regs().x.st(3, 0x3FFE);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x80);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    set_vector_element(m.regs().v.reg, 16, 3, 8, 0x80);
    m.regs().v.reg[0] = {0b0101, 0};
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, indexed(8, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap), "indexed load faults on active lane");
    check(m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "indexed fault records lane and preserves faulting PC");
    check(get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "masked indexed lane follows vma during restart path");
    m.regs().x.st(3, 0x2500);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    m.mem().template store<std::uint8_t>(0x2502, 0x52);
    check(!execute(m, indexed(8, false, 8, 3, 16, false)), "indexed load resumes at vstart");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x52 && m.regs().v.csr.vstart == 0,
          "indexed restart completes and clears vstart");

    // With e32,m1, an e8 index has EMUL=mf4. Its overlap with a
    // wider destination is reserved because the index EMUL is below one.
    configure(m, 2u << 3, 2);
    m.regs().x.st(3, 0x2600);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 4);
    const auto fractional_overlap_before = m.regs().v.reg;
    const auto fractional_overlap = execute(m, indexed(8, false, 8, 3, 8));
    check(fractional_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*fractional_overlap) &&
              m.regs().v.reg == fractional_overlap_before,
          "indexed load rejects e32,m1 vd/index overlap with fractional index EMUL");

    // At e32,m4, the e8 index EMUL is m1. A low-end overlap is
    // illegal because a wider destination may overlap only the high end.
    configure(m, (2u << 3) | 2u, 16);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    const auto low_overlap_before = m.regs().v.reg;
    const auto low_overlap = execute(m, indexed(8, false, 8, 3, 8));
    check(low_overlap && std::holds_alternative<cvm2::illegal_instruction>(*low_overlap) &&
              m.regs().v.reg == low_overlap_before,
          "indexed load rejects low-end overlap when the destination EEW is wider");

    // A high-end overlap is legal and the indices must be snapshotted before writes.
    configure(m, (2u << 3) | 2u, 16);
    m.regs().x.st(3, 0x2700);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 11, lane, 8, lane * 4u);
        m.mem().template store<std::uint32_t>(0x2700 + lane * 4u,
                                               0xA100'0000u + lane);
    }
    check(!execute(m, indexed(8, false, 8, 3, 11)),
          "indexed load accepts legal high-end e32,m4 overlap with e8 indices");
    bool high_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        high_overlap_loaded &= get_vector_element(m.regs().v.reg, 8, lane, 32) ==
                               0xA100'0000u + lane;
    check(high_overlap_loaded,
          "legal high-end overlap uses the original snapshotted indices after writes");

    // If index EEW is wider, the destination may overlap only the low end
    // of the source index group.
    configure(m, 0, 16); // e8,m1; EI16 has EMUL=m2.
    const auto high_index_overlap_before = m.regs().v.reg;
    const auto high_index_overlap = execute(m, indexed(16, false, 9, 3, 8));
    check(high_index_overlap &&
              std::holds_alternative<cvm2::illegal_instruction>(*high_index_overlap) &&
              m.regs().v.reg == high_index_overlap_before,
          "indexed load rejects high-end overlap when the destination EEW is narrower");

    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 8, lane, 16, lane);
        m.mem().template store<std::uint8_t>(0x2800 + lane, 0xB0u + lane);
    }
    check(!execute(m, indexed(16, false, 8, 3, 8)),
          "indexed load accepts low-end overlap when the destination EEW is narrower");
    bool low_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        low_overlap_loaded &= get_byte(m.regs().v.reg, 8, lane) == 0xB0u + lane;
    check(low_overlap_loaded,
          "legal low-end overlap reads the original wider index group before writes");
}

CVMT_CASE(vector_indexed_high_end_overlap_fault_restart_preserves_future_indices) {
    vm64 m{0x4000};
    configure(m, (3u << 3) | 3u, 16); // e64,m8, EI16 index EMUL=m2.

    for (const bool ordered : {false, true}) {
        configure(m, (3u << 3) | 3u, 16);
        m.regs().x.st(3, 0x3F90); // Lane 14 targets the first byte past memory.
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 14, lane, 16, lane * 8u);
        for (unsigned lane = 0; lane < 14; ++lane)
            m.mem().template store<std::uint64_t>(0x3F90 + lane * 8u,
                                                   0xA000'0000'0000'0000ull + lane);
        const auto inst = ordered ? ordered_indexed(16, false, 8, 3, 14)
                                  : indexed(16, false, 8, 3, 14);

        auto trap = execute(m, inst);
        check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
                  m.regs().v.csr.vstart == 14 && m.regs().pc == code,
              "legal high-end overlap records the faulting lane and preserves restart PC");
        check(get_vector_element(m.regs().v.reg, 14, 0, 16) != 0,
              "completed destination lanes overwrite already-consumed index slots");

        m.regs().x.st(3, 0x2000);
        m.mem().template store<std::uint64_t>(0x2070, 0xB000'0000'0000'000Eull);
        m.mem().template store<std::uint64_t>(0x2078, 0xB000'0000'0000'000Full);
        check(!execute(m, inst), "indexed load restarts with a legal high-end overlap");
        check(get_vector_element(m.regs().v.reg, 8, 14, 64) == 0xB000'0000'0000'000Eull &&
                  get_vector_element(m.regs().v.reg, 8, 15, 64) == 0xB000'0000'0000'000Full &&
                  m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "restart uses preserved future EI16 indices and retires both remaining lanes");
    }
}

CVMT_CASE(vector_ordered_indexed_width_mask_vstart_overlap_and_gating) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        for (const unsigned data_sew : {8u, 16u, 32u, 64u}) {
            const unsigned sew_code = data_sew == 8 ? 0u : data_sew == 16 ? 1u :
                                      data_sew == 32 ? 2u : 3u;
            configure(m, sew_code << 3, 1);
            const std::uint64_t value = data_sew == 8 ? 0xA5u :
                data_sew == 16 ? 0xBEEFu : data_sew == 32 ? 0x89ABCDEFu :
                0x0123456789ABCDEFull;
            set_vector_element(m.regs().v.reg, 16, 0, index_eew, 4);
            if (data_sew == 8) m.mem().template store<std::uint8_t>(0x2204, value);
            else if (data_sew == 16) m.mem().template store<std::uint16_t>(0x2204, value);
            else if (data_sew == 32) m.mem().template store<std::uint32_t>(0x2204, value);
            else m.mem().template store<std::uint64_t>(0x2204, value);
            check(!execute(m, ordered_indexed(index_eew, false, 8, 3, 16)),
                  "vloxei selects index EEW independently of data SEW");
            check(get_vector_element(m.regs().v.reg, 8, 0, data_sew) == value,
                  "ordered indexed load transfers the selected data SEW");

            m.regs().x.st(3, 0x2300);
            check(!execute(m, ordered_indexed(index_eew, true, 8, 3, 16)),
                  "vsoxei selects index EEW independently of data SEW");
            std::uint64_t stored = 0;
            if (data_sew == 8) stored = m.mem().template load<std::uint8_t>(0x2304).value;
            else if (data_sew == 16) stored = m.mem().template load<std::uint16_t>(0x2304).value;
            else if (data_sew == 32) stored = m.mem().template load<std::uint32_t>(0x2304).value;
            else stored = m.mem().template load<std::uint64_t>(0x2304).value;
            check(stored == value, "ordered indexed store writes the selected data SEW");
            m.regs().x.st(3, 0x2200);
        }
    }

    // Repeated destinations expose the required lane order: lane 1's write wins.
    configure(m, 0, 2);
    m.regs().x.st(3, 0x2400);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x42);
    check(!execute(m, ordered_indexed(8, true, 8, 3, 16)),
          "ordered indexed store accepts repeated element addresses");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x42,
          "ordered indexed stores access duplicate addresses in lane order");

    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1, vta/vma
    m.regs().x.st(3, 0x3FFE);
    m.regs().v.reg[0] = {0b0101, 0}; // lane 1 masked, lane 2 active, lane 3 masked
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x2000);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 2);
    set_vector_element(m.regs().v.reg, 16, 3, 8, 0x3000);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xA1);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x51);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, ordered_indexed(8, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "ordered indexed load skips masked lane and records the active faulting lane");
    check(get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xFF,
          "ordered indexed load preserves prestart and applies vma to the masked lane");
    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x2502, 0x62);
    check(!execute(m, ordered_indexed(8, false, 8, 3, 16, false)),
          "ordered indexed load restarts at vstart");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x62 &&
              get_byte(m.regs().v.reg, 8, 3) == 0xFF && m.regs().v.csr.vstart == 0,
          "ordered indexed restart completes active lane and preserves mask policy");

    // Ordered indexed loads follow the same cross-EEW overlap rule.
    // EI16 has EMUL=m2 at e64,m8. A legal load may overlap the
    // destination's high two registers; moving that group down is illegal.
    configure(m, (3u << 3) | 3u, 16); // e64,m8; vl=16; EI16 EMUL=m2.
    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 14, lane, 16, lane * 8u);
        m.mem().template store<std::uint64_t>(0x2800 + lane * 8u,
                                               0xC000'0000'0000'0000ull + lane);
    }
    check(!execute(m, ordered_indexed(16, false, 8, 3, 14)),
          "ordered indexed load accepts legal multi-register high-end overlap");
    bool ordered_high_overlap_loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        ordered_high_overlap_loaded &= get_vector_element(m.regs().v.reg, 8, lane, 64) ==
                                       0xC000'0000'0000'0000ull + lane;
    check(ordered_high_overlap_loaded,
          "ordered high-end overlap uses snapshotted indices after destination writes");

    configure(m, (3u << 3) | 3u, 1); // e64,m8; EI16 EMUL=m2.
    const auto ordered_low_overlap_before = m.regs().v.reg;
    trap = execute(m, ordered_indexed(16, false, 8, 3, 12));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == ordered_low_overlap_before,
          "ordered indexed load rejects a multi-register low-end overlap");

    configure(m, 2u << 3, 2); // e32,m1; EI8 has fractional EMUL=mf4.
    m.regs().x.st(3, 0x2600);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 8);
    const auto ordered_overlap_before = m.regs().v.reg;
    trap = execute(m, ordered_indexed(8, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == ordered_overlap_before,
          "ordered indexed load rejects overlap with fractional-EMUL indices");

    configure(m, 2u, 1); // e8,m2; EI64 has reserved EMUL=16.
    trap = execute(m, ordered_indexed(64, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed load rejects index EMUL greater than eight");
    configure(m, 0, 1);
    trap = execute(m, ordered_indexed(8, false, 0, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked ordered indexed load rejects vd=v0");
    trap = execute(m, ordered_indexed(8, false, 8, 3, 16) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed encoding rejects reserved mew");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, ordered_indexed(8, false, 8, 3, 16));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed encoding is illegal when V is disabled");
}

CVMT_CASE(vector_ordered_indexed_load_ei32_high_end_overlap) {
    vm64 m{0x4000};
    configure(m, (3u << 3) | 3u, 16); // e64,m8; EI32 has EMUL=m4.
    m.regs().x.st(3, 0x2800);
    for (unsigned lane = 0; lane < 16; ++lane) {
        set_vector_element(m.regs().v.reg, 12, lane, 32, lane * 8u);
        m.mem().template store<std::uint64_t>(0x2800 + lane * 8u,
                                               0xD000'0000'0000'0000ull + lane);
    }
    check(!execute(m, ordered_indexed(32, false, 8, 3, 12)),
          "ordered indexed load accepts EI32 m4 overlap at the destination high end");
    bool loaded = true;
    for (unsigned lane = 0; lane < 16; ++lane)
        loaded &= get_vector_element(m.regs().v.reg, 8, lane, 64) ==
                  0xD000'0000'0000'0000ull + lane;
    check(loaded, "ordered EI32 high-end overlap loads using the original index group");

    // v8-v11 is aligned and overlaps the destination, but ends before vd's
    // high end (v15), so the encoding is illegal and must not write any lane.
    const auto before = m.regs().v.reg;
    const auto trap = execute(m, ordered_indexed(32, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == before,
          "ordered indexed load rejects non-high-end overlap without partial write");
}

CVMT_CASE(vector_indexed_segment_ordered_unordered_load_store_layout) {
    vm64 m{0x4000};
    for (const bool ordered : {false, true}) {
        configure(m, 0, 2); // e8,m1; EI8; two segments and two fields.
        m.regs().x.st(3, 0x2200);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 4);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 12);
        m.mem().template store<std::uint8_t>(0x2204, 0x11);
        m.mem().template store<std::uint8_t>(0x2205, 0x21);
        m.mem().template store<std::uint8_t>(0x220C, 0x12);
        m.mem().template store<std::uint8_t>(0x220D, 0x22);

        check(!execute(m, indexed_segment(8, 2, false, ordered, 8, 3, 16)),
              "ordered and unordered indexed segment loads execute");
        check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x11 &&
                  get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x21 &&
                  get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x12 &&
                  get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x22,
              "indexed segment load maps adjacent fields into consecutive vector registers");

        set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
        set_vector_element(m.regs().v.reg, 9, 0, 8, 0x41);
        set_vector_element(m.regs().v.reg, 8, 1, 8, 0x32);
        set_vector_element(m.regs().v.reg, 9, 1, 8, 0x42);
        check(!execute(m, indexed_segment(8, 2, true, ordered, 8, 3, 16)),
              "ordered and unordered indexed segment stores execute");
        check(m.mem().template load<std::uint8_t>(0x2204).value == 0x31 &&
                  m.mem().template load<std::uint8_t>(0x2205).value == 0x41 &&
                  m.mem().template load<std::uint8_t>(0x220C).value == 0x32 &&
                  m.mem().template load<std::uint8_t>(0x220D).value == 0x42,
              "indexed segment store lays out each field after the indexed segment address");
    }
}

CVMT_CASE(vector_ordered_indexed_segment_store_duplicate_addresses_follow_lane_order) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x2400);
    for (unsigned lane = 0; lane < 3; ++lane) {
        set_vector_element(m.regs().v.reg, 16, lane, 8, 0);
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0x30u + lane);
        set_vector_element(m.regs().v.reg, 9, lane, 8, 0x60u + lane);
    }
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0 and 1 active; lane 2 masked.
    m.mem().template store<std::uint8_t>(0x2400, 0xA0);
    m.mem().template store<std::uint8_t>(0x2401, 0xA1);

    check(!execute(m, indexed_segment(8, 2, true, true, 8, 3, 16, false)),
          "ordered indexed segment store accepts repeated segment addresses with masking");
    check(m.mem().template load<std::uint8_t>(0x2400).value == 0x31 &&
              m.mem().template load<std::uint8_t>(0x2401).value == 0x61,
          "ordered indexed segment store lets the later active segment overwrite each field address");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "ordered indexed segment store retires and clears vstart");
}

CVMT_CASE(vector_indexed_segment_index_eew_independent_of_data_sew) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2300);
    for (const unsigned index_eew : {8u, 16u, 32u, 64u}) {
        configure(m, 2u << 3, 2); // e32,m1; data EMUL=1 for NF=2.
        set_vector_element(m.regs().v.reg, 16, 0, index_eew, 4);
        set_vector_element(m.regs().v.reg, 16, 1, index_eew, 12);
        m.mem().template store<std::uint32_t>(0x2304, 0xAABBCC00u | index_eew);
        m.mem().template store<std::uint32_t>(0x2308, 0x10203000u | index_eew);
        m.mem().template store<std::uint32_t>(0x230C, 0x55667700u | index_eew);
        m.mem().template store<std::uint32_t>(0x2310, 0x8899AA00u | index_eew);

        check(!execute(m, indexed_segment(index_eew, 2, false, false, 8, 3, 16)),
              "indexed segment load takes index EEW from the encoding and data width from SEW");
        check(get_vector_element(m.regs().v.reg, 8, 0, 32) == (0xAABBCC00u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 9, 0, 32) == (0x10203000u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 8, 1, 32) == (0x55667700u | index_eew) &&
                  get_vector_element(m.regs().v.reg, 9, 1, 32) == (0x8899AA00u | index_eew),
              "all index EEWs address two-field segments while fields use e32 data elements");
    }
}

CVMT_CASE(vector_indexed_segment_mask_vstart_fault_restart_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x3FF8);
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 0x80);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 8); // segment begins out of range.
    m.regs().v.reg[0] = {0b101, 0}; // lane 1 masked; lanes 0 and 2 active.
    for (unsigned field = 0; field < 2; ++field) {
        for (unsigned lane = 0; lane < 3; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8, 0xA0 + field * 0x10 + lane);
    }
    m.mem().template store<std::uint8_t>(0x3FF8, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF9, 0x61);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, indexed_segment(8, 2, false, false, 8, 3, 16, false));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 2 && m.regs().pc == code,
          "indexed segment load skips masked lanes and records the faulting segment index");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xB0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xFF,
          "vstart preserves earlier fields while vma marks every masked segment field");

    m.regs().x.st(3, 0x2500);
    set_vector_element(m.regs().v.reg, 16, 2, 8, 8);
    m.mem().template store<std::uint8_t>(0x2508, 0x72);
    m.mem().template store<std::uint8_t>(0x2509, 0x73);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16, false)),
          "indexed segment load restarts at the faulting segment after address repair");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0x73 &&
              m.regs().v.csr.vstart == 0,
          "restart loads every field of the segment and clears vstart");

    configure(m, (1u << 6) | (1u << 7), 3); // e8,m1; vta/vma; vl=3.
    m.regs().x.st(3, 0x3FF7);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 64, 8);
    set_vector_element(m.regs().v.reg, 16, 2, 64, ~std::uint64_t{0});
    m.regs().v.reg[0] = {0b011, 0}; // lanes 0/1 active; lane 2 masked.
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 3; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xA0u + field * 0x10u + lane);
    m.mem().template store<std::uint8_t>(0x3FF7, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF8, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x71); // lane 1 field 0.
    const auto ei64_segment = indexed_segment(64, 2, false, false, 8, 3, 16, false);
    trap = execute(m, ei64_segment);
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "EI64 indexed segment records vstart when its second field faults");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x71 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xB1 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xA2 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xB2,
          "EI64 segment fault preserves committed fields and untouched later lane");

    m.regs().x.st(3, 0x3FF0);
    m.mem().template store<std::uint8_t>(0x3FF8, 0x72);
    m.mem().template store<std::uint8_t>(0x3FF9, 0x73);
    check(!execute(m, ei64_segment),
          "EI64 indexed segment restarts after repairing the second-field address");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x73 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xFF &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "EI64 restart reloads both fields, skips masked address, and retires");
    configure(m, 2u, 1); // e8,m2; NF=5 makes NF*data EMUL exceed eight.
    trap = execute(m, indexed_segment(8, 5, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects NF times data EMUL above eight");
    configure(m, 1u, 1); // e8,m1; group crosses v31.
    trap = execute(m, indexed_segment(8, 2, true, true, 31, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects field groups extending beyond v31");
    configure(m, 2u, 1); // e8,m2; each field group requires m2 alignment.
    trap = execute(m, indexed_segment(8, 2, false, false, 9, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects misaligned data field groups");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code,
        indexed_segment(8, 2, false, false, 8, 3, 16));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment encoding is illegal when V is disabled");
}

CVMT_CASE(vector_indexed_segment_ei64_max_emul_masked_vstart_fault_restart) {
    vm64 m{0x4000};
    configure(m, (1u << 6) | (1u << 7), 4); // e8,m1; vta/vma; vl=4.
    m.regs().x.st(3, 0x3FF0);
    // EI64 has index EMUL=8 here. Lane 1 completes, lane 2 is masked and
    // points out of range, and lane 3 faults on its second field at 0x4000.
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0x1000);
    set_vector_element(m.regs().v.reg, 16, 1, 64, 0);
    set_vector_element(m.regs().v.reg, 16, 2, 64, 0x2000);
    set_vector_element(m.regs().v.reg, 16, 3, 64, 0xF);
    m.regs().v.reg[0] = {0b1010, 0}; // lane 1 and lane 3 active.
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xA0u + field * 0x10u + lane);
    m.mem().template store<std::uint8_t>(0x3FF0, 0x51);
    m.mem().template store<std::uint8_t>(0x3FF1, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x71);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x72);
    m.regs().v.csr.vstart = 1;

    const auto inst = indexed_segment(64, 2, false, false, 8, 3, 16, false);
    auto trap = execute(m, inst);
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 3 && m.regs().pc == code,
          "EI64 EMUL=8 indexed segment records the active faulting lane after nonzero vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA0 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xB0 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x51 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 8, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0xB3,
          "indexed segment fault preserves prestart, applies vma, and retains completed fields");

    m.regs().x.st(3, 0x2500);
    m.mem().template store<std::uint8_t>(0x250F, 0x72);
    m.mem().template store<std::uint8_t>(0x2510, 0x73);
    check(!execute(m, inst),
          "EI64 EMUL=8 indexed segment restarts from the saved lane after repair");
    check(get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x72 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0x73 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "indexed segment restart replays both faulting fields and retires");
}

CVMT_CASE(vector_indexed_segment_overlap_obeys_restart_and_eew_rules) {
    vm64 m{0x4000};
    configure(m, 0, 1); // e8,m1; two e8 fields.
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0);
    auto trap = execute(m, indexed_segment(8, 2, false, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment load rejects destination overlap with its index group");

    configure(m, 1u, 1); // e8,m2; EI16 index EMUL=m4, NF=2 data occupies v10-v13.
    m.regs().x.st(3, 0x2200);
    set_vector_element(m.regs().v.reg, 16, 0, 16, 4); // Disjoint index group v16-v19.
    m.mem().template store<std::uint8_t>(0x2204, 0x61);
    m.mem().template store<std::uint8_t>(0x2205, 0x72);
    check(!execute(m, indexed_segment(16, 2, false, false, 10, 3, 16)),
          "indexed segment load accepts disjoint EI16 m4 and NF=2 data groups");
    check(get_vector_element(m.regs().v.reg, 10, 0, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 12, 0, 8) == 0x72,
          "legal indexed segment load writes both separated data fields");

    configure(m, 1u, 2); // e8,m2; EI16 v8-v11 partially overlaps data v10-v13.
    for (unsigned reg = 10; reg < 14; ++reg)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, reg, lane, 8, 0xA0u + reg + lane);
    m.regs().v.csr.vstart = 1;
    const auto overlap_before = m.regs().v.reg;
    trap = execute(m, indexed_segment(16, 2, false, false, 10, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap) &&
              m.regs().v.reg == overlap_before && m.regs().v.csr.vstart == 1 &&
              m.regs().pc == code,
          "indexed segment load rejects partial overlap without changing data or restart state");

    configure(m, 0, 1); // Restore e8,m1 for the indexed-store cases below.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0); // same register is index and field 0.
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x5A);
    check(!execute(m, indexed_segment(8, 2, true, false, 8, 3, 8)),
          "indexed segment store permits overlapping operands with the same EEW");
    check(m.mem().template load<std::uint8_t>(0x2200).value == 0 &&
              m.mem().template load<std::uint8_t>(0x2201).value == 0x5A,
          "same-EEW indexed segment store uses the shared index and data register");

    configure(m, 1u << 3, 1); // e16,m1; EI8 index group overlaps e16 data group.
    trap = execute(m, indexed_segment(8, 2, true, false, 8, 3, 8));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment store rejects overlap when the shared register has different EEWs");
}

CVMT_CASE(vector_strided_load_store_all_widths_and_signed_stride) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2100);
    m.regs().x.st(4, 8);
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        configure(m, sew << 3, 3);
        m.regs().x.st(3, 0x2100);
        const unsigned bytes = eew / 8;
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            if (eew == 8) m.mem().template store<std::uint8_t>(0x2100 + i * 8, value);
            else if (eew == 16) m.mem().template store<std::uint16_t>(0x2100 + i * 8, value);
            else if (eew == 32) m.mem().template store<std::uint32_t>(0x2100 + i * 8, value);
            else m.mem().template store<std::uint64_t>(0x2100 + i * 8, value);
        }
        check(!execute(m, strided(eew, false, 8, 3, 4)), "vlse loads with the selected EEW and byte stride");
        for (unsigned i = 0; i < 3; ++i) {
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            std::uint64_t actual = 0;
            for (unsigned b = 0; b < bytes; ++b)
                actual |= static_cast<std::uint64_t>(get_byte(m.regs().v.reg, 8, i * bytes + b)) << (8 * b);
            check(actual == (value & (bytes == 8 ? ~std::uint64_t{0} : ((std::uint64_t{1} << (bytes * 8)) - 1))),
                  "vlse places elements in the correct vector byte lanes");
        }
        m.regs().x.st(3, 0x2200);
        check(!execute(m, strided(eew, true, 8, 3, 4)), "vsse stores with the selected EEW and byte stride");
        for (unsigned i = 0; i < 3; ++i) {
            std::uint64_t actual = 0;
            if (eew == 8) actual = m.mem().template load<std::uint8_t>(0x2200 + i * 8).value;
            else if (eew == 16) actual = m.mem().template load<std::uint16_t>(0x2200 + i * 8).value;
            else if (eew == 32) actual = m.mem().template load<std::uint32_t>(0x2200 + i * 8).value;
            else actual = m.mem().template load<std::uint64_t>(0x2200 + i * 8).value;
            const std::uint64_t value = 0x1020304050607080ull + i * 0x0101010101010101ull;
            check(actual == (value & (bytes == 8 ? ~std::uint64_t{0} : ((std::uint64_t{1} << (bytes * 8)) - 1))),
                  "vsse stores the expected element at each byte stride");
        }
    }

    configure(m, 0, 3);
    m.regs().x.st(3, 0x2302);
    m.regs().x.st(4, static_cast<std::uint64_t>(-1));
    m.mem().template store<std::uint8_t>(0x2302, 0xA2);
    m.mem().template store<std::uint8_t>(0x2301, 0xA1);
    m.mem().template store<std::uint8_t>(0x2300, 0xA0);
    check(!execute(m, strided(8, false, 9, 3, 4)), "vlse accepts a negative signed stride");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xA2 && get_byte(m.regs().v.reg, 9, 1) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 2) == 0xA0,
          "negative stride addresses descend by one byte");
}

CVMT_CASE(vector_strided_mask_vstart_fault_and_restart) {
    vm64 m{0x4000};
    configure(m, 0, 4);
    m.regs().x.st(3, 0x3FFA);
    m.regs().x.st(4, 2);
    m.regs().v.reg[0] = {0b0101, 0}; // i=1 and i=3 inactive
    m.mem().template store<std::uint8_t>(0x3FFC, 0x31);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x33);
    m.regs().v.csr.vstart = 1;
    auto trap = execute(m, strided(8, false, 10, 3, 4, false));
    check(!trap, "masked strided load skips invalid inactive addresses and resumes from vstart");
    check(get_byte(m.regs().v.reg, 10, 0) == 0 && get_byte(m.regs().v.reg, 10, 2) == 0x33,
          "strided load preserves prestart and writes the active restarted element");

    configure(m, 0, 3);
    m.regs().x.st(3, 0x3FFE);
    m.regs().x.st(4, 2);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x41);
    trap = execute(m, strided(8, false, 11, 3, 4));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "strided load returns the original fault at the first failing element");
    check(m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "strided load records the failing element and leaves PC unchanged");
    m.regs().x.st(3, 0x2400);
    m.mem().template store<std::uint8_t>(0x2402, 0x42);
    m.mem().template store<std::uint8_t>(0x2404, 0x43);
    check(!execute(m, strided(8, false, 11, 3, 4)), "strided load restarts at the saved element");
    check(get_byte(m.regs().v.reg, 11, 1) == 0x42 && get_byte(m.regs().v.reg, 11, 2) == 0x43,
          "restarted strided load uses the element's scaled signed offset");
}

CVMT_CASE(vector_strided_segment_load_store_signed_stride_and_fields) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned bytes = eew / 8u;
        const unsigned vl = eew == 64 ? 2u : 3u;
        configure(m, sew_code << 3, vl);
        for (const unsigned nf : {2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
            m.regs().x.st(3, 0x2300);
            const unsigned stride = nf * bytes + 8u;
            m.regs().x.st(4, stride);
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    const auto value = std::uint64_t{0x20u * f + i + 1u};
                    set_vector_element(m.regs().v.reg, 8 + f, i, eew, value);
                    for (unsigned b = 0; b < bytes; ++b)
                        m.mem().template store<std::uint8_t>(0x2300 + i * stride + f * bytes + b,
                            static_cast<std::uint8_t>(value >> (b * 8u)));
                }
            check(!execute(m, strided_segment(eew, nf, false, 8, 3, 4)),
                  "strided segment load handles each EEW and NF");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    check(get_vector_element(m.regs().v.reg, 8 + f, i, eew) == 0x20u * f + i + 1u,
                          "strided segment loads each interleaved field");
                }
            check(!execute(m, strided_segment(eew, nf, true, 8, 3, 4)),
                  "strided segment store handles each EEW and NF");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned f = 0; f < nf; ++f) {
                    std::uint64_t actual = 0;
                    for (unsigned b = 0; b < bytes; ++b)
                        actual |= static_cast<std::uint64_t>(m.mem().template load<std::uint8_t>(
                            0x2300 + i * stride + f * bytes + b).value) << (b * 8u);
                    check(actual == 0x20u * f + i + 1u,
                          "strided segment store writes each field at its scaled offset");
                }
        }
    }

    constexpr unsigned negative_vl = 3;
    configure(m, 0, negative_vl);
    m.regs().x.st(3, 0x2404);
    m.regs().x.st(4, static_cast<std::uint64_t>(-4));
    for (unsigned i = 0; i < negative_vl; ++i) {
        m.mem().template store<std::uint8_t>(0x2404 - i * 4, 0x40 + i);
        m.mem().template store<std::uint8_t>(0x2405 - i * 4, 0x50 + i);
    }
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)),
          "negative strided segment load wraps signed stride at XLEN");
    check(get_byte(m.regs().v.reg, 8, 2) == 0x42 && get_byte(m.regs().v.reg, 9, 2) == 0x52,
          "negative stride addresses all fields relative to each segment");
}

CVMT_CASE(vector_strided_segment_xlen_wrap) {
    vm64 m{0x4000};
    configure(m, 0, 2);
    m.regs().v.reg[0] = {0b10, 0};
    m.regs().x.st(3, static_cast<std::uint64_t>(-8));
    m.regs().x.st(4, 8);
    m.mem().template store<std::uint8_t>(0, 0x71);
    m.mem().template store<std::uint8_t>(1, 0x72);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4, false)),
          "XLEN wrapped segment address is accessed after the masked first segment");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x71 && get_byte(m.regs().v.reg, 9, 1) == 0x72,
          "segment base plus stride wraps at XLEN before adding field offset");
}

CVMT_CASE(vector_strided_segment_mask_vstart_fault_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 2);
    m.regs().x.st(3, 0x3FFC);
    m.regs().x.st(4, 4);
    m.regs().v.reg[0] = {0b01, 0};
    m.mem().template store<std::uint16_t>(0x3FFC, 0xABCD);
    check(!execute(m, strided_segment(16, 2, false, 8, 3, 4, false)),
          "masked segment skips all out-of-range field accesses");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "masked out-of-range segment applies vma without faulting");
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 3);
    m.regs().x.st(3, 0x2500);
    m.regs().x.st(4, 8);
    m.regs().v.reg[0] = {0b101, 0};
    for (unsigned f = 0; f < 2; ++f)
        for (unsigned i = 0; i < 4; ++i)
            set_vector_element(m.regs().v.reg, 8 + f, i, 16, 0x1111 + i);
    m.mem().template store<std::uint16_t>(0x2500, 0xA001);
    m.mem().template store<std::uint16_t>(0x2502, 0xA002);
    m.mem().template store<std::uint16_t>(0x2508, 0xA003);
    m.mem().template store<std::uint16_t>(0x250A, 0xA004);
    check(!execute(m, strided_segment(16, 2, false, 8, 3, 4, false)),
          "mask skips every field of an inactive segment");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "vma applies to each field in a masked segment");
    check(get_vector_element(m.regs().v.reg, 8, 3, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 3, 16) == 0xFFFF,
          "vta applies to all segment field tails");

    configure(m, 1u << 3, 3);
    m.regs().x.st(3, 0x3FFC);
    m.regs().x.st(4, 4);
    m.regs().v.csr.vstart = 0;
    m.mem().template store<std::uint8_t>(0x3FFC, 0x61);
    m.mem().template store<std::uint8_t>(0x3FFD, 0x62);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0xAA);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0xBB);
    auto trap = execute(m, strided_segment(8, 2, false, 8, 3, 4));
    check(trap && m.regs().v.csr.vstart == 1 && m.regs().pc == code,
          "field fault records segment index and preserves instruction PC");
    check(get_byte(m.regs().v.reg, 8, 1) == 0xAA && get_byte(m.regs().v.reg, 9, 1) == 0xBB,
          "faulting segment does not commit partial load fields");
    m.regs().x.st(3, 0x3FF0);
    m.regs().x.st(4, 2);
    m.mem().template store<std::uint8_t>(0x3FF2, 0x71);
    m.mem().template store<std::uint8_t>(0x3FF3, 0x72);
    m.mem().template store<std::uint8_t>(0x3FF4, 0x81);
    m.mem().template store<std::uint8_t>(0x3FF5, 0x82);
    check(!execute(m, strided_segment(8, 2, false, 8, 3, 4)) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "strided segment resumes at vstart and retires after the address is repaired");
    check(get_byte(m.regs().v.reg, 8, 1) == 0x71 && get_byte(m.regs().v.reg, 9, 1) == 0x72 &&
              get_byte(m.regs().v.reg, 8, 2) == 0x81 && get_byte(m.regs().v.reg, 9, 2) == 0x82,
          "restart completes every field from the faulting segment onward");

    configure(m, 0, 2); // e8,m1 gives EMUL=8 for EEW=64.
    trap = execute(m, strided_segment(64, 2, false, 8, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects NF times EMUL above eight");
    trap = execute(m, strided_segment(16, 2, false, 31, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects register groups extending beyond v31");
    trap = execute(m, strided_segment(16, 2, false, 9, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects misaligned field EMUL groups");
    trap = execute(m, strided_segment(16, 2, false, 8, 3, 4) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment rejects reserved mew encoding");

    configure(m, 0, 1); // e8,m1; EEW=16 gives EMUL=2 and a multi-register destination.
    m.regs().x.st(3, 0x2200);
    m.regs().x.st(4, 2);
    trap = execute(m, strided_segment(16, 2, false, 0, 3, 4, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked strided segment load rejects a destination group overlapping v0");
    check(!execute(m, strided_segment(16, 2, false, 0, 3, 4, true)),
          "unmasked strided segment load accepts a destination group starting at v0");
    trap = execute(m, strided_segment(16, 2, true, 0, 3, 4, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked strided segment store rejects source group overlapping mask register v0");
    check(!execute(m, strided_segment(16, 2, true, 0, 3, 4, true)),
          "unmasked strided segment store accepts source group starting at v0");
    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, strided_segment(16, 2, false, 8, 3, 4));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "strided segment remains illegal when V is disabled");
}

CVMT_CASE(vector_segment_stores_vstart_equal_vl_skip_invalid_addresses) {
    vm64 m{0x4000};
    configure(m, 0u, 2u); // e8,m1, two segments
    m.regs().x.st(3, 0x5000); // outside RAM; any field access must fault
    m.regs().v.csr.vstart = 2;
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0x20u + field * 16u + lane);
    check(!execute(m, segment(8, 2, true, 8, 3)),
          "unit-stride segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty unit-stride segment store clears vstart and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000); // outside RAM; any field access must fault
    m.regs().x.st(4, 1);
    m.regs().v.csr.vstart = 2;
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0x40u + field * 16u + lane);
    check(!execute(m, strided_segment(8, 2, true, 8, 3, 4)),
          "strided segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty strided segment store clears vstart and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    m.regs().v.csr.vl = 2;
    set_vector_element(m.regs().v.reg, 12, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 12, 1, 8, 4);
    check(!execute(m, indexed_segment(8, 2, true, false, 8, 3, 12)),
          "indexed segment store with vstart equal to vl performs no access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty indexed segment store clears vstart and retires");
}

CVMT_CASE(vlm_vsm_vstart_beyond_packed_length_skips_access) {
    vm64 m{0x4000};
    configure(m, 0u, 8u); // e8,m1: mask transfer EVL is one byte, VLMAX is 16.
    m.regs().x.st(3, 0x5000); // Any attempted memory access must fault.
    m.regs().v.csr.vstart = 2; // Above packed transfer EVL, within legal VLMAX range.
    set_byte(m.regs().v.reg, 9, 0, 0xA1);
    set_byte(m.regs().v.reg, 9, 1, 0xB2);
    check(!execute(m, vlm(9, 3)),
          "vlm with vstart beyond packed length skips memory access");
    check(get_byte(m.regs().v.reg, 9, 0) == 0xA1 &&
              get_byte(m.regs().v.reg, 9, 1) == 0xB2 &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty vlm preserves prestart bytes, clears vstart, and retires");

    configure(m, 0u, 8u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    m.regs().pc = code;
    check(!execute(m, vsm(9, 3)),
          "vsm with vstart beyond packed length skips memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "empty vsm clears vstart and retires without touching memory");
}

CVMT_CASE(vector_loads_vstart_equal_vl_skip_invalid_addresses) {
    vm64 m{0x4000};
    configure(m, 0u, 2u); // e8,m1; vl=2.
    m.regs().x.st(3, 0x5000); // outside RAM; any access must fault
    m.regs().x.st(4, 1);
    m.regs().v.csr.vstart = 2;
    for (unsigned lane = 0; lane < 16; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xA0u + lane);
    check(!execute(m, strided(8, false, 8, 3, 4)),
          "strided load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xA0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xA1,
          "empty strided load preserves destination, clears vstart, and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    set_vector_element(m.regs().v.reg, 12, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 12, 1, 8, 4);
    for (unsigned lane = 0; lane < 16; ++lane)
        set_vector_element(m.regs().v.reg, 8, lane, 8, 0xB0u + lane);
    check(!execute(m, indexed(8, false, 8, 3, 12)),
          "indexed load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xB0 &&
              get_byte(m.regs().v.reg, 8, 1) == 0xB1,
          "empty indexed load preserves destination, clears vstart, and retires");

    configure(m, 0u, 2u);
    m.regs().x.st(3, 0x5000);
    m.regs().v.csr.vstart = 2;
    set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
    set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 16; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                               0xC0u + field * 16u + lane);
    check(!execute(m, indexed_segment(8, 2, false, false, 8, 3, 16)),
          "indexed segment load with vstart equal to vl performs no memory access");
    check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
              get_byte(m.regs().v.reg, 8, 0) == 0xC0 &&
              get_byte(m.regs().v.reg, 9, 0) == 0xD0,
          "empty indexed segment load preserves fields, clears vstart, and retires");

    const auto empty_segment_load = [&](std::uint32_t inst, const char* label) {
        configure(m, 0u, 2u);
        m.regs().x.st(3, 0x5000);
        m.regs().x.st(4, 1);
        m.regs().v.csr.vl = 2;
        m.regs().v.csr.vstart = 2;
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0xE0u + field * 16u + lane);
        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4 &&
                  get_byte(m.regs().v.reg, 8, 0) == 0xE0 &&
                  get_byte(m.regs().v.reg, 9, 0) == 0xF0,
              "empty segment load preserves fields, clears vstart, and retires");
    };
    empty_segment_load(segment(8, 2, false, 8, 3),
                       "unit-stride segment load at vstart=vl performs no memory access");
    empty_segment_load(strided_segment(8, 2, false, 8, 3, 4),
                       "strided segment load at vstart=vl performs no memory access");
    empty_segment_load(indexed_segment(8, 2, false, false, 8, 3, 16),
                       "unordered indexed segment load at vstart=vl performs no access");
    empty_segment_load(indexed_segment(8, 2, false, true, 8, 3, 16),
                       "ordered indexed segment load at vstart=vl performs no access");
}

CVMT_CASE(vector_memory_vstart_greater_than_vl_skips_body_and_tail) {
    vm64 m{0x4000};
    constexpr unsigned vtype = (1u << 6); // e8,m1 with tail-agnostic enabled.

    const auto load_with_empty_body = [&](std::uint32_t inst, const char* label) {
        configure(m, vtype, 2);
        m.regs().x.st(3, 0x5000); // Invalid address: any load attempt must fault.
        m.regs().v.csr.vstart = 3; // vstart > vl, but still below VLMAX.
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0x30u + field * 16u + lane);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);

        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "load with vstart greater than vl clears vstart and retires");
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                check(get_vector_element(m.regs().v.reg, 8 + field, lane, 8) ==
                          0x30u + field * 16u + lane,
                      "empty load body preserves destination and tail elements");
    };
    load_with_empty_body(segment(8, 2, false, 8, 3),
                         "unit-stride segment load with vstart greater than vl skips access");
    load_with_empty_body(indexed_segment(8, 2, false, false, 8, 3, 16),
                         "indexed segment load with vstart greater than vl skips access");

    const auto store_with_empty_body = [&](std::uint32_t inst, const char* label) {
        configure(m, vtype, 2);
        m.regs().x.st(3, 0x2200);
        m.regs().v.csr.vstart = 3;
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 16; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 8,
                                   0x60u + field * 16u + lane);
        set_vector_element(m.regs().v.reg, 16, 0, 8, 0);
        set_vector_element(m.regs().v.reg, 16, 1, 8, 4);
        for (unsigned byte = 0; byte < 16; ++byte)
            m.mem().template store<std::uint8_t>(0x2200 + byte,
                                                  static_cast<std::uint8_t>(0xA0 + byte));

        check(!execute(m, inst), label);
        check(m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
              "store with vstart greater than vl clears vstart and retires");
        for (unsigned byte = 0; byte < 16; ++byte)
            check(m.mem().template load<std::uint8_t>(0x2200 + byte).value == 0xA0 + byte,
                  "empty store body leaves memory unchanged");
    };
    store_with_empty_body(segment(8, 2, true, 8, 3),
                          "unit-stride segment store with vstart greater than vl is empty");
    store_with_empty_body(indexed_segment(8, 2, true, false, 8, 3, 16),
                          "indexed segment store with vstart greater than vl is empty");
}

CVMT_CASE(vector_masked_memory_sources_cannot_overlap_v0) {
    vm64 m{0x4000};
    configure(m, 2u << 3, 1); // e32,m1; vector data and index EEWs differ from mask EEW=1.
    const auto expect_illegal = [&](std::uint32_t inst, const char* message) {
        const auto trap = execute(m, inst);
        check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap), message);
    };

    expect_illegal(vse32(0, 3, false),
                   "masked unit-stride store rejects data source v0");
    expect_illegal(strided(32, true, 0, 3, 4, false),
                   "masked strided store rejects data source v0");
    expect_illegal(segment(32, 2, true, 0, 3, false),
                   "masked unit-stride segment store rejects data group v0");
    expect_illegal(strided_segment(32, 2, true, 0, 3, 4, false),
                   "masked strided segment store rejects data group v0");
    expect_illegal(indexed(32, true, 8, 3, 0, false),
                   "masked indexed store rejects index source v0");
    expect_illegal(indexed(32, true, 0, 3, 16, false),
                   "masked indexed store rejects data source v0");
    expect_illegal(indexed_segment(32, 2, true, false, 8, 3, 0, false),
                   "masked indexed segment store rejects index source v0");
    expect_illegal(indexed_segment(32, 2, true, true, 8, 3, 0, false),
                   "masked ordered indexed segment store rejects index source v0");
    check(!execute(m, indexed(32, true, 8, 3, 8, true)),
          "indexed store permits same-EEW data and index source overlap");
    expect_illegal(indexed(8, true, 8, 3, 8, true),
                   "indexed store rejects overlapping source groups with different EEWs");
    check(!execute(m, indexed_segment(32, 2, true, false, 8, 3, 8, true)),
          "indexed segment store permits same-EEW data and index source overlap");
    expect_illegal(indexed_segment(8, 2, true, false, 8, 3, 8, true),
                   "indexed segment store rejects overlapping source groups with different EEWs");

    configure(m, 1u, 0); // e8,m2; EI16 has EMUL=4, overlapping data groups begin at v10.
    expect_illegal(indexed_segment(16, 2, true, false, 10, 3, 8, true),
                   "indexed segment store rejects partial cross-register overlap at different EEWs");
    check(!execute(m, indexed_segment(16, 2, true, false, 16, 3, 8, true)),
          "indexed segment store accepts disjoint groups after partial-overlap validation");

    expect_illegal(indexed(32, false, 8, 3, 0, false),
                   "masked indexed load rejects index source v0");
    expect_illegal(indexed_segment(32, 2, false, false, 8, 3, 0, false),
                   "masked indexed segment load rejects index source v0");
}

CVMT_CASE(vector_unit_stride_segment_load_store_all_widths_and_fields) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned vl = eew == 64 ? 2u : 3u;
        configure(m, sew_code << 3, vl);
        m.regs().x.st(3, 0x2200);
        for (unsigned nf = 2; nf <= 8; ++nf) {
            const unsigned bytes = eew / 8;
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const std::uint64_t value = 0x10u * field + i + 1u;
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, value);
                    const auto addr = 0x2200u + (i * nf + field) * bytes;
                    for (unsigned b = 0; b < bytes; ++b)
                        m.mem().template store<std::uint8_t>(addr + b,
                            static_cast<std::uint8_t>(value >> (b * 8)));
                }
            check(!execute(m, segment(eew, nf, false, 8, 3)),
                  "segment load accepts each NF/EEW combination and interleaved layout");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const auto expected = std::uint64_t{0x10u * field + i + 1u};
                    check(get_vector_element(m.regs().v.reg, 8 + field, i, eew) == expected,
                          "segment load writes each field to its corresponding vector register");
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, expected ^ 0x55u);
                }
            check(!execute(m, segment(eew, nf, true, 8, 3)),
                  "segment store accepts each NF/EEW combination");
            for (unsigned i = 0; i < vl; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const auto addr = 0x2200u + (i * nf + field) * bytes;
                    std::uint64_t got = 0;
                    for (unsigned b = 0; b < bytes; ++b)
                        got |= static_cast<std::uint64_t>(m.mem().template load<std::uint8_t>(addr + b).value) << (b * 8);
                    const auto expected = std::uint64_t{0x10u * field + i + 1u} ^ 0x55u;
                    check(got == expected, "segment store interleaves fields by segment");
                }
        }
    }
}

CVMT_CASE(vector_unit_stride_segment_mask_vstart_tail_and_validation) {
    vm64 m{0x4000};
    configure(m, (1u << 3) | (1u << 6) | (1u << 7), 3);
    m.regs().x.st(3, 0x2200);
    m.regs().v.reg[0] = {0b101, 0};
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 16, 0x1111 + lane);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint16_t>(0x2200 + i * 2, 0xA000 + i);
    check(!execute(m, segment(16, 2, false, 8, 3, false)),
          "masked segment load skips every field in inactive segment");
    check(get_vector_element(m.regs().v.reg, 8, 1, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 16) == 0xFFFF,
          "vma marks all fields of a masked segment agnostic");
    check(get_vector_element(m.regs().v.reg, 8, 3, 16) == 0xFFFF &&
              get_vector_element(m.regs().v.reg, 9, 3, 16) == 0xFFFF,
          "vta marks each field tail through VLMAX agnostic");

    configure(m, 1u << 3, 3);
    m.regs().v.csr.vstart = 1;
    set_vector_element(m.regs().v.reg, 8, 0, 16, 0xAAAA);
    set_vector_element(m.regs().v.reg, 9, 0, 16, 0xBBBB);
    check(!execute(m, segment(16, 2, false, 8, 3)), "segment load resumes at vstart");
    check(get_vector_element(m.regs().v.reg, 8, 0, 16) == 0xAAAA &&
              get_vector_element(m.regs().v.reg, 9, 0, 16) == 0xBBBB,
          "segments before vstart remain unchanged");

    configure(m, 0, 3); // e8,m1 gives EMUL=8 for EEW=64.
    auto trap = execute(m, segment(64, 2, false, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects NFIELDS times EMUL above eight");
    trap = execute(m, segment(16, 2, false, 31, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects field registers extending beyond v31");
    trap = execute(m, segment(16, 2, false, 9, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects misaligned EMUL register groups");
    trap = execute(m, segment(16, 2, false, 8, 3) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment rejects reserved mew encoding");

    configure(m, 0, 1); // e8,m1; EEW=16 gives EMUL=2 and a multi-register destination.
    m.regs().x.st(3, 0x2200);
    trap = execute(m, segment(16, 2, false, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked unit-stride segment load rejects a destination group overlapping v0");
    check(!execute(m, segment(16, 2, false, 0, 3, true)),
          "unmasked unit-stride segment load accepts a destination group starting at v0");
    trap = execute(m, segment(16, 2, true, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked unit-stride segment store rejects data group overlapping mask register v0");
    check(!execute(m, segment(16, 2, true, 0, 3, true)),
          "unmasked unit-stride segment store accepts data group starting at v0");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, segment(16, 2, false, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment instructions remain illegal when V is disabled");
}

CVMT_CASE(vector_segment_fractional_emul_tail_covers_physical_register) {
    vm64 m{0x4000};
    const auto initialize = [&] {
        configure(m, (2u << 3) | 7u | (1u << 6), 1); // e32,mf2,vl=1,vta=1
        m.regs().x.st(3, 0x2200);
        m.regs().x.st(4, 8);
        m.mem().template store<std::uint32_t>(0x2200, 0x11223344u);
        m.mem().template store<std::uint32_t>(0x2204, 0x55667788u);
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 0; lane < 4; ++lane)
                set_vector_element(m.regs().v.reg, 8 + field, lane, 32,
                                   0xA0000000u + field * 0x100u + lane);
    };
    const auto check_tail = [&](const char* context) {
        check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
                  get_vector_element(m.regs().v.reg, 9, 0, 32) == 0x55667788u,
              std::string(context) + " loads the active fields");
        for (unsigned field = 0; field < 2; ++field)
            for (unsigned lane = 1; lane < 4; ++lane)
                check(get_vector_element(m.regs().v.reg, 8 + field, lane, 32) == 0xFFFFFFFFu,
                      std::string(context) + " makes the fractional physical-register tail agnostic");
    };

    initialize();
    check(!execute(m, segment(32, 2, false, 8, 3)),
          "unit-stride fractional-EMUL segment load executes");
    check_tail("unit-stride segment load");

    initialize();
    check(!execute(m, strided_segment(32, 2, false, 8, 3, 4)),
          "strided fractional-EMUL segment load executes");
    check_tail("strided segment load");

    initialize();
    check(!execute(m, segment_ff(32, 2, 8, 3)),
          "fault-only-first fractional-EMUL segment load executes");
    check_tail("fault-only-first segment load");

    configure(m, (2u << 3) | 7u | (1u << 6), 3); // e32,mf2,vl=3,vta=1
    m.regs().x.st(3, 0x3FF8);
    m.mem().template store<std::uint32_t>(0x3FF8, 0x11223344u);
    m.mem().template store<std::uint32_t>(0x3FFC, 0x55667788u);
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 0; lane < 4; ++lane)
            set_vector_element(m.regs().v.reg, 8 + field, lane, 32,
                               0xA0000000u + field * 0x100u + lane);
    check(!execute(m, segment_ff(32, 2, 8, 3)),
          "fractional-EMUL segment FOF suppresses a later out-of-range segment");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0,
          "fractional-EMUL segment FOF shortens vl at the faulting segment");
    check(get_vector_element(m.regs().v.reg, 8, 0, 32) == 0x11223344u &&
              get_vector_element(m.regs().v.reg, 9, 0, 32) == 0x55667788u,
          "fractional-EMUL segment FOF retains the completed segment");
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned lane = 1; lane < 4; ++lane)
            check(get_vector_element(m.regs().v.reg, 8 + field, lane, 32) == 0xFFFFFFFFu,
                  "fractional-EMUL segment FOF agnostic-fills physical tail after shortening vl");
}

CVMT_CASE(vector_unit_stride_segment_fault_only_first_all_nf_eew_and_tail) {
    vm64 m{0x4000};
    for (const unsigned eew : {8u, 16u, 32u, 64u}) {
        const unsigned sew_code = eew == 8 ? 0u : eew == 16 ? 1u : eew == 32 ? 2u : 3u;
        const unsigned bytes = eew / 8;
        configure(m, sew_code << 3, 2);
        m.regs().x.st(3, 0x2200);
        for (unsigned nf = 2; nf <= 8; ++nf) {
            for (unsigned i = 0; i < 2; ++i)
                for (unsigned field = 0; field < nf; ++field) {
                    const std::uint64_t value = 0x10u * (field + 1) + i + 1;
                    const auto address = 0x2200 + (i * nf + field) * bytes;
                    if (eew == 8) m.mem().template store<std::uint8_t>(address, value);
                    else if (eew == 16) m.mem().template store<std::uint16_t>(address, value);
                    else if (eew == 32) m.mem().template store<std::uint32_t>(address, value);
                    else m.mem().template store<std::uint64_t>(address, value);
                    set_vector_element(m.regs().v.reg, 8 + field, i, eew, 0xCC);
                }
            check(!execute(m, segment_ff(eew, nf, 8, 3)),
                  "segment fault-only-first loads every NF and EEW combination");
            check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0,
                  "successful segment fault-only-first preserves vl and clears vstart");
            for (unsigned i = 0; i < 2; ++i)
                for (unsigned field = 0; field < nf; ++field)
                    check(get_vector_element(m.regs().v.reg, 8 + field, i, eew) ==
                              0x10u * (field + 1) + i + 1,
                          "segment fault-only-first writes each field to its register group");
        }
    }

    configure(m, (1u << 6), 4); // e8,m1, vta=1
    m.regs().x.st(3, 0x3FF8);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned f = 0; f < 3; ++f)
            set_vector_element(m.regs().v.reg, 8 + f, i, 8, 0xA0 + f);
    for (unsigned i = 0; i < 6; ++i)
        m.mem().template store<std::uint8_t>(0x3FF8 + i, 0x40 + i);
    check(!execute(m, segment_ff(8, 3, 8, 3)),
          "later segment fault is suppressed after prior segments complete");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 && m.regs().pc == code + 4,
          "suppressed segment fault trims vl to its segment index and retires");
    for (unsigned f = 0; f < 3; ++f)
        check(get_vector_element(m.regs().v.reg, 8 + f, 2, 8) == 0xFF,
              "vta marks all fields from the shortened vl as agnostic");

    configure(m, 0, 2); // vta=0, expose implementation's partial-field commit order.
    m.regs().x.st(3, 0x3FFB);
    for (unsigned f = 0; f < 3; ++f) {
        set_vector_element(m.regs().v.reg, 8 + f, 1, 8, 0xA0 + f);
        m.mem().template store<std::uint8_t>(0x3FFB + 3 + f, 0x61 + f);
    }
    check(!execute(m, segment_ff(8, 3, 8, 3)),
          "later segment's field fault is suppressed");
    check(m.regs().v.csr.vl == 1 &&
              get_vector_element(m.regs().v.reg, 8, 1, 8) == 0x61 &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0x62 &&
              get_vector_element(m.regs().v.reg, 10, 1, 8) == 0xA2,
          "earlier fields in the faulting segment commit while the faulting field is unchanged");

    configure(m, 0, 1);
    m.regs().x.st(3, 0x3FFF);
    m.mem().template store<std::uint8_t>(0x3FFF, 0x71);
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0xA1);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0xA2);
    auto trap = execute(m, segment_ff(8, 2, 8, 3));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap) &&
              m.regs().v.csr.vstart == 0 && m.regs().pc == code &&
              get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x71 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0xA2,
          "fault in the first segment traps precisely after earlier fields commit");

    configure(m, 0, 1);
    trap = execute(m, segment_ff(16, 2, 8, 3) | (1u << 28));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects reserved mew encoding");
    trap = execute(m, segment_ff(16, 2, 9, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects misaligned EMUL register groups");
    trap = execute(m, segment_ff(64, 2, 8, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first rejects NF times EMUL above eight");
    trap = execute(m, segment_ff(8, 2, 0, 3, false));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "masked segment fault-only-first rejects a destination overlapping v0");

    vm64_no_v no_v{0x4000};
    no_v.mem().template store<std::uint32_t>(code, segment_ff(8, 2, 8, 3));
    no_v.regs().pc = code;
    trap = no_v.step();
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "segment fault-only-first is illegal when V is disabled");
}

CVMT_CASE(vector_segment_fault_only_first_masked_before_first_active_fault) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1; vma=0, vta=0.
    m.regs().v.reg[0] = {0b10u, 0}; // lane 0 masked; lane 1 active.
    m.regs().x.st(3, 0x4000); // First field of lane 1 is outside RAM.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x42);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x53);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x64);

    check(!execute(m, segment_ff(8, 2, 8, 3, false)),
          "segment FOF suppresses a first-active-element fault after a masked element");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "masked lane is skipped, later first field fault shortens vl and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "vma=0 preserves both fields of the masked lane before the fault");
    // Segment FOF permits implementation-dependent writeback among fields of
    // the faulting element, so lane 1 is deliberately not checked here.
}

CVMT_CASE(vector_segment_fault_only_first_vstart_lane_fault_is_suppressed) {
    vm64 m{0x4000};
    configure(m, 0, 3); // e8,m1; vta=0, vl=3.
    m.regs().v.csr.vstart = 1;
    m.regs().x.st(3, 0x4000); // Both fields of lane 1 are outside RAM.
    set_vector_element(m.regs().v.reg, 8, 0, 8, 0x31);
    set_vector_element(m.regs().v.reg, 9, 0, 8, 0x42);
    set_vector_element(m.regs().v.reg, 8, 1, 8, 0x53);
    set_vector_element(m.regs().v.reg, 9, 1, 8, 0x64);

    check(!execute(m, segment_ff(8, 2, 8, 3)),
          "segment FOF suppresses a fault at nonzero-vstart lane index one");
    check(m.regs().v.csr.vl == 1 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "segment FOF trims vl to the architectural fault index and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x42,
          "segment FOF preserves every field in the prestart lane");
    // Segment FOF permits implementation-dependent writes among fields of
    // the faulting lane; lane 1 is intentionally not asserted.
}

CVMT_CASE(vector_segment_fault_only_first_mask_vstart_and_fault_interaction) {
    vm64 m{0x4000};
    configure(m, 1u << 7, 4); // e8,m1; vma=1, vta=0.
    m.regs().v.csr.vstart = 1;
    m.regs().v.reg[0] = {0b1101u, 0}; // lane 1 masked; lanes 2 and 3 active.
    m.regs().x.st(3, 0x3FFDu);
    m.mem().template store<std::uint8_t>(0x3FFD, 0x41);
    m.mem().template store<std::uint8_t>(0x3FFE, 0x42);
    for (unsigned field = 0; field < 2; ++field) {
        set_vector_element(m.regs().v.reg, 8 + field, 0, 8, 0x10 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 1, 8, 0x20 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 2, 8, 0x30 + field);
        set_vector_element(m.regs().v.reg, 8 + field, 3, 8, 0x40 + field);
    }

    check(!execute(m, segment_ff(8, 2, 8, 3, false)),
          "segment fault-only-first suppresses a later active lane fault after vstart");
    check(m.regs().v.csr.vl == 2 && m.regs().v.csr.vstart == 0 &&
              m.regs().pc == code + 4,
          "masked lane does not become a fault; later segment fault shortens vl and retires");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0x10 &&
              get_vector_element(m.regs().v.reg, 9, 0, 8) == 0x11,
          "segment FOF preserves prestart lane fields");
    check(get_vector_element(m.regs().v.reg, 8, 1, 8) == 0xFF &&
              get_vector_element(m.regs().v.reg, 9, 1, 8) == 0xFF,
          "segment FOF applies vma to both fields in the masked lane");
    check(get_vector_element(m.regs().v.reg, 8, 2, 8) == 0x30 &&
              get_vector_element(m.regs().v.reg, 9, 2, 8) == 0x31 &&
              get_vector_element(m.regs().v.reg, 8, 3, 8) == 0x40 &&
              get_vector_element(m.regs().v.reg, 9, 3, 8) == 0x41,
          "segment FOF leaves faulting and vta-undisturbed tail fields unchanged");
}

CVMT_CASE(vector_segment_widening_eew_emul_boundary_matrix) {
    vm64 m{0x4000};
    m.regs().x.st(3, 0x2200);
    m.regs().x.st(4, 8);

    // e8,m1 with EEW=32 gives data EMUL=4. NF=2 reaches the
    // architectural NF*EMUL limit exactly, and the last legal base is v24.
    configure(m, 0, 2);
    for (unsigned lane = 0; lane < 2; ++lane) {
        m.mem().template store<std::uint32_t>(0x2200 + lane * 8, 0x11223340u + lane);
        m.mem().template store<std::uint32_t>(0x2204 + lane * 8, 0x55667780u + lane);
    }
    auto trap = execute(m, segment(32, 2, false, 24, 3));
    check(!trap, "widening unit segment accepts NF times EMUL equal to eight at v24");
    check(get_vector_element(m.regs().v.reg, 24, 0, 32) == 0x11223340u &&
              get_vector_element(m.regs().v.reg, 28, 1, 32) == 0x55667781u,
          "widening unit segment maps fields into aligned four-register groups");
    check(!execute(m, strided_segment(32, 2, false, 24, 3, 4)),
          "widening strided segment accepts the same exact EMUL boundary");
    check(get_vector_element(m.regs().v.reg, 24, 1, 32) == 0x11223341u &&
              get_vector_element(m.regs().v.reg, 28, 1, 32) == 0x55667781u,
          "widening strided segment transfers each field at the configured stride");

    trap = execute(m, segment(32, 3, false, 24, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening unit segment rejects NF times EMUL above eight");
    trap = execute(m, strided_segment(32, 2, false, 28, 3, 4));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening strided segment rejects a final field group extending beyond v31");
    trap = execute(m, segment(32, 2, false, 25, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "widening unit segment rejects a base misaligned to data EMUL");

    // e8,m1 with EEW=64 gives EMUL=8; a single field group at v24
    // is legal, while adding a second field exceeds the total group limit.
    configure(m, 0, 2);
    m.mem().template store<std::uint64_t>(0x2200, 0x0123456789ABCDEFull);
    trap = execute(m, segment(64, 1, false, 24, 3));
    check(!trap && get_vector_element(m.regs().v.reg, 24, 0, 64) ==
                      0x0123456789ABCDEFull,
          "EEW=64 segment accepts its maximum legal EMUL=8 field group");
    trap = execute(m, segment(64, 2, false, 24, 3));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "EEW=64 segment rejects a second field beyond the EMUL limit");
}

CVMT_CASE(vector_indexed_segment_register_group_boundary_matrix) {
    vm64 m{0x4000};
    configure(m, 0, 2); // e8,m1: indexed segment data EMUL=1.
    m.regs().x.st(3, 0x2300);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    for (unsigned field = 0; field < 8; ++field)
        m.mem().template store<std::uint8_t>(0x2300 + field,
                                             static_cast<std::uint8_t>(0x40 + field));

    // NF=8 places the final field in v31, the last legal destination register.
    auto trap = execute(m, indexed_segment(64, 8, false, false, 24, 3, 16));
    check(!trap, "indexed segment accepts eight fields ending at v31");
    bool final_field_loaded = true;
    for (unsigned field = 0; field < 8; ++field)
        final_field_loaded &= get_vector_element(m.regs().v.reg, 24 + field, 0, 8) ==
                              0x40 + field;
    check(final_field_loaded,
          "indexed segment loads every field through the final legal vector register");

    trap = execute(m, indexed_segment(64, 8, false, true, 25, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "ordered indexed segment rejects an eight-field group extending beyond v31");

    // EI64 reaches the exact index EMUL=8 limit at e8,m1. The adjacent
    // e8,m2 configuration makes index EMUL=16 and must be rejected, even
    // though its one-field data group is otherwise legal.
    configure(m, 0, 1); // e8,m1; data EMUL=1 and EI64 index EMUL=8.
    m.regs().x.st(3, 0x2300);
    set_vector_element(m.regs().v.reg, 16, 0, 64, 0);
    m.mem().template store<std::uint8_t>(0x2300, 0xA7);
    trap = execute(m, indexed_segment(64, 1, false, false, 8, 3, 16));
    check(!trap, "indexed segment accepts index EMUL equal to the maximum legal value eight");
    check(get_vector_element(m.regs().v.reg, 8, 0, 8) == 0xA7,
          "indexed segment at index EMUL eight loads its selected data field");

    configure(m, 1u, 1); // e8,m2; data EMUL=2, index EMUL=16.
    trap = execute(m, indexed_segment(64, 1, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects index EMUL above eight independently of data EMUL");

    // At e8,m2, NF=4 reaches data NF*EMUL=8 while NF=5 is reserved.
    trap = execute(m, indexed_segment(8, 4, false, false, 8, 3, 16));
    check(!trap, "indexed segment accepts NF times data EMUL equal to eight");
    trap = execute(m, indexed_segment(8, 5, false, false, 8, 3, 16));
    check(trap && std::holds_alternative<cvm2::illegal_instruction>(*trap),
          "indexed segment rejects NF times data EMUL above eight");
}
