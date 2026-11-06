#pragma once

/// 指令执行层：取指、查表、路由，以及由扩展列表直接生成分派表。
/// 本层只认识寄存器组，不认识机器类型；依赖方向是机器到分派，不是反过来。
/// 各指令模块经文件尾部的聚合 include 在此登记各自的指令集合。

#include <cstdint>
#include <type_traits>
#include <utility>

#include "cvm/cpu/exec/table.hpp"

namespace cvm::detail::exec {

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
                return {0, make_trap(misaligned_fetch{})};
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
            // 与 4 的对齐差 2：先读半字判长度，非压缩再整字读
            //（整字可能跨 4 字节边界，规整走通用路径）
            load_result<std::uint16_t> half = mem.template fetch<std::uint16_t>(pc);
            if (half.err) [[unlikely]]
                return {0, std::move(half.err)};
            if (is_compressed(half.value))
                return {std::uint32_t{half.value}, {}};
            load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
            if (word.err) [[unlikely]]
                return {0, std::move(word.err)};
            return {word.value, {}};
        } else {
            if ((pc & 3u) != 0) [[unlikely]]
                return {0, make_trap(misaligned_fetch{})};
            load_result<std::uint32_t> word = mem.template fetch<std::uint32_t>(pc);
            if (word.err) [[unlikely]]
                return {0, std::move(word.err)};
            return {word.value, {}};
        }
    }

    /// 两条并列的解码路径：压缩指令固定两级，标准指令两到三级。
    /// 判据只有指令低两位：不是全 1 就是 16 位编码，启用压缩才查压缩表；
    /// 未启用时压缩表不存在，标准路径也拒绝 16 位编码，于是落到非法指令。
    /// 返回空表示该编码未注册
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC>
    constexpr handler_fn<Regs, Mem, Io> lookup(const table<Regs, Mem, Io, NFunct7Rows, HasC>& tab,
                                               std::uint32_t inst) noexcept {
        if constexpr (HasC) {
            if (is_compressed(inst))
                return tab.by_quadrant[quadrant_of(inst)][compressed_funct3_of(inst)].fn;
        }
        if (is_compressed(inst))
            return nullptr;
        const cell<Regs, Mem, Io>& slot = tab.by_opcode[opcode_of(inst)][funct3_of(inst)];
        if (slot.is_end())
            return slot.fn;
        return tab.by_funct7[slot.funct7_row][funct7_of(inst)];
    }

    /// 查表并执行；未注册即报非法指令。
    /// 寄存器组由表类型推导，传机器对象会推导冲突——指令层只接触寄存器组。
    /// 返回空指针表示本条指令已退休
    template <class Regs, class Mem, class Io, std::size_t NFunct7Rows, bool HasC>
    trap_ptr execute(const table<Regs, Mem, Io, NFunct7Rows, HasC>& tab,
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
        static constexpr auto tab = make_table<Regs, Mem, Io, Es...>();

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
    struct inst_set_for<::cvm::isa::c, Xlen> {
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
        constexpr bool has_f = set_has_isa<::cvm::isa::f, Isa...>;
        constexpr bool has_d = set_has_isa<::cvm::isa::d, Isa...>;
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
        if constexpr (set_has_isa<::cvm::isa::mode_s, Isa...> ||
                      set_has_isa<::cvm::isa::mode_u, Isa...>)
            return priv_set<Xlen>::value;
        else
            return bundle<>{};
    }

    /// 把若干扩展的指令集合合成一个 bundle
    template <std::uint32_t Xlen, class... Isa>
    constexpr auto merged_set() {
        auto base = set_concat(set_concat_all(bundle<>{}, inst_set_for<Isa, Xlen>::value...),
                               privilege_of<Xlen, Isa...>());
        if constexpr (set_has_isa<::cvm::isa::c, Isa...>)
            return set_concat(base, compressed_fp_of<Xlen, Isa...>());
        else
            return base;
    }

    template <class Regs, class Mem, class Io, class... Es>
    constexpr auto map_of(bundle<Es...>) {
        return make_table<Regs, Mem, Io, Es...>();
    }

    /// 拼接两个指令集合；同一扩展的基础表与 C 扩展表按需合成时用
    template <class... A, class... B>
    constexpr auto concat(bundle<A...> a, bundle<B...> b) {
        return set_concat(a, b);
    }

} // namespace cvm::detail::exec

// ---- 指令模块聚合：各模块在此登记指令集合与 inst_set_of 特化 ----

#include "cvm/cpu/exec/modules/a.hpp"
#include "cvm/cpu/exec/modules/d.hpp"
#include "cvm/cpu/exec/modules/f.hpp"
#include "cvm/cpu/exec/modules/m.hpp"
#include "cvm/cpu/exec/modules/priv.hpp"
#include "cvm/cpu/exec/modules/rv32i.hpp"
#include "cvm/cpu/exec/modules/rv64i.hpp"
#include "cvm/cpu/exec/modules/zifencei.hpp"
#include "cvm/cpu/exec/modules/zicsr.hpp"

namespace cvm::detail::exec {

    /// 由扩展列表生成分派表；寄存器组只需带通用寄存器与指令指针，与机器类型无关。
    /// 位宽决定压缩指令取哪一版：32 位的跳转与 64 位的字宽加立即数编码重叠
    template <class Regs, class Mem, class Io, std::uint32_t Xlen, class... Isa>
    constexpr auto make_inst_map() {
        return map_of<Regs, Mem, Io>(merged_set<Xlen, Isa...>());
    }

    /// 由已合并的指令集合生成分派表；手动合并基础表与 C 表时用
    template <class Regs, class Mem, class Io, class... Es>
    constexpr auto make_map(bundle<Es...> b) {
        return map_of<Regs, Mem, Io>(b);
    }

} // namespace cvm::detail::exec
