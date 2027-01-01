#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/cache/code_cache.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using decoded = cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::native_link_ctx_offsets;
    using cvm2::jit::native_link_site;

    struct native_test_emitter : cvm2::jit::x86_64::emitter {
        void set_native_link_ctx(const native_link_ctx_offsets&) {}
        void set_native_link_src(std::uint64_t pa, std::uint64_t id) { src_pa = pa; src_id = id; }
        std::vector<native_link_site> take_native_links() { return std::exchange(sites, {}); }
        std::uint64_t src_pa = 0, src_id = 0;
        std::vector<native_link_site> sites;
    };

    struct native_test_backend {
        static constexpr bool supports_native_branches = true;
        using emitter_type = native_test_emitter;
        static bool emit_instruction(emitter_type& e, const decoded& d) {
            if (d.op != cvm2::jit::frontend::riscv::guest_op::branch &&
                d.op != cvm2::jit::frontend::riscv::guest_op::jal &&
                d.op != cvm2::jit::frontend::riscv::guest_op::jalr)
                return cvm2::jit::x86_64::backend::emit_instruction(e, d);
            const unsigned count = d.op == cvm2::jit::frontend::riscv::guest_op::branch ? 2 : 1;
            for (unsigned i = 0; i < count; ++i) {
                native_link_site site{};
                site.seq_off = e.size();
                std::uint64_t zero = 0;
                site.patch_target_va_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                site.patch_target_base_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                site.patch_version_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                site.patch_target_host_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                site.patch_context_id_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                site.patch_mapping_epoch_off = e.size();
                e.append_bytes(&zero, sizeof(zero));
                if (d.op == cvm2::jit::frontend::riscv::guest_op::jalr) {
                    site.cache_table_off = e.size();
                    site.cache_entries = 3;
                    for (unsigned entry = 0; entry < site.cache_entries * 6; ++entry)
                        e.append_bytes(&zero, sizeof(zero));
                }
                e.sites.push_back(site);
            }
            return true;
        }
    };
    using cache_t = cvm2::jit::code_cache<native_test_backend>;

    decoded addi() { return cvm2::jit::frontend::riscv::decode(0x00108093u); }
    decoded jal() { return cvm2::jit::frontend::riscv::decode(0x0000006fu); }
    decoded jalr() { return cvm2::jit::frontend::riscv::decode(0x00008067u); }
    decoded branch() { return cvm2::jit::frontend::riscv::decode(0x00000063u); }
    std::uint64_t read64(const std::byte* p) {
        std::uint64_t out = 0;
        std::memcpy(&out, p, sizeof(out));
        return out;
    }
}

