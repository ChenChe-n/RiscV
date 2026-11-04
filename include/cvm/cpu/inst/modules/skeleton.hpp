#pragma once

/// 跨扩展共用的实现原语：类型推导、字段提取、地址计算、各格式的执行骨架。
/// **这里不含任何指令定义**——每条指令都属于它所在的扩展文件（modules/<扩展>.hpp）。
/// C 扩展专属的位段在 modules/c.hpp。

#include <cstdint>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/cpu/reg/a.hpp"
#include "cvm/inst/inst.hpp"
#include "cvm/tools/tools.hpp"
#include "cvm/trap.hpp"
#include "cvm/vio/vio.hpp"
#include "cvm/vram/vram.hpp"

namespace cvm::cpu::inst {

    /// 编码层（R/I/S/B/U/J）别名，避免与本命名空间重名
    namespace enc = ::cvm::inst;

    /// 通用寄存器位宽
    template <class Regs>
    inline constexpr std::uint64_t xlen_of = sizeof(xreg_t<Regs>) * 8;

    /// 有符号视图
    template <class Regs>
    using sreg_t = std::make_signed_t<xreg_t<Regs>>;

    /// 移位量的有效位宽：RV32 取 5 位，RV64 取 6 位
    template <class Regs>
    inline constexpr std::uint64_t shamt_width = xlen_of<Regs> > 32 ? 6 : 5;

    /// 取位段
    template <tools::bit_span Span>
    constexpr std::uint32_t field_of(std::uint32_t raw) noexcept {
        return tools::extract_bits<std::uint32_t, std::uint32_t, Span>(raw);
    }

    /// 把 U 类型的值按有符号搬进 xreg
    template <class Regs, class U>
    constexpr xreg_t<Regs> sext_to(U v) noexcept {
        constexpr std::uint64_t src_bits = static_cast<std::uint64_t>(sizeof(U)) * 8;
        return tools::sign_extend<U, xreg_t<Regs>, src_bits, xlen_of<Regs>>(v);
    }

    /// 低位有符号字段左移固定位数；左移在无符号域做，避免负数左移的 UB
    template <std::uint64_t LowBits, std::uint64_t Shift>
    constexpr std::int32_t sext_shl(std::uint32_t v) noexcept {
        const std::int32_t s = tools::sign_extend<std::uint32_t, std::int32_t, LowBits, 32>(v);
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(s) << Shift);
    }

    /// 访存有效地址：rs1 + 符号扩展的 12 位立即数
    template <class Regs>
    constexpr std::uint64_t address_of(const Regs& c, std::uint8_t rs1, std::int32_t imm) noexcept {
        return static_cast<std::uint64_t>(c.x.ld(rs1) + static_cast<xreg_t<Regs>>(imm));
    }

    // ---------------------------------------------------------------- 骨架

    /// 通知共享写监视表（SC 的判据靠它）。未启用 A 时与不调用完全同字节码；
    /// Regs 只用来在编译期取这个开关，值本身不参与。
    /// AMO 与 SC 的写不经过 store_mem，但同样要通知，所以单独抽出来
    template <class Regs>
    [[gnu::always_inline]] inline void note_write(vio& io, std::uint64_t addr, std::uint64_t len) {
        if constexpr (::cvm::detail::reg::has_a<Regs>::value)
            if (!io.resv().idle()) [[unlikely]]
                io.resv().note_store(addr, len);
    }

    /// 写内存：所有客户机写的唯一出口
    template <class Regs, class T>
    [[gnu::always_inline]] inline void store_mem(vram& mem, vio& io, std::uint64_t addr, T value) {
        note_write<Regs>(io, addr, sizeof(T));
        mem.store<T>(addr, value);
    }

    /// I 型算术：op 吃 (rs1, sext(imm))
    template <class Regs, class Op>
    void exec_i(Regs& c, std::uint32_t raw, Op op) {
        const enc::I::decoded d = enc::I::decode(raw);
        c.x.st(d.rd,
               static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), static_cast<xreg_t<Regs>>(d.imm))));
        c.pc += 4;
    }

    /// R 型算术：op 吃 (rs1, rs2)
    template <class Regs, class Op>
    void exec_r(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), c.x.ld(d.rs2))));
        c.pc += 4;
    }

    /// R 型 32 位运算：算完低 32 位再符号扩展回 xlen
    template <class Regs, class Op>
    void exec_rw(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, sext_to<Regs>(op(static_cast<std::uint32_t>(c.x.ld(d.rs1)),
                                      static_cast<std::uint32_t>(c.x.ld(d.rs2)))));
        c.pc += 4;
    }

    /// 分支：条件成立则 pc += imm，否则落到下一条
    template <class Regs, class Cond>
    void exec_b(Regs& c, std::uint32_t raw, Cond cond) {
        const enc::B::decoded d = enc::B::decode(raw);
        c.pc = cond(c.x.ld(d.rs1), c.x.ld(d.rs2))
                   ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm))
                   : static_cast<xreg_t<Regs>>(c.pc + 4);
    }

    /// 加载：按 U 的宽度读内存，Sign 决定符号扩展还是零扩展
    template <class Regs, class U, bool Sign>
    void exec_load(Regs& c, vram& mem, std::uint32_t raw) {
        const enc::I::decoded d = enc::I::decode(raw);
        const U               v = mem.load<U>(address_of(c, d.rs1, d.imm));
        if constexpr (Sign)
            c.x.st(d.rd, sext_to<Regs>(v));
        else
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(v));
        c.pc += 4;
    }

    /// 存储：把 rs2 的低位按 U 的宽度写入内存
    template <class Regs, class U>
    void exec_store(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
        const enc::S::decoded d = enc::S::decode(raw);
        store_mem<Regs>(mem, io, address_of(c, d.rs1, d.imm),
                        static_cast<U>(c.x.ld(d.rs2)));
        c.pc += 4;
    }

    /// R 型移位的移位量：取 rs2 寄存器值的低位，C++ 移位量超出位宽是 UB
    template <class Regs>
    constexpr std::uint32_t shift_amount(const Regs& c, std::uint8_t rs2) noexcept {
        return tools::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(c.x.ld(rs2));
    }

    /// I 型移位的移位量：imm 低位，高位属 funct6 / funct7
    template <class Regs>
    constexpr std::uint32_t imm_shamt(std::int32_t imm) noexcept {
        return tools::extract_bits<std::int32_t,
                                   std::uint32_t,
                                   tools::bit_span{0, shamt_width<Regs>}>(imm);
    }

    /// *W 的移位量固定 5 位，与 xlen 无关
    template <class Regs>
    constexpr std::uint32_t shamt_w(const Regs& c, std::uint8_t rs2) noexcept {
        return tools::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   tools::bit_span{0, 5}>(c.x.ld(rs2));
    }

    /// *W 的立即数移位量
    constexpr std::uint32_t imm_shamt_w(std::int32_t imm) noexcept {
        return tools::extract_bits<std::int32_t, std::uint32_t, tools::bit_span{0, 5}>(imm);
    }

} // namespace cvm::cpu::inst
