#pragma once

/// 指令分派：注册（registry）→ 编译期表（table）→ 三级路由（dispatch），
/// 以及由 ISA 扩展列表直接生成处理器表（make_inst_map）。
/// 本层只认识寄存器组（Regs），不认识 vcpu；依赖方向是 cpu → inst。

#include <cstddef>
#include <cstdint>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/dispatch.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/cpu/inst/registry.hpp"
#include "cvm/cpu/inst/table.hpp"

namespace cvm::cpu::inst {

    /// 每个 ISA 扩展对应的指令集合；由 modules/<扩展>.hpp 提供特化。
    /// 未特化即该扩展不贡献指令（如尚未实现的 m / f）。
    template <class Isa>
    struct inst_set_of {
        static constexpr auto value = bundle<>{};
    };

    namespace detail {

        template <class... A, class... B>
        constexpr auto concat(bundle<A...>, bundle<B...>) {
            return bundle<A..., B...>{};
        }

        template <class Acc>
        constexpr auto concat_all(Acc acc) {
            return acc;
        }

        /// 逐个拼接，每步都换类型，故用递归而非折叠赋值
        /// 显式限定，否则 ADL 会拉到同名的公开 concat 上
        template <class Acc, class B, class... Rest>
        constexpr auto concat_all(Acc acc, B b, Rest... rest) {
            return concat_all(detail::concat(acc, b), rest...);
        }

        /// 把若干扩展的指令集合合成一个 bundle
        template <class... Isa>
        constexpr auto merged_set() {
            return concat_all(bundle<>{}, inst_set_of<Isa>::value...);
        }

        template <class Regs, class... Es>
        constexpr auto map_of(bundle<Es...>) {
            return make_table<Regs, Es...>();
        }

    } // namespace detail

    /// 拼接两个指令集合；同一扩展的基础表与 C 扩展表按需合成时用
    template <class... A, class... B>
    constexpr auto concat(bundle<A...> a, bundle<B...> b) {
        return detail::concat(a, b);
    }

    /// 由扩展列表生成分派表；Regs 只需是寄存器组（含 x 与 pc），与 vcpu 无关
    template <class Regs, class... Isa>
    constexpr auto make_inst_map() {
        return detail::map_of<Regs>(detail::merged_set<Isa...>());
    }

    /// 由已合并的指令集合生成分派表；手动合并基础表与 C 表时用
    template <class Regs, class... Es>
    constexpr auto make_map(bundle<Es...> b) {
        return detail::map_of<Regs>(b);
    }

} // namespace cvm::cpu::inst
