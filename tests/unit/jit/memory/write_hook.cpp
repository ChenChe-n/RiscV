// 写失效回调：登记表语义、成功写路径的通知、失败写不通知，以及
// 普通数据写不改进 TLB 版本（只有映射/上下文/栅栏/PMP 变化才改进）。

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/memory/write_hook.hpp"
#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2test::check_eq;

    namespace isa = cvm2::isa;

    struct observed_write {
        std::uint64_t pa;
        std::uint64_t len;
    };

    struct recorder {
        std::vector<observed_write> events;

        void clear() noexcept {
            events.clear();
        }

        static void hook(void* ctx, std::uint64_t pa, std::uint64_t len) {
            static_cast<recorder*>(ctx)->events.push_back({pa, len});
        }
    };

    void ignore_write(void*, std::uint64_t, std::uint64_t) noexcept {}

    /// 用例结束时保证注销，即使中途 check 失败抛出
    struct scoped_hook {
        int slot = -1;

        scoped_hook(void* ctx, cvm2::jit::write_hook_fn fn) noexcept
            : slot(cvm2::jit::register_write_hook(ctx, fn)) {}
        ~scoped_hook() {
            cvm2::jit::unregister_write_hook(slot);
        }
        scoped_hook(const scoped_hook&)            = delete;
        scoped_hook& operator=(const scoped_hook&) = delete;
    };

    struct scoped_filtered_hook {
        int slot = -1;

        scoped_filtered_hook(void* ctx, cvm2::jit::write_hook_fn fn,
                             const void* source_id) noexcept
            : slot(cvm2::jit::register_write_hook_filtered(ctx, fn, source_id)) {}
        ~scoped_filtered_hook() {
            cvm2::jit::unregister_write_hook(slot);
        }
        scoped_filtered_hook(const scoped_filtered_hook&)            = delete;
        scoped_filtered_hook& operator=(const scoped_filtered_hook&) = delete;
    };

    void check_single(const recorder& rec, std::uint64_t pa, std::uint64_t len,
                      const std::string& what) {
        check(rec.events.size() == 1, what + "：应恰好通知一次");
        check_eq(rec.events[0].pa, pa, what + "：物理地址");
        check_eq(rec.events[0].len, len, what + "：长度");
    }

    // ---------------------------------------------------------------- 登记表

    CVMT_CASE(jit_write_hook_registry) {
        const std::size_t baseline = cvm2::jit::active_write_hooks();
        check_eq(baseline, std::size_t{0}, "二进制开始时没有监听者");

        int slots[8]{};
        for (int i = 0; i < 8; ++i) {
            slots[i] = cvm2::jit::register_write_hook(nullptr, &ignore_write);
            check(slots[i] >= 0 && slots[i] < 8, "register 返回 0..7 的槽号");
            for (int j = 0; j < i; ++j)
                check(slots[i] != slots[j], "已分配的槽号互不相同");
            check_eq(cvm2::jit::active_write_hooks(), baseline + static_cast<std::size_t>(i) + 1,
                     "有效监听者计数随登记增加");
        }
        check(cvm2::jit::register_write_hook(nullptr, &ignore_write) == -1, "第 9 个登记返回 -1");
        check(cvm2::jit::register_write_hook(nullptr, nullptr) == -1, "空回调被拒绝");
        check_eq(cvm2::jit::active_write_hooks(), baseline + 8, "表满时计数不变");

        cvm2::jit::unregister_write_hook(-1);
        cvm2::jit::unregister_write_hook(8);
        cvm2::jit::unregister_write_hook(1'000'000);
        check_eq(cvm2::jit::active_write_hooks(), baseline + 8, "越界注销是无害的空操作");

        cvm2::jit::unregister_write_hook(slots[3]);
        check_eq(cvm2::jit::active_write_hooks(), baseline + 7, "注销后计数下降");
        cvm2::jit::unregister_write_hook(slots[3]);
        check_eq(cvm2::jit::active_write_hooks(), baseline + 7, "重复注销是无害的空操作");

        int       ctx_value = 0;
        const int reused    = cvm2::jit::register_write_hook(&ctx_value, &ignore_write);
        check(reused >= 0 && reused < 8, "空出的槽位可以再次登记");
        check_eq(cvm2::jit::active_write_hooks(), baseline + 8, "重新登记后表再次满");

        // 全部还回去
        for (const int s : slots)
            cvm2::jit::unregister_write_hook(s);
        cvm2::jit::unregister_write_hook(reused);
        check_eq(cvm2::jit::active_write_hooks(), baseline, "全部注销后回到基线");

        // 空表下的通知是安全的空操作
        cvm2::jit::notify_write(0x1234, 8);
    }

    CVMT_CASE(jit_write_hook_notify) {
        recorder a;
        recorder b;
        const std::size_t baseline = cvm2::jit::active_write_hooks();

        const int slot_a = cvm2::jit::register_write_hook(&a, &recorder::hook);
        const int slot_b = cvm2::jit::register_write_hook(&b, &recorder::hook);
        check(slot_a >= 0 && slot_b >= 0, "两个监听者登记成功");
        check_eq(cvm2::jit::active_write_hooks(), baseline + 2, "计数加二");

        cvm2::jit::notify_write(0x1234, 5);
        check_single(a, 0x1234, 5, "第一个监听者拿到原始 pa/len");
        check_single(b, 0x1234, 5, "第二个监听者拿到原始 pa/len");

        a.clear();
        b.clear();
        cvm2::jit::notify_write(0x2000, 0);
        cvm2::jit::notify_write(0, 0);
        check(a.events.empty() && b.events.empty(), "零长度写不通知");

        // 物理地址 0 是合法地址，零长度才是空范围
        cvm2::jit::notify_write(0, 8);
        check_single(a, 0, 8, "pa 为 0 的写照常通知");
        check_single(b, 0, 8, "pa 为 0 的写照常通知（第二个）");

        a.clear();
        b.clear();
        cvm2::jit::notify_write(0xffff'ffff'ffff'fff0ull, 0x10);
        check_single(a, 0xffff'ffff'ffff'fff0ull, 0x10, "高地址范围原样传递");

        a.clear();
        b.clear();
        cvm2::jit::unregister_write_hook(slot_a);
        cvm2::jit::notify_write(0x3000, 4);
        check(a.events.empty(), "注销后的监听者不再收到通知");
        check_single(b, 0x3000, 4, "其余监听者仍收到通知");

        b.clear();
        cvm2::jit::unregister_write_hook(slot_b);
        cvm2::jit::notify_write(0x3000, 4);
        check(b.events.empty(), "最后一个监听者注销后通知为空操作");
        check_eq(cvm2::jit::active_write_hooks(), baseline, "计数回到基线");
    }

    CVMT_CASE(jit_write_hook_source_filter) {
        using mem_t = cvm2::memory<isa::rv32i>;

        mem_t a_mem{0x20000};
        mem_t b_mem{0x20000};
        const void* const a_source = a_mem.jit_source_id();
        const void* const b_source = b_mem.jit_source_id();
        check(a_source != nullptr && b_source != nullptr, "每个存储实例都有非空的来源标识");
        check(a_source != b_source, "不同存储实例的来源标识不同");

        recorder a_rec;
        recorder b_rec;
        recorder all_rec;
        recorder null_filtered;
        const std::size_t baseline = cvm2::jit::active_write_hooks();
        {
            scoped_filtered_hook hook_a{&a_rec, &recorder::hook, a_source};
            scoped_filtered_hook hook_b{&b_rec, &recorder::hook, b_source};
            scoped_hook           hook_all{&all_rec, &recorder::hook};
            scoped_filtered_hook  hook_null{&null_filtered, &recorder::hook, nullptr};
            check(hook_a.slot >= 0 && hook_b.slot >= 0 && hook_all.slot >= 0 &&
                      hook_null.slot >= 0,
                  "四个监听者登记成功");
            check_eq(cvm2::jit::active_write_hooks(), baseline + 4, "计数加四");

            // 来源 A 的通知：绑定 A 的与广播型收到，绑定 B 的收不到
            cvm2::jit::notify_write_from(a_source, 0x100, 4);
            check_single(a_rec, 0x100, 4, "来源 A 的通知发给绑定 A 的监听者");
            check(b_rec.events.empty(), "来源 A 的通知不发给绑定 B 的监听者");
            check_single(all_rec, 0x100, 4, "广播监听者收到来源 A 的通知");
            check_single(null_filtered, 0x100, 4, "来源为空登记等价于广播监听者");

            a_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            cvm2::jit::notify_write_from(b_source, 0x200, 8);
            check(a_rec.events.empty(), "来源 B 的通知不发给绑定 A 的监听者");
            check_single(b_rec, 0x200, 8, "来源 B 的通知发给绑定 B 的监听者");
            check_single(all_rec, 0x200, 8, "广播监听者收到来源 B 的通知");
            check_single(null_filtered, 0x200, 8, "来源为空登记收到来源 B 的通知");

            // 来源未知的通知是广播：所有监听者都收到（保守策略）
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            cvm2::jit::notify_write_from(nullptr, 0x300, 2);
            check_single(a_rec, 0x300, 2, "来源未知的通知广播给绑定 A 的监听者");
            check_single(b_rec, 0x300, 2, "来源未知的通知广播给绑定 B 的监听者");
            check_single(all_rec, 0x300, 2, "来源未知的通知广播给广播监听者");
            check_single(null_filtered, 0x300, 2, "来源未知的通知广播给来源为空登记");

            // notify_write 就是来源未知的广播
            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            cvm2::jit::notify_write(0x400, 1);
            check_single(a_rec, 0x400, 1, "notify_write 广播给绑定 A 的监听者");
            check_single(b_rec, 0x400, 1, "notify_write 广播给绑定 B 的监听者");
            check_single(all_rec, 0x400, 1, "notify_write 广播给广播监听者");
            check_single(null_filtered, 0x400, 1, "notify_write 广播给来源为空登记");

            // 真实写路径：各内存实例的通知只带自己的来源标识
            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            check(!a_mem.store<std::uint32_t>(0x1000, 1), "A 的类型化写成功");
            check_single(a_rec, 0x1000, sizeof(std::uint32_t), "A 的写通知绑定 A 的监听者");
            check(b_rec.events.empty(), "A 的写不通知绑定 B 的监听者");
            check_single(all_rec, 0x1000, sizeof(std::uint32_t), "A 的写通知广播监听者");
            check_single(null_filtered, 0x1000, sizeof(std::uint32_t), "A 的写通知来源为空登记");

            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            check(!b_mem.store<std::uint32_t>(0x2000, 2), "B 的类型化写成功");
            check(a_rec.events.empty(), "B 的写不通知绑定 A 的监听者");
            check_single(b_rec, 0x2000, sizeof(std::uint32_t), "B 的写通知绑定 B 的监听者");
            check_single(all_rec, 0x2000, sizeof(std::uint32_t), "B 的写通知广播监听者");

            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            const std::uint8_t bytes[3] = {1, 2, 3};
            check(!a_mem.write(0x3000, bytes, sizeof(bytes)), "A 的 bulk write 成功");
            check_single(a_rec, 0x3000, sizeof(bytes), "A 的 bulk write 通知绑定 A 的监听者");
            check(b_rec.events.empty(), "A 的 bulk write 不通知绑定 B 的监听者");

            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            check(!b_mem.store_phys<std::uint16_t>(0x4000, 7), "B 的 store_phys 成功");
            check(a_rec.events.empty(), "B 的 store_phys 不通知绑定 A 的监听者");
            check_single(b_rec, 0x4000, sizeof(std::uint16_t), "B 的 store_phys 通知绑定 B 的监听者");

            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            std::vector<std::byte> buffer(4096);
            check(!a_mem.map_borrowed(0x8000, buffer.data(), buffer.size(), false),
                  "A 的 map_borrowed 成功");
            check_single(a_rec, 0x8000, buffer.size(), "A 的 map_borrowed 通知绑定 A 的监听者");
            check(b_rec.events.empty(), "A 的 map_borrowed 不通知绑定 B 的监听者");

            // 失败的写谁都不通知，失败也不受影响于来源
            a_rec.clear();
            b_rec.clear();
            all_rec.clear();
            null_filtered.clear();
            check(a_mem.store<std::uint32_t>(0x20000, 1) != nullptr, "A 的越界写失败");
            check(a_rec.events.empty() && b_rec.events.empty() && all_rec.events.empty() &&
                      null_filtered.events.empty(),
                  "失败的写不通知任何监听者");
        }
        check_eq(cvm2::jit::active_write_hooks(), baseline, "RAII 注销后回到基线");
        // 注销后带来源的通知仍是安全的空操作
        cvm2::jit::notify_write_from(a_source, 0x100, 4);
        cvm2::jit::notify_write_from(b_source, 0x100, 4);
        cvm2::jit::notify_write_from(nullptr, 0x100, 4);
    }

    // ---------------------------------------------------------------- 裸模式写路径

    CVMT_CASE(jit_write_hook_bare_store) {
        using mem_t = cvm2::memory<isa::rv32i>;

        mem_t mem{0x20000};
        // 映射读只读页与可写页：有些失败必须在真实页登记上验证
        std::vector<std::byte> readonly_page(4096);
        std::vector<std::byte> rw_page(4096);
        check(!mem.map_borrowed(0x8000, readonly_page.data(), readonly_page.size(), true),
              "map 读只读块页");
        check(!mem.map_borrowed(0x9000, rw_page.data(), rw_page.size(), false),
              "map 可写块页");

        recorder rec;
        {
            scoped_hook hook{&rec, &recorder::hook};
            check_eq(cvm2::jit::active_write_hooks(), std::size_t{1}, "一个监听者生效");
            const std::uint64_t version = mem.jit_version();

            // 裸模式类型化写：物理地址就是 VA，长度是 sizeof(T)
            check(!mem.store<std::uint32_t>(0x2000, 0x1122'3344), "裸模式类型化写成功");
            check_single(rec, 0x2000, sizeof(std::uint32_t), "裸模式写通知物理地址与宽度");
            check_eq(mem.load<std::uint32_t>(0x2000).value, 0x1122'3344u, "写后读回");
            check_eq(mem.jit_version(), version, "普通数据写不改进 jit_version");

            // pa = 0 也是合法页
            rec.clear();
            check(!mem.store<std::uint8_t>(0, 0x5A), "物理页 0 的写成功");
            check_single(rec, 0, 1, "物理地址 0 的写通知");
            check_eq(mem.jit_version(), version, "普通数据写不改进 jit_version（第二次）");

            // 越界失败：不得通知
            rec.clear();
            check(mem.store<std::uint32_t>(0x20000, 1) != nullptr, "越界类型化写报错");
            check(rec.events.empty(), "越界的类型化写不通知");
            check_eq(mem.jit_version(), version, "失败的写不改进 jit_version");

            rec.clear();
            check(mem.store<std::uint64_t>(0x1FFFC, 1) != nullptr, "跨越上界的类型化写报错");
            check(rec.events.empty(), "跨越上界的类型化写不通知");

            // 只读块页上的失败：不得通知
            rec.clear();
            check(mem.store<std::uint32_t>(0x8000, 1) != nullptr, "写只读块页失败");
            check(rec.events.empty(), "写只读块页失败不通知");

            // 裸模式跨页类型化写：物理地址在裸模式下连续，按一个范围通知
            rec.clear();
            check(!mem.store<std::uint32_t>(0x0FFE, 0xAABB'CCDD), "裸模式跨页类型化写成功");
            check_single(rec, 0x0FFE, sizeof(std::uint32_t), "裸模式跨页写通知连续物理范围");
            check_eq(mem.load<std::uint32_t>(0x0FFE).value, 0xAABB'CCDDu, "跨页写读回");

            // 物理视图单值写
            rec.clear();
            check(!mem.store_phys<std::uint16_t>(0x4002, 0xBEEF), "store_phys 成功");
            check_single(rec, 0x4002, sizeof(std::uint16_t), "store_phys 通知物理地址与宽度");
            rec.clear();
            check(mem.store_phys<std::uint32_t>(0x20000, 1) != nullptr, "越界 store_phys 报错");
            check(rec.events.empty(), "越界 store_phys 不通知");
            rec.clear();
            check(mem.store_phys<std::uint32_t>(0x8000, 1) != nullptr, "写只读块页的 store_phys 报错");
            check(rec.events.empty(), "只读 store_phys 失败不通知");
            check_eq(mem.jit_version(), version, "store_phys 不改进 jit_version");

            // 宿主块写：成功按一个物理范围通知
            const std::uint8_t bytes[5] = {1, 2, 3, 4, 5};
            rec.clear();
            const std::uint64_t before_public_write = mem.jit_version();
            check(!mem.write(0x3000, bytes, sizeof(bytes)), "write 成功");
            check_single(rec, 0x3000, sizeof(bytes), "write 通知整段物理范围");
            check_eq(mem.jit_version(), before_public_write,
                     "普通 public write 不推进 JIT 代数");
            std::uint8_t readback[5]{};
            check(!mem.read(0x3000, readback, sizeof(readback)), "write 后读回成功");
            check(std::memcmp(readback, bytes, sizeof(bytes)) == 0, "write 数据可见");

            // DMA 与 public data write 使用相同的失效语义。
            rec.clear();
            const std::uint64_t before_dma_write = mem.jit_version();
            check(!mem.write_dma(0x3100, bytes, sizeof(bytes)), "write_dma 成功");
            check_single(rec, 0x3100, sizeof(bytes), "write_dma 通知整段物理范围");
            check_eq(mem.jit_version(), before_dma_write, "write_dma 不推进 JIT 代数");
            std::memset(readback, 0, sizeof(readback));
            check(!mem.read(0x3100, readback, sizeof(readback)), "write_dma 后读回成功");
            check(std::memcmp(readback, bytes, sizeof(bytes)) == 0, "write_dma 数据可见");

            rec.clear();
            check(mem.write(0x1FFFC, bytes, 8) != nullptr, "越过上界的 write 报错");
            check(rec.events.empty(), "越界 write 不通知");
            rec.clear();
            check(mem.write(0x8000, bytes, sizeof(bytes)) != nullptr, "写只读块页的 write 报错");
            check(rec.events.empty(), "只读块页上失败的 write 不通知");

            // map_borrowed 成功本身按被覆盖范围通知（新缓冲可能已有内容）
            rec.clear();
            check(!mem.map_borrowed(0xA000, rw_page.data(), rw_page.size(), false),
                  "map_borrowed 成功");
            check_single(rec, 0xA000, rw_page.size(), "map_borrowed 通知被覆盖范围");
            rec.clear();
            check(mem.map_borrowed(0x1F000, rw_page.data(), 0x2000, false) != nullptr,
                  "越过上界的 map_borrowed 报错");
            check(rec.events.empty(), "失败的 map_borrowed 不通知");

            // 通过块页的写路径：映射是可写页
            rec.clear();
            check(!mem.store<std::uint32_t>(0x9124, 0xA1B2'C3D4), "写可写块页成功");
            check_single(rec, 0x9124, sizeof(std::uint32_t), "块页写通知物理地址与宽度");
            std::uint32_t host_value = 0;
            std::memcpy(&host_value, rw_page.data() + 0x124, sizeof(host_value));
            check_eq(host_value, 0xA1B2'C3D4u, "写真的落到块映射宿主缓冲");

            rec.clear();
            check(!mem.write(0x9000, bytes, sizeof(bytes)), "块页宿主写成功");
            check_single(rec, 0x9000, sizeof(bytes), "块页 write 通知物理范围");

            // 块映射直接改变页指针：版本必须改变；unmap 不写内存所以不通知
            rec.clear();
            const std::uint64_t before_unmap = mem.jit_version();
            check(!mem.unmap(0x9000, rw_page.size()), "unmap 成功");
            check(rec.events.empty(), "unmap 不通知（没有写内存）");
            check(mem.jit_version() != before_unmap, "unmap 改进 jit_version");

            rec.clear();
            const std::uint64_t before_mapping_write = mem.jit_version();
            check(!mem.write_mapping(0x3200, bytes, sizeof(bytes)), "write_mapping 成功");
            check_single(rec, 0x3200, sizeof(bytes), "write_mapping 仍通知代码写范围");
            check(mem.jit_version() != before_mapping_write,
                  "write_mapping 推进翻译/JIT 代数");
            const std::uint64_t before_failed_mapping_write = mem.jit_version();
            check(mem.write_mapping(0x1FFFC, bytes, 8) != nullptr,
                  "越界 write_mapping 报错");
            check(mem.jit_version() != before_failed_mapping_write,
                  "失败 write_mapping 仍按旧契约保守失效");
        }
        check_eq(cvm2::jit::active_write_hooks(), std::size_t{0}, "RAII 注销后回到基线");

        // 没有监听者时写路径仍然正常
        check(!mem.store<std::uint32_t>(0xC000, 7), "注销后写仍然成功");
        check_eq(mem.load<std::uint32_t>(0xC000).value, 7u, "注销后写读回");
        check(mem.jit_version() != 0, "版本号不是常数零");
    }

    // ---------------------------------------------------------------- Sv39 翻译后的写

    namespace {
        constexpr std::uint64_t pte_v = 1;
        constexpr std::uint64_t pte_r = 2;
        constexpr std::uint64_t pte_w = 4;
        constexpr std::uint64_t pte_a = 0x40;
        constexpr std::uint64_t pte_d = 0x80;

        std::uint64_t leaf_pte(std::uint64_t pa, std::uint64_t flags) {
            return ((pa >> 12) << 10) | flags;
        }
        std::uint64_t table_pte(std::uint64_t pa) {
            return ((pa >> 12) << 10) | pte_v;
        }

        /// root=0x1000, L1=0x2000, L0=0x3000；VA 0x0000、0x1000、0x2000、0x3000 各有叶子
        template <class Mem>
        void install_sv39_tables(Mem& mem) {
            mem.template store_phys<std::uint64_t>(0x1000 + 0 * 8, table_pte(0x2000));
            mem.template store_phys<std::uint64_t>(0x2000 + 0 * 8, table_pte(0x3000));
            // VA 0x0000 -> PA 0x7000（可写），VA 0x1000 -> PA 0x5000（可写）
            // VA 0x2000 -> PA 0x6000（只读），VA 0x3000 -> PA 0x5000（可写别名）
            mem.template store_phys<std::uint64_t>(0x3000 + 0 * 8,
                                          leaf_pte(0x7000, pte_v | pte_r | pte_w | pte_a | pte_d));
            mem.template store_phys<std::uint64_t>(0x3000 + 1 * 8,
                                          leaf_pte(0x5000, pte_v | pte_r | pte_w | pte_a | pte_d));
            mem.template store_phys<std::uint64_t>(0x3000 + 2 * 8,
                                          leaf_pte(0x6000, pte_v | pte_r | pte_a | pte_d));
            mem.template store_phys<std::uint64_t>(0x3000 + 3 * 8,
                                          leaf_pte(0x5000, pte_v | pte_r | pte_w | pte_a | pte_d));
        }
    } // namespace

    CVMT_CASE(jit_write_hook_paged_store) {
        using mem_t = cvm2::memory<isa::rv64i, isa::sv39>;

        mem_t mem{0x20000};
        install_sv39_tables(mem);

        // 保护这里没有 mode_s 扩展，因此只看页表 U/S 与 R/W/X；叶子不带 U 位，S 模式可访
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | 1; // Sv39，root PPN = 1 (PA 0x1000)
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        mem.set_ctx(ctx);

        // 只读块页放在没有 PTE 的物理地址上，用来测 store_phys 的失败不通知
        std::vector<std::byte> readonly_page(4096);
        check(!mem.map_borrowed(0x8000, readonly_page.data(), readonly_page.size(), true),
              "map 只读块页");

        recorder rec;
        const std::uint64_t version = mem.jit_version();
        {
            scoped_hook hook{&rec, &recorder::hook};

            // 翻译后的写：通知的是物理地址而不是 VA
            check(!mem.store<std::uint32_t>(0x1000 + 0x10, 0x1122'3344), "Sv39 类型化写成功");
            check_single(rec, 0x5010, sizeof(std::uint32_t), "Sv39 写通知翻译后的物理地址");
            check_eq(mem.jit_version(), version, "分页普通写不改进 jit_version");
            check_eq(mem.load<std::uint32_t>(0x1010).value, 0x1122'3344u, "写后读回");

            // 别名 VA 0x3010 与 0x1010 指向同一物理页
            rec.clear();
            check(!mem.store<std::uint16_t>(0x3010, 0xBEEF), "别名写成功");
            check_single(rec, 0x5010, sizeof(std::uint16_t), "别名写同样报告物理地址");
            check_eq(mem.load<std::uint16_t>(0x1010).value, 0xBEEF, "别名写对第一个映射可见");

            // 只读叶子的类型化写失败：不得通知
            rec.clear();
            check(mem.store<std::uint32_t>(0x2000, 1) != nullptr, "写只读页表叶子报页故障");
            check(rec.events.empty(), "失败的页表写不通知");
            check_eq(mem.jit_version(), version, "失败的分页写不改进 jit_version");

            // 跨页写：两个物理片段分别通知
            // VA 0x0FFE..0x1001 -> PA 0x7FFE..0x7FFF 与 0x5000..0x5001
            rec.clear();
            check(!mem.store<std::uint32_t>(0x0FFE, 0xAABB'CCDD), "跨页 Sv39 写成功");
            check(rec.events.size() == 2, "跨页写通知两个物理片段");
            check_eq(rec.events[0].pa, std::uint64_t{0x7FFE}, "低片段物理地址");
            check_eq(rec.events[0].len, std::uint64_t{2}, "低片段长度");
            check_eq(rec.events[1].pa, std::uint64_t{0x5000}, "高片段物理地址");
            check_eq(rec.events[1].len, std::uint64_t{2}, "高片段长度");
            check_eq(mem.load<std::uint32_t>(0x0FFE).value, 0xAABB'CCDDu, "跨页写读回");

            // 部分失败的多字节写：前两字节已经落进可写页，后两字节撞只读页。
            // 按规格（部分失败不触发），整个操作不通知。
            rec.clear();
            check(mem.store<std::uint32_t>(0x1FFE, 0x0102'0304) != nullptr,
                  "跨入只读页的写报页故障");
            check(rec.events.empty(), "部分失败的多字节写不通知");

            // store_phys 成功/失败
            rec.clear();
            check(!mem.store_phys<std::uint64_t>(0x6800, 0x1234), "store_phys 成功");
            check_single(rec, 0x6800, sizeof(std::uint64_t), "store_phys 通知物理地址");
            rec.clear();
            check(mem.store_phys<std::uint32_t>(0x8000, 1) != nullptr, "只读块页上的 store_phys 报错");
            check(rec.events.empty(), "只读块页上失败的 store_phys 不通知");
            rec.clear();
            check(mem.store_phys<std::uint32_t>(0x20000, 1) != nullptr, "越界 store_phys 报错");
            check(rec.events.empty(), "越界 store_phys 不通知");
            check_eq(mem.jit_version(), version, "store_phys 不改进 jit_version");

            // 普通宿主 write 不改版本但成功按物理范围通知；只读块页上失败不通知。
            const std::uint8_t bytes[4] = {9, 8, 7, 6};
            rec.clear();
            const auto before_host_write = mem.jit_version();
            check(!mem.write(0x7000, bytes, sizeof(bytes)), "write 成功");
            check_single(rec, 0x7000, sizeof(bytes), "write 通知物理范围");
            check_eq(mem.jit_version(), before_host_write, "分页普通宿主写不推进版本");
            rec.clear();
            check(mem.write(0x8000, bytes, sizeof(bytes)) != nullptr, "只读块页上的 write 报错");
            check(rec.events.empty(), "只读块页上失败的 write 不通知");

            // Fence changes the global epoch; context changes select identity.
            const std::uint64_t before_bump = mem.jit_version();
            mem.bump_version();
            check(mem.jit_version() != before_bump, "bump_version 改进 jit_version");
            const std::uint64_t before_ctx = mem.jit_version();
            const auto context_before = mem.jit_context_id();
            ctx.mxr = !ctx.mxr;
            mem.set_ctx(ctx);
            check(mem.jit_context_id() != context_before,
                  "set_ctx permission change selects a distinct context ID");
            check_eq(mem.jit_version(), before_ctx,
                     "set_ctx permission change leaves the mapping epoch unchanged");
        }
        check_eq(cvm2::jit::active_write_hooks(), std::size_t{0}, "RAII 注销后回到基线");
    }

    CVMT_CASE(jit_write_hook_store_translation_uses_cached_phys) {
        using cpu_t = cvm2::vcpu<isa::rv64i, isa::a, isa::sv39, isa::dbg_translate>;
        using mem_t = cpu_t::memory_t;
        using debug_t = cvm2::detail::debug::state<isa::rv64i, isa::a, isa::sv39,
                                                   isa::dbg_translate>;
        mem_t mem{0x20000};
        debug_t debug{};
        mem.set_debug(&debug);
        install_sv39_tables(mem);
        cvm2::detail::memory::mmu_ctx ctx{};
        ctx.satp = (std::uint64_t{8} << 60) | 1;
        ctx.set_level(cvm2::mode_s, cvm2::mode_s);
        mem.set_ctx(ctx);

        check(!mem.store<std::uint32_t>(0x1010, 0), "warm first cached writable translation");
        check(mem.load<std::uint32_t>(0x1010).value == 0,
              "populate the interpreter translation cache for the atomic precheck");
        debug.translate.value = {};
        auto atomic = mem.atomic_phys_of(0x1010, sizeof(std::uint32_t));
        check(!atomic.err && atomic.pa == 0x5010,
              "cached atomic translation returns the permission-checked PA");
        check_eq(debug.translate.value.page_walks, std::uint64_t{0},
                 "atomic store precheck reuses the interpreter translation cache");

        cpu_t::regs_t regs{};
        cpu_t::vio_t io{};
        regs.x.st(5, 0x1010);
        // LR.D x6,(x5): rd=6, rs1=5, funct3=011, funct5=00010.
        constexpr std::uint32_t lr_d = (0x02u << 27) | (5u << 15) | (3u << 12) |
                                       (6u << 7) | 0x2Fu;
        debug.translate.value = {};
        check(!cvm2::detail::exec::execute(cpu_t::inst_map, regs, mem, io, lr_d),
              "LR.D executes through cached_phys_of");
        check(mem.resv().valid() && mem.resv().block() == 0x5010,
              "LR.D arms the reservation at the cached translated PA");
        check_eq(debug.translate.value.page_walks, std::uint64_t{0},
                 "LR.D uses the warmed interpreter translation entry");
        regs.x.st(7, 0x8877'6655'4433'2211ull);
        constexpr std::uint32_t sc_d = (0x03u << 27) | (7u << 20) | (5u << 15) |
                                       (3u << 12) | (8u << 7) | 0x2Fu;
        debug.translate.value = {};
        check(!cvm2::detail::exec::execute(cpu_t::inst_map, regs, mem, io, sc_d),
              "SC.D succeeds after cached LR.D");
        check(regs.x.ld(8) == 0 && mem.resv().idle(), "SC.D commits and clears the reservation");
        check_eq(debug.translate.value.page_walks, std::uint64_t{0},
                 "SC.D store-side permission precheck reuses the translation entry");

        recorder rec;
        {
            scoped_hook hook{&rec, &recorder::hook};
            debug.translate.value = {};
            mem.resv().arm(0x5010);
            check(!mem.store<std::uint32_t>(0x1010, 0xAABB'CCDD),
                  "active-hook store with an armed reservation succeeds");
            check(mem.resv().idle(), "active-hook store clears the reservation");
            check_single(rec, 0x5010, sizeof(std::uint32_t),
                         "active-hook store notifies its translated physical range");
            check_eq(debug.translate.value.page_walks, std::uint64_t{0},
                     "reservation and post-store JIT notifications add no page walks");
        }

        check(!mem.store<std::uint32_t>(0x0FFE, 0), "warm first page of a cross-page store");
        check(mem.load<std::uint16_t>(0x0FFE).value == 0,
              "populate the first cross-page translation");
        check(mem.load<std::uint16_t>(0x1000).value == 0,
              "populate the tail cross-page translation");
        debug.translate.value = {};
        check(!mem.store<std::uint32_t>(0x0FFE, 0x1122'3344),
              "cross-page store without hooks establishes the baseline walks");
        const auto baseline_walks = debug.translate.value.page_walks;
        rec.clear();
        debug.translate.value = {};
        {
            scoped_hook hook{&rec, &recorder::hook};
            check(!mem.store<std::uint32_t>(0x0FFE, 0x5566'7788),
                  "cross-page active-hook store succeeds");
            check(rec.events.size() == 2, "cross-page active-hook store sends two notifications");
            check_eq(rec.events[0].pa, std::uint64_t{0x7FFE}, "cross-page first PA preserved");
            check_eq(rec.events[0].len, std::uint64_t{2}, "cross-page first length preserved");
            check_eq(rec.events[1].pa, std::uint64_t{0x5000}, "cross-page tail PA preserved");
            check_eq(rec.events[1].len, std::uint64_t{2}, "cross-page tail length preserved");
            check_eq(debug.translate.value.page_walks, baseline_walks,
                     "write-hook translation adds no cross-page page walks");
        }
    }

    // ---------------------------------------------------------------- 版本号语义

    CVMT_CASE(jit_write_hook_version) {
        // 裸模式：普通数据写不改进版本；映射与显式 mapping write 才改进。
        cvm2::memory<isa::rv32i> mem{0x20000};
        const std::uint64_t v0 = mem.jit_version();
        check(!mem.store<std::uint32_t>(0x100, 1), "store 成功");
        check(!mem.store_phys<std::uint32_t>(0x200, 1), "store_phys 成功");
        check(mem.store<std::uint32_t>(0x20000, 1) != nullptr, "越界 store 失败");
        check(mem.store_phys<std::uint32_t>(0x20000, 1) != nullptr, "越界 store_phys 失败");
        check_eq(mem.jit_version(), v0, "普通写与失败的写都不改进 jit_version");

        std::vector<std::byte> page(4096);
        std::vector<std::byte> data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
        check(!mem.map_borrowed(0x4000, page.data(), page.size(), false), "map_borrowed 成功");
        check(mem.jit_version() != v0, "map_borrowed 改进 jit_version");
        const std::uint64_t v1 = mem.jit_version();
        check(!mem.write(0x100, data.data(), data.size()), "write 成功");
        check_eq(mem.jit_version(), v1, "普通宿主 write 不改进 jit_version");
        check(!mem.write_mapping(0x104, data.data(), data.size()), "write_mapping 成功");
        check(mem.jit_version() != v1, "显式宿主 mapping write 改进 jit_version");
        const std::uint64_t v2 = mem.jit_version();
        check(!mem.unmap(0x4000, page.size()), "unmap 成功");
        check(mem.jit_version() != v2, "unmap 改进 jit_version");

        // PMP 与特权级（裸模式 + 保护）
        cvm2::memory<isa::rv64i, isa::mode_s> guarded{0x20000};
        using pmp = cvm2::detail::memory::pmp_file;
        const std::uint64_t g0 = guarded.jit_version();
        guarded.pmp().set_addr(0, ~std::uint64_t{0});
        check(guarded.jit_version() != g0, "PMP 地址写改进 jit_version");
        const std::uint64_t g1 = guarded.jit_version();
        guarded.pmp().set_cfg(0, static_cast<std::uint8_t>(pmp::r | pmp::w | pmp::x | pmp::a_napot));
        check(guarded.jit_version() != g1, "PMP 配置写改进 jit_version");
        const std::uint64_t g2 = guarded.jit_version();
        const auto g2_context = guarded.jit_context_id();
        guarded.set_priv(cvm2::mode_s, cvm2::mode_s);
        check(guarded.jit_context_id() != g2_context,
              "特权级变化选择不同的 context ID");
        check_eq(guarded.jit_version(), g2,
                 "privilege identity changes do not conflate with mapping epoch");

        // 分页模式：上下文实际变化才改进版本（相同上下文 set_ctx 不重复失效）；bump_version 改进；普通写不改进
        cvm2::memory<isa::rv64i, isa::sv39> paged{0x20000};
        const std::uint64_t p0 = paged.jit_version();
        cvm2::detail::memory::mmu_ctx ctx{};
        paged.set_ctx(ctx);
        check_eq(paged.jit_version(), p0, "相同上下文的 set_ctx 不重复改进 jit_version");
        ctx.satp = 1; // 分页根页表/模式改变（即使未映射到可用地址，代数学仍须作废）
        paged.set_ctx(ctx);
        check(paged.jit_context_id() != 1,
              "satp change selects a distinct stable context ID");
        check_eq(paged.jit_version(), p0,
                 "satp context switch does not change global mapping epoch");
        const std::uint64_t p0s = paged.jit_version();
        const auto p0s_context = paged.jit_context_id();
        ctx.sum = true; // SUM 权限位变化同样影响访问权限
        paged.set_ctx(ctx);
        check(paged.jit_context_id() != p0s_context,
              "SUM change selects a distinct stable context ID");
        check_eq(paged.jit_version(), p0s,
                 "SUM context switch does not change global mapping epoch");
        const std::uint64_t p1 = paged.jit_version();
        paged.bump_version();
        check(paged.jit_version() != p1, "bump_version 改进 jit_version");
        const std::uint64_t p2 = paged.jit_version();
        check(!paged.store<std::uint32_t>(0x100, 1), "分页关闭时 store 成功");
        check_eq(paged.jit_version(), p2, "普通分页写不改进 jit_version");
        const std::uint64_t p3 = paged.jit_version();
        check(!paged.write(0x200, data.data(), data.size()), "分页配置 write 成功");
        check_eq(paged.jit_version(), p3, "分页普通宿主 write 不改进 jit_version");
        check(!paged.write_mapping(0x208, data.data(), data.size()), "分页 write_mapping 成功");
        check(paged.jit_version() != p3, "分页宿主 mapping write 改进 jit_version");
    }

    // ---------------------------------------------------------------- 设备窗口（MMIO）

    CVMT_CASE(jit_write_hook_device_window) {
        using mem_t = cvm2::memory<isa::rv32i, isa::vio_uart>;
        using bus_t = cvm2::detail::vio_of<isa::rv32i, isa::vio_uart>;

        bus_t machine;
        mem_t mem{0x2000'0000};
        mem.attach(machine);
        auto& uart = machine.get<isa::vio_uart>();

        constexpr std::uint64_t base = cvm2::uart::base_addr;
        // UART 窗口必须在 RAM 之外被 JIT 查询拒绝
        mem_t::jit_page_info info{};
        check(!mem.jit_query_page(base, info), "设备窗口不是 JIT 可直访 RAM 页");

        recorder rec;
        {
            scoped_hook hook{&rec, &recorder::hook};

            // 成功的 MMIO 字节写按设备物理地址通知。设备地址被 jit_ram_page 排除，
            // 代码缓存按物理范围匹配时不会把它当成 RAM 指令块。
            check(!mem.store<std::uint8_t>(base, 'A'), "MMIO THR 写成功");
            check(uart.output() == "A", "MMIO 写到达设备");
            check_single(rec, base, 1, "MMIO 写通知设备物理范围");

            // ns16550 只支持一字节宽：宽写失败，不得通知设备或监听者
            rec.clear();
            check(mem.store<std::uint32_t>(base, 1) != nullptr, "错误宽度的 MMIO 写失败");
            check(rec.events.empty(), "失败的 MMIO 写不通知");
            check(uart.output() == "A", "失败的 MMIO 写没有改变设备状态");

            rec.clear();
            check(mem.store_phys<std::uint32_t>(base, 1) != nullptr, "错误宽度的物理 MMIO 写失败");
            check(rec.events.empty(), "失败的物理 MMIO 写不通知");

            // 窗口之外的普通 RAM 写仍按 RAM 通知
            rec.clear();
            check(!mem.store_phys<std::uint32_t>(0x4000, 0x55), "RAM 写成功");
            check_single(rec, 0x4000, sizeof(std::uint32_t), "RAM store_phys 通知");
            rec.clear();
            check(!mem.store<std::uint32_t>(0x5000, 0x66), "RAM 类型化写成功");
            check_single(rec, 0x5000, sizeof(std::uint32_t), "RAM store 通知");
        }
        check_eq(cvm2::jit::active_write_hooks(), std::size_t{0}, "RAII 注销后回到基线");
    }
} // namespace

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
