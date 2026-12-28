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

} // namespace cvm2

#define CVM_TEST_VM(...) ::cvm2::test_vm<__VA_ARGS__>
