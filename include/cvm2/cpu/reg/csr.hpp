#pragma once

/// 控制状态寄存器文件：机器级 / 监督级两级状态、陷入现场与委派。
///
/// 一份文件装两级：机器级的字段总在；监督级那一半随 isa::mode_s 出现，
/// 未启用时连字段都不存在，读那些地址就是非法指令。当前特权级也在这里——
/// 它既是 CSR 权限的判据（地址高位编码了可见级），也是陷入层与地址翻译的唯一来源。
///
/// 状态按「可写位」存：写入口就把不合法的取值收敛掉，读路径再合成只读字段。
/// FS / VS 支持 Off；其余非零状态按 Dirty 报告（本机不做惰性上下文保存）。
/// UXL 恒为 2，只读标识寄存器一律读作零；未实现的扩展状态字段读作零。
///
/// 状态使能与安全配置寄存器按「没有可选状态」实现：地址存在、读写合法、
/// 每一位恒零。menvcfg 保留 STCE；CMO 控制位仅在对应扩展存在时接线。
/// 32 位机器上这几个 64 位量拆成高低两个视图，合成同一个内部值。
/// 等待中断的停机状态也放在这里——它是处理器状态，不是某个 CSR 的字段。

#include <bit>
#include <cstdint>
#include <type_traits>

#include "cvm2/core/mode.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"
#include "cvm2/cpu/reg/vector.hpp"

namespace cvm2::detail::reg {

    namespace csr_addr {
        // ---- 监督级 ----
        inline constexpr std::uint16_t sstatus    = 0x100;
        inline constexpr std::uint16_t sie        = 0x104;
        inline constexpr std::uint16_t stvec      = 0x105;
        inline constexpr std::uint16_t scounteren = 0x106;
        inline constexpr std::uint16_t senvcfg    = 0x10A;
        /// Ssstateen：监督级状态使能。本机没有任何可选状态，全部位硬连零
        inline constexpr std::uint16_t sstateen0  = 0x10C;
        inline constexpr std::uint16_t sstateen0h = 0x11C; ///< RV32 高半部
        inline constexpr std::uint16_t sscratch   = 0x140;
        inline constexpr std::uint16_t sepc       = 0x141;
        inline constexpr std::uint16_t scause     = 0x142;
        inline constexpr std::uint16_t stval      = 0x143;
        inline constexpr std::uint16_t sip        = 0x144;
        /// Sstc：监督模式定时器比较值，到点直接置起 STIP
        inline constexpr std::uint16_t stimecmp  = 0x14D;
        inline constexpr std::uint16_t stimecmph = 0x15D; ///< RV32 高半部
        inline constexpr std::uint16_t satp      = 0x180;

        // ---- 机器级 ----
        inline constexpr std::uint16_t mstatus    = 0x300;
        inline constexpr std::uint16_t misa       = 0x301;
        inline constexpr std::uint16_t medeleg    = 0x302;
        inline constexpr std::uint16_t mideleg    = 0x303;
        inline constexpr std::uint16_t mie        = 0x304;
        inline constexpr std::uint16_t mtvec      = 0x305;
        inline constexpr std::uint16_t mcounteren = 0x306;
        /// Sstc 的开关在 STCE（bit 63）；RV32 上它落在 menvcfgh 的 bit 31
        inline constexpr std::uint16_t menvcfg    = 0x30A;
        inline constexpr std::uint16_t mstateen0  = 0x30C;
        inline constexpr std::uint16_t menvcfgh   = 0x31A; ///< RV32 高半部
        inline constexpr std::uint16_t mstateen0h = 0x31C; ///< RV32 高半部
        inline constexpr std::uint16_t mscratch   = 0x340;
        inline constexpr std::uint16_t mepc       = 0x341;
        inline constexpr std::uint16_t mcause     = 0x342;
        inline constexpr std::uint16_t mtval      = 0x343;
        inline constexpr std::uint16_t mip        = 0x344;
        /// Smepmp 与加强安全域都未实现，安全配置的所有位硬连零
        inline constexpr std::uint16_t mseccfg    = 0x747;
        inline constexpr std::uint16_t mseccfgh   = 0x757; ///< RV32 高半部
        /// 机器级 0x320 是 mcountinhibit；状态与地址都归计数器组，见 zicntr.hpp

        // ---- 物理内存保护：16 条配置 + 16 条地址 ----
        inline constexpr std::uint16_t pmpcfg0  = 0x3A0;
        inline constexpr std::uint16_t pmpaddr0 = 0x3B0;

        // ---- 只读标识，一律读作零 ----
        inline constexpr std::uint16_t mvendorid  = 0xF11;
        inline constexpr std::uint16_t marchid    = 0xF12;
        inline constexpr std::uint16_t mimpid     = 0xF13;
        inline constexpr std::uint16_t mhartid    = 0xF14;
        inline constexpr std::uint16_t mconfigptr = 0xF15;
    } // namespace csr_addr

