#pragma once

/// 指令分派：注册、编译期建表、路由，以及由扩展列表直接生成处理器表。
/// 本层只认识寄存器组，不认识机器类型；依赖方向是机器到分派，不是反过来。

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/dispatch.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/cpu/inst/registry.hpp"
#include "cvm/cpu/inst/table.hpp"
#include "cvm/cpu/isa.hpp"

namespace cvm::cpu::inst {

    /// 每个 ISA 扩展对应的指令集合；由 modules/<扩展>.hpp 提供特化。
    /// 未特化即该扩展不贡献指令。
    template <class Isa>
    struct inst_set_of {
        static constexpr auto value = bundle<>{};
    };

    /// 基础 ISA 的压缩指令集合，按 XLEN 区分（c.jal 与 c.addiw 编码重叠）。
    /// 由 modules/rv32i.hpp 与 modules/rv64i.hpp 特化；对应位宽缺失即编译失败。
    template <std::uint32_t Xlen>
    struct compressed_set;

    /// F / D 的压缩访存，只在同时启用 C 时才并入；RV64 没有 C.FLW / C.FSW，
    /// 故按 XLEN 特化。由 modules/f.hpp 与 modules/d.hpp 提供，缺失即编译失败。
    template <std::uint32_t Xlen>
    struct compressed_f_set;
    template <std::uint32_t Xlen>
    struct compressed_d_set;

    /// 特权指令：MRET / SRET / WFI / SFENCE.VMA。它们不挂在某个扩展标签上——
    /// 监督与用户模式任一启用就该进表，两个都挂会重复注册同一条编码，
    /// 因此由 modules/priv.hpp 按 XLEN 提供，在合并时按条件并入
    template <std::uint32_t Xlen>
    struct priv_set;

    /// 扩展 → 指令集合；Xlen 只用于挑选与位宽相关的表
    template <class Isa, std::uint32_t Xlen>
    struct inst_set_for {
        static constexpr auto value = inst_set_of<Isa>::value;
    };

    template <std::uint32_t Xlen>
    struct inst_set_for<::cvm::detail::isa::c, Xlen> {
        static constexpr auto value = compressed_set<Xlen>::value;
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

        template <class T, class... Isa>
        inline constexpr bool has_isa = (std::is_same_v<T, Isa> || ...);

        /// C 启用时把 F / D 的压缩访存并进来；只启用 F/D 而没启用 C 时，
        /// 一条压缩规则都不能进表，否则建表会误判 has_compressed。
        template <std::uint32_t Xlen, class... Isa>
        constexpr auto compressed_fp_of() {
            constexpr bool has_f = has_isa<::cvm::detail::isa::f, Isa...>;
            constexpr bool has_d = has_isa<::cvm::detail::isa::d, Isa...>;
            if constexpr (has_f && has_d)
                return detail::concat(compressed_f_set<Xlen>::value,
                                      compressed_d_set<Xlen>::value);
            else if constexpr (has_f)
                return compressed_f_set<Xlen>::value;
            else if constexpr (has_d)
                return compressed_d_set<Xlen>::value;
            else
                return bundle<>{};
        }

        /// 特权指令只在监督或用户模式启用时进表；两者都关掉就没有这几条编码
        template <std::uint32_t Xlen, class... Isa>
        constexpr auto privilege_of() {
            if constexpr (has_isa<::cvm::detail::isa::mode_s, Isa...> ||
                          has_isa<::cvm::detail::isa::mode_u, Isa...>)
                return priv_set<Xlen>::value;
            else
                return bundle<>{};
        }

        /// 把若干扩展的指令集合合成一个 bundle
        template <std::uint32_t Xlen, class... Isa>
        constexpr auto merged_set() {
            auto base = detail::concat(concat_all(bundle<>{}, inst_set_for<Isa, Xlen>::value...),
                                       privilege_of<Xlen, Isa...>());
            if constexpr (has_isa<::cvm::detail::isa::c, Isa...>)
                return detail::concat(base, compressed_fp_of<Xlen, Isa...>());
            else
                return base;
        }

        template <class Regs, class Mem, class Io, class... Es>
        constexpr auto map_of(bundle<Es...>) {
            return make_table<Regs, Mem, Io, Es...>();
        }

    } // namespace detail

    /// 拼接两个指令集合；同一扩展的基础表与 C 扩展表按需合成时用
    template <class... A, class... B>
    constexpr auto concat(bundle<A...> a, bundle<B...> b) {
        return detail::concat(a, b);
    }

    /// 由扩展列表生成分派表；寄存器组只需带通用寄存器与指令指针，与机器类型无关。
    /// 位宽决定压缩指令取哪一版：32 位的跳转与 64 位的字宽加立即数编码重叠
    template <class Regs, class Mem, class Io, std::uint32_t Xlen, class... Isa>
    constexpr auto make_inst_map() {
        return detail::map_of<Regs, Mem, Io>(detail::merged_set<Xlen, Isa...>());
    }

    /// 由已合并的指令集合生成分派表；手动合并基础表与 C 表时用
    template <class Regs, class Mem, class Io, class... Es>
    constexpr auto make_map(bundle<Es...> b) {
        return detail::map_of<Regs, Mem, Io>(b);
    }

} // namespace cvm::cpu::inst
