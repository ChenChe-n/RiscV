#pragma once

/// 跨扩展共用的实现原语：类型推导、字段提取、地址计算、各格式的执行骨架。
/// **这里不含任何指令定义**——每条指令都属于它所在的扩展文件（modules/<扩展>.hpp）。
/// C 扩展专属的位段在 modules/c.hpp。

#include <cstdint>

#include "cvm2/core/port.hpp"
#include "cvm2/core/mode.hpp"
#include "cvm2/cpu/exec/keys.hpp"
#include "cvm2/cpu/reg/supm.hpp"
#include "cvm2/cpu/decode/decode.hpp"
#include "cvm2/core/bits.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2::detail::exec {

    /// 编码层（R/I/S/B/U/J）别名，避免与本命名空间重名
    namespace enc = cvm2::detail::decode;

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
    template <cvm2::detail::bits::bit_span Span>
    constexpr std::uint32_t field_of(std::uint32_t raw) noexcept {
        return cvm2::detail::bits::extract_bits<std::uint32_t, std::uint32_t, Span>(raw);
    }

    /// 把 U 类型的值按有符号搬进 xreg
    template <class Regs, class U>
    constexpr xreg_t<Regs> sext_to(U v) noexcept {
        constexpr std::uint64_t src_bits = static_cast<std::uint64_t>(sizeof(U)) * 8;
        return cvm2::detail::bits::sign_extend<U, xreg_t<Regs>, src_bits, xlen_of<Regs>>(v);
    }

    /// 低位有符号字段左移固定位数；左移在无符号域做，避免负数左移的 UB
    template <std::uint64_t LowBits, std::uint64_t Shift>
    constexpr std::int32_t sext_shl(std::uint32_t v) noexcept {
        const std::int32_t s = cvm2::detail::bits::sign_extend<std::uint32_t, std::int32_t, LowBits, 32>(v);
        return static_cast<std::int32_t>(static_cast<std::uint32_t>(s) << Shift);
    }

    /// Supm 用户态数据指针遮蔽。翻译开启时按保留地址位符号扩展，裸地址则清零；
    /// MPRV 下使用 data_level()，MXR 打开时关闭遮蔽。无 Supm 的寄存器型在编译期消除此路。
    template <class Regs>
    CVM_FORCE_INLINE constexpr std::uint64_t mask_user_data_pointer(const Regs& c, std::uint64_t address) noexcept {
        if constexpr (::cvm2::detail::reg::has_upm_state<Regs>::value) {
            if (c.csr.data_level() == ::cvm2::mode_u && !c.csr.mxr() && c.upm.pmlen() == 7) {
                constexpr unsigned xlen = static_cast<unsigned>(xlen_of<Regs>);
                constexpr std::uint64_t low_mask = (std::uint64_t{1} << (xlen - 7)) - 1;
                constexpr std::uint64_t xlen_mask = [] {
                    if constexpr (xlen == 64)
                        return ~std::uint64_t{0};
                    else
                        return (std::uint64_t{1} << xlen) - 1;
                }();
                bool translated = false;
                if constexpr (requires(const Regs& r) { r.csr.satp_value(); }) {
                    const std::uint64_t satp = c.csr.satp_value();
                    if constexpr (xlen == 64)
                        translated = (satp >> 60) != 0;
                    else
                        translated = (satp >> 31) != 0;
                }
                address &= low_mask;
                if (translated && (address & (std::uint64_t{1} << (xlen - 8))) != 0)
                    address |= ~low_mask & xlen_mask;
            }
        }
        return address;
    }

    /// 访存有效地址：rs1 + 符号扩展的 12 位立即数，再按 Supm 处理用户数据指针。
    template <class Regs>
    constexpr std::uint64_t address_of(const Regs& c, std::uint8_t rs1, std::int32_t imm) noexcept {
        const std::uint64_t raw = static_cast<std::uint64_t>(c.x.ld(rs1) + static_cast<xreg_t<Regs>>(imm));
        return mask_user_data_pointer(c, raw);
    }

    // ---------------------------------------------------------------- 骨架

    /// 写内存：所有客户机写的唯一出口。保留集的写监视挂在内存子系统的写路径上，
    /// 所以读改写与条件存储也自动让保留失效，这里不需要单独通知
    template <class Mem, class Io, class T>
    CVM_FORCE_INLINE trap_ptr store_mem(Mem& mem, Io&, std::uint64_t addr, T value) {
        return mem.template store<T>(addr, value);
    }

    /// I 型算术：op 吃 (rs1, sext(imm))
    template <class Regs, class Op>
    CVM_FORCE_INLINE void exec_i(Regs& c, std::uint32_t raw, Op op) {
        const enc::I::decoded d = enc::I::decode(raw);
        c.x.st(d.rd,
               static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), static_cast<xreg_t<Regs>>(d.imm))));
        c.pc += 4;
    }

    /// R 型算术：op 吃 (rs1, rs2)
    template <class Regs, class Op>
    CVM_FORCE_INLINE void exec_r(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, static_cast<xreg_t<Regs>>(op(c.x.ld(d.rs1), c.x.ld(d.rs2))));
        c.pc += 4;
    }

    /// R 型 32 位运算：算完低 32 位再符号扩展回 xlen
    template <class Regs, class Op>
    CVM_FORCE_INLINE void exec_rw(Regs& c, std::uint32_t raw, Op op) {
        const enc::R::decoded d = enc::R::decode(raw);
        c.x.st(d.rd, sext_to<Regs>(op(static_cast<std::uint32_t>(c.x.ld(d.rs1)),
                                      static_cast<std::uint32_t>(c.x.ld(d.rs2)))));
        c.pc += 4;
    }

    /// 条件分支；非压缩 ISA 对 taken target 的四字节对齐失败必须在分支本身陷入。
    template <class Regs, class Cond>
    CVM_FORCE_INLINE trap_ptr exec_b(Regs& c, std::uint32_t raw, Cond cond) {
        const enc::B::decoded d = enc::B::decode(raw);
        const bool taken = cond(c.x.ld(d.rs1), c.x.ld(d.rs2));
        const xreg_t<Regs> target = taken
                                        ? static_cast<xreg_t<Regs>>(c.pc + static_cast<xreg_t<Regs>>(d.imm))
                                        : static_cast<xreg_t<Regs>>(c.pc + 4);
        if constexpr (!Regs::has_compressed) {
            if (taken && (target & 3u) != 0)
                return make_trap(misaligned_fetch{static_cast<std::uint64_t>(target)});
        }
        c.pc = target;
        return nullptr;
    }

    /// 加载：按 U 的宽度读内存，Sign 决定符号扩展还是零扩展
    template <class Regs, class U, bool Sign, class Mem>
    trap_ptr exec_load(Regs& c, Mem& mem, std::uint32_t raw) {
        const enc::I::decoded d = enc::I::decode(raw);
        load_result<U>  r = mem.template load<U>(address_of(c, d.rs1, d.imm));
        if (r.err) [[unlikely]]
            return std::move(r.err);
        if constexpr (Sign)
            c.x.st(d.rd, sext_to<Regs>(r.value));
        else
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(r.value));
        c.pc += 4;
        return nullptr;
    }

    /// 存储：把 rs2 的低位按 U 的宽度写入内存
    template <class Regs, class U, class Mem, class Io>
    trap_ptr exec_store(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
        const enc::S::decoded d = enc::S::decode(raw);
        if (auto e = store_mem(mem, io, address_of(c, d.rs1, d.imm),
                               static_cast<U>(c.x.ld(d.rs2)))) [[unlikely]]
            return e;
        c.pc += 4;
        return nullptr;
    }

    /// R 型移位的移位量：取 rs2 寄存器值的低位，C++ 移位量超出位宽是 UB
    template <class Regs>
    constexpr std::uint32_t shift_amount(const Regs& c, std::uint8_t rs2) noexcept {
        return cvm2::detail::bits::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   cvm2::detail::bits::bit_span{0, shamt_width<Regs>}>(c.x.ld(rs2));
    }

    /// I 型移位的移位量：imm 低位，高位属 funct6 / funct7
    template <class Regs>
    constexpr std::uint32_t imm_shamt(std::int32_t imm) noexcept {
        return cvm2::detail::bits::extract_bits<std::int32_t,
                                   std::uint32_t,
                                   cvm2::detail::bits::bit_span{0, shamt_width<Regs>}>(imm);
    }

    /// *W 的移位量固定 5 位，与 xlen 无关
    template <class Regs>
    constexpr std::uint32_t shamt_w(const Regs& c, std::uint8_t rs2) noexcept {
        return cvm2::detail::bits::extract_bits<xreg_t<Regs>,
                                   std::uint32_t,
                                   cvm2::detail::bits::bit_span{0, 5}>(c.x.ld(rs2));
    }

    /// *W 的立即数移位量
    constexpr std::uint32_t imm_shamt_w(std::int32_t imm) noexcept {
        return cvm2::detail::bits::extract_bits<std::int32_t, std::uint32_t, cvm2::detail::bits::bit_span{0, 5}>(imm);
    }

} // namespace cvm2::detail::exec