    /// mstatus 的位。基础控制位由平台可写掩码限制，FS / VS 随扩展动态存在。
    namespace status_bits {
        inline constexpr std::uint64_t sie  = 1ull << 1;
        inline constexpr std::uint64_t mie  = 1ull << 3;
        inline constexpr std::uint64_t spie = 1ull << 5;
        inline constexpr std::uint64_t mpie = 1ull << 7;
        inline constexpr std::uint64_t spp  = 1ull << 8;
        inline constexpr std::uint64_t mpp  = 3ull << 11;
        inline constexpr std::uint64_t mprv = 1ull << 17;
        inline constexpr std::uint64_t sum  = 1ull << 18;
        inline constexpr std::uint64_t mxr  = 1ull << 19;
        inline constexpr std::uint64_t tvm  = 1ull << 20;
        inline constexpr std::uint64_t tw   = 1ull << 21;
        inline constexpr std::uint64_t tsr  = 1ull << 22;

        /// FS / VS 状态字段；本机将可用的非 Off 状态归一化为 Dirty。
        inline constexpr std::uint64_t fs = 3ull << 13;
        inline constexpr std::uint64_t vs = 3ull << 9;
        /// UXL 只出现在 RV64 上，值 2 表示用户态也是 64 位
        inline constexpr std::uint64_t uxl = 2ull << 32;
        /// SD 是 FS / VS / XS 的汇总，位置随位宽走：RV64 在最高位，RV32 在 bit 31
        inline constexpr std::uint64_t sd64 = 1ull << 63;
        inline constexpr std::uint64_t sd32 = 1ull << 31;

        inline constexpr std::uint64_t m_wmask = sie | mie | spie | mpie | spp | mpp | mprv | sum | mxr |
                                                 tvm | tw | tsr;
        inline constexpr std::uint64_t s_wmask = sie | spie | spp | sum | mxr;

        /// 没有监督模式时去掉监督级状态；MPRV 仍随 U-mode 是否实现而定。
        inline constexpr std::uint64_t m_wmask_nos = mie | mpie | mpp | tw;
    } // namespace status_bits

    /// 中断位；与 mip / mie 的位号一一对应
    namespace irq_bits {
        inline constexpr std::uint64_t ssip = 1ull << 1;
        inline constexpr std::uint64_t msip = 1ull << 3;
        inline constexpr std::uint64_t stip = 1ull << 5;
        inline constexpr std::uint64_t mtip = 1ull << 7;
        inline constexpr std::uint64_t seip = 1ull << 9;
        inline constexpr std::uint64_t meip = 1ull << 11;

        /// 监督级能看见的那三个；监督侧的寄存器就是机器级的切片
        inline constexpr std::uint64_t s_mask = ssip | stip | seip;
    } // namespace irq_bits

    /// 高两位为 11 的地址是只读的：读它合法，写它是非法指令
    constexpr bool csr_writable(std::uint16_t addr) noexcept {
        return ((addr >> 10) & 3u) != 3u;
    }

    /// 监督级状态。未启用 isa::mode_s 时整块不存在
    struct s_csr {
        std::uint64_t stvec      = 0;
        std::uint64_t scounteren = 0;
        std::uint64_t senvcfg    = 0;
        std::uint64_t sscratch   = 0;
        std::uint64_t sepc       = 0;
        std::uint64_t scause     = 0;
        std::uint64_t stval      = 0;
        std::uint64_t stimecmp   = ~std::uint64_t{0};
        std::uint64_t satp       = 0;
    };

    /// 特权状态的整套寄存器。三个模板参数都由扩展列表算出：
    /// XLEN 决定 UXL 与对齐约束，HasS 决定监督级那一半在不在，Misa 是算好的只读值
    template <std::uint32_t Xlen, bool HasS, std::uint64_t Misa, bool HasZicbom = false, bool HasZicboz = false>
    struct csr_file : std::conditional_t<HasS, s_csr, empty<isa::mode_s>> {
        static constexpr bool has_s = HasS;
        static constexpr bool has_zicbom = HasZicbom;
        static constexpr bool has_zicboz = HasZicboz;

        enum class cbo_inval_action : std::uint8_t { illegal, flush, invalidate };
        /// 中断原因的最高位
        static constexpr std::uint32_t interrupt_flag = 1u << 31;
        /// IALIGN=16 时 mepc 的 bit1 可写，bit0 恒零
        static constexpr std::uint64_t epc_mask = ~std::uint64_t{1};

        /// 原因号写入 xcause：中断标志在 XLEN-1 位。内部记法用 32 位的
        /// bit 31 做标记（委派与向量计算都按它走），落寄存器时搬到位。
        /// RV64 上曾经漏了这一步，中断原因读成 0x8000_0003 而非
        /// 0x8000_0000_0000_0003——固件按规范判最高位就会全军覆没
        constexpr std::uint64_t xcause(std::uint32_t cause) const noexcept {
            if constexpr (Xlen == 64)
                return (cause & interrupt_flag)
                           ? ((cause & ~interrupt_flag) | (1ull << 63))
                           : cause;
            else
                return cause;
        }

