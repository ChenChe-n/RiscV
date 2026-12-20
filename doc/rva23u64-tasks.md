# RVA23U64 进度

目标：逐步补齐 `RVA23U64`；关闭扩展开关时保持编译期零运行时开销。`Zifencei` 可选，S-mode 不在目标内，Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt DIEL**：补齐规范数据操作数（含 inactive lanes）审计、支持编译器的 handler 生成码检查和目标平台时延证据。范围与限制见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV overlap/EEW**：继续审查 widening、mask overlap、非法 EEW/EMUL 与 agnostic 写回。整数与浮点 narrowing 已覆盖超限 EMUL、EMUL=8 对齐及合法边界；carry mask 结果已覆盖多寄存器源组低端允许、中间寄存器拒绝。其他 widening、mask overlap 和 agnostic 写回组合仍待审查。
- [ ] **Profile acceptance**：继续验证 mandatory 扩展的指令、CSR 和特权组合。tag 集合已有编译期断言；现有权限、FS/VS、计数器及时序覆盖仍不构成完整 profile 验收。

## 已实现与验证

- Berkeley SoftFloat 已通过 CMake 接入；标量及向量 F/D 使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 支持 e64 `vclmul` 家族。
- RVV memory/restart 审查已完成，覆盖 unit-stride、strided、indexed ordered/unordered、segment、FOF、mask 和 whole-register 路径，包括跨页与非零 `vstart`。segment 字段部分写回顺序只作为 CVM 当前行为记录。
- 最近已完成计数器 CSR 与 `mcountinhibit` 退休时序修正、U-mode 权限及 FS/VS-Off 覆盖；详见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- 验证记录：G++ 14.2 Windows x86-64 全量 unit 46/46 通过；Clang 19.1.1 profile 与向量定向测试通过。G++ 全量 unit 46/46 已复测通过；`vector_integer`、`vector_float`、`vector_carry` 定向测试通过，覆盖本轮 narrowing EMUL 与 carry mask overlap 边界。Clang 全量构建仍受 MinGW `mtime` 测试链接缺少 `nanosleep` 阻挡。Zvkt 功能测试不等于 DIEL 证明。
