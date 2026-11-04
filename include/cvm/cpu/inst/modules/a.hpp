#pragma once

/// A 扩展：Zalrsc 的 LR.W / SC.W（RV64 另有 .D）与 Zaamo 的 9 条 AMO。
///
/// 编码：opcode 0x2F，funct3 选宽度（2 = .W，3 = .D），funct5（inst[31:27]）选操作，
/// aq/rl 在 inst[26:25]。按 funct7 = any 注册：22 条各占一个 funct7 子表行要多花
/// 11 KB/宽度，按宽度只占一格则一分不花；aq/rl 也因此不参与匹配，由 handler 自己看。
///
/// 并发语义：
///   - 保留集是「含寻址字的 8 字节自然对齐块」，写事件由 store_mem / AMO 通知
///     共享监视表（见 vio/reservation.hpp）；宿主装载镜像不算客户机写，不通知。
///   - LR / SC 在独占区里执行（见 vio/exclusive.hpp）：检查与提交之间插不进别的
///     hart，线性化点因此成立。SC 无论成败都让本 hart 的保留失效。
///   - AMO 不进独占区，直接映射到宿主的原子读改写；它对其它 hart 的可见性由
///     硬件原子性与写事件计数共同保证。自旋锁密集的客户机不会因全局停顿退化。
///   - aq / rl 落成宿主的 acquire / release 屏障。单 hart 顺序执行时它们本来是
///     no-op，真并行时不能省——RISC-V 的弱序允许的乱序，x86 的 TSO 也可能允许一部分。

#include <atomic>
#include <bit>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/inst.hpp"
#include "cvm/cpu/inst/modules/skeleton.hpp"
#include "cvm/cpu/isa.hpp"
#include "cvm/cpu/reg/a.hpp"
#include "cvm/trap.hpp"
#include "cvm/vio/exclusive.hpp"
#include "cvm/vio/reservation.hpp"

namespace cvm::cpu::inst {

    namespace a {

        /// inst[31:27]；aq / rl 在 [26:25]，不属于 funct5
        inline constexpr tools::bit_span funct5_span = tools::bit_span{27, 32};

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

        /// funct3 只有两个合法值：2 = .W，3 = .D（RV32 上 .D 不注册）
        inline constexpr std::uint8_t width_w = 2;
        inline constexpr std::uint8_t width_d = 3;

        /// aq / rl 位
        inline constexpr std::uint32_t bit_aq = 1u << 26;
        inline constexpr std::uint32_t bit_rl = 1u << 25;

        /// rl：本次访问排在之前的访存之后；aq：之后的访存排在本次之后
        inline void fence_rl(std::uint32_t raw) noexcept {
            if ((raw & bit_rl) != 0)
                std::atomic_thread_fence(std::memory_order_release);
        }
        inline void fence_aq(std::uint32_t raw) noexcept {
            if ((raw & bit_aq) != 0)
                std::atomic_thread_fence(std::memory_order_acquire);
        }

        /// 独占区守卫。异常穿透（访存越界）时也要放行，所以用 RAII 而不是手工配对
        class region {
        public:
            region(vio& io, unsigned hart) noexcept
                : r_(io.excl()) {
                r_.enter(hart);
            }
            ~region() {
                r_.leave();
            }
            region(const region&)            = delete;
            region& operator=(const region&) = delete;

        private:
            exclusive_region& r_;
        };

