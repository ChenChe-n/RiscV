#include <cstdint>

#include "cvm2/jit/memory/va_table.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;

    CVMT_CASE(jit_va_table) {
        cvm2::jit::va_table table{2};
        cvm2::jit::va_table spaces{2};
        std::byte pages[3][4096]{};
        std::uint64_t pa = 0;
        std::byte* host = nullptr;
        spaces.insert(0x1234, 0x9000, 7, 1, cvm2::jit::va_table::read, pages[0], false, 0, 12);
        spaces.insert(0x1234, 0xA000, 8, 1, cvm2::jit::va_table::read, pages[1], false, 0, 12);
        check(spaces.lookup(0x1234, 7, 1, cvm2::jit::va_table::read, pa) && pa == 0x9000,
              "same VPN in resident context A survives context B insertion");
        check(spaces.lookup(0x1234, 8, 1, cvm2::jit::va_table::read, pa) && pa == 0xA000,
              "same VPN in resident context B has its own translation slot");
        spaces.insert(0x2234, 0x9000, 7, 1, cvm2::jit::va_table::read, pages[2], false, 0, 12);
        check(spaces.lookup(0x1234, 7, 1, cvm2::jit::va_table::read, pa) && pa == 0x9000,
              "same-PA alias keeps its first VA tag");
        check(spaces.lookup(0x2234, 7, 1, cvm2::jit::va_table::read, pa) && pa == 0x9000,
              "same-PA alias keeps its distinct VA tag");

        table.insert(0x1234, 0x9000, 7, cvm2::jit::va_table::read | cvm2::jit::va_table::execute,
                     pages[0], 12);
        check(table.lookup(0x1abc, 7, cvm2::jit::va_table::read, pa, &host) &&
              pa == 0x9000 && host == pages[0], "lookup returns page and host pointer");
        check(!table.lookup(0x1234, 6, cvm2::jit::va_table::read, pa), "version mismatch misses");
        check(!table.lookup(0x2234, 7, cvm2::jit::va_table::read, pa), "VPN mismatch misses");
        check(!table.lookup(0x1234, 7, cvm2::jit::va_table::write, pa), "permission mismatch misses");

        table.insert(0x3234, 0xA000, 7, cvm2::jit::va_table::read, pages[1], 12);
        const auto index = ((0x3234u >> 12) + 0u) & table.mask();
        check(table.data()[index].load_ok && !table.data()[index].store_ok,
              "read-only mapping derives load/store fast-path bytes");
        check(!table.lookup(0x1234, 7, cvm2::jit::va_table::read, pa), "direct-map collision replaces entry");
        table.insert(0x4234, 0xB000, 8, 12);
        check(table.lookup(0x4234, 8, pa) && pa == 0xB000, "legacy lookup/insert remain compatible");
        const auto old_version = table.version();
        table.clear();
        check(table.version() == old_version + 1, "clear bumps table generation");
        for (std::size_t i = 0; i < table.size(); ++i)
            check(!table.data()[i].load_ok && !table.data()[i].store_ok &&
                      table.leaf_shift_at(i) == 0,
                  "clear resets permission fast-path bytes");
        check(!table.lookup(0x4234, 8, pa), "clear invalidates entries");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
