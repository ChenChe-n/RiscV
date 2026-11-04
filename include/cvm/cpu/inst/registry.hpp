#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "cvm/cpu/inst/core.hpp"

namespace cvm::cpu::inst {

    /// 一次注册：同一处理器绑定一组编码
    template <class Func, inst_info... Infos>
    struct entry {
        using func = Func;

        static constexpr std::array<inst_info, sizeof...(Infos)> infos{Infos...};
        static constexpr std::size_t                             size = sizeof...(Infos);
    };

    /// 注册入口；多条编码写在同一个条目里，多个条目用 merge 合并
    template <class Func, inst_info... Infos>
    constexpr auto register_function() noexcept {
        static_assert(sizeof...(Infos) >= 1, "register_function: 至少要给一条编码");
        static_assert(((Infos.funct3 == any || Infos.funct3 < 8) && ...),
                      "register_function: funct3 只能是 0-7 或 any");
        static_assert(((Infos.funct7 == any || Infos.funct7 < 128) && ...),
                      "register_function: funct7 只能是 0-127 或 any");
        static_assert(((Infos.funct7_mask != 0) && ...),
                      "register_function: funct7_mask 为 0 等于不比对 funct7");
        static_assert(((is_compressed_opcode(Infos.opcode) ? quadrant_of(Infos.opcode) <= 2u
                                                        : Infos.opcode < 128u) &&
                       ...),
                      "register_function: 32 位 opcode 须 < 128 且低两位为 0b11；压缩指令填 quadrant 0-2");
        static_assert(((is_compressed_opcode(Infos.opcode) ? Infos.funct7 == any : true) && ...),
                      "register_function: 16 位压缩指令没有 funct7，请填 any");

        return entry<Func, Infos...>{};
    }

    /// 注册结果的集合
    template <class... Es>
    struct bundle {};

    template <class... Es>
    constexpr auto merge(Es...) noexcept {
        return bundle<Es...>{};
    }

} // namespace cvm::cpu::inst
