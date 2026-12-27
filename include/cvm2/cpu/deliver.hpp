#pragma once

/// 陷入的交付：中断判定、异常入口、特权级返回，以及内存侧上下文的唯一同步出口。
///
/// 这一层是特权级与内存子系统之间唯一的桥。翻译上下文、保护判定要的两级有效
/// 特权级都从这里下发，别处不许直接改内存侧的状态——否则「当前在下发什么」
/// 会出现第二个真值。
///
/// 交付完一次陷入，机器已经处在规范的处理器首条指令上：现场写进目标级的寄存器，
/// 特权级切换，pc 指向向量。因此交付本身不返回值，只有「宿主必须接手」的情形
/// 才把原因交还——那是机器模式的环境调用，它的语义在机器之外。

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>
#include <variant>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/csr.hpp"
#include "cvm2/cpu/reg/counters.hpp"
#include "cvm2/core/time.hpp"
#include "cvm2/core/trap.hpp"
#include "cvm2/memory/context.hpp"
#include "cvm2/memory/pmp.hpp"

namespace cvm2::detail::deliver {

    namespace ca = ::cvm2::detail::reg::csr_addr;
    namespace ib = ::cvm2::detail::reg::irq_bits;

    /// 寄存器组里有没有特权级可分。由 reg_groups_of <isa::zicsr> 按扩展列表给出
    template <class Regs, class = void>
    struct has_privilege : std::false_type {};
    template <class Regs>
    struct has_privilege<Regs, std::void_t<decltype(Regs::has_privilege)>>
        : std::bool_constant<Regs::has_privilege> {};

    template <class Regs>
    inline constexpr bool enabled = has_privilege<Regs>::value;

    template <class Regs>
    using csr_t = std::remove_cvref_t<decltype(std::declval<Regs&>().csr)>;

    /// 陷入原因的编号。与 page_fault / memory_fault 里那几个取自同一套值，
    /// 只有这里直接给出的才写出来
    namespace cause {
        inline constexpr std::uint32_t misaligned_fetch = 0;
        inline constexpr std::uint32_t illegal          = 2;
        inline constexpr std::uint32_t breakpoint       = 3;
        inline constexpr std::uint32_t misaligned_load  = 4;
        inline constexpr std::uint32_t misaligned_store = 6;
        inline constexpr std::uint32_t ecall_u          = 8;
        inline constexpr std::uint32_t ecall_s          = 9;
        inline constexpr std::uint32_t ecall_m          = 11;
    } // namespace cause

    /// 内存侧的上下文。翻译要不要开、按哪一级查权限、保护条目怎么判，全在这里定
    template <class Regs, class Mem>
    void sync(Regs& r, Mem& mem) noexcept {
        const auto  cur = r.csr.level();
        const auto  acc = r.csr.data_level();
        if constexpr (Mem::has_ctx) {
            memory::mmu_ctx c{};
            if constexpr (csr_t<Regs>::has_s)
                c.satp = r.csr.satp_value();
            c.set_level(cur, acc);
            c.sum = r.csr.sum();
            c.mxr = r.csr.mxr();
            mem.set_ctx(c);
        } else if constexpr (memory::has_pmp<Mem>) {
            mem.set_priv(cur, acc);
        }
    }

    /// 陷入原因与陷入值：前者进 mcause / scause，后者进 mtval / stval。
    /// 环境调用不推进 pc，因此恢复点由它的长度另算，不在这里
    struct decoded {
        std::uint32_t cause = 0;
        std::uint64_t tval  = 0;
    };

    inline decoded decode(const trap& t, std::uint64_t pc, mode level) noexcept {
        if (const auto* e = std::get_if<illegal_instruction>(&t))
            return {cause::illegal, e->inst};
        if (const auto* e = std::get_if<environment_call>(&t)) {
            // 断点把出错地址交给 mtval，环境调用不交——它的语义是「主动请求」
            if (e->kind == environment_call::type::ebreak)
                return {cause::breakpoint, pc};
            const std::uint32_t c = level == mode_u ? cause::ecall_u
                                    : level == mode_s ? cause::ecall_s
                                                                      : cause::ecall_m;
            return {c, 0};
        }
        if (const auto* e = std::get_if<misaligned_fetch>(&t))
            return {cause::misaligned_fetch, e->addr};
        if (const auto* e = std::get_if<misaligned_access>(&t))
            return {e->store ? cause::misaligned_store : cause::misaligned_load, e->addr};
        if (const auto* e = std::get_if<memory_fault>(&t))
            return {e->cause(), e->addr};
        if (const auto* e = std::get_if<page_fault>(&t))
            return {e->cause(), e->vaddr};
        return {cause::illegal, 0};
    }

    /// 陷入进入使保留失效：保留成立的前提是「这条指令序列没被打断」，
    /// 而陷入正是打断。未启用原子扩展时这一整段在编译期消失
    template <class Mem>
    void drop_reservation(Mem& mem) noexcept {
        if constexpr (requires { mem.resv().clear(); })
            mem.resv().clear();
    }

