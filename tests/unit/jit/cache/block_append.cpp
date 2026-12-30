// 真实 x86-64 后端 + 平台代码内存验收：严格线性块、entry_host 分发入口、
// 容量搬迁后仍可从任意指令入口执行、以及按物理指令范围的写失效。
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/cache/code_cache.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cache_t = cvm2::jit::code_cache<cvm2::jit::x86_64::backend>;
    using decoded = cvm2::jit::frontend::riscv::decoded_instruction;
    using cvm2::jit::jit_code_allocator;
    using cvm2::jit::jit_run_context;

    constexpr std::uint32_t addi(unsigned rd, unsigned rs1, int imm) {
        return ((static_cast<std::uint32_t>(imm) & 0xfff) << 20) |
               (rs1 << 15) | (rd << 7) | 0x13;
    }
    constexpr std::uint32_t reg_op(unsigned rd, unsigned rs1, unsigned rs2,
                                   unsigned funct3, unsigned funct7 = 0) {
        return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) |
               (funct3 << 12) | (rd << 7) | 0x33;
    }
    constexpr std::uint32_t lui(unsigned rd, std::uint32_t imm20) {
        return ((imm20 & 0xfffffu) << 12) | (rd << 7) | 0x37;
    }
    constexpr std::uint32_t auipc(unsigned rd, std::uint32_t imm20) {
        return ((imm20 & 0xfffffu) << 12) | (rd << 7) | 0x17;
    }

    decoded decode_word(std::uint32_t word) {
        const auto d = cvm2::jit::frontend::riscv::decode(word);
        check(d.jit_able && d.length == 4, "test program uses translatable 32-bit instructions");
        return d;
    }

    // Reference model for the subset emitted below. guest_pc is the runtime VA of in.
    void interpret(const decoded& in, std::uint64_t* x, std::uint64_t guest_pc) {
        using cvm2::jit::frontend::riscv::guest_op;
        const std::uint64_t a = x[in.rs1];
        const std::uint64_t b = x[in.rs2];
        std::uint64_t result = 0;
        switch (in.op) {
        case guest_op::addi: result = a + static_cast<std::uint64_t>(in.imm); break;
        case guest_op::add: result = a + b; break;
        case guest_op::sub: result = a - b; break;
        case guest_op::bit_and: result = a & b; break;
        case guest_op::bit_or: result = a | b; break;
        case guest_op::bit_xor: result = a ^ b; break;
        case guest_op::slt:
            result = static_cast<std::uint64_t>(static_cast<std::int64_t>(a) <
                                                static_cast<std::int64_t>(b));
            break;
        case guest_op::sltu: result = static_cast<std::uint64_t>(a < b); break;
        case guest_op::lui: result = static_cast<std::uint64_t>(in.imm); break;
        case guest_op::auipc: result = guest_pc + static_cast<std::uint64_t>(in.imm); break;
        default:
            check(false, "reference model covers the emitted instruction subset");
            return;
        }
        if (in.rd != 0)
            x[in.rd] = result;
        x[0] = 0;
    }

    // Deterministic mix of ALU, LUI and AUIPC. Long enough that the x86 block
    // outgrows every size class up to 8192 bytes, but still well inside one page.
    std::vector<std::uint32_t> make_program(std::size_t max_words) {
        std::vector<std::uint32_t> w;
        w.push_back(addi(1, 0, 5));
        w.push_back(addi(2, 0, -7));
        w.push_back(addi(3, 1, 100));
        w.push_back(reg_op(4, 1, 2, 0));          // add
        w.push_back(reg_op(5, 1, 2, 0, 0x20));    // sub
        w.push_back(reg_op(6, 1, 2, 7));          // and
        w.push_back(reg_op(7, 1, 2, 6));          // or
        w.push_back(reg_op(8, 1, 2, 4));          // xor
        w.push_back(reg_op(9, 2, 1, 2));          // slt
        w.push_back(reg_op(10, 2, 1, 3));         // sltu
        w.push_back(lui(11, 0xabcde));
        w.push_back(auipc(12, 1));
        w.push_back(addi(13, 12, 8));
        while (w.size() < max_words) {
            const unsigned k = static_cast<unsigned>(w.size());
            switch (k % 5) {
            case 0:
                w.push_back(addi(14 + (k % 8), 1, static_cast<int>(k) * 3 - 70));
                break;
            case 1:
                w.push_back(reg_op(22 + (k % 5), 1, 2, 0, (k % 2) ? 0x20u : 0u));
                break;
            case 2:
                w.push_back(lui(12 + (k % 4), (k * 0x1111u) & 0xfffffu));
                break;
            case 3:
                w.push_back(auipc(16 + (k % 4), (k % 7) + 1));
                break;
            default:
                w.push_back(addi(27, 27, static_cast<int>(k % 31) - 15));
                break;
            }
        }
        return w;
    }

    void seed_registers(std::uint64_t* x) {
        x[0] = 0;
        for (unsigned r = 1; r < 32; ++r)
            x[r] = 0x1020304050607080ull * r + r;
    }
}