CVMT_CASE(jit_cache_native_link_patch_and_versions) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x10000;
    constexpr std::uint64_t target_pa = 0x20000;
    constexpr std::uint64_t target_va = 0x400024;
    constexpr std::uint64_t context_id = 0x1020304050607080ULL;
    constexpr std::uint64_t mapping_epoch = 0x123456789abcdef0ULL;
    auto* src = cache.create(source_pa, 0, jal(), offsetof(jit_run_context, va_page_base),
                             offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    auto* target = cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(src && target, "create native source and target blocks");
    check(src->dispatch_off == block_header_bytes && src->link_version != 0 &&
          read64(src->code.rw) == src->link_version, "native image has live version header and dispatch offset");
    check(src->native_links.size() == 1, "control instruction records a native link slot");
    check(src->native_link_scopes.size() == src->native_links.size(),
          "create initializes aligned host-only link scope sidecars");
    const auto site = src->native_links[0];
    check(read64(src->code.rw + site.patch_target_base_off) == 0,
          "new native link starts unlinked");
    const auto source_version = src->link_version;
    const auto source_used = src->code_used;
    const auto source_body_offsets = src->body_offsets;
     check(cache.relink_native_link(source_pa, src->block_id, 0, target_va, target_pa,
                                    context_id, mapping_epoch),
          "relink resolves target instruction body");
    check(read64(src->code.rw + site.patch_target_va_off) == target_va &&
          read64(src->code.rw + site.patch_target_base_off) == reinterpret_cast<std::uint64_t>(target->code.rx) &&
           read64(src->code.rw + site.patch_version_off) == target->link_version &&
           read64(src->code.rw + site.patch_target_host_off) ==
               reinterpret_cast<std::uint64_t>(target->code.rx) + target->entry(0x24) &&
            read64(src->code.rw + site.patch_context_id_off) == context_id &&
            read64(src->code.rw + site.patch_mapping_epoch_off) == mapping_epoch,
           "relink patches target address, stable identity and independent mapping epoch");
    check(src->link_version == source_version && src->code_used == source_used &&
          src->body_offsets == source_body_offsets, "relink leaves source layout and version unchanged");
    check(!cache.append(*src, 4, addi(), offsetof(jit_run_context, va_page_base),
                        offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)),
          "control terminator closes its block");
    auto* branch_src = cache.create(0x11000, 0, branch(), offsetof(jit_run_context, va_page_base),
                                    offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(branch_src && branch_src->native_links.size() == 2,
          "conditional branch records taken and not-taken link slots");
    check(branch_src && branch_src->native_link_scopes.size() == branch_src->native_links.size(),
          "branch sidecars align with both emitted link slots");

    auto* growing = cache.create(0x30000, 0, addi(), offsetof(jit_run_context, va_page_base),
                                 offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    const auto old_version = growing->link_version;
    check(cache.append(*growing, 4, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)) &&
          growing->link_version > old_version && read64(growing->code.rw) == growing->link_version,
           "append advances and publishes the monotonic version");
    check(growing->native_link_scopes.size() == growing->native_links.size(),
          "append/grow preserves sidecar alignment");
    bool saw_relocation = false;
    while (growing->code.capacity < 4096) {
        const auto prior_capacity = growing->code.capacity;
        auto* prior_rw = growing->code.rw;
        const auto next_off = growing->next_guest_offset;
        if (!cache.append(*growing, next_off, addi(), offsetof(jit_run_context, va_page_base),
                          offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)))
            break;
        if (growing->code.capacity != prior_capacity) {
            saw_relocation = true;
            check(read64(prior_rw) == 0,
                  "relocation clears old slot version before allocator reuse");
        }
    }
    check(saw_relocation, "native block growth exercises slot relocation");
    const auto retired_id = src->block_id;
    auto* old_rw = src->code.rw;
    cache.invalidate_write(source_pa, 4);
    check(read64(old_rw) == 0 &&
           !cache.relink_native_link(source_pa, retired_id, 0, target_va, target_pa,
                                     context_id, mapping_epoch),
          "invalidation clears old live version and rejects stale relink");
}