        static constexpr bool has_f = ((Misa >> 5) & 1u) != 0;
        static constexpr bool has_u = ((Misa >> 20) & 1u) != 0;
        static constexpr bool has_v = ((Misa >> 21) & 1u) != 0;
        static constexpr std::uint64_t state_wmask =
            (has_f ? status_bits::fs : 0) | (has_v ? status_bits::vs : 0);
        static constexpr std::uint64_t supervisor_wmask = status_bits::s_wmask | state_wmask;
        static constexpr std::uint64_t initial_status = state_wmask;

        /// 可写的位随特权级和已实现的扩展状态而不同。
        static constexpr std::uint64_t wmask =
            (HasS ? status_bits::m_wmask
                  : (status_bits::m_wmask_nos | (has_u ? status_bits::mprv : 0))) | state_wmask;

        // ---------------------------------------------------------- 特权级

        bool floating_state_enabled() const noexcept {
            if constexpr (!has_f)
                return true;
            else
                return (status_ & status_bits::fs) != 0;
        }

        bool vector_state_enabled() const noexcept {
            if constexpr (!has_v)
                return true;
            else
                return (status_ & status_bits::vs) != 0;
        }

        mode level() const noexcept {
            return static_cast<mode>(level_);
        }

        void set_level(mode p) noexcept {
            level_ = static_cast<std::uint8_t>(p);
        }

        /// 数据访存的有效级：机器模式置起 MPRV 时降到 MPP，取指仍按当前级
        mode data_level() const noexcept {
            if (level_ == static_cast<std::uint8_t>(mode_m) && (status_ & status_bits::mprv))
                return static_cast<mode>(mpp_of(status_));
            return level();
        }

        bool sum() const noexcept {
            return (status_ & status_bits::sum) != 0;
        }
        bool mxr() const noexcept {
            return (status_ & status_bits::mxr) != 0;
        }
        bool mprv() const noexcept {
            return (status_ & status_bits::mprv) != 0;
        }
        bool tvm() const noexcept {
            return (status_ & status_bits::tvm) != 0;
        }
        bool tw() const noexcept {
            return (status_ & status_bits::tw) != 0;
        }
        bool tsr() const noexcept {
            return (status_ & status_bits::tsr) != 0;
        }

        /// Sstc：只有这一位打开了，监督级才看得见 stimecmp、才会按它置起 STIP。
        /// 访问权还要再过一道 mcounteren.TM，判定在 stimecmp_visible 里
        bool stce() const noexcept {
            return (menvcfg_ & envcfg_stce) != 0;
        }

        /// CBO privilege controls. M always has access when the corresponding extension
        /// exists. menvcfg gates S/U access; when S exists, U must also pass senvcfg.
        bool cbo_can_clean_flush() const noexcept {
            if constexpr (!HasZicbom)
                return false;
            const mode p = level();
            if (p == mode_m)
                return true;
            if ((menvcfg_ & envcfg_cbcfe) == 0)
                return false;
            if (p == mode_s)
                return true;
            if (p == mode_u) {
                if constexpr (HasS)
                    return (normalize_envcfg(this->senvcfg, false) & envcfg_cbcfe) != 0;
                else
                    return true;
            }
            return false;
        }

        bool cbo_can_zero() const noexcept {
            if constexpr (!HasZicboz)
                return false;
            const mode p = level();
            if (p == mode_m)
                return true;
            if ((menvcfg_ & envcfg_cbze) == 0)
                return false;
            if (p == mode_s)
                return true;
            if (p == mode_u) {
                if constexpr (HasS)
                    return (normalize_envcfg(this->senvcfg, false) & envcfg_cbze) != 0;
                else
                    return true;
            }
            return false;
        }

        cbo_inval_action cbo_inval_permission() const noexcept {
            if constexpr (!HasZicbom)
                return cbo_inval_action::illegal;
            const mode p = level();
            if (p == mode_m)
                return cbo_inval_action::invalidate;
            const std::uint64_t m = (menvcfg_ & envcfg_cbie) >> 4;
            if (p == mode_s)
                return cbie_action(m);
            if (p == mode_u) {
                if constexpr (HasS)
                    return combine_cbie(m, (normalize_envcfg(this->senvcfg, false) & envcfg_cbie) >> 4);
                else
                    return cbie_action(m);
            }
            return cbo_inval_action::illegal;
        }

        /// 有没有「已挂起且在 mie 里使能」的中断。WFI 用它判断能否结束等待：
        /// 规范不要求全局使能位也打开——挂起但被 MIE / SIE 挡住的中断同样要唤醒
        bool irq_requested() const noexcept {
            return (mip_ & mie_) != 0;
        }

        /// 等待中断的停机状态。它是处理器状态，不是某个 CSR 的字段：
        /// WFI 置起，单步入口在中断到来时清掉并让指令退休
        bool waiting() const noexcept {
            return waiting_;
        }
        void wait() noexcept {
            waiting_ = true;
        }
        void clear_wait() noexcept {
            waiting_ = false;
        }

        /// 宿主唤醒是一次性事件，下一次单步消费掉；不在等待态时调用方不会置起
        void request_wake() noexcept {
            wake_ = true;
        }
        bool consume_wake() noexcept {
            const bool v = wake_;
            wake_       = false;
            return v;
        }

        // ---------------------------------------------------------- 现场

