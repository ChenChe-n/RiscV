#pragma once

/// 控制状态寄存器的读写指令：三个寄存器版与三个立即数版。
/// 状态在寄存器组里；未启用该扩展时这六条编码不在表中。
///
/// 地址分四家：特权寄存器文件、物理内存保护的条目、只读计数器、浮点状态。
/// 前三者都要先过特权级判定——地址高两位编码了可见级，读只读地址是合法的，
/// 写才是非法指令（所以 csrrs / csrrc 的源为零时整条不写，也就不报错）。

#include <cstdint>
#include <type_traits>

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/cpu/exec/modules/skeleton.hpp"
#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/deliver.hpp"
#include "cvm2/cpu/reg/fp.hpp"
#include "cvm2/cpu/reg/csr.hpp"
#include "cvm2/cpu/reg/counters.hpp"
#include "cvm2/cpu/reg/stateen.hpp"
#include "cvm2/core/time.hpp"
#include "cvm2/core/trap.hpp"

namespace cvm2::detail::exec {

    namespace zicsr {

        /// CSR 地址是 inst[31:20] 的 12 位无符号数，不是 I 型立即数：
        /// 走 I::decode 会被符号扩展，0xF11 之类变成负数
        inline constexpr cvm2::detail::bits::bit_span csr_addr_bits = {20, 32};

        namespace detail {

            namespace ca = ::cvm2::detail::reg::csr_addr;

            /// 写回方式：整值替换 / 置位 / 清位
            enum class write_mode { swap, set, clear };

            /// Mem 是否带物理内存保护；带则 pmpcfg / pmpaddr 落在这里
            template <class Mem>
            inline constexpr bool has_pmp = ::cvm2::detail::memory::has_pmp<Mem>;

            /// 计数器号：0 周期、1 时间、2 退休数；不是计数器返回 -1。
            /// HPM 范围只有 HasHpm=true 的实例才会进入编译结果。
            template <bool HasHpm>
            constexpr int counter_index(std::uint16_t addr) noexcept {
                switch (addr) {
                case ::cvm2::detail::reg::csr_addr::cycle:
                case ::cvm2::detail::reg::csr_addr::cycleh: return 0;
                case ::cvm2::detail::reg::csr_addr::time:
                case ::cvm2::detail::reg::csr_addr::timeh: return 1;
                case ::cvm2::detail::reg::csr_addr::instret:
                case ::cvm2::detail::reg::csr_addr::instreth: return 2;
                default: break;
                }
                if constexpr (HasHpm) {
                    // HPM 计数器的 M-mode CSR 与 U-mode 只读视图均走 counteren 门控
                    if ((addr >= 0xB03 && addr <= 0xB1F) ||
                        (addr >= 0xC03 && addr <= 0xC1F) ||
                        (addr >= 0xB83 && addr <= 0xB9F) ||
                        (addr >= 0xC83 && addr <= 0xC9F))
                        return static_cast<int>(addr & 0x1F);
                }
                return -1;
            }

            /// pmpcfg 的编号：64 位上偶数号各管 8 条，32 位上每个管 4 条
            constexpr bool pmp_cfg_slot(std::uint16_t addr, std::uint64_t xlen, unsigned& base,
                                        unsigned& per) noexcept {
                if (addr < ca::pmpcfg0 || addr >= ca::pmpcfg0 + 4)
                    return false;
                const unsigned reg = static_cast<unsigned>(addr - ca::pmpcfg0);
                per                = xlen == 32 ? 4u : 8u;
                if (xlen != 32 && (reg & 1u) != 0)
                    return false;
                base = (xlen == 32 ? reg : reg / 2) * per;
                return true;
            }

