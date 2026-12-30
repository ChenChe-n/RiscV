# 验证体系

项目使用 CMake 构建，并通过 CTest 运行已注册测试。测试可覆盖独立组件、集成行为和外部工具比较；实际注册内容由 CMake 配置决定。

## 常用入口

```sh
cmake --preset gcc
cmake --build --preset gcc
ctest --preset gcc -N
ctest --preset gcc -L unit
ctest --preset gcc
```

可用配置预设、构建预设和测试预设以 `CMakePresets.json` 为准。测试名称、标签、依赖和当前注册数量以 `tests/CMakeLists.txt` 与 CTest 查询结果为准。外部工具相关测试可能因本机环境而不可运行；查看单项输出确认实际结果。

若需只运行受改动影响的功能测试，可查看 `python tools/affected_tests.py --help`；选择与执行行为由该脚本定义。项目也包含 JIT 相关测试和运行目标，具体选项与平台条件以 CMake 配置为准。

不要把测试通过等同于完整 ISA profile 或平台时序保证。涉及规范符合性时，应明确核对范围、目标平台和证据类型。