CVMT_CASE(jit_block_append_x86_linear_layout_and_entry_host) {
    constexpr std::uint64_t pa = 0x12000;
    constexpr std::uint64_t va_base = 0x400000;
    jit_code_allocator allocator;
    cache_t cache{allocator};
    const auto words = make_program(1024);

    auto* b = cache.create(pa, 0, decode_word(words[0]),
                           offsetof(jit_run_context, va_page_base),
                           offsetof(jit_run_context, guest_pc),
                           offsetof(jit_run_context, retired));
    check(b != nullptr && b->code.valid(), "first x86 block created");

    std::vector<std::size_t> capacities{b->code.capacity};
    std::size_t count = 1;
    while (b->code.capacity < 8192 && count < words.size()) {
        const std::vector<std::size_t> old_bodies = b->body_offsets;
        const std::vector<std::byte> old_prefix(b->code.rw, b->code.rw + b->body_end);
        const auto guest_off = static_cast<std::uint16_t>(count * 4);
        check(cache.append(*b, guest_off, decode_word(words[count]),
                           offsetof(jit_run_context, va_page_base),
                           offsetof(jit_run_context, guest_pc),
                           offsetof(jit_run_context, retired)),
              "append new x86 instruction");
        check(b->body_offsets.size() == old_bodies.size() + 1 &&
              std::equal(old_bodies.begin(), old_bodies.end(), b->body_offsets.begin()),
              "append leaves every existing body offset unchanged");
        check(b->body_offsets.back() == old_prefix.size(),
              "new body is placed at the old exit-stub offset");
         const auto prefix_start = b->dispatch_off == cvm2::jit::block_header_bytes ?
                                   cvm2::jit::block_header_bytes : 0;
         check(old_prefix.size() >= prefix_start &&
               std::memcmp(b->code.rw + prefix_start, old_prefix.data() + prefix_start,
                           old_prefix.size() - prefix_start) == 0,
               "append copies old dispatch and bodies verbatim; live version header may change");
        check(old_prefix.size() >= b->body_offsets[old_bodies.size() - 1] + 1,
              "old prefix ended after the previous last body");
        ++count;
        if (b->code.capacity != capacities.back())
            capacities.push_back(b->code.capacity);
    }
    check(b->code.capacity == 8192, "append growth relocates up to the 8192-byte size class");
    check(count > 30, "the block contains many appended instructions");
    check(capacities.size() >= 2, "multiple size classes were visited");
    for (std::size_t i = 1; i < capacities.size(); ++i)
        check(capacities[i] == capacities[i - 1] * 2, "every relocation doubles the size class");
    check(capacities.back() == 8192, "last visited size class is 8192");
    check(cache.blocks_created() == 1 && cache.instructions_translated() == count,
          "one block holds every translated instruction");
    check(allocator.allocated_slots() == 1, "relocations returned every old code slot");
    check(b->instructions.size() == count && b->body_offsets.size() == count,
          "metadata tracks every appended instruction");
    check(b->code_used < b->code.capacity && b->body_end < b->code_used,
          "the single exit stub follows the last body inside the slot");

    // Layout: host bodies are variable length, but each body offset is stable
    // across appends and the entry table maps each guest offset straight to it.
    check(b->body_offsets.front() > 0, "prologue_dispatch precedes the first body");
    for (std::size_t i = 0; i < count; ++i) {
        const auto guest_off = static_cast<std::uint16_t>(i * 4);
        check(b->body_offsets[i] < b->body_end, "every body starts before body_end");
        if (i != 0)
            check(b->body_offsets[i] > b->body_offsets[i - 1], "bodies are ordered in the block");
        check(b->entry(guest_off) == b->body_offsets[i], "entry points at the body offset");
        check(cache.find(pa, guest_off) == b, "find resolves every instruction start to the block");
    }
    check(b->body_end > b->body_offsets.back(), "last body ends at body_end");
    check(cache.find(pa, static_cast<std::uint16_t>(count * 4)) == nullptr,
          "no entry exists at the block-end guest offset");

    // Execute every interior entry through the shared prologue_dispatch using the
    // runtime entry_host address, after all relocations have moved the block.
    using fn_t = void (*)(jit_run_context*);
    const fn_t entry = reinterpret_cast<fn_t>(b->code.rx + b->dispatch_off);
    for (std::size_t j = 0; j < count; ++j) {
        std::uint64_t jit_x[32]{};
        std::uint64_t ref_x[32]{};
        seed_registers(jit_x);
        seed_registers(ref_x);
        jit_run_context ctx{};
        ctx.x = jit_x;
        ctx.va_page_base = va_base;
        const auto guest_off = static_cast<std::uint16_t>(j * 4);
        const auto host_off = b->entry(guest_off);
        check(host_off == b->body_offsets[j], "entry lookup returns the instruction body offset");
        ctx.entry_host = reinterpret_cast<std::uint64_t>(b->code.rx) + host_off;
        entry(&ctx);
        for (std::size_t k = j; k < count; ++k)
            interpret(decode_word(words[k]), ref_x, va_base + k * 4);
        check(ctx.retired == count - j,
              "entry at instruction j retires exactly instructions j..end");
        check(ctx.guest_pc == va_base + count * 4,
              "exit stub computes the runtime VA of the block end");
        check(ctx.exit_reason == 0, "normal block exit leaves exit_reason zero");
        for (unsigned r = 0; r < 32; ++r)
            check(jit_x[r] == ref_x[r],
                  "registers match the reference model from every interior entry");
        check(jit_x[0] == 0, "x0 stays zero on every entry");
    }

    // A second block on the same physical page, immediately after a data gap.
    check(count * 4 + 32 <= 4096, "test leaves room for a second block on the page");
    const auto other_off = static_cast<std::uint16_t>(count * 4 + 16);
    const auto other_pa = pa + other_off;
    auto* other = cache.create(pa, other_off, decode_word(addi(31, 0, 9)),
                               offsetof(jit_run_context, va_page_base),
                               offsetof(jit_run_context, guest_pc),
                               offsetof(jit_run_context, retired));
    check(other != nullptr && cache.find(pa, other_off) == other,
          "second block is created on the same physical page");
    check(allocator.allocated_slots() == 2, "two live code slots");

    cache.invalidate_write(pa + count * 4 + 4, 4);
    check(cache.find(pa, 0) == b && cache.find(pa, other_off) == other,
          "writing the data gap on the same page keeps both blocks cached");
    check(allocator.allocated_slots() == 2, "data-only write releases no slot");
    cache.invalidate_write(pa + count * 4, 4);
    check(cache.find(pa, 0) == b && cache.find(pa, other_off) == other,
          "writing immediately after the last instruction does not overlap it");
    check(allocator.allocated_slots() == 2, "boundary-adjacent write releases no slot");

    cache.invalidate_write(other_pa + 2, 1);
    check(cache.find(pa, other_off) == nullptr, "write overlapping block B removes it");
    check(cache.find(pa, 0) == b, "block A survives invalidation of block B");
    check(allocator.allocated_slots() == 1, "block B's slot is released");

    cache.invalidate_write(pa + count * 4 - 1, 1);
    check(cache.find(pa, 0) == nullptr, "write overlapping the last translated byte removes block A");
    check(allocator.allocated_slots() == 0, "block A's grown slot is released");
    check(cache.blocks_created() == 2 && cache.instructions_translated() == count + 1,
          "invalidation does not change creation counters");

    auto* recreated = cache.create(pa, 0, decode_word(addi(1, 0, 7)),
                                   offsetof(jit_run_context, va_page_base),
                                   offsetof(jit_run_context, guest_pc),
                                   offsetof(jit_run_context, retired));
    check(recreated != nullptr && cache.find(pa, 0) == recreated,
          "empty page entry is erased cleanly and can be recreated");
    check(allocator.allocated_slots() == 1, "recreated block holds one live slot");
    check(cache.blocks_created() == 3 && cache.instructions_translated() == count + 2,
          "recreation counts a new block and instruction");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
