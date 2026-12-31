#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/memory/va_table.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    namespace isa = cvm2::isa;

    constexpr std::uint64_t satp_root(std::uint64_t ppn) {
        return (std::uint64_t{8} << 60) | ppn;
    }

    struct sfence_observer_counter {
        unsigned calls = 0;
        bool succeed = true;
        static bool notify(void* owner,
                           const cvm2::detail::memory::sfence_scope&) noexcept {
            auto& counter = *static_cast<sfence_observer_counter*>(owner);
            ++counter.calls;
            return counter.succeed;
        }
    };

    struct pt_observer_counter {
        unsigned calls = 0;
        std::uint64_t last_ppn = 0;
        bool succeed = true;
        static bool notify(void* owner, std::uint64_t ppn) noexcept {
            auto& counter = *static_cast<pt_observer_counter*>(owner);
            ++counter.calls;
            counter.last_ppn = ppn;
            return counter.succeed;
        }
    };
}

CVMT_CASE(jit_context_tokens_retain_exact_space_and_permission_variants) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);

    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    const auto a = mem.jit_context_id();
    const auto epoch = mem.jit_version();
    ctx.satp = satp_root(2);
    mem.set_ctx(ctx);
    const auto b = mem.jit_context_id();
    check(a != b && mem.jit_version() == epoch,
          "different SATP roots have stable identities at one mapping epoch");
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "A to B to A reuses the resident A context ID");

    ctx.set_level(cvm2::mode_u, cvm2::mode_u);
    mem.set_ctx(ctx);
    const auto u = mem.jit_context_id();
    check(u != a, "U permissions have a distinct context token");
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "returning to S reuses the exact S context");
    ctx.sum = true;
    mem.set_ctx(ctx);
    const auto sum = mem.jit_context_id();
    check(sum != a, "SUM is part of the exact context key");
    ctx.sum = false;
    ctx.mxr = true;
    mem.set_ctx(ctx);
    check(mem.jit_context_id() != a && mem.jit_context_id() != sum,
          "MXR is part of the exact context key");
    ctx.sum = false;
    ctx.mxr = false;
    ctx.set_level(cvm2::mode_m, cvm2::mode_s); // MPRV effective data level S
    mem.set_ctx(ctx);
    const auto mprv_s = mem.jit_context_id();
    ctx.set_level(cvm2::mode_m, cvm2::mode_m);
    mem.set_ctx(ctx);
    check(mem.jit_context_id() != mprv_s,
          "MPRV effective data privilege is part of the exact context key");
}

CVMT_CASE(jit_context_tokens_global_epoch_and_pmp_invalidate_all_spaces) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(3);
    mem.set_ctx(ctx);
    const auto a = mem.jit_context_id();
    const auto before_fence_epoch = mem.jit_version();
    ctx.satp = satp_root(4);
    mem.set_ctx(ctx);
    const auto b = mem.jit_context_id();
    const auto before_fence_b_epoch = mem.jit_version();

    mem.invalidate_translation(cvm2::memory<isa::rv64i, isa::sv39>::jit_sfence_scope{});
    const auto after_fence_epoch = mem.jit_version();
    check(after_fence_epoch != before_fence_b_epoch && after_fence_epoch != before_fence_epoch,
          "global SFENCE advances mapping epoch without changing context identity");
    check_eq(mem.jit_context_id(), b, "global SFENCE preserves active B context ID");
    ctx.satp = satp_root(3);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), a, "global SFENCE preserves inactive A context ID");
    check_eq(mem.jit_version(), after_fence_epoch,
             "all contexts observe the same global mapping epoch");

    std::array<std::byte, 4096> borrowed{};
    const auto before_map = mem.jit_version();
    const auto map_context = mem.jit_context_id();
    check(!mem.map_borrowed(0x10000, borrowed.data(), borrowed.size(), false),
          "map_borrowed succeeds in paged memory");
    const auto after_map = mem.jit_version();
    check(after_map != before_map && mem.jit_context_id() == map_context,
          "map_borrowed advances epoch while preserving context identity");
    ctx.satp = satp_root(4);
    mem.set_ctx(ctx);
    check_eq(mem.jit_context_id(), b, "mapping change preserves inactive B identity");
    check_eq(mem.jit_version(), after_map,
             "mapping change is one global epoch shared by all contexts");
    const auto before_unmap = mem.jit_version();
    check(!mem.unmap(0x10000, borrowed.size()), "unmap succeeds in paged memory");
    check(mem.jit_version() != before_unmap, "unmap globally advances mapping epoch");

    using guarded_t = cvm2::memory<isa::rv64i, isa::mode_s>;
    guarded_t guarded{0x20000};
    const auto before_pmp = guarded.jit_version();
    guarded.pmp().set_addr(0, ~std::uint64_t{0});
    const auto after_pmp = guarded.jit_version();
    check(after_pmp != before_pmp,
          "PMP generation change advances global mapping epoch");
    guarded.set_priv(cvm2::mode_s, cvm2::mode_s);
    const auto s = guarded.jit_context_id();
    guarded.set_priv(cvm2::mode_u, cvm2::mode_u);
    check(guarded.jit_context_id() != s,
          "guarded bare privilege changes select distinct context IDs");
}

