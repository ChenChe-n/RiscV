# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选，S-mode 不在目标内，Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单、全部数据操作数的 DIEL 审查，以及支持平台的逐 handler 生成码和时延证据。现有测试与抽查范围见 [zvkt-audit.md](zvkt-audit.md)，不构成通用证明。
- [ ] **RVV memory/restart**：继续核验分段访存与其他未覆盖组合的跨页 fault/restart、`vstart` 和部分写回行为。
- [ ] **RVV overlap/EEW**：继续核对其余 widening/narrowing、`v0` 与 agnostic 写回边界；widening MAC 的累加器/窄乘数 mixed-EEW 重叠现已拒绝。
- [ ] **Profile acceptance**：继续审查其余 mandatory 扩展、状态、CSR 与权限组合；全 profile 的 Zvfhmin SEW=16 转换和 CBO.ZERO 权限路径现已集成验证。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- FOF 跨页、Zvkt 运算与边界、向量多寄存器 overlap 等已有针对性测试；widening MAC mixed-EEW overlap 现在统一拒绝，整数/浮点覆盖均通过；详见 [zvkt-audit.md](zvkt-audit.md) 和 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- 2026-12-20：新增 `zicclsm_sv39_indexed_access_cross_page_fault_and_restart`，覆盖 indexed load/store 跨 Sv39 页边界；新增 `zicclsm_sv39_unit_segment_field_cross_page_fault_and_restart`，覆盖分段字段跨页 fault、部分写回与重启。G++ 14.2 Windows x86-64 全量 unit **46/46 通过**。同日新增全 profile 的 Zvfhmin SEW=16 widening/narrowing 与 CBO.ZERO M/U 权限集成检查；G++ 14.2 Windows x86-64 全量 unit **46/46 通过**。此前 G++ 14.2 Linux x86-64 `vector_memory` 有 **69 个内部用例通过**，全量 unit **46/46 通过**。
