# RVA23U64 实施任务

目标：按 RISC-V Profiles v1.0 补齐 `RVA23U64`，所有扩展保持静态门控；扩展关闭时不增加寄存器状态、分派表条目或执行期开销。每完成一块并通过对应测试，就从待办移除并更新本表。

基线范围：RVA23U64 的强制扩展；`Zifencei` 属额外支持，U profile 不要求 S-mode。Zihpm 已实现 legal minimum 行为。RVA23U64 的标签本身不作为实现完成证据。

## 待办

### 架构与平台

- [ ] **Zkt**：完成源码、编译器和宿主代码生成审查；明确可验证的平台 DIEL 承诺。现有 `zkt-audit.md` 仅是范围说明与 GCC x86-64 的机器码抽查，不构成恒时保证。

### RVV

- [ ] **访存验收**：覆盖所有访存形式的跨页访问、fault VA/`mtval`、masked lane 不访存及修复映射后的精确重启。2026-12-20 已新增 unit-stride 与 strided store 的 Sv39 非零 lane fault、`mtval`、已提交写保留、masked lane 与 restart 测试；其余访存形式仍需逐项验收。
- [ ] **EEW/重叠审计**：逐指令核对 masked `v0` 冲突、源/目的组重叠与 agnostic 规则；修正不符合规范的实现和用例。
- [ ] **浮点余项**：继续补齐 widening 运算、归约、浮点状态交互和访存异常语义；`vfwadd/vfwsub.vv/.vf/.wv/.wf`（SEW=32→64）已实现并通过 SoftFloat 舍入/flags、mask/vstart/tail/overlap 及 agnostic override 测试；`vmfeq/vmfne/vmflt/vmfle`、`vfmin/vfmax` 的 `.vv/.vf` 与六种单宽浮点/整数转换已实现。
- [ ] **Zvkt**：实现并验证向量数据无关延迟的平台承诺；当前只有标签，没有执行路径或宿主机器码证据。

### 最终验收

- [ ] **Profile 组合验收**：扩展 smoke test 当前覆盖完整 dispatch 组合、V 配置、MRET/U-mode、RV64I，以及 Supm 的 PMLEN=0/7 选择；它仍不是 profile 符合性证明。待功能补齐后逐标签核对指令、状态、ISA 声明、U-mode、浮点状态、端序和平台承诺。
- [ ] **扩展关闭零开销**：扩充 enabled/disabled 指令、CSR/状态、寄存器大小和分发表矩阵，并检查 Release 机器码中扩展专属运行时检测已静态消除。

## 已完成范围摘要

- **RVV 浮点 min/max**：实现 `vfmin/vfmax.vv/.vf`，SEW=32/64；SoftFloat 数值比较与 NaN 处理，sNaN 置 NV、双 NaN 返回 canonical NaN，min/max 正确选择 signed zero。测试覆盖 vv/vf、mask/vstart、非法编码/SEW 与 V/F 门控。MinGW G++：focused `vector_float` build/CTest（1/1 通过）；全量 build（104/104）和 unit CTest（41/41）通过，2026-12-19。
- **RVV 浮点比较**：实现 `vmfeq/vmfne/vmflt/vmfle.vv/.vf`，通过 SoftFloat 累积 NV；覆盖 qNaN/sNaN、signed zero、标量 NaN-boxing、mask/vstart/vma、v0 目的快照、tail-agnostic、非法重叠与 V/F 静态门控。MinGW G++：`cmake --build build-softfloat-cmake --target vector_float -j 8` 与 `ctest --test-dir build-softfloat-cmake -R "^vector_float$" --output-on-failure`（1/1 通过，2026-12-19）。

- **软件浮点与标量扩展**：Berkeley SoftFloat 3e 经 CMake 静态集成；F/D 算术使用位模式 API。已实现并测试 RVA23U64 所需的 Zba/Zbb/Zbs/Zicond/Zcb/Zcmop/Zimop/Zihintpause/Zihintntl/Zfa/Zfhmin/Zawrs/Zicbop/CMO 等当前登记功能，以及相关编译期静态门控。
- **平台与内存**：已覆盖 Ziccif、Ziccamoa、Ziccrse、Za64rs、Zicclsm 标量、Zicbom/Zicboz/Zic64b 当前功能、Supm 基础与多种标量/向量地址路径；Sv39 下 scalar、unit segment、indexed、indexed segment 及浮点位模式向量数据的 fault/restart 已覆盖；unit-stride 与 strided vector store 的非零 lane fault/`mtval`/masked lane/restart 已补测。
- **向量基础与整数**：已实现 V 状态/CSR、配置、基础算术、逻辑、比较、位操作、乘除、widening/narrowing、饱和算术、`vsmul.vv/.vx`（SEW=8/16/32/64，覆盖 vxrm、vxsat、mask、vstart、尾部策略和重叠）、`vssrl/vssra.vv/.vx/.vi`（覆盖 vxrm、位宽边界、mask/vstart，且不改 vxsat）、`vaaddu/vaadd/vasubu/vasub.vv/.vx`（SEW=8/16/32/64，四种 vxrm）、`vsaddu/vsadd/vssubu/vssub`（SEW=8/16/32/64）、reductions、mask 操作、`vmv.x.s`/`vmv.s.x` 与 merge、slides/gather/compress/`vrgatherei16.vv`、whole-register move、`vfslide1up/down.vf`、`vfmv.f.s`/`vfmv.s.f`，以及 unit/strided/segment 访存。Zvbb 已单独门控。整数定点及其他剩余范围见待办。
- **向量浮点**：完整向量浮点算术/数值转换指令表仅在 V+F+D 同时启用时静态加入；SoftFloat 支持 SEW=32/64 的 add/sub/reverse-subtract/multiply/divide/reverse-divide/sqrt、signed/unsigned float↔integer conversions 与 RTZ variants、融合乘加八运算 `vfmacc/vfnmacc/vfmsac/vfnmsac/vfmadd/vfnmadd/vfmsub/vfnmsub.vv/.vf`、`vmfeq/vmfne/vmflt/vmfle.vv/.vf`、`vfmin/vfmax.vv/.vf`，以及 Zvfhmin half↔single 转换；`vfwadd/vfwsub` 四种窄源/宽源形式已实现；其余 widening、归约、状态交互与异常语义等余项见待办。
- **最近回归基线（2026-12-20）**：此前 G++ 全量构建 104/104、unit CTest 41/41 通过；本轮 G++ `vector_integer`、`vector_float` 和 `vector_memory` focused build/CTest 通过；加入 whole-register move、unit-stride/strided store 与 widening 测试后，全量 unit CTest（41/41）通过。新增整数排列语义测试、`vrgatherei16.vv`、whole-register move、`vfslide1up/down.vf`、浮点 scalar move，`vfwadd/vfwsub.vv/.vf/.wv/.wf`，以及 unit-stride/strided store 的 Sv39 fault/restart。

详细平台审计见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)、[zkt-audit.md](zkt-audit.md)。
