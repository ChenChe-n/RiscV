# RVA23U64 进度

目标：逐步补齐 `RVA23U64`。扩展关闭时由编译期门控裁切，不增加运行时检查或状态。`Zifencei` 可选；S-mode 不属于目标；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：已对 count、rotate、RVV shift、比较、carry/borrow 和部分乘法路径做定点代码审查与功能测试。继续覆盖规范要求的全部指令和数据操作数；补齐逐 handler 代码生成与时延证据。当前不宣称完整 Zvkt DIEL。Zvbc 为 RVA23U64 可选扩展，尚未实现。
- [ ] **RVV memory/restart**：继续覆盖缺页重启、跨页和不同访存模式的边界组合。
- [ ] **RVV overlap/EEW**：按指令族核对 widening/narrowing、融合运算、mixed-EEW、`v0` 和 agnostic 写回规则；已有 widening MAC 合法高端重叠及非法低端重叠测试。
- [ ] **Profile acceptance**：继续核对 RVA23U64 状态、CSR、权限和扩展组合；已有 U-only、UXL、FS/VS 初始值与清零写入、Supm tagged-load/MXR 及拒绝路径测试。

## 已完成范围

Berkeley SoftFloat 已集成；标量 F/D 和向量浮点使用软件浮点位模式运算。RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现并持续补测。U-only 配置拒绝 `SFENCE.VMA`。整数-only Release 构建抽查未包含 SoftFloat 浮点运算符号，结论限于已审查构建。

## 最近验证

- 2026-12-20：G++ 14.2 Windows x86-64 Release 全目标构建成功，`ctest -L unit` 45/45 通过。
- 同日审查 `vector_integer.exe` 中 Zvkt `vsll.vv` 的 e64 固定移位 helper：阶段为立即数移位、amount-bit 选择和无条件阶段跳转；只代表该 GCC/宿主的局部代码观察，不构成通用 DIEL 或恒定时延证明。
- 同日新增 RVV 常规 unit-stride 与 indexed segment load/store 的 `vstart > vl` 测试：确认跳过访存、保持全部目的字段（含 tail）或内存哨兵、清零 `vstart` 并退休；`vector_memory` 1/1 通过。
- 同日新增 widening add/sub 的最大 EMUL=8 合法高半部 overlap 测试，验证全部 16 个 e64 lane 均读取原始窄源；`vector_integer` 1/1、全量 unit 45/45 通过。
- 同日修复 U-only 的用户计数器 CSR 可见性：`mcounteren` 清零时非法指令陷阱，置位后 `cycle/time/instret` 在 U-mode 可读；profile 单项与全量 unit 45/45 通过。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，时序审查见 [zkt-audit.md](zkt-audit.md) 和 [zvkt-audit.md](zvkt-audit.md)。