CVMT_CASE(sfence_observers_are_multiple_raii_and_fail_closed) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    sfence_observer_counter first{}, second{};
    auto first_handle = mem.register_sfence_observer(&first, &sfence_observer_counter::notify);
    auto second_handle = mem.register_sfence_observer(&second, &sfence_observer_counter::notify);
    check(static_cast<bool>(first_handle) && static_cast<bool>(second_handle),
          "two JIT observers register on one memory");
    mem.invalidate_translation({0x4000, std::uint16_t{3}, false});
    check_eq(first.calls, 1u, "first observer receives scoped fence");
    check_eq(second.calls, 1u, "second observer receives scoped fence");

    first_handle.reset();
    auto moved = std::move(mem);
    moved.invalidate_translation({0x8000, std::uint16_t{3}, false});
    check_eq(first.calls, 1u, "RAII reset detaches the first observer");
    check_eq(second.calls, 2u, "observer state follows moved memory");

    mem_t crowded{0x20000};
    std::array<sfence_observer_counter, 9> counters{};
    std::array<cvm2::detail::memory::sfence_observer_handle, 9> handles{};
    for (std::size_t i = 0; i < handles.size(); ++i)
        handles[i] = crowded.register_sfence_observer(
            &counters[i], &sfence_observer_counter::notify);
    check(!static_cast<bool>(handles.back()), "observer capacity exhaustion is reported");
    const auto before = crowded.jit_version();
    crowded.invalidate_translation({0x4000, std::uint16_t{3}, false});
    check(crowded.jit_version() != before,
          "observer capacity exhaustion falls back to global epoch invalidation");
}

CVMT_CASE(pt_and_sfence_observers_share_slot_with_independent_raii) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    sfence_observer_counter sfence{};
    pt_observer_counter pt{};
    auto sfence_handle = mem.register_sfence_observer(&sfence, &sfence_observer_counter::notify);
    auto pt_handle = mem.register_pt_observer(&pt, &pt_observer_counter::notify);
    check(static_cast<bool>(sfence_handle) && static_cast<bool>(pt_handle),
          "SFENCE and PT callbacks register together");
    check(mem.set_page_table_tracking_enabled(true), "tracking enables after full invalidation");

    check(mem.mark_page_table_page(0x3000), "root page is marked in the authoritative bitmap");
    check_eq(pt.calls, 1u, "PT callback receives a newly marked page");
    check_eq(pt.last_ppn, std::uint64_t{3}, "PT callback receives physical page number");
    mem.invalidate_translation({0x4000, std::uint16_t{3}, false});
    check_eq(sfence.calls, 1u, "scoped fence invokes only the SFENCE callback");
    check_eq(pt.calls, 1u, "SFENCE notification never invokes PT callback");

    sfence_handle.reset();
    check(mem.mark_page_table_page(0x4000), "PT handle survives independent SFENCE teardown");
    check_eq(pt.calls, 2u, "PT callback remains registered after SFENCE teardown");
    mem.invalidate_translation({0x8000, std::uint16_t{3}, false});
    check_eq(sfence.calls, 1u, "removed SFENCE callback is not invoked");

    auto moved_pt = std::move(pt_handle);
    check(!static_cast<bool>(pt_handle) && static_cast<bool>(moved_pt),
          "moving PT handle transfers one registration token");
    moved_pt.reset();
    auto reused = mem.register_sfence_observer(&sfence, &sfence_observer_counter::notify);
    check(static_cast<bool>(reused), "owner slot is reusable after independent teardown");
    mem.invalidate_translation({0x9000, std::uint16_t{3}, false});
    check_eq(sfence.calls, 2u, "reused owner receives later scoped notification");
}

