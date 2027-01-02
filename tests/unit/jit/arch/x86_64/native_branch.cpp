#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/cache/allocator.hpp"
#include "cvm2/jit/control/context.hpp"
#include "cvm2/jit/control/link_layout.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;
    using cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::frontend::riscv::guest_op;
    using cvm2::jit::x86_64::backend;
    using cvm2::jit::x86_64::emitter;

    cvm2::jit::native_link_ctx_offsets offsets() {
        return {offsetof(jit_run_context, va_page_base), offsetof(jit_run_context, guest_pc),
                offsetof(jit_run_context, retired), offsetof(jit_run_context, exit_reason),
                offsetof(jit_run_context, indirect_target_va), offsetof(jit_run_context, link_src_pa),
                offsetof(jit_run_context, link_block_id), offsetof(jit_run_context, link_slot_id),
                offsetof(jit_run_context, stop_pc), offsetof(jit_run_context, jalr_align_mask),
                offsetof(jit_run_context, tlb_version), offsetof(jit_run_context, context_id)};
    }

    bool run(decoded_instruction in, std::uint64_t lhs, std::uint64_t rhs,
             std::uint64_t pc, jit_run_context& ctx, std::uint64_t* x,
             std::uint64_t source_slot = 1) {
        jit_code_allocator allocator;
        auto slot = allocator.allocate(2048);
        if (!slot.valid()) return false;
        ctx.x = x;
        ctx.va_page_base = pc & ~std::uint64_t{0xfff};
        x[1] = lhs;
        x[2] = rhs;
        emitter e;
        e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
        e.set_va_context(offsetof(jit_run_context, va_page_base));
        e.set_guest_offset(pc & 0xfff);
        e.set_native_link_ctx(offsets());
        e.set_native_link_src(0x1234000, 77);
        in.rs1 = 1;
        in.rs2 = in.length == 2 ? 0 : 2;
        if (!backend::emit_instruction(e, in)) return false;
        if (e.take_native_links().size() != source_slot) return false;
        const auto& bytes = e.bytes();
        std::memcpy(slot.rw, bytes.data(), bytes.size());
        allocator.flush(slot, bytes.size());
        using entry = void(*)(jit_run_context*);
        reinterpret_cast<entry>(slot.rx)(&ctx);
        allocator.release(slot);
        return true;
    }
}

CVMT_CASE(jit_x64_native_branch_records_target_and_retires) {
    std::uint64_t x[32]{};
    jit_run_context ctx{};
    decoded_instruction in{};
    in.op = guest_op::branch;
    in.funct3 = 0;
    in.length = 4;
    in.imm = 12;
    check(run(in, 9, 9, 0x4000, ctx, x, 2), "beq native body emits both link slots");
    check(ctx.exit_reason == cvm2::jit::exit_link_miss, "unlinked branch exits as link miss");
    check(ctx.indirect_target_va == 0x400c, "taken branch stores target VA");
    check(ctx.retired == 1, "branch retires before link lookup");
    check(ctx.link_slot_id == 0 && ctx.link_src_pa == 0x1234000 && ctx.link_block_id == 77,
          "taken slot records source identity");
}

CVMT_CASE(jit_x64_native_branch_fallthrough_and_compressed_length) {
    std::uint64_t x[32]{};
    jit_run_context ctx{};
    decoded_instruction in{};
    in.op = guest_op::branch;
    in.funct3 = 1;
    in.length = 2;
    in.imm = 18;
    check(run(in, 0, 0, 0x5000, ctx, x, 2), "compressed bnez emits native link slots");
    check(ctx.indirect_target_va == 0x5002, "not-taken compressed branch advances two bytes");
    check(ctx.link_slot_id == 1 && ctx.retired == 1, "fallthrough uses slot one and retires");
}

