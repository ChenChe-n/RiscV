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
    "#endif\n    return 0;\n}"
    "#endif\n    cvm2::detail::debug::write_context_diag(std::cerr, m.debug());\n    return 0;\n}"
    _ctx_diag_console_text "${_ctx_diag_console_text}")
if(_ctx_diag_console_text STREQUAL _ctx_diag_before)
    message(FATAL_ERROR "Could not add final CTXDIAG snapshot")
endif()
file(WRITE "${_ctx_diag_console_src}" "${_ctx_diag_console_text}")

if(WIN32)
    set(_ctx_diag_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_win.cpp")
else()
    set(_ctx_diag_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_posix.cpp")
endif()
add_executable(context_diag_linux_console EXCLUDE_FROM_ALL
    "${_ctx_diag_console_src}" "${_ctx_diag_console_net}")
target_compile_definitions(context_diag_linux_console PRIVATE CVM_CONSOLE_JIT=1)
target_link_libraries(context_diag_linux_console PRIVATE cvm cvm_flags cvm_jit_platform)
if(WIN32 AND NOT MSVC)
    target_link_libraries(context_diag_linux_console PRIVATE ws2_32 iphlpapi)
endif()