CVMT_CASE(pt_observer_overflow_is_immediately_sticky_unknown) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    std::array<pt_observer_counter, 9> counters{};
    std::array<cvm2::detail::memory::pt_observer_handle, 9> handles{};
    for (std::size_t i = 0; i < handles.size(); ++i)
        handles[i] = mem.register_pt_observer(&counters[i], &pt_observer_counter::notify);
    check(!static_cast<bool>(handles.back()), "ninth PT observer exceeds shared capacity");
    check(mem.page_table_tracking_unknown(),
          "PT registration overflow sets sticky unknown before any page notification");
    check(!mem.set_page_table_tracking_enabled(true),
          "sticky unknown refuses clean-fence elision");
}

CVMT_CASE(pt_observer_callback_failure_is_sticky_unknown) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    pt_observer_counter observer{};
    observer.succeed = false;
    auto handle = mem.register_pt_observer(&observer, &pt_observer_counter::notify);
    check(static_cast<bool>(handle), "PT observer callback registers");
    check(mem.set_page_table_tracking_enabled(true), "tracking starts with an empty observer");
    check(!mem.mark_page_table_page(0x1000), "failed mirror callback reports incomplete tracking");
    check(mem.page_table_tracking_unknown(), "callback failure makes unknown sticky");
    check(!mem.set_page_table_tracking_enabled(true),
          "callback failure prevents a later clean tracking interval");
}

CVMT_CASE(pt_tracking_elides_only_clean_global_fences) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    check(mem.set_page_table_tracking_enabled(true), "known tracking interval starts after full bump");
    check(mem.mark_page_table_page(0x1000), "root page enters PT bitmap");
    const auto clean_before = mem.jit_version();
    mem.invalidate_translation({});
    check_eq(mem.jit_version(), clean_before, "clean global fence skips the epoch bump");
    check_eq(mem.page_table_tracking_counters().clean_elided, std::uint64_t{1},
             "clean fence counter records one elision");
    check_eq(mem.page_table_tracking_counters().global_bumps_avoided, std::uint64_t{1},
             "avoided global bump counter increments once");

    check(mem.note_page_table_write(0x1008, 8), "PTE write marks tracker dirty");
    check(mem.page_table_tracking_dirty(), "PT write remains dirty until full fence");
    const auto dirty_before = mem.jit_version();
    mem.invalidate_translation({std::nullopt, std::uint16_t{7}, false});
    check(mem.jit_version() != dirty_before, "dirty scoped fence uses one global invalidation");
    check(!mem.page_table_tracking_dirty(), "completed full fallback clears dirty state");
    check_eq(mem.page_table_tracking_counters().dirty_forced_global, std::uint64_t{1},
             "dirty fallback counter records one forced global invalidation");
    check_eq(mem.page_table_tracking_counters().writes_by_source[
                 static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::guest_va)],
             std::uint64_t{1}, "PT write source counter records guest VA write");
    const auto after_fallback = mem.jit_version();
    mem.invalidate_translation({});
    check_eq(mem.jit_version(), after_fallback, "later clean global fence elides again");
}

CVMT_CASE(pt_write_sources_dirty_without_write_time_global_bumps) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    check(mem.set_page_table_tracking_enabled(true), "start tracked interval");
    check(mem.mark_page_table_page(0x1000), "classify page as a PT page");
    std::uint8_t byte = 0x5a;

    auto check_no_bump_and_dirty = [&](auto&& write, const char* label) {
        const auto before = mem.jit_version();
        check(!write(), label);
        check_eq(mem.jit_version(), before, "data write does not bump translation epoch");
        check(mem.page_table_tracking_dirty(), "write to PT page marks dirty");
        mem.invalidate_translation({});
        check(!mem.page_table_tracking_dirty(), "completed global fallback clears dirty");
    };
    check_no_bump_and_dirty([&] { return mem.write(0x1000, &byte, 1); },
                            "host write to PT page succeeds");
    check_no_bump_and_dirty([&] { return mem.write_dma(0x1001, &byte, 1); },
                            "device DMA write to PT page succeeds");
    check_no_bump_and_dirty([&] { return mem.store_phys<std::uint8_t>(0x1002, byte); },
                            "store_phys write to PT page succeeds");
    check_no_bump_and_dirty([&] { return mem.write_cmo_zero(0x1003, &byte, 1); },
                            "CMO write to PT page succeeds");

    const auto source_counts = mem.page_table_tracking_counters().writes_by_source;
    check_eq(source_counts[static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::host_write)],
             std::uint64_t{1}, "host write source counted once");
    check_eq(source_counts[static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::device_dma)],
             std::uint64_t{1}, "DMA source counted once");
    check_eq(source_counts[static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::store_phys)],
             std::uint64_t{1}, "physical scalar source counted once");
    check_eq(source_counts[static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::cmo)],
             std::uint64_t{1}, "CMO source counted once");
}

