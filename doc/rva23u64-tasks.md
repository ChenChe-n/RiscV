# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展开关关闭时由编译期门控保持零运行时开销。`Zifencei` 可选，S-mode 不在目标内，Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：完成规范指令清单、全部数据操作数的 DIEL 审查，以及支持平台的逐 handler 生成码和时延证据。现有测试与抽查范围见 [zvkt-audit.md](zvkt-audit.md)，不构成通用证明。
- [ ] **RVV memory/restart**：继续核验分段访存与其他未覆盖组合的跨页 fault/restart、`vstart` 和部分写回行为。
- [ ] **RVV overlap/EEW**：继续核对其余 widening/narrowing、`v0` 与 agnostic 写回边界；widening MAC 的累加器/窄乘数 mixed-EEW 重叠现已拒绝。
- [ ] **Profile acceptance**：继续审查其余 mandatory 扩展、状态、CSR 与权限组合；全 profile 的 Zvfhmin SEW=16 转换和 CBO.ZERO 权限路径现已集成验证。

## 已实现与验证

- Berkeley SoftFloat 已接入 CMake；标量 F/D 与向量浮点使用软件浮点。
- 已实现 RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令；可选 Zvbc 覆盖 e64 `vclmul` 家族。
- FOF 跨页、Zvkt 运算与边界、向量多寄存器 overlap 等已有针对性测试；widening MAC mixed-EEW overlap 现在统一拒绝，v0 窄化重叠的 tail-agnostic 边界已补测，整数/浮点覆盖均通过；详见 [zvkt-audit.md](zvkt-audit.md) 和 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
- 2026-12-20：G++ 14.2 Windows x86-64 全量 unit **46/46 通过**。新增 unit-stride 分段 load/store 字段跨 Sv39 页 fault/restart 测试，覆盖 store 部分字节写入与重启；新增标量 FOF `vstart > vl` 无访存测试；profile bundle 新增标量 Zfhmin 半/单精度互转、Zfa FLI.S、Zcb C.NOT 验证；U-mode 覆盖 vcsr/vxrm/vxsat 访问及 vl/vtype/vlenb 只读写陷阱；profile bundle 也验证 Zicclsm 非对齐 LD/SD、AMOADD.D、无争用 LR.D/SC.D、Zicbom 的 INVAL/CLEAN/FLUSH、Zicbop 的 I/R/W prefetch，以及 PAUSE、标准和压缩 NTL、WRS.NTO/STO、MOP.R/RR 与全部 C.MOP 提示的真实取指路径。Zvkt copy 家族测试覆盖 `vmv.s.x`、`vmv.v.[ivxs]`、`vmv[1248]r.v`。全 profile 的 Zvfhmin SEW=16 转换与 CBO.ZERO 权限路径也已集成验证。固定乘法 helper 已补一组 G++ 生成码抽查；详细范围与限制见 [zvkt-audit.md](zvkt-audit.md)。
- 2026-12-21：profile 集成测试新增 U-mode FADD.D、`PC % 4 == 2` 的 32-bit 取指、reservation 失效后的 SC.D 失败路径，以及无 S-mode 时由 menvcfg 控制、覆盖授权与拒绝路径的四种 U-mode CBO；Sv39 unit-stride segmented load、ordered indexed store 与 segment FOF 新增页 fault、掩码、部分写回、抑制和重启覆盖；新增 `e8,mf2` 下 `vwmaccu.vv` 的跨 EEW 重叠拒绝测试。G++ 14.2 全量 unit 46/46 通过。
