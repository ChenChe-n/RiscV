# RVA23U64 进度

目标：逐步补齐 `RVA23U64`。可选扩展静态门控；未启用时不增加状态或原指令路径的运行时检查。`Zifencei` 可选，S-mode 非目标，Zihpm 达到规范最低要求。

## 待完成

- [ ] **Zvkt**：按官方 Vector Crypto §32.1.2.15 审核列明的 Zvbb/Zvbc 与 RVV 操作。标量扩展、Zvbb count、单宽/宽化/窄化移位、rotate，以及 RVV 普通/高半/宽化乘法与 MAC 已有 Zvkt 固定轮数路径和边界测试；各宿主目标码与时延审查仍未完成。当前不宣称完整 DIEL 符合，也不作跨宿主机恒定时延保证。
- [ ] **RVV memory/restart**：已有 unit-stride、strided、indexed、segment、whole-register 的 fault/restart 与跨页覆盖；本轮补齐 whole-register load/store 的 Sv39 缺页及重启，并测试 `vstart == vl` 与 segment FOF 交互。继续补齐 mask、fault、restart、跨页组合矩阵。whole-register 测试覆盖 `vstart=EVL-1` 最后元素边界；`vstart >= EVL` 属于保留状态，现有 no-op 仅记录当前实现行为，不作规范保证。
- [ ] **RVV overlap/EEW**：narrowing、widening MAC、浮点融合及 mixed-EEW 已覆盖若干合法/非法 overlap、masked `v0` 与 agnostic 写回。继续按指令族审查剩余 overlap、EEW、`v0` 和 agnostic 规则。
- [ ] **Profile acceptance**：已有完整 profile 的 `misa`、U-mode CSR/SFENCE.VMA 拒绝、UXL/FS/VS、Supm tagged-load 与 MXR 路径测试。真实 `CSRRW` 尝试改写 UXL 后读回仍为 RV64；无 S-mode 时 U-mode `CBO.ZERO` 权限路径也有实指令拒绝测试。继续检查未覆盖的状态、CSR 和指令组合。

## 已完成

- 集成 Berkeley SoftFloat，标量 F/D 与向量浮点运算使用软件浮点位模式接口。
- RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现；持续补齐测试矩阵。
- U-only 配置不注册 `SFENCE.VMA`；U-mode 执行该指令会产生非法指令陷阱。
- 关闭 F/D 的整数-only Release 二进制抽查未包含 SoftFloat 浮点运算符号；该结果仅针对已审查构建。

## 最近验证

- 2026-12-20，G++ 14.2 Windows x86-64 Release 全目标构建成功，`ctest -L unit`：43/43 通过。
- 2026-12-20，Zvkt 单宽、rotate、widening shift 和 narrowing shift 路径加入后，全目标构建及 43 项 unit 测试通过。GCC 反汇编抽查覆盖代表性处理函数，不能证明其他编译器/处理器上的数据独立延迟。
- 2026-12-20，G++ Release `vector_memory`、`rva23_profile` 构建成功；对应测试 2/2 通过。`ctest -L unit`：43/43 通过，新增 whole-register EVL−1 与保留状态实现回归、Sv39 缺页重启、UXL 写后读回，以及无 S-mode 时 U-mode CBO.ZERO 拒绝覆盖。

- 2026-12-20，G++ 14.2 Windows x86-64 Release 全目标构建成功，`ctest -L unit`：44/44 通过；新增 Zvkt 固定轮数乘法原语与启用扩展后的 multiply/MAC 位宽、signedness 用例。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，标量时序审查见 [zkt-audit.md](zkt-audit.md)，向量 DIEL 审查见 [zvkt-audit.md](zvkt-audit.md)。
