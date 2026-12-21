# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，并保持扩展关闭时编译期零运行时开销。`Zifencei` 可选，S-mode 不在范围内，Zihpm 按规范最低要求实现。

## 待办

- [ ] **Zvkt DIEL**：完成规范数据操作数（含 inactive lanes）覆盖、全部支持编译器的 handler 生成码审查，以及目标平台时延测量。已有 `vmsbc.vv` 与 Zvbb reverse handler spot check；这些不能单独证明完整 DIEL。范围见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV overlap/EEW**：继续覆盖 widening、mask overlap、非法 EEW/EMUL 与 agnostic 写回。现有测试覆盖整数/浮点 narrowing 的 EMUL 边界、widening add/sub、vfwmul 高端/非法 overlap、比较写回 v0 与旧谓词、carry mask 源组重叠、indexed segment 多组 overlap，以及 `vcompress.vm` 组对齐和别名；仍需完成剩余组合审查。
- [ ] **Profile acceptance**：验证 mandatory 扩展的指令、CSR 和特权组合。已有 tag 编译期断言、权限与 FS/VS-Off、计数器时序、CBO WARL/CBCFE、MPRV/MRET 和 U-mode `C.MOP.N` 覆盖；仍需完成整体验收矩阵。

## 已完成与验证

- Berkeley SoftFloat 已由 CMake 接入，标量和向量 F/D 使用软件浮点。
- RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现；Zvbc 支持 e64 `vclmul` 家族。
- RVV memory/restart 审查覆盖主要访存形式、跨页、非零 `vstart`，并含 indexed segment 多寄存器部分重叠拒绝；segment 字段部分写回顺序作为 CVM 当前行为记录。
- G++ 全量 unit 于 2026-12-21 通过 46/46。GCC 与 Clang 的 `zvbb`、`vector_memory`、`vector_float`、`vector_compare`、`rva23_profile` 定向测试通过，覆盖 Zvkt 位反转的 mask/`vstart`/原地重叠、indexed segment 多寄存器部分重叠、vfwmul 合法高端 overlap、比较写回 v0 与旧谓词、U-mode Zicclsm、CBCFE 门控和 MPRV/MRET。既有 `vector_integer`、`vector_float`、`vector_carry` 定向测试也通过。Zvkt 功能测试和单 handler 检查不等于完整时延证明。
- `rv64i` 无浮点扩展 CMake smoke 已运行通过；检查可执行文件未发现 SoftFloat 符号，确认该配置不链接软件浮点运行时代码。

平台约束见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
