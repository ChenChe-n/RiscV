// 内存子系统验收：稀疏页、块映射、三种地址模式共用同一份存储。
//
// 三种模式是「同一份物理存储 + 不同翻译策略」：32 位裸机、64 位裸机、
// 32 位两级页表、64 位三级页表。所以先测与模式无关的存储语义，
// 再分别搭页表测翻译。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/memory.cpp

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace isa = cvm2::isa;

    using mem_plain = cvm2::memory<isa::rv32i>;
    using mem_a     = cvm2::memory<isa::rv32i, isa::a>;
    using mem_sv32  = cvm2::memory<isa::rv32i, isa::sv32>;
    using mem_sv39  = cvm2::memory<isa::rv64i, isa::sv39>;
    using mem_asv32 = cvm2::memory<isa::rv32i, isa::a, isa::sv32>;



    template <class M>
    concept has_ctx = requires(M& m, cvm2::detail::memory::mmu_ctx c) { m.set_ctx(c); };

    /// 把一次访存的结果收敛成「有错就返回原因」，供下面的断言直接判断类型
    template <class T>
    cvm2::trap_ptr err_of(cvm2::load_result<T> r) {
        return std::move(r.err);
    }
    inline cvm2::trap_ptr err_of(cvm2::trap_ptr e) {
        return e;
    }

    /// 读一个必定成功的地址：测试用的地址都已确认在界内
    template <class T, class M>
    T ld(const M& m, std::uint64_t pa) {
        return m.template load<T>(pa).value;
    }

    /// 表达式是否返回了指定类型的陷入
    template <class E, class F>
    bool throws(F f) {
        const cvm2::trap_ptr t = f();
        return t && std::holds_alternative<E>(*t);
    }

    class exposed_translation_cache : public cvm2::detail::memory::translation_cache {
    public:
        exposed_translation_cache() = default;
        using cvm2::detail::memory::translation_cache::fill;
        using cvm2::detail::memory::translation_cache::lookup;
        bool fence(std::optional<std::uint64_t> va,
                   std::optional<std::uint16_t> asid, bool include_global,
                   std::uint16_t active_asid) {
            return invalidate_scoped(va, asid, include_global, active_asid);
        }
    };

    // 上界要覆盖客户机常用的代码段基址 0x8000'0000，页表本身只占几十 KiB
    constexpr std::uint64_t limit = 0x8000'0000ull + (4ull << 20);

CVMT_CASE(translation_cache_exact_leaf_scope_and_unknown_fallback) {
    exposed_translation_cache cache;
    std::byte page_a{}, page_b{};
    cache.fill(0x1000, 0x9000, &page_a, false, 0, 3, false, 12);
    cache.fill(0x5000, 0xA000, &page_b, false, 0, 3, false, 12);
    check(cache.fence(0x1000, std::uint16_t{3}, false, 3),
          "known interpreter leaf metadata supports exact scope");
    check(cache.lookup(0x1000, 3) == nullptr,
          "selected interpreter TLB leaf is invalidated");
    check(cache.lookup(0x5000, 3) != nullptr,
          "unrelated interpreter TLB leaf in the same 1G range remains");

    cache.fill(0x9000, 0xB000, &page_a, false, 0, 3, false, 0);
    check(!cache.fence(0x9000, std::uint16_t{3}, false, 3),
          "unknown interpreter leaf metadata requests memory-level global fallback");
    check(cache.fence(std::nullopt, std::uint16_t{3}, false, 3),
          "all-VA scope does not require leaf metadata");
    check(cache.lookup(0x5000, 3) == nullptr,
          "all-VA scope invalidates known entries regardless of leaf metadata");
}

    // ---------------------------------------------------------------- 稀疏

