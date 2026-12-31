#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;
    namespace isa = cvm2::isa;

    constexpr std::uint64_t satp_root(std::uint64_t ppn) {
        return (std::uint64_t{8} << 60) | ppn;
    }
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
