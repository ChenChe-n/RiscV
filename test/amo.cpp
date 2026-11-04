// A 扩展验收：LR/SC 的保留语义 + 9 条 AMO 的读改写。
//
// 多 hart 的做法是把两个 regs_t 挂在同一份 vram 与同一份 vio 上——handler 的全部状态
// 都由参数给出，所以「别的 hart 写过保留集」「ABA」「写无关块」这些只能靠共享监视表
// 分辨的场景能直接复现，不需要真正的线程。
//
// 编译：g++ -std=c++23 -Wall -Wextra -Werror -I include test/amo.cpp

#include <cstdint>
#include <cstdio>

#include "cvm/cvm.hpp"

namespace {

    namespace ci  = cvm::cpu::inst;
    namespace enc = cvm::inst;
    namespace isa = cvm::detail::isa;

    using cpu32 = cvm::vcpu<isa::rv32i, isa::a>;
    using cpu64 = cvm::vcpu<isa::rv64i, isa::a>;

    int fails = 0;

    void check(bool ok, const char* what) {
        std::printf("%s  %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok)
            ++fails;
    }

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

    template <class Cpu>
    void exec1(typename Cpu::regs_t& h, cvm::vram& mem, cvm::vio& io, std::uint32_t inst) {
        ci::execute(Cpu::inst_map, h, mem, io, inst);
    }

    constexpr std::uint32_t sw(std::uint8_t rs2, std::uint8_t rs1, std::int32_t imm) {
        return enc::S::encode(0x23, 2, rs1, rs2, imm);
    }

    // ---------------------------------------------------------------- AMO

    /// 同一条 AMO 的旧值返回与新值落盘；rv32 按 32 位、rv64 按 64 位
    void amo_ops32(cvm::vram& mem, cvm::vio& io) {
        struct Case {
            std::uint32_t funct5;
            std::uint32_t old;
            std::uint32_t rhs;
            std::uint32_t want;
            const char*   name;
        };
        // old = -3（有符号），rhs = 5：min/max 与 minu/maxu 结果因此不同
        constexpr Case cases[] = {
            {f5_amoadd, 0xFFFF'FFFD, 5, 2, "amoadd.w"},
            {f5_amoswap, 0xFFFF'FFFD, 5, 5, "amoswap.w"},
            {f5_amoxor, 0xFFFF'FFFD, 5, 0xFFFF'FFF8, "amoxor.w"},
            {f5_amoor, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amoor.w"},
            {f5_amoand, 0xFFFF'FFFD, 5, 5, "amoand.w"},
            {f5_amomin, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amomin.w"},
            {f5_amomax, 0xFFFF'FFFD, 5, 5, "amomax.w"},
            {f5_amominu, 0xFFFF'FFFD, 5, 5, "amominu.w"},
            {f5_amomaxu, 0xFFFF'FFFD, 5, 0xFFFF'FFFD, "amomaxu.w"},
        };

        for (const auto& c : cases) {
            cpu32::regs_t h{};
            h.x.st(5, static_cast<std::uint32_t>(base));
            h.x.st(6, c.rhs);
            mem.store<std::uint32_t>(base, c.old);
            exec1<cpu32>(h, mem, io, amo_encode(c.funct5, w, 7, 5, 6));

            const bool old_ok = h.x.ld(7) == c.old;
            const bool new_ok = mem.load<std::uint32_t>(base) == c.want;
            std::printf("%s  %s：旧值 0x%x、新值 0x%x\n",
                        old_ok && new_ok ? "OK  " : "FAIL", c.name,
                        static_cast<unsigned>(h.x.ld(7)),
                        static_cast<unsigned>(mem.load<std::uint32_t>(base)));
            if (!(old_ok && new_ok))
                ++fails;
        }
    }

    void amo_ops64(cvm::vram& mem, cvm::vio& io) {
        cpu64::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 6u);
        mem.store<std::uint64_t>(base, 0x1'0000'0000ull);
        exec1<cpu64>(h, mem, io, amo_encode(f5_amoadd, d, 7, 5, 6));
        check(h.x.ld(7) == 0x1'0000'0000ull, "amoadd.d：rd 拿到完整 64 位旧值");
        check(mem.load<std::uint64_t>(base) == 0x1'0000'0006ull, "amoadd.d：64 位相加不回绕");

        h.x.st(6, 0xFFFF'FFFF'FFFF'FFFBull); // -5
        mem.store<std::uint64_t>(base, 3);
        exec1<cpu64>(h, mem, io, amo_encode(f5_amomax, d, 7, 5, 6));
        check(mem.load<std::uint64_t>(base) == 3, "amomax.d：按 64 位有符号比较");
    }

    /// .D 在 RV32 上不该注册；保留的 funct5 一律非法；aq/rl 位不参与匹配
    void amo_illegal(cvm::vio& io) {
        cvm::vram    mem{mem_size};
        cpu32::regs_t h{};
        h.x.st(5, static_cast<std::uint32_t>(base));
        h.x.st(6, 1u);
        mem.store<std::uint32_t>(base, 3);

        auto expect_illegal = [&](std::uint32_t inst, const char* what) {
            try {
                exec1<cpu32>(h, mem, io, inst);
                check(false, what);
            } catch (const cvm::illegal_instruction&) {
                check(true, what);
            }
        };
        expect_illegal(amo_encode(f5_amoadd, d, 7, 5, 6), "RV32 上 amoadd.d 应报非法指令");
        expect_illegal(amo_encode(0x05, w, 7, 5, 6), "保留的 funct5 应报非法指令");

        // aq/rl 只影响内存序，单 hart 下照常执行
        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0, true, true));
        check(h.x.ld(7) == 3, "带 aq/rl 的 lr.w 仍应命中并执行");
    }

    // ---------------------------------------------------------------- LR/SC

    void lrsc_local(cvm::vram& mem, cvm::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, static_cast<std::uint32_t>(base));
        h.x.st(6, 0x1234u);
        mem.store<std::uint32_t>(base, 0xAAu);

        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        check(h.x.ld(7) == 0xAAu, "lr.w 读到旧值");
        check(io.resv().live() == 1, "lr.w 应让本 hart 的槽活跃");

        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h.x.ld(7) == 0, "sc.w 无竞争应成功");
        check(mem.load<std::uint32_t>(base) == 0x1234u, "sc.w 成功后写入新值");
        check(io.resv().live() == 0, "sc.w 后槽应解除");
    }

    void sc_without_lr(cvm::vram& mem, cvm::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, static_cast<std::uint32_t>(base));
        h.x.st(6, 0x55u);
        mem.store<std::uint32_t>(base, 0xAAu);
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h.x.ld(7) == 1, "没有 LR 的 sc.w 应失败");
        check(mem.load<std::uint32_t>(base) == 0xAAu, "失败的 sc.w 不写内存");

        // 一次成功的 SC 之后，再 SC 仍然失败（SC 只能配最近一条 LR）
        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h.x.ld(7) == 1, "连续两条 sc.w 只有第一条能成功");
    }

    /// 同块写、异块写、ABA 三种跨 hart 情形
    void sc_cross_hart(cvm::vram& mem, cvm::vio& io) {
        cpu32::regs_t h0{}, h1{};
        h0.resv.slot = 0;
        h1.resv.slot = 1;
        h0.x.st(5, static_cast<std::uint32_t>(base));
        h0.x.st(6, 0x77u);
        h1.x.st(5, static_cast<std::uint32_t>(base));
        h1.x.st(6, 0x99u);
        mem.store<std::uint32_t>(base, 0xAAu);

        // 1) 别的 hart 写了同一个 8 字节块 → SC 必须失败
        exec1<cpu32>(h0, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        exec1<cpu32>(h1, mem, io, sw(6, 5, 0));
        exec1<cpu32>(h0, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h0.x.ld(7) == 1, "别的 hart 写过保留块，sc.w 应失败");
        check(mem.load<std::uint32_t>(base) == 0x99u, "失败的 sc.w 保留对方写的值");

        // 2) 别的 hart 写另一块 → SC 成功（保留集不放大，没有伪共享）
        mem.store<std::uint32_t>(base, 0xAAu);
        exec1<cpu32>(h0, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        h1.x.st(5, static_cast<std::uint32_t>(other));
        exec1<cpu32>(h1, mem, io, sw(6, 5, 0));
        exec1<cpu32>(h0, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h0.x.ld(7) == 0, "写的是别的块，sc.w 应成功");
        check(mem.load<std::uint32_t>(base) == 0x77u, "成功的 sc.w 写入自己的值");

        // 3) ABA：写出去再写回来，值相同但事件数变了 → SC 仍失败
        h1.x.st(5, static_cast<std::uint32_t>(base));
        h1.x.st(6, 0xAAu);
        mem.store<std::uint32_t>(base, 0xAAu);
        exec1<cpu32>(h0, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        h1.x.st(6, 0x99u);
        exec1<cpu32>(h1, mem, io, sw(6, 5, 0));
        h1.x.st(6, 0xAAu);
        exec1<cpu32>(h1, mem, io, sw(6, 5, 0));
        exec1<cpu32>(h0, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h0.x.ld(7) == 1, "ABA（写出去又写回来）应让 sc.w 失败");

        // 4) AMO 也是写事件
        exec1<cpu32>(h0, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        h1.x.st(6, 1u);
        exec1<cpu32>(h1, mem, io, amo_encode(f5_amoadd, w, 7, 5, 6));
        exec1<cpu32>(h0, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h0.x.ld(7) == 1, "别的 hart 的 AMO 同样让 sc.w 失败");
    }

    /// .D 的 LR/SC 与 64 位对齐
    void lrsc64(cvm::vram& mem, cvm::vio& io) {
        cpu64::regs_t h{};
        h.x.st(5, base);
        h.x.st(6, 0x1'0000'0001ull);
        mem.store<std::uint64_t>(base, 0xFFFF'FFFF'FFFF'FFFFull);
        exec1<cpu64>(h, mem, io, amo_encode(f5_lr, d, 7, 5, 0));
        check(h.x.ld(7) == 0xFFFF'FFFF'FFFF'FFFFull, "lr.d 读到完整 64 位");
        exec1<cpu64>(h, mem, io, amo_encode(f5_sc, d, 7, 5, 6));
        check(h.x.ld(7) == 0 && mem.load<std::uint64_t>(base) == 0x1'0000'0001ull,
              "sc.d 成功并写入 64 位值");
    }

    /// 原子指令要求自然对齐：保留集要覆盖寻址字的全部字节
    void alignment(cvm::vio& io) {
        cvm::vram mem{mem_size};
        cpu32::regs_t h{};
        const auto     odd = static_cast<std::uint32_t>(base + 2);
        h.x.st(5, odd);
        h.x.st(6, 1u);

        auto expect_misaligned = [&](std::uint32_t inst, bool store, const char* what) {
            try {
                exec1<cpu32>(h, mem, io, inst);
                check(false, what);
            } catch (const cvm::misaligned_access& e) {
                check(e.addr() == odd && e.store() == store, what);
            }
        };
        expect_misaligned(amo_encode(f5_lr, w, 7, 5, 0), false, "lr.w 地址不对齐应报 misaligned_access");
        expect_misaligned(amo_encode(f5_sc, w, 7, 5, 6), true, "sc.w 地址不对齐应报 misaligned_access");
        expect_misaligned(amo_encode(f5_amoadd, w, 7, 5, 6), true,
                          "amo*.w 地址不对齐应报 misaligned_access");
        check(io.resv().live() == 0, "失败的 LR 不该留下活跃槽");
    }

    /// 槽位按 hart 隔离：两个 hart 各持一个槽时互不干扰
    void slot_isolation(cvm::vram& mem, cvm::vio& io) {
        cpu32::regs_t h0{}, h1{};
        h0.resv.slot = 0;
        h1.resv.slot = 1;
        h0.x.st(5, static_cast<std::uint32_t>(base));
        h1.x.st(5, static_cast<std::uint32_t>(other));
        h0.x.st(6, 1u);
        h1.x.st(6, 2u);

        exec1<cpu32>(h0, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        check(io.resv().live() == 0b01, "hart0 的槽应独立置位");
        exec1<cpu32>(h1, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        check(io.resv().live() == 0b11, "两个 hart 各占一个槽");

        // 各自的 SC 都该成功：两块互不相干
        exec1<cpu32>(h0, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        exec1<cpu32>(h1, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h0.x.ld(7) == 0 && h1.x.ld(7) == 0, "两块互不干扰，两条 sc.w 都成功");
        check(io.resv().live() == 0, "两条 sc.w 后槽应全部解除");
    }

    /// 宿主装载镜像走 vram::write，不算客户机写，不该打断已登记的保留
    void host_write_ignored(cvm::vram& mem, cvm::vio& io) {
        cpu32::regs_t h{};
        h.x.st(5, static_cast<std::uint32_t>(base));
        h.x.st(6, 0x42u);
        mem.store<std::uint32_t>(base, 0xAAu);
        exec1<cpu32>(h, mem, io, amo_encode(f5_lr, w, 7, 5, 0));
        const std::uint32_t patch = 0xAAu;
        mem.write(base, &patch, sizeof(patch)); // 宿主视图，不通知监视表
        exec1<cpu32>(h, mem, io, amo_encode(f5_sc, w, 7, 5, 6));
        check(h.x.ld(7) == 0, "宿主写内存不打断客户机的保留");
    }

} // namespace

int main() {
    std::printf("=== A 扩展 ===\n");
    cvm::vram mem{mem_size};
    cvm::vio  io;

    std::printf("-- AMO --\n");
    amo_ops32(mem, io);
    amo_ops64(mem, io);
    amo_illegal(io);

    std::printf("-- LR/SC --\n");
    lrsc_local(mem, io);
    sc_without_lr(mem, io);
    sc_cross_hart(mem, io);
    lrsc64(mem, io);
    alignment(io);
    slot_isolation(mem, io);
    host_write_ignored(mem, io);

    std::printf("\n%s（%d 项失败）\n", fails == 0 ? "全部通过" : "存在失败", fails);
    return fails == 0 ? 0 : 1;
}
