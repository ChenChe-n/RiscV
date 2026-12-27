#pragma once

/// 指令执行层：取指、查表、路由，以及由扩展列表直接生成分派表。
/// 本层只认识寄存器组，不认识机器类型；依赖方向是机器到分派，不是反过来。
/// 各指令模块经文件尾部的聚合 include 在此登记各自的指令集合。

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm2/cpu/exec/table.hpp"

namespace cvm2::detail::exec {

    /// 取指结果：正常是一条编码，出错时带上原因
    struct fetch_result {
        std::uint32_t inst = 0;
        trap_ptr      err;

        explicit operator bool() const noexcept {
            return static_cast<bool>(err);
        }
    };

    /// 取指。是否启用压缩决定宽度与对齐要求：无压缩一次整字读、须四字节对齐；
    /// 有压缩先读半字判长度、须两字节对齐。
    /// 走的是内存的取指入口而不是数据入口：执行权限与取指一侧的有效特权级
    /// 都在那里判，混用数据入口等于让「可读」冒充「可执行」
    template <bool HasC, class Vram>
    inline fetch_result fetch(const Vram& mem, std::uint64_t pc) {
        if constexpr (HasC) {
            if ((pc & 1u) != 0) [[unlikely]]
                return {0, make_trap(misaligned_fetch{pc})};
            // 四字节对齐的 pc 一次整字读就同时拿到压缩判据与指令本体：
            // 压缩位在低半字，非压缩时整字即指令。省掉的是第二次完整走
            // 翻译缓存与权限复查——取指是每条指令都过的路，这里省一对最值钱
            if ((pc & 2u) == 0) [[likely]] {
                load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
                if (word.err) [[unlikely]]
                    return {0, std::move(word.err)};
                if (is_compressed(word.value))
                    return {word.value & 0xFFFFu, {}};
                return {word.value, {}};
            }
            // 与 4 的对齐差 2：取半字判长度。32 位指令再读第二个半字，
            // 避免发起非自然对齐的 32 位访问；页尾跨页时第二次读取独立报错。
            load_result<std::uint16_t> low = mem.template fetch<std::uint16_t>(pc);
            if (low.err) [[unlikely]]
                return {0, std::move(low.err)};
            if (is_compressed(low.value))
                return {std::uint32_t{low.value}, {}};
            load_result<std::uint16_t> high = mem.template fetch<std::uint16_t>(pc + 2);
            if (high.err) [[unlikely]]
                return {0, std::move(high.err)};
            return {std::uint32_t{low.value} | (std::uint32_t{high.value} << 16), {}};
        } else {
            if ((pc & 3u) != 0) [[unlikely]]
                return {0, make_trap(misaligned_fetch{pc})};
            load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
            if (word.err) [[unlikely]]
                return {0, std::move(word.err)};
            return {word.value, {}};
        }
    }

    namespace cmo {
        constexpr bool is_encoding(std::uint32_t raw) noexcept;
        template <bool HasZicbom, bool HasZicboz>
        constexpr bool enabled(std::uint32_t raw) noexcept;
        struct dispatcher {
            template <bool HasZicbom, bool HasZicboz, class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace cmo

    namespace zicbop {
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zicbop

    namespace zfa {
        template <int Bits>
        struct fli_dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
        template <int Bits>
        struct round_dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
        struct convert_mod_dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zfa



    namespace zfhmin {
        template <bool HasD>
        struct conversion_dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zfhmin

    /// Scalar floating-point instructions require the floating-state enable bit
    /// when the register set exposes it. Register sets without a CSR file keep
    /// the original direct handler call after compile-time branch elimination.
    template <class Handler>
    struct fp_state_guard {
        template <class Regs, class Mem, class Io>
        static trap_ptr exec(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
            if constexpr (requires { regs.csr.floating_state_enabled(); }) {
                if (!regs.csr.floating_state_enabled())
                    return make_trap(illegal_instruction{inst});
            }
            return Handler::template exec<Regs, Mem, Io>(regs, mem, io, inst);
        }
    };

    template <class E>
    struct fp_state_guarded_entry;

    template <class Handler, inst_info... Infos>
    struct fp_state_guarded_entry<entry<Handler, Infos...>> {
        using type = entry<fp_state_guard<Handler>, Infos...>;
    };

    template <class... Es>
    constexpr auto with_fp_state_guard(bundle<Es...>) noexcept {
        return bundle<typename fp_state_guarded_entry<Es>::type...>{};
    }

