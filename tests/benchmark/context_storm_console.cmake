# Standalone guest throughput console for the manual context-storm benchmark.
# The benchmark stays out of the default build and CTest suite.
if(WIN32)
    set(_context_storm_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_win.cpp")
else()
    set(_context_storm_console_net "${PROJECT_SOURCE_DIR}/examples/linux-console/net/sock_posix.cpp")
endif()

add_executable(context_storm_throughput_console EXCLUDE_FROM_ALL
    "${PROJECT_SOURCE_DIR}/examples/linux-console/console.cpp"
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
