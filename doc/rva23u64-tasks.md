# RVA23U64 进度

目标：逐步补齐 `RVA23U64`。可选扩展静态门控；关闭时不增加运行时检查或状态。`Zifencei` 可选，S-mode 非目标，Zihpm 满足规范最低要求。

## 待完成

- [ ] **Zvkt**：继续按 Vector Crypto §32.1.2.15 审查 Zvbb、Zvbc 和列明的 RVV 指令。已有 count、shift、rotate、multiply/MAC、carry/borrow 的固定路径和功能测试；目标码分类与宿主时延证据未完成。未实现 Zvbc，不宣称完整 DIEL。
- [ ] **RVV memory/restart**：已有 unit-stride、strided、indexed、segment、whole-register 的缺页、重启、跨页和 masked-lane 覆盖；新增 `vlm/vsm` 的 `vstart` 超过打包长度边界用例。继续检查 fault-only-first、其他 `vstart` 边界和访存模式组合。
- [ ] **RVV overlap/EEW**：已增加 widening MAC 目的组同时与两个窄源组合法高端重叠的快照用例。继续按指令族核对 widening/narrowing、浮点融合、mixed-EEW、`v0` 和 agnostic 写回规则。
- [ ] **Profile acceptance**：继续核对 RVA23U64 状态、CSR、权限及扩展组合；已有 U-only、UXL、FS/VS、Supm tagged-load/MXR 和相关拒绝路径测试。

## 已完成范围

- Berkeley SoftFloat 已接入，标量 F/D 与向量浮点使用软件浮点位模式运算。
- RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现并持续扩展测试。
- `SFENCE.VMA` 在 U-only 配置不可用；U-mode 执行会产生非法指令陷阱。
- 关闭 F/D 的整数-only Release 构建抽查未包含 SoftFloat 浮点运算符号；证据仅适用于已审查构建。

## 最近验证

- 2026-12-20，G++ 14.2 Windows x86-64 Release 全目标构建成功，`ctest -L unit`：44/44 通过。覆盖 Zvkt 固定轮数乘法/MAC、carry/borrow 边界、widening MAC 双源重叠，以及 `vlm/vsm` 打包长度外的 `vstart`。功能测试不构成 DIEL 或跨宿主恒定时延证明。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，标量时序审查见 [zkt-audit.md](zkt-audit.md)，向量审查见 [zvkt-audit.md](zvkt-audit.md)。