    template <class Handler>
    struct vector_state_guard {
        template <class Regs, class Mem, class Io>
        static trap_ptr exec(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
            if constexpr (requires { regs.csr.vector_state_enabled(); }) {
                if (!regs.csr.vector_state_enabled())
                    return make_trap(illegal_instruction{inst});
            }
            return Handler::template exec<Regs, Mem, Io>(regs, mem, io, inst);
        }
    };

    template <class E>
    struct vector_state_guarded_entry;

    template <class Handler, inst_info... Infos>
    struct vector_state_guarded_entry<entry<Handler, Infos...>> {
        using type = entry<vector_state_guard<Handler>, Infos...>;
    };

    template <class... Es>
    constexpr auto with_vector_state_guard(bundle<Es...>) noexcept {
        return bundle<typename vector_state_guarded_entry<Es>::type...>{};
    }

    namespace zawrs {
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zawrs

    namespace zihintntl {
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        constexpr bool is_compressed_encoding(std::uint32_t inst) noexcept;
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zihintntl

    namespace zihintpause {
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zihintpause

    namespace zimop {
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zimop

    namespace zcmop {
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zcmop

    namespace zcb {
        template <std::uint32_t Xlen, bool HasZbb, bool HasZba, bool HasM>
        constexpr bool is_encoding(std::uint32_t inst) noexcept;
        template <std::uint32_t Xlen, bool HasZbb, bool HasZba, bool HasM>
        struct dispatcher {
            template <class Regs, class Mem, class Io>
            static trap_ptr exec(Regs&, Mem&, Io&, std::uint32_t);
        };
    } // namespace zcb