            template <class Mem>
            bool pmp_read(Mem& mem, std::uint16_t addr, std::uint64_t xlen, std::uint64_t& out) {
                if constexpr (!has_pmp<Mem>) {
                    return false;
                } else {
                    unsigned base = 0, per = 0;
                    if (pmp_cfg_slot(addr, xlen, base, per)) {
                        std::uint64_t v = 0;
                        for (unsigned i = 0; i < per; ++i)
                            v |= static_cast<std::uint64_t>(mem.pmp().cfg(base + i)) << (8 * i);
                        out = v;
                        return true;
                    }
                    if (addr >= ca::pmpaddr0 &&
                        addr < ca::pmpaddr0 + ::cvm2::detail::memory::pmp_entries) {
                        const unsigned i = static_cast<unsigned>(addr - ca::pmpaddr0);
                        out              = mem.pmp().addr(i);
                        return true;
                    }
                    return false;
                }
            }

            template <class Mem>
            bool pmp_write(Mem& mem, std::uint16_t addr, std::uint64_t xlen, std::uint64_t v) {
                if constexpr (!has_pmp<Mem>) {
                    return false;
                } else {
                    unsigned base = 0, per = 0;
                    if (pmp_cfg_slot(addr, xlen, base, per)) {
                        for (unsigned i = 0; i < per; ++i)
                            mem.pmp().set_cfg(base + i, static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
                        return true;
                    }
                    if (addr >= ca::pmpaddr0 &&
                        addr < ca::pmpaddr0 + ::cvm2::detail::memory::pmp_entries) {
                        mem.pmp().set_addr(static_cast<unsigned>(addr - ca::pmpaddr0), v);
                        return true;
                    }
                    return false;
                }
            }

            constexpr bool is_fp_csr(std::uint16_t addr) noexcept {
                return addr == ::cvm2::detail::reg::csr_fflags ||
                       addr == ::cvm2::detail::reg::csr_frm ||
                       addr == ::cvm2::detail::reg::csr_fcsr;
            }

            constexpr bool is_vector_csr(std::uint16_t addr) noexcept {
                return addr == ::cvm2::detail::reg::csr_vstart ||
                       addr == ::cvm2::detail::reg::csr_vxsat ||
                       addr == ::cvm2::detail::reg::csr_vxrm ||
                       addr == ::cvm2::detail::reg::csr_vcsr ||
                       addr == ::cvm2::detail::reg::csr_vl ||
                       addr == ::cvm2::detail::reg::csr_vtype ||
                       addr == ::cvm2::detail::reg::csr_vlenb;
            }

            template <class Regs>
            bool vector_csr_access_enabled(const Regs& c, std::uint16_t addr) {
                if (!is_vector_csr(addr))
                    return true;
                if constexpr (requires { c.csr.vector_state_enabled(); })
                    return c.csr.vector_state_enabled();
                return true;
            }

            template <class Regs>
            bool fp_csr_access_enabled(const Regs& c, std::uint16_t addr) {
                if (!is_fp_csr(addr))
                    return true;
                if constexpr (requires { c.csr.floating_state_enabled(); })
                    return c.csr.floating_state_enabled();
                return true;
            }

            /// 读：特权文件 → 物理内存保护 → 机器/只读计数器 → 浮点
            template <class Regs, class Mem, class Io>
            bool csr_read(Regs& c, Mem& mem, Io& io, std::uint16_t addr, std::uint64_t& out) {
                if constexpr (!::cvm2::detail::deliver::csr_t<Regs>::has_s) {
                    if (addr == ca::medeleg || addr == ca::mideleg)
                        return false;
                }
                if constexpr (::cvm2::detail::reg::has_freg<Regs>::value) {
                    if (!fp_csr_access_enabled(c, addr))
                        return false;
                }
                if constexpr (::cvm2::detail::reg::has_vreg<Regs>::value) {
                    if (!vector_csr_access_enabled(c, addr))
                        return false;
                }
                if (!c.csr.accessible(addr))
                    return false;
                if (c.csr.read(addr, out))
                    return true;
                if (pmp_read(mem, addr, xlen_of<Regs>, out))
                    return true;
                if constexpr (::cvm2::detail::reg::has_stateen<Regs>::value) {
                    if (::cvm2::detail::reg::stateen_csr_read(c.sten, addr, out))
                        return true;
                }
                if constexpr (::cvm2::detail::reg::has_counters<Regs>::value) {
                    if (::cvm2::detail::reg::machine_counter_csr_read(
                            c.ctr, addr, out, xlen_of<Regs> == 32))
                        return true;
                    if (::cvm2::detail::reg::counter_csr_read(c.ctr, addr, out))
                        return true;
                    const int idx = counter_index<
                        ::cvm2::detail::reg::has_hpm_counters<Regs>::value>(addr);
                    if (idx >= 0) {
                        if (!c.csr.counter_ok(static_cast<unsigned>(idx)))
                            return false;
                        // 挂了 mtime 设备就把 time 接到平台时基上，其余计数器照旧
                        if constexpr (::cvm2::detail::has_mtime<Io>) {
                            if (idx == 1 &&
                                ::cvm2::detail::reg::time_read(addr, io.mtime(),
                                                              xlen_of<Regs> == 32, out))
                                return true;
                        }
                        if (::cvm2::detail::reg::counter_read(c.ctr, addr, out,
                                                             xlen_of<Regs> == 32))
                            return true;
                    }
                    if constexpr (::cvm2::detail::reg::has_hpm_counters<Regs>::value) {
                        if (::cvm2::detail::reg::hpm_csr_read(c.ctr, addr, out,
                                                             xlen_of<Regs> == 32))
                            return true;
                    }
                    if (::cvm2::detail::reg::pmu_dbg_csr_read(addr, out))
                        return true;
                }
                if constexpr (::cvm2::detail::reg::has_freg<Regs>::value)
                    if (::cvm2::detail::reg::fp_csr_read(c.f, addr, out))
                        return true;
                if constexpr (::cvm2::detail::reg::has_vreg<Regs>::value) {
                    if (::cvm2::detail::reg::vector_csr_read(c.v.csr, addr, out)) {
                        if constexpr (xlen_of<Regs> == 32)
                            out &= 0xFFFF'FFFFull;
                        return true;
                    }
                }
                return false;
            }

            template <class Regs, class Mem>
            bool csr_write(Regs& c, Mem& mem, std::uint16_t addr, std::uint64_t v) {
                if constexpr (!::cvm2::detail::deliver::csr_t<Regs>::has_s) {
                    if (addr == ca::medeleg || addr == ca::mideleg)
                        return false;
                }
                if constexpr (::cvm2::detail::reg::has_freg<Regs>::value) {
                    if (!fp_csr_access_enabled(c, addr))
                        return false;
                }
                if constexpr (::cvm2::detail::reg::has_vreg<Regs>::value) {
                    if (!vector_csr_access_enabled(c, addr))
                        return false;
                }
                if (!c.csr.accessible(addr) || !::cvm2::detail::reg::csr_writable(addr))
                    return false;
                if (c.csr.write(addr, v))
                    return true;
                if (pmp_write(mem, addr, xlen_of<Regs>, v))
                    return true;
                if constexpr (::cvm2::detail::reg::has_stateen<Regs>::value) {
                    if (::cvm2::detail::reg::stateen_csr_write(c.sten, addr, v))
                        return true;
                }
                if constexpr (::cvm2::detail::reg::has_counters<Regs>::value) {
                    if (::cvm2::detail::reg::machine_counter_csr_write(
                            c.ctr, addr, v, xlen_of<Regs> == 32))
                        return true;
                    if (::cvm2::detail::reg::counter_csr_write(c.ctr, addr, v))
                        return true;
                    if constexpr (::cvm2::detail::reg::has_hpm_counters<Regs>::value) {
                        if (::cvm2::detail::reg::hpm_csr_write(c.ctr, addr, v,
                                                              xlen_of<Regs> == 32))
                            return true;
                    }
                    if (::cvm2::detail::reg::pmu_dbg_csr_write(addr))
                        return true;
                }
                if constexpr (::cvm2::detail::reg::has_freg<Regs>::value)
                    if (::cvm2::detail::reg::fp_csr_write(c.f, addr, v))
                        return true;
                if constexpr (::cvm2::detail::reg::has_vreg<Regs>::value) {
                    if constexpr (xlen_of<Regs> == 32)
                        if (addr == ::cvm2::detail::reg::csr_vstart)
                            v &= 0xFFFF'FFFFull;
                    return ::cvm2::detail::reg::vector_csr_write(c.v.csr, addr, v);
                }
                return false;
            }

            /// 六个 csrr* 的公共动作：按需读取旧值、计算新值、写回并推进 PC。
            /// CSRRW[I] 的 rd=x0 省掉 CSR 读取；CSR 写入仍负责校验可写权限。
            template <write_mode Mode, class Regs, class Mem, class Io>
            trap_ptr csr_update(Regs& c, Mem& mem, Io& io, std::uint32_t raw,
                                std::uint64_t src, bool write_requested) {
                const auto addr = static_cast<std::uint16_t>(field_of<csr_addr_bits>(raw));
                const auto rd   = static_cast<std::uint8_t>(field_of<enc::bits::rd>(raw));

                constexpr bool is_swap = Mode == write_mode::swap;
                const bool read_old = !is_swap || rd != 0;
                std::uint64_t old = 0;
                if (read_old && !csr_read(c, mem, io, addr, old))
                    return make_trap(illegal_instruction{raw});

                const std::uint64_t next = is_swap ? src
                                           : Mode == write_mode::set ? (old | src)
                                                                     : (old & ~src);

                // CSRRS / CSRRC 仅在 rs1 字段为 x0 时才不写 CSR
                if (write_requested) {
                    if (!csr_write(c, mem, addr, next))
                        return make_trap(illegal_instruction{raw});
                    // 改了特权级、翻译根页表或保护条目，都要让内存侧跟着走
                    ::cvm2::detail::deliver::sync(c, mem);
                }

                if (rd != 0)
                    c.x.st(rd, static_cast<xreg_t<Regs>>(old));
                c.pc += 4;
                return nullptr;
            }

        } // namespace detail