        std::uint64_t satp_value() const noexcept
            requires HasS
        {
            return this->satp;
        }

        std::uint64_t mstatus() const noexcept {
            return status_value();
        }

        std::uint64_t mip() const noexcept {
            return mip_;
        }

        std::uint64_t mtvec() const noexcept {
            return mtvec_;
        }

        /// 改写定时器比较值的那一侧：STIP 由 time 与 stimecmp 的比较直接产生
        std::uint64_t stimecmp_value() const noexcept
            requires HasS
        {
            return this->stimecmp;
        }

        // ---------------------------------------------------------- CSR 入口

        /// 地址是否对当前级可见；不可见按非法指令处理
        bool accessible(std::uint16_t addr) const noexcept {
            if (((addr >> 8) & 3u) <= level_)
                return true;
            // 用户计数器 CSR 地址编码为只读机器级，但通过 counteren 开放给下一已实现特权级。
            if constexpr (HasS || ((Misa & (std::uint64_t{1} << 20)) != 0)) {
                return (addr >= 0xC00 && addr <= 0xC1F) ||
                       (addr >= 0xC80 && addr <= 0xC9F);
            }
            return false;
        }

        /// 计数器可见性：mcounteren 控制 S/U；实现 S-mode 时，U 还要通过 scounteren。
        /// U-only 配置直接由 mcounteren 控制 U-mode。
        bool counter_ok(unsigned idx) const noexcept {
            if (level_ == static_cast<std::uint8_t>(mode_m))
                return true;
            const std::uint64_t bit = std::uint64_t{1} << idx;
            if ((mcounteren_ & bit) == 0)
                return false;
            if constexpr (HasS) {
                if (level_ == static_cast<std::uint8_t>(mode_s))
                    return true;
                return (this->scounteren & bit) != 0;
            }
            return level_ == static_cast<std::uint8_t>(mode_u) &&
                   ((Misa & (std::uint64_t{1} << 20)) != 0);
        }

        bool read(std::uint16_t addr, std::uint64_t& out) const noexcept {
            if (!accessible(addr))
                return false;
            switch (addr) {
            case csr_addr::mstatus: out = status_value(); return true;
            case csr_addr::misa: out = Misa; return true;
            case csr_addr::medeleg: out = medeleg_; return true;
            case csr_addr::mideleg: out = delegated_irqs(); return true;
            case csr_addr::mie: out = mie_; return true;
            case csr_addr::mtvec: out = mtvec_; return true;
            case csr_addr::mcounteren: out = mcounteren_; return true;
            case csr_addr::menvcfg: out = half_view(menvcfg_, false); return true;
            // 没有实现的可选状态与安全域：WARL 寄存器读出来恒为零
            case csr_addr::mstateen0:
            case csr_addr::mseccfg: out = 0; return true;
            case csr_addr::mscratch: out = mscratch_; return true;
            case csr_addr::mepc: out = mepc_; return true;
            case csr_addr::mcause: out = mcause_; return true;
            case csr_addr::mtval: out = mtval_; return true;
            case csr_addr::mip: out = mip_; return true;
            case csr_addr::mvendorid:
            case csr_addr::marchid:
            case csr_addr::mimpid:
            case csr_addr::mhartid:
            case csr_addr::mconfigptr: out = 0; return true;
            // 高半部只在 RV32 上存在；RV64 上这些地址不是寄存器，读它要报非法指令
            case csr_addr::menvcfgh:
                if constexpr (Xlen == 32) { out = half_view(menvcfg_, true); return true; }
                return false;
            case csr_addr::mstateen0h:
            case csr_addr::mseccfgh:
                if constexpr (Xlen == 32) { out = 0; return true; }
                return false;
            default: break;
            }

            if constexpr (HasS) {
                switch (addr) {
                // UXL 与 SD 是 sstatus 切片里的只读字段；FS / VS 在对应扩展
                // 存在时可由 S 模式读写。
                case csr_addr::sstatus:
                    out = status_value() & s_status_view();
                    return true;
                case csr_addr::sie: out = mie_ & irq_bits::s_mask; return true;
                case csr_addr::stvec: out = this->stvec; return true;
                case csr_addr::scounteren: out = this->scounteren; return true;
                case csr_addr::senvcfg: out = this->senvcfg & senvcfg_wmask; return true;
                case csr_addr::sscratch: out = this->sscratch; return true;
                case csr_addr::sepc: out = this->sepc; return true;
                case csr_addr::scause: out = this->scause; return true;
                case csr_addr::stval: out = this->stval; return true;
                case csr_addr::sip: out = mip_ & irq_bits::s_mask; return true;
                case csr_addr::sstateen0: out = 0; return true;
                case csr_addr::sstateen0h:
                    if constexpr (Xlen == 32) { out = 0; return true; }
                    return false;
                case csr_addr::stimecmp:
                    if (!stimecmp_visible())
                        return false;
                    out = half_view(this->stimecmp, false);
                    return true;
                case csr_addr::stimecmph:
                    if constexpr (Xlen == 32) {
                        if (!stimecmp_visible())
                            return false;
                        out = half_view(this->stimecmp, true);
                        return true;
                    }
                    return false;
                // TVM 置起时把翻页开关收归机器模式：监督级读 satp 视为不存在
                case csr_addr::satp:
                    if (level_ == static_cast<std::uint8_t>(mode_s) && tvm())
                        return false;
                    out = this->satp;
                    return true;
                default: break;
                }
            }
            return false;
        }