    /// 两条并列的解码路径：压缩指令固定两级，标准指令两到三级。
    /// 判据只有指令低两位：不是全 1 就是 16 位编码，启用压缩才查压缩表；
    /// 未启用时压缩表不存在，标准路径也拒绝 16 位编码，于是落到非法指令。
    /// 返回空表示该编码未注册
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC,
              bool HasZcb, bool HasZcmop, bool HasZimop, bool HasZihintpause, bool HasZihintntl, bool HasZbb, bool HasZba, bool HasM, bool HasZfa, bool HasZfaD, bool HasZawrs, bool HasD, bool HasZfhmin, bool HasZicbop, bool HasZicbom, bool HasZicboz>
    constexpr handler_fn<Regs, Mem, Io> lookup(
        const table<Regs, Mem, Io, NFunct7Rows, HasC, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz>& tab,
                                               std::uint32_t inst) noexcept {
        if constexpr (HasC) {
            if (is_compressed(inst)) {
                if constexpr (HasZihintntl) {
                    if (zihintntl::is_compressed_encoding(inst))
                        return &zihintntl::dispatcher::template exec<Regs, Mem, Io>;
                }
                if constexpr (HasZcmop) {
                    if (zcmop::is_encoding(inst))
                        return &zcmop::dispatcher::template exec<Regs, Mem, Io>;
                }
                if constexpr (HasZcb) {
                    if (zcb::is_encoding<sizeof(xreg_t<Regs>) * 8, HasZbb, HasZba, HasM>(inst))
                        return &zcb::dispatcher<sizeof(xreg_t<Regs>) * 8, HasZbb, HasZba, HasM>::template exec<Regs, Mem, Io>;
                }
                return tab.by_quadrant[quadrant_of(inst)][compressed_funct3_of(inst)].fn;
            }
        }
        if (is_compressed(inst))
            return nullptr;
        if constexpr (HasZicbom || HasZicboz) {
            if (cmo::enabled<HasZicbom, HasZicboz>(inst))
                return &cmo::dispatcher::template exec<HasZicbom, HasZicboz, Regs, Mem, Io>;
        }
        if constexpr (HasZicbop) {
            if (zicbop::is_encoding(inst))
                return &zicbop::dispatcher::template exec<Regs, Mem, Io>;
        }        if constexpr (HasZfhmin) {
            if ((inst & 0x7Fu) == 0x53u) {
                const std::uint32_t rs2 = (inst >> 20) & 0x1Fu;
                const std::uint32_t funct7 = funct7_of(inst);
                if ((funct7 == 0x20u && rs2 == 2u) ||
                    (funct7 == 0x21u && rs2 == 2u && HasD) ||
                    (funct7 == 0x22u && (rs2 == 0u || (rs2 == 1u && HasD))))
                    return &fp_state_guard<zfhmin::conversion_dispatcher<HasD>>::template exec<Regs, Mem, Io>;
            }
        }
        if constexpr (HasZawrs) {
            if (zawrs::is_encoding(inst))
                return &zawrs::dispatcher::template exec<Regs, Mem, Io>;
        }
        if constexpr (HasZfa) {
            const std::uint32_t rs2 = (inst >> 20) & 0x1Fu;
            if ((inst & 0x7Fu) == 0x53u) {
                // FLI.S aliases FMV.W.X's decode key in the primary table.
                if (funct7_of(inst) == 0x78u && funct3_of(inst) == 0u && rs2 == 1u)
                    return &fp_state_guard<zfa::fli_dispatcher<32>>::template exec<Regs, Mem, Io>;
                // FROUND.S/NX shares the FCVT.S.D key when D is present.
                if (funct7_of(inst) == 0x20u && (rs2 == 4u || rs2 == 5u))
                    return &fp_state_guard<zfa::round_dispatcher<32>>::template exec<Regs, Mem, Io>;
            }
        }
        if constexpr (HasZfaD) {
            const std::uint32_t rs2 = (inst >> 20) & 0x1Fu;
            if ((inst & 0x7Fu) == 0x53u) {
                // FLI.D aliases FMV.D.X; FCVTMOD aliases FCVT.W.D;
                // D rounding shares FCVT.D.S's decode key.
                if (funct7_of(inst) == 0x79u && funct3_of(inst) == 0u && rs2 == 1u)
                    return &fp_state_guard<zfa::fli_dispatcher<64>>::template exec<Regs, Mem, Io>;
                if (funct7_of(inst) == 0x21u && (rs2 == 4u || rs2 == 5u))
                    return &fp_state_guard<zfa::round_dispatcher<64>>::template exec<Regs, Mem, Io>;
                if (funct7_of(inst) == 0x61u && funct3_of(inst) == 1u && rs2 == 8u)
                    return &fp_state_guard<zfa::convert_mod_dispatcher>::template exec<Regs, Mem, Io>;
            }
        }
        if constexpr (HasZihintpause) {
            if (inst == 0x0100000Fu)
                return &zihintpause::dispatcher::template exec<Regs, Mem, Io>;
        }
        if constexpr (HasZihintntl) {
            if (zihintntl::is_encoding(inst))
                return &zihintntl::dispatcher::template exec<Regs, Mem, Io>;
        }
        if constexpr (HasZimop) {
            if (zimop::is_encoding(inst))
                return &zimop::dispatcher::template exec<Regs, Mem, Io>;
        }
        const cell<Regs, Mem, Io>& slot = tab.by_opcode[opcode_of(inst)][funct3_of(inst)];
        if (slot.is_end())
            return slot.fn;
        return tab.by_funct7[slot.funct7_row][funct7_of(inst)];
    }

    /// 查表并执行；未注册即报非法指令。
    /// 寄存器组由表类型推导，传机器对象会推导冲突——指令层只接触寄存器组。
    /// 返回空指针表示本条指令已退休
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC,
              bool HasZcb, bool HasZcmop, bool HasZimop, bool HasZihintpause, bool HasZihintntl, bool HasZbb, bool HasZba, bool HasM, bool HasZfa, bool HasZfaD, bool HasZawrs, bool HasD, bool HasZfhmin, bool HasZicbop, bool HasZicbom, bool HasZicboz>
    trap_ptr execute(const table<Regs, Mem, Io, NFunct7Rows, HasC, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz>& tab,
                     Regs&                                         regs,
                     Mem&                                          mem,
                     Io&                                           io,
                     std::uint32_t                                 inst) {
        const handler_fn<Regs, Mem, Io> fn = lookup(tab, inst);
        if (!fn) [[unlikely]]
            return make_trap(illegal_instruction{inst});
        return fn(regs, mem, io, inst);
    }

    /// 按 bundle 现场组装分派表的解码器
    template <class Regs, class Mem, class Io, class B>
    struct decoder : decoder<Regs, Mem, Io, std::remove_cv_t<B>> {}; // 吸收 decltype(常量) 带来的 cv