CVMT_CASE(jit_cache_native_link_scoped_invalidation_tracks_jalr_history) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x71000;
    auto* source = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc),
                                offsetof(jit_run_context, retired));
    check(source && source->native_links.size() == 1 &&
          source->native_links[0].cache_entries == 3,
          "JALR fixture has a primary and three secondary link records");
    if (!source) return;
    const auto site = source->native_links[0];
    constexpr std::uint64_t context = 0x99;
    constexpr std::uint64_t epoch = 7;
    const std::uint64_t vas[] = {0x400024, 0x401024, 0x800024, 0x900024};
    const std::uint64_t pas[] = {0x72000, 0x73000, 0x74000, 0x75000};
    for (std::size_t i = 0; i < 4; ++i)
        check(cache.create(pas[i], 0x24, addi(), offsetof(jit_run_context, va_page_base),
                           offsetof(jit_run_context, guest_pc),
                           offsetof(jit_run_context, retired)) != nullptr,
              "create JALR history target block");
    native_link_target_scope a{vas[0], 1, 12, false, true, true};
    native_link_target_scope b{vas[1], 1, 12, false, true, true};
    native_link_target_scope global{vas[2], 1, 12, true, true, true};
    native_link_target_scope identity{vas[3], 0, 0, false, false, true};
    const native_link_target_scope scopes[] = {a, b, global, identity};
    for (std::size_t i = 0; i < 4; ++i)
        check(cache.relink_native_link(source_pa, source->block_id, 0, vas[i], pas[i],
                                       context, epoch, scopes[i]),
              "relink JALR site and shift target sidecars");

    auto table_base = [&](std::size_t record) {
        return read64(source->code.rw + site.cache_table_off +
                      record * native_link_cache_entry_bytes + 8);
    };
    check(source->native_link_scopes[0][0].va == vas[3] &&
          source->native_link_scopes[0][1].va == vas[2] &&
          source->native_link_scopes[0][2].va == vas[1] &&
          source->native_link_scopes[0][3].va == vas[0],
          "JALR sidecars shift in lockstep with the three table records");

    check(source->native_link_scopes[0][3].va == vas[0] &&
          source->native_link_scopes[0][3].asid == 1 &&
          source->native_link_scopes[0][3].leaf_shift == 12 &&
          source->native_link_scopes[0][3].known && table_base(2) != 0,
          "oldest JALR table record has expected live sidecar metadata");

    cache.invalidate_native_links_scoped(vas[0], std::uint16_t{1}, false, epoch);
    check(table_base(2) == 0, "matching 4K leaf clears its JALR table record");
    check(read64(source->code.rw + site.patch_target_base_off) != 0 &&
          table_base(0) != 0 && table_base(1) != 0,
          "4K leaf match preserves unrelated primary and table records");
    cache.invalidate_native_links_scoped(std::nullopt, std::uint16_t{1}, false, epoch);
    check(table_base(0) != 0 && table_base(1) == 0 &&
          read64(source->code.rw + site.patch_target_base_off) != 0,
          "ASID scope clears remaining translated ASID links but preserves identity");
    cache.invalidate_native_links_scoped(vas[2], std::nullopt, true, epoch);
    check(table_base(0) == 0 && read64(source->code.rw + site.patch_target_base_off) != 0,
          "include-global scope clears matching global leaf and preserves identity");

    native_link_target_scope unknown{};
    check(cache.relink_native_link(source_pa, source->block_id, 0, vas[0], pas[0],
                                   context, epoch, unknown),
          "relink target with unavailable scope metadata");
    cache.invalidate_native_links_scoped(0x12345000, std::uint16_t{55}, false, epoch);
    check(read64(source->code.rw + site.patch_target_base_off) == 0,
          "unknown live target metadata fails closed per link record");
    check(cache.relink_native_link(source_pa, source->block_id, 0, vas[0], pas[0],
                                   context, epoch, {vas[0], 1, 0, false, true, true}),
          "relink a translated record with malformed short-leaf metadata");
    cache.invalidate_native_links_scoped(0x12345000, std::uint16_t{55}, false, epoch);
    check(read64(source->code.rw + site.patch_target_base_off) == 0,
          "translated short-leaf metadata is placed in the fail-closed index");
    const auto old_version = source->link_version;
    cache.invalidate_native_links();
    check(source->link_version != old_version && read64(source->code.rw) == source->link_version,
          "global invalidation retains the all-link block-version fallback");
}

