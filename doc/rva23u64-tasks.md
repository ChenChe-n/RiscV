# RVA23U64 进度

目标：逐步补齐 `RVA23U64`。扩展关闭时由编译期门控裁切，不增加运行时检查或状态。`Zifencei` 可选；S-mode 不属于目标；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：继续按 Vector Crypto §32.1.2.15 审查已实现的 Zvbb 和 RVV 指令。固定轮数 count、shift、rotate、multiply/MAC、carry/borrow 已有实现与功能测试；新增 Zvkt-enabled `vclz.v` 的 mask、`vstart` 与 `vd=vs2` 重叠覆盖；比较结果写回已增加 Zvkt 专用掩码选择和全 SEW/支持形式测试。仍需继续检查逐指令生成代码和时延证据。Zvbc 是 RVA23U64 可选扩展，当前未实现；不宣称完整 Zvkt DIEL。
- [ ] **RVV memory/restart**：unit-stride、strided、indexed、segment、whole-register 已覆盖主要缺页、重启、跨页和 masked-lane 场景；已覆盖 `vlm/vsm` 超出打包长度及 fault-only-first 的 `vstart >= vl`。继续检查其他 `vstart` 边界和访存模式组合。
- [ ] **RVV overlap/EEW**：widening MAC 已覆盖目的组与双窄源合法高端重叠的快照结果，也覆盖 `vs1/vs2` 低端重叠非法与无向量写回。继续按指令族核对 widening/narrowing、融合运算、mixed-EEW、`v0` 和 agnostic 写回规则。
- [ ] **Profile acceptance**：继续核对 RVA23U64 状态、CSR、权限及扩展组合。已有 U-only、UXL、FS/VS 初始值及清零写入后的硬连读回、Supm tagged-load/MXR 和相关拒绝路径测试。

## 已完成范围

- Berkeley SoftFloat 已集成；标量 F/D 和向量浮点使用软件浮点位模式运算。
- RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现，并持续补充测试。
- `SFENCE.VMA` 在 U-only 配置不可用；U-mode 执行会触发非法指令陷阱。
- 整数-only Release 构建抽查未包含 SoftFloat 浮点运算符号；结论限于已审查构建。

## 最近验证

- 2026-12-20，G++ 14.2 Windows x86-64 Release 全目标构建成功，`ctest -L unit`：45/45 通过。覆盖 Zvkt 比较与 vclz 的 mask/vstart/重叠、fault-only-first 空区间、widening MAC 重叠及 FS/VS/SD 写后读回；功能测试不构成 DIEL 或跨宿主恒定时延证明。
- 功能测试不构成 Zvkt DIEL 或跨宿主恒定时延证明。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，时序审查见 [zkt-audit.md](zkt-audit.md) 和 [zvkt-audit.md](zvkt-audit.md)。
