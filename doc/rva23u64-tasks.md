# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展关闭时保持编译期零运行时开销。`Zifencei` 可选；不实现 H/S-mode；Zihpm 满足规范最低要求。

## 待办

- [ ] **RVV overlap/EEW**：完成 widening、mask overlap、非法 EEW/EMUL、agnostic 写回的剩余组合审查。已修复普通 indexed load 的跨 EEW overlap，覆盖 indexed load 非法 fractional/低端与合法高端/低端 overlap，并补了 ordered EI16、m8/m2 的高端/低端对照；其他测试覆盖多类整数/浮点 widening 与 narrowing、比较写回 v0、carry、gather 和 segment overlap。
- [ ] **Profile acceptance**：逐项核对 mandatory 扩展的指令、CSR、特权和边界语义；已覆盖 M 扩展除零/溢出、MPRV/MRET、MPRV+Supm+Zicclsm 非对齐 LD/SD、Supm tagged instruction fetch 精确 fault、CBCFE、Zicclsm U-mode misalignment、授权 U-mode CBO.ZERO 成功清零及 PMP 拒绝时的精确 store fault，仍不是完整验收矩阵。

## DIEL 证据跟进（不阻塞功能验收）

- [ ] **Zkt scalar DIEL**：盘点 RVA23U64 中已实现且被 Zkt 点名的 RV64I/RVM multiply/RVC/Zcb/RVB 指令，审查支持编译器生成码并补目标平台时延证据。范围和证据见 [zkt-audit.md](zkt-audit.md)。
- [ ] **Zvkt DIEL**：逐项审查规范列出的操作数（含 inactive lanes）和支持编译器生成码，并补目标平台时延证据。代码形态 spot check 与功能测试都不能单独证明 DIEL；范围和已有证据见 [zvkt-audit.md](zvkt-audit.md)。

## 已完成

- Berkeley SoftFloat 通过 CMake 提供标量和向量 F/D 软件浮点；`rv64i` 无浮点配置的构建不链接 SoftFloat 运行时代码。
- 本轮 `CSRRW[I] rd=x0` 跳过旧 CSR 读取但保留写入；新增 CSR 读写计数测试。CSRRSI/CSRRCI 零立即数仍读 CSR 且不写。
- 新增 Zvkt gather 多数据模式、`.vv/.vx/.vi/ei16`、mask、`vstart` 与 tail 功能覆盖；实现并覆盖 RVV `vfmv.v.f` 广播（SEW 32/64、`vstart`、tail、`vl=0`）；新增 `vfwmacc` fractional-EMUL accumulator overlap 拒绝测试、普通/有序 indexed load EEW overlap 规则和 profile M 除零/溢出边界覆盖，以及授权 U-mode `CBO.ZERO` 未对齐地址覆盖。Zfa `FMINM/FMAXM` 补充 signaling NaN canonical NaN 与 NV 测试。这些不构成 DIEL 时延证据。
- 验证：GCC 全量 unit 46/46；Clang 定向 `vector_memory`、`vector_float`、`rva23_profile` 均通过（各 1/1）。本轮新增 MPRV+Supm+Zicclsm 组合用例及 ordered indexed EI16 overlap 对照；MinGW GCC `vector_memory` 1/1、`rva23_profile` 1/1，完整 unit 46/46 通过。

平台约束见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
