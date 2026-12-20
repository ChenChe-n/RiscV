# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选；S-mode 不在目标内；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单、全部数据操作数的 DIEL 审查，以及支持平台的逐 handler 生成码和时延证据。当前证据与限制见 [zvkt-audit.md](zvkt-audit.md)；功能测试和局部反汇编不构成完整证明。
- [ ] **RVV memory/restart**：继续核验跨页 fault/restart、`vstart` 和部分写回；segment FOF 已覆盖非零 `vstart` 的首个活动 lane fault suppression、masked lane、跨页字段 fault 与 restart。
- [ ] **RVV overlap/EEW**：继续核对 widening/narrowing、`v0` 与 agnostic 写回边界；已覆盖 `vnsrl.wv` 合法低端重叠、mixed-EEW 非法 overlap，以及 Zvkt `vmsbf.m` 的 `vd=vs2=v0`、非零 `vstart` 和 tail 写回。
- [ ] **Profile acceptance**：审查其余 mandatory 扩展、状态、CSR 和权限组合；已有 U-mode `ECALL`、Zicbop、Zawrs reservation 保留，以及 Zfhmin 动态舍入和 `fcsr` 访问用例，覆盖仍不完整。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- 已有针对性覆盖 FOF/restart、分段访存、向量 overlap、Zvkt 运算与边界，以及 profile 扩展和 U-mode 权限；具体范围见 [zvkt-audit.md](zvkt-audit.md) 与 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- **2026-12-21**：G++ 14.2 Windows x86-64 全量 unit 46/46 通过；新增 segment FOF 非零-`vstart` fault、Zvkt `vmsbf.m` 原位重叠，以及 U-mode Zfhmin `frm=RDN`/`fflags.NX` 用例均通过。profile 还覆盖 U-mode `ECALL`、Zicbop 与 Zawrs reservation 保留。Clang 19.1.1 带 `-fbracket-depth=512` 的 profile 定向测试通过。功能测试不构成完整 Zvkt DIEL 结论。
- **2026-12-21**：Clang 19.1.1 Windows x86-64 Release 的 `gating`、`software_float`、`vector_float`、`vector_integer`、`vector_memory`、`rva23_profile` 定向测试均通过；`-fbracket-depth=512` 与开放寻址 constexpr 重复键检查解决大 dispatch 表编译深度限制。全量 Clang 构建仍受该 MinGW 环境下 `mtime` 测试链接缺少 `nanosleep` 阻挡。
