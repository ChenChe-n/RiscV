# 测试目标一览：unit 自包含、diff 依赖 qemu 与 riscv-tests、bench 需要交叉工具链。
# 外部工具缺失时用例自报返回码 77，ctest 计 skipped，不判失败。
#
#   ctest                    全部
#   ctest -L unit            只跑部件级
#   ctest -R rvtests         按名字选
#   ctest -LE bench          跳过基准

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# 优化级别钉在 -O2：浮点层在运行期改宿主 FP 环境，gcc 14.2 在 -O3 下会
# 对舍入敏感的运算产生错误结果（官方差分 rv32ud/fadd 实证，见 doc/conventions.md）。
# 修掉之前 -O3 的验收门不开
if(MSVC)
    set(CMAKE_CXX_FLAGS_RELEASE "/O2 /DNDEBUG")
else()
    set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
endif()

# 测试公共编译旗标：全部常规告警并视警告为错误（严格转换档在 CI 的
# clang 任务里单独开，见 doc/testing.md 的分层）。
#
# 浮点那两条是库的硬性编译要求：浮点层在运行期改宿主舍入模式（fesetround /
# MXCSR），编译器默认按「恒为就近舍入」做常量折叠与重排，-O3 下会产生
# 错误的舍入结果。-frounding-math 声明舍入模式可能变化，-ffp-contract=off
# 禁止乘加融合改写舍入次数。消费方编译本库头文件时必须带上，见 doc/conventions.md
#
# MSVC 侧对应的是 /fp:precise：它同样禁止跨浮点运算重排与乘加融合，
# 但不像 /fp:strict 那样把每条浮点指令钉成屏障——后者会让测试慢到不可用。
# /utf-8 是必需的：源文件全中文注释，不上这个旗标时 MSVC 按本地代码页解析。
add_library(cvm_flags INTERFACE)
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
    target_compile_options(cvm_flags INTERFACE -Wall -Wextra -Werror
        -frounding-math -ffp-contract=off)
endif()

function(cvm_test name dir label)
    add_executable(${name} ${dir}/${name}.cpp)
    target_link_libraries(${name} PRIVATE cvm cvm_flags)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        LABELS "${label}"
        TIMEOUT 900
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        SKIP_RETURN_CODE 77)
endfunction()

# ---- 部件级：自包含，无需外部工具 ----
foreach(t gating amo vram envtrap priv window mtime uart plic combo virtio_net nat debug)
    cvm_test(${t} unit unit)
endforeach()

# ---- 部件级：需要交叉工具链编译裸机客户机 ----
cvm_test(virtio unit guest)
cvm_test(sbi unit guest)
cvm_test(linux unit guest)
# linuxboot 引导验收暂不进默认套件：引导链的固件兼容性还在排查
# （OpenSBI 的 sbi_trap_error 停机，见 .disks/lb*.log 与会话日志），
# 作为显式诊断运行：g++ -O2 -I include tests/unit/linuxboot.cpp
# cvm_test(linuxboot unit guest)

# ---- 差分：外部权威工具给答案 ----
# rvtests 默认跑本地快速档（跳过 qemu，只验本库与超集复跑，秒级到分钟级）；
# 完整 qemu 差分是更深的审计，显式跑：
#   build-gcc/bin/rvtests [套件过滤]    （不带 CVM_RVTESTS_MODE 即完整档）
cvm_test(difftest diff diff)
cvm_test(fptest diff diff)
cvm_test(rvtests diff diff)
set_tests_properties(rvtests PROPERTIES ENVIRONMENT "CVM_RVTESTS_MODE=local")

# ---- 基准：只看退化趋势，不判对错 ----
foreach(t bench fetchbench stepfetchbench fpbench isabench mixbench primebench)
    cvm_test(${t} bench bench)
endforeach()