CVMT_CASE(writable_borrowed_mapping_makes_tracker_sticky_unknown) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    check(mem.set_page_table_tracking_enabled(true), "start tracked interval");
    std::array<std::byte, 4096> borrowed{};
    check(!mem.map_borrowed(0x1000, borrowed.data(), borrowed.size(), false),
          "writable borrowed mapping succeeds");
    check(mem.page_table_tracking_unknown(),
          "unobservable borrowed writes immediately disable clean elision");
    check(!mem.set_page_table_tracking_enabled(true),
          "writable borrowed lifetime cannot be re-enabled by a fence alone");
}

CVMT_CASE(write_mapping_counts_mapping_source_and_invalidates_epoch) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    check(mem.set_page_table_tracking_enabled(true), "start tracked interval");
    check(mem.mark_page_table_page(0x1000), "classify mapping target as a PT page");
    std::uint8_t byte = 0x5a;
    const auto before = mem.jit_version();
    check(!mem.write_mapping(0x1000, &byte, 1), "write_mapping succeeds on PT page");
    check(mem.jit_version() != before,
          "write_mapping retains its existing immediate translation invalidation");
    check(mem.page_table_tracking_dirty(), "write_mapping marks the PT tracker dirty");
    check_eq(mem.page_table_tracking_counters().writes_by_source[
                 static_cast<std::size_t>(cvm2::detail::memory::pt_write_source::mapping_write)],
             std::uint64_t{1}, "write_mapping source counter increments once");
}

CVMT_CASE(sv39_walk_marks_root_intermediate_and_leaf_before_use) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    constexpr std::uint64_t valid = 1;
    constexpr std::uint64_t leaf = 1 | 2 | 4 | 0x40 | 0x80;
    check(!mem.store_phys<std::uint64_t>(0x1000, (std::uint64_t{2} << 10) | valid),
          "install Sv39 root PTE");
    check(!mem.store_phys<std::uint64_t>(0x2000, (std::uint64_t{3} << 10) | valid),
          "install Sv39 intermediate PTE");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 4 * 8,
                                         (std::uint64_t{8} << 10) | leaf),
          "install Sv39 leaf PTE");

    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    check(mem.set_page_table_tracking_enabled(true), "tracking enables before page-table walk");
    const auto p = mem.phys_of(0x4000, cvm2::page_fault::access::load);
    check(!p.err && p.pa == 0x8000, "Sv39 walk resolves through the three table levels");
    check(mem.page_table_page_marked(0x1000), "Sv39 root page is marked");
    check(mem.page_table_page_marked(0x2000), "Sv39 intermediate page is marked");
    check(mem.page_table_page_marked(0x3000), "Sv39 leaf page is marked");
}

CVMT_CASE(sv32_walk_marks_root_and_leaf_table_pages) {
    using mem_t = cvm2::memory<isa::rv32i, isa::sv32>;
    mem_t mem{0x20000};
    constexpr std::uint32_t valid = 1;
    constexpr std::uint32_t leaf = 1 | 2 | 4 | 0x40 | 0x80;
    check(!mem.store_phys<std::uint32_t>(0x1000, (2u << 10) | valid), "install Sv32 root PTE");
    check(!mem.store_phys<std::uint32_t>(0x2000 + 4 * 4,
                                         (8u << 10) | leaf), "install Sv32 leaf PTE");
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = (std::uint64_t{1} << 31) | 1;
    mem.set_ctx(ctx);
    check(mem.set_page_table_tracking_enabled(true), "enable tracking before Sv32 walk");
    const auto p = mem.phys_of(0x4000, cvm2::page_fault::access::load);
    check(!p.err && p.pa == 0x8000, "Sv32 walk resolves through both levels");
    check(mem.page_table_page_marked(0x1000), "Sv32 root page is marked");
    check(mem.page_table_page_marked(0x2000), "Sv32 leaf-table page is marked");
}

