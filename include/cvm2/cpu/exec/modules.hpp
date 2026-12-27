#pragma once

/// 扩展指令集合的唯一聚合点；模块只依赖 dispatch primitives，不依赖此文件。

#include "cvm2/cpu/exec/dispatch.hpp"
#include "cvm2/core/mode.hpp"
#include "cvm2/cpu/exec/modules/a.hpp"
#include "cvm2/cpu/exec/modules/d.hpp"
#include "cvm2/cpu/exec/modules/f.hpp"
#include "cvm2/cpu/exec/modules/m.hpp"
#include "cvm2/cpu/exec/modules/priv.hpp"
#include "cvm2/cpu/exec/modules/rv32i.hpp"
#include "cvm2/cpu/exec/modules/rv64i.hpp"
#include "cvm2/cpu/exec/modules/zifencei.hpp"
#include "cvm2/cpu/exec/modules/zicsr.hpp"
#include "cvm2/cpu/exec/modules/zba.hpp"
#include "cvm2/cpu/exec/modules/zbb.hpp"
#include "cvm2/cpu/exec/modules/zbs.hpp"
#include "cvm2/cpu/exec/modules/zicond.hpp"
#include "cvm2/cpu/exec/modules/zcb.hpp"
#include "cvm2/cpu/exec/modules/zcmop.hpp"
#include "cvm2/cpu/exec/modules/zimop.hpp"
#include "cvm2/cpu/exec/modules/zihintpause.hpp"
#include "cvm2/cpu/exec/modules/zihintntl.hpp"
#include "cvm2/cpu/exec/modules/zfa.hpp"
#include "cvm2/cpu/exec/modules/zfhmin.hpp"
#include "cvm2/cpu/exec/modules/zicbop.hpp"
#include "cvm2/cpu/exec/modules/cmo.hpp"
#include "cvm2/cpu/exec/modules/zawrs.hpp"
#include "cvm2/cpu/exec/modules/vector.hpp"
#include "cvm2/cpu/exec/modules/vector_float.hpp"
#include "cvm2/cpu/exec/modules/zvbb.hpp"
#include "cvm2/cpu/exec/modules/zvbc.hpp"

namespace cvm2::detail::exec {

    template <>
    struct zfa_d_set_holder<true> {
        static constexpr auto value = zfa_d_set;
    };

    /// 由扩展列表生成分派表；位宽决定压缩指令取哪一版。
    template <class Regs, class Mem, class Io, std::uint32_t Xlen, class... Isa>
    constexpr auto make_inst_map() {
        return map_of<Regs, Mem, Io,
                      set_has_isa<::cvm2::isa::zcb, Isa...>,
                      set_has_isa<::cvm2::isa::zcmop, Isa...>,
                      set_has_isa<::cvm2::isa::zimop, Isa...>,
                      set_has_isa<::cvm2::isa::zihintpause, Isa...>,
                      set_has_isa<::cvm2::isa::zihintntl, Isa...>,
                      set_has_isa<::cvm2::isa::zbb, Isa...>,
                      set_has_isa<::cvm2::isa::zba, Isa...>,
                      set_has_isa<::cvm2::isa::m, Isa...>,
                      set_has_isa<::cvm2::isa::zfa, Isa...>,
                      set_has_isa<::cvm2::isa::zfa, Isa...> && set_has_isa<::cvm2::isa::d, Isa...>,
                      set_has_isa<::cvm2::isa::zawrs, Isa...>,
                      set_has_isa<::cvm2::isa::d, Isa...>,
                      set_has_isa<::cvm2::isa::zfhmin, Isa...>,
                      set_has_isa<::cvm2::isa::zicbop, Isa...>,
                      set_has_isa<::cvm2::isa::zicbom, Isa...>,
                      set_has_isa<::cvm2::isa::zicboz, Isa...>>(
            merged_set<Xlen, Isa...>());
    }

    /// 由已合并的指令集合生成分派表。
    template <class Regs, class Mem, class Io, class... Es>
    constexpr auto make_map(bundle<Es...> b) {
        return map_of<Regs, Mem, Io>(b);
    }

} // namespace cvm2::detail::exec
