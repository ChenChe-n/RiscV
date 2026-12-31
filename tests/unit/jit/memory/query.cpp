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
    using protected_paged_mem = cvm2::memory<cvm2::isa::rv64i, cvm2::isa::sv39,
                                             cvm2::isa::mode_s, cvm2::isa::mode_u>;

    constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
    constexpr std::uint64_t pte_u = 16, pte_a = 0x40, pte_d = 0x80;

    std::uint64_t table_pte(std::uint64_t pa) { return ((pa >> 12) << 10) | pte_v; }
    std::uint64_t leaf_pte(std::uint64_t pa, std::uint64_t flags) {
        return ((pa >> 12) << 10) | flags;
    }

    CVMT_CASE(jit_memory_query) {
        plain_mem mem{0x10000};
        plain_mem::jit_page_info info{};
        check(!mem.jit_query_page(0x20000, info), "query rejects out-of-range VA");
        check(!mem.jit_query_page(0x1000, info), "query rejects non-resident RAM");

        check(!mem.store<std::uint32_t>(0x2000, 0x00000013), "populate resident executable RAM");
        check(mem.jit_query_page(0x2345, info), "query accepts resident RAM page");
        check(info.pa_page == 0x2000 && info.host_page != nullptr, "query returns physical and host page");
        check(!info.translated && info.leaf_shift == 0,
              "bare query identifies identity mapping without inventing a leaf size");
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

    CVMT_CASE(jit_memory_query_cached_sv39_permissions) {
        protected_paged_mem mem{0x20000};
        // VA 0x1000 maps to a resident user RX page at PA 0x9000.
        mem.store_phys<std::uint64_t>(0x1000, table_pte(0x2000));
        mem.store_phys<std::uint64_t>(0x2000, table_pte(0x3000));
        mem.store_phys<std::uint64_t>(0x3008,
            leaf_pte(0x9000, pte_v | pte_r | pte_x | pte_u | pte_a));
        mem.store_phys<std::uint64_t>(0x3010,
            leaf_pte(0xA000, pte_v | pte_x | pte_a));
        check(!mem.store_phys<std::uint32_t>(0x9000, 0x13), "populate mapped physical page");
        check(!mem.store_phys<std::uint32_t>(0xA000, 0x13), "populate supervisor X-only page");
        using pmp = cvm2::detail::memory::pmp_file;
        mem.pmp().set_addr(0, ~std::uint64_t{0});
        mem.pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | 1;
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        mem.set_ctx(ctx);

        // Fill the translation cache while user mode may access this page.
        ctx.set_level(cvm2::mode_u, cvm2::mode_u);
        mem.set_ctx(ctx);
        protected_paged_mem::jit_page_info info{};
        check(mem.jit_query_page(0x1000, info), "uncached user RX query succeeds");
        check(info.translated && info.leaf_shift == 12,
              "paged query reports a known 4K leaf");
        check(info.pa_page == 0x9000 && info.permissions == 5,
              "uncached query returns expected PA and permissions");
        const auto first_load = mem.load<std::uint32_t>(0x1000);
        check(!first_load.err, "fill cached user translation without a fault");
        check(first_load.value == 0x13, "cached user translation reads expected value");
        check(mem.jit_query_page(0x1000, info), "cached user RX query succeeds");
        check(info.pa_page == 0x9000 && info.permissions == 5, "cached RX query returns expected PA and permissions");

        // Same root and cached PTE: permission bits are rechecked from current ctx.
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        ctx.sum = false;
        ctx.mxr = false;
        mem.set_ctx(ctx);
        check(!mem.jit_query_page(0x1000, info), "cached user page denied with SUM and MXR clear");

        // MXR independently changes load permission for a cached supervisor X-only page.
        check(!mem.fetch<std::uint32_t>(0x2000).err, "fill supervisor X-only translation");
        check(mem.jit_query_page(0x2000, info), "cached X-only page remains executable");
        check(info.permissions == 4, "MXR-off X-only mapping grants execute only");
        ctx.sum = true;
        mem.set_ctx(ctx);
        check(mem.jit_query_page(0x1000, info), "cached user RX page allowed by SUM and MXR");
        check(info.permissions == 1, "SUM permits data read while supervisor fetch remains denied");
        ctx.sum = false;
        ctx.mxr = true;
        mem.set_ctx(ctx);
        check(mem.jit_query_page(0x2000, info), "cached X-only page becomes readable under MXR");
        check(info.permissions == 5, "MXR adds read permission without changing execute");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
