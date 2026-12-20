# RVA23U64 progress

目标：逐步补齐 `RVA23U64`。可选扩展保持静态门控；未启用时不增加状态或分派项，也不增加原有指令路径的运行时检查。`Zifencei` 可选，S-mode 不作为目标要求，Zihpm 实现其规范最低要求。

## 待完成

- [ ] **Zvkt**：验收范围依官方 [Vector Crypto §32.1.2.15](https://docs.riscv.org/reference/isa/v20260120/unpriv/vector-crypto.html)：所有已实现 Zvbb/Zvbc 指令，以及列明的 RVV add/sub、carry、compare、copy、extend、logical、multiply、MAC、merge、permute、shift、slide。DIEL 覆盖数据操作数（包括 inactive lane）；`vl`、`vtype` 和用于控制屏蔽的 mask 除外，`vrgather` 索引及 `vslide*.vx` 移位量也有明确豁免。公共 RVV 标量符号扩展已统一为掩码算术；Zvbb `clz/ctz/popcount` 已改用固定 SWAR 算术，G++ Release RV64 unary handler 抽查未见 `BSR/TZCNT/LZCNT/POPCNT`。单宽 `vsll/vsrl/vsra` 的 `.vv/.vx/.vi` 在静态启用 `isa::zvkt` 时使用按 SEW 展开的固定轮数常量移位阶段，未启用时保留原单次移位路径且无运行时标签检查；G++ 14.2 Release 抽查到固定移位与条件移动，但跨宿主机延迟属性仍未证明。Zvbb rotate 与 widening shift 也已在静态启用 Zvkt 时改为固定轮数阶段；`vnsrl/vnsra` narrowing shift 也已静态门控为固定阶段；乘法目标码及其余列明操作仍需逐族审查；当前不宣称 Zvkt DIEL 符合。

- [ ] **RVV memory/restart**：`vstart == vl` 的 unit-stride、strided、indexed load/store 及各类 segment load 空迭代测试已覆盖；indexed segment load/store 另覆盖后续 lane 的 field 跨页 fault、部分字段提交、修复页表后 restart 和 masked lane 不访问未映射页。segment FOF 另覆盖 `vstart=1`、masked lane、后续 active fault、`vma` 与 `vta=0` 交互；继续审查剩余 mask、fault、restart 与跨页矩阵。
- [ ] **RVV overlap/EEW**：整数 narrowing overlap 另覆盖 `vd=vs2=v0` 在 `vm=1` 合法、`vm=0` 非法；整数 widening MAC 的 `vs2` 高半合法/低半非法重叠及 masked `v0` 源冲突、浮点 widening fused MAC 的 `vs1` 高半合法/低半非法重叠均已有回归测试；整数 narrowing same-base overlap 另覆盖 `vd=vs2=v0` 在 `vm=1` 合法、`vm=0` 非法；浮点↔浮点及整数↔浮点 narrowing same-base overlap 均覆盖 masked/tail agnostic 写回；继续逐族审查剩余重叠、EEW、`v0` 和 agnostic 规则。
- [ ] **Profile acceptance**：完整 profile 测试已通过真实 CSR 指令验证 `misa` 的 RV64 与 A/B/C/D/F/I/M/U/V 位、S 位关闭；U 态访问 M-mode CSR 与缺失的 `SFENCE.VMA` 均验证非法指令陷阱和 `mtval`；完整 profile 的实指令 `mstatus` 读取验证 UXL、FS、VS；Supm 的 MPRV/MXR tagged-load 指令路径也有对照与异常地址测试。其余指令、状态和 CSR 组合矩阵仍开放。

## 已完成

- 集成 Berkeley SoftFloat；标量 F/D 与向量浮点运算通过软件浮点位模式接口执行。
- 实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令。测试覆盖 whole-register、slide/move、`vrgatherei16`、整数扩展、carry/borrow、整数 MAC、浮点宽度转换与融合操作等。当前未建模完整 `Zvfh`，FP16 整数转换保持非法。
- 补齐并测试有序索引和 segment 内存操作、whole-register 内存操作，以及代表性的 fault/restart、`vstart`、fractional-EMUL tail 和跨页场景；strided/indexed segment store 也覆盖 `vstart == vl` 时不访存并正常退休。
- 对 widening/narrowing、masked `v0` 和部分 mixed-EEW 重叠规则增加实现与测试；剩余指令族审查仍开放。
- `vmerge` 按 v0 selector 位通过算术掩码选择源值，避免由 selector 数据控制的条件选择；语义回归覆盖在 `vector_integer`。
- U-only 配置不注册 `SFENCE.VMA`；U-mode 执行时陷入非法指令，并有配置和权限测试。
- 审查已实现的 Zkt 标量指令清单、源码数据相关路径及 G++ 14.2 x86-64 `-O3` 代表性 handler 生成码；不作跨编译器或恒定时延承诺。
- 已审查普通 RV64I 分派路径的静态门控生成码：MinGW GCC 14.2 x86-64 `-O3 -DNDEBUG` 的代表性比较未发现 V 特定运行时检查。此结论仅适用于所审查的路径和构建。

## 验证记录

- 2026-12-20，G++ Release 全目标构建成功；本批 `vector_float` 目标重新构建成功。
- 2026-12-20，G++ Release 全目标及 vector integer/float/memory 目标构建成功；`ctest -L unit`：43/43 通过，包含新增 overlap、masked `v0`、segment no-access 和 Supm MXR 指令路径测试。
- 2026-12-20，G++ Release `vector_mac` 目标构建成功；`ctest -R ^vector_mac$`：1/1 通过。MinGW GCC 14.2 `-O3 -DNDEBUG` 的 RV32 `vmadd.vx` 生成码使用移位、取反和掩码扩展，未见由标量符号位控制的跳转。
- 2026-12-20，G++ Release `vector_memory` 目标构建成功；`ctest -R ^vector_memory$`：1/1 通过，含新增 unit-stride segment store 在 `vstart == vl` 时不访存并退休的测试。
- 2026-12-20，G++ Release `vector_integer` 目标构建成功；`ctest -R ^vector_integer$`：1/1 通过。MinGW GCC 14.2 `-O3 -DNDEBUG` 的 RV32 `vmulh.vx` 与 `vmadd.vx` 标量符号扩展片段均使用移位/取反/掩码运算，未见符号位条件跳转。
- 2026-12-20，公共标量扩展辅助函数改为掩码算术后，G++ Release `vector_integer`、`vector_mac` 均构建成功；对应 `ctest`：2/2 通过。
- 2026-12-20，`vslide1up.vx` 复用公共掩码符号扩展；G++ Release `vector_integer` 构建成功，`ctest -R ^vector_integer$`：1/1 通过，含 RV32→e64 正负标量边界。
- 2026-12-20，G++ Release 全目标重建成功；`ctest -L unit`：43/43 通过，覆盖当前 profile、Zvbb、Supm 与向量单元目标。
- 2026-12-20，G++ Release `rva23_profile` 构建成功；`ctest -R ^rva23_profile$`：1/1 通过，新增完整 profile 下的 `misa` CSR 位图断言。
- G++ Release 静态链接抽查：整数-only `m.exe` 未包含 `f32_*` SoftFloat 符号；启用软件浮点的 `software_float.exe` 包含 `f32_add`、`f32_mul` 等实现符号。此证据支持关闭 F/D 时 SoftFloat 运算代码未进入该二进制，不覆盖所有链接器与工具链。
- 2026-12-20，G++ Release `vector_float` 与 `rva23_profile` 重建成功；对应 `ctest`：2/2 通过，覆盖浮点 narrowing overlap 的 masked/tail agnostic 写回，以及完整 profile 的 U 态 CSR/SFENCE.VMA 拒绝陷阱。
- 2026-12-20，G++ Release `vector_memory` 重建成功；`ctest -R ^vector_memory$`：1/1 通过，覆盖 indexed segment load 跨页 field fault、部分提交与 restart。
- 2026-12-20，G++ Release `zvbb` 重建成功；`ctest -R ^zvbb$`：1/1 通过。RV64 unary handler 对象反汇编中未见 `BSR/TZCNT/LZCNT/POPCNT`；此结果仅覆盖该 GCC 14.2 x86-64 Release 目标函数范围。
- 2026-12-20，以上 profile、浮点 overlap、Zvbb SWAR count、`v0` overlap 与 segment FOF interaction 用例全部加入后，最终 G++ Release `ctest -L unit`：43/43 通过。
- 2026-12-20，G++ Release `rva23_profile` 重建成功；`ctest -R ^rva23_profile$`：1/1 通过，新增通过实 CSR 指令读取完整 profile 的 UXL、FS、VS 状态。
- 2026-12-20，G++ Release `vector_float` 重建成功；`ctest -R ^vector_float$`：1/1 通过，新增整数↔浮点窄化 same-base overlap 的 mask/tail agnostic 检查。
- 2026-12-20，G++ Release `vector_memory` 重建成功；`ctest -R ^vector_memory$`：1/1 通过，新增 ordered indexed segment store 后续 lane field fault、部分提交和 restart。
- 2026-12-20，G++ Release `vector_integer` 重建成功；`ctest -R ^vector_integer$`：1/1 通过，验证 narrowing overlap at `v0` 的 `vm=1` 合法、`vm=0` 拒绝。
- 2026-12-20，G++ Release `vector_memory` 重建成功；`ctest -R ^vector_memory$`：1/1 通过，新增 segment FOF 的 `vstart`、mask、后续 fault 和 agnostic policy 交互测试。
- 2026-12-20，G++ Release `vector_integer` 构建成功；`ctest -R ^vector_integer$`：1/1 通过，新增单宽移位 SEW 8/16/32/64、vv/vx/vi 移位量截断与零/最大移位量、算术右移正负边界覆盖。MinGW GCC 14.2 x86-64 `-O3 -DNDEBUG` 的 RV64 `vsll.vv` 阶段抽查使用立即数移位与 `cmov`，未见阶段内可变移位；不构成跨宿主机 DIEL 时延证明。
- 2026-12-20，G++ 14.2 Windows x86-64 Release 全目标构建成功；`ctest -L unit`：43/43 通过。
- 2026-12-20，静态 Zvkt 门控调整后 G++ 14.2 Windows x86-64 Release 全目标构建成功；`ctest -L unit`：43/43 通过，覆盖 Zvkt 启用和未启用两条单宽移位路径。
- 2026-12-20，加入 Zvkt-enabled Zvbb rotate/widening-shift 边界矩阵后，G++ 14.2 Windows x86-64 Release 全目标构建成功；`ctest -L unit`：43/43 通过。Zvbb RV64 rotate 与 widening fixed-stage 函数抽查到立即数移位和条件移动，未见阶段内变量计数移位；不构成跨宿主机延迟证明。
- 2026-12-20，Zvkt narrowing shift 路径及边界矩阵完成后，G++ 14.2 Windows x86-64 Release 全目标构建成功；`ctest -L unit`：43/43 通过。RV64 `vnsra.wv` SEW=32 fixed-stage 反汇编抽查使用固定计数移位和条件移动，未见阶段内变量计数移位；不构成跨宿主机延迟证明。
- 完整 CTest 中的耗时 benchmark 未完成，不作为性能验证结果。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，标量时序审查见 [zkt-audit.md](zkt-audit.md)，向量 DIEL 审查见 [zvkt-audit.md](zvkt-audit.md)。