        bool write(std::uint16_t addr, std::uint64_t v) noexcept {
            if (!accessible(addr) || !csr_writable(addr))
                return false;

            switch (addr) {
            case csr_addr::mstatus: status_ = normalize(v & wmask); return true;
            // misa 只读：写入被忽略，但不报非法指令
            case csr_addr::misa: return true;
            case csr_addr::medeleg: medeleg_ = v & medeleg_mask; return true;
            // 只有 S 级三位可委派；机器级中断的委派位按规范不许硬连一，
            // 标准用途里也不存在，读回来恒零
            case csr_addr::mideleg: mideleg_ = v & irq_bits::s_mask; return true;
            case csr_addr::mie: mie_ = v & mie_mask; return true;
            case csr_addr::mtvec: mtvec_ = tvec_of(v); return true;
            case csr_addr::mcounteren: mcounteren_ = v; return true;
            case csr_addr::menvcfg:
            case csr_addr::menvcfgh: {
                if constexpr (Xlen == 64) {
                    if (addr == csr_addr::menvcfgh)
                        return false;
                }
                // 只保留平台已实现的 STCE 与按扩展能力启用的 CMO 控制位
                menvcfg_ = normalize_envcfg(half_merge(menvcfg_, v, addr == csr_addr::menvcfgh), true);
                timer_dirty_ = true;
                return true;
            }
            // 恒零的 WARL 寄存器：写合法但不保留任何位
            case csr_addr::mstateen0:
            case csr_addr::mstateen0h:
            case csr_addr::mseccfg:
            case csr_addr::mseccfgh: {
                if constexpr (Xlen == 64) {
                    if (addr == csr_addr::mstateen0h || addr == csr_addr::mseccfgh)
                        return false;
                }
                return true;
            }
            case csr_addr::mscratch: mscratch_ = v; return true;
            case csr_addr::mepc: mepc_ = v & epc_mask; return true;
            case csr_addr::mcause: mcause_ = v; return true;
            case csr_addr::mtval: mtval_ = v; return true;
            // 定时器与外部中断由平台驱动，软件只能自己置起软件中断
            case csr_addr::mip: mip_ = (mip_ & ~mip_wmask) | (v & mip_wmask); return true;
            default: break;
            }

            if constexpr (HasS) {
                switch (addr) {
                case csr_addr::sstatus:
                    status_ = normalize((status_ & ~supervisor_wmask) | (v & supervisor_wmask));
                    return true;
                case csr_addr::sie: {
                    const std::uint64_t bits = v & irq_bits::s_mask;
                    mie_                     = (mie_ & ~irq_bits::s_mask) | bits;
                    return true;
                }
                case csr_addr::stvec: this->stvec = tvec_of(v); return true;
                case csr_addr::scounteren: this->scounteren = v; return true;
                case csr_addr::senvcfg: this->senvcfg = normalize_envcfg(v, false); return true;
                case csr_addr::sscratch: this->sscratch = v; return true;
                case csr_addr::sepc: this->sepc = v & epc_mask; return true;
                case csr_addr::scause: this->scause = v; return true;
                case csr_addr::stval: this->stval = v; return true;
                // sip 里软件能动的只有 SSIP，其余由平台驱动
                case csr_addr::sip:
                    mip_ = (mip_ & ~irq_bits::ssip) | (v & irq_bits::ssip);
                    return true;
                case csr_addr::sstateen0:
                case csr_addr::sstateen0h: {
                    if constexpr (Xlen == 64) {
                        if (addr == csr_addr::sstateen0h)
                            return false;
                    }
                    return true;
                }
                case csr_addr::stimecmp:
                case csr_addr::stimecmph: {
                    if constexpr (Xlen == 64) {
                        if (addr == csr_addr::stimecmph)
                            return false;
                    }
                    if (!stimecmp_visible())
                        return false;
                    this->stimecmp = half_merge(this->stimecmp, v, addr == csr_addr::stimecmph);
                    timer_dirty_   = true;
                    return true;
                }
                // 同读侧：TVM 置起时监督级写 satp 视为不存在
                case csr_addr::satp:
                    if (level_ == static_cast<std::uint8_t>(mode_s) && tvm())
                        return false;
                    // Unsupported MODE makes the entire write have no effect.
                    // Do not partially retain the new ASID or PPN.
                    if (!satp_mode_supported(v))
                        return true;
                    this->satp = satp_of(v);
                    return true;
                default: break;
                }
            }
            return false;
        }

        // ---------------------------------------------------------- 陷入层

        /// 该原因是否被委派给监督模式。机器模式自己出错时一律不委派
        bool delegated(std::uint32_t cause, bool interrupt) const noexcept {
            if constexpr (!HasS) {
                return false;
            } else {
                if (level_ == static_cast<std::uint8_t>(mode_m))
                    return false;
                const std::uint32_t idx  = cause & ~interrupt_flag;
                const std::uint64_t mask = interrupt ? delegated_irqs() : medeleg_;
                return idx < 64 && ((mask >> idx) & 1) != 0;
            }
        }

