/// 多设备窗口验收：两台假设备各占一段物理窗口，验证探测顺序、短路、
/// 未装配槽位、编译期布局表，以及接进存储层之后的转发与闸门次序。
///
/// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/window.cpp -o test/.build/window

#include <cstdint>
#include <cstdio>

#include "cvm/cvm.hpp"
#include "cvm/vram/base.hpp"
#include "cvm/vram/window.hpp"

namespace {

    namespace isa  = cvm::detail::isa;
    namespace vram = cvm::detail::vram;

    int failures = 0;
    void check(bool ok, const char* what) {
        if (!ok) {
            std::printf("  FAIL %s\n", what);
            ++failures;
        }
    }

    /// 窗口里的一台假设备：记住最后一次访问的偏移与写值，
    /// 读值带自己的标记，用来证明请求确实落到了这一台
    template <std::uint64_t Base, std::uint32_t Tag>
    struct probe_device {
        static constexpr std::uint64_t base_addr   = Base;
        static constexpr std::uint64_t window_size = 0x1000;

        std::uint64_t last_off = 0;
        std::uint32_t last_val = 0;
        unsigned      loads    = 0;
        unsigned      stores   = 0;

        template <class T>
        cvm::load_result<T> load(std::uint64_t off) {
            ++loads;
            last_off = off;
            return {static_cast<T>(static_cast<std::uint64_t>(Tag) + off), nullptr};
        }

        template <class T>
        cvm::trap_ptr store(std::uint64_t off, T v) {
            ++stores;
            last_off = off;
            last_val = static_cast<std::uint32_t>(v);
            return nullptr;
        }
    };

    using dev_a   = probe_device<0x1000'0000, 0xA0>;
    using dev_b   = probe_device<0x1000'2000, 0xB0>;
    using dev_c   = probe_device<0x1000'3000, 0xC0>;
    using windows = vram::window_set<dev_a, dev_b>;
    /// 清单顺序故意与地址顺序不同：探测与布局都该按地址排，不受写法影响
    using windows_rev = vram::window_set<dev_c, dev_a, dev_b>;
    /// 两端各一台设备，中间整片留给普通内存。顶端窗口的 base + size 会回绕，
    /// 用来钉住「区间末端不许用加法算」这条边界
    using dev_zero     = probe_device<0x0000'0000'0000'0000ull, 0xD0>;
    using dev_top      = probe_device<0xFFFF'FFFF'FFFF'F000ull, 0xE0>;
    using windows_edge = vram::window_set<dev_zero, dev_top>;

    // 窗口表本身是编译期数据：布局、槽位数、不重叠全在这一层定死
    static_assert(windows::count == 2);
    static_assert(windows::layout.size() == 2);
    static_assert(windows::layout[0].base == dev_a::base_addr);
    static_assert(windows::layout[0].size == dev_a::window_size);
    static_assert(windows::layout[1].base == dev_b::base_addr);
    static_assert(windows::layout[1].size == dev_b::window_size);

