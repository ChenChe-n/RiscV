# RVA23U64 progress

目标：逐步补齐 `RVA23U64`。可选扩展保持静态门控；未启用时不增加状态或分派项，也不增加原有指令路径的运行时检查。`Zifencei` 可选，S-mode 不作为目标要求，Zihpm 实现其规范最低要求。

## 待完成

- [ ] **Zkt**：扩展标量常数时间源码和生成码审查；不宣称跨主机恒定时间。
- [ ] **Zvkt**：逐项核对规范指令范围和生成码数据相关路径；`vsra` 符号填充及 `vmulh/vmulhsu` 符号修正已改为掩码算术并通过边界测试，目标代码审查仍开放；目前不提供通用时序保证。

- [ ] **RVV memory/restart**：补齐 mask、fault、`vstart`、segment 与跨页交互矩阵。
- [ ] **RVV overlap/EEW**：完成各指令族的寄存器组重叠、EEW、`v0` 和 agnostic 行为审查。
- [ ] **Profile acceptance**：完成指令、状态和 CSR 行为矩阵；现有集成测试仍是部分验收证据。

## 已完成

- 集成 Berkeley SoftFloat；标量 F/D 与向量浮点运算通过软件浮点位模式接口执行。
- 实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令。测试覆盖 whole-register、slide/move、`vrgatherei16`、整数扩展、carry/borrow、整数 MAC、浮点宽度转换与融合操作等。当前未建模完整 `Zvfh`，FP16 整数转换保持非法。
- 补齐并测试有序索引和 segment 内存操作、whole-register 内存操作，以及代表性的 fault/restart、`vstart`、fractional-EMUL tail 和跨页场景；strided/indexed segment store 也覆盖 `vstart == vl` 时不访存并正常退休。
- 对 widening/narrowing、masked `v0` 和部分 mixed-EEW 重叠规则增加实现与测试；剩余指令族审查仍开放。
- `vmerge` 按 v0 selector 位通过算术掩码选择源值，避免由 selector 数据控制的条件选择；语义回归覆盖在 `vector_integer`。
- U-only 配置不注册 `SFENCE.VMA`；U-mode 执行时陷入非法指令，并有配置和权限测试。
- 已审查普通 RV64I 分派路径的静态门控生成码：MinGW GCC 14.2 x86-64 `-O3 -DNDEBUG` 的代表性比较未发现 V 特定运行时检查。此结论仅适用于所审查的路径和构建。

## 验证记录

- 2026-12-20，G++ Release 全目标构建成功；本批 `vector_float` 目标重新构建成功。
- `ctest -L unit`：2026-12-20 最近一次运行 43/43 通过；本批 Zvkt 数据相关修正也包含在该结果中。`vector_float` 定向测试通过。新增转换测试覆盖 12 个 selector、round-to-odd、数值与异常标志、越界累计、合法 widening overlap、mask、`vstart`、tail、`frm` 和扩展门控；segment 空循环边界测试也通过。
- 完整 CTest 中的耗时 benchmark 未完成，不作为性能验证结果。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，时序审查记录见 [zkt-audit.md](zkt-audit.md)。
