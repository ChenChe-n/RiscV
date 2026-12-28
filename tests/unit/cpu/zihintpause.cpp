// Zihintpause：PAUSE 精确编码走提示处理器，其它 FENCE 编码保持原路径。

#include <cstdint>
#include <cstdio>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;
    constexpr std::uint64_t base        = 0x1000;
    constexpr std::uint32_t pause_inst  = 0x0100000Fu; // FENCE W,0
    constexpr std::uint32_t other_fence = 0x0110000Fu;
} // namespace

CVMT_CASE(zihintpause_gating) {
    using plain   = cvm2::vcpu<isa::rv64i>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::zihintpause>;
    static_assert(!decltype(plain::inst_map)::has_zihintpause);
    static_assert(decltype(enabled::inst_map)::has_zihintpause);
    check(sizeof(typename plain::regs_t) == sizeof(typename enabled::regs_t),
          "Zihintpause 不应增加寄存器状态");
    check(sizeof(plain::inst_map) == sizeof(enabled::inst_map),
          "PAUSE 专用分派不应增加表空间");
    check(cvm2::detail::exec::lookup(plain::inst_map, pause_inst) != nullptr,
          "PAUSE 编码在扩展关闭时仍是合法 FENCE 编码");
    using regs_t = typename enabled::regs_t;
    using memory_t = typename enabled::memory_t;
    using io_t   = typename enabled::vio_t;
    check(cvm2::detail::exec::lookup(enabled::inst_map, pause_inst) ==
              &cvm2::detail::exec::zihintpause::dispatcher::exec<regs_t, memory_t, io_t>,
          "启用 Zihintpause 后 PAUSE 应走无副作用处理器");
    check(cvm2::detail::exec::lookup(enabled::inst_map, other_fence) ==
              cvm2::detail::exec::lookup(enabled::inst_map, 0x0200000Fu),
          "其它 FENCE 编码仍走原处理器");
}

CVMT_CASE(zihintpause_semantics) {
    cvm2::test_vm<isa::rv64i, isa::zihintpause> m{0x4000};
    m.regs().pc = static_cast<decltype(m.regs().pc)>(base);
    m.regs().x.st(5, 0x1234'5678);
    m.mem().template store<std::uint32_t>(base, pause_inst);
    const auto trap = m.step();
    check(!trap, "PAUSE 不应陷入");
    check(m.pc() == base + 4, "PAUSE 应前进 4 字节");
    check(m.regs().x.ld(5) == 0x1234'5678, "PAUSE 不应改变通用寄存器");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
