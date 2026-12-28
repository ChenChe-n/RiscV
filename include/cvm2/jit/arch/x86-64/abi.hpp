#pragma once

/// x86-64 宿主 ABI：Win64 与 SysV x64 的参数、栈和固定寄存器约定。
/// 与指令翻译分离，便于未来由独立子代理维护调用/出口桩。

#include <cstddef>

namespace cvm2::jit::x86_64 {

    enum class abi { sysv, windows };
#if defined(_WIN32)
    inline constexpr abi native_abi = abi::windows;
#else
    inline constexpr abi native_abi = abi::sysv;
#endif

    struct abi_traits {
        static constexpr std::size_t stack_alignment      = 16;
        static constexpr std::size_t windows_shadow_space = 32;
        static constexpr bool        has_shadow_space     = native_abi == abi::windows;
        // Entry RSP is 8 mod 16. The prologue saves eight GPRs (64 bytes),
        // retaining that skew. Before a future CALL, reserve 8 bytes to align
        // RSP plus the Win64 32-byte home area; SysV reserves only the padding.
        static constexpr std::size_t call_alignment_padding = 8;
        static constexpr std::size_t call_stack_reservation =
            call_alignment_padding + (has_shadow_space ? windows_shadow_space : 0);
        static constexpr unsigned    context_arg          = native_abi == abi::windows ? 1u : 7u;
        // R12=guest x base, R13=run context, R14=JIT TLB, R15=retired counter.
        static constexpr unsigned guest_x                 = 12;
        static constexpr unsigned context                 = 13;
        static constexpr unsigned tlb                     = 14;
        static constexpr unsigned retired                 = 15;
    };

} // namespace cvm2::jit::x86_64