CVMT_CASE(jit_x64_native_branch_all_conditions) {
    struct branch_case { std::uint8_t funct3; std::uint64_t lhs, rhs; bool taken; };
    const branch_case cases[] = {
        {0, 7, 7, true},                    // BEQ
        {1, 7, 9, true},                    // BNE
        {4, UINT64_MAX, 0, true},           // BLT signed -1 < 0
        {5, 0, 0, true},                    // BGE equality
        {6, UINT64_MAX, 0, false},          // BLTU high bit is unsigned above
        {7, UINT64_MAX, 0, true}            // BGEU high bit is unsigned above
    };
    for (const auto& c : cases) {
        std::uint64_t x[32]{};
        jit_run_context ctx{};
        decoded_instruction in{};
        in.op = guest_op::branch;
        in.funct3 = c.funct3;
        in.length = 4;
        in.imm = 20;
        check(run(in, c.lhs, c.rhs, 0xa000, ctx, x, 2), "branch condition emits two links");
        const auto expected = c.taken ? 0xa014u : 0xa004u;
        check(ctx.indirect_target_va == expected, "RISC-V branch condition selects expected VA");
        check(ctx.link_slot_id == (c.taken ? 0u : 1u), "branch condition selects expected link slot");
    }
}

CVMT_CASE(jit_x64_native_jal_and_jalr_link_register) {
    std::uint64_t x[32]{};
    jit_run_context ctx{};
    decoded_instruction jal{};
    jal.op = guest_op::jal;
    jal.rd = 5;
    jal.imm = 16;
    jal.length = 4;
    check(run(jal, 0, 0, 0x6000, ctx, x), "jal emits one link slot");
    check(x[5] == 0x6004 && ctx.indirect_target_va == 0x6010 && ctx.retired == 1,
          "jal writes return VA and target");

    std::memset(x, 0, sizeof(x));
    ctx = {};
    decoded_instruction wide_jal{};
    wide_jal.op = guest_op::jal;
    wide_jal.rd = 1;
    wide_jal.funct3 = 7; // inst[14:12] are immediate bits for JAL, not funct3.
    wide_jal.imm = 0x1000;
    wide_jal.length = 4;
    check(run(wide_jal, 0, 0, 0x6200, ctx, x),
          "jal with nonzero immediate bits [14:12] still emits");
    check(x[1] == 0x6204 && ctx.indirect_target_va == 0x7200 && ctx.retired == 1,
          "wide jal writes return VA and target");

    std::memset(x, 0, sizeof(x));
    ctx = {};
    decoded_instruction jalr{};
    jalr.op = guest_op::jalr;
    jalr.rd = 1;
    jalr.rs1 = 1;
    jalr.imm = 3;
    jalr.length = 4;
    check(run(jalr, 0x7000, 0, 0x6100, ctx, x), "jalr rd=rs1 emits one link slot");
    check(x[1] == 0x6104 && ctx.indirect_target_va == 0x7002,
          "jalr reads source before link write and clears bit zero");
}

CVMT_CASE(jit_x64_native_branch_misalignment_does_not_retire) {
    std::uint64_t x[32]{};
    jit_run_context ctx{};
    ctx.jalr_align_mask = 3;
    decoded_instruction in{};
    in.op = guest_op::jal;
    in.rd = 0;
    in.imm = 2;
    in.length = 4;
    check(run(in, 0, 0, 0x8000, ctx, x), "jal emits native link slot");
    check(ctx.exit_reason == cvm2::jit::exit_access_boundary && ctx.guest_pc == 0x8000,
          "misaligned jal bails at current instruction");
    check(ctx.retired == 0, "misaligned jal does not retire");
}

