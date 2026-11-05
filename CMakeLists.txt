cmake_minimum_required(VERSION 3.20)
project(cvm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 库本体：纯头文件，宿主把 include/ 拿走即可用
add_library(cvm INTERFACE)
target_include_directories(cvm INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

enable_testing()
add_subdirectory(tests)
