#pragma once

/// Smstateen：状态使能寄存器组。四个 mstateen（M 态）与四个 sstateen
/// （S/U 态，受 mstateen0 的门控语义约束）。本库当前没有 stateen 覆盖的
/// 状态需要把守（无 Hypervisor、无高级 PMU 面），所以寄存器按完整
/// WARL 实现：写了什么读回什么，门控语义暂无可把守的对象——
/// 这正是 qemu 对实现了 Smstateen 但功能未开的机器的行为。
/// 固件（OpenSBI）冷启动会无条件写 mstateen0-3，没有这组 CSR 就
/// 非法指令停机；hstateen 仅 Hypervisor 扩展在场才有，本库未实现 H。

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/isa/isa.hpp"

#include "cvm2/cpu/reg/csr.hpp"

namespace cvm2::detail::reg {

    // 地址常量复用 csr.hpp 的 csr_addr：mstateen0-3 = 0x30C-0x30F，
    // sstateen0-3 = 0x10C-0x10F（S 态段）

    struct stateen {
        std::uint64_t m[4] = {}; ///< mstateen0-3
        std::uint64_t s[4] = {}; ///< sstateen0-3
    };

    template <class... Ext>
    struct reg_groups_of<isa::smstateen, Ext...> {
        static constexpr bool present = true;
        stateen              sten;
    };

    /// 寄存器组是否带 stateen 槽——控制状态指令层据此接线
    template <class Regs, class = void>
    struct has_stateen : std::false_type {};
    template <class Regs>
    struct has_stateen<Regs, std::void_t<decltype(std::declval<Regs&>().sten)>>
        : std::true_type {};

    /// mstateen0-3：M 态专用，地址段判定已把守住特权
    inline bool stateen_csr_read(const stateen& st, std::uint16_t addr,
                                 std::uint64_t& out) noexcept {
        if (addr >= csr_addr::mstateen0 && addr < csr_addr::mstateen0 + 4) {
            out = st.m[addr - csr_addr::mstateen0];
            return true;
        }
        if (addr >= csr_addr::sstateen0 && addr < csr_addr::sstateen0 + 4) {
            out = st.s[addr - csr_addr::sstateen0];
            return true;
        }
        return false;
    }

    inline bool stateen_csr_write(stateen& st, std::uint16_t addr, std::uint64_t v) noexcept {
        if (addr >= csr_addr::mstateen0 && addr < csr_addr::mstateen0 + 4) {
            st.m[addr - csr_addr::mstateen0] = v;
            return true;
        }
        if (addr >= csr_addr::sstateen0 && addr < csr_addr::sstateen0 + 4) {
            st.s[addr - csr_addr::sstateen0] = v;
            return true;
        }
        return false;
    }

} // namespace cvm2::detail::reg