    template <class Regs, class Mem, class Io, class... Es>
    struct decoder<Regs, Mem, Io, bundle<Es...>> {
        static constexpr auto tab = make_table<Regs, Mem, Io, false, false, false, false, false, false, false, false, false, false, false, false, false, false, Es...>();

        static trap_ptr exec(Regs& regs, Mem& mem, Io& io, std::uint32_t inst) {
            return execute(tab, regs, mem, io, inst);
        }
    };

    /// 便捷入口：dispatch(regs, mem, io, isa{}, inst)
    template <class Regs, class Mem, class Io, class... Es>
    trap_ptr dispatch(Regs& regs, Mem& mem, Io& io, bundle<Es...>, std::uint32_t inst) {
        return decoder<Regs, Mem, Io, bundle<Es...>>::exec(regs, mem, io, inst);
    }

    /// 只看该编码是否已注册；Regs 只用于确定表类型，需显式写出
    template <class Regs, class Mem, class Io, class... Es>
    constexpr bool registered(bundle<Es...>, std::uint32_t inst) noexcept {
        return lookup(decoder<Regs, Mem, Io, bundle<Es...>>::tab, inst) != nullptr;
    }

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

    /// MRET / SRET / WFI are available when S/U mode support is selected.
    /// SFENCE.VMA additionally requires S-mode and has a separate compile-time set.
    template <std::uint32_t Xlen>
    struct priv_set;
    template <bool Enabled>
    struct sfence_vma_set_holder {
        static constexpr auto value = bundle<>{};
    };

    /// 扩展 → 指令集合；Xlen 只用于挑选与位宽相关的表
    template <class Isa, std::uint32_t Xlen>
    struct inst_set_for {
        static constexpr auto value = inst_set_of<Isa>::value;
    };

    template <std::uint32_t Xlen>
    struct inst_set_for<::cvm2::isa::c, Xlen> {
        static constexpr auto value = compressed_set<Xlen>::value;
    };

    template <class... A, class... B>
    constexpr auto set_concat(bundle<A...>, bundle<B...>) {
        return bundle<A..., B...>{};
    }

    template <class Acc>
    constexpr auto set_concat_all(Acc acc) {
        return acc;
    }

    /// 逐个拼接，每步都换类型，故用递归而非折叠赋值
    template <class Acc, class B, class... Rest>
    constexpr auto set_concat_all(Acc acc, B b, Rest... rest) {
        return set_concat_all(set_concat(acc, b), rest...);
    }

    template <class T, class... Isa>
    inline constexpr bool set_has_isa = (std::is_same_v<T, Isa> || ...);

