# 项目文档

这里的文档说明项目边界、稳定约定和各模块用途。易变的实现状态、测试数量、性能数据与开发记录以代码、构建配置和版本历史为准。

## 文档索引

| 文件 | 内容 |
|---|---|
| [overview.md](overview.md) | 项目定位与总体约定 |
| [v2-architecture.md](v2-architecture.md) | v2 模块边界与依赖方向 |
| [conventions.md](conventions.md) | 命名和工程约定 |
| [tools.md](tools.md) | 位操作工具的用途 |
| [encoding.md](encoding.md) | 指令编码与解码的职责 |
| [dispatch.md](dispatch.md) | 指令分派的职责 |
| [isa-extensions.md](isa-extensions.md) | ISA 扩展与配置概念 |
| [registers.md](registers.md) | 架构寄存器状态 |
| [memory.md](memory.md) | 物理存储、翻译与保护 |
| [machine.md](machine.md) | 虚拟机组合与设备总线 |
| [traps.md](traps.md) | 失败与陷入的边界 |
| [time.md](time.md) | 客户机时基的概念 |
| [virtio.md](virtio.md) | 设备与 virtio 的范围 |
| [net.md](net.md) | 用户态网络的范围 |
| [disk.md](disk.md) | 引导盘适配的范围 |
| [elfload.md](elfload.md) | ELF 镜像装载的范围 |
| [dt.md](dt.md) | 设备树生成的范围 |
| [sbi.md](sbi.md) | SBI 固件与负载的范围 |
| [debug.md](debug.md) | 运行观测工具的范围 |
| [testing.md](testing.md) | 构建与测试入口 |
| [performance.md](performance.md) | 性能测量原则 |
| [performance-plan.md](performance-plan.md) | 解释器性能改进的稳定原则 |
| [roadmap.md](roadmap.md) | 长期项目方向 |
| [windows.md](windows.md) | Windows 构建与运行概览 |
| [jit-modules.md](jit-modules.md) | JIT 子系统概览 |
| [jit-plan.md](jit-plan.md) | JIT 设计边界 |
| [rva23u64-handoff.md](rva23u64-handoff.md) | RVA23U64 目标与核验入口 |
| [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md) | 平台契约的阅读边界 |
| [rva23u64-tasks.md](rva23u64-tasks.md) | RVA23U64 验收方法 |
| [zkt-audit.md](zkt-audit.md) | Zkt DIEL 评估原则 |
| [zvkt-audit.md](zvkt-audit.md) | Zvkt DIEL 评估原则 |

## 维护原则

文档只保留稳定的目的、边界和约定。需要知道当前目标、测试或实现状态时，直接检查对应源码、`CMakeLists.txt`、`CMakePresets.json` 和版本历史；不要在文档复制易变清单或计数。新增文档时更新本索引，删除文档时同步移除失效链接。
