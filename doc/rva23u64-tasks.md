# RVA23U64 实施与验收任务

## 目标

逐步实现并验收 RVA23U64 强制扩展。扩展关闭时保持编译期零运行时开销；标量及向量 F/D 使用 Berkeley SoftFloat。U64 不要求 S-mode，H 不在目标内；Zifencei、Zvbc 是额外支持，不作为 profile 完成门槛。任务只有在实现和对应测试都通过后才从待办删除，历史由 Git 保留。

## 待办

- [ ] **RVV 整数**：按 V 1.0 清点算术、比较、carry/borrow、移位、扩展、乘法、MAC、reduction、编码和 gating。
- [ ] **RVV 浮点与 Zvfhmin**：核对 F/D、Zvfhmin 指令、舍入、flags、NaN boxing、SEW 和扩展依赖。
- [ ] **RVV 配置与写回**：覆盖 vtype/SEW/LMUL、vl=0、mask/tail agnostic、undisturbed 和 vstart 行为。
- [ ] **RVV EEW/EMUL 与 overlap**：完成 widening/narrowing、indexed/ordered-indexed、segment 和 mask overlap 的成对合法/非法测试。
- [ ] **RVV fault/restart**：清点各类 load/store 的跨页故障、部分提交、精确 vstart、mask 和重放行为。
- [ ] **CSR、counter、system 与 gating**：核对 mandatory CSR、计数器、陷阱/中断交付、系统指令和 U-mode 可见性。
- [ ] **RV64F/D 指令矩阵**：逐条覆盖标量算术、比较、转换、访存、舍入、flags、保留编码和扩展关闭行为。
- [ ] **浮点 profile 语义**：核对 F/D、Zfa、Zfhmin、RVV 的 SoftFloat 路径、NaN、边界值、状态使能与 dynamic frm。
- [ ] **RVA23U64 U-mode 集成**：以精确 mandatory VM 组合核对 ISA/DTB、CSR、异常、CBO 权限和跨扩展行为。
- [ ] **最终验收**：所有功能项及以下两项 DIEL 验收完成后，运行完整 profile 矩阵和 unit suite。

## DIEL 验收（最终完成门槛）

- [ ] **Zkt scalar DIEL**：按 [Zkt 审计](zkt-audit.md) 检查规范指令、受支持目标代码和适用平台时延证据。
- [ ] **Zvkt DIEL**：按 [Zvkt 审计](zvkt-audit.md) 检查完整指令/操作数列表（含 inactive lanes）、目标代码和适用平台时延证据。

## 已验证进展

- Berkeley SoftFloat 已由 CMake 集成到标量和向量 F/D；不启用浮点的配置不链接 SoftFloat 运行时代码。标量舍入模式 rm/frm=5、6 会精确陷入 illegal，不提交结果或 flags。
- 标量 `machine.step()` 覆盖 F/D 加减乘除、sqrt、四种 fused multiply-add、符号注入、min/max、比较、分类、W/WU/L/LU 转换边界及 FLW/FSW/FLD/FSD。修正 FCLASS.S 对非法 NaN-box 未 canonicalize 的问题；MinGW GCC `software_float` 11/11、`zfa` 6/6、`zfhmin` 3/3 通过。全指令矩阵仍待完成。
- RVV V 1.0 permutation/mask 清点完成并从待办移除：mask Boolean 全八种操作现在覆盖 `vd==vs1` 与 `vd==vs2`，prestart、tail 和 vstart 语义；既有 gather、slide、compress、merge、mask unary、whole-register 组覆盖已复核。`vector_integer` 62/62、`vector_compare` 4/4、`vector_carry` 8/8 通过。RVV ordered indexed load 覆盖 EI32,m4 overlap；indexed segment load 覆盖 disjoint EI16,m4 与非法 overlap 无副作用。四种浮点 sum reduction 在 `vl=0` 时也校验 reserved `frm=5/6`；`vector_float` 70/70、`vector_memory` 85/85 通过。EEW/EMUL 与 fault/restart 总清点仍待完成。
- 已验收的主要独立模块包括 RV64A/M/C、RV64I ALU/控制流/访存、Zba/Zbb/Zbs/Zicond、Zcb/Zimop/Zcmop、Zawrs、Zihintpause/Zihintntl、Zicbop、Zicbom/Zicboz/Zic64b、Zicclsm、Supm，以及 Zvbb 和向量 widening reductions。各模块测试和历史修复见 Git 提交。
- Zkt、Zvkt 功能测试已有覆盖，但 DIEL 证据尚未完成，因此不能宣称 RVA23U64 最终验收完成。Zkt 现有材料是源码审查及 MinGW GCC 14.2.0/x86-64 `-O3` 的有限 handler 反汇编抽查；未逐项审查完整指令清单，也没有宿主平台时延或恒定时延证明。
- 最近一批补充 RVV 配置、访存、标量/向量浮点测试：`vsetvli` AVL/VLMAX 与 SEW/LMUL 矩阵、饱和操作 overlap、ordered indexed segment store 重复地址顺序、F/D flags/NaN/RMM/gating，以及 Zvfhmin 多舍入模式及 sticky NX。完整 MinGW GCC 构建成功，排除四个 benchmark 后 CTest 54 项无失败（50 pass、4 skip）。Zvkt 审计确认已有材料是有限源码/反汇编抽查；操作形式逐项检查和平台时延证据仍缺。
- 本轮补充 RVV/profile 边界测试：V-only `vmul.vv/vx` 覆盖 e8/e16/e32/e64；widening MAC 覆盖混合 signedness、vstart/mask/tail、保留编码、SEW=64 与 V gating；RVA23U64 profile 下覆盖 U-mode 指令退休后 machine external interrupt 的精确交付状态。统一 MinGW GCC Release 构建成功，排除四个 benchmark 后 CTest 54 项无失败（50 pass、4 skip）。这些补测未完成对应全矩阵清点，相关待办继续保留。最近一批增加 vtype SEW/LMUL、ordered indexed segment store 重复地址顺序和 F/D flags/NaN/RMM/gating 用例；新增 `software_float`、`vector_config`、`vector_memory` 定向测试均通过。
- 最近一次整体验证：MinGW GCC Release 全构建成功；排除四个 benchmark 后 CTest 54 项无失败（50 pass、4 项因外部环境/配置跳过），`difftest` 与 `fptest` 均通过。I-only 差分参考使用不含 C 的 assembler march，与被测 ISA 对齐。