        /// 原子指令要求自然对齐：保留集要覆盖寻址字的全部字节，读改写的原子性也以此为前提
        template <class U>
        void require_aligned(std::uint64_t addr, bool store) {
            if ((addr & (sizeof(U) - 1)) != 0)
                throw misaligned_access(addr, sizeof(U), store);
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

        /// 没有 fetch_min / fetch_max，用 CAS 循环；返回旧值
        template <class U, class Op>
        U fetch_update(std::atomic_ref<U> cell, Op op) noexcept {
            U old = cell.load(std::memory_order_relaxed);
            while (!cell.compare_exchange_weak(old, op(old), std::memory_order_relaxed,
                                               std::memory_order_relaxed))
                ;
            return old;
        }

        /// AMO：读改写交给宿主的原子指令，rd 得旧值。
        /// 不进独占区——全局停顿留给 LR/SC，锁密集的客户机才不会被拖成串行
        template <class Regs, class U>
        void amo(Regs& c, vram& mem, vio& io, std::uint32_t raw, std::uint32_t funct5) {
            const enc::R::decoded d    = enc::R::decode(raw);
            const std::uint64_t   addr = static_cast<std::uint64_t>(c.x.ld(d.rs1));
            require_aligned<U>(addr, true);

            std::atomic_ref<U> cell{mem.ref<U>(addr)};
            const U            rhs = static_cast<U>(c.x.ld(d.rs2));

            // 先通知写监视表：别的 hart 若正持着这一块的保留，这次写必须让它失败
            note_write<Regs>(io, addr, sizeof(U));
            fence_rl(raw);

            U old = 0;
            switch (funct5) {
            case f5_amoadd: old = cell.fetch_add(rhs, std::memory_order_relaxed); break;
            case f5_amoswap: old = cell.exchange(rhs, std::memory_order_relaxed); break;
            case f5_amoxor: old = cell.fetch_xor(rhs, std::memory_order_relaxed); break;
            case f5_amoand: old = cell.fetch_and(rhs, std::memory_order_relaxed); break;
            case f5_amoor: old = cell.fetch_or(rhs, std::memory_order_relaxed); break;
            case f5_amomin:
                old = fetch_update(cell, [rhs](U v) { return min_signed(v, rhs); });
                break;
            case f5_amomax:
                old = fetch_update(cell, [rhs](U v) { return max_signed(v, rhs); });
                break;
            case f5_amominu:
                old = fetch_update(cell, [rhs](U v) { return min_unsigned(v, rhs); });
                break;
            case f5_amomaxu:
                old = fetch_update(cell, [rhs](U v) { return max_unsigned(v, rhs); });
                break;
            default: throw illegal_instruction(raw, c.pc);
            }

            fence_aq(raw);
            c.x.st(d.rd, widen<Regs>(old));
            c.pc += 4;
        }

        /// LR：读值并登记保留。先读内存再登记，读失败（越界/不对齐）不该留下活跃槽
        template <class Regs, class U>
        void load_reserved(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
            const enc::R::decoded d    = enc::R::decode(raw);
            const std::uint64_t   addr = static_cast<std::uint64_t>(c.x.ld(d.rs1));
            require_aligned<U>(addr, false);

            const region guard{io, c.resv.slot};

            const U v = mem.load<U>(addr);
            fence_aq(raw);

            const std::uint64_t block = reservation_monitor::block_of(addr);
            c.resv.epoch              = io.resv().arm(c.resv.slot, block);
            c.resv.block              = block;
            c.resv.valid              = true;

            c.x.st(d.rd, widen<Regs>(v));
            c.pc += 4;
        }

        /// SC：保留集仍覆盖寻址字、期间无写事件、本 hart 保留有效，三者齐备才写入。
        /// 检查与提交在独占区里，中间插不进别的 hart；无论成败都让保留失效（Zalrsc 要求），
        /// 成功时 rd = 0，失败 rd = 1
        template <class Regs, class U>
        void store_conditional(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
            const enc::R::decoded d    = enc::R::decode(raw);
            const std::uint64_t   addr = static_cast<std::uint64_t>(c.x.ld(d.rs1));
            require_aligned<U>(addr, true);

            const region guard{io, c.resv.slot};

            const std::uint64_t block = reservation_monitor::block_of(addr);
            const bool          ok    = c.resv.valid && c.resv.block == block &&
                                        io.resv().unchanged(c.resv.slot, block, c.resv.epoch);

            c.resv.valid = false;
            io.resv().disarm(c.resv.slot);

            fence_rl(raw);
            if (ok)
                store_mem<Regs>(mem, io, addr, static_cast<U>(c.x.ld(d.rs2)));
            fence_aq(raw);
            c.x.st(d.rd, static_cast<xreg_t<Regs>>(ok ? 0 : 1));
            c.pc += 4;
        }

        /// 一个宽度上的 11 条：funct5 选操作，其余编码非法
        template <class Regs, class U>
        void dispatch(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
            const std::uint32_t funct5 = field_of<funct5_span>(raw);
            switch (funct5) {
            case f5_lr: return load_reserved<Regs, U>(c, mem, io, raw);
            case f5_sc: return store_conditional<Regs, U>(c, mem, io, raw);
            default: return amo<Regs, U>(c, mem, io, raw, funct5);
            }
        }

        /// funct3 = 2：.W 的 11 条
        struct word {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
                dispatch<Regs, std::uint32_t>(c, mem, io, raw);
            }
        };

        /// funct3 = 3：.D 的 11 条，只在 RV64 注册
        struct dword {
            template <class Regs>
            static void exec(Regs& c, vram& mem, vio& io, std::uint32_t raw) {
                if constexpr (xlen_of<Regs> > 32)
                    dispatch<Regs, std::uint64_t>(c, mem, io, raw);
                else
                    throw illegal_instruction(raw, c.pc);
            }
        };

    } // namespace a

    // ------------------------------------------------------------ 指令表

    /// funct7 = any：aq/rl 位因此不参与匹配，走查表时不进 funct7 子表
    inline constexpr auto a_set =
        merge(register_function<a::word, inst_info{0x2F, a::width_w, any}>());
    inline constexpr auto a_d_set =
        merge(register_function<a::dword, inst_info{0x2F, a::width_d, any}>());

    template <>
    struct inst_set_of<::cvm::detail::isa::a> {
        static constexpr auto value = a_set;
    };

    /// RV64 才有 .D；RV32 上 funct3 = 3 那一格保持空，查表即非法
    template <>
    struct inst_set_for<::cvm::detail::isa::a, 64> {
        static constexpr auto value = concat(a_set, a_d_set);
    };

} // namespace cvm::cpu::inst
