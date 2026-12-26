#pragma once

/// 原子扩展：加载保留、条件存储，以及九条读改写。
///
/// 编码按宽度只占两格，操作由更高位的功能码选出，顺序位不进编码键——
/// 顺序位由处理器自己看，因此同一宽度下所有原子指令共用一格。
///
/// 保留集住在内存子系统里，因为它是内存的写监视：任何写落在保留块内即失效，
/// 客户机写、宿主写、设备写都走同一个入口，读改写不必单独通知。
/// 保留集记物理地址，分页开启后别名写也能正确失效。
/// 单核下读改写就是普通的读、算、写，不需要原子指令——没有别的执行流插进来；
/// 顺序位仍然落成屏障，代价在单线程下接近于零，语义却不打折。

#include <atomic>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/exec/exec.hpp"
#include "cvm/cpu/exec/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/trap.hpp"

namespace cvm::detail::exec {

    namespace a {

        /// 操作字段；两位顺序位在它下面，不属于操作
        inline constexpr cvm::detail::bits::bit_span funct5_span = cvm::detail::bits::bit_span{27, 32};

        inline constexpr std::uint32_t f5_amoadd  = 0x00;
        inline constexpr std::uint32_t f5_amoswap = 0x01;
        inline constexpr std::uint32_t f5_lr      = 0x02;
        inline constexpr std::uint32_t f5_sc      = 0x03;
        inline constexpr std::uint32_t f5_amoxor  = 0x04;
        inline constexpr std::uint32_t f5_amoor   = 0x08;
        inline constexpr std::uint32_t f5_amoand  = 0x0C;
        inline constexpr std::uint32_t f5_amomin  = 0x10;
        inline constexpr std::uint32_t f5_amomax  = 0x14;
        inline constexpr std::uint32_t f5_amominu = 0x18;
        inline constexpr std::uint32_t f5_amomaxu = 0x1C;

        /// 宽度只有两个合法取值，双字宽只在 64 位上注册
        inline constexpr std::uint8_t width_w = 2;
        inline constexpr std::uint8_t width_d = 3;

        /// 顺序位
        inline constexpr std::uint32_t bit_aq = 1u << 26;
        inline constexpr std::uint32_t bit_rl = 1u << 25;

        /// 释放序把本次访问排在之前之后，获取序把之后排在本次之后
        inline void fence_rl(std::uint32_t raw) noexcept {
            if ((raw & bit_rl) != 0)
                std::atomic_thread_fence(std::memory_order_release);
        }
        inline void fence_aq(std::uint32_t raw) noexcept {
            if ((raw & bit_aq) != 0)
                std::atomic_thread_fence(std::memory_order_acquire);
        }

        /// 原子指令要求自然对齐：保留集要覆盖寻址字的全部字节，读改写的原子性也以此为前提
        template <class U>
        trap_ptr require_aligned(std::uint64_t addr, bool store) {
            if ((addr & (sizeof(U) - 1)) != 0)
                return make_trap(misaligned_access{addr, sizeof(U), store});
            return nullptr;
        }

        /// 按操作宽度写回 XLEN：32 位结果符号扩展，64 位直接搬
        template <class Regs, class U>
        xreg_t<Regs> widen(U v) noexcept {
            if constexpr (sizeof(U) == sizeof(std::uint32_t))
                return sext_to<Regs>(v);
            else
                return static_cast<xreg_t<Regs>>(v);
        }

        template <class U>
        constexpr U min_signed(U a, U b) noexcept {
            using S = std::make_signed_t<U>;
            return static_cast<S>(a) < static_cast<S>(b) ? a : b;
        }
        template <class U>
        constexpr U max_signed(U a, U b) noexcept {
            using S = std::make_signed_t<U>;
            return static_cast<S>(a) > static_cast<S>(b) ? a : b;
        }
        template <class U>
        constexpr U min_unsigned(U a, U b) noexcept {
            return a < b ? a : b;
        }
        template <class U>
        constexpr U max_unsigned(U a, U b) noexcept {
            return a > b ? a : b;
        }

