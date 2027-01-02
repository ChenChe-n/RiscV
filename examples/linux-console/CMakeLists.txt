if(WIN32)
    set(CVM_CONSOLE_NET_SOURCE net/sock_win.cpp)
else()
    set(CVM_CONSOLE_NET_SOURCE net/sock_posix.cpp)
endif()

set(CVM_CONSOLE_TERMINAL_SOURCE terminal.cpp)
add_executable(console EXCLUDE_FROM_ALL console.cpp ${CVM_CONSOLE_TERMINAL_SOURCE} ${CVM_CONSOLE_NET_SOURCE})
add_executable(console_rva23 EXCLUDE_FROM_ALL console_rva23.cpp ${CVM_CONSOLE_TERMINAL_SOURCE} ${CVM_CONSOLE_NET_SOURCE})
target_link_libraries(console PRIVATE cvm cvm_flags)
target_link_libraries(console_rva23 PRIVATE cvm cvm_flags)

# JIT console targets: same host I/O and guest profile, but guest execution goes
# through jit_vm<host backend>; the platform library supplies the dual-mapped
# code memory (cvm_jit_platform is defined by the top-level CMakeLists).
add_executable(console_jit EXCLUDE_FROM_ALL console.cpp ${CVM_CONSOLE_TERMINAL_SOURCE} ${CVM_CONSOLE_NET_SOURCE})
add_executable(console_rva23_jit EXCLUDE_FROM_ALL console_rva23_jit.cpp ${CVM_CONSOLE_TERMINAL_SOURCE} ${CVM_CONSOLE_NET_SOURCE})
target_compile_definitions(console_jit PRIVATE CVM_CONSOLE_JIT=1)
target_link_libraries(console_jit PRIVATE cvm cvm_flags cvm_jit_platform)
target_link_libraries(console_rva23_jit PRIVATE cvm cvm_flags cvm_jit_platform)

if(WIN32 AND NOT MSVC)
    target_link_libraries(console PRIVATE ws2_32 iphlpapi)
    target_link_libraries(console_rva23 PRIVATE ws2_32 iphlpapi)
    target_link_libraries(console_jit PRIVATE ws2_32 iphlpapi)
    target_link_libraries(console_rva23_jit PRIVATE ws2_32 iphlpapi)
endif()