CVMT_CASE(jit_x64_native_link_patches_fixed_imm64_slots_and_jumps) {
    jit_code_allocator allocator;
    auto source = allocator.allocate(2048);
    auto target = allocator.allocate(128);
    check(source.valid() && target.valid(), "native source and target slots allocate");
    if (!source.valid() || !target.valid()) return;

    std::uint64_t x[32]{};
    jit_run_context ctx{};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = 0xaabbccddeeff0011ull;
    emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.set_va_context(offsetof(jit_run_context, va_page_base));
    e.set_guest_offset(0);
    e.set_native_link_ctx(offsets());
    e.set_native_link_src(0x4567000, 88);
    decoded_instruction in{};
    in.op = guest_op::jal;
    in.rd = 1;
    in.imm = 0x1010;
    in.length = 4;
    check(backend::emit_instruction(e, in), "linked jal body emits");
    const auto links = e.take_native_links();
    check(links.size() == 1, "jal records one patchable native link site");
    if (links.size() != 1) return;

    constexpr std::uint64_t target_version = 0x1122334455667788ull;
    cvm2::jit::write_u64_le(target.rw, target_version);
    emitter target_body;
    target_body.load_mem64(0, 13, offsetof(jit_run_context, va_page_base));
    target_body.add_imm(0, 0x14);
    target_body.store_mem(13, offsetof(jit_run_context, guest_pc), 0, 8);
    target_body.store_mem(13, offsetof(jit_run_context, retired), 15, 8);
    target_body.exit_epilogue();
    const auto before_target_copy = e.size();
    std::memcpy(target.rw + cvm2::jit::block_header_bytes,
                target_body.bytes().data(), target_body.size());
    allocator.flush(target, cvm2::jit::block_header_bytes + target_body.size());

    const auto& site = links.front();
    std::memcpy(source.rw, e.bytes().data(), e.size());
    cvm2::jit::write_u64_le(source.rw + site.patch_target_va_off, 0xa010);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_base_off,
                            reinterpret_cast<std::uintptr_t>(target.rx));
    cvm2::jit::write_u64_le(source.rw + site.patch_version_off, target_version);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_host_off,
                            reinterpret_cast<std::uintptr_t>(target.rx + cvm2::jit::block_header_bytes));
    cvm2::jit::write_u64_le(source.rw + site.patch_context_id_off, ctx.context_id);
    cvm2::jit::write_u64_le(source.rw + site.patch_mapping_epoch_off, ctx.tlb_version);
    check(e.size() == before_target_copy, "patching imm64 values leaves source layout fixed");
    allocator.flush(source, e.size());
    using entry = void(*)(jit_run_context*);
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.retired == 1 && ctx.guest_pc == 0xa014 && ctx.va_page_base == 0xa000 &&
              ctx.exit_reason == cvm2::jit::exit_block_end,
          "version-checked native link jumps directly to target body");
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = 0xaabbccddeeff0012ull;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.exit_reason == cvm2::jit::exit_link_miss && ctx.guest_pc == 0xa010,
          "mapping-token mismatch exits before executing the stale direct target");
    allocator.release(target);
    allocator.release(source);
}

CVMT_CASE(jit_x64_jalr_secondary_cache_probe_jumps_to_target) {
    jit_code_allocator allocator;
    auto source = allocator.allocate(2048);
    auto target = allocator.allocate(128);
    check(source.valid() && target.valid(), "jalr cache source and target slots allocate");
    if (!source.valid() || !target.valid()) return;

    std::uint64_t x[32]{};
    jit_run_context ctx{};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = 0x1122334455667788ull;
    x[5] = 0xa000;
    constexpr std::uint64_t target_version = 0x8877665544332211ull;
    cvm2::jit::write_u64_le(target.rw, target_version);
    emitter target_body;
    target_body.load_mem64(0, 13, offsetof(jit_run_context, va_page_base));
    target_body.add_imm(0, 0x20);
    target_body.store_mem(13, offsetof(jit_run_context, guest_pc), 0, 8);
    target_body.store_mem(13, offsetof(jit_run_context, retired), 15, 8);
    target_body.exit_epilogue();
    std::memcpy(target.rw + cvm2::jit::block_header_bytes,
                target_body.bytes().data(), target_body.size());
    allocator.flush(target, cvm2::jit::block_header_bytes + target_body.size());

    emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.set_va_context(offsetof(jit_run_context, va_page_base));
    e.set_guest_offset(0);
    e.set_native_link_ctx(offsets());
    e.set_native_link_src(0x4567000, 89);
    decoded_instruction in{};
    in.op = guest_op::jalr;
    in.rd = 0;
    in.rs1 = 5;
    in.length = 4;
    check(backend::emit_instruction(e, in), "jalr cache body emits");
    const auto links = e.take_native_links();
    check(links.size() == 1 && links.front().cache_entries == 3,
          "jalr records one primary link and three secondary entries");
    if (links.size() != 1) return;
    std::memcpy(source.rw, e.bytes().data(), e.size());
    const auto& site = links.front();
    auto* entry_bytes = source.rw + site.cache_table_off;
    cvm2::jit::write_u64_le(entry_bytes, 0xa000);
    cvm2::jit::write_u64_le(entry_bytes + 8,
                            reinterpret_cast<std::uintptr_t>(target.rx));
    cvm2::jit::write_u64_le(entry_bytes + 16, target_version);
    cvm2::jit::write_u64_le(entry_bytes + 24,
                            reinterpret_cast<std::uintptr_t>(target.rx + cvm2::jit::block_header_bytes));
    cvm2::jit::write_u64_le(entry_bytes + 32, ctx.context_id);
    cvm2::jit::write_u64_le(entry_bytes + 40, ctx.tlb_version);
    constexpr std::uint64_t epoch_a = 0x1122334455667787ull;
    cvm2::jit::write_u64_le(source.rw + site.patch_target_va_off, 0xa000);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_base_off,
                            reinterpret_cast<std::uintptr_t>(target.rx));
    cvm2::jit::write_u64_le(source.rw + site.patch_version_off, target_version);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_host_off,
                            reinterpret_cast<std::uintptr_t>(target.rx + cvm2::jit::block_header_bytes));
    cvm2::jit::write_u64_le(source.rw + site.patch_context_id_off, ctx.context_id);
    cvm2::jit::write_u64_le(source.rw + site.patch_mapping_epoch_off, epoch_a);
    allocator.flush(source, e.size());
    using entry = void(*)(jit_run_context*);
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.retired == 1 && ctx.guest_pc == 0xa020 && ctx.va_page_base == 0xa000 &&
              ctx.exit_reason == cvm2::jit::exit_block_end,
          "secondary jalr cache hit jumps to the versioned target");
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = epoch_a;
    x[5] = 0xa000;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.retired == 1 && ctx.guest_pc == 0xa020,
          "returning to JALR context A hits the primary record");
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = 0x1122334455667789ull;
    x[5] = 0xa000;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.exit_reason == cvm2::jit::exit_link_miss && ctx.guest_pc == 0xa000,
          "mapping-token mismatch rejects a stale JALR cache candidate");
    allocator.release(target);
    allocator.release(source);
}