        /// 读改写：目标寄存器得旧值，写回走统一写路径，保留集因此自动失效
        template <class Regs, class Mem, class Io, class U>
        trap_ptr amo(Regs& c, Mem& mem, Io& io, std::uint32_t raw, std::uint32_t funct5) {
            const enc::R::decoded d    = enc::R::decode(raw);
            const std::uint64_t   addr = address_of(c, d.rs1, 0);
            if (auto e = require_aligned<U>(addr, true)) [[unlikely]]
                return e;

            phys_result target = mem.atomic_phys_of(addr, sizeof(U));
            if (target.err) [[unlikely]]
                return std::move(target.err);

            load_result<U> r = mem.template load<U>(addr);
            if (r.err) [[unlikely]]
                return std::move(r.err);
            const U old = r.value;
            const U rhs = static_cast<U>(c.x.ld(d.rs2));

            fence_rl(raw);

            U nv = 0;
            switch (funct5) {
            case f5_amoadd: nv = static_cast<U>(old + rhs); break;
            case f5_amoswap: nv = rhs; break;
            case f5_amoxor: nv = static_cast<U>(old ^ rhs); break;
            case f5_amoand: nv = static_cast<U>(old & rhs); break;
            case f5_amoor: nv = static_cast<U>(old | rhs); break;
            case f5_amomin: nv = min_signed(old, rhs); break;
            case f5_amomax: nv = max_signed(old, rhs); break;
            case f5_amominu: nv = min_unsigned(old, rhs); break;
            case f5_amomaxu: nv = max_unsigned(old, rhs); break;
            default: return make_trap(illegal_instruction{raw});
            }

            if (auto e = store_mem(mem, io, addr, nv)) [[unlikely]]
                return e;

            fence_aq(raw);
            c.x.st(d.rd, widen<Regs>(old));
            c.pc += 4;
            return nullptr;
        }

        /// 加载保留：先翻译、读物理地址，读成功再登记保留。
        /// 顺序不能反——读失败（越界、不对齐）不该留下活跃保留
        template <class Regs, class Mem, class Io, class U>
        trap_ptr load_reserved(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
            const enc::R::decoded d = enc::R::decode(raw);
            if (d.rs2 != 0)
                return make_trap(illegal_instruction{raw});
            const std::uint64_t addr = address_of(c, d.rs1, 0);
            if (auto e = require_aligned<U>(addr, false)) [[unlikely]]
                return e;

            phys_result p = mem.phys_of(addr, page_fault::access::load);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            load_result<U> r = mem.template load_phys<U>(p.pa);
            if (r.err) [[unlikely]]
                return std::move(r.err);
            fence_aq(raw);

            mem.resv().arm(p.pa);

            c.x.st(d.rd, widen<Regs>(r.value));
            c.pc += 4;
            return nullptr;
        }

        /// 条件存储：保留仍覆盖寻址字才写入，无论成败都解除保留。
        /// 成功写零，失败写一
        template <class Regs, class Mem, class Io, class U>
        trap_ptr store_conditional(Regs& c, Mem& mem, Io&, std::uint32_t raw) {
            const enc::R::decoded d    = enc::R::decode(raw);
            const std::uint64_t   addr = address_of(c, d.rs1, 0);
            if (auto e = require_aligned<U>(addr, true)) [[unlikely]]
                return e;

            // 没有活跃保留时不必翻译也不必碰内存，直接失败——规范允许伪失败
            if (mem.resv().idle()) {
                c.x.st(d.rd, 1);
                c.pc += 4;
                return nullptr;
            }

            phys_result p = mem.phys_of(addr, page_fault::access::store);
            if (p.err) [[unlikely]]
                return std::move(p.err);
            const bool ok = mem.resv().commit(p.pa);

            fence_rl(raw);
            // 走物理写：保留已解除，不必再经统一写路径的监视
            if (ok)
                if (auto e = mem.template store_phys<U>(p.pa, static_cast<U>(c.x.ld(d.rs2))))
                    [[unlikely]]
                    return e;
            fence_aq(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(ok ? 0 : 1));
            c.pc += 4;
            return nullptr;
        }

        /// 一个宽度上的全部原子指令：操作字段选动作，其余编码非法
        template <class Regs, class Mem, class Io, class U>
        trap_ptr dispatch(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
            const std::uint32_t funct5 = field_of<funct5_span>(raw);
            switch (funct5) {
            case f5_lr: return load_reserved<Regs, Mem, Io, U>(c, mem, io, raw);
            case f5_sc: return store_conditional<Regs, Mem, Io, U>(c, mem, io, raw);
            default: return amo<Regs, Mem, Io, U>(c, mem, io, raw, funct5);
            }
        }

        /// 单字宽
        struct word {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                return dispatch<Regs, Mem, Io, std::uint32_t>(c, mem, io, raw);
            }
        };

        /// 双字宽，只在 64 位上注册
        struct dword {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                if constexpr (xlen_of<Regs> > 32)
                    return dispatch<Regs, Mem, Io, std::uint64_t>(c, mem, io, raw);
                else
                    return make_trap(illegal_instruction{raw});
            }
        };

    } // namespace a

    // ------------------------------------------------------------ 指令表

    /// 高位功能码通配：顺序位因此不参与匹配，也不需要子表
    inline constexpr auto a_set =
        merge(register_function<a::word, inst_info{0x2F, a::width_w, any}>());
    inline constexpr auto a_d_set =
        merge(register_function<a::dword, inst_info{0x2F, a::width_d, any}>());

    template <>
    struct inst_set_of<::cvm::isa::a> {
        static constexpr auto value = a_set;
    };

    /// 双字宽只在 64 位注册；32 位上那一格保持空，查表即非法
    template <>
    struct inst_set_for<::cvm::isa::a, 64> {
        static constexpr auto value = concat(a_set, a_d_set);
    };

} // namespace cvm::detail::exec
