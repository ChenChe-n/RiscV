// JIT 代码段分配器验收：64B 起 2 倍大小类、页对齐段基址与槽位、RW/RX 别名、
// 空闲槽复用、扩容搬迁复制、跨大小类独立段。
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/cache/allocator.hpp"

#include "framework/framework.hpp"

namespace {
    using cvm2test::check;
    using cvm2::jit::jit_code_allocator;

    std::uintptr_t addr_of(const void* p) {
        return reinterpret_cast<std::uintptr_t>(p);
    }
} // namespace

CVMT_CASE(jit_allocator_size_classes_and_alignment) {
    jit_code_allocator a;
    check(a.arena_bytes() != 0, "平台绑定应给出 arena 预留字节数");
    struct case_t { std::size_t req; std::size_t cap; };
    const case_t cases[] = {{1, 64}, {64, 64}, {65, 128}, {128, 128}, {129, 256},
                            {512, 512}, {513, 1024}, {1024, 1024}, {1025, 2048},
                            {3000, 4096}, {4097, 8192}, {9000, 16384}};
    std::size_t next_new_capacity = 64;
    for (const auto& c : cases) {
        auto s = a.allocate(c.req);
        check(s.valid(), "合法请求应分配成功");
        check(s.capacity == c.cap, "大小类应为 64B 起步的 2 倍最小可用类");
        // 不超过一页的类按类大小自然对齐；超过一页的类按宿主页对齐
        const std::size_t align = s.capacity < 4096 ? s.capacity : 4096;
        check(addr_of(s.rw) % align == 0, "槽位地址应按 min(大小类, 宿主页) 对齐");
        if (c.cap == next_new_capacity) {
            // 每个大小类的首个槽位于该段偏移 0；段基址由平台映射保证页对齐
            check(addr_of(s.rw) % 4096 == 0 || c.cap >= 4096, "段基址应按页对齐");
            next_new_capacity <<= 1;
        }
        a.release(s);
    }
    // 测试过的大小类：64,128,256,512,1024,2048,4096,8192,16384
    check(a.arena_count() == 9, "每个大小类应有独立的 arena 段");
}

CVMT_CASE(jit_allocator_dual_mapping_and_execute) {
    jit_code_allocator a;
    auto s = a.allocate(64);
    check(s.valid(), "64B 槽应分配成功");
    // 通过 RW 别名写入，经 RX 别名执行（x86-64: mov eax,42; ret）
#if defined(__x86_64__) || defined(_M_X64)
    const unsigned char code[] = {0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3};
    std::memcpy(s.rw, code, sizeof code);
    a.flush(s, sizeof code);
    auto fn = reinterpret_cast<int (*)()>(s.rx);
    check(fn() == 42, "RW 别名写入的代码应能在 RX 别名执行并返回 42");
#else
    const unsigned char pattern[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    std::memcpy(s.rw, pattern, sizeof pattern);
    a.flush(s, sizeof pattern);
    check(std::memcmp(s.rx, pattern, sizeof pattern) == 0, "两个别名应看到同一份字节");
#endif
    a.release(s);
}

CVMT_CASE(jit_allocator_free_list_and_relocate) {
    jit_code_allocator a;
    auto first = a.allocate(64);
    check(first.valid(), "首次分配成功");
    for (std::size_t i = 0; i < first.capacity; ++i)
        first.rw[i] = static_cast<std::byte>(i);
    const auto first_rw = first.rw;
    a.release(first);
    auto reused = a.allocate(64);
    check(reused.rw == first_rw, "释放后的槽应被空闲表复用");
    check(std::memcmp(reused.rx, reused.rw, 64) == 0, "别名视图内容一致");

    // 用旧槽内容做扩容复制
    auto old = a.allocate(64);
    for (std::size_t i = 0; i < 64; ++i)
        old.rw[i] = static_cast<std::byte>(0xA0 + (i & 15));
    const auto old_rw = old.rw;
    auto grown = a.relocate(old, 128);
    check(grown.valid() && grown.capacity == 128, "搬迁应升到下一个大小类");
    check(grown.rw != old_rw, "搬迁应使用新地址");
    for (std::size_t i = 0; i < 64; ++i)
        check(grown.rw[i] == static_cast<std::byte>(0xA0 + (i & 15)), "搬迁应复制旧机器码");
    auto recycled = a.allocate(64);
    check(recycled.rw == old_rw, "搬迁后旧槽应回到空闲表");
    a.release(reused);
    a.release(grown);
    a.release(recycled);
}

CVMT_CASE(jit_allocator_double_release_keeps_reuse_accounting) {
    jit_code_allocator a;
    auto first = a.allocate(64);
    check(first.valid() && a.allocated_slots() == 1, "allocation increments live-slot count");
    const auto first_rw = first.rw;
    a.release(first);
    check(a.allocated_slots() == 0, "first release decrements live-slot count");
    a.release(first);
    check(a.allocated_slots() == 0, "duplicate release is ignored");
    auto reused = a.allocate(64);
    check(reused.rw == first_rw, "released slot remains reusable after duplicate release");
    check(a.allocated_slots() == 1, "reuse restores live-slot count exactly once");
    a.release(reused);
    check(a.allocated_slots() == 0, "reused slot can be released normally");
}

CVMT_CASE(jit_allocator_growth_across_multiple_classes) {
    jit_code_allocator a;
    auto s = a.allocate(100);
    check(s.valid() && s.capacity == 128, "初始 128B 槽");
    for (std::size_t i = 0; i < 128; ++i)
        s.rw[i] = static_cast<std::byte>(i);
    auto next = a.relocate(s, 300);
    check(next.valid() && next.capacity == 512, "300B 应升到 512B 大小类");
    for (std::size_t i = 0; i < 128; ++i)
        check(next.rw[i] == static_cast<std::byte>(i), "跨类搬迁保留旧内容");
    auto bigger = a.relocate(next, 9000);
    check(bigger.valid() && bigger.capacity == 16384, "无上限大小类应继续倍增");
    for (std::size_t i = 0; i < 128; ++i)
        check(bigger.rw[i] == static_cast<std::byte>(i), "二次搬迁保留前缀");
    a.release(bigger);
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
