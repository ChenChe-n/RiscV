#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "cvm/cpu/inst/core.hpp"
#include "cvm/cpu/inst/handler.hpp"
#include "cvm/cpu/inst/registry.hpp"

namespace cvm::cpu::inst {

    /// 叶子不挂 funct7 子表时的标记
    inline constexpr std::uint8_t no_sub = 0xFF;

    /// (opcode, funct3) 一格：直接落处理器，或指向一张 funct7 子表
    template <class Regs>
    struct cell {
        handler_fn<Regs> fn;   // 未注册即 nullptr
        std::uint8_t     sub;  // funct7 子表下标，no_sub 表示不分 funct7
        bool             spec; // fn 由具体 funct3 注册，通配不得覆盖
    };

    /// 分派表：32 位两维 + 压缩一维 + 按需分配的 funct7 子表池
    template <class Regs, std::size_t NSub>
    struct table {
        // 32 位 opcode 低两位恒为 0b11，只按 inst[6:2] 索引
        std::array<std::array<cell<Regs>, 8>, 32> op32{}; // inst[6:2] × inst[14:12]
        std::array<std::array<cell<Regs>, 8>, 4>  cmp{};  // quadrant × inst[15:13]
        // 只有需要区分 funct7 的格子才占用
        std::array<std::array<handler_fn<Regs>, 128>, NSub == 0 ? 1 : NSub> f7{};
    };

    namespace detail {

        /// 展平后的一条规则；handler 是处理器在函数表中的下标
        struct rule {
            std::uint8_t  opcode;
            std::uint8_t  funct3;
            std::uint8_t  funct7;
            std::uint16_t handler;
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

        /// funct7 子表数量的上界：每个具体 funct7 注册最多占一个 (opcode, funct3) 格
        template <class E>
        struct sub_cap_of {
            static constexpr std::size_t value = 0;
        };

        template <class F, inst_info... Infos>
        struct sub_cap_of<entry<F, Infos...>> {
            static constexpr std::size_t value =
                ((Infos.funct7 != any && !is_compressed_key(Infos.opcode)
                      ? (Infos.funct3 == any ? 8u : 1u)
                      : 0u) +
                 ... + 0u);
        };

        template <class... Es>
        inline constexpr std::size_t sub_cap = (sub_cap_of<Es>::value + ... + 0);

        template <std::size_t Total>
        struct rule_list {
            std::array<rule, Total> v{};
            std::size_t             n = 0;

            template <class E, std::size_t Handler>
            constexpr void add() {
                for (std::size_t i = 0; i < E::size; ++i, ++n)
                    v[n] = rule{E::infos[i].opcode, E::infos[i].funct3, E::infos[i].funct7, static_cast<std::uint16_t>(Handler)};
            }
        };

        template <class... Es, std::size_t... H>
        constexpr auto make_rules(std::index_sequence<H...>) {
            rule_list<(rule_count<Es>::value + ... + 0)> r{};
            (r.template add<Es, H>(), ...);
            return r.v;
        }

        /// 一趟建表。优先级按 pass 分层：funct3 具体在前，同层内 funct7 具体在前
        template <class Regs, std::size_t NSub, std::size_t N, std::size_t H>
        constexpr table<Regs, NSub> build(std::array<rule, N>             rules,
                                          std::array<handler_fn<Regs>, H> fns) {
            table<Regs, NSub> t{};
            std::uint8_t      nsub = 0;

            // 显式填充而非依赖默认成员初始化：大对象上的 NSDMI 在常量求值中不可靠
            for (auto& row : t.op32)
                for (auto& c : row) {
                    c.fn   = nullptr;
                    c.sub  = no_sub;
                    c.spec = false;
                }
            for (auto& row : t.cmp)
                for (auto& c : row) {
                    c.fn   = nullptr;
                    c.sub  = no_sub;
                    c.spec = false;
                }

            for (int pass = 0; pass < 4; ++pass) {
                for (std::size_t i = 0; i < N; ++i) {
                    const rule& r = rules[i];
                    if (((r.funct3 == any ? 2 : 0) + (r.funct7 == any ? 1 : 0)) != pass)
                        continue;

                    const handler_fn<Regs> fn = fns[r.handler];

                    if (is_compressed_key(r.opcode)) {
                        // 16 位只有 quadrant + funct3 两维
                        for (std::uint32_t f3 = 0; f3 < 8; ++f3)
                            if (r.funct3 == any || f3 == r.funct3)
                                t.cmp[quadrant_of(r.opcode)][f3].fn = fn;
                        continue;
                    }

                    const std::uint32_t oc = op_of(r.opcode);

                    for (std::uint32_t f3 = 0; f3 < 8; ++f3) {
                        if (r.funct3 != any && f3 != r.funct3)
                            continue;

                        cell<Regs>& c = t.op32[oc][f3];

                        if (r.funct7 != any) {
                            if (c.sub == no_sub) {
                                // 升级成子表，先前落位的通配处理器成为默认值
                                const std::uint8_t idx = nsub++;
                                for (auto& slot : t.f7[idx])
                                    slot = c.fn;
                                c.sub = idx;
                            }
                            t.f7[c.sub][r.funct7] = fn;
                            if (r.funct3 != any)
                                c.spec = true;
                        } else if (c.sub != no_sub) {
                            for (auto& slot : t.f7[c.sub])
                                if (!slot)
                                    slot = fn;
                        } else if (r.funct3 != any || !c.spec) {
                            c.fn   = fn;
                            c.spec = r.funct3 != any;
                        }
                    }
                }
            }
            return t;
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
            for (std::size_t i = 0; i < N; ++i)
                for (std::size_t j = i + 1; j < N; ++j)
                    if (keys[i].opcode == keys[j].opcode && keys[i].funct3 == keys[j].funct3 &&
                        keys[i].funct7 == keys[j].funct7)
                        return true;
            return false;
        }

    } // namespace detail

    /// 把注册结果组装成三级分派表
    template <class Regs, class... Es>
    constexpr auto make_table() {
        static_assert(!detail::has_duplicate(detail::collect_keys<Es...>()),
                      "make_table: 同一编码被注册了两次");

        std::array<handler_fn<Regs>, sizeof...(Es)> fns{};
        std::size_t                                 k = 0;
        ((fns[k++] = &thunk<Regs, typename Es::func>), ...);

        return detail::build<Regs, detail::sub_cap<Es...>>(
            detail::make_rules<Es...>(std::index_sequence_for<Es...>{}),
            fns);
    }

} // namespace cvm::cpu::inst
