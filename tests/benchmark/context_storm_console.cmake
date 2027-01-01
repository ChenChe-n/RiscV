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
set(_context_storm_pt_helper [=[
static void write_context_storm_pt(std::ostream& out, const auto& mem) {
    const auto& s = mem.page_table_tracking_counters();
    out << "CTXPT sfence_total=" << s.sfence_total
        << " clean_elided=" << s.clean_elided
        << " dirty_forced_global=" << s.dirty_forced_global
        << " unknown_forced_global=" << s.unknown_forced_global
        << " scope_forced_global=" << s.scope_forced_global
        << " global_bumps_avoided=" << s.global_bumps_avoided
        << " global_bumps_forced=" << s.global_bumps_forced
        << " pt_pages_marked=" << s.pt_pages_marked
        << " observer_failures=" << s.observer_failures;
    constexpr const char* source_names[] = {
        "guest_va", "store_phys", "host_write", "mapping_write", "cmo",
        "jit_inline", "borrowed", "unknown", "device_dma"};
    for (std::size_t i = 0; i < s.writes_by_source.size(); ++i)
        out << " writes_" << source_names[i] << '=' << s.writes_by_source[i];
    out.put(char{10});
}
]=])
_context_storm_replace(
    "} // namespace\n\nint main(int argc, char** argv) {"
    "} // namespace\n\n${_context_storm_pt_helper}\nint main(int argc, char** argv) {"
    "T4 counter writer")
_context_storm_replace(
    "auto& m       = *m_owner;"
    "auto& m       = *m_owner;\n#ifdef CVM_CONTEXT_STORM_T4_ON\n    if (!m.enable_page_table_write_tracking(true)) {\n        std::fputs(\"[ctx-config] T4 tracking enable failed before firmware load\", stderr);\n        std::fputc(10, stderr);\n        return 2;\n    }\n    std::fputs(\"[ctx-config] T4 tracking=on enabled_after_vm_construction_before_firmware_or_guest_step=1\", stderr);\n#else\n    std::fputs(\"[ctx-config] T4 tracking=off default\", stderr);\n#endif\n    std::fputc(10, stderr);"
    "early T4 opt-in immediately after JIT VM construction")
_context_storm_replace(
    "#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    "cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n                write_context_storm_pt(std::cerr, m.mem());\n#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    "periodic CTXDIAG and T4 counters")
_context_storm_replace(
    "#endif\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;\n}"
    "#endif\n    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    write_context_storm_pt(std::cerr, m.mem());\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;\n}"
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
        "${_context_storm_console_src}"
        "${PROJECT_SOURCE_DIR}/examples/linux-console/terminal.cpp"
        "${_context_storm_console_net}")
    target_include_directories(${_target} PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/linux-console")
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

# Clean throughput target: no dbg_context_diag and no CVM_CONSOLE_DEBUG_STATS.
# T4 mode is selected once at startup so off/on share the same binary layout.
set(_context_storm_throughput_dir
    "${CMAKE_CURRENT_BINARY_DIR}/context-storm-throughput-console")
file(MAKE_DIRECTORY "${_context_storm_throughput_dir}")
set(_context_storm_throughput_src "${_context_storm_throughput_dir}/console.cpp")
file(READ "${PROJECT_SOURCE_DIR}/examples/linux-console/console.cpp"
     _context_storm_throughput_text)
set(_context_storm_throughput_anchor "auto& m       = *m_owner;")
string(FIND "${_context_storm_throughput_text}"
    "${_context_storm_throughput_anchor}" _context_storm_throughput_found)
if(_context_storm_throughput_found EQUAL -1)
    message(FATAL_ERROR
        "Context-storm throughput console: missing post-construction startup anchor")
endif()
string(REPLACE
    "${_context_storm_throughput_anchor}"
    "${_context_storm_throughput_anchor}\n    const char* t4_env = std::getenv(\"CVM_T4_TRACKING\");\n    const bool t4_tracking = t4_env != nullptr && t4_env[0] != char{0} && t4_env[0] != '0';\n    if (t4_tracking && !m.enable_page_table_write_tracking(true)) {\n        std::fputs(\"[ctx-config] T4 tracking enable failed\", stderr);\n        std::fputc(10, stderr);\n        return 2;\n    }\n    std::fputs(t4_tracking ? \"[ctx-config] T4=on\" : \"[ctx-config] T4=off\", stderr);\n    std::fputc(10, stderr);\n    std::fflush(stderr);"
    _context_storm_throughput_text "${_context_storm_throughput_text}")
file(WRITE "${_context_storm_throughput_src}" "${_context_storm_throughput_text}")

add_executable(context_storm_throughput_console EXCLUDE_FROM_ALL
    "${_context_storm_throughput_src}"
    "${PROJECT_SOURCE_DIR}/examples/linux-console/terminal.cpp"
    "${_context_storm_console_net}")
target_include_directories(context_storm_throughput_console PRIVATE
    "${PROJECT_SOURCE_DIR}/examples/linux-console")
target_compile_definitions(context_storm_throughput_console PRIVATE
    CVM_CONSOLE_RVA23=1 CVM_CONSOLE_JIT=1)
target_link_libraries(context_storm_throughput_console PRIVATE
    cvm cvm_flags cvm_jit_platform)
if(WIN32 AND NOT MSVC)
    target_link_libraries(context_storm_throughput_console PRIVATE ws2_32 iphlpapi)
endif()
