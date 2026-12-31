// 原子扩展验收：保留语义与九条读改写的宽度、对齐。
//
// 保留集住在内存子系统里，所以「谁让它失效」可以用单个内存对象复现：
// 客户机写（含读改写与条件存储自身）与宿主写都算外部写，都让保留失效。
// 保留记的是物理地址，分页下的别名映射在内存子系统的验收里另测。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/amo.cpp

#include <cstdint>
#include <cstdio>
#include <utility>

#include "cvm2/cvm2.hpp"

#include "framework/framework.hpp"

#include "framework/framework.hpp"

namespace {

    using cvm2test::check;

    namespace ci  = cvm2::detail::exec;
    namespace enc = cvm2::detail::decode;
    namespace isa = cvm2::isa;

    using cpu32 = cvm2::vcpu<isa::rv32i, isa::a>;
    using cpu64 = cvm2::vcpu<isa::rv64i, isa::a>;
    using cpu64_noa = cvm2::vcpu<isa::rv64i>;
    using cpu64_za64rs = cvm2::vcpu<isa::rv64i, isa::a, isa::za64rs>;
    using mem32 = cpu32::memory_t;
    using mem64 = cpu64::memory_t;

    int fails = 0;


    constexpr std::uint64_t mem_size = 1u << 16;
    constexpr std::uint64_t base     = 0x1000; // AMO 的目标字
    constexpr std::uint64_t other    = 0x2000; // 另一个保留块

    /// opcode 0x2F：funct5 选操作、funct3 选宽度、aq/rl 在 [26:25]
    constexpr std::uint32_t amo_encode(std::uint32_t funct5,
                                       std::uint8_t  funct3,
                                       std::uint8_t  rd,
                                       std::uint8_t  rs1,
                                       std::uint8_t  rs2,
                                       bool          aq = false,
                                       bool          rl = false) {
        const auto funct7 = static_cast<std::uint8_t>((funct5 << 2) | (rl ? 2u : 0u) | (aq ? 1u : 0u));
        return enc::R::encode(0x2F, rd, funct3, rs1, rs2, funct7);
    }

    constexpr std::uint8_t w = 2; // funct3：.W
    constexpr std::uint8_t d = 3; // funct3：.D

    constexpr std::uint32_t f5_amoadd  = 0x00;
    constexpr std::uint32_t f5_amoswap = 0x01;
    constexpr std::uint32_t f5_lr      = 0x02;
    constexpr std::uint32_t f5_sc      = 0x03;
    constexpr std::uint32_t f5_amoxor  = 0x04;
    constexpr std::uint32_t f5_amoor   = 0x08;
    constexpr std::uint32_t f5_amoand  = 0x0C;
    constexpr std::uint32_t f5_amomin  = 0x10;
    constexpr std::uint32_t f5_amomax  = 0x14;
    constexpr std::uint32_t f5_amominu = 0x18;
    constexpr std::uint32_t f5_amomaxu = 0x1C;

    /// 执行一条指令；测试里都由返回值的类型判断结果
    template <class Cpu>
    cvm2::trap_ptr exec1(typename Cpu::regs_t& h, typename Cpu::memory_t& mem,
                        typename Cpu::vio_t& io, std::uint32_t inst) {
        return ci::execute(Cpu::inst_map, h, mem, io, inst);
    }

