# Explicit diagnostic-only console pair for context-storm measurements.
# The generated copy and target are isolated in the build tree; production
# console sources and default targets are unchanged.
set(_context_storm_console_dir "${CMAKE_CURRENT_BINARY_DIR}/context-storm-console")
file(MAKE_DIRECTORY "${_context_storm_console_dir}")
set(_context_storm_console_src "${_context_storm_console_dir}/console.cpp")
file(READ "${PROJECT_SOURCE_DIR}/examples/linux-console/console.cpp" _context_storm_console_text)

macro(_context_storm_replace old_text new_text description)
    string(FIND "${_context_storm_console_text}" "${old_text}" _context_storm_found)
    if(_context_storm_found EQUAL -1)
        message(FATAL_ERROR "Context-storm generated console: missing ${description} anchor")
    endif()
    string(REPLACE "${old_text}" "${new_text}" _context_storm_console_text
           "${_context_storm_console_text}")
endmacro()

_context_storm_replace(
    "isa::mode_s, isa::mode_u, isa::vio_uart"
    "isa::mode_s, isa::mode_u, isa::dbg_context_diag, isa::vio_uart"
    "CTXDIAG VM extension")
_context_storm_replace(
    "#include <memory>"
    "#include <memory>\n#include <iostream>"
    "iostream include")
_context_storm_replace(
    "auto&       m       = *m_owner;"
    "auto&       m       = *m_owner;\n#ifdef CVM_CONTEXT_STORM_T4_ON\n    if (!m.enable_page_table_write_tracking(true)) {\n        std::fprintf(stderr, \"[ctx-config] T4 tracking enable failed before firmware load\\n\");\n        return 2;\n    }\n    std::fprintf(stderr, \"[ctx-config] T4 tracking=on enabled_after_vm_construction_before_firmware_or_guest_step=1\\n\");\n#else\n    std::fprintf(stderr, \"[ctx-config] T4 tracking=off default\\n\");\n#endif"
    "early T4 opt-in immediately after JIT VM construction")
_context_storm_replace(
    "#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    "cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n                {\n                    const auto& p = m.mem().page_table_tracking_counters();\n                    std::fprintf(stderr, \"[pttrack] sfence=%llu clean_elided=%llu dirty_global=%llu unknown_global=%llu scope_global=%llu avoided=%llu forced=%llu pt_pages=%llu observer_failures=%llu\\n\",\n                        static_cast<unsigned long long>(p.sfence_total),\n                        static_cast<unsigned long long>(p.clean_elided),\n                        static_cast<unsigned long long>(p.dirty_forced_global),\n                        static_cast<unsigned long long>(p.unknown_forced_global),\n                        static_cast<unsigned long long>(p.scope_forced_global),\n                        static_cast<unsigned long long>(p.global_bumps_avoided),\n                        static_cast<unsigned long long>(p.global_bumps_forced),\n                        static_cast<unsigned long long>(p.pt_pages_marked),\n                        static_cast<unsigned long long>(p.observer_failures));\n                }\n#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    "periodic CTXDIAG and T4 counters")
_context_storm_replace(
    "#endif\n    return 0;\n}"
    "#endif\n    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    {\n        const auto& p = m.mem().page_table_tracking_counters();\n        std::fprintf(stderr, \"[pttrack-final] sfence=%llu clean_elided=%llu dirty_global=%llu unknown_global=%llu scope_global=%llu avoided=%llu forced=%llu pt_pages=%llu observer_failures=%llu\\n\",\n            static_cast<unsigned long long>(p.sfence_total),\n            static_cast<unsigned long long>(p.clean_elided),\n            static_cast<unsigned long long>(p.dirty_forced_global),\n            static_cast<unsigned long long>(p.unknown_forced_global),\n            static_cast<unsigned long long>(p.scope_forced_global),\n            static_cast<unsigned long long>(p.global_bumps_avoided),\n            static_cast<unsigned long long>(p.global_bumps_forced),\n            static_cast<unsigned long long>(p.pt_pages_marked),\n            static_cast<unsigned long long>(p.observer_failures));\n    }\n    return 0;\n}"
    "final CTXDIAG and T4 counters")
file(WRITE "${_context_storm_console_src}" "${_context_storm_console_text}")

if(WIN32)
    set(_context_storm_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_win.cpp")
else()
    set(_context_storm_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_posix.cpp")
endif()

foreach(_tracking IN ITEMS off on)
    set(_target "context_storm_console_t4_${_tracking}")
    add_executable(${_target} EXCLUDE_FROM_ALL
        "${_context_storm_console_src}" "${_context_storm_console_net}")
    target_compile_definitions(${_target} PRIVATE
        CVM_CONSOLE_RVA23=1 CVM_CONSOLE_JIT=1 CVM_CONSOLE_DEBUG_STATS=1)
    if(_tracking STREQUAL "on")
        target_compile_definitions(${_target} PRIVATE CVM_CONTEXT_STORM_T4_ON=1)
    endif()
    target_link_libraries(${_target} PRIVATE cvm cvm_flags cvm_jit_platform)
    if(WIN32 AND NOT MSVC)
        target_link_libraries(${_target} PRIVATE ws2_32 iphlpapi)
    endif()
endforeach()
