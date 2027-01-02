#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

#include "cvm2/cvm2.hpp"
#include "cvm2/jit/arch/x86-64/backend.hpp"
#include "cvm2/jit/jit_vm.hpp"
#include "cvm2/platform/timer_precision.hpp"
#include "framework/framework.hpp"

#if defined(__linux__)
#    include <sys/prctl.h>
#endif

namespace {

    using cvm2test::check;
    using cvm2test::check_eq;

    namespace isa = cvm2::isa;
    using scope_t = cvm2::platform::timer_precision_scope;

#if defined(__linux__)
    unsigned long timer_slack() {
        const long slack = prctl(PR_GET_TIMERSLACK, 0, 0, 0, 0);
        check(slack >= 0, "PR_GET_TIMERSLACK should succeed");
        return static_cast<unsigned long>(slack);
    }
#endif

} // namespace

CVMT_CASE(timer_precision_nested_reference_count) {
    const unsigned before = cvm2::platform::detail::precision_reference_count();
#if defined(__linux__)
    const unsigned long old_slack = timer_slack();
#endif
    {
        scope_t outer;
        check(outer.active(), "outer timer precision scope should acquire");
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "first scope should add one reference");
#else
        check_eq(cvm2::platform::detail::precision_reference_count(), 0u,
                 "unsupported platforms should keep the no-op reference count");
#endif
#if defined(__linux__)
        check_eq(timer_slack(), 1ul, "first scope should request minimum timer slack");
#endif
        {
            scope_t inner;
            check(inner.active(), "nested timer precision scope should acquire");
#if defined(_WIN32) || defined(__linux__)
            check_eq(cvm2::platform::detail::precision_reference_count(), before + 2,
                     "nested scope should add one reference");
#endif
        }
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "destroying nested scope should preserve outer reference");
#endif
#if defined(__linux__)
        check_eq(timer_slack(), 1ul, "nested release should keep minimum timer slack");
#endif
    }
#if defined(_WIN32) || defined(__linux__)
    check_eq(cvm2::platform::detail::precision_reference_count(), before,
             "last scope should release its reference");
#endif
#if defined(__linux__)
    check_eq(timer_slack(), old_slack, "last scope should restore previous timer slack");
#endif
}

CVMT_CASE(timer_precision_vm_lifecycle) {
    using vm_t = cvm2::vm<isa::rv64i, isa::zicsr>;
    const unsigned before = cvm2::platform::detail::precision_reference_count();
#if defined(__linux__)
    const unsigned long old_slack = timer_slack();
#endif
    {
        vm_t m{1u << 20};
        (void)m;
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "VM construction should acquire timer precision automatically");
#endif
#if defined(__linux__)
        check_eq(timer_slack(), 1ul, "VM construction should set minimum timer slack");
#endif
        {
            vm_t nested{1u << 20};
            (void)nested;
#if defined(_WIN32) || defined(__linux__)
            check_eq(cvm2::platform::detail::precision_reference_count(), before + 2,
                     "nested VM should share the platform reference count");
#endif
        }
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "destroying nested VM should preserve outer VM request");
#endif
        m.reset();
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "VM reset should retain its existing timer precision reference");
#endif
    }
#if defined(_WIN32) || defined(__linux__)
    check_eq(cvm2::platform::detail::precision_reference_count(), before,
             "destroying last VM should release timer precision");
#endif
#if defined(__linux__)
    check_eq(timer_slack(), old_slack, "VM shutdown should restore previous timer slack");
#endif
}

CVMT_CASE(timer_precision_jit_vm_lifecycle) {
    using jit_vm_t = cvm2::jit::jit_vm<cvm2::jit::x86_64::backend, isa::rv64i>;
    const unsigned before = cvm2::platform::detail::precision_reference_count();
#if defined(__linux__)
    const unsigned long old_slack = timer_slack();
#endif
    {
        jit_vm_t m{1u << 20};
        (void)m;
#if defined(_WIN32) || defined(__linux__)
        check_eq(cvm2::platform::detail::precision_reference_count(), before + 1,
                 "JIT VM construction should acquire timer precision through its VM");
#endif
#if defined(__linux__)
        check_eq(timer_slack(), 1ul, "JIT VM construction should set minimum timer slack");
#endif
    }
#if defined(_WIN32) || defined(__linux__)
    check_eq(cvm2::platform::detail::precision_reference_count(), before,
             "JIT VM destruction should release timer precision through its VM");
#endif
#if defined(__linux__)
    check_eq(timer_slack(), old_slack, "JIT VM shutdown should restore previous timer slack");
#endif
}

CVMT_CASE(timer_precision_concurrent_threads) {
    constexpr std::size_t thread_count = 6;
    std::array<std::thread, thread_count> threads;
    std::array<std::atomic<bool>, thread_count> passed{};
    for (std::size_t i = 0; i < thread_count; ++i) {
        threads[i] = std::thread([&, i] {
#if defined(__linux__)
            const unsigned long old_slack = timer_slack();
#endif
            {
                scope_t outer;
                scope_t inner;
                bool ok = outer.active() && inner.active();
#if !defined(_WIN32)
#    if defined(__linux__)
                ok = ok && cvm2::platform::detail::precision_reference_count() == 2;
#    endif
#endif
#if defined(__linux__)
                ok = ok && timer_slack() == 1ul;
#endif
                passed[i].store(ok, std::memory_order_relaxed);
            }
#if defined(__linux__)
            passed[i].store(passed[i].load(std::memory_order_relaxed) &&
                                timer_slack() == old_slack,
                            std::memory_order_relaxed);
#endif
        });
    }
    for (auto& thread : threads)
        thread.join();
    for (const auto& result : passed)
        check(result.load(std::memory_order_relaxed),
              "concurrent thread scopes should acquire and restore independently");
}

int main(int argc, char** argv) {
    return cvm2test::main_all(argc, argv);
}
