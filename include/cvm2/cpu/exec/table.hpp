#pragma once

/// 分派表的注册与建表：同一处理器绑定一组编码成为 entry，
/// 多个 entry 用 merge 合并，make_table 一趟常量求值建出三级查找表。
/// 建表按 pass 分层填优先级：funct3 具体在前，同层内 funct7 具体在前。

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "cvm2/cpu/exec/keys.hpp"

namespace cvm2::detail::exec {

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

    /// cell::funct7_row 的取值：该格不按 funct7 分流
    inline constexpr std::uint8_t no_funct7_row = 0xFF;

    /// (opcode, funct3) 一格：直接落处理器，或指向 by_funct7 的一行
    template <class Regs, class Mem, class Io>
    struct cell {
        handler_fn<Regs, Mem, Io> fn;              // 未注册即 nullptr
        std::uint8_t              funct7_row;      // 子表行号，no_funct7_row 表示不分 funct7
        bool                      explicit_funct3; // fn 由具体 funct3 注册，通配不得覆盖

        /// 到此已确定处理器，不必再解 funct7
        constexpr bool is_end() const noexcept {
            return funct7_row == no_funct7_row;
        }
    };

    /// 压缩指令的二维表；未启用 C 时是空基类，经 EBO 后不占空间
    template <class Regs, class Mem, class Io, bool HasC>
    struct quadrant_table {};

    template <class Regs, class Mem, class Io>
    struct quadrant_table<Regs, Mem, Io, true> {
        std::array<std::array<cell<Regs, Mem, Io>, 8>, 4> by_quadrant{}; // inst[1:0] × inst[15:13]
    };

    /// 分派表：32 位两维 + 压缩一维（按需存在）+ 按需分配的 funct7 子表池
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC,
              bool HasZcb = false, bool HasZcmop = false, bool HasZimop = false, bool HasZihintpause = false, bool HasZihintntl = false, bool HasZbb = false, bool HasZba = false, bool HasM = false, bool HasZfa = false, bool HasZfaD = false, bool HasZawrs = false, bool HasD = false, bool HasZfhmin = false, bool HasZicbop = false, bool HasZicbom = false, bool HasZicboz = false>
    struct table : quadrant_table<Regs, Mem, Io, HasC> {
        /// 取指按这个走，与表的构建保持一致
        static constexpr bool has_compressed = HasC;
        static constexpr bool has_zcb = HasZcb;
        static constexpr bool has_zcmop = HasZcmop;
        static constexpr bool has_zimop = HasZimop;
        static constexpr bool has_zihintpause = HasZihintpause;
        static constexpr bool has_zihintntl = HasZihintntl;
        static constexpr bool has_zbb = HasZbb;
        static constexpr bool has_zba = HasZba;
        static constexpr bool has_m = HasM;
        static constexpr bool has_zfa = HasZfa;
        static constexpr bool has_zfa_d = HasZfaD;
        static constexpr bool has_zawrs = HasZawrs;
        static constexpr bool has_d = HasD;
        static constexpr bool has_zfhmin = HasZfhmin;
        static constexpr bool has_zicbop = HasZicbop;
        static constexpr bool has_zicbom = HasZicbom;
        static constexpr bool has_zicboz = HasZicboz;

        // 32 位 opcode 低两位恒为 0b11，只按 inst[6:2] 索引
        std::array<std::array<cell<Regs, Mem, Io>, 8>, 32> by_opcode{}; // inst[6:2] × inst[14:12]
        // 只有需要区分 funct7 的格子才占用
        std::array<std::array<handler_fn<Regs, Mem, Io>, 128>, NFunct7Rows == 0 ? 1 : NFunct7Rows>
            by_funct7{};
    };

    /// 展平后的一条规则；fn_index 是处理器在函数表中的下标
    struct rule {
        std::uint8_t  opcode;
        std::uint8_t  funct3;
        std::uint8_t  funct7;
        std::uint8_t  funct7_mask;
        std::uint16_t fn_index;
    };

    /// 规则总数
    template <class E>
    struct rule_count {
        static constexpr std::size_t value = 0;
    };

    template <class F, inst_info... Infos>
    struct rule_count<entry<F, Infos...>> {
        static constexpr std::size_t value = sizeof...(Infos);
    };