CVMT_CASE(jit_x64_direct_link_secondary_cache_retains_context_target) {
    jit_code_allocator allocator;
    auto source = allocator.allocate(2048);
    auto target = allocator.allocate(128);
    check(source.valid() && target.valid(), "direct secondary source and target allocate");
    if (!source.valid() || !target.valid()) return;

    std::uint64_t x[32]{};
    constexpr std::uint64_t token_a = 0x101;
    constexpr std::uint64_t token_b = 0x102;
    constexpr std::uint64_t mapping_epoch = 0x777;
    constexpr std::uint64_t target_va = 0xa010;
    constexpr std::uint64_t target_version = 0x778899aabbccddeeull;
    jit_run_context ctx{};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = mapping_epoch;
    ctx.context_id = token_b;
    cvm2::jit::write_u64_le(target.rw, target_version);
    emitter target_body;
    target_body.load_mem64(0, 13, offsetof(jit_run_context, va_page_base));
    target_body.add_imm(0, 0x14);
    target_body.store_mem(13, offsetof(jit_run_context, guest_pc), 0, 8);
    target_body.store_mem(13, offsetof(jit_run_context, retired), 15, 8);
    target_body.exit_epilogue();
    std::memcpy(target.rw + cvm2::jit::block_header_bytes,
                target_body.bytes().data(), target_body.size());
    allocator.flush(target, cvm2::jit::block_header_bytes + target_body.size());

    emitter e;
    e.prologue(offsetof(jit_run_context, x), offsetof(jit_run_context, tlb));
    e.set_va_context(offsetof(jit_run_context, va_page_base));
    e.set_guest_offset(0);
    e.set_native_link_ctx(offsets());
    e.set_native_link_src(0x4567000, 90);
    decoded_instruction in{};
    in.op = guest_op::jal;
    in.rd = 0;
    in.imm = 0x1010;
    in.length = 4;
    check(backend::emit_instruction(e, in), "direct jal cache body emits");
    const auto links = e.take_native_links();
    check(links.size() == 1 && links.front().cache_entries == 1 &&
              cvm2::jit::native_link_cache_entry_bytes == 48,
          "direct site has exactly one 48-byte secondary record");
    if (links.size() != 1) return;
    const auto& site = links.front();
    std::memcpy(source.rw, e.bytes().data(), e.size());
    // Relocate this test's table into unused allocation tail space. This lets
    // the bytes immediately after the single record be poisoned without
    // overwriting the direct site's executable fallback path.
    std::size_t lea_disp_off = e.size();
    for (std::size_t i = 0; i + 7 <= e.size(); ++i) {
        if (std::to_integer<unsigned char>(source.rw[i]) != 0x4c ||
            std::to_integer<unsigned char>(source.rw[i + 1]) != 0x8d ||
            std::to_integer<unsigned char>(source.rw[i + 2]) != 0x05)
            continue;
        std::int32_t rel = 0;
        std::memcpy(&rel, source.rw + i + 3, sizeof(rel));
        if (static_cast<std::int64_t>(i + 7) + rel ==
            static_cast<std::int64_t>(site.cache_table_off)) {
            lea_disp_off = i + 3;
            break;
        }
    }
    check(lea_disp_off != e.size(), "direct probe table RIP reference is present");
    if (lea_disp_off == e.size()) return;
    const auto safe_table_off = e.size() + 16;
    const auto safe_rel = static_cast<std::int32_t>(
        static_cast<std::int64_t>(safe_table_off) - static_cast<std::int64_t>(lea_disp_off + 4));
    std::memcpy(source.rw + lea_disp_off, &safe_rel, sizeof(safe_rel));
    const auto target_base = reinterpret_cast<std::uintptr_t>(target.rx);
    const auto target_host = target_base + cvm2::jit::block_header_bytes;
    cvm2::jit::write_u64_le(source.rw + site.patch_target_va_off, target_va);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_base_off, target_base);
    cvm2::jit::write_u64_le(source.rw + site.patch_version_off, target_version);
    cvm2::jit::write_u64_le(source.rw + site.patch_target_host_off, target_host);
    cvm2::jit::write_u64_le(source.rw + site.patch_context_id_off, token_a);
    cvm2::jit::write_u64_le(source.rw + site.patch_mapping_epoch_off, mapping_epoch);
    auto* record = source.rw + safe_table_off;
    cvm2::jit::write_u64_le(record, target_va);
    cvm2::jit::write_u64_le(record + 8, target_base);
    cvm2::jit::write_u64_le(record + 16, target_version);
    cvm2::jit::write_u64_le(record + 24, target_host);
    cvm2::jit::write_u64_le(record + 32, token_b);
    cvm2::jit::write_u64_le(record + 40, mapping_epoch);
    allocator.flush(source, safe_table_off + 3 * cvm2::jit::native_link_cache_entry_bytes);
    using entry = void(*)(jit_run_context*);

    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.retired == 1 && ctx.guest_pc == 0xa014 &&
              ctx.exit_reason == cvm2::jit::exit_block_end,
          "B context probes and hits the direct secondary record");
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = mapping_epoch;
    ctx.context_id = token_a;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.retired == 1 && ctx.guest_pc == 0xa014,
          "returning to A still hits the primary record");

    // Make both the primary and the sole allocated secondary entry miss.
    constexpr std::uint64_t token_c = 0x103;
    cvm2::jit::write_u64_le(source.rw + site.patch_context_id_off, token_a);
    cvm2::jit::write_u64_le(source.rw + site.patch_mapping_epoch_off, mapping_epoch);
    cvm2::jit::write_u64_le(record + 32, token_b);
    cvm2::jit::write_u64_le(record + 40, mapping_epoch);
    auto* poisoned = record + cvm2::jit::native_link_cache_entry_bytes;
    cvm2::jit::write_u64_le(poisoned, target_va);
    cvm2::jit::write_u64_le(poisoned + 8, target_base);
    cvm2::jit::write_u64_le(poisoned + 16, target_version);
    cvm2::jit::write_u64_le(poisoned + 24, target_host);
    cvm2::jit::write_u64_le(poisoned + 32, token_c);
    cvm2::jit::write_u64_le(poisoned + 40, mapping_epoch);
    allocator.flush(source, safe_table_off + 3 * cvm2::jit::native_link_cache_entry_bytes);
    allocator.flush(source, e.size());
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = token_c;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.exit_reason == cvm2::jit::exit_link_miss && ctx.guest_pc == target_va,
          "direct secondary miss does not probe poisoned following bytes");

    cvm2::jit::write_u64_le(target.rw, target_version + 1);
    allocator.flush(target, sizeof(std::uint64_t));
    ctx = {};
    ctx.x = x;
    ctx.va_page_base = 0x9000;
    ctx.tlb_version = mapping_epoch;
    ctx.context_id = token_c;
    reinterpret_cast<entry>(source.rx)(&ctx);
    check(ctx.exit_reason == cvm2::jit::exit_link_miss && ctx.guest_pc == target_va,
          "secondary rejects a target whose live link_version changed");
    allocator.release(target);
    allocator.release(source);
}

int main(int argc, char** argv) { return cvm2test::main_all(argc, argv); }
