# RVA23U64 进度

目标：逐步补齐 `RVA23U64`；扩展关闭时由编译期门控裁切，不增加运行时检查或状态。`Zifencei` 可选，S-mode 不在目标内，Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单与全部数据操作数的 DIEL 审查；补齐支持平台的逐 handler 代码生成分类和必要的时延证据。现有功能测试不构成 DIEL 证明，见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV memory/restart**：继续核验其余访存模式的跨页 fault/restart 组合，确认 fault 后 `vstart`、部分写回及重启行为。
- [ ] **RVV overlap/EEW**：继续核对融合运算、mixed-EEW、`v0` 和 agnostic 写回的规范边界。
- [ ] **Profile acceptance**：审查剩余状态、CSR、权限和扩展组合；完成 RVA23U64 组合验收。

## 已完成范围

Berkeley SoftFloat 已集成，标量 F/D 与向量浮点使用软件浮点。RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现并持续验收。可选 `Zvbc` 已实现 e64 `vclmul.vv/.vx`、`vclmulh.vv/.vx`，并覆盖扩展门控、RV32 标量零扩展、mask/tail、重叠、非法 SEW 和 DTB 报告。

## 最近验证

- 2026-12-20：G++ 14.2 Linux x86-64 与 Windows x86-64 全量 unit 均 **46/46 通过**；Linux `vector_memory` **69 个内部用例通过**。Windows `vector_memory` 定向套件也通过，新增 FOF 多字节 element 跨页首 fault 重启和后续 fault 抑制覆盖。
- 2026-12-20：`build-zvkt-gcc` 完整重建后全量 unit **46/46 通过**。除前述 bit-reverse、`vclmul`、e64 `vrgatherei16` 和多寄存器 overlap 覆盖外，八种 RVV mask-Boolean 操作新增 Zvkt truth-table、prestart/tail 测试；Zvkt 实例采用位运算和 mask 写回，普通 V 实例保留原路径。G++ 14.2 Windows x86-64 对 `vmand.mm`、`vmnand.mm` 的 per-element 代码路径抽查未发现 mask 操作数驱动的条件跳转，范围与限制见 [zvkt-audit.md](zvkt-audit.md)。此抽查不是通用 DIEL 证明。
- Zvkt 与 Zvbc 的有限代码生成审查及其适用范围见 [zvkt-audit.md](zvkt-audit.md)；窄化证据不视为通用恒定时延证明。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
