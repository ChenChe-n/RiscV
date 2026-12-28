// Zihintntl: 精确识别 NTL 提示编码，并在 ISA 门控下保持无架构副作用。

#include <cstdint>
#include <cstdio>

#include "framework/framework.hpp"
#include "cvm2/cvm2.hpp"

namespace {
    namespace isa = cvm2::isa;
    using cvm2test::check;

    constexpr std::uint32_t ntl[] = {
        0x00200033u, // NTL.P1: ADD x0,x0,x2
        0x00300033u, // NTL.PALL: ADD x0,x0,x3
        0x00400033u, // NTL.S1: ADD x0,x0,x4
        0x00500033u, // NTL.ALL: ADD x0,x0,x5
    };
    constexpr std::uint32_t c_ntl[] = {
        0x900Au, 0x900Eu, 0x9012u, 0x9016u,
    };
} // namespace

CVMT_CASE(zihintntl_gating) {
    using plain = cvm2::vcpu<isa::rv64i>;
    using enabled = cvm2::vcpu<isa::rv64i, isa::zihintntl>;
    using c_plain = cvm2::vcpu<isa::rv64i, isa::c>;
    using c_enabled = cvm2::vcpu<isa::rv64i, isa::c, isa::zihintntl>;
    static_assert(!decltype(plain::inst_map)::has_zihintntl);
    static_assert(decltype(enabled::inst_map)::has_zihintntl);
    check(sizeof(typename plain::regs_t) == sizeof(typename enabled::regs_t),
          "Zihintntl 不应增加寄存器状态");
    check(sizeof(plain::inst_map) == sizeof(enabled::inst_map),
          "Zihintntl 门控不应增加分派表空间");

    using regs_t = typename enabled::regs_t;
    using mem_t = typename enabled::memory_t;
    using io_t = typename enabled::vio_t;
    for (const auto inst : ntl) {
        check(cvm2::detail::exec::lookup(plain::inst_map, inst) != nullptr,
              "标准 NTL 编码在扩展关闭时仍作为基础 ADD HINT 合法");
        check(cvm2::detail::exec::lookup(enabled::inst_map, inst) ==
                  &cvm2::detail::exec::zihintntl::dispatcher::exec<regs_t, mem_t, io_t>,
              "标准 NTL 编码在扩展开启时应走提示处理器");
    }

    using c_regs_t = typename c_enabled::regs_t;
    using c_mem_t = typename c_enabled::memory_t;
    using c_io_t = typename c_enabled::vio_t;
    for (const auto inst : c_ntl) {
        check(cvm2::detail::exec::lookup(c_plain::inst_map, inst) != nullptr,
              "C.NTL 编码在扩展关闭时仍作为 C.ADD HINT 合法");
        check(cvm2::detail::exec::lookup(c_enabled::inst_map, inst) ==
                  &cvm2::detail::exec::zihintntl::dispatcher::exec<c_regs_t, c_mem_t, c_io_t>,
              "C.NTL 编码在 C 与 Zihintntl 开启时应走提示处理器");
    }
}

CVMT_CASE(zihintntl_semantics) {
    using plain = cvm2::test_vm<isa::rv64i, isa::zihintntl>;
    plain m{0x4000};
    constexpr std::uint64_t base = 0x1000;
    for (const auto inst : ntl) {
        m.regs().pc = base;
        m.regs().x.st(2, 0x12345678u);
        m.mem().template store<std::uint32_t>(base, inst);
        const auto trap = m.step();
        check(!trap, "NTL 不应陷入");
        check(m.pc() == base + 4, "标准 NTL 应前进 4 字节");
        check(m.regs().x.ld(2) == 0x12345678u, "NTL 不应改变源寄存器");
        check(m.regs().x.ld(0) == 0, "NTL 不应改变零寄存器");
    }

    using compressed = cvm2::test_vm<isa::rv64i, isa::c, isa::zihintntl>;
    compressed cm{0x4000};
    for (const auto inst : c_ntl) {
        cm.regs().pc = base;
        cm.regs().x.st(2, 0x87654321u);
        cm.mem().template store<std::uint16_t>(base, static_cast<std::uint16_t>(inst));
        const auto trap = cm.step();
        check(!trap, "C.NTL 不应陷入");
        check(cm.pc() == base + 2, "C.NTL 应前进 2 字节");
        check(cm.regs().x.ld(2) == 0x87654321u, "C.NTL 不应改变源寄存器");
        check(cm.regs().x.ld(0) == 0, "C.NTL 不应改变零寄存器");
    }
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
