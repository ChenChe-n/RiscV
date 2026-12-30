# JIT 子系统概览

JIT 是 CVM 的一条机器代码执行路径，与解释器共享客户机架构语义，并可在不支持或不适用时回到通用执行路径。

JIT 代码涉及客户机解码、代码缓存、内存访问和宿主后端。平台相关代码由宿主构建配置提供。内部模块和支持范围会随实现变化，不在本文复制目录清单或 API 细节。

当前后端、构建开关和测试入口请查阅 `include/cvm2/jit/`、`tests/CMakeLists.txt`、`examples/linux-console/CMakeLists.txt` 与 `CMakePresets.json`。