CVMT_CASE(jit_cache_native_link_superpage_scope_precision) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x76000;
    auto* source = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc),
                                offsetof(jit_run_context, retired));
    check(source && source->native_links.size() == 1, "create JALR source for superpage scopes");
    if (!source) return;
    const auto site = source->native_links[0];
    constexpr std::uint64_t context = 0x123;
    constexpr std::uint64_t epoch = 10;
    constexpr std::uint64_t va_1g = 0x400024;
    constexpr std::uint64_t va_4k = 0x402024;
    constexpr std::uint64_t va_2m = 0x800024;
    constexpr std::uint64_t pa_1g = 0x77000;
    constexpr std::uint64_t pa_4k = 0x78000;
    constexpr std::uint64_t pa_2m = 0x79000;
    check(cache.create(pa_1g, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)) &&
          cache.create(pa_4k, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)) &&
          cache.create(pa_2m, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)),
          "create 1G, 4K, and 2M target blocks");
    check(cache.relink_native_link(source_pa, source->block_id, 0, va_1g, pa_1g, context,
                                   epoch, {va_1g, 3, 30, false, true, true}) &&
          cache.relink_native_link(source_pa, source->block_id, 0, va_4k, pa_4k, context,
                                   epoch, {va_4k, 3, 12, false, true, true}),
          "relink superpage and unrelated 4K target");
    const auto table_base = [&](std::size_t record) {
        return read64(source->code.rw + site.cache_table_off +
                      record * native_link_cache_entry_bytes + 8);
    };
    cache.invalidate_native_links_scoped(0x401024, std::uint16_t{3}, false, epoch);
    check(table_base(0) == 0 && read64(source->code.rw + site.patch_target_base_off) != 0,
          "one VA invalidates matching 1G leaf while preserving unrelated 4K leaf in range");
    check(cache.relink_native_link(source_pa, source->block_id, 0, va_2m, pa_2m, context,
                                   epoch, {va_2m, 3, 21, false, true, true}),
          "relink a 2M target after the 1G precision case");
    cache.invalidate_native_links_scoped(0x801024, std::uint16_t{3}, false, epoch);
    check(read64(source->code.rw + site.patch_target_base_off) == 0 && table_base(0) != 0,
          "one VA within a 2M leaf invalidates that primary and preserves unrelated history");
}

CVMT_CASE(jit_cache_native_link_sidecars_follow_append_and_create_run) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    auto* appended = cache.create(0x7a000, 0, addi(), offsetof(jit_run_context, va_page_base),
                                  offsetof(jit_run_context, guest_pc),
                                  offsetof(jit_run_context, retired));
    check(appended && cache.append(*appended, 4, jalr(),
                                   offsetof(jit_run_context, va_page_base),
                                   offsetof(jit_run_context, guest_pc),
                                   offsetof(jit_run_context, retired)),
          "append emits a JALR site after an existing body");
    check(appended && appended->native_links.size() == 1 &&
          appended->native_link_scopes.size() == 1 &&
          appended->native_links[0].cache_entries == 3,
          "append adds an aligned empty JALR history sidecar");

    const translated_instruction run[]{{0, addi()}, {4, jalr()}};
    auto* eager = cache.create_run(0x7b000, run, 2,
                                   offsetof(jit_run_context, va_page_base),
                                   offsetof(jit_run_context, guest_pc),
                                   offsetof(jit_run_context, retired));
    check(eager && eager->native_links.size() == 1 &&
          eager->native_link_scopes.size() == eager->native_links.size(),
          "create_run initializes sidecars for emitted JALR sites");
}

CVMT_CASE(jit_cache_native_link_index_removal_and_reuse) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x7c000;
    constexpr std::uint64_t target_pa = 0x7d000;
    constexpr std::uint64_t context = 0x55;
    constexpr std::uint64_t epoch = 9;
    auto* first = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                               offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(first && cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)),
          "create source and target for index removal");
    if (!first) return;
    const auto first_id = first->block_id;
    check(cache.relink_native_link(source_pa, first_id, 0, 0x410024, target_pa, context, epoch,
                                   {0x410024, 7, 21, false, true, true}),
          "index live 2M record before block removal");
    check(cache.invalidate_write(source_pa, 4), "remove indexed source block");
    auto* reused = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(reused && reused->block_id != first_id, "reuse the invalidated source page with a fresh block identity");
    check(reused && cache.relink_native_link(source_pa, reused->block_id, 0, 0x810024, target_pa,
                                              context, epoch,
                                              {0x810024, 7, 22, false, true, true}),
          "index a new 4M leaf record after source reuse");
    if (!reused) return;
    const auto base_off = reused->native_links[0].patch_target_base_off;
    cache.invalidate_native_links_scoped(0x411024, std::uint16_t{7}, false, epoch);
    check(read64(reused->code.rw + base_off) != 0,
          "removed 2M record leaves no stale reference into the reused block");
    cache.invalidate_native_links_scoped(0x811024, std::uint16_t{7}, false, epoch);
    check(read64(reused->code.rw + base_off) == 0,
          "4M leaf key resolves after block reuse");
}