    /// funct7 子表行数的上界：每条具体 funct7 注册最多占一个 (opcode, funct3) 格
    template <class E>
    struct funct7_row_cap_of {
        static constexpr std::size_t value = 0;
    };

    template <class F, inst_info... Infos>
    struct funct7_row_cap_of<entry<F, Infos...>> {
        static constexpr std::size_t value =
            ((Infos.funct7 != any && !is_compressed_opcode(Infos.opcode)
                  ? (Infos.funct3 == any ? 8u : 1u)
                  : 0u) +
             ... + 0u);
    };

    template <class... Es>
    inline constexpr std::size_t funct7_row_cap = (funct7_row_cap_of<Es>::value + ... + 0);

    template <class E, std::size_t... I>
    constexpr bool any_compressed(std::index_sequence<I...>) {
        return (is_compressed_opcode(E::infos[I].opcode) || ...);
    }

    /// 该扩展是否贡献压缩指令；据此决定是否建 by_quadrant
    template <class E>
    inline constexpr bool has_compressed_rule =
        any_compressed<E>(std::make_index_sequence<E::size>{});

    template <std::size_t Total>
    struct rule_list {
        std::array<rule, Total> v{};
        std::size_t             n = 0;

        template <class E, std::size_t FnIndex>
        constexpr void add() {
            for (std::size_t i = 0; i < E::size; ++i, ++n)
                v[n] = rule{E::infos[i].opcode,
                            E::infos[i].funct3,
                            E::infos[i].funct7,
                            E::infos[i].funct7_mask,
                            static_cast<std::uint16_t>(FnIndex)};
        }
    };

    template <class... Es, std::size_t... FnIndex>
    constexpr auto make_rules(std::index_sequence<FnIndex...>) {
        rule_list<(rule_count<Es>::value + ... + 0)> list{};
        (list.template add<Es, FnIndex>(), ...);
        return list.v;
    }

    /// 一趟建表。优先级按 pass 分层：funct3 具体在前，同层内 funct7 具体在前
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC,
              bool HasZcb, bool HasZcmop, bool HasZimop, bool HasZihintpause, bool HasZihintntl, bool HasZbb, bool HasZba, bool HasM, bool HasZfa, bool HasZfaD, bool HasZawrs, bool HasD, bool HasZfhmin, bool HasZicbop, bool HasZicbom, bool HasZicboz, std::size_t N, std::size_t H>
    constexpr table<Regs, Mem, Io, NFunct7Rows, HasC, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz> build(std::array<rule, N> rules,
                                                           std::array<handler_fn<Regs, Mem, Io>, H> fns) {
        table<Regs, Mem, Io, NFunct7Rows, HasC, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz> tab{};
        std::uint8_t                   next_row = 0;

        // 显式填充而非依赖默认成员初始化：大对象上的 NSDMI 在常量求值中不可靠
        for (auto& row : tab.by_opcode)
            for (auto& slot : row) {
                slot.fn              = nullptr;
                slot.funct7_row      = no_funct7_row;
                slot.explicit_funct3 = false;
            }
        if constexpr (HasC) {
            for (auto& row : tab.by_quadrant)
                for (auto& slot : row) {
                    slot.fn              = nullptr;
                    slot.funct7_row      = no_funct7_row;
                    slot.explicit_funct3 = false;
                }
        }

        for (int pass = 0; pass < 4; ++pass) {
            for (std::size_t i = 0; i < N; ++i) {
                const rule& item = rules[i];
                if (((item.funct3 == any ? 2 : 0) + (item.funct7 == any ? 1 : 0)) != pass)
                    continue;

                const handler_fn<Regs, Mem, Io> fn = fns[item.fn_index];

                if (is_compressed_opcode(item.opcode)) {
                    // 16 位只有 quadrant + funct3 两维
                    if constexpr (HasC) {
                        for (std::uint32_t funct3 = 0; funct3 < 8; ++funct3)
                            if (item.funct3 == any || funct3 == item.funct3)
                                tab.by_quadrant[quadrant_of(item.opcode)][funct3].fn = fn;
                    }
                    continue;
                }

                const std::uint32_t opcode = opcode_of(item.opcode);

                for (std::uint32_t funct3 = 0; funct3 < 8; ++funct3) {
                    if (item.funct3 != any && funct3 != item.funct3)
                        continue;

                    cell<Regs, Mem, Io>& slot = tab.by_opcode[opcode][funct3];

                    if (item.funct7 != any) {
                        if (slot.funct7_row == no_funct7_row) {
                            // 升级成子表，先前落位的通配处理器成为默认值
                            const std::uint8_t row = next_row++;
                            for (auto& fn_of_funct7 : tab.by_funct7[row])
                                fn_of_funct7 = slot.fn;
                            slot.funct7_row = row;
                        }
                        // 掩码不满时一次填满所有匹配的 funct7，查找仍是一级下标
                        if (item.funct7_mask == 0x7Fu) {
                            tab.by_funct7[slot.funct7_row][item.funct7] = fn;
                        } else {
                            for (std::uint32_t f7 = 0; f7 < 128; ++f7)
                                if ((f7 & std::uint32_t{item.funct7_mask}) ==
                                    (std::uint32_t{item.funct7} & std::uint32_t{item.funct7_mask}))
                                    tab.by_funct7[slot.funct7_row][f7] = fn;
                        }
                        if (item.funct3 != any)
                            slot.explicit_funct3 = true;
                    } else if (slot.funct7_row != no_funct7_row) {
                        for (auto& fn_of_funct7 : tab.by_funct7[slot.funct7_row])
                            if (!fn_of_funct7)
                                fn_of_funct7 = fn;
                    } else if (item.funct3 != any || !slot.explicit_funct3) {
                        slot.fn              = fn;
                        slot.explicit_funct3 = item.funct3 != any;
                    }
                }
            }
        }
        return tab;
    }

