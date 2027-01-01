# Build an opt-in console copy in the build tree. The production console source
# and default console/TTY targets are left unchanged.
set(_ctx_diag_console_dir "${CMAKE_CURRENT_BINARY_DIR}/context-diag-console")
file(MAKE_DIRECTORY "${_ctx_diag_console_dir}")
set(_ctx_diag_console_src "${_ctx_diag_console_dir}/console.cpp")
file(READ "${PROJECT_SOURCE_DIR}/examples/linux-console/console.cpp" _ctx_diag_console_text)

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "isa::mode_s, isa::mode_u, isa::vio_uart"
    "isa::mode_s, isa::mode_u, isa::dbg_context_diag, isa::vio_uart"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add dbg_context_diag to measurement console VM")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE "#include <memory>" "#include <memory>\n#include <iostream>"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add iostream to measurement console copy")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    "cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n#ifdef CVM_CONSOLE_DEBUG_STATS\n                {\n                    const auto& s = m.debug().steps.value;"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add periodic CTXDIAG snapshot")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "#endif\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;\n}"
    "#endif\n    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;\n}"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add final CTXDIAG snapshot")
endif()

set(_ctx_diag_pt_helper [=[
static void write_context_diag_pt(std::ostream& out, const auto& mem) {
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
    out << '\n';
}
]=])
set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "} // namespace\n\nint main(int argc, char** argv) {"
    "} // namespace\n\n${_ctx_diag_pt_helper}\nint main(int argc, char** argv) {"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add optional T4 counter writer")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "auto& m       = *m_owner;"
    "auto& m       = *m_owner;\n    const bool pt_tracking = std::getenv(\"CVM_CONSOLE_PT_TRACKING\") != nullptr;\n    if (pt_tracking && !m.enable_page_table_write_tracking()) {\n        std::fprintf(stderr, \"Could not enable page-table write tracking\\n\");\n        return 1;\n    }"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add optional T4 tracking opt-in")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n#ifdef CVM_CONSOLE_DEBUG_STATS"
    "cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n                if (pt_tracking) write_context_diag_pt(std::cerr, m.mem());\n#ifdef CVM_CONSOLE_DEBUG_STATS"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add optional periodic T4 counter snapshot")
endif()

set(_ctx_diag_before "${_ctx_diag_console_text}")
string(REPLACE
    "    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;"
    "    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    if (pt_tracking) write_context_diag_pt(std::cerr, m.mem());\n    return console_stop_signal == 0 ? 0 : 128 + console_stop_signal;"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add final optional T4 counter snapshot")
endif()
file(WRITE "${_ctx_diag_console_src}" "${_ctx_diag_console_text}")

if(WIN32)
    set(_ctx_diag_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_win.cpp")
else()
    set(_ctx_diag_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_posix.cpp")
endif()
add_executable(context_diag_linux_console EXCLUDE_FROM_ALL
    "${_ctx_diag_console_src}"
    "${PROJECT_SOURCE_DIR}/examples/linux-console/terminal.cpp"
    "${_ctx_diag_console_net}")
target_include_directories(context_diag_linux_console PRIVATE
    "${PROJECT_SOURCE_DIR}/examples/linux-console")
target_compile_definitions(context_diag_linux_console PRIVATE CVM_CONSOLE_JIT=1 CVM_CONSOLE_RVA23=1)
target_link_libraries(context_diag_linux_console PRIVATE cvm cvm_flags cvm_jit_platform)
if(WIN32 AND NOT MSVC)
    target_link_libraries(context_diag_linux_console PRIVATE ws2_32 iphlpapi)
endif()