    static_assert(windows_rev::count == 3);
    static_assert(windows_rev::layout[0].base == dev_a::base_addr);
    static_assert(windows_rev::layout[1].base == dev_b::base_addr);
    static_assert(windows_rev::layout[2].base == dev_c::base_addr);
    static_assert(windows_edge::layout[0].base == 0);
    static_assert(windows_edge::layout[1].base == 0xFFFF'FFFF'FFFF'F000ull);

    template <class M>
    concept has_layout = requires { M::window_layout(); };

    using with_device = cvm::vram<isa::rv32i, isa::zicsr, isa::vio_virtio_blk>;
    using no_device   = cvm::vram<isa::rv32i>;
    static_assert(has_layout<with_device>, "带设备的内存应导出窗口布局");
    static_assert(!has_layout<no_device>, "没有设备的内存不该有布局接口");
    static_assert(with_device::window_layout().size() == 1);
    static_assert(with_device::window_layout()[0].base == cvm::virtio_blk::base_addr);

    void probe() {
        windows w;
        dev_a   a;
        dev_b   b;
        cvm::load_result<std::uint32_t> r{};
        cvm::trap_ptr                   e;

        // 槽位没挂设备：窗口在，但一律不命中
        check(!w.in_range(dev_a::base_addr + 4), "未装配时第一台不应命中");
        check(!w.try_load<std::uint32_t>(dev_b::base_addr + 4, r), "未装配时第二台不应命中");

        // 只挂第一台：第二台的窗口还不该存在
        w.attach(a);
        check(w.try_load<std::uint32_t>(dev_a::base_addr + 0x10, r), "第一台应命中");
        check(r.value == 0xA0u + 0x10u, "读值应来自第一台");
        check(a.last_off == 0x10, "设备看到的应是窗口内偏移");
        check(!w.in_range(dev_b::base_addr + 4), "第二台未装配时其窗口不应命中");
        check(b.loads == 0, "第二台未装配时不应收到请求");

        // 两台都挂：命中第二台不打扰第一台，探测按序短路
        w.attach(b);
        const unsigned before = a.loads;
        check(w.try_load<std::uint32_t>(dev_b::base_addr + 0x20, r), "第二台应命中");
        check(r.value == 0xB0u + 0x20u, "读值应来自第二台");
        check(a.loads == before, "命中第二台时第一台不应被调用");
        check(b.last_off == 0x20, "第二台看到的应是窗口内偏移");

        check(w.try_store<std::uint32_t>(dev_a::base_addr + 0x30, 0x1234u, e) && !e,
              "第一台的写应命中");
        check(a.stores == 1 && a.last_val == 0x1234u, "第一台应收下写值");
        check(w.try_store<std::uint32_t>(dev_b::base_addr + 0x40, 0x5678u, e) && !e,
              "第二台的写应命中");
        check(b.stores == 1 && b.last_val == 0x5678u, "第二台应收下写值");

        // 窗口之间的空隙：都不命中，调用方照走 RAM
        check(!w.try_load<std::uint32_t>(0x1000'1000, r), "窗口空隙不应命中读");
        check(!w.try_store<std::uint32_t>(0x1000'1000, 1u, e), "窗口空隙不应命中写");
    }

    /// 三台设备、清单顺序与地址顺序不同：验证排序、决策树各分支与总范围闸门
    void sorted_probe() {
        windows_rev w;
        dev_a       a;
        dev_b       b;
        dev_c       c;
        cvm::load_result<std::uint32_t> r{};
        cvm::trap_ptr                   e;

        // 只挂排序后中间那台：未装配的槽位不该被当成命中
        w.attach(b);
        check(!w.in_range(dev_a::base_addr + 4), "第一台未装配时不应命中");
        check(!w.try_load<std::uint32_t>(dev_a::base_addr + 4, r),
              "未装配窗口的访问应回落到 RAM");
        check(w.try_load<std::uint32_t>(dev_b::base_addr + 0x10, r) &&
                  r.value == 0xB0u + 0x10u,
              "决策树中点应命中");
        check(b.loads == 1, "中间设备应收下请求");

        // 总范围之外：一次判断就挡住，任何设备都不该被触碰
        const unsigned before = b.loads;
        check(!w.try_load<std::uint32_t>(0x8000'0000, r), "总范围外的读不应命中");
        check(!w.try_store<std::uint32_t>(0x8000'0000, 1u, e), "总范围外的写不应命中");
        check(!w.in_range(0x8000'0000), "总范围外不该算窗口");
        check(b.loads == before, "总范围外的访问不应触碰设备");

        // 三台都挂：左支、中点、右支各命中一次
        w.attach(a);
        w.attach(c);
        check(w.try_load<std::uint32_t>(dev_a::base_addr + 8, r) && r.value == 0xA0u + 8u,
              "排序后最左边的窗口应命中");
        check(w.try_load<std::uint32_t>(dev_c::base_addr + 8, r) && r.value == 0xC0u + 8u,
              "排序后最右边的窗口应命中");
        check(w.try_store<std::uint32_t>(dev_c::base_addr + 0x40, 0x4321u, e) && !e,
              "右支的写应命中");
        check(c.last_val == 0x4321u, "右支设备应收下写值");

        // 落在总范围内、但不在任何窗口：二分走到空区间，仍应回落 RAM
        constexpr std::uint64_t gap = 0x1000'1000;
        check(!w.try_load<std::uint32_t>(gap, r), "范围内的空隙不应命中读");
        check(!w.try_store<std::uint32_t>(gap, 1u, e), "范围内的空隙不应命中写");
        check(!w.in_range(gap), "范围内的空隙不该算窗口");
    }

    /// 设备分布在地址空间两端：中间整片是普通内存，顶端窗口不许因回绕而消失
    void edge_probe() {
        constexpr std::uint64_t top  = 0xFFFF'FFFF'FFFF'F000ull;
        constexpr std::uint64_t last = 0xFFFF'FFFF'FFFF'FFFCull;
        windows_edge w;
        dev_zero     z;
        dev_top      t;
        w.attach(z);
        w.attach(t);
        cvm::load_result<std::uint32_t> r{};
        cvm::trap_ptr                   e;

        check(w.try_load<std::uint32_t>(0x10, r) && r.value == 0xD0u + 0x10u,
              "地址零的设备应命中");
        check(w.try_load<std::uint32_t>(top + 0x10, r) && r.value == 0xE0u + 0x10u,
              "地址空间顶端的设备应命中");
        check(w.try_load<std::uint32_t>(last, r) && r.value == 0xE0u + 0xFFCu,
              "顶端窗口的最后一个四字节应命中");
        check(w.try_store<std::uint32_t>(top + 0x20, 0x1234u, e) && !e &&
                  t.last_val == 0x1234u,
              "顶端设备的写应命中");
        check(!w.try_load<std::uint32_t>(0x8000'0000, r), "中间普通内存应回落 RAM");
        check(!w.in_range(0x8000'0000), "中间普通内存不该算窗口");
        check(z.loads == 1 && t.loads == 2, "中间访问不应触碰两端设备");
        check(w.try_store<std::uint64_t>(last, 1u, e) && e != nullptr,
              "顶端窗口内跨界的宽访问应报访存失败");

        // 窗口判定在地址空间判界之前：设备可以放在 RAM 上界之外
        using edge_mem = vram::base<vram::no_protect, windows_edge>;
        edge_mem m{0x9000'0000};
        m.set_window(z);
        m.set_window(t);
        auto lr = m.load<std::uint32_t>(top + 0x30);
        check(!lr.err && lr.value == 0xE0u + 0x30u, "窗口在 RAM 上界之外也应命中设备");
        check(!m.store<std::uint32_t>(0x4000'0000, 1u), "中间地址照走 RAM 写");
        lr = m.load<std::uint32_t>(0x4000'0000);
        check(!lr.err && lr.value == 1u, "中间地址照走 RAM 读");
    }

    void through_memory() {
        using mem_t = vram::base<vram::no_protect, windows>;
        mem_t  mem{0x5000'0000};
        dev_a  a;
        dev_b  b;
        mem.set_window(a);
        mem.set_window(b);

        auto lr = mem.load<std::uint32_t>(dev_a::base_addr + 8);
        check(!lr.err && lr.value == 0xA0u + 8u, "存储层应把窗口内的读转给第一台");
        lr = mem.load<std::uint32_t>(dev_b::base_addr + 8);
        check(!lr.err && lr.value == 0xB0u + 8u, "存储层应把窗口内的读转给第二台");

        check(!mem.store<std::uint32_t>(dev_b::base_addr + 0x50, 0xC0DEu),
              "存储层应把窗口内的写转给第二台");
        check(b.last_val == 0xC0DEu, "第二台应收下存储层转发的写");

        // 取指不分发：设备窗口里没有代码，读回来的是 RAM 的零
        const unsigned before = a.loads;
        auto           ir     = mem.fetch<std::uint32_t>(dev_a::base_addr);
        check(!ir.err && ir.value == 0, "取指不应分发到设备窗口");
        check(a.loads == before, "取指时设备不应收到请求");

        // 落在窗口里但访问不合法（未对齐）：不能拆成两次设备访问，报访存失败
        check(mem.store<std::uint64_t>(dev_a::base_addr + 1, 1u) != nullptr,
              "窗口内未对齐的宽访问应报访存失败");

        // 不命中窗口就照走 RAM
        constexpr std::uint64_t ram = 0x4000'0000;
        check(!mem.store<std::uint32_t>(ram, 0xDEAD'BEEFu), "RAM 写应正常");
        lr = mem.load<std::uint32_t>(ram);
        check(!lr.err && lr.value == 0xDEAD'BEEFu, "RAM 读应拿回写值");
    }

    static_assert(!has_layout<vram::base<vram::no_protect, windows>>,
                  "布局是门面的对外接口，存储层不重复暴露");

} // namespace

int main() {
    std::printf("[window] 多窗口探测与存储层转发\n");
    probe();
    sorted_probe();
    edge_probe();
    through_memory();
    if (failures != 0) {
        std::printf("window  %d 项失败\n", failures);
        return 1;
    }
    std::printf("window  全部通过（0 项失败）\n");
    return 0;
}
