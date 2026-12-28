#pragma once

#include "cvm2/cvm2.hpp"

#ifdef CVM_TEST_JIT
#include <cvm2/jit/jit_vm.hpp>
#include <cvm2/jit/arch/x86-64/backend.hpp>
#endif

namespace cvm2 {

#ifdef CVM_TEST_JIT
template <class... Ext>
using test_vm = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, Ext...>;

inline constexpr bool cvm_test_jit_enabled = true;
#else
template <class... Ext>
using test_vm = cvm2::vm<Ext...>;

inline constexpr bool cvm_test_jit_enabled = false;
#endif

    /// 给只接受 vm<Ext...>& 的库装载/DTB 接口取底层解释器机器；
    /// 普通 vm 返回自身，jit_vm 返回包装的 inner()，两种编译模式通用。
    template <class M>
    constexpr auto& raw_vm(M& m) noexcept {
        if constexpr (requires { m.inner(); })
            return m.inner();
        else
            return m;
    }

} // namespace cvm2

#define CVM_TEST_VM(...) ::cvm2::test_vm<__VA_ARGS__>
