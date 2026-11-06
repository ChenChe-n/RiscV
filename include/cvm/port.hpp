#pragma once

/// 编译器差异的唯一落点：库的其他部分不出现任何一家编译器专有的写法。
///
/// 只收「没有标准写法、又必须由编译器给」的能力。能用标准 C++ 表达的
/// 一律不进这里——写进来的每一条都要在三个编译器上都有实证。

// ---------------------------------------------------------------- 强制内联

/// 热路径上的小函数不内联，代价是每条指令一次调用。实测这一项能吃掉
/// 四成吞吐（见性能那篇），所以判定权不能交给编译器的内联启发式。
///
/// 用前置说明符的形式，好让它同时贴在三处：类内成员、类外函数模板、
/// 类内友元定义。不带后缀写法，也不自带分号。
#if defined(_MSC_VER)
#    define CVM_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#    define CVM_FORCE_INLINE inline __attribute__((always_inline))
#else
#    define CVM_FORCE_INLINE inline
#endif

/// 明确拒绝内联。用途相反：把一段冷路径挡在热函数之外，好让热函数保住
/// 叶子资格。MSVC 没有「不许内联」的开关，只有一个声明说明符能达成同样效果
#if defined(_MSC_VER)
#    define CVM_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#    define CVM_NOINLINE __attribute__((noinline))
#else
#    define CVM_NOINLINE
#endif

// ---------------------------------------------------------------- 空成员占位

/// 空类型成员不占字节。策略对象（保护条目、设备窗口、保留集）未启用时是空类型，
/// 未启用即不存在靠这条落地，所以属性必须真的生效。
///
/// MSVC 把标准的 [[no_unique_address]] 当注释（14.51 实测：与不加属性同为 8 字节），
/// 只认自家的拼法。少这一条，裸模式内存对象白胖 16 字节，跨编译器的布局断言也对不上
#if defined(_MSC_VER)
#    define CVM_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#    define CVM_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

// ---------------------------------------------------------------- 浮点状态字

/// 能否直接读写 SSE 状态字。浮点层靠它绕开标准库的清标志接口——那条路
/// 要走 x87 的保存与恢复，单次开销比整条解释器单步还大。
/// 判据各家不同：GCC 与 Clang 给 __SSE2__，MSVC 只给平台宏（x64 上 SSE2 恒在）。
///
/// 但 clang 不走这条路：LLVM 允许把纯浮点指令搬到 volatile asm 之上，于是
/// 「运算后读状态」可能被提到运算前，读回的是刚清空的标志（实测整档 fflags 全 0）。
/// 只有 -ffp-exception-behavior=strict 才让它把浮点指令钉住，那条旗标会拖慢整层，
/// 不为一处优化付这个价——clang 上退回 fenv，一次调用换一次正确。
/// 定义 CVM_NO_MXCSR 可以强制退回标准接口，用于对照排查
#if !defined(CVM_FP_MXCSR) && !defined(CVM_NO_MXCSR) && !defined(__clang__) &&            \
    (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#    define CVM_FP_MXCSR 1
#endif
