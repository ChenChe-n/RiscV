# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选；S-mode 不在目标内；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单、全部数据操作数的 DIEL 审查，以及支持平台的逐 handler 生成码和时延证据。当前证据与限制见 [zvkt-audit.md](zvkt-audit.md)；功能测试和局部反汇编不构成完整证明。
- [ ] **RVV memory/restart**：继续核验分段访存及其他缺失组合的跨页 fault/restart、`vstart` 和部分写回行为；已覆盖 unit-stride segment 非零 `vstart`、跨页字段 fault、masked lane 与 restart。
- [ ] **RVV overlap/EEW**：继续核对 widening/narrowing、`v0` 与 agnostic 写回边界；已覆盖 `vnsrl.wv` 合法低端重叠与 mask、非零 `vstart`、agnostic 写回组合。widening MAC 累加器与窄乘数的 mixed-EEW 重叠已拒绝并覆盖测试。
- [ ] **Profile acceptance**：审查其余 mandatory 扩展、状态、CSR 和权限组合；完整 profile 已有 U-mode `ECALL` 与 Zicbop 不可访问地址用例。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- 已有针对性覆盖 FOF/restart、分段访存、向量 overlap、Zvkt 运算与边界，以及 profile 扩展和 U-mode 权限；具体范围见 [zvkt-audit.md](zvkt-audit.md) 与 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- **2026-12-21**：G++ 14.2 Windows x86-64 全量 unit 46/46 通过。覆盖 CBO 权限、segment fault/restart（含非零 `vstart`、跨 Sv39 页及 mask）、narrowing overlap、Zvkt slide、profile U-mode `ECALL` 和 Zicbop 不可访问地址行为。功能测试不构成完整 Zvkt DIEL 结论。
- **2026-12-21**：Clang 19.1.1 Windows x86-64 Release 的 `gating`、`software_float`、`vector_float`、`vector_integer`、`vector_memory`、`rva23_profile` 定向测试均通过；`-fbracket-depth=512` 与开放寻址 constexpr 重复键检查解决大 dispatch 表编译深度限制。全量 Clang 构建仍受该 MinGW 环境下 `mtime` 测试链接缺少 `nanosleep` 阻挡。
