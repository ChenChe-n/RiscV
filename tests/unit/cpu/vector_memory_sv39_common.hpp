#pragma once
#include "vector_memory_common.hpp"
namespace {
    using vm64_zicclsm_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                          isa::sv39, isa::zicclsm, isa::v>;
    using vm64_supm_sv39 = cvm2::test_vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u,
                                   isa::sv39, isa::supm, isa::v>;
    constexpr std::uint64_t sv39_root = 0x10000;
    constexpr std::uint64_t sv39_l1 = 0x11000;
    constexpr std::uint64_t sv39_l0 = 0x12000;
    constexpr std::uint64_t sv39_data0 = 0x20000;
    constexpr std::uint64_t sv39_data1 = 0x23000;
    constexpr std::uint64_t sv39_va1 = 0x9000;
    constexpr std::uint64_t sv39_mstatus = 0x300;
    constexpr std::uint64_t sv39_satp = 0x180;
    constexpr std::uint64_t mstatus_mprv = (1ull << 17) | (3ull << 9); // Keep VS enabled in vector cases.
    constexpr std::uint64_t mstatus_mpp_s = 1ull << 11;
    constexpr std::uint64_t sv39_leaf_rw_ad = 0xC7;

    template <class VM>
    auto execute_vector_handler(VM& m, std::uint32_t inst) {
        using cpu = typename VM::cpu_t;
        m.regs().pc = static_cast<decltype(m.regs().pc)>(code);
        return cvm2::detail::exec::execute(cpu::inst_map, m.regs(), m.mem(), m.io(), inst);
    }
    template <class VM>
    void set_sv39_page(VM& m, unsigned vpn, std::uint64_t pa) {
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l0 + vpn * sizeof(std::uint64_t),
                  ((pa >> 12) << 10) | sv39_leaf_rw_ad),
              "Sv39 page-table leaf is stored in physical memory");
        m.mem().bump_version(); // page-table changes must be paired with a translation fence
    }
    template <class VM>
    void init_sv39_vector_machine(VM& m, bool map_second_page) {
        constexpr std::uint64_t napot_all = ((0x40000ull / 2) - 1) >> 2;
        m.mem().pmp().set_addr(0, napot_all);
        m.mem().pmp().set_cfg(0, 0x1F);
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_root, ((sv39_l1 >> 12) << 10) | 1), "Sv39 root pointer is stored");
        check(!m.mem().template store_phys<std::uint64_t>(
                  sv39_l1, ((sv39_l0 >> 12) << 10) | 1), "Sv39 middle pointer is stored");
        set_sv39_page(m, 8, sv39_data0);
        if (map_second_page) {
            set_sv39_page(m, 9, sv39_data1);
        } else {
            check(!m.mem().template store_phys<std::uint64_t>(sv39_l0 + 9 * sizeof(std::uint64_t), 0),
                  "missing Sv39 page is explicitly unmapped");
            m.mem().bump_version();
        }
        check(m.regs().csr.write(sv39_satp, (8ull << 60) | (sv39_root >> 12)),
              "Sv39 SATP accepts the root page table");
        check(m.regs().csr.write(sv39_mstatus, mstatus_mprv | mstatus_mpp_s),
              "MPRV selects supervisor translation for vector data accesses");
        cvm2::detail::deliver::sync(m.regs(), m.mem());
    }
    template <class VM, class T>
    void store_sv39_pa(VM& m, std::uint64_t pa, T value) {
        check(!m.mem().template store_phys<T>(pa, value), "vector test data is initialized physically");
    }
    template <class VM, class T>
    auto load_sv39_pa(VM& m, std::uint64_t pa) {
        return m.mem().template load_phys<T>(pa);
    }
}