        /// 三个寄存器版与三个立即数版只差「源从哪来」和「怎么写回」，共用一份实现
        template <detail::write_mode Mode, bool Immediate>
        struct csr_access {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs& c, Mem& mem, Io& io, std::uint32_t raw) {
                const auto rs1 = static_cast<std::uint8_t>(field_of<enc::bits::rs1>(raw));

                std::uint64_t src = 0;
                if constexpr (Immediate)
                    src = rs1; // inst[19:15] 的 5 位零扩展
                else
                    src = c.x.ld(rs1);

                constexpr bool is_swap = Mode == detail::write_mode::swap;
                return detail::csr_update<Mode, Regs>(c, mem, io, raw, src,
                                                       is_swap || rs1 != 0);
            }
        };

        /// rd = CSR，CSR = rs1
        using csrrw = csr_access<detail::write_mode::swap, false>;
        /// rd = CSR，CSR |= rs1
        using csrrs = csr_access<detail::write_mode::set, false>;
        /// rd = CSR，CSR &= ~rs1
        using csrrc = csr_access<detail::write_mode::clear, false>;
        /// 同上三条，源取 inst[19:15]
        using csrrwi = csr_access<detail::write_mode::swap, true>;
        using csrrsi = csr_access<detail::write_mode::set, true>;
        using csrrci = csr_access<detail::write_mode::clear, true>;

    } // namespace zicsr

    /// 地址占满 inst[31:20]，funct7 必须通配；六条靠 funct3 区分
    inline constexpr auto zicsr_set = merge(
        register_function<zicsr::csrrw, inst_info{0x73, 0x1, any}>(),
        register_function<zicsr::csrrs, inst_info{0x73, 0x2, any}>(),
        register_function<zicsr::csrrc, inst_info{0x73, 0x3, any}>(),
        register_function<zicsr::csrrwi, inst_info{0x73, 0x5, any}>(),
        register_function<zicsr::csrrsi, inst_info{0x73, 0x6, any}>(),
        register_function<zicsr::csrrci, inst_info{0x73, 0x7, any}>());

    template <>
    struct inst_set_of<::cvm2::isa::zicsr> {
        static constexpr auto value = zicsr_set;
    };

} // namespace cvm2::detail::exec
