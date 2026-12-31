// MSVC 布局回归 + 内存门面基本可用性：多组扩展组合上跑 store/load、
// store_phys/load_phys、write/read、map_borrowed 与 jit_query_page。
// 重点覆盖曾让 MSVC 14.51 把门面新成员错排到偏移 0 的那几类配置。
//
// 编译（直接、不经 CMake）：
//   g++ -std=c++23 -Iinclude -Ithird_party/berkeley-softfloat-3/source/include -Itests ...
//   cl /std:c++latest /EHsc /O2 /MD -Iinclude ...（另加 /Od 也须通过）

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;

    namespace isa = cvm2::isa;

    constexpr std::uint8_t perm_read  = 1;
    constexpr std::uint8_t perm_write = 2;
    constexpr std::uint8_t perm_exec  = 4;

    constexpr std::uint64_t pte_v = 1;
    constexpr std::uint64_t pte_r = 2;
    constexpr std::uint64_t pte_w = 4;
    constexpr std::uint64_t pte_x = 8;
    constexpr std::uint64_t pte_a = 0x40;
    constexpr std::uint64_t pte_d = 0x80;

    std::uint64_t leaf_pte(std::uint64_t pa, std::uint64_t flags) {
        return ((pa >> 12) << 10) | flags;
    }
    std::uint64_t table_pte(std::uint64_t pa) {
        return ((pa >> 12) << 10) | pte_v;
    }

    /// 所有扩展组合共用的基本访存验收。要求页 0x2000/0x4000 未被映射，
    /// 0x6000/0x7000 未被占用，且 limit >= 0x10000。
    template <class M>
    void exercise_ram(M& mem, std::uint64_t limit, const std::string& what) {
        const std::uint64_t version = mem.jit_version();

        // 类型化 store/load
        check(!mem.template store<std::uint32_t>(0x2123, 0x1122'3344u), what + "：store 成功");
        check_eq(mem.template load<std::uint32_t>(0x2123).value, 0x1122'3344u, what + "：load");
        check_eq(mem.jit_version(), version, what + "：数据写不改进 jit_version");

        // 物理视图
        check(!mem.template store_phys<std::uint16_t>(0x3100, 0xBEEF), what + "：store_phys");
        check_eq(mem.template load_phys<std::uint16_t>(0x3100).value, 0xBEEF, what + "：load_phys");

        // 宿主块读写
        const std::uint8_t bytes[5] = {0x10, 0x20, 0x30, 0x40, 0x50};
        check(!mem.write(0x4003, bytes, sizeof(bytes)), what + "：write");
        std::uint8_t back[sizeof(bytes)]{};
        check(!mem.read(0x4003, back, sizeof(back)), what + "：read");
        check(std::memcmp(back, bytes, sizeof(bytes)) == 0, what + "：write/read 往返");

        // 驻留的普通 RAM 页可以直访，且 host_page 是页首而不是带页内偏移的指针
        typename M::jit_page_info info{};
        check(mem.jit_query_page(0x2123, info), what + "：驻留 RAM 页可查询");
        check_eq(info.pa_page, std::uint64_t{0x2000}, what + "：pa_page");
        check(info.host_page != nullptr, what + "：host_page 非空");
        check((info.permissions & (perm_read | perm_write | perm_exec)) ==
                  (perm_read | perm_write | perm_exec),
              what + "：普通 RAM 页 R/W/X");
        check_eq(info.version, mem.jit_version(), what + "：版本号与当前一致");

        typename M::jit_page_info other{};
        check(mem.jit_query_page(0x2ABC, other), what + "：同一页另一偏移可查询");
        check(other.host_page == info.host_page, what + "：同一页不同偏移共用页首指针");
        check_eq(other.pa_page, info.pa_page, what + "：同一页 pa_page 相同");

        // 未驻留页与越界 VA 一律拒绝
        typename M::jit_page_info missing{};
        check(!mem.jit_query_page(0x5000, missing), what + "：未驻留页不可查询");
        check(!mem.jit_query_page(limit, missing), what + "：越界 VA 不可查询");

        // 可写块映射：host_page 必须正好是宿主缓冲的页首
        std::vector<std::byte> page(4096);
        check(!mem.map_borrowed(0x6000, page.data(), page.size(), false),
              what + "：map_borrowed 可写");
        check(!mem.template store<std::uint32_t>(0x6123, 0xA1B2'C3D4u), what + "：块页 store");
        check_eq(mem.template load<std::uint32_t>(0x6123).value, 0xA1B2'C3D4u,
                 what + "：块页 load");
        std::uint32_t host_value = 0;
        std::memcpy(&host_value, page.data() + 0x123, sizeof(host_value));
        check_eq(host_value, 0xA1B2'C3D4u, what + "：写落在宿主缓冲");

        check(mem.jit_query_page(0x6123, info), what + "：块映射页可查询");
        check_eq(info.pa_page, std::uint64_t{0x6000}, what + "：块映射 pa_page");
        check(info.host_page == page.data(), what + "：host_page 指向物理页首");
        check((info.permissions & (perm_read | perm_write | perm_exec)) ==
                  (perm_read | perm_write | perm_exec),
              what + "：可写块页 R/W/X");

        // 只读块映射：可读可执行但没有写权限
        std::vector<std::byte> rom(4096, std::byte{0x5A});
        check(!mem.map_borrowed(0x7000, rom.data(), rom.size(), true),
              what + "：map_borrowed 只读");
        check(mem.jit_query_page(0x7000, info), what + "：只读块映射可查询");
        check((info.permissions & perm_read) != 0, what + "：只读映射可读");
        check((info.permissions & perm_write) == 0, what + "：只读映射没有写权限");
        check(info.host_page == rom.data(), what + "：只读映射 host_page");
        check(mem.template load<std::uint8_t>(0x7000).value == 0x5A, what + "：只读映射可读回字节");
        check(mem.template store<std::uint8_t>(0x7000, std::uint8_t{1}) != nullptr,
              what + "：只读映射写失败");
    }

    // ---------------------------------------------------------------- 裸配置

    CVMT_CASE(jit_msvc_layout_rv32i) {
        cvm2::memory<isa::rv32i> mem{0x20000};
        exercise_ram(mem, 0x20000, "rv32i");
    }

    CVMT_CASE(jit_msvc_layout_rv64i) {
        cvm2::memory<isa::rv64i> mem{0x20000};
        exercise_ram(mem, 0x20000, "rv64i");
    }

    CVMT_CASE(jit_msvc_layout_rv64i_a) {
        cvm2::memory<isa::rv64i, isa::a> mem{0x20000};
        exercise_ram(mem, 0x20000, "rv64i+a");
        // 预留（保留集）非空：同一组基本性质仍成立
        check_eq(mem.load<std::uint32_t>(0x2123).value, 0x1122'3344u, "rv64i+a：数据仍在");
    }

    CVMT_CASE(jit_msvc_layout_rv64i_uart) {
        using mem_t = cvm2::memory<isa::rv64i, isa::vio_uart>;
        using bus_t = cvm2::detail::vio_of<isa::rv64i, isa::vio_uart>;

        bus_t machine;
        mem_t mem{0x2000'0000};
        mem.attach(machine);
        exercise_ram(mem, 0x2000'0000, "rv64i+vio_uart");

        auto& uart = machine.get<isa::vio_uart>();
        constexpr std::uint64_t base = cvm2::uart::base_addr;
        check(!mem.store<std::uint8_t>(base, 'Z'), "rv64i+vio_uart：MMIO 写成功");
        check(uart.output() == "Z", "rv64i+vio_uart：MMIO 写到达设备");
        mem_t::jit_page_info info{};
        check(!mem.jit_query_page(base, info), "rv64i+vio_uart：设备窗口被 JIT 查询拒绝");
    }

    // ---------------------------------------------------------------- Sv39 + S/U

    CVMT_CASE(jit_msvc_layout_sv39_modes) {
        using mem_t = cvm2::memory<isa::rv64i, isa::sv39, isa::mode_s, isa::mode_u>;
        using pmp   = cvm2::detail::memory::pmp_file;

        mem_t mem{0x40000};
        // 默认上下文是机器模式：不翻译，基本验收与裸模式一致
        exercise_ram(mem, 0x40000, "rv64i+sv39+S+U（M 模式）");

        // S 模式需要 PMP 放行全部物理地址
        mem.pmp().set_addr(0, ~std::uint64_t{0});
        mem.pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));

        // 页表：root=0x1000，L1=0x2000，L0=0x3000
        //   VA 0x1000 -> PA 0xA000  R/W（无 X）
        //   VA 0x2000 -> PA 0xC000  R/W/X
        //   VA 0x3000 -> PA 0x8000  R/W/X，但物理页未驻留
        //   VA 0x4000 -> PA 0xE000  只执行 X
        mem.store_phys<std::uint64_t>(0x1000, table_pte(0x2000));
        mem.store_phys<std::uint64_t>(0x2000, table_pte(0x3000));
        mem.store_phys<std::uint64_t>(0x3000 + 1 * 8,
                                      leaf_pte(0xA000, pte_v | pte_r | pte_w | pte_a | pte_d));
        mem.store_phys<std::uint64_t>(0x3000 + 2 * 8,
                                      leaf_pte(0xC000, pte_v | pte_r | pte_w | pte_x | pte_a | pte_d));
        mem.store_phys<std::uint64_t>(0x3000 + 3 * 8,
                                      leaf_pte(0x8000, pte_v | pte_r | pte_w | pte_x | pte_a | pte_d));
        mem.store_phys<std::uint64_t>(0x3000 + 4 * 8, leaf_pte(0xE000, pte_v | pte_x | pte_a));
        // 让 A/C/E 三个物理页驻留（0x8000 故意不写，保持未驻留）
        check(!mem.store_phys<std::uint32_t>(0xA000, 0x1111'1111), "让 PA 0xA000 驻留");
        check(!mem.store_phys<std::uint32_t>(0xC000, 0x2222'2222), "让 PA 0xC000 驻留");
        check(!mem.store_phys<std::uint32_t>(0xE000, 0x3333'3333), "让 PA 0xE000 驻留");

        const std::uint64_t before_ctx = mem.jit_version();
        const auto initial_context = mem.jit_context_id();
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | 1;
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        mem.set_ctx(ctx);
        check(mem.jit_context_id() != initial_context, "set_ctx 选择不同 context ID");
        check_eq(mem.jit_version(), before_ctx, "set_ctx does not change mapping epoch");

        mem_t::jit_page_info info{};
        // 无 X 的 R/W 页：查询成功、写可用，但不得凭空授予执行权限
        check(mem.jit_query_page(0x1010, info), "Sv39 R/W 页可查询");
        check_eq(info.pa_page, std::uint64_t{0xA000}, "Sv39 R/W 页 pa_page");
        check(info.host_page != nullptr, "Sv39 R/W 页 host_page 非空");
        check_eq(info.permissions, static_cast<std::uint8_t>(perm_read | perm_write),
                 "Sv39 无 X 叶子只授予 R/W");
        check_eq(info.version, mem.jit_version(), "Sv39 查询版本一致");

        check(!mem.store<std::uint32_t>(0x1020, 0xCAFE'BABEu), "Sv39 翻译后写成功");
        check_eq(mem.load<std::uint32_t>(0x1020).value, 0xCAFE'BABEu, "Sv39 翻译后读回");
        check_eq(mem.load_phys<std::uint32_t>(0xA020).value, 0xCAFE'BABEu,
                 "Sv39 物理视图看到同一值");
        // X-only 页：读/写会故障（不授予 R/W），但执行路径可以翻译
        check(mem.store<std::uint32_t>(0x4020, 1) != nullptr, "Sv39 写 X-only 页失败");

        // R/W/X 页
        check(mem.jit_query_page(0x2000, info), "Sv39 R/W/X 页可查询");
        check_eq(info.pa_page, std::uint64_t{0xC000}, "Sv39 R/W/X 页 pa_page");
        check_eq(info.permissions, static_cast<std::uint8_t>(perm_read | perm_write | perm_exec),
                 "Sv39 R/W/X 叶子授予三位");

        // X-only 页：可执行即可查询（数据位不要求）
        check(mem.jit_query_page(0x4020, info), "Sv39 X-only 页可作取指页查询");
        check_eq(info.pa_page, std::uint64_t{0xE000}, "Sv39 X-only 页 pa_page");
        check_eq(info.permissions, static_cast<std::uint8_t>(perm_exec),
                 "Sv39 X-only 叶子只授予执行");

        // 翻译成功但物理页未驻留：保守拒绝（JIT 回退解释器，由解释器按需分配）
        check(!mem.jit_query_page(0x3000, info), "Sv39 目标物理页未驻留时拒绝");
        // 完全没有页表项的 VA
        check(!mem.jit_query_page(0x8000, info), "Sv39 未映射 VA 拒绝");

        // SUM 变化也必须改进版本（JIT TLB 需要失效重查）
        const std::uint64_t before_sum = mem.jit_version();
        const auto context_before_sum = mem.jit_context_id();
        ctx.sum = !ctx.sum;
        mem.set_ctx(ctx);
        check(mem.jit_context_id() != context_before_sum, "SUM changes context ID");
        check_eq(mem.jit_version(), before_sum, "SUM change leaves mapping epoch unchanged");

        // PMP 条目变化经 pmp_generation 混合进版本
        const std::uint64_t before_pmp = mem.jit_version();
        mem.pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::a_napot));
        check(mem.jit_version() != before_pmp, "PMP 配置变化改进 jit_version");
    }
} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