    /// 现场裁决探针：可疑陷入（野地址页错误、监督级非法指令）把 pc、
    /// va 与那条指令的实际编码打到 stderr。编码是裁决的关键——
    /// 它与盘上反汇编不符即客户机内存被改写，相符而 va 与寄存器配不上
    /// 即解码或执行有洞。开关由环境变量控制， unset 时每陷阱只剩一次
    /// 指针判空的成本（陷阱本身是罕见事件）
    template <class Mem>
    void probe_suspicious(const char* what, std::uint32_t cause, std::uint64_t pc,
                          std::uint64_t va, const Mem& mem) noexcept {
        static const bool on = std::getenv("CVM_FAULT_TRACE") != nullptr;
        if (!on) [[unlikely]]
            return;
        std::fprintf(stderr, "CVM-PROBE %s cause=%u pc=%016llx va=%016llx",
                     what, static_cast<unsigned>(cause),
                     static_cast<unsigned long long>(pc),
                     static_cast<unsigned long long>(va));
        if constexpr (requires { mem.template load_code<std::uint16_t>(pc); }) {
            auto lo = mem.template load_code<std::uint16_t>(pc);
            if (!lo.err) {
                if ((lo.value & 3u) != 3u) {
                    std::fprintf(stderr, " inst=%04x(c)", lo.value);
                } else {
                    auto hi = mem.template load_code<std::uint32_t>(pc);
                    if (!hi.err)
                        std::fprintf(stderr, " inst=%08x", hi.value);
                }
            }
        }
        std::fprintf(stderr, "\n");
    }

    /// 交付一次异常。返回空表示机器已自行处理；非空表示宿主必须接手，
    /// 此时寄存器状态一律未改动——目前只有机器模式的环境调用走这条路
    template <class Regs, class Mem>
    trap_ptr deliver(Regs& r, Mem& mem, trap_ptr err) {
        const decoded   d     = decode(*err, r.pc, r.csr.level());
        const bool      to_s  = r.csr.delegated(d.cause, false);
        const std::uint64_t pc = r.pc;

        // 机器模式自己发起的陷入不再委派，也不该被宿主当成特权级的跳转——
        // 它就是宿主自己的事
        if (d.cause == cause::ecall_m)
            return err;

        // 监督级跑真实内核时的裁决点：野地址页错误与非法指令都打现场。
        // 阈值取「内核映射区之外」——sv39 内核空间从 ffffffc0_00000000 起，
        // 更高位的尾巴（…fffff000 附近）只有野指针才会到
        if (to_s && (d.cause == 13 || d.cause == 15 || d.cause == 12 || d.cause == 2)) {
            const bool wild = d.tval >= 0xffff'ffff'ffff'0000ull || d.tval < 0x1'0000ull ||
                              d.cause == 2;
            if (wild)
                probe_suspicious("page", d.cause, r.pc, d.tval, mem);
        }

        r.csr.enter(d.cause, d.tval, pc, to_s);
        r.pc = static_cast<decltype(r.pc)>(r.csr.vector(d.cause, false, to_s));
        drop_reservation(mem);
        sync(r, mem);
        return nullptr;
    }

    /// 退休之后判定一次中断；交付完这一条就停在向量上，中断因此总落在指令边界
    template <class Regs, class Mem>
    void take_interrupt(Regs& r, Mem& mem) {
        const std::uint32_t c = r.csr.pending();
        if (c == 0)
            return;
        const bool to_s = r.csr.delegated(c, true);
        r.csr.enter(c, 0, r.pc, to_s);
        r.pc = static_cast<decltype(r.pc)>(r.csr.vector(c, true, to_s));
        drop_reservation(mem);
        sync(r, mem);
    }

    /// 定时器：STIP 由时基与 stimecmp 的比较直接产生（Sstc），
    /// MTIP 由时基与 mtimecmp 的比较产生。两者都是「比较即置位」的位，软件只读。
    /// 时基有两个来源：挂了 mtime 设备就读设备，否则读计数器组那份；
    /// CSR 的 time 用同一条选取规则，两处看到的因此是同一个量。
    /// 监督级那一路受 menvcfg.STCE 约束：开关没打开时 stimecmp 对监督级
    /// 等于不存在，STIP 也不能由它产生；顺手清掉上一次可能留下的挂起位。
    /// mcounteren.TM 只管「低特权级能不能访问 stimecmp」，不影响底层比较，
    /// 所以这里不看它——关掉可见性时时基照样走，中断照样置位
    template <class Regs, class Io>
    void refresh_timer(Regs& r, const Io& io) {
        if constexpr (::cvm2::detail::has_mtime<Io> || reg::has_counters<Regs>::value) {
            std::uint64_t now = 0;
            if constexpr (::cvm2::detail::has_mtime<Io>)
                now = io.mtime_sampled(); // 判定走摊薄采样，读真值在 CSR time 那边
            else
                now = r.ctr.time_now();
            if constexpr (csr_t<Regs>::has_s)
                r.csr.set_pending(ib::stip, r.csr.stce() && now >= r.csr.stimecmp_value());
            if constexpr (requires { io.mtimecmp; })
                r.csr.set_pending(ib::mtip, now >= io.mtimecmp);
        }
    }

} // namespace cvm2::detail::deliver