    constexpr std::uint32_t sw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return enc::S::encode(0x23, 2, rs1, rs2, imm);
    }

    /// 表达式是否返回了指定类型的陷入
    template <class E, class F>
    bool throws(F f) {
        const cvm2::trap_ptr t = f();
        return t && std::holds_alternative<E>(*t);
    }

    // ---------------------------------------------------------------- AMO

    /// 同一条 AMO 的旧值返回与新值落盘；宽度由 funct3 决定
    template <class Cpu>
    void amo_ops(typename Cpu::memory_t& mem, typename Cpu::vio_t& io, std::uint8_t width,
                 std::uint64_t want_mask, char tag) {
        using xr = decltype(std::declval<typename Cpu::regs_t&>().x.ld(0));
        struct Case {
            std::uint32_t funct5;
            std::uint64_t old;
            std::uint64_t rhs;
            std::uint64_t want;
            const char*   name;
        };
        // old = -3（有符号），rhs = 5：min/max 与 minu/maxu 结果因此不同
        constexpr Case cases[] = {
            {f5_amoadd, 0xFFFF'FFFD, 5, 2, "amoadd"},
            {f5_amoswap, 0xFFFF'FFFD, 5, 5, "amoswap"},
            {f5_amoxor, 0xFFFF'FFFD, 5, 0xFFFF'FFF8, "amoxor"},
            {f5_amoor, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amoor"},
            {f5_amoand, 0xFFFF'FFFD, 5, 5, "amoand"},
            {f5_amomin, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amomin"},
            {f5_amomax, 0xFFFF'FFFD, 5, 5, "amomax"},
            {f5_amominu, 0xFFFF'FFFD, 5, 5, "amominu"},
            {f5_amomaxu, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amomaxu"},
        };

        // .D 的初值要从 32 位有符号展开，否则 -3 在 64 位里成了 +4294967293
        const auto wide = [width](std::uint64_t v) {
            if (width != d)
                return v;
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
        };

        for (const auto& c : cases) {
            const std::uint64_t old = wide(c.old);
            const std::uint64_t want = wide(c.want);

            typename Cpu::regs_t h{};
            h.x.st(5, static_cast<xr>(base));
            h.x.st(6, static_cast<xr>(c.rhs));
            mem.template store<std::uint64_t>(base, 0); // 清掉另一宽度可能留下的高位
            if (width == d)
                mem.template store<std::uint64_t>(base, old);
            else
                mem.template store<std::uint32_t>(base, static_cast<std::uint32_t>(old));
            exec1<Cpu>(h, mem, io, amo_encode(c.funct5, width, 7, 5, 6));

            const std::uint64_t got = mem.template load<std::uint64_t>(base).value;
            const bool          old_ok = (static_cast<std::uint64_t>(h.x.ld(7)) & want_mask) ==
                                         (old & want_mask);
            const bool new_ok = (got & want_mask) == (want & want_mask);
            std::printf("%s  %s.%c  旧值 0x%llx、新值 0x%llx\n", old_ok && new_ok ? "OK  " : "FAIL",
                        c.name, tag, static_cast<unsigned long long>(h.x.ld(7) & static_cast<xr>(want_mask)),
                        static_cast<unsigned long long>(got & want_mask));
            if (!(old_ok && new_ok))
                ++fails;
        }

        // 64 位不回绕：只有 .D 才有意义
        if constexpr (sizeof(xr) == 8) {
            typename Cpu::regs_t h{};
            h.x.st(5, static_cast<xr>(base));
            h.x.st(6, 6);
            mem.template store<std::uint64_t>(base, 0x1'0000'0000ull);
            exec1<Cpu>(h, mem, io, amo_encode(f5_amoadd, d, 7, 5, 6));
            check(h.x.ld(7) == 0x1'0000'0000ull, "amoadd.d：rd 拿到完整 64 位旧值");
            check(mem.template load<std::uint64_t>(base).value == 0x1'0000'0006ull, "amoadd.d：64 位相加不回绕");

            h.x.st(6, 0xFFFF'FFFF'FFFF'FFFBull); // -5
            mem.template store<std::uint64_t>(base, 3);
            exec1<Cpu>(h, mem, io, amo_encode(f5_amomax, d, 7, 5, 6));
            check(mem.template load<std::uint64_t>(base).value == 3, "amomax.d：按 64 位有符号比较");
        }
    }

    // ---------------------------------------------------------------- LR / SC

    /// LR 取回值并登记保留；随后的 SC 成功，再一次 SC 失败（保留已解除）
    void lr_sc_basic(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 0x1234'5678);
        mem.template store<std::uint32_t>(base, 0xAABB'CCDD);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        check(h.x.ld(7) == 0xAABB'CCDD, "lr.w 取回原值");
        check(mem.resv().valid(), "lr.w 登记了保留");

        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
        check(h.x.ld(8) == 0, "sc.w 成功返回 0");
        check(mem.template load<std::uint32_t>(base).value == 0x1234'5678, "sc.w 写入了新值");
        check(!mem.resv().valid(), "sc.w 之后保留已解除");

        h.x.st(6, 0xDEAD'BEEF);
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 9, 5, 6));
        check(h.x.ld(9) == 1, "没有 lr 的 sc.w 失败返回 1");
        check(mem.template load<std::uint32_t>(base).value == 0x1234'5678, "失败的 sc.w 没有写入");
    }

    /// 保留以 8 字节块为粒度：同块内不同地址仍算命中，跨块即失败
    void sc_block_granularity(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(9, base + 4);
        h.x.st(6, 0x55);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 9, 6)); // base + 4：同一 8 B 块
        check(h.x.ld(8) == 0, "同块内的 sc.w 成功");

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        h.x.st(9, other);
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 9, 6));
        check(h.x.ld(8) == 1, "跨块的 sc.w 失败");
    }

    /// 客户机写落在保留块内 → 保留失效
    void store_invalidates(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 0xBAD);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h, mem, io, sw(6, 5, 0)); // 客户机写同一地址
        check(!mem.resv().valid(), "客户机写让保留失效");

        h.x.st(6, 0x99);
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
        check(h.x.ld(8) == 1, "写之后的 sc.w 失败");
    }

    /// 客户机写落在保留块之外 → 保留仍然有效
    void store_elsewhere_keeps(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(4, other);
        h.x.st(6, 0x77);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h, mem, io, sw(6, 4, 0));
        check(mem.resv().valid(), "块外写不影响保留");

        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
        check(h.x.ld(8) == 0, "块外写之后 sc.w 仍成功");
    }

    /// AMO 也是写：它同样让保留失效
    void amo_invalidates(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 1);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h, mem, io, amo_encode(f5_amoadd, w, 8, 5, 6));
        check(!mem.resv().valid(), "amo 让保留失效");

        h.x.st(6, 2);
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 9, 5, 6));
        check(h.x.ld(9) == 1, "amo 之后的 sc.w 失败");
    }

    /// 宿主装载镜像走 memory::write（物理视图）：它同样是「外部改了内存」，必须让保留失效，
    /// 否则宿主在 LR 之后补丁了数据，客户机的 SC 仍会成功并覆盖掉那次修改
    void host_write_invalidates(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 0x11);

        const std::uint32_t patch = 0x4242'4242;

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        mem.write(base, &patch, sizeof(patch));
        check(!mem.resv().valid(), "宿主写让保留失效");

        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
        check(h.x.ld(8) == 1, "宿主写之后的 sc.w 失败");
        check(mem.template load<std::uint32_t>(base).value == 0x4242'4242, "宿主写的内容没被 sc 覆盖");

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        mem.write(other, &patch, sizeof(patch));
        check(mem.resv().valid(), "块外的宿主写不影响保留");
    }

    /// 对齐要求：LR / SC / AMO 都抛 misaligned_access，普通 load/store 不管
    void alignment(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base + 2);
        h.x.st(6, 1);

        check(throws<cvm2::misaligned_access>(
                  [&] { return exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0)); }),
              "lr.w 未对齐抛 misaligned_access");
        check(throws<cvm2::misaligned_access>(
                  [&] { return exec1<cpu32>(h, mem, io, amo_encode(f5_amoadd, w, 7, 5, 6)); }),
              "amo* 未对齐抛 misaligned_access");

        const cvm2::trap_ptr plain = mem.template store<std::uint16_t>(base + 2, 0x1234);
        check(!plain, "普通 store 未对齐仍可执行");
    }

    /// .D 在 RV32 上不注册：funct3 = 3 那一格是空的
    void dword_illegal_on_rv32(mem32& mem, cvm2::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, base);
        check(throws<cvm2::illegal_instruction>(
                  [&] { return exec1<cpu32>(h, mem, io, amo_encode(f5_amoadd, d, 7, 5, 6)); }),
              "rv32 上的 amo*.d 抛 illegal_instruction");
    }

    /// RV64A 编码边界：所有保留 funct5 / funct3、LR 的 rs2 保留字段，以及 A 扩展门控
    void encoding_and_extension_gating(mem64& mem, cvm2::vio& io) {
        cpu64::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 1);
        mem.template store<std::uint64_t>(base, 0x1234);

        constexpr std::uint32_t valid_funct5[] = {
            f5_amoadd, f5_amoswap, f5_lr, f5_sc, f5_amoxor, f5_amoor,
            f5_amoand, f5_amomin, f5_amomax, f5_amominu, f5_amomaxu,
        };
        for (std::uint32_t funct5 = 0; funct5 < 32; ++funct5) {
            bool valid = false;
            for (const auto candidate : valid_funct5)
                valid = valid || funct5 == candidate;
            if (!valid) {
                check(throws<cvm2::illegal_instruction>([&] {
                          return exec1<cpu64>(h, mem, io, amo_encode(funct5, d, 7, 5, 6));
                      }),
                      "RV64A 保留 funct5 必须非法");
            }
        }
        for (std::uint8_t width = 0; width < 8; ++width) {
            if (width != w && width != d)
                check(throws<cvm2::illegal_instruction>([&] {
                          return exec1<cpu64>(h, mem, io, amo_encode(f5_amoadd, width, 7, 5, 6));
                      }),
                      "RV64A 保留 funct3 必须非法");
        }

        check(throws<cvm2::illegal_instruction>([&] {
                  return exec1<cpu64>(h, mem, io, amo_encode(f5_lr, d, 7, 5, 6));
              }),
              "LR.D 的 rs2 非零保留编码必须非法");

        cpu64_noa::regs_t no_a_regs{};
        cpu64_noa::memory_t no_a_mem{mem_size};
        no_a_regs.x.st(5, base);
        check(throws<cvm2::illegal_instruction>([&] {
                  return exec1<cpu64_noa>(no_a_regs, no_a_mem, io, amo_encode(f5_amoadd, d, 7, 5, 6));
              }),
              "未启用 A 扩展时 RV64 AMO.D 必须非法");
    }

    /// RV64 的 .W 结果（AMO 旧值与 LR 值）必须符号扩展到 XLEN
    void word_results_sign_extend(mem64& mem, cvm2::vio& io) {
        cpu64::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 1);
        mem.template store<std::uint32_t>(base, 0x8000'0000u);
        exec1<cpu64>(h, mem, io, amo_encode(f5_amoadd, w, 7, 5, 6));
        check(h.x.ld(7) == 0xFFFF'FFFF'8000'0000ull,
              "AMO.W 将高位为 1 的旧值符号扩展到 XLEN");
        check(mem.template load<std::uint32_t>(base).value == 0x8000'0001u,
              "AMO.W 仍按 32 位写回截断结果");

        exec1<cpu64>(h, mem, io, amo_encode(f5_lr, w, 8, 5, 0));
        check(h.x.ld(8) == 0xFFFF'FFFF'8000'0001ull,
              "LR.W 将高位为 1 的值符号扩展到 XLEN");
    }

    /// RV64 .D 的 LR / SC / AMO 都按 8 字节自然对齐检查
    void dword_alignment(mem64& mem, cvm2::vio& io) {
        cpu64::regs_t h{};
        h.x.st(5, base + 4);
        h.x.st(6, 1);
        check(throws<cvm2::misaligned_access>([&] {
                  return exec1<cpu64>(h, mem, io, amo_encode(f5_lr, d, 7, 5, 0));
              }),
              "LR.D 未对齐抛 misaligned_access");
        check(throws<cvm2::misaligned_access>([&] {
                  return exec1<cpu64>(h, mem, io, amo_encode(f5_sc, d, 7, 5, 6));
              }),
              "SC.D 未对齐抛 misaligned_access");
        check(throws<cvm2::misaligned_access>([&] {
                  return exec1<cpu64>(h, mem, io, amo_encode(f5_amoadd, d, 7, 5, 6));
              }),
              "AMO.D 未对齐抛 misaligned_access");
    }

    /// aq / rl 只加屏障，不改结果
    void aq_rl_same_result(mem32& mem, cvm2::vio& io) {
        for (bool aq : {false, true}) {
            for (bool rl : {false, true}) {
                cpu32::regs_t h{};
                h.x.st(5, base);
                h.x.st(6, 7);
                mem.template store<std::uint32_t>(base, 10);
                exec1<cpu32>(h, mem, io, amo_encode(f5_amoadd, w, 7, 5, 6, aq, rl));
                const bool ok = h.x.ld(7) == 10 && mem.template load<std::uint32_t>(base).value == 17;
                std::printf("%s  aq=%d rl=%d 的 amoadd.w 结果一致\n", ok ? "OK  " : "FAIL",
                            static_cast<int>(aq), static_cast<int>(rl));
                if (!ok)
                    ++fails;
            }
        }
    }

} // namespace


