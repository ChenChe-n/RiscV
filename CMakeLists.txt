cmake_minimum_required(VERSION 3.20)
project(cvm LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CVM_BUILD_TESTS "Build CVM tests and benchmarks" ON)
option(CVM_BUILD_EXAMPLES "Build CVM examples" ON)
option(CVM_TEST_JIT "Route test vm aliases through jit_vm (31C)" OFF)

# 库接口头文件由宿主使用，浮点实现由 Berkeley SoftFloat 提供
add_subdirectory(third_party/berkeley-softfloat-3)

add_library(cvm INTERFACE)
target_include_directories(cvm INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(cvm INTERFACE BerkeleySoftFloat::softfloat)

# JIT 代码双映射平台绑定（JIT 接口零 OS 头，宿主侧实现编译进平台库）
if(WIN32)
    set(CVM_JIT_PLATFORM_SOURCE examples/linux-console/jit/jit_mem_win.cpp)
else()
    set(CVM_JIT_PLATFORM_SOURCE examples/linux-console/jit/jit_mem_posix.cpp)
endif()
add_library(cvm_jit_platform STATIC ${CVM_JIT_PLATFORM_SOURCE})
target_link_libraries(cvm_jit_platform PUBLIC cvm)

# 宿主侧平台初始化（计时器精度）；OS 头只在平台实现中编译，库接口保持可移植
if(WIN32)
    set(CVM_PLATFORM_SOURCE examples/linux-console/platform/timer_precision_win.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CVM_PLATFORM_SOURCE examples/linux-console/platform/timer_precision_linux.cpp)
else()
    set(CVM_PLATFORM_SOURCE examples/linux-console/platform/timer_precision_generic.cpp)
endif()
add_library(cvm_platform STATIC ${CVM_PLATFORM_SOURCE})
target_include_directories(cvm_platform PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(WIN32)
    # timeBeginPeriod/timeEndPeriod are provided by the Windows multimedia API.
    target_link_libraries(cvm_platform PRIVATE winmm)
endif()
target_link_libraries(cvm INTERFACE cvm_platform)

if(CVM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CVM_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