CVMT_CASE(jit_cache_native_link_index_cleans_stale_zero_base) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x81000;
    constexpr std::uint64_t target_pa = 0x82000;
    constexpr std::uint64_t context = 0x66;
    constexpr std::uint64_t epoch = 11;
    auto* source = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(source && cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                                 offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)),
          "create stale-index cleanup fixture");
    if (!source) return;
    const auto& site = source->native_links[0];
    check(cache.relink_native_link(source_pa, source->block_id, 0, 0x410024, target_pa,
                                   context, epoch, {0x410024, 2, 12, false, true, true}),
          "register target before deliberate stale-zero setup");
    write_u64_le(source->code.rw + site.patch_target_base_off, 0);
    cache.invalidate_native_links_scoped(0x411024, std::uint16_t{2}, false, epoch);
    check(cache.relink_native_link(source_pa, source->block_id, 0, 0x810024, target_pa,
                                   context, epoch, {0x810024, 2, 12, false, true, true}),
          "re-register a fresh record after stale zero cleanup");
    cache.invalidate_native_links_scoped(0x411024, std::uint16_t{2}, false, epoch);
    check(read64(source->code.rw + site.patch_target_base_off) != 0,
          "stale index membership for a zero base does not invalidate the new target");
    cache.invalidate_native_links_scoped(0x810024, std::uint16_t{2}, false, epoch);
    check(read64(source->code.rw + site.patch_target_base_off) == 0,
          "fresh target remains discoverable after stale index cleanup");
}

CVMT_CASE(jit_cache_native_link_index_unknown_overflow_fails_closed) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t target_pa = 0x900000;
    constexpr std::uint64_t context = 0x77;
    constexpr std::uint64_t epoch = 12;
    check(cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)),
          "create shared target for unknown overflow records");
    cache_t::block* first = nullptr;
    for (std::size_t i = 0; i < 1025; ++i) {
        const auto source_pa = 0xA00000 + static_cast<std::uint64_t>(i) * 0x1000;
        auto* source = cache.create(source_pa, 0, jalr(), offsetof(jit_run_context, va_page_base),
                                    offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
        check(source != nullptr, "create source for bounded unknown index");
        if (!source) return;
        if (!first) first = source;
        for (std::size_t history = 0; history < 4; ++history)
            check(cache.relink_native_link(source_pa, source->block_id, 0,
                                           0x400024 + history * 0x1000, target_pa,
                                           context, epoch),
                  "fill unknown primary and JALR history records");
    }
    if (!first) return;
    const auto previous_version = first->link_version;
    cache.invalidate_native_links_scoped(0xDEAD000, std::uint16_t{99}, false, epoch);
    check(first->link_version != previous_version,
          "unknown index beyond the bound takes the conservative global fallback");
}

