#pragma once

#include <cstdint>
#include <type_traits>

namespace cvm::detail {

    /// RISC-V 扩展标签。这里只固化「名字」，不承诺实现：
    /// 带不带状态看寄存器组的特化，带不带指令看指令集合的特化。
    /// 两者都没特化的标签就是「已在册、待实现」，加名字本身零成本。
    /// 清单只收 RVA23 规定的强制扩展，可选扩展等确定要用时再加。
    namespace isa {

        // ---- 基础 ISA ----
        struct rv32i {};
        struct rv64i {};

        // ---- 特权模式：不是指令扩展，决定可见的 CSR 与寻址方式 ----
        /// 用户模式。出现即有用户级：状态字多出用户态位宽，页表多出用户页那一套规则
        struct mode_u {};
        /// 监督模式。出现即有监督级：半套控制状态寄存器、监督级返回、两级分页的开关
        struct mode_s {};
        /// 机器模式。机器级恒在，这个标签不带来任何状态，只为把三档写齐时读起来完整
        struct mode_m {};
        struct h {};

        // ---- 单字母非特权扩展 ----
        struct m {};
        /// LR / SC 与 11 条 AMO；引入保留状态
        struct a {};
        struct f {};
        struct d {};
        /// 压缩指令；不引入状态，只决定取指宽度与指令表内容
        struct c {};
        /// 向量的指令全在这里；Zve32x…Zve64d 与 Zvl* 是它的配置子集，不单独设标签
        struct v {};

        // ---- 用户态必需：计数器、控制状态寄存器、整数位操作 ----
        struct zicsr {};
        /// FENCE.I；从 I 独立出来，未启用时连指令表项都不存在
        struct zifencei {};
        /// cycle / time / instret 只读计数器；引入状态，不引入指令
        struct zicntr {};
        struct zihpm {};
        /// B 就是这三个，没有独立的 b 扩展
        struct zba {};
        struct zbb {};
        struct zbs {};

        // ---- 用户态必需：缓存块管理 ----
        struct zicbom {};
        struct zicbop {};
        struct zicboz {};
        /// 缓存块 64 B 且自然对齐
        struct zic64b {};
        /// 保留集连续、自然对齐、最大 64 B
        struct za64rs {};

        // ---- 用户态必需：内存区域保证（平台约束，不贡献指令或状态）----
        /// 主存须支持取指，自然对齐的 2 的幂宽度取指是原子的
        struct ziccif {};
        /// 主存须支持 RsrvEventual
        struct ziccrse {};
        /// 主存须支持 A 的全部原子操作
        struct ziccamoa {};
        /// 主存须支持非对齐 load / store
        struct zicclsm {};

        // ---- 用户态必需：其余标量 ----
        struct zihintpause {};
        struct zihintntl {};
        struct zicond {};
        struct zimop {};
        struct zcmop {};
        struct zcb {};
        struct zfa {};
        struct zfhmin {};
        struct zkt {};
        struct zawrs {};
        struct supm {};

        // ---- 用户态必需：向量（向量扩展隐含这一组配置子集）----
        struct zvfhmin {};
        struct zvbb {};
        struct zvkt {};

        // ---- 地址翻译：决定内存子系统的翻译策略 ----
        /// 裸模式，恒等翻译
        struct svbare {};
        struct sv39 {};
        /// 32 位专用的分页形式；64 位清单里没有它，三种地址模式需要它
        struct sv32 {};

        // ---- 系统态必需：监督模式与地址翻译 ----
        struct svade {};
        /// 页表项带 PBMT 位
        struct svpbmt {};
        /// NAPOT 页
        struct svnapot {};
        /// SINVAL.VMA 与 SFENCE.W.INVAL / SFENCE.INVAL.IR
        struct svinval {};
        struct sstc {};
        struct sscofpmf {};
        struct ssnpm {};
        struct ssu64xl {};
        struct ssstateen {};
        struct ssccptr {};
        struct sstvecd {};
        struct sstvala {};
        struct sscounterenw {};
        struct shgatpa {};
        struct shcounterenw {};
        struct shtvala {};
        struct shvstvecd {};
        struct shvsatpa {};

        /// 标签是否在扩展列表里；供 vram / vio 推导策略用
        template <class E, class... Ext>
        inline constexpr bool has = (std::is_same_v<E, Ext> || ...);

    } // namespace isa

    /// 扩展的静态属性；未特化即不贡献位宽
    template <class E>
    struct isa_traits {
        static constexpr std::uint32_t xlen = 0;
    };
    template <>
    struct isa_traits<isa::rv32i> {
        static constexpr std::uint32_t xlen = 32;
    };
    template <>
    struct isa_traits<isa::rv64i> {
        static constexpr std::uint32_t xlen = 64;
    };

    /// 扩展列表决定的 XLEN：取各标签贡献的最大值。寄存器组在不认识 vcpu 的地方
    /// 也要知道位宽（mstatus 的 UXL、32 位的高半部视图都按它写），故放在这里
    template <class... Ext>
    inline constexpr std::uint32_t xlen_v = [] {
        std::uint32_t m = 0;
        ((m = isa_traits<Ext>::xlen > m ? isa_traits<Ext>::xlen : m), ...);
        return m;
    }();
} // namespace cvm::detail
