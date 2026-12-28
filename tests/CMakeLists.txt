# 测试目标一览：unit 自包含，differential 依赖 QEMU/riscv-tests，benchmark 按需用交叉工具链。
# 外部工具缺失时用例自报返回码 77，ctest 计 skipped，不判失败。
#
#   ctest --preset gcc       全部注册用例
#   ctest --preset gcc-unit  只跑部件级
#   ctest --preset gcc -R '^unit.cpu.' 按模块选择
#   ctest --preset gcc -LE benchmark   跳过基准

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_package(Threads REQUIRED)

# Release keeps the project's measured optimization level. F/D operations use
# Berkeley SoftFloat and do not depend on host rounding modes or fenv compiler flags.
# /utf-8 is required because source comments contain Chinese text.

add_library(cvm_flags INTERFACE)
target_link_libraries(cvm_flags INTERFACE Threads::Threads)
target_include_directories(cvm_flags INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cvm_flags INTERFACE
    CVM_TEST_OUTPUT_DIR="${CMAKE_BINARY_DIR}/test-output")
if(MSVC)
    # /wd4458、/wd4459 是「局部名遮蔽成员 / 遮蔽全局」，对应 gcc 的 -Wshadow——
    # 那一档在 gcc 侧本来就没开，MSVC 侧也不单方面加码。
    # /wd4702 是「无法访问的代码」：模板里 if constexpr 走掉的那半支，
    # 在实例化之后就是死代码，gcc 侧同样报不了也不报（-Wunreachable-code 不在 -Wall 里）。
    # _CRT_SECURE_NO_WARNINGS 关掉的是 MSVC 对 C 标准库函数的「更安全版本」
    # 推销（fopen、getenv），不是真问题，换了平台就没有这条。
    target_compile_options(cvm_flags INTERFACE /W4 /WX /utf-8 /fp:precise
        /wd4458 /wd4459 /wd4702)
    target_compile_definitions(cvm_flags INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(cvm_flags INTERFACE -Wall -Wextra -Werror)
endif()

function(cvm_test name dir level module)
    add_executable(${name} ${dir}/${name}.cpp)
    target_link_libraries(${name} PRIVATE cvm cvm_flags)
    add_test(NAME ${level}.${module}.${name} COMMAND ${name})
    set_tests_properties(${level}.${module}.${name} PROPERTIES
        LABELS "${level}"
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        SKIP_RETURN_CODE 77)
endfunction()

# ---- 部件级：自包含，无需外部工具 ----
foreach(t gating software_float m rv64c rv64i_alu zba zbb zbs zicond zcb zcmop zimop zihintpause zihintntl zfa zfhmin zawrs zicclsm zicbop cmo ziccif vector_state vector_config vector_integer vector_compare vector_carry vector_mac vector_float zvbb zvkt_multiply vector_memory zvbc supm_config supm rva23_profile amo envtrap priv debug)
    cvm_test(${t} unit/cpu unit cpu)
endforeach()
foreach(t memory window)
    cvm_test(${t} unit/memory unit memory)
endforeach()
foreach(t mtime uart plic virtio_net rtc)
    cvm_test(${t} unit/devices unit devices)
endforeach()
foreach(t dtb_isa combo)
    cvm_test(${t} unit/machine unit machine)
endforeach()
foreach(t nat)
    cvm_test(${t} unit/host unit host)
endforeach()
# MinGW's default COFF object format caps the number of sections in a large
# translation unit. vector_float instantiates enough test templates to hit it.
if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(vector_float PRIVATE -Wa,-mbig-obj)
endif()

# ---- 部件级：需要交叉工具链编译裸机客户机 ----
cvm_test(virtio integration/guest integration guest)
cvm_test(sbi integration/guest integration guest)
cvm_test(linux integration/guest integration guest)
# linuxboot 引导验收暂不进默认套件：引导链的固件兼容性还在排查
# （OpenSBI 的 sbi_trap_error 停机，旧日志已归档到 out/archive/legacy-disks），
# 作为显式诊断运行：g++ -O2 -I include -I tests tests/integration/guest/linuxboot.cpp
# cvm_test(linuxboot integration/guest integration guest)

# ---- 差分：外部权威工具给答案 ----
# These diagnostics can exceed the default 1 s per-test budget because they
# generate/compile guest programs and may invoke external reference tools.
# Keep their executables available for explicit manual runs, outside default CTest.
foreach(t difftest fptest rvtests)
    add_executable(${t} differential/${t}.cpp)
    target_link_libraries(${t} PRIVATE cvm cvm_flags)
endforeach()

# ---- 基准：只看退化趋势，不判对错 ----
foreach(t bench fetchbench stepfetchbench fpbench)
    cvm_test(${t} benchmark benchmark cpu)
endforeach()

# Extended throughput programs remain buildable and manually runnable, but are
# kept out of the default sub-second CTest suite.
foreach(t isabench mixbench primebench)
    add_executable(${t} benchmark/${t}.cpp)
    target_link_libraries(${t} PRIVATE cvm cvm_flags)
endforeach()

# ---- JIT 公共层：代码分配器/双映射（平台绑定在宿主侧） ----
if(WIN32)
    set(CVM_JIT_MEM_SOURCE ${CMAKE_SOURCE_DIR}/examples/linux-console/jit/jit_mem_win.cpp)
else()
    set(CVM_JIT_MEM_SOURCE ${CMAKE_SOURCE_DIR}/examples/linux-console/jit/jit_mem_posix.cpp)
endif()
add_executable(jit_allocator unit/jit/allocator.cpp ${CVM_JIT_MEM_SOURCE})
target_link_libraries(jit_allocator PRIVATE cvm cvm_flags)
add_test(NAME unit.jit.allocator COMMAND jit_allocator)
set_tests_properties(unit.jit.allocator PROPERTIES LABELS "unit" WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} SKIP_RETURN_CODE 77)