CVMT_CASE(jit_cache_incoming_link_rejects_reused_target_slot) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    constexpr std::uint64_t source_pa = 0x41000;
    constexpr std::uint64_t target_pa = 0x42000;
    constexpr std::uint64_t target_va = 0x500024;
    constexpr std::uint64_t context_id = 0x77;
    constexpr std::uint64_t mapping_epoch = 0x55aa;
    auto* source = cache.create(source_pa, 0, jal(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    auto* target = cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                                offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(source && target && cache.relink_native_link(source_pa, source->block_id, 0,
                                                       target_va, target_pa, context_id,
                                                       mapping_epoch),
          "source link is patched to the live target");
    const auto site = source->native_links[0];
    const auto old_target_version = target->link_version;
    auto* const old_target_rw = target->code.rw;
    const auto old_target_rx = target->code.rx;

    check(cache.invalidate_write(target_pa + 0x24, 4), "target write invalidates linked block");
    check(read64(old_target_rw) == 0, "invalidation clears target header before code reuse");
    auto* replacement = cache.create(target_pa, 0x24, addi(), offsetof(jit_run_context, va_page_base),
                                     offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    check(replacement && replacement->code.rx == old_target_rx,
          "released target code slot is reused by the replacement");
    check(replacement->link_version != old_target_version &&
          read64(old_target_rw) == replacement->link_version,
          "reused address publishes a fresh target version");
    check(read64(source->code.rw + site.patch_target_base_off) ==
              reinterpret_cast<std::uint64_t>(old_target_rx) &&
          read64(source->code.rw + site.patch_version_off) == old_target_version &&
          read64(old_target_rw + block_version_header_off) != old_target_version,
          "incoming native link's old expected version fails before its host jump");
    check(cache.relink_native_link(source_pa, source->block_id, 0, target_va, target_pa,
                                   context_id, mapping_epoch) &&
          read64(source->code.rw + site.patch_version_off) == replacement->link_version &&
           read64(source->code.rw + site.patch_context_id_off) == context_id &&
           read64(source->code.rw + site.patch_mapping_epoch_off) == mapping_epoch,
          "explicit relink refreshes the source to the replacement version");
}

CVMT_CASE(jit_cache_run_matches_single_create_image) {
    using namespace cvm2::jit;
    jit_code_allocator allocator_a;
    jit_code_allocator allocator_b;
    cache_t cache_a{allocator_a};
    cache_t cache_b{allocator_b};
    constexpr std::uint64_t pa = 0x50000;
    const auto instruction = addi();
    const translated_instruction run[]{{0x20, instruction}};
    auto* single = cache_a.create(pa, 0x20, instruction, offsetof(jit_run_context, va_page_base),
                                  offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    auto* eager = cache_b.create_run(pa, run, 1, offsetof(jit_run_context, va_page_base),
                                     offsetof(jit_run_context, guest_pc),
                                     offsetof(jit_run_context, retired));
    check(single && eager, "create both equivalent native block images");
    check(single->code_used == eager->code_used &&
          std::memcmp(single->code.rw, eager->code.rw, single->code_used) == 0,
          "one-instruction eager image matches create byte-for-byte");
    check(single->body_offsets == eager->body_offsets && single->body_end == eager->body_end &&
          single->trap_offset == eager->trap_offset &&
          single->next_guest_offset == eager->next_guest_offset &&
          single->tail_guest_offset == eager->tail_guest_offset &&
          single->tail_length == eager->tail_length &&
          single->instructions.size() == eager->instructions.size() &&
          single->dispatch_off == eager->dispatch_off &&
          single->link_version != 0 && eager->link_version != 0 &&
          single->native_links.size() == eager->native_links.size(),
          "single and eager block metadata match");
}

CVMT_CASE(jit_cache_run_keeps_prefix_before_backend_rejection) {
    using namespace cvm2::jit;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    auto unsupported = addi();
    unsupported.op = frontend::riscv::guest_op::system;
    unsupported.jit_able = true;
    const translated_instruction run[]{{0, addi()}, {4, unsupported}};
    auto* prefix = cache.create_run(0x60000, run, 2, offsetof(jit_run_context, va_page_base),
                                    offsetof(jit_run_context, guest_pc),
                                    offsetof(jit_run_context, retired));
    check(prefix && prefix->instructions.size() == 1 && prefix->last_guest_offset() == 0 &&
          prefix->next_guest_offset == 4 && cache.find(0x60000, 0) == prefix &&
          cache.find(0x60000, 4) == nullptr,
          "backend rejection keeps the translated prefix and leaves rejected pc uncached");
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
