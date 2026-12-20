# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选；S-mode 不在目标内；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt DIEL**：逐条核验规范数据操作数（包括 inactive lanes）、各支持编译器的 handler 生成码及目标平台时延。现有 spot check 不是完整证明；范围与限制见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV overlap/EEW**：继续核验各 widening/narrowing、mask overlap、非法 EEW/EMUL 和 agnostic 写回组合；新增 masked `vfwadd.wv` 的 `vs2=v0` 非法 overlap 用例，其他指令家族和组边界仍需审查。
- [ ] **Profile acceptance**：继续验证 mandatory 扩展的指令/CSR 行为与特权组合；profile 的 mandatory tag 集合已有编译期断言。FS/VS Off、U-mode WFI/TW、用户计数器许可、机器级计数 CSR 与 `mcountinhibit` 读写权限，以及 inhibit 写入的指令退休时序已有覆盖；其余行为和权限组合仍待验收，Zkt/Zvkt 的 DIEL 证据未完成。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- **RVV memory/restart 审查完成**：unit-stride、strided、indexed ordered/unordered、各类 segment、FOF、mask 与 whole-register 访存均有编码/宽度、mask、`vstart`、fault 和 restart 覆盖；包括跨页和非零 `vstart`。unit-segment 成功路径遍历 EEW 8/16/32/64、NF=2…8。segment 内字段部分写回顺序只记录 CVM 当前行为，不作为规范保证。
- 已有针对性覆盖向量 overlap、Zvkt 运算与边界，以及 profile 扩展和 U-mode 权限；具体范围见 [zvkt-audit.md](zvkt-audit.md) 与 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- **2026-12-21**：G++ 14.2 Windows x86-64 全量 unit 46/46 通过；新增 segment FOF 越界及 e16 跨页 `vstart` fault、Zvkt `vmsbf.m` 原位重叠、U-mode Zfhmin 动态舍入/`fflags` 与非法 `MRET` 用例均通过。Clang 19.1.1 带 `-fbracket-depth=512` 的 profile 定向测试通过。功能测试不构成完整 Zvkt DIEL 结论。
- **2026-12-21**：Clang 19.1.1 Windows x86-64 Release 的 `gating`、`software_float`、`vector_float`、`vector_integer`、`vector_memory`、`rva23_profile` 定向测试均通过；`-fbracket-depth=512` 与开放寻址 constexpr 重复键检查解决大 dispatch 表编译深度限制。全量 Clang 构建仍受该 MinGW 环境下 `mtime` 测试链接缺少 `nanosleep` 阻挡。
- **2026-12-21**：修正 `mcountinhibit` 写入时序：当前 CSR 指令仍按旧 inhibit 状态计数，新状态在退休记账后生效；设置/清除 CY 与 IR 均有精确计数断言。gating 编译期断言确认关闭 Zicntr 时计数器寄存器组不存在。G++ 14.2 Windows x86-64 全量 unit 46/46 通过。
- **2026-12-21**：补齐 Zicntr 的 `mcycle/minstret` 机器级可写视图及 RV32 高半部读写；只读 `cycle/instret` 与机器级计数共享状态，并按指令退休时序处理 `minstret` 写入。profile 定向覆盖 RV64、RV32 与 IR inhibit；未启用 Zicntr 时机器计数 CSR 读写陷阱也有覆盖。G++ 14.2 Windows x86-64 全量 unit 46/46 通过；新增 mandatory-tag 编译期断言、U-mode 机器计数与 `mcountinhibit` CSR 陷阱及 profile 定向测试通过，整体验收仍在进行。
- **2026-12-21**：profile 用例新增 FS-Off 下 FCSR 写入的精确 illegal-instruction 验收；G++ 14.2 Windows x86-64 全量 unit 46/46 通过。
- **2026-12-21**：新增 NF=3 unit-segment load/store 第三字段跨页 fault 与 restart 测试，以及 masked `vfwadd.wv` 的 `v0` wide-source overlap 拒绝测试；G++ 14.2 Windows x86-64 全量 unit 46/46 通过。
- **2026-12-21**：FS/VS 可由 `mstatus` / `sstatus` 置 Off，CSR 单测验证 FS/VS 与 SD 的读回和同步变化；标量 FP、FCSR、V/Zvbb/Zvbc、向量 FP 和 vector CSR 在对应状态 Off 时触发精确 illegal-instruction。无状态接口的 handler 通过 `if constexpr` 消除守卫。无 S-mode 配置保留 `mstatus.TW` 写入；U-mode WFI 在 TW=0 时可等待/唤醒，TW=1 时精确陷阱。G++ 14.2 Windows x86-64 全量 unit 46/46 通过，包括 profile、vector memory、SUPM 和浮点测试。