CVMT_CASE(sv39_shared_table_pages_are_marked_once_by_physical_address) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    constexpr std::uint64_t valid = 1;
    constexpr std::uint64_t leaf = 1 | 2 | 4 | 0x40 | 0x80;
    check(!mem.store_phys<std::uint64_t>(0x1000, (std::uint64_t{2} << 10) | valid), "root A");
    check(!mem.store_phys<std::uint64_t>(0x4000, (std::uint64_t{2} << 10) | valid), "root B");
    check(!mem.store_phys<std::uint64_t>(0x2000, (std::uint64_t{3} << 10) | valid), "shared middle");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 8, (std::uint64_t{8} << 10) | leaf),
          "shared leaf");
    check(mem.set_page_table_tracking_enabled(true), "enable shared table tracking");
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    check(!mem.phys_of(0x1000, cvm2::page_fault::access::load).err, "walk root A");
    ctx.satp = satp_root(4);
    mem.set_ctx(ctx);
    check(!mem.phys_of(0x1000, cvm2::page_fault::access::load).err, "walk root B");
    check(mem.page_table_page_marked(0x1000) && mem.page_table_page_marked(0x4000),
          "both physical roots are classified");
    check(mem.page_table_page_marked(0x2000) && mem.page_table_page_marked(0x3000),
          "shared intermediate and leaf tables are classified once by PA");
}

CVMT_CASE(partial_cross_page_store_to_pte_page_forces_dirty_fence) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    constexpr std::uint64_t valid = 1;
    constexpr std::uint64_t leaf_rw_ad_u = 1 | 2 | 4 | 0x40 | 0x80;
    check(!mem.store_phys<std::uint64_t>(0x1000, (std::uint64_t{2} << 10) | valid),
          "install root PTE");
    check(!mem.store_phys<std::uint64_t>(0x2000, (std::uint64_t{3} << 10) | valid),
          "install intermediate PTE");
    check(!mem.store_phys<std::uint64_t>(0x3000 + 4 * 8,
                                         (std::uint64_t{1} << 10) | leaf_rw_ad_u),
          "map guest page onto the classified root table page");
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    check(mem.set_page_table_tracking_enabled(true), "enable tracking before first page walk");
    const auto first = mem.phys_of(0x4fff, cvm2::page_fault::access::store);
    check(!first.err && first.pa == 0x1fff, "first byte resolves into root table page");
    check(mem.page_table_page_marked(0x1000), "root page was classified before partial store");

    const std::uint8_t before = mem.load_phys<std::uint8_t>(0x1fff).value;
    const auto err = mem.store<std::uint16_t>(0x4fff, 0xa55a);
    check(static_cast<bool>(err), "second page fault is returned from split store");
    const std::uint8_t after = mem.load_phys<std::uint8_t>(0x1fff).value;
    check(after != before, "first byte changed before the later page fault");
    check(mem.page_table_tracking_dirty(),
          "pre-marked partial PTE write keeps tracker dirty despite final fault");
    const auto before_fence = mem.jit_version();
    mem.invalidate_translation({});
    check(mem.jit_version() != before_fence,
          "partial PTE write forces a full global fence fallback");
}