CVMT_CASE(sparse) {
        mem_plain mem{limit};
        check(mem.size() == limit, "size() 报的是地址上界");
        check(mem.pages() == 0, "初始一页未分配");

        check(ld<std::uint32_t>(mem, 0x8000'0000) == 0, "未写过的页读零");
        check(mem.pages() == 0, "读不分配页");

        mem.store<std::uint32_t>(0x8000'0000, 0x1122'3344);
        check(mem.pages() == 1, "写才分配页");
        check(ld<std::uint32_t>(mem, 0x8000'0000) == 0x1122'3344, "写后读回");

        mem.store<std::uint8_t>(0x8000'0000 + 4096, 0x7F); // 同一 2 MiB span 的第二页
        check(mem.pages() == 2, "同 span 的第二页单独分配");

        mem.store<std::uint8_t>(0x8020'0000, 1); // 跨过 2 MiB 边界，落到下一个 span
        check(mem.tables() == 2, "跨 span 才建第二张二级表");
    }

CVMT_CASE(guest_little_endian) {
        mem_plain mem{limit};
        constexpr std::uint32_t value = 0x1122'3344;
        const std::uint8_t le32[] = {0x44, 0x33, 0x22, 0x11};

        check(!mem.store<std::uint32_t>(0x100, value), "fast typed store succeeds");
        std::uint8_t raw[sizeof(value)]{};
        mem.read(0x100, raw, sizeof(raw));
        check(std::memcmp(raw, le32, sizeof(raw)) == 0, "fast typed store writes guest little-endian bytes");
        check(mem.load<std::uint32_t>(0x100).value == value, "fast typed load decodes guest little-endian");
        check(mem.fetch<std::uint32_t>(0x100).value == value, "fast fetch decodes guest little-endian");

        // Misaligned access crosses a page and therefore uses the slow byte-copy path.
        check(!mem.store<std::uint32_t>(0x0FFE, value), "cross-page typed store succeeds");
        std::memset(raw, 0, sizeof(raw));
        mem.read(0x0FFE, raw, sizeof(raw));
        check(std::memcmp(raw, le32, sizeof(raw)) == 0, "slow typed store writes guest little-endian bytes");
        check(mem.load<std::uint32_t>(0x0FFE).value == value, "slow typed load decodes guest little-endian");

        // Raw host-buffer writes preserve their byte sequence; fetch interprets it as LE.
        mem.write(0x1FFE, le32, sizeof(le32));
        check(mem.fetch<std::uint32_t>(0x1FFE).value == value, "cross-page fetch decodes little-endian bytes");

        std::uint8_t simulated_big_endian_store[4]{};
        cvm2::detail::memory::storage_detail::store_guest<std::uint32_t, true>(
            reinterpret_cast<std::byte*>(simulated_big_endian_store), value);
        const std::uint8_t simulated_be[] = {0x11, 0x22, 0x33, 0x44};
        check(std::memcmp(simulated_big_endian_store, simulated_be, sizeof(simulated_be)) == 0,
              "forced big-endian scalar store executes conversion branch");
        const std::uint32_t simulated_big_endian_load =
            cvm2::detail::memory::storage_detail::load_guest<std::uint32_t, true>(
                reinterpret_cast<const std::byte*>(le32));
        check(simulated_big_endian_load == 0x4433'2211,
              "forced big-endian scalar load executes conversion branch");
        using forced_be_bytes = cvm2::detail::memory::storage_detail::guest_byte_array<std::uint32_t, true>;
        const auto split_store_be = forced_be_bytes::from_value(value);
        const auto split_load_be = [&] {
            forced_be_bytes bytes{};
            for (std::size_t i = 0; i < sizeof(value); ++i)
                bytes.set(i, split_store_be.get(i));
            return bytes.value();
        }();
        check(split_load_be == value,
              "forced big-endian page-split store/load use guest byte staging consistently");

        struct aggregate_bytes { std::uint8_t bytes[4]; };
        const std::uint8_t aggregate_raw[] = {0x11, 0x22, 0x33, 0x44};
        const auto aggregate = cvm2::detail::memory::storage_detail::load_guest<aggregate_bytes, true>(
            reinterpret_cast<const std::byte*>(aggregate_raw));
        check(std::memcmp(aggregate.bytes, aggregate_raw, sizeof(aggregate_raw)) == 0,
              "forced host endian leaves aggregate byte layout intact");
    }

CVMT_CASE(bounds) {
        mem_plain mem{limit};
        check(throws<cvm2::memory_fault>([&] { return err_of(mem.load<std::uint32_t>(limit)); }),
              "越界读抛 memory_fault");
        check(throws<cvm2::memory_fault>([&] { return err_of(mem.store<std::uint8_t>(limit, 1)); }),
              "越界写抛 memory_fault");
        check(throws<cvm2::memory_fault>([&] { return err_of(mem.write(limit - 1, "ab", 2)); }),
              "宿主写跨过末端抛 memory_fault");
        check(mem.in_range(limit - 1, 1) && !mem.in_range(limit, 1), "in_range 边界正确");

        // 回绕陷阱：极大地址上把「起点在界内」与「余量够」合成一次减法，
        // 结果会回绕成小正数，被判成在界内，接着用越界地址去索引页表
        constexpr std::uint64_t huge[] = {0xFFFF'FFFF'FFFF'FFFFull, 0xFFFF'FFFF'FFFF'FFF8ull,
                                          0xFFFF'FFFF'FFFF'FFF0ull, 0x8000'0000'0000'0000ull,
                                          0x7FFF'FFFF'FFFF'FFFFull};
        bool all_load = true, all_store = true;
        for (std::uint64_t a : huge) {
            all_load &= throws<cvm2::memory_fault>([&] { return err_of(mem.load<std::uint32_t>(a)); });
            all_store &= throws<cvm2::memory_fault>([&] { return err_of(mem.store<std::uint32_t>(a, 1)); });
        }
        check(all_load, "极大地址的读一律抛 memory_fault");
        check(all_store, "极大地址的写一律抛 memory_fault");
        check(mem.pages() == 0, "越界访问没有顺带分配页");
    }

    /// 未对齐访问跨页：两页各自落位，不能写到同一页里
CVMT_CASE(cross_page) {
        mem_plain mem{limit};
        mem.store<std::uint32_t>(0x0FFE, 0xAABB'CCDD);
        check(ld<std::uint8_t>(mem, 0x0FFE) == 0xDD, "跨页写的低字节落在前页");
        check(ld<std::uint8_t>(mem, 0x1001) == 0xAA, "跨页写的高字节落在后页");

        std::uint32_t back = 0;
        mem.read(0x0FFE, &back, sizeof(back));
        check(back == 0xAABB'CCDD, "宿主视图跨页读回一致");
    }

    // ---------------------------------------------------------------- 块映射

CVMT_CASE(block_mapping) {
        mem_plain mem{limit};
        std::vector<std::uint8_t> rom(8192);
        for (std::size_t i = 0; i < rom.size(); ++i)
            rom[i] = static_cast<std::uint8_t>(i & 0xFF);

        mem.map_borrowed(0x2000, reinterpret_cast<std::byte*>(rom.data()), rom.size(), true);
        check(ld<std::uint8_t>(mem, 0x2000) == 0, "块映射首字节可读");
        check(ld<std::uint8_t>(mem, 0x2000 + 4097) == 1, "块映射跨页仍可读");
        check(mem.pages() == 0, "块映射不占页池");

        check(throws<cvm2::memory_fault>([&] { return err_of(mem.store<std::uint8_t>(0x2000, 0x55)); }),
              "只读块映射的写抛 memory_fault");
        check(rom[0] == 0, "只读块的宿主缓冲没被改动");

        // 宿主缓冲任意对齐：pa 与 host 的页内偏移通过页表项相互抵消
        std::vector<std::uint8_t> raw(4096 * 2 + 8);
        for (std::size_t i = 0; i < raw.size(); ++i)
            raw[i] = static_cast<std::uint8_t>(i & 0xFF);
        mem.map_borrowed(0x3005, reinterpret_cast<std::byte*>(raw.data()) + 5, 100, false);
        check(ld<std::uint8_t>(mem, 0x3005) == raw[5], "未对齐的块映射按偏移对齐");
        check(ld<std::uint8_t>(mem, 0x3005 + 99) == raw[5 + 99], "未对齐块映射末端一致");

        mem.store<std::uint8_t>(0x3005, 0xEE);
        check(raw[5] == 0xEE, "可写块映射写回宿主缓冲");

        mem.unmap(0x2000, 8192);
        check(ld<std::uint8_t>(mem, 0x2000) == 0 && mem.pages() == 0, "解除映射后读零");
    }

    // ---------------------------------------------------------------- 宿主视图

CVMT_CASE(host_view) {
        mem_plain mem{limit};
        const char text[] = "hello memory";
        mem.write(0x400, text, sizeof(text));

        char out[sizeof(text)]{};
        mem.read(0x400, out, sizeof(out));
        check(std::strcmp(out, text) == 0, "宿主写 / 读往返一致");

        std::uint8_t pad{};
        mem.read(0x800, &pad, 1); // 未映射
        check(pad == 0, "宿主读未映射区为零");
    }

    // ---------------------------------------------------------------- 模式

CVMT_CASE(modes) {
        // 裸模式不持有翻译上下文；启用 sv 才多出 ctx 与 active 标志
        static_assert(mem_plain::has_ctx == false);
        static_assert(mem_sv32::has_ctx);
        static_assert(mem_sv39::has_ctx);

        std::printf("     sizeof(memory<rv32i>)      = %zu B\n", sizeof(mem_plain));
        std::printf("     sizeof(memory<rv32i,a>)    = %zu B\n", sizeof(mem_a));
        std::printf("     sizeof(memory<rv32i,sv32>) = %zu B\n", sizeof(mem_sv32));
        // 保留集本身 16 B，但末端成员可以落进基类尾部的填充里，实际多出来的
        // 是 8 还是 16 由 ABI 决定（MSVC 复用尾部填充）。要守的性质是
        // 「a 只带来保留集、不带来别的状态」，所以取上界而不是等号
        check(sizeof(mem_a) - sizeof(mem_plain) <= sizeof(cvm2::detail::memory::reservation),
              "启用 a 只多出保留集本身");
        // 裸模式只剩必需成员：两段容器 + 已用页数 + 上界。空策略对象靠
        // CVM_NO_UNIQUE_ADDRESS 折零；MSVC 在「基类子对象之上再摆空成员」这一处
        // 不肯折（14.51 实测多占两个指针），加上 storage 的 JIT 代际计数槽，
        // 判的是「没有分页状态」，不是某一家的字节数
        constexpr std::size_t bare_min =
            2 * sizeof(std::vector<std::byte>) + 2 * sizeof(std::uint64_t);
#ifdef _MSC_VER
        check(sizeof(mem_plain) <= bare_min + 3 * sizeof(void*), "裸模式没有分页相关状态");
#else
        check(sizeof(mem_plain) <= bare_min + sizeof(void*), "裸模式没有分页相关状态");
#endif

        // 未启用 sv 时 set_ctx 根本不存在
        static_assert(!has_ctx<mem_plain>);
        static_assert(has_ctx<mem_sv32> && has_ctx<mem_sv39>);
    }

    // ---------------------------------------------------------------- Sv32

    /// 手工搭两级页表：VA 0x8000'0000 → PA 0x3000
    CVMT_CASE(sv32_translate) {
        mem_sv32 mem{limit};
        constexpr std::uint32_t va = 0x8000'0000;

        const std::uint32_t root = 0x1000;   // 根表（PPN 1）
        const std::uint32_t leaf_tab = 0x2000; // 二级表（PPN 2）
        const std::uint32_t pa = 0x3000;     // 目标物理页（PPN 3）

        const std::uint32_t vpn1 = (va >> 22) & 0x3FF;
        const std::uint32_t vpn0 = (va >> 12) & 0x3FF;
        check(vpn1 == 0x200 && vpn0 == 0, "VA 0x8000'0000 的 VPN 拆分");

        constexpr std::uint32_t pte_v = 1u << 0, pte_r = 1u << 1, pte_w = 1u << 2;
        constexpr std::uint32_t pte_x = 1u << 3, pte_a = 1u << 6, pte_d = 1u << 7;
        constexpr std::uint32_t leaf_flags = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;

        mem.store_phys<std::uint32_t>(root + vpn1 * 4, ((leaf_tab >> 12) << 10) | pte_v);
        mem.store_phys<std::uint32_t>(leaf_tab + vpn0 * 4, ((pa >> 12) << 10) | leaf_flags);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (1u << 31) | 1u; // MODE = Sv32，根 PPN = 1
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        check(mem.paging(), "satp.MODE = 1 之后开始翻译");

        mem.store<std::uint32_t>(va, 0xDEAD'BEEF);
        check(mem.load_phys<std::uint32_t>(pa).value == 0xDEAD'BEEF, "客户机写落在了翻译后的物理页");
        check(mem.load_phys<std::uint32_t>(va).value == 0, "VA 本身在物理空间里仍是空的");

        // 权限：把叶项改成只读，写就要抛。宿主改页表显式使用 mapping write。
        const std::uint32_t ro_pte = ((pa >> 12) << 10) | (leaf_flags & ~pte_w);
        mem.write_mapping(leaf_tab + vpn0 * 4, &ro_pte, sizeof(ro_pte));
        check(throws<cvm2::page_fault>([&] { return err_of(mem.store<std::uint8_t>(va, 1)); }),
              "只读页的写抛 page_fault");

        // 未置 A 位 → Svade 下同样是 page_fault
        const std::uint32_t na_pte = ((pa >> 12) << 10) | (leaf_flags & ~pte_a);
        mem.write_mapping(leaf_tab + vpn0 * 4, &na_pte, sizeof(na_pte));
        check(throws<cvm2::page_fault>([&] { return err_of(mem.load<std::uint8_t>(va)); }),
              "A 位未置的读抛 page_fault");

        // 回到 Bare 就不翻译了
        ctx.satp = 0;
        mem.set_ctx(ctx);
        check(!mem.paging(), "satp.MODE = 0 回到裸模式");
        check(ld<std::uint32_t>(mem, va) == 0, "裸模式下 VA 就是物理地址");
    }

    CVMT_CASE(sv32_scoped_asid_fence_preserves_ancestor_and_leaf_global) {
        mem_sv32 mem{limit};
        constexpr std::uint32_t root = 0x1000, l0_ancestor = 0x2000, l0_leaf = 0x3000;
        constexpr std::uint64_t va_ancestor = 0x0040'0000ull, va_leaf = 0x0080'0000ull;
        constexpr std::uint32_t pte_v = 1, pte_r = 2, pte_w = 4, pte_g = 32;
        constexpr std::uint32_t pte_a = 64, pte_d = 128;
        constexpr std::uint32_t leaf = pte_v | pte_r | pte_w | pte_a | pte_d;
        constexpr std::uint32_t pa_ancestor_old = 0x4000, pa_ancestor_new = 0x5000;
        constexpr std::uint32_t pa_leaf_old = 0x6000, pa_leaf_new = 0x7000;

        mem.store_phys<std::uint32_t>(root + ((va_ancestor >> 22) & 0x3FF) * 4,
            ((l0_ancestor >> 12) << 10) | pte_v | pte_g);
        mem.store_phys<std::uint32_t>(root + ((va_leaf >> 22) & 0x3FF) * 4,
            ((l0_leaf >> 12) << 10) | pte_v);
        mem.store_phys<std::uint32_t>(l0_ancestor,
            ((pa_ancestor_old >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(l0_leaf,
            ((pa_leaf_old >> 12) << 10) | leaf | pte_g);
        mem.store_phys<std::uint32_t>(pa_ancestor_old, 0x1111);
        mem.store_phys<std::uint32_t>(pa_ancestor_new, 0xAAAA);
        mem.store_phys<std::uint32_t>(pa_leaf_old, 0x2222);
        mem.store_phys<std::uint32_t>(pa_leaf_new, 0xBBBB);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{1} << 31) | (std::uint64_t{7} << 22) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        check(ld<std::uint32_t>(mem, va_ancestor) == 0x1111 &&
              ld<std::uint32_t>(mem, va_leaf) == 0x2222,
              "warm Sv32 ancestor-global and leaf-global entries");
        mem_sv32::jit_page_info page_info{};
        check(mem.jit_query_page(va_ancestor, page_info) && page_info.pte_global,
              "Sv32 JIT metadata carries non-leaf G");
        check(page_info.leaf_shift == 12,
              "Sv32 JIT metadata identifies the original 4K leaf");
        check(mem.jit_query_page(va_leaf, page_info) && page_info.pte_global,
              "Sv32 JIT metadata carries leaf G");
        check(page_info.leaf_shift == 12,
              "Sv32 leaf metadata remains 4K for a leaf-level PTE");

        mem.store_phys<std::uint32_t>(l0_ancestor,
            ((pa_ancestor_new >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(l0_leaf,
            ((pa_leaf_new >> 12) << 10) | leaf | pte_g);
        mem.invalidate_translation({std::nullopt, std::uint16_t{7}, false});
        check(ld<std::uint32_t>(mem, va_ancestor) == 0x1111 &&
              ld<std::uint32_t>(mem, va_leaf) == 0x2222,
              "RV32 ASID-specific fence preserves ancestor and leaf G entries");
        mem.invalidate_translation({va_ancestor, std::nullopt, true});
        mem.invalidate_translation({va_leaf, std::nullopt, true});
        check(ld<std::uint32_t>(mem, va_ancestor) == 0xAAAA &&
              ld<std::uint32_t>(mem, va_leaf) == 0xBBBB,
              "RV32 VA-only fences include global entries");
    }

    CVMT_CASE(sv32_scoped_fence_refreshes_fragments_in_four_megabyte_leaf) {
        mem_sv32 mem{limit};
        constexpr std::uint32_t root = 0x1000;
        constexpr std::uint64_t va = 0x00C0'0000ull;
        constexpr std::uint32_t pa_old = 0x1000'0000u, pa_new = 0x1400'0000u;
        constexpr std::uint32_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint32_t pte_a = 64, pte_d = 128;
        constexpr std::uint32_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        const auto root_slot = root + ((va >> 22) & 0x3FF) * 4;
        mem.store_phys<std::uint32_t>(root_slot, ((pa_old >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(pa_old + 0x1000, 0x1111);
        mem.store_phys<std::uint32_t>(pa_old + 0x2000, 0x2222);
        mem.store_phys<std::uint32_t>(pa_new + 0x1000, 0xAAAA);
        mem.store_phys<std::uint32_t>(pa_new + 0x2000, 0xBBBB);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{1} << 31) | (std::uint64_t{5} << 22) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        mem_sv32::jit_page_info info{};
        check(mem.jit_query_page(va + 0x1000, info) && info.leaf_shift == 22,
              "Sv32 4M walk reports its original leaf size");
        check(ld<std::uint32_t>(mem, va + 0x1000) == 0x1111 &&
              ld<std::uint32_t>(mem, va + 0x2000) == 0x2222,
              "warm two 4K fragments of an Sv32 4M leaf");
        mem.store_phys<std::uint32_t>(root_slot, ((pa_new >> 12) << 10) | leaf);
        mem.invalidate_translation({va + 0x1000, std::uint16_t{5}, false});
        check(ld<std::uint32_t>(mem, va + 0x1000) == 0xAAAA &&
              ld<std::uint32_t>(mem, va + 0x2000) == 0xBBBB,
              "scoped VA fence refreshes all warmed 4K fragments in an Sv32 4M leaf");
    }

    CVMT_CASE(sv32_scoped_fence_preserves_unrelated_4k_leaf_inside_same_4m_region) {
        mem_sv32 mem{limit};
        constexpr std::uint32_t root = 0x1000, leaves = 0x2000;
        constexpr std::uint64_t va = 0x00C0'0000ull, unrelated = va + 0x1000;
        constexpr std::uint32_t old_a = 0x1000'0000u, new_a = 0x1400'0000u;
        constexpr std::uint32_t old_b = 0x1800'0000u, new_b = 0x1C00'0000u;
        constexpr std::uint32_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint32_t pte_a = 64, pte_d = 128;
        constexpr std::uint32_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        const auto l1 = root + ((va >> 22) & 0x3FF) * 4;
        const auto leaf_a = leaves + ((va >> 12) & 0x3FF) * 4;
        const auto leaf_b = leaves + ((unrelated >> 12) & 0x3FF) * 4;
        mem.store_phys<std::uint32_t>(l1, ((leaves >> 12) << 10) | pte_v);
        mem.store_phys<std::uint32_t>(leaf_a, ((old_a >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(leaf_b, ((old_b >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(old_a, 0x1111);
        mem.store_phys<std::uint32_t>(new_a, 0xAAAA);
        mem.store_phys<std::uint32_t>(old_b, 0x2222);
        mem.store_phys<std::uint32_t>(new_b, 0xBBBB);
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{1} << 31) | (std::uint64_t{5} << 22) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        check(ld<std::uint32_t>(mem, va) == 0x1111 &&
              ld<std::uint32_t>(mem, unrelated) == 0x2222,
              "warm neighboring 4K leaves in one Sv32 4M range");
        mem.store_phys<std::uint32_t>(leaf_a, ((new_a >> 12) << 10) | leaf);
        mem.store_phys<std::uint32_t>(leaf_b, ((new_b >> 12) << 10) | leaf);
        mem.invalidate_translation({va, std::uint16_t{5}, false});
        check(ld<std::uint32_t>(mem, va) == 0xAAAA,
              "selected Sv32 4K leaf is refreshed");
        check(ld<std::uint32_t>(mem, unrelated) == 0x2222,
              "unrelated Sv32 4K leaf in the same max range remains cached");
    }

    // ---------------------------------------------------------------- Sv39

    /// 手工搭三级页表：VA 0x8000'0000 → PA 0x4000
CVMT_CASE(sv39_translate) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t va = 0x0000'0000'8000'0000ull;

        const std::uint64_t root = 0x1000;
        const std::uint64_t lv1  = 0x2000;
        const std::uint64_t lv0  = 0x3000;
        const std::uint64_t pa   = 0x4000;

        constexpr std::uint64_t pte_v = 1ull << 0, pte_r = 1ull << 1, pte_w = 1ull << 2;
        constexpr std::uint64_t pte_x = 1ull << 3, pte_a = 1ull << 6, pte_d = 1ull << 7;
        constexpr std::uint64_t leaf_flags = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;

        const std::uint64_t vpn2 = (va >> 30) & 0x1FF;
        const std::uint64_t vpn1 = (va >> 21) & 0x1FF;
        const std::uint64_t vpn0 = (va >> 12) & 0x1FF;
        check(vpn2 == 2 && vpn1 == 0 && vpn0 == 0, "VA 0x8000'0000 的 VPN 拆分");

        mem.store_phys<std::uint64_t>(root + vpn2 * 8, ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv1 + vpn1 * 8, ((lv0 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv0 + vpn0 * 8, ((pa >> 12) << 10) | leaf_flags);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (8ull << 60) | 1ull; // MODE = Sv39，根 PPN = 1
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        check(mem.paging(), "satp.MODE = 8 之后开始翻译");

        constexpr std::uint64_t guest_value = 0x0123'4567'89AB'CDEFull;
        mem.store<std::uint64_t>(va, guest_value);
        check(mem.load_phys<std::uint64_t>(pa).value == guest_value, "三级翻译落到物理页");
        const std::uint8_t guest_bytes[] = {0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01};
        std::uint8_t raw_bytes[sizeof(guest_bytes)]{};
        mem.read(pa, raw_bytes, sizeof(raw_bytes));
        check(std::memcmp(raw_bytes, guest_bytes, sizeof(raw_bytes)) == 0,
              "Sv39 typed cached store leaves guest little-endian bytes in RAM");
        check(mem.load<std::uint64_t>(va).value == guest_value,
              "Sv39 cached typed load returns the little-endian scalar value");
        check(mem.fetch<std::uint32_t>(va).value == 0x89AB'CDEFu &&
              mem.fetch<std::uint32_t>(va).value == 0x89AB'CDEFu,
              "Sv39 typed fetch and its cached fast path decode little-endian");

        // VA[63:39] 必须等于 VA[38]，否则是垃圾地址
        constexpr std::uint64_t bad = 0x0000'0100'0000'0000ull;
        check(throws<cvm2::page_fault>([&] { return err_of(mem.load<std::uint8_t>(bad)); }),
              "非规范 VA 抛 page_fault");

        // 取指路径同样翻译
        check(mem.fetch<std::uint32_t>(va).value == 0x89AB'CDEFu, "取指走同一条翻译");

        // PTE 的 N（bit 63）、PBMT（62:61）与 60:54 保留位未实现，置位一律 page_fault。
        // 不检查的话它们会被算进 PPN 高位，翻译出一个巨大的物理地址。
        // 宿主 PTE 修改走显式 mapping write，使旧翻译失效。
        constexpr std::uint64_t high_bits[] = {1ull << 63, 1ull << 62, 1ull << 61, 1ull << 54};
        bool                    all_high    = true;
        for (std::uint64_t b : high_bits) {
            const std::uint64_t bad_pte = ((pa >> 12) << 10) | leaf_flags | b;
            mem.write_mapping(lv0 + vpn0 * 8, &bad_pte, sizeof(bad_pte));
            all_high &= throws<cvm2::page_fault>([&] { return err_of(mem.load<std::uint8_t>(va)); });
        }
        check(all_high, "PTE 的 N / PBMT / 保留位置位一律 page_fault");
        const std::uint64_t good_pte = ((pa >> 12) << 10) | leaf_flags;
        mem.write_mapping(lv0 + vpn0 * 8, &good_pte, sizeof(good_pte));
        check(ld<std::uint8_t>(mem, va) == static_cast<std::uint8_t>(0xEF), "清掉高位后恢复可读");
    }

    /// IALIGN=16 时 32 位指令可以落在页尾两字节、跨到下一页。两个虚拟页映射到
    /// 不连续的物理页，单页捷径若越过宿主页缓冲区，高半字就会来自页池里的
    /// 无关页——曾让 Linux 在 epc 低 12 位为 0xffe 处执行出 ld a5,0(zero)
CVMT_CASE(sv39_fetch_cross_page) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv0 = 0x3000;
        constexpr std::uint64_t pa0  = 0x4000, pa1 = 0x6000; // 故意不连续
        constexpr std::uint64_t va   = 0x8000'0000ull;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;

        mem.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8, ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv1 + ((va >> 21) & 0x1FF) * 8, ((lv0 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv0 + 0 * 8, ((pa0 >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(lv0 + 1 * 8, ((pa1 >> 12) << 10) | leaf);

        // 分配顺序打乱，让页 A 之后不是页 B：越界读撞上的只能是零页
        const std::uint8_t lo[2] = {0x83, 0x37}, hi[2] = {0x09, 0x02}, filler[2] = {0xDE, 0xAD};
        mem.write(pa1, hi, 2);
        mem.write(0x5000, filler, 2);
        mem.write(pa0 + 0xffe, lo, 2);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (8ull << 60) | 1ull;
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);

        check(mem.fetch<std::uint16_t>(va + 0xffe).value == 0x3783, "页尾半字仍从本页读");
        check(mem.fetch<std::uint32_t>(va + 0xffe).value == 0x0209'3783u,
              "跨页取指的高半字来自下一虚拟页");
        check(mem.load<std::uint32_t>(va + 0xffe).value == 0x0209'3783u,
              "取指与数据跨页结果一致");

        // 下一页不可执行时，跨页取指必须报取指缺页，而不是借数据权限读出来
        const std::uint64_t nx = ((pa1 >> 12) << 10) | (leaf & ~pte_x);
        mem.write_mapping(lv0 + 1 * 8, &nx, sizeof(nx));
        check(throws<cvm2::page_fault>([&] {
                  return err_of(mem.fetch<std::uint32_t>(va + 0xffe));
              }),
              "跨页取指对下一页判执行权限");

        const std::uint16_t cnop = 0x0001;
        mem.write(pa0 + 0xffe, &cnop, sizeof(cnop));
        mem.bump_version();
        const auto compressed = cvm2::detail::exec::fetch<true>(mem, va + 0xffe);
        check(!compressed.err && compressed.inst == cnop,
              "页尾压缩指令不应因下一页不可执行而误报取指异常");
    }

    /// 超级页也要进缓存：2MB 基址与 va 的低位拼出的 4K 物理页号是确定的。
    /// 验证办法是翻译一次后改页表但不发栅栏——缓存生效就该继续看到旧页，
    /// 发过栅栏才看到新页；不缓存的话两次都会跟着页表变
    CVMT_CASE(sv39_superpage_cached) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t root = 0x1000, lv1 = 0x2000;
        constexpr std::uint64_t va   = 0x8000'0000ull;
        constexpr std::uint64_t pa_big = 0x40'0000ull, pa_alt = 0x60'0000ull;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf  = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;

        const std::uint64_t slot = lv1 + ((va >> 21) & 0x1FF) * 8;
        mem.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8,
                                      ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(slot, ((pa_big >> 12) << 10) | leaf);

        constexpr std::uint64_t old_value = 0x1111'2222'3333'4444ull;
        constexpr std::uint64_t new_value = 0xAAAA'BBBB'CCCC'DDDDull;
        mem.store_phys<std::uint64_t>(pa_big, old_value);
        mem.store_phys<std::uint64_t>(pa_alt, new_value);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (8ull << 60) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);

        check(ld<std::uint64_t>(mem, va) == old_value, "超级页首次翻译读到 2MB 基址上的页");
        mem.store_phys<std::uint64_t>(slot, ((pa_alt >> 12) << 10) | leaf);
        check(ld<std::uint64_t>(mem, va) == old_value, "超级页翻译已缓存：未发栅栏时旧映射仍可见");
        mem.bump_version();
        check(ld<std::uint64_t>(mem, va) == new_value, "栅栏作废旧翻译后新映射生效");
    }

    CVMT_CASE(sv39_scoped_fence_invalidates_leaf_range_and_preserves_global) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv1_out = 0x3000,
                                lv1_global = 0x4000;
        constexpr std::uint64_t va = 0x8000'0000ull, outside_va = 0xC000'0000ull;
        constexpr std::uint64_t global_va = 0x1'0000'0000ull;
        constexpr std::uint64_t global_leaf_va = 0x1'0020'0000ull;
        constexpr std::uint64_t pa_old = 0x40'0000ull, pa_new = 0x60'0000ull;
        constexpr std::uint64_t outside_old = 0x80'0000ull, outside_new = 0xA0'0000ull;
        constexpr std::uint64_t global_old = 0xC0'0000ull, global_new = 0xE0'0000ull;
        constexpr std::uint64_t global_leaf_old = 0x100'0000ull,
                                global_leaf_new = 0x120'0000ull;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_g = 32, pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        const auto root_slot = [&](std::uint64_t v) {
            return root + ((v >> 30) & 0x1FF) * 8;
        };
        const auto leaf_slot = [&](std::uint64_t table, std::uint64_t v) {
            return table + ((v >> 21) & 0x1FF) * 8;
        };

        mem.store_phys<std::uint64_t>(root_slot(va), ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1, va), ((pa_old >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(root_slot(outside_va), ((lv1_out >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_out, outside_va),
                                      ((outside_old >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(root_slot(global_va),
                                      ((lv1_global >> 12) << 10) | pte_v | pte_g);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_global, global_va),
                                      ((global_old >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_global, global_leaf_va),
                                      ((global_leaf_old >> 12) << 10) | leaf | pte_g);

        constexpr std::uint64_t old0 = 0x1111, old1 = 0x2222, new0 = 0xAAAA, new1 = 0xBBBB;
        constexpr std::uint64_t old_out = 0x3333, new_out = 0xCCCC;
        constexpr std::uint64_t old_global = 0x4444, new_global = 0xDDDD;
        constexpr std::uint64_t old_global_leaf = 0x5555, new_global_leaf = 0xEEEE;
        mem.store_phys<std::uint64_t>(pa_old, old0);
        mem.store_phys<std::uint64_t>(pa_old + 0x1000, old1);
        mem.store_phys<std::uint64_t>(pa_new, new0);
        mem.store_phys<std::uint64_t>(pa_new + 0x1000, new1);
        mem.store_phys<std::uint64_t>(outside_old, old_out);
        mem.store_phys<std::uint64_t>(outside_new, new_out);
        mem.store_phys<std::uint64_t>(global_old, old_global);
        mem.store_phys<std::uint64_t>(global_new, new_global);
        mem.store_phys<std::uint64_t>(global_leaf_old, old_global_leaf);
        mem.store_phys<std::uint64_t>(global_leaf_new, new_global_leaf);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (8ull << 60) | (std::uint64_t{3} << 44) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        mem_sv39::jit_page_info info{};
        check(mem.jit_query_page(va, info), "Sv39 JIT query succeeds for 2M mapping");
        cvm2test::check_eq(info.leaf_shift, std::uint8_t{21},
                 "Sv39 2M walk reports its original leaf size");
        check(ld<std::uint64_t>(mem, va) == old0 &&
              ld<std::uint64_t>(mem, va + 0x1000) == old1 &&
              ld<std::uint64_t>(mem, outside_va) == old_out &&
              ld<std::uint64_t>(mem, global_va) == old_global &&
              ld<std::uint64_t>(mem, global_leaf_va) == old_global_leaf,
              "warm same-leaf, outside-range, leaf-global, and ancestor-global translations");
        mem_sv39::jit_page_info page_info{};
        check(mem.jit_query_page(global_va, page_info) && page_info.pte_global,
              "Sv39 JIT metadata carries non-leaf G");
        check(page_info.leaf_shift == 21,
              "Sv39 JIT metadata identifies the original 2M leaf");
        check(mem.jit_query_page(global_leaf_va, page_info) && page_info.pte_global,
              "Sv39 JIT metadata carries leaf G");
        check(page_info.leaf_shift == 21,
              "Sv39 G leaf metadata identifies its original 2M leaf");

        mem.store_phys<std::uint64_t>(leaf_slot(lv1, va), ((pa_new >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_out, outside_va),
                                      ((outside_new >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_global, global_va),
                                      ((global_new >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(leaf_slot(lv1_global, global_leaf_va),
                                      ((global_leaf_new >> 12) << 10) | leaf | pte_g);
        mem.invalidate_translation({va, std::uint16_t{3}, false});
        check(ld<std::uint64_t>(mem, va) == new0 &&
              ld<std::uint64_t>(mem, va + 0x1000) == new1,
              "scoped VA fence refreshes every cached 4K fragment in the 2M leaf");
        check(ld<std::uint64_t>(mem, outside_va) == old_out,
              "scoped VA fence preserves a mapping outside its conservative 1G range");
        check(ld<std::uint64_t>(mem, global_va) == old_global,
              "ASID-specific VA fence preserves an ancestor-global translation");
        check(ld<std::uint64_t>(mem, global_leaf_va) == old_global_leaf,
              "ASID-specific VA fence preserves a leaf-global translation");

        mem.invalidate_translation({global_va, std::nullopt, true});
        check(ld<std::uint64_t>(mem, global_va) == new_global,
              "VA-only fence includes and refreshes an ancestor-global translation");
        check(ld<std::uint64_t>(mem, global_leaf_va) == old_global_leaf,
              "VA-only fence preserves a different leaf-global mapping in the same 1G region");
        mem.invalidate_translation({global_leaf_va, std::nullopt, true});
        check(ld<std::uint64_t>(mem, global_leaf_va) == new_global_leaf,
              "a matching VA-only fence refreshes the leaf-global translation");
    }

    CVMT_CASE(sv39_scoped_fence_refreshes_fragments_in_one_gigabyte_leaf) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t root = 0x1000, va = 0x8000'0000ull;
        constexpr std::uint64_t offset = 0x20'0000ull;
        constexpr std::uint64_t pa_new = 0x4000'0000ull;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        const auto root_slot = root + ((va >> 30) & 0x1FF) * 8;
        mem.store_phys<std::uint64_t>(root_slot, leaf); // 1 GiB leaf mapping PA 0
        mem.store_phys<std::uint64_t>(offset, 0x1111'2222'3333'4444ull);
        mem.store_phys<std::uint64_t>(offset + 0x1000, 0x5555'6666'7777'8888ull);
        mem.store_phys<std::uint64_t>(pa_new + offset, 0xAAAA'BBBB'CCCC'DDDDull);
        mem.store_phys<std::uint64_t>(pa_new + offset + 0x1000, 0xEEEE'FFFF'0000'1111ull);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (8ull << 60) | (std::uint64_t{3} << 44) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        mem_sv39::jit_page_info info{};
        check(mem.jit_query_page(va + offset, info) && info.leaf_shift == 30,
              "Sv39 1G walk reports its original leaf size");
        check(ld<std::uint64_t>(mem, va + offset) == 0x1111'2222'3333'4444ull &&
              ld<std::uint64_t>(mem, va + offset + 0x1000) == 0x5555'6666'7777'8888ull,
              "warm two 4K fragments of an Sv39 1G leaf");
        mem.store_phys<std::uint64_t>(root_slot, ((pa_new >> 12) << 10) | leaf);
        mem.invalidate_translation({va + offset, std::uint16_t{3}, false});
        check(ld<std::uint64_t>(mem, va + offset) == 0xAAAA'BBBB'CCCC'DDDDull &&
              ld<std::uint64_t>(mem, va + offset + 0x1000) == 0xEEEE'FFFF'0000'1111ull,
              "scoped VA fence refreshes all warmed 4K fragments in an Sv39 1G leaf");
    }

    CVMT_CASE(sv39_scoped_fence_preserves_unrelated_4k_leaf_inside_same_1g_region) {
        mem_sv39 mem{limit};
        constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv0 = 0x3000;
        constexpr std::uint64_t va = 0x8000'0000ull, unrelated = va + 0x2000;
        constexpr std::uint64_t old_a = 0x40'0000, new_a = 0x60'0000;
        constexpr std::uint64_t old_b = 0x80'0000, new_b = 0xA0'0000;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;
        mem.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8,
                                      ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv1 + ((va >> 21) & 0x1FF) * 8,
                                      ((lv0 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv0 + ((va >> 12) & 0x1FF) * 8,
                                      ((old_a >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(lv0 + ((unrelated >> 12) & 0x1FF) * 8,
                                      ((old_b >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(old_a, 0x1111);
        mem.store_phys<std::uint64_t>(new_a, 0xAAAA);
        mem.store_phys<std::uint64_t>(old_b, 0x2222);
        mem.store_phys<std::uint64_t>(new_b, 0xBBBB);
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (8ull << 60) | (std::uint64_t{3} << 44) | (root >> 12);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        check(ld<std::uint64_t>(mem, va) == 0x1111 &&
              ld<std::uint64_t>(mem, unrelated) == 0x2222,
              "warm neighboring 4K leaves in one Sv39 1G range");
        mem.store_phys<std::uint64_t>(lv0 + ((va >> 12) & 0x1FF) * 8,
                                      ((new_a >> 12) << 10) | leaf);
        mem.store_phys<std::uint64_t>(lv0 + ((unrelated >> 12) & 0x1FF) * 8,
                                      ((new_b >> 12) << 10) | leaf);
        mem.invalidate_translation({va, std::uint16_t{3}, false});
        check(ld<std::uint64_t>(mem, va) == 0xAAAA,
              "selected Sv39 4K leaf is refreshed");
        check(ld<std::uint64_t>(mem, unrelated) == 0x2222,
              "unrelated Sv39 4K leaf in the same max range remains cached");
    }

    // ------------------------------------------------------- 页槽失效与三档一致

    /// 页槽只记「上一轮已经放行过的事实」，凡是能让结论翻转的东西都必须让槽
    /// 失效：换特权级、改允许位、改保护条目、发栅栏。漏掉任一项都不会当场炸，
    /// 只会在某个罕见的时序上放行一次不该放行的访存，所以四个维度各验一遍。
    ///
    /// 用带 S/U 与 PMP 的档：没有保护策略时 allows 恒真，保护那一维测不出来
    CVMT_CASE(sv39_slot_stamp) {
        using mem_t = cvm2::memory<isa::rv64i, isa::mode_s, isa::mode_u, isa::sv39>;
        using pmp_t = cvm2::detail::memory::pmp_file;

        mem_t mem{limit};

        constexpr std::uint64_t va = 0x8000'0000ull;
        constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv0 = 0x3000, pa = 0x4000;
        constexpr std::uint64_t pte_v = 1, pte_r = 2, pte_w = 4, pte_x = 8;
        constexpr std::uint64_t pte_u = 16, pte_a = 64, pte_d = 128;
        constexpr std::uint64_t leaf = pte_v | pte_r | pte_w | pte_x | pte_u | pte_a | pte_d;

        mem.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8, ((lv1 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv1 + ((va >> 21) & 0x1FF) * 8, ((lv0 >> 12) << 10) | pte_v);
        mem.store_phys<std::uint64_t>(lv0, ((pa >> 12) << 10) | leaf);

        constexpr std::uint64_t value = 0x5A5A'1234'5678'9ABCull;
        mem.store_phys<std::uint64_t>(pa, value);

        // 一条条目都没有时，非机器模式一律被拒——先给整段物理空间放行，
        // 否则下面第一次读就停在保护上，测不到翻译与页槽
        auto& pmp = mem.pmp();
        pmp.set_addr(0, ~std::uint64_t{0}); // NAPOT 全 1 = 整段物理空间
        pmp.set_cfg(0, pmp_t::r | pmp_t::w | pmp_t::x | pmp_t::a_napot);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (8ull << 60) | (root >> 12);
        ctx.level = cvm2::mode_u;
        mem.set_ctx(ctx);

        check(ld<std::uint64_t>(mem, va) == value, "用户级读用户页（顺带填槽）");

        // 同一份 satp，只换特权级：用户页在监督级且 SUM 关闭时不可读。
        // 槽若不跟着失效，这一次会直接按旧结论从页指针拷贝
        ctx.level = cvm2::mode_s;
        ctx.sum   = false;
        mem.set_ctx(ctx);
        check(throws<cvm2::page_fault>([&] { return err_of(mem.load<std::uint8_t>(va)); }),
              "换特权级后数据槽不放行");
        check(throws<cvm2::page_fault>([&] { return err_of(mem.fetch<std::uint16_t>(va)); }),
              "换特权级后取指槽不放行");

        // SUM 是第二个能让结论翻转的方向位
        ctx.sum = true;
        mem.set_ctx(ctx);
        check(ld<std::uint8_t>(mem, va) == static_cast<std::uint8_t>(value & 0xFF),
              "SUM 打开后监督级可读用户页");

        // 保护条目：写一次填槽，再单独拿掉写权
        mem.store<std::uint64_t>(va, value);
        check(ld<std::uint64_t>(mem, va) == value, "PMP 放行后写读往返");

        pmp.set_cfg(0, pmp_t::r | pmp_t::x | pmp_t::a_napot);
        check(throws<cvm2::memory_fault>([&] { return err_of(mem.store<std::uint8_t>(va, 1)); }),
              "拿掉写权后写槽不放行");
        check(ld<std::uint8_t>(mem, va) == static_cast<std::uint8_t>(value & 0xFF),
              "拿掉写权不影响读");

        // 取指槽同理：先让用户级取一次指把槽填上，再单独拿掉执行权。
        // 页本身是用户页，监督级取指本来就被页权限拦下，测不到保护那一维
        pmp.set_cfg(0, pmp_t::r | pmp_t::w | pmp_t::x | pmp_t::a_napot);
        ctx.level = cvm2::mode_u;
        mem.set_ctx(ctx);
        check(!mem.fetch<std::uint16_t>(va).err, "用户级取指成功（顺带填槽）");

        pmp.set_cfg(0, pmp_t::r | pmp_t::w | pmp_t::a_napot);
        check(throws<cvm2::memory_fault>([&] { return err_of(mem.fetch<std::uint16_t>(va)); }),
              "拿掉执行权后取指槽不放行");

        // 版本：栅栏之后改页表必须立刻生效，这一次改的是叶项指向
        pmp.set_cfg(0, pmp_t::r | pmp_t::w | pmp_t::x | pmp_t::a_napot);
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);
        constexpr std::uint64_t pa2 = 0x6000;
        mem.store_phys<std::uint64_t>(pa2, value ^ 0xFFFFull);
        const std::uint64_t moved = ((pa2 >> 12) << 10) | leaf;
        mem.store_phys<std::uint64_t>(lv0, moved); // 走物理写，不触发宿主改写的作废
        check(ld<std::uint64_t>(mem, va) != (value ^ 0xFFFFull), "未发栅栏时旧翻译仍可见");
        mem.bump_version();
        check(ld<std::uint64_t>(mem, va) == (value ^ 0xFFFFull), "栅栏之后槽按新翻译取数");
    }

    /// 三档取指一致：裸地址、两级页表、三级页表对同一段字节给出同一条指令，
    /// 页尾的 32 位取指在三档下也要拼出同一个字。裸模式靠物理连续，
    /// 两种分页靠逐字节翻译——路径不同，结果必须相同
    CVMT_CASE(modes_fetch_agree) {
        constexpr std::uint32_t inst = 0x0209'3783u; // ld a5,0(zero) 的编码
        constexpr std::uint8_t  bytes[4] = {0x83, 0x37, 0x09, 0x02};

        // 裸地址：代码放在 0x4000；页尾那一份跨到物理相邻的下一页
        mem_plain bare{limit};
        bare.write(0x4000, bytes, sizeof(bytes));
        bare.write(0x4FFE, bytes, sizeof(bytes));
        check(bare.fetch<std::uint32_t>(0x4000).value == inst, "裸地址取指");
        check(bare.fetch<std::uint32_t>(0x4FFE).value == inst, "裸地址页尾跨页取指");

        // 两级页表：va 0x8000'0000 与 0x8000'1000 映到不连续的物理页
        mem_sv32 m32{limit};
        {
            constexpr std::uint32_t va = 0x8000'0000u;
            constexpr std::uint32_t root = 0x1000, tab = 0x2000, pa0 = 0x4000, pa1 = 0x6000;
            constexpr std::uint32_t v = 1, r = 2, w = 4, x = 8, a = 64, d = 128;
            m32.store_phys<std::uint32_t>(root + ((va >> 22) & 0x3FF) * 4, ((tab >> 12) << 10) | v);
            m32.store_phys<std::uint32_t>(tab + ((va >> 12) & 0x3FF) * 4, ((pa0 >> 12) << 10) | (v | r | w | x | a | d));
            m32.store_phys<std::uint32_t>(tab + (((va + 0x1000) >> 12) & 0x3FF) * 4, ((pa1 >> 12) << 10) | (v | r | w | x | a | d));
            m32.write(pa0, bytes, sizeof(bytes));            // 页首的整条指令
            m32.write(pa0 + 0xFFE, bytes, 2);                // 页尾那一半
            m32.write(pa1, bytes + 2, 2);                    // 下一页页首的另一半
            cvm2::detail::memory::mmu_ctx c{};
            c.satp  = (1u << 31) | (root >> 12);
            c.level = cvm2::mode_s;
            m32.set_ctx(c);
            check(m32.fetch<std::uint32_t>(va).value == inst, "Sv32 取指");
            check(m32.fetch<std::uint32_t>(va + 0xFFE).value == inst, "Sv32 页尾跨页取指");
            check(!m32.store<std::uint32_t>(va + 0xFFE, inst), "Sv32 page-split typed store");
            check(m32.load<std::uint32_t>(va + 0xFFE).value == inst,
                  "Sv32 page-split typed load decodes guest little-endian");
            check(m32.load_phys<std::uint8_t>(pa0 + 0xFFE).value == bytes[0] &&
                      m32.load_phys<std::uint8_t>(pa1).value == bytes[2],
                  "Sv32 page-split store writes guest little-endian byte order");
            check(m32.fetch<std::uint32_t>(va + 0xFFE).value == inst,
                  "Sv32 page-split fetch decodes guest little-endian");
        }

        // 三级页表：同构，页表基址抬高
        mem_sv39 m39{limit};
        {
            constexpr std::uint64_t va = 0x8000'0000ull;
            constexpr std::uint64_t root = 0x1000, lv1 = 0x2000, lv0 = 0x3000;
            constexpr std::uint64_t pa0 = 0x4000, pa1 = 0x6000;
            constexpr std::uint64_t leaf = 1 | 2 | 4 | 8 | 64 | 128;
            m39.store_phys<std::uint64_t>(root + ((va >> 30) & 0x1FF) * 8, ((lv1 >> 12) << 10) | 1);
            m39.store_phys<std::uint64_t>(lv1 + ((va >> 21) & 0x1FF) * 8, ((lv0 >> 12) << 10) | 1);
            m39.store_phys<std::uint64_t>(lv0, ((pa0 >> 12) << 10) | leaf);
            m39.store_phys<std::uint64_t>(lv0 + 8, ((pa1 >> 12) << 10) | leaf);
            m39.write(pa0, bytes, sizeof(bytes));
            m39.write(pa0 + 0xFFE, bytes, 2);
            m39.write(pa1, bytes + 2, 2);
            cvm2::detail::memory::mmu_ctx c{};
            c.satp  = (8ull << 60) | (root >> 12);
            c.level = cvm2::mode_s;
            m39.set_ctx(c);
            check(m39.fetch<std::uint32_t>(va).value == inst, "Sv39 取指");
            check(m39.fetch<std::uint32_t>(va + 0xFFE).value == inst, "Sv39 页尾跨页取指");
            check(!m39.store<std::uint32_t>(va + 0xFFE, inst), "Sv39 page-split typed store");
            check(m39.load<std::uint32_t>(va + 0xFFE).value == inst,
                  "Sv39 page-split typed load decodes guest little-endian");
            check(m39.load_phys<std::uint8_t>(pa0 + 0xFFE).value == bytes[0] &&
                      m39.load_phys<std::uint8_t>(pa1).value == bytes[2],
                  "Sv39 page-split store writes guest little-endian byte order");
            check(m39.fetch<std::uint32_t>(va + 0xFFE).value == inst,
                  "Sv39 page-split fetch decodes guest little-endian");
        }
    }

    // ------------------------------------------------------- 保留集的物理地址

    /// 保留按物理地址记：两个虚拟地址映射同一物理页时，写其中一个要让另一个的保留失效。
    /// 若按虚拟地址记，别名写会漏掉失效，条件存储于是错误地成功
CVMT_CASE(aliased_reservation) {
        mem_asv32 mem{limit};
        constexpr std::uint32_t va1 = 0x8000'0000; // vpn1 = 0x200，vpn0 = 0
        constexpr std::uint32_t va2 = 0x8000'1000; // 同 vpn1，vpn0 = 1，页内偏移同样是 0

        constexpr std::uint32_t root = 0x1000, leaf_tab = 0x2000, pa = 0x3000;
        constexpr std::uint32_t pte_v = 1u << 0, pte_r = 1u << 1, pte_w = 1u << 2;
        constexpr std::uint32_t pte_x = 1u << 3, pte_a = 1u << 6, pte_d = 1u << 7;
        constexpr std::uint32_t flags = pte_v | pte_r | pte_w | pte_x | pte_a | pte_d;

        // 同一个根项、两个叶项，都指向同一张物理页
        mem.store_phys<std::uint32_t>(root + ((va1 >> 22) & 0x3FF) * 4, ((leaf_tab >> 12) << 10) | pte_v);
        mem.store_phys<std::uint32_t>(leaf_tab + ((va1 >> 12) & 0x3FF) * 4, ((pa >> 12) << 10) | flags);
        mem.store_phys<std::uint32_t>(leaf_tab + ((va2 >> 12) & 0x3FF) * 4, ((pa >> 12) << 10) | flags);

        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp  = (1u << 31) | 1u;
        ctx.level = cvm2::mode_s;
        mem.set_ctx(ctx);

        constexpr auto load_acc  = cvm2::page_fault::access::load;
        constexpr auto store_acc = cvm2::page_fault::access::store;

        check(mem.phys_of(va1, load_acc).pa == pa && mem.phys_of(va2, load_acc).pa == pa,
              "两个 VA 翻译到同一物理页");

        mem.store<std::uint32_t>(va1, 0x1111'1111);
        check(mem.load_phys<std::uint32_t>(pa).value == 0x1111'1111, "经 va1 写落在 pa");

        mem.resv().arm(mem.phys_of(va1, load_acc).pa);
        check(mem.resv().valid(), "va1 的 LR 登记了保留");

        mem.store<std::uint32_t>(va2, 0x2222'2222); // 别名写必须让保留失效
        check(!mem.resv().valid(), "别名 VA 的写让保留失效");
        check(ld<std::uint32_t>(mem, va1) == 0x2222'2222, "两个 VA 读到同一份数据");

        // 反方向：保留在 va1，SC 用 va2 兑现——保留集在物理地址上，同一块就该成功
        mem.resv().arm(mem.phys_of(va1, load_acc).pa);
        check(mem.resv().commit(mem.phys_of(va2, store_acc).pa), "同一物理块换个 VA 也能兑现保留");
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
