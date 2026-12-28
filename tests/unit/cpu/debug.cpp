#include <cstdint>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;
    namespace isa = cvm2::isa;

    using plain = cvm2::test_vm<isa::rv32i>;
    using stat  = cvm2::test_vm<isa::rv32i, isa::dbg_steps>;
    using memory_stat = cvm2::test_vm<isa::rv32i, isa::dbg_memory>;
    using decode_stat = cvm2::test_vm<isa::rv32i, isa::c, isa::dbg_decode>;
    // This case checks the interpreter's Sv39 software-TLB hit/miss counters
    // (dbg_translate). jit_vm intentionally translates through its own VA table
    // and only calls jit_query_page/page-walk paths, so those interpreter TLB
    // counters stay cold under the JIT alias. Pin the case to the interpreter
    // so the memory-translation statistics themselves remain fully asserted.
    using paged = cvm2::vm<isa::rv64i, isa::zicsr, isa::mode_s, isa::mode_u, isa::sv39,
                           isa::dbg_translate, isa::dbg_protection>;

    CVMT_CASE(debug_slots_are_compile_time_optional) {
        check(!plain::debug_t::has_steps, "未启用 dbg_steps 时不应有步进统计");
        check(!plain::debug_t::has_decode, "未启用 dbg_decode 时不应有译码统计");
        check(stat::debug_t::has_steps, "启用 dbg_steps 后应有步进统计");
        check(decode_stat::debug_t::has_decode, "启用 dbg_decode 后应有译码统计");
        check(sizeof(plain::debug_t) == 1, "未启用 debug 槽应为空类型");
        check(sizeof(stat::debug_t) >= sizeof(cvm2::detail::debug::step_stats),
              "启用 dbg_steps 后应保留统计状态");
    }

    CVMT_CASE(step_statistics_match_execution) {
        stat m(0x1000);
        m.mem().store<std::uint32_t>(0, 0x00700293u); // addi t0, zero, 7

        check(!m.step(), "普通指令不应陷阱");
        check(m.debug().steps.value.attempted == 1, "应统计一次尝试");
        check(m.debug().steps.value.retired == 1, "应统计一次退休");
        check(m.debug().steps.value.traps == 0, "正常指令不应统计陷阱");
    }

    CVMT_CASE(decode_histogram_counts_standard_and_compressed) {
        decode_stat m(0x1000);
        m.mem().store<std::uint16_t>(0, 0x0001u); // c.nop
        m.mem().store<std::uint32_t>(2, 0x00700293u); // addi t0, zero, 7
        check(!m.step() && !m.step(), "压缩与标准指令都应成功执行");

        const auto& s = m.debug().decode.value;
        const unsigned std_key = 0x13u << 10;
        check(s.compressed_total == 1 && s.standard_total == 1,
              "压缩与标准指令数量应分别统计");
        check(s.compressed[(1u << 3)] == 1, "应统计 c.nop 的 quadrant/funct3");
        check(s.standard[std_key] == 1, "应统计 addi 的 opcode/funct3/funct7");
    }

    CVMT_CASE(memory_statistics_count_public_accesses) {
        memory_stat m(0x1000);
        m.mem().store<std::uint32_t>(0, 0x00700293u);
        (void)m.mem().load<std::uint32_t>(0);
        (void)m.mem().fetch<std::uint32_t>(0);
        check(m.debug().memory.value.stores == 1, "应统计一次数据写");
        check(m.debug().memory.value.loads == 1, "应统计一次数据读");
        check(m.debug().memory.value.fetches == 1, "应统计一次取指");
        check(m.debug().memory.value.store_bytes == sizeof(std::uint32_t), "写字节数应正确");
        check(m.debug().memory.value.load_bytes == sizeof(std::uint32_t), "读字节数应正确");
        check(m.debug().memory.value.fetch_bytes == sizeof(std::uint32_t), "取指字节数应正确");
    }

    CVMT_CASE(traps_are_counted_separately) {
        stat m(0x1000);
        m.mem().store<std::uint32_t>(0, 0);

        check(static_cast<bool>(m.step()), "零编码应产生非法指令陷阱");
        check(m.debug().steps.value.attempted == 1, "陷阱也应统计尝试");
        check(m.debug().steps.value.retired == 0, "陷阱不应统计退休");
        check(m.debug().steps.value.traps == 1, "应统计一次陷阱");
    }

    CVMT_CASE(translate_statistics_follow_sv39_paths) {
        constexpr std::uint64_t mem_size = 0x100000;
        constexpr std::uint64_t root = 0xF0000;
        constexpr std::uint64_t mid  = 0xE0000;
        constexpr std::uint64_t leaf = 0xD0000;
        constexpr std::uint64_t code = 0x1000;
        constexpr std::uint64_t mret_site = 0xC0000;
        constexpr std::uint64_t v = 1;
        constexpr std::uint64_t rwxa = v | 2 | 4 | 8 | (1ull << 6) | (1ull << 7);
        const auto pte = [](std::uint64_t pa, std::uint64_t flags) {
            return ((pa >> 12) << 10) | flags;
        };

        paged m(mem_size);
        check(m.debug().translate.value.page_walks == 0, "翻译统计初始应为零");
        check(m.debug().translate.value.tlb_misses == 0, "TLB 统计初始应为零");

        m.mem().pmp().set_addr(0, ((mem_size / 2) - 1) >> 2);
        m.mem().pmp().set_cfg(0, 0x1F);
        m.mem().store<std::uint64_t>(root, pte(mid, v));
        m.mem().store<std::uint64_t>(mid, pte(leaf, v));
        for (std::uint64_t i = 0; i < mem_size / 4096; ++i)
            m.mem().store<std::uint64_t>(leaf + i * 8, pte(i * 4096, rwxa));

        namespace ca = cvm2::detail::reg::csr_addr;
        m.mem().store<std::uint32_t>(code, 0x00700293u); // addi t0, zero, 7
        m.mem().store<std::uint32_t>(mret_site, 0x30200073u); // mret
        m.regs().csr.write(ca::mtvec, mret_site);
        m.regs().csr.write(ca::mepc, code);
        m.regs().csr.write(ca::mstatus, 1ull << 11); // MPP = S
        m.regs().csr.write(ca::satp, (8ull << 60) | (root >> 12));
        m.regs().pc = static_cast<decltype(m.regs().pc)>(mret_site);
        m.step();
        m.step();
        m.step();

        check(m.debug().translate.value.page_walks > 0, "Sv39 应记录页表遍历");
        check(m.debug().translate.value.pte_reads >= 3, "Sv39 应记录三级 PTE 读取");
        check(m.debug().translate.value.tlb_misses > 0, "首次访问应记录 TLB 未命中");
        check(m.debug().translate.value.tlb_hits > 0, "重复访问应记录 TLB 命中");
        check(m.debug().protection.value.checks > 0, "Sv39 慢路径应记录保护检查");
        check(m.debug().protection.value.failures == 0, "恒等映射保护检查不应失败");
    }

} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