        /// sstatus 里 UXL 字段的可见范围：RV64 且用户模式存在时才是活的
        constexpr std::uint64_t s_uxl_shadow() const noexcept {
            if constexpr (Xlen == 64 && HasS && ((Misa >> 20) & 1) != 0)
                return status_bits::uxl;
            else
                return 0;
        }

        /// sstatus 的读视图 = 可写位 + 几个只读汇总位。FS / VS 状态与 SD 都在这里，
        /// 它们是内核判断「浮点寄存器里有没有活值」的依据：FS / VS 为 Off
        /// 时对应状态不可访问；其余状态本机按 Dirty 报告，确保上下文切换会保存。
        constexpr std::uint64_t s_status_view() const noexcept {
            return supervisor_wmask | (Xlen == 64 ? status_bits::sd64 : status_bits::sd32) |
                   s_uxl_shadow();
        }

        /// mideleg 的有效值。规范允许把低级中断位硬连为一，但 qemu 与上游
        /// 测试都按「可写」实现——M 模式开着 MIE 也要能收 S 级中断，所以
        /// 这里不做硬连，S 级三位交给软件写
        std::uint64_t delegated_irqs() const noexcept {
            return mideleg_;
        }

        /// 陷入入口：现场存进目标级的四个寄存器，并切换特权级
        void enter(std::uint32_t cause, std::uint64_t tval, std::uint64_t epc, bool to_supervisor) noexcept {
            if constexpr (HasS) {
                if (to_supervisor) {
                    this->sepc   = epc & epc_mask;
                    this->scause = xcause(cause);
                    this->stval  = tval;
                    std::uint64_t s = status_ & ~(status_bits::spp | status_bits::spie | status_bits::sie);
                    if (level_ == static_cast<std::uint8_t>(mode_s))
                        s |= status_bits::spp;
                    if ((status_ & status_bits::sie) != 0)
                        s |= status_bits::spie;
                    status_ = normalize(s);
                    level_  = static_cast<std::uint8_t>(mode_s);
                    return;
                }
            }
            mepc_   = epc & epc_mask;
            mcause_ = xcause(cause);
            mtval_  = tval;
            std::uint64_t s = status_ & ~(status_bits::mpp | status_bits::mpie | status_bits::mie);
            s |= static_cast<std::uint64_t>(level_) << 11;
            if ((status_ & status_bits::mie) != 0)
                s |= status_bits::mpie;
            status_ = normalize(s);
            level_  = static_cast<std::uint8_t>(mode_m);
        }

        /// 陷入向量：低两位是模式。中断可以按原因号摊开，异常一律用基址
        /// 陷入入口：向量模式（tvec[0]=1）只对中断生效，异常一律走基址。
        /// 向量 mtvec 是机器级自身的能力，与监督模式存不存无关
        std::uint64_t vector(std::uint32_t cause, bool interrupt, bool to_supervisor) const noexcept {
            std::uint64_t base = mtvec_;
            if constexpr (HasS) {
                if (to_supervisor)
                    base = this->stvec;
            }
            if (interrupt && mode_of(base) == 1)
                return (base & ~std::uint64_t{3}) +
                       static_cast<std::uint64_t>(cause & ~interrupt_flag) * 4;
            return base & ~std::uint64_t{3};
        }

        /// MRET：回到 MPP，恢复中断使能；回到非机器模式时 MPRV 一并清掉
        std::uint64_t leave_machine() noexcept {
            const mode    to = static_cast<mode>(mpp_of(status_));
            std::uint64_t s  = status_ & ~(status_bits::mie | status_bits::mpie | status_bits::mpp);
            if ((status_ & status_bits::mpie) != 0)
                s |= status_bits::mie;
            s |= status_bits::mpie;
            if (to != mode_m)
                s &= ~status_bits::mprv;
            status_ = normalize(s);
            level_  = static_cast<std::uint8_t>(to);
            return mepc_ & epc_mask;
        }

        /// SRET：回到 SPP。最低特权级是用户模式，SPP=0 就回用户态
        std::uint64_t leave_supervisor() noexcept {
            if constexpr (!HasS) {
                return 0;
            } else {
                const bool    back_to_s = (status_ & status_bits::spp) != 0;
                std::uint64_t s = status_ & ~(status_bits::sie | status_bits::spie | status_bits::spp);
                if ((status_ & status_bits::spie) != 0)
                    s |= status_bits::sie;
                s |= status_bits::spie;
                if (!back_to_s)
                    s &= ~status_bits::mprv;
                status_ = normalize(s);
                level_  = static_cast<std::uint8_t>(back_to_s ? mode_s : mode_u);
                return this->sepc & epc_mask;
            }
        }

        /// 定时器比较条件被软件改过：写 stimecmp 或 menvcfg.STCE 都算。
        /// 判定按步数摊薄，但软件刚设完比较值就应当按新值比较，
        /// 不能等满一个采样周期
        bool timer_dirty() const noexcept {
            return timer_dirty_;
        }
        void clear_timer_dirty() noexcept {
            timer_dirty_ = false;
        }