    /// C 启用时把 F / D 的压缩访存并进来；只启用 F/D 而没启用 C 时，
    /// 一条压缩规则都不能进表，否则建表会误判 has_compressed。
    template <std::uint32_t Xlen, class... Isa>
    constexpr auto compressed_fp_of() {
        constexpr bool has_f = set_has_isa<::cvm2::isa::f, Isa...>;
        constexpr bool has_d = set_has_isa<::cvm2::isa::d, Isa...>;
        if constexpr (has_f && has_d)
            return set_concat(compressed_f_set<Xlen>::value,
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
        if constexpr (set_has_isa<::cvm2::isa::mode_s, Isa...> ||
                      set_has_isa<::cvm2::isa::mode_u, Isa...>)
            return set_concat(priv_set<Xlen>::value,
                              sfence_vma_set_holder<
                                  set_has_isa<::cvm2::isa::mode_s, Isa...>>::value);
        else
            return bundle<>{};
    }

    template <bool Enabled>
    struct zfa_d_set_holder;

    template <bool Enabled>
    struct zvbc_set_holder {
        static constexpr auto value = bundle<>{};
    };

    template <bool Enabled>
    struct zvbb_set_holder {
        static constexpr auto value = bundle<>{};
    };

    // V integer extensions and Zvbb unary bit operations share one dispatch key;
    // select the combined handler at compile time when both extensions are enabled.
    template <bool HasV, bool HasZvbb>
    struct vector_integer_unary_set_holder {
        static constexpr auto value = bundle<>{};
    };

    template <bool Enabled>
    struct vector_float_set_holder {
        static constexpr auto value = bundle<>{};
    };

    template <bool Enabled, bool HasD>
    struct zvfhmin_vector_set_holder {
        static constexpr auto value = bundle<>{};
    };

    template <class... Isa>
    constexpr auto zvbc_of() {
        return zvbc_set_holder<set_has_isa<::cvm2::isa::v, Isa...> &&
                               set_has_isa<::cvm2::isa::zvbc, Isa...>>::value;
    }

    template <class... Isa>
    constexpr auto zvbb_of() {
        return zvbb_set_holder<set_has_isa<::cvm2::isa::v, Isa...> &&
                               set_has_isa<::cvm2::isa::zvbb, Isa...>>::value;
    }

    /// 把若干扩展的指令集合合成一个 bundle
    template <std::uint32_t Xlen, class... Isa>
    constexpr auto merged_set() {
        auto base = set_concat(
            set_concat(set_concat_all(bundle<>{}, inst_set_for<Isa, Xlen>::value...),
                       set_concat(zvbb_of<Isa...>(), zvbc_of<Isa...>())),
            privilege_of<Xlen, Isa...>());
        auto with_vector_unary = set_concat(
            base, vector_integer_unary_set_holder<
                      set_has_isa<::cvm2::isa::v, Isa...>,
                      set_has_isa<::cvm2::isa::zvbb, Isa...>>::value);
        auto with_vector_float = set_concat(
            with_vector_unary, vector_float_set_holder<set_has_isa<::cvm2::isa::v, Isa...> &&
                                          set_has_isa<::cvm2::isa::f, Isa...> &&
                                          set_has_isa<::cvm2::isa::d, Isa...>>::value);
        auto with_zvfhmin = set_concat(
            with_vector_float, zvfhmin_vector_set_holder<set_has_isa<::cvm2::isa::v, Isa...> &&
                                                 set_has_isa<::cvm2::isa::f, Isa...> &&
                                                 set_has_isa<::cvm2::isa::zvfhmin, Isa...>,
                                                 set_has_isa<::cvm2::isa::d, Isa...>>::value);
        if constexpr (set_has_isa<::cvm2::isa::zfa, Isa...> &&
                      set_has_isa<::cvm2::isa::d, Isa...>) {
            auto with_zfa_d = set_concat(
                with_zvfhmin, zfa_d_set_holder<set_has_isa<::cvm2::isa::zfa, Isa...> &&
                                   set_has_isa<::cvm2::isa::d, Isa...>>::value);
            if constexpr (set_has_isa<::cvm2::isa::c, Isa...>)
                return set_concat(with_zfa_d, compressed_fp_of<Xlen, Isa...>());
            else
                return with_zfa_d;
        } else {
            if constexpr (set_has_isa<::cvm2::isa::c, Isa...>)
                return set_concat(with_zvfhmin, compressed_fp_of<Xlen, Isa...>());
            else
                return with_zvfhmin;
        }
    }



    template <class Regs, class Mem, class Io, bool HasZcb = false, bool HasZcmop = false,
              bool HasZimop = false, bool HasZihintpause = false, bool HasZihintntl = false, bool HasZbb = false, bool HasZba = false,
              bool HasM = false, bool HasZfa = false, bool HasZfaD = false, bool HasZawrs = false, bool HasD = false, bool HasZfhmin = false, bool HasZicbop = false, bool HasZicbom = false, bool HasZicboz = false, class... Es>
    constexpr auto map_of(bundle<Es...>) {
        return make_table<Regs, Mem, Io, HasZcb, HasZcmop, HasZimop, HasZihintpause, HasZihintntl, HasZbb, HasZba, HasM, HasZfa, HasZfaD, HasZawrs, HasD, HasZfhmin, HasZicbop, HasZicbom, HasZicboz, Es...>();
    }

    /// 拼接两个指令集合；同一扩展的基础表与 C 扩展表按需合成时用
    template <class... A, class... B>
    constexpr auto concat(bundle<A...> a, bundle<B...> b) {
        return set_concat(a, b);
    }

} // namespace cvm2::detail::exec

// ---- 指令模块聚合：各模块在此登记指令集合与 inst_set_of 特化 ----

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

    /// 由扩展列表生成分派表；寄存器组只需带通用寄存器与指令指针，与机器类型无关。
    /// 位宽决定压缩指令取哪一版：32 位的跳转与 64 位的字宽加立即数编码重叠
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

    /// 由已合并的指令集合生成分派表；手动合并基础表与 C 表时用
    template <class Regs, class Mem, class Io, class... Es>
    constexpr auto make_map(bundle<Es...> b) {
        return map_of<Regs, Mem, Io>(b);
    }

} // namespace cvm2::detail::exec
