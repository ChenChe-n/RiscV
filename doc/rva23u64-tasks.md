# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展关闭时保持编译期零运行时开销。`Zifencei` 可选；不实现 H/S-mode；Zihpm 满足规范最低要求。

## 待办

- [ ] **Zvkt DIEL**：逐项审查规范列出的操作数（含 inactive lanes）和支持编译器生成码，并补目标平台时延证据。代码形态 spot check 与功能测试都不能单独证明 DIEL；范围和已有证据见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV overlap/EEW**：完成 widening、mask overlap、非法 EEW/EMUL、agnostic 写回的剩余组合审查。现有测试覆盖多类整数/浮点 widening 与 narrowing、比较写回 v0、carry、gather 和 segment overlap。
- [ ] **Profile acceptance**：逐项核对 mandatory 扩展的指令、CSR、特权和边界语义；当前 profile 集成测试不是完整验收矩阵。

## 已完成

- Berkeley SoftFloat 通过 CMake 提供标量和向量 F/D 软件浮点；`rv64i` 无浮点配置的构建不链接 SoftFloat 运行时代码。
- 本轮 `CSRRW[I] rd=x0` 跳过旧 CSR 读取但保留写入；新增 CSR 读写计数测试。CSRRSI/CSRRCI 零立即数仍读 CSR 且不写。
- 新增 Zvkt gather 多数据模式、`.vv/.vx/.vi/ei16`、mask、`vstart` 与 tail 功能覆盖，以及 widening 浮点转换 fractional-EMUL 非法 overlap 覆盖。这些不构成 DIEL 时延证据。
- 验证：GCC 全量 unit 46/46；Clang 定向 `vector_integer`、`vector_float`、`priv` 3/3。最近分批提交：`afce115`、`176e07c`。

平台约束见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
