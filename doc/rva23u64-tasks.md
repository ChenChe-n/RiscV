# RVA23U64 验收方法

RVA23U64 的完整验收需要覆盖 profile 要求的架构行为、扩展组合和适用平台契约。功能测试、源码审查或单个目标平台的结果都只能支持其明确覆盖的范围。

Zkt 与 Zvkt 涉及 DIEL 约束。标签存在或功能测试通过并不能证明恒定时延；评估必须界定规范范围、编译产物、宿主平台和证据能力。参见 [Zkt](zkt-audit.md) 与 [Zvkt](zvkt-audit.md)。

当前配置与测试入口见 `CMakePresets.json`、`tests/CMakeLists.txt` 和 [测试说明](testing.md)。具体待办与完成状态应从代码和测试中核对，不在此维护易变清单。