    template <std::size_t N>
    struct key_accum {
        std::array<inst_info, N> v{};
        std::size_t              n = 0;

        template <class E>
        constexpr void add() {
            for (std::size_t i = 0; i < E::size; ++i)
                v[n++] = E::infos[i];
        }
    };

    template <class... Es>
    constexpr auto collect_keys() {
        key_accum<(0 + ... + Es::size)> acc{};
        (acc.template add<Es>(), ...);
        return acc.v;
    }

    template <std::size_t N>
    constexpr bool has_duplicate(const std::array<inst_info, N>& keys) {
        if constexpr (N < 2) {
            return false;
        } else {
            // Keep the duplicate-key assertion cheap enough for large profiles
            // under compilers with bounded constexpr evaluation budgets.
            constexpr std::size_t capacity = N * 2 + 1;
            std::array<std::uint32_t, capacity> slots{};
            std::array<bool, capacity> occupied{};
            for (const auto& key : keys) {
                const std::uint32_t packed = static_cast<std::uint32_t>(key.opcode) |
                    (static_cast<std::uint32_t>(key.funct3) << 8) |
                    (static_cast<std::uint32_t>(key.funct7) << 16) |
                    (static_cast<std::uint32_t>(key.funct7_mask) << 24);
                std::size_t slot =
                    static_cast<std::size_t>((packed * 0x9E3779B1u) % capacity);
                while (occupied[slot]) {
                    if (slots[slot] == packed)
                        return true;
                    if (++slot == capacity)
                        slot = 0;
                }
                slots[slot] = packed;
                occupied[slot] = true;
            }
            return false;
        }
    }

    /// 把注册结果组装成三级分派表
    /// 未注册任何压缩指令时不建 by_quadrant，取指也不会走 16 位路径
    template <class Regs, class Mem, class Io, bool HasZcb = false, bool HasZcmop = false,
              bool HasZimop = false, bool HasZihintpause = false, bool HasZihintntl = false, bool HasZbb = false, bool HasZba = false, bool HasM = false, bool HasZfa = false, bool HasZfaD = false, bool HasZawrs = false, bool HasD = false, bool HasZfhmin = false, bool HasZicbop = false, bool HasZicbom = false, bool HasZicboz = false,
              class... Es>
    constexpr auto make_table() {
        static_assert(!has_duplicate(collect_keys<Es...>()),
                      "make_table: 同一编码被注册了两次");

        constexpr bool has_c = (false || ... || has_compressed_rule<Es>);

        std::array<handler_fn<Regs, Mem, Io>, sizeof...(Es)> fns{};
        std::size_t                                 k = 0;
        ((fns[k++] = &thunk<Regs, Mem, Io, typename Es::func>), ...);

        return build<Regs, Mem, Io, funct7_row_cap<Es...>, has_c, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz>(
            make_rules<Es...>(std::index_sequence_for<Es...>{}),
            fns);
    }

} // namespace cvm2::detail::exec