CVMT_CASE(amo_rejects_mmio_without_device_side_effects) {
    using cpu = cvm2::vcpu<isa::rv64i, isa::a, isa::zicsr, isa::vio_uart>;
    cpu::memory_t mem{0x2000'0000};
    cpu::regs_t regs{};
    cpu::vio_t io{};
    regs.x.st(5, cvm2::uart::base_addr);
    regs.x.st(6, 1);

    const auto trap = exec1<cpu>(regs, mem, io, amo_encode(f5_amoadd, w, 7, 5, 6));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "AMO to a device window faults before forwarding a read or write");
}

CVMT_CASE(rv64_sc_without_reservation_still_checks_store_address) {
    mem64 mem{mem_size};
    cvm2::vio io;
    cpu64::regs_t regs{};
    regs.x.st(5, mem_size); // aligned, but outside installed RAM
    regs.x.st(6, 0x1122'3344'5566'7788ull);
    regs.x.st(7, 0xA5A5'5A5A'DEAD'BEEFull);
    regs.pc = 0x100;

    const auto trap = exec1<cpu64>(regs, mem, io, amo_encode(f5_sc, d, 7, 5, 6));
    check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
          "SC.D without a reservation still raises a store access fault for out-of-range RAM");
    check(regs.pc == 0x100 && regs.x.ld(7) == 0xA5A5'5A5A'DEAD'BEEFull,
          "faulting SC.D does not retire or write rd");
}

CVMT_CASE(rv64_amo_access_fault_preserves_architectural_state) {
    mem64 mem{mem_size};
    cvm2::vio io;
    cpu64::regs_t regs{};
    mem.template store<std::uint64_t>(base, 0x0123'4567'89AB'CDEFULL);

    for (const auto width : {w, d}) {
        regs.x.st(5, mem_size); // naturally aligned, but outside installed RAM
        regs.x.st(6, 0xFEDC'BA98'7654'3210ULL);
        regs.x.st(7, 0xA5A5'5A5A'DEAD'BEEFULL);
        regs.pc = 0x180;

        const auto trap = exec1<cpu64>(regs, mem, io, amo_encode(f5_amoadd, width, 7, 5, 6));
        check(trap && std::holds_alternative<cvm2::memory_fault>(*trap),
              "out-of-range AMO.W/AMO.D raises a memory access fault");
        check(regs.pc == 0x180 && regs.x.ld(7) == 0xA5A5'5A5A'DEAD'BEEFULL,
              "faulting AMO.W/AMO.D does not retire or write rd");
        check(mem.template load<std::uint64_t>(base).value == 0x0123'4567'89AB'CDEFULL,
              "faulting AMO.W/AMO.D leaves accessible RAM unchanged");
    }
}

CVMT_CASE(rv32_amo) {
    const int before = fails;
    mem32          mem{mem_size};
    cvm2::vio       io;
    amo_ops<cpu32>(mem, io, w, 0xFFFF'FFFFull, 'W');
    lr_sc_basic(mem, io);
    sc_block_granularity(mem, io);
    store_invalidates(mem, io);
    store_elsewhere_keeps(mem, io);
    amo_invalidates(mem, io);
    host_write_invalidates(mem, io);
    alignment(mem, io);
    dword_illegal_on_rv32(mem, io);
    aq_rl_same_result(mem, io);
    cvm2test::check(fails == before, "rv32 保留集与 AMO 组内应无失败项");
}



CVMT_CASE(ziccrse_constrained_lr_sc_progress) {
    mem32 mem{mem_size};
    cvm2::vio io;
    cpu32::regs_t regs{};
    regs.x.st(5, static_cast<std::uint32_t>(base));
    regs.x.st(6, 0x1357'9BDF);
    mem.template store<std::uint32_t>(base, 0);

    for (unsigned i = 0; i < 4096; ++i) {
        regs.x.st(6, i);
        const auto lr = exec1<cpu32>(regs, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        const auto sc = exec1<cpu32>(regs, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
        check(!lr && !sc && regs.x.ld(8) == 0,
              "uncontended constrained LR/SC sequence eventually succeeds");
    }
    check(mem.template load<std::uint32_t>(base).value == 4095,
          "repeated LR/SC loop makes forward progress on main memory");
}

CVMT_CASE(host_physical_store_invalidates_lr_sc_reservation) {
    mem32 mem{mem_size};
    cvm2::vio io;
    cpu32::regs_t regs{};
    regs.x.st(5, static_cast<std::uint32_t>(base));
    regs.x.st(6, 0x55AA);

    exec1<cpu32>(regs, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
    check(!mem.store_phys<std::uint32_t>(base, 0x12345678),
          "host physical store succeeds");
    check(!mem.resv().valid(), "host physical store invalidates an overlapping reservation");
    exec1<cpu32>(regs, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
    check(regs.x.ld(8) == 1, "SC fails after host physical store");

    exec1<cpu32>(regs, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
    const auto failed = mem.store_phys<std::uint32_t>(mem_size + 4, 0xFFFFFFFFu);
    check(failed && mem.resv().valid(), "failed physical store preserves reservation state");

    exec1<cpu32>(regs, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
    const std::uint32_t dma_value = 0xAABBCCDD;
    check(!mem.write_dma(base, &dma_value, sizeof(dma_value)), "DMA physical write succeeds");
    check(!mem.resv().valid(), "DMA write invalidates an overlapping LR reservation");
    exec1<cpu32>(regs, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
    check(regs.x.ld(8) == 1, "SC fails after DMA physical write");

    exec1<cpu32>(regs, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
    const std::uint32_t host_value = 0x13579BDF;
    check(!mem.write(base, &host_value, sizeof(host_value)), "public host physical write succeeds");
    check(!mem.resv().valid(), "public host write invalidates an overlapping reservation");
    exec1<cpu32>(regs, mem, io, amo_encode(f5_sc, w, 8, 5, 6));
    check(regs.x.ld(8) == 1, "SC fails after public host physical write");
}

CVMT_CASE(za64rs_reservation_bound_and_lr_sc_d) {
    using reservation = cvm2::detail::memory::reservation;
    check(reservation::granule <= 64, "LR/SC reservation granule meets Za64rs");
    check(reservation::granule <= 128, "LR/SC reservation granule meets Za128rs");
    check((reservation::granule & (reservation::granule - 1)) == 0,
          "LR/SC reservation granule is a power of two");
    check(sizeof(cpu64::regs_t) == sizeof(cpu64_za64rs::regs_t),
          "Za64rs adds no register state");
    check(sizeof(cpu64::inst_map) == sizeof(cpu64_za64rs::inst_map),
          "Za64rs adds no dispatch table storage");

    cpu64_za64rs::memory_t mem{mem_size};
    cvm2::vio io;
    cpu64_za64rs::regs_t regs{};
    regs.x.st(5, static_cast<std::uint64_t>(base));
    regs.x.st(6, 0x1122'3344'5566'7788ull);
    mem.template store<std::uint64_t>(base, 0xAABB'CCDDEEFF0011ull);

    exec1<cpu64_za64rs>(regs, mem, io, amo_encode(f5_lr, d, 7, 5, 0));
    check(regs.x.ld(7) == 0xAABB'CCDDEEFF0011ull && mem.resv().valid(),
          "lr.d loads and arms a naturally aligned reservation");
    exec1<cpu64_za64rs>(regs, mem, io, amo_encode(f5_sc, d, 8, 5, 6));
    check(regs.x.ld(8) == 0 && mem.template load<std::uint64_t>(base).value ==
              0x1122'3344'5566'7788ull,
          "sc.d succeeds within its reserved set");

    regs.x.st(9, static_cast<std::uint64_t>(base + reservation::granule));
    exec1<cpu64_za64rs>(regs, mem, io, amo_encode(f5_lr, d, 7, 5, 0));
    exec1<cpu64_za64rs>(regs, mem, io, amo_encode(f5_sc, d, 8, 9, 6));
    check(regs.x.ld(8) == 1, "sc.d to the next reservation set fails");
}

CVMT_CASE(rv64_amo) {
    const int before = fails;
    mem64          mem{mem_size};
    cvm2::vio       io;
    amo_ops<cpu64>(mem, io, w, 0xFFFF'FFFFull, 'W');
    amo_ops<cpu64>(mem, io, d, ~0ull, 'D');
    encoding_and_extension_gating(mem, io);
    word_results_sign_extend(mem, io);
    dword_alignment(mem, io);
    cvm2test::check(fails == before, "rv64 字与双字 AMO 组内应无失败项");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
