# RVA23U64 进度

目标：逐步补齐 `RVA23U64`；关闭扩展开关时保持编译期零运行时开销。`Zifencei` 可选，S-mode 不在目标内，Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt DIEL**：补齐规范数据操作数（含 inactive lanes）审计、支持编译器的 handler 生成码检查和目标平台时延证据。新增 Clang `vmsbc.vv` 与 GCC/Clang Zvbb reverse handler spot check；完整指令/编译器覆盖与时延证据仍待补。范围与限制见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV overlap/EEW**：继续审查 widening、mask overlap、非法 EEW/EMUL 与 agnostic 写回。整数与浮点 narrowing 已覆盖超限 EMUL、EMUL=8 对齐及合法边界；整数 narrowing shift 新增 e8,mf2 下 vd/vs2 同基址合法重叠覆盖；整数 widening add/sub 新增 e8,mf2 同基址 overlap 拒绝覆盖；carry mask 结果已覆盖多寄存器源组低端允许、中间寄存器拒绝；`vcompress.vm` 已覆盖 LMUL=m2 合法对齐、与目的组高位及数据组重叠、目的组越界，以及 `vs2`/selector 源别名。其他 widening、mask overlap 和 agnostic 写回组合仍待审查。
- [ ] **Profile acceptance**：继续验证 mandatory 扩展的指令、CSR 和特权组合。tag 集合已有编译期断言；现有权限、FS/VS、计数器及时序覆盖仍不构成完整 profile 验收；CBO.INVAL 的 CBIE=01 与保留 CBIE=10 WARL 组合、以及 U-mode `C.MOP.N` 执行已加入覆盖。

## 已实现与验证

- Berkeley SoftFloat 已通过 CMake 接入；标量及向量 F/D 使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 支持 e64 `vclmul` 家族。
- RVV memory/restart 审查已完成，覆盖 unit-stride、strided、indexed ordered/unordered、segment、FOF、mask 和 whole-register 路径，包括跨页与非零 `vstart`。segment 字段部分写回顺序只作为 CVM 当前行为记录。
- 最近已完成计数器 CSR 与 `mcountinhibit` 退休时序修正、U-mode 权限及 FS/VS-Off 覆盖；详见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- 验证记录：最近 G++ 全量 unit 46/46 通过（含 vcompress overlap、fractional-LMUL widening overlap 与 profile 用例）；Clang 的 `vector_integer`、`rva23_profile` 定向测试通过（2/2），GCC/Clang `zvbb` 均通过（各 1/1）。Clang 19.1.1 的 `vector_integer`、`vector_float`、`vector_carry`、`rva23_profile` 定向测试 4/4 通过。narrowing EMUL 与 carry mask overlap 边界均通过两编译器测试。Clang `vmsbc.vv` 生成码 spot check 已记录；Zvkt 功能通过和单 handler 检查均不构成完整 DIEL 证明。