        /// 置起或清除某一个中断位；定时器与外部设备用它驱动 mip
        void set_pending(std::uint64_t bit, bool on) noexcept {
            if constexpr (!HasS)
                bit &= ~irq_bits::s_mask;
            if (on)
                mip_ |= bit;
            else
                mip_ &= ~bit;
        }

        /// 当前该交付的中断原因号（带中断标志），没有则返回 0。
        /// 全局使能只在自己那一级生效：在机器模式看 MIE，在监督模式看 SIE，
        /// 而在更低一级执行时两者都不设防——陷入本身就会关掉目标级的中断
        std::uint32_t pending() const noexcept {
            const std::uint64_t live = mip_ & mie_;
            if (live == 0)
                return 0;

            const bool in_m = level_ == static_cast<std::uint8_t>(mode_m);
            const bool m_on = !in_m || (status_ & status_bits::mie) != 0;
            const bool s_on = level_ != static_cast<std::uint8_t>(mode_s) ||
                              (status_ & status_bits::sie) != 0;

                // 规范给的优先级：外部 > 软件 > 定时器，同级里机器模式优先。
                // S 级那三位由硬连的委派位决定去向
                constexpr std::uint64_t order[] = {irq_bits::meip, irq_bits::msip, irq_bits::mtip,
                                                   irq_bits::seip, irq_bits::ssip, irq_bits::stip};
                for (const std::uint64_t bit : order) {
                    if ((live & bit) == 0)
                        continue;
                    const bool to_s = (bit & irq_bits::s_mask) != 0 &&
                                      (delegated_irqs() & bit) != 0;
                if (to_s ? (!in_m && s_on) : m_on)
                    return static_cast<std::uint32_t>(std::countr_zero(bit)) | interrupt_flag;
            }
            return 0;
        }

    private:
        /// stimecmp 的可见性：机器级不受约束；低于机器级要同时过 STCE 与
        /// mcounteren.TM。后者是 Sstc 的要求——time 一族是可被屏蔽的共享时基，
        /// 关掉可见性时不该留一个能绕过它编程定时器的口子
        bool stimecmp_visible() const noexcept {
            return level_ == static_cast<std::uint8_t>(mode_m) || (stce() && counter_ok(1));
        }

        /// menvcfg 里唯一真正接线的位。RV32 上它排在 menvcfgh 的 bit 31，
        /// 存进同一个 64 位字段后仍是 bit 63，两级不必写两套判定
        static constexpr std::uint64_t envcfg_stce  = 1ull << 63;
        static constexpr std::uint64_t envcfg_cbie  = 3ull << 4;
        static constexpr std::uint64_t envcfg_cbcfe = 1ull << 6;
        static constexpr std::uint64_t envcfg_cbze  = 1ull << 7;
        static constexpr std::uint64_t envcfg_cmo_mask =
            (HasZicbom ? (envcfg_cbie | envcfg_cbcfe) : 0) | (HasZicboz ? envcfg_cbze : 0);
        static constexpr std::uint64_t menvcfg_wmask = envcfg_stce | envcfg_cmo_mask;
        static constexpr std::uint64_t senvcfg_wmask = envcfg_cmo_mask;
        static constexpr std::uint64_t low_half    = 0xFFFF'FFFFull;

        static constexpr std::uint64_t normalize_envcfg(std::uint64_t value, bool machine) noexcept {
            value &= machine ? menvcfg_wmask : senvcfg_wmask;
            // CBIE=10 is reserved. WARL coerces it to the legal disabled encoding 00.
            if constexpr (HasZicbom)
                if ((value & envcfg_cbie) == (2ull << 4))
                    value &= ~envcfg_cbie;
            return value;
        }

        static constexpr cbo_inval_action cbie_action(std::uint64_t value) noexcept {
            return value == 3 ? cbo_inval_action::invalidate
                              : value == 1 ? cbo_inval_action::flush : cbo_inval_action::illegal;
        }

        static constexpr cbo_inval_action combine_cbie(std::uint64_t machine,
                                                        std::uint64_t supervisor) noexcept {
            if (machine == 0 || supervisor == 0 || machine == 2 || supervisor == 2)
                return cbo_inval_action::illegal;
            if (machine == 1 || supervisor == 1)
                return cbo_inval_action::flush;
            return cbo_inval_action::invalidate;
        }

        /// RV32 的几个 64 位寄存器拆成高低两个 32 位视图；RV64 直接给整值
        static constexpr std::uint64_t half_view(std::uint64_t v, [[maybe_unused]] bool high) noexcept {
            if constexpr (Xlen == 32)
                return high ? v >> 32 : v & low_half;
            else
                return v;
        }

        static constexpr std::uint64_t half_merge(std::uint64_t cur, std::uint64_t v,
                                                  [[maybe_unused]] bool high) noexcept {
            if constexpr (Xlen == 32) {
                const std::uint64_t part = v & low_half;
                return high ? (cur & low_half) | (part << 32) : (cur & ~low_half) | part;
            } else {
                return v;
            }
        }

