cmake_minimum_required(VERSION 3.20)
project(cvm LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CVM_BUILD_TESTS "Build CVM tests and benchmarks" ON)
option(CVM_BUILD_EXAMPLES "Build CVM examples" ON)

# 库接口头文件由宿主使用，浮点实现由 Berkeley SoftFloat 提供
add_subdirectory(third_party/berkeley-softfloat-3)

add_library(cvm INTERFACE)
target_include_directories(cvm INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(cvm INTERFACE BerkeleySoftFloat::softfloat)

if(CVM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CVM_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
