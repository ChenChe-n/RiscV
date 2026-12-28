#include <cstdint>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using plain_mem = cvm2::memory<cvm2::isa::rv64i>;
    using device_mem = cvm2::memory<cvm2::isa::rv64i, cvm2::isa::vio_uart>;
    using paged_mem = cvm2::memory<cvm2::isa::rv64i, cvm2::isa::sv39>;

    CVMT_CASE(jit_memory_query) {
        plain_mem mem{0x10000};
        plain_mem::jit_page_info info{};
        check(!mem.jit_query_page(0x20000, info), "query rejects out-of-range VA");
        check(!mem.jit_query_page(0x1000, info), "query rejects non-resident RAM");

        check(!mem.store<std::uint32_t>(0x2000, 0x00000013), "populate resident executable RAM");
        check(mem.jit_query_page(0x2345, info), "query accepts resident RAM page");
        check(info.pa_page == 0x2000 && info.host_page != nullptr, "query returns physical and host page");
        check((info.permissions & (cvm2::jit::va_table::read | cvm2::jit::va_table::write |
                                   cvm2::jit::va_table::execute)) ==
                  (cvm2::jit::va_table::read | cvm2::jit::va_table::write |
                   cvm2::jit::va_table::execute),
              "bare resident RAM reports read/write/execute");

        std::vector<std::byte> rom(4096);
        check(!mem.map_borrowed(0x4000, rom.data(), rom.size(), true), "map read-only RAM page");
        check(mem.jit_query_page(0x4000, info), "read-only RAM remains executable when resident");
        check((info.permissions & cvm2::jit::va_table::write) == 0, "read-only mapping lacks write permission");
        const auto version = info.version;
        check(!mem.unmap(0x4000, rom.size()), "unmap borrowed page");
        check(mem.jit_version() != version, "remapping changes JIT memory version");

        device_mem with_device{0x2000'0000};
        device_mem::jit_page_info device_info{};
        check(!with_device.jit_query_page(0x1001'0000, device_info), "query rejects device window");

        paged_mem paged{0x10000};
        paged_mem::jit_page_info paged_info{};
        check(!paged.jit_query_page(0, paged_info), "paged query rejects non-resident page");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
