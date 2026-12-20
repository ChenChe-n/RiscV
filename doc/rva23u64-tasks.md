# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选；S-mode 不在目标内；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单、全部数据操作数的 DIEL 审查，以及支持平台的逐 handler 生成码和时延证据。当前证据与限制见 [zvkt-audit.md](zvkt-audit.md)；功能测试和局部反汇编不构成完整证明。
- [ ] **RVV memory/restart**：继续核验分段访存及其他缺失组合的跨页 fault/restart、`vstart` 和部分写回行为。
- [ ] **RVV overlap/EEW**：继续核对 widening/narrowing、`v0` 与 agnostic 写回边界。widening MAC 累加器与窄乘数的 mixed-EEW 重叠已拒绝并覆盖测试。
- [ ] **Profile acceptance**：审查其余 mandatory 扩展、状态、CSR 和权限组合。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- 已有针对性覆盖 FOF/restart、分段访存、向量 overlap、Zvkt 运算与边界，以及 profile 扩展和 U-mode 权限；具体范围见 [zvkt-audit.md](zvkt-audit.md) 与 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- **2026-12-21**：G++ 14.2 Windows x86-64 全量 unit 46/46 通过。覆盖新增的 CBO 权限边界、分段 fault/restart、U-mode CSR 与 profile 指令路径。`vwmaccsu.vv` Zvkt 生成码抽查已记录，`vector_mac` 定向测试通过 1/1；新增 segment FOF 中 mask 后首个活动元素 fault，以及 e16 字段跨 Sv39 页边界的用例；`vector_memory` 1/1、全量 unit 46/46 通过。该抽查不代表完整 Zvkt DIEL 结论。
- **2026-12-21**：Clang 19.1.1 Windows x86-64 Release 使用 `-fbracket-depth=512` 构建 `vector_float`；`software_float` 与 `vector_float` 通过（2/2）。该参数解决测试 dispatch 表的编译器表达式深度限制。
