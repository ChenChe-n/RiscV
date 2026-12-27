#pragma once

/// 控制状态寄存器组：把特权寄存器文件挂到扩展列表上。
///
/// 这一层只做两件事——按扩展列表算出 misa 的字母位，再把整个列表交给
/// 寄存器组的组装逻辑。S 模式那一半是否出现，由 isa::mode_s 决定。

#include <cstdint>

#include "cvm2/isa/isa.hpp"
#include "cvm2/cpu/reg/bank.hpp"
#include "cvm2/cpu/reg/csr.hpp"

namespace cvm2::detail::reg {

    /// misa 的字母位。只列本库认识的标签，其余字母不出现。
    /// B 只在 Zba / Zbb / Zbs 三者齐全时置位——那才是 B 扩展的定义
    template <class... Ext>
    inline constexpr std::uint64_t misa_value =
        ((isa::has<isa::rv32i, Ext...> || isa::has<isa::rv64i, Ext...>) ? 1ull << 8 : 0ull) // I
        | (isa::has<isa::m, Ext...> ? 1ull << 12 : 0ull)                                    // M
        | (isa::has<isa::a, Ext...> ? 1ull << 0 : 0ull)                                     // A
        | (isa::has<isa::f, Ext...> ? 1ull << 5 : 0ull)                                     // F
        | (isa::has<isa::d, Ext...> ? 1ull << 3 : 0ull)                                     // D
        | (isa::has<isa::c, Ext...> ? 1ull << 2 : 0ull)                                     // C
        | (isa::has<isa::v, Ext...> ? 1ull << 21 : 0ull)                                    // V
        | (isa::has<isa::mode_s, Ext...> ? 1ull << 18 : 0ull)                                    // S
        | (isa::has<isa::mode_u, Ext...> ? 1ull << 20 : 0ull)                                    // U
        | ((isa::has<isa::zba, Ext...> && isa::has<isa::zbb, Ext...> && isa::has<isa::zbs, Ext...>)
               ? 1ull << 1
               : 0ull)                                                // B
        | (::cvm2::detail::xlen_v<Ext...> == 64 ? 2ull << 62 : 1ull << 30);          // MXL：位在最高两位，随位宽走

    template <class... Ext>
    struct reg_groups_of<isa::zicsr, Ext...> {
        static constexpr bool present = true;
        /// 有没有特权级可分：监督或用户模式任一启用即可。
        /// 陷入层与翻译上下文同步都靠它决定要不要生成代码
        static constexpr bool has_privilege = isa::has<isa::mode_s, Ext...> || isa::has<isa::mode_u, Ext...>;
        csr_file<::cvm2::detail::xlen_v<Ext...>, isa::has<isa::mode_s, Ext...>, misa_value<Ext...>,
                 isa::has<isa::zicbom, Ext...>, isa::has<isa::zicboz, Ext...>> csr;
    };

} // namespace cvm2::detail::reg