        static constexpr std::uint64_t mpp_of(std::uint64_t s) noexcept {
            const std::uint64_t v = (s >> 11) & 3;
            // 保留编码 2 收敛到机器模式：宁可要权限高的那个，也不要含糊状态
            return v == 2 ? 3 : v;
        }

        static constexpr std::uint64_t mode_of(std::uint64_t tvec) noexcept {
            const std::uint64_t m = tvec & 3;
            return m <= 1 ? m : 0;
        }

        /// MODE >= 2 属保留编码，收敛到 direct
        static constexpr std::uint64_t tvec_of(std::uint64_t v) noexcept {
            return (v & ~std::uint64_t{3}) | mode_of(v);
        }

        /// MPP 的保留编码在写入口一次收敛完
        static constexpr std::uint64_t normalize(std::uint64_t s) noexcept {
            s = (s & ~status_bits::mpp) | (mpp_of(s) << 11);
            if constexpr (has_f) {
                if ((s & status_bits::fs) != 0)
                    s = (s & ~status_bits::fs) | status_bits::fs;
            } else {
                s &= ~status_bits::fs;
            }
            if constexpr (has_v) {
                if ((s & status_bits::vs) != 0)
                    s = (s & ~status_bits::vs) | status_bits::vs;
            } else {
                s &= ~status_bits::vs;
            }
            return s & ~(status_bits::sd64 | status_bits::sd32 | status_bits::uxl);
        }

        /// mstatus 的读值：已实现的 FS / VS 状态加上 UXL 与 SD 汇总字段。
        /// 未实现的扩展状态字段读作零；RV64 用户模式的 UXL 固定为 2。
        std::uint64_t status_value() const noexcept {
            const std::uint64_t sd =
                ((status_ & status_bits::fs) == status_bits::fs ||
                 (status_ & status_bits::vs) == status_bits::vs)
                    ? (Xlen == 64 ? status_bits::sd64 : status_bits::sd32)
                    : 0;
            const std::uint64_t uxl = (Xlen == 64 && has_u) ? status_bits::uxl : 0;
            return (status_ & ~(status_bits::sd64 | status_bits::sd32 | status_bits::uxl)) |
                   sd | uxl;
        }

        /// 第 11 位是机器模式自己发起的环境调用，不能委派
        static constexpr std::uint64_t medeleg_mask = 0xF7FF;
        static constexpr std::uint64_t mie_mask = irq_bits::msip | irq_bits::mtip | irq_bits::meip |
            (HasS ? irq_bits::s_mask : 0);
        static constexpr std::uint64_t mip_wmask = irq_bits::msip |
            (HasS ? irq_bits::ssip : 0);

        /// satp.MODE 仅支持 Bare 与本实现的分页模式。按规范，写入不支持的
        /// MODE 时整个 CSR 写入无效果。ASIDLEN=16（RV64）/9（RV32），均完整保留。
        static constexpr bool satp_mode_supported(std::uint64_t v) noexcept {
            if constexpr (Xlen == 64) {
                constexpr std::uint64_t mode_mask = 0xFull << 60;
                constexpr std::uint64_t sv39_mode = 8ull << 60;
                const std::uint64_t mode = v & mode_mask;
                return mode == 0 || mode == sv39_mode;
            } else {
                // RV32 MODE is one bit: Bare=0 and Sv32=1 are both supported.
                return true;
            }
        }

        static constexpr std::uint64_t satp_of(std::uint64_t v) noexcept {
            if constexpr (Xlen == 64) {
                constexpr std::uint64_t mode_mask = 0xFull << 60;
                constexpr std::uint64_t asid_mask = 0xFFFFull << 44;
                constexpr std::uint64_t ppn_mask = (1ull << 44) - 1;
                return v & (mode_mask | asid_mask | ppn_mask);
            } else {
                constexpr std::uint64_t mode_mask = 1ull << 31;
                constexpr std::uint64_t asid_mask = 0x1FFull << 22;
                constexpr std::uint64_t ppn_mask = (1ull << 22) - 1;
                return v & (mode_mask | asid_mask | ppn_mask);
            }
        }

        std::uint8_t  level_      = static_cast<std::uint8_t>(mode_m);
        /// 等待中断的停机状态；WFI 置起，单步入口在唤醒时清掉
        bool          waiting_    = false;
        /// 宿主一次性唤醒标志，跟着特权级一起被裁掉
        bool          wake_       = false;
        std::uint64_t status_     = initial_status;
        std::uint64_t medeleg_    = 0;
        std::uint64_t mideleg_    = 0;
        std::uint64_t mie_        = 0;
        std::uint64_t mtvec_      = 0;
        std::uint64_t mcounteren_ = 0;
        std::uint64_t menvcfg_    = 0;
        std::uint64_t mscratch_   = 0;
        std::uint64_t mepc_       = 0;
        std::uint64_t mcause_     = 0;
        std::uint64_t mtval_      = 0;
        std::uint64_t mip_        = 0;
        /// 定时器比较条件被改过；初值置起，让第一拍就按当下取值比较一次
        bool          timer_dirty_ = true;
    };

} // namespace cvm2::detail::reg
