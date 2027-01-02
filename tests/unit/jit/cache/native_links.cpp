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
                e.sites.push_back(site);
            }
            return true;
        }
    };
    using cache_t = cvm2::jit::code_cache<native_test_backend>;

    decoded addi() { return cvm2::jit::frontend::riscv::decode(0x00108093u); }
    decoded jal() { return cvm2::jit::frontend::riscv::decode(0x0000006fu); }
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

    auto* growing = cache.create(0x30000, 0, addi(), offsetof(jit_run_context, va_page_base),
                                 offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired));
    const auto old_version = growing->link_version;
    check(cache.append(*growing, 4, addi(), offsetof(jit_run_context, va_page_base),
                       offsetof(jit_run_context, guest_pc), offsetof(jit_run_context, retired)) &&
          growing->link_version > old_version && read64(growing->code.rw) == growing->link_version,
          "append advances and publishes the monotonic version");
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
