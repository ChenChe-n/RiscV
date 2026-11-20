#include <cstdint>

#include "cvm/cvm.hpp"

#include "../framework/framework.hpp"

namespace {

    using cvmtest::check;
    namespace isa = cvm::isa;

    using plain = cvm::vm<isa::rv32i>;
    using stat  = cvm::vm<isa::rv32i, isa::dbg_steps>;

    CVMT_CASE(debug_slots_are_compile_time_optional) {
        check(!plain::debug_t::has_steps, "未启用 dbg_steps 时不应有步进统计");
        check(stat::debug_t::has_steps, "启用 dbg_steps 后应有步进统计");
        check(sizeof(plain::debug_t) == 1, "未启用 debug 槽应为空类型");
        check(sizeof(stat::debug_t) >= sizeof(cvm::detail::debug::step_stats),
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

    CVMT_CASE(traps_are_counted_separately) {
        stat m(0x1000);
        m.mem().store<std::uint32_t>(0, 0);

        check(static_cast<bool>(m.step()), "零编码应产生非法指令陷阱");
        check(m.debug().steps.value.attempted == 1, "陷阱也应统计尝试");
        check(m.debug().steps.value.retired == 0, "陷阱不应统计退休");
        check(m.debug().steps.value.traps == 1, "应统计一次陷阱");
    }

} // namespace

int main(int argc, char** argv) {
    return cvmtest::main_all(argc, argv);
}