CVMT_CASE(sv39_ad_faults_leave_pte_bytes_unchanged) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t mem{0x20000};
    constexpr std::uint64_t valid = 1;
    constexpr std::uint64_t read_only_no_a = 1 | 2;
    constexpr std::uint64_t writable_a_no_d = 1 | 2 | 4 | 0x40;
    check(!mem.store_phys<std::uint64_t>(0x1000, (std::uint64_t{2} << 10) | valid),
          "install root PTE");
    check(!mem.store_phys<std::uint64_t>(0x2000, (std::uint64_t{3} << 10) | valid),
          "install intermediate PTE");
    constexpr std::uint64_t pte_pa = 0x3000 + 8;
    check(!mem.store_phys<std::uint64_t>(pte_pa,
                                         (std::uint64_t{8} << 10) | read_only_no_a),
          "install A-clear leaf PTE");
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    const auto a_before = mem.load_phys<std::uint64_t>(pte_pa).value;
    check(static_cast<bool>(mem.phys_of(0x1000, cvm2::page_fault::access::load).err),
          "A-clear leaf faults on read");
    check_eq(mem.load_phys<std::uint64_t>(pte_pa).value, a_before,
             "A-clear fault does not update PTE bytes");

    check(!mem.store_phys<std::uint64_t>(pte_pa,
                                         (std::uint64_t{8} << 10) | writable_a_no_d),
          "install D-clear writable leaf PTE");
    const auto d_before = mem.load_phys<std::uint64_t>(pte_pa).value;
    check(static_cast<bool>(mem.phys_of(0x1000, cvm2::page_fault::access::store).err),
          "D-clear leaf faults on store");
    check_eq(mem.load_phys<std::uint64_t>(pte_pa).value, d_before,
             "D-clear fault does not update PTE bytes");
}

CVMT_CASE(va_table_scoped_fence_preserves_unrelated_asid_va_and_global_entries) {
    cvm2::jit::va_table table{64};
    std::byte page{};
    std::uint64_t pa_page = 0;
    std::byte* host_page = nullptr;
    constexpr std::uint64_t va = 0x2000;
    constexpr std::uint64_t outside_va = 0x4000'0000;
    constexpr std::uint64_t same_gigabyte_va = 0x5000;
    table.insert(va, 0x9000, 3, 1, cvm2::jit::va_table::read, &page, false, 3, 12);
    table.insert(va, 0xA000, 4, 1, cvm2::jit::va_table::read, &page, false, 4, 12);
    table.insert(outside_va, 0xB000, 3, 1, cvm2::jit::va_table::read, &page, false, 3, 12);
    table.insert(same_gigabyte_va, 0xD000, 3, 1, cvm2::jit::va_table::read, &page,
                 false, 3, 12);
    table.insert(va, 0xC000, 5, 1, cvm2::jit::va_table::read, &page, true, 5, 12);

    check(table.invalidate_scoped(va, std::uint16_t{3}, false),
          "known leaf metadata makes scoped invalidation exact");
    check(!table.lookup(va, 3, 1, cvm2::jit::va_table::read, pa_page, &host_page),
          "matching ASID and VA entry is invalidated");
    check(table.lookup(va, 4, 1, cvm2::jit::va_table::read, pa_page, &host_page) &&
              pa_page == 0xA000,
          "same VA in an unrelated ASID remains cached");
    check(table.lookup(outside_va, 3, 1, cvm2::jit::va_table::read, pa_page, &host_page) &&
              pa_page == 0xB000,
          "same ASID outside the selected leaf remains cached");
    check(table.lookup(same_gigabyte_va, 3, 1, cvm2::jit::va_table::read, pa_page, &host_page) &&
              pa_page == 0xD000,
          "unrelated 4K leaf inside the same 1G region remains cached");
    check(table.lookup(va, 5, 1, cvm2::jit::va_table::read, pa_page, &host_page, true) &&
              pa_page == 0xC000,
          "ASID-specific fence preserves global entry");
}

CVMT_CASE(va_table_leaf_sidecar_stays_synchronized_with_entry_lifecycle) {
    cvm2::jit::va_table table{1};
    std::byte page{};
    std::uint64_t pa_page = 0;
    constexpr auto read = cvm2::jit::va_table::read;
    table.insert(0x2000, 0x9000, 3, 1, read, &page, false, 3, 21);
    check(table.size() == 1 && table.leaf_shift_count() == table.size() &&
              table.identity_count() == table.size() &&
              table.leaf_shift_at(0) == 21,
          "leaf sidecar shares the generated table index");
    table.insert(0x7000, 0xA000, 3, 1, read, &page, false, 3, 12);
    check(table.leaf_shift_at(0) == 12,
          "direct-map overwrite replaces the sidecar leaf size");
    check(table.invalidate_scoped(0x7000, std::uint16_t{3}, false),
          "known leaf can be invalidated precisely");
    check(table.leaf_shift_at(0) == 0,
          "invalidating an entry clears its sidecar metadata");
    table.insert(0xA000, 0xB000, 3, 1, read, &page, false, 3, 30);
    cvm2::jit::va_table moved{std::move(table)};
    check(moved.size() == 1 && moved.leaf_shift_count() == moved.size() &&
              moved.leaf_shift_at(0) == 30,
          "moving a VA table moves its sidecar with the entries");
    moved.clear();
    check(moved.leaf_shift_at(0) == 0 &&
              !moved.lookup(0xA000, 3, 1, read, pa_page),
          "clear resets both entry and sidecar");
    moved.insert(0xC000, 0xD000, 3, 1, read, &page, false, 3);
    check(!moved.invalidate_scoped(0xC000, std::uint16_t{3}, false),
          "unknown leaf metadata requests fail-closed fallback");
    check(moved.invalidate_scoped(std::nullopt, std::uint16_t{3}, false),
          "all-VA ASID scope does not require leaf-size metadata");
    check(!moved.lookup(0xC000, 3, 1, read, pa_page),
          "all-VA ASID scope invalidates the unknown-leaf entry");
    moved.insert(0xE000, 0xF000, 3, 1, read, &page, false, 0, 0, true);
    check(moved.invalidate_scoped(0xE000, std::uint16_t{3}, false) &&
              moved.lookup(0xE000, 3, 1, read, pa_page),
          "known bare identity mapping is unaffected by scoped SFENCE");
}

CVMT_CASE(jit_context_tokens_retain_256_and_evict_without_reuse) {
    cvm2::memory<isa::rv64i, isa::sv39> mem{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    std::vector<std::uint64_t> issued;
    issued.reserve(700);
    for (std::uint64_t root = 1; root <= 700; ++root) {
        ctx.satp = satp_root(root);
        mem.set_ctx(ctx);
        const auto token = mem.jit_context_id();
        check(token != 0, "every resident context gets a nonzero token");
        for (const auto old : issued)
            check(token != old, "eviction never reuses a prior token");
        const std::size_t resident_start = issued.size() > 255 ? issued.size() - 255 : 0;
        for (std::size_t i = resident_start; i < issued.size(); ++i)
            check(((token ^ issued[i]) & 0x3fffu) != 0,
                  "resident tokens have distinct low 14 index bits");
        issued.push_back(token);
    }
    ctx.satp = satp_root(1);
    mem.set_ctx(ctx);
    const auto reissued = mem.jit_context_id();
    check(reissued != issued.front(), "an evicted address space receives a fresh token");
    for (const auto old : issued)
        check(reissued != old, "fresh post-eviction token is never reused");

    check(sizeof(cvm2::memory<isa::rv32i>) == 72,
          "plain bare/no-PMP memory keeps its existing object size");
    check_eq(sizeof(cvm2::memory<isa::rv32i, isa::sv32>), std::size_t{6352},
             "Sv32 memory object size includes the T4 walk-observer bridge");
    check_eq(sizeof(cvm2::memory<isa::rv64i, isa::sv39>), std::size_t{7160},
             "Sv39 memory object size includes the T4 walk-observer bridge");
    check(sizeof(cvm2::memory<isa::rv64i, isa::mode_s>) == 6688,
          "protected bare memory keeps its previous object size");
    check_eq(sizeof(cvm2::memory<isa::rv64i, isa::mode_s, isa::mode_u, isa::sv39>),
              std::size_t{7584}, "Sv39 S/U memory object size includes the T4 walk-observer bridge");
    check(sizeof(cvm2::detail::memory::jit_context_registry) == 6192,
          "256-entry exact-key context registry has the documented 6192-byte footprint");
}

CVMT_CASE(jit_context_token_survives_memory_move) {
    using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;
    mem_t source{0x20000};
    cvm2::detail::memory::mmu_ctx ctx{};
    ctx.satp = satp_root(9);
    ctx.set_level(cvm2::mode_s, cvm2::mode_s);
    source.set_ctx(ctx);
    const auto token = source.jit_context_id();
    const auto epoch = source.jit_version();
    mem_t moved{std::move(source)};
    check_eq(moved.jit_context_id(), token,
             "moving memory preserves its active exact context ID");
    check_eq(moved.jit_version(), epoch, "moving memory preserves mapping epoch");
    ctx.satp = satp_root(10);
    moved.set_ctx(ctx);
    check(moved.jit_context_id() != token,
          "moved memory still selects a distinct ID for another root");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
