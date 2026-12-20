# RVA23U64 进度

目标：逐步补齐 `RVA23U64`。扩展关闭时由编译期门控裁切，不增加运行时检查或状态。`Zifencei` 可选；S-mode 不属于目标；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：已对 count（含 Zvkt `vctz.v`/`vcpop.v` 边界与一组 G++ 目标码路径审查）、rotate、RVV shift、比较、carry/borrow（含 `vmadc.vi` 边界）、`vslide1up/down.vx` 插入标量边界和部分乘法路径做定点代码审查与功能测试。继续覆盖规范要求的全部指令和数据操作数；补齐逐 handler 代码生成与时延证据。当前不宣称完整 Zvkt DIEL。Zvbc 为 RVA23U64 可选扩展，尚未实现。
- [ ] **RVV memory/restart**：继续覆盖缺页重启、跨页和不同访存模式的边界组合；whole-register 的 trap CSR 与 restart 路径已补测。
- [ ] **RVV overlap/EEW**：继续按指令族核对融合运算、mixed-EEW、`v0` 和 agnostic 写回规则；widening/narrowing 高端 overlap 与 `vnclipu.wi/.wv` 同基址合法组合已补测。新增 `vwmaccus.vx` 专项测试，覆盖其 signed-vs2/unsigned-scalar 方向、合法高端 overlap、重叠源快照及 `vma=vta=0` 时 overlap 强制的 mask/tail agnostic 写回。
- [ ] **Profile acceptance**：继续核对剩余状态、CSR、权限和扩展组合；U-only 计数器权限、Zihpm 最低实现、Zicond U-mode 执行及 U-mode V 指令与 `vl`/`vtype`/`vlenb`/`vstart` CSR 访问已覆盖。

## 已完成范围

Berkeley SoftFloat 已集成；标量 F/D 和向量浮点使用软件浮点位模式运算。RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现并持续补测。U-only 配置拒绝 `SFENCE.VMA`。整数-only Release 构建抽查未包含 SoftFloat 浮点运算符号，结论限于已审查构建。

## 最近验证

- 2026-12-20：G++ 14.2 Windows x86-64 Release 全目标构建成功；新增 Zvkt carry/extend、`vnclipu.wv` overlap、whole-register trap/restart 与 U-mode Zicond 用例后重跑 `ctest -L unit`，45/45 通过。提交 `cb3750c` 新增 `vwmaccus.vx` 高端 overlap 与 agnostic policy 用例；G++ Release `vector_integer` 定向测试及全量 unit 45/45 通过。新增 U-mode 向量配置/算术与向量 CSR 读写 profile 用例后，`rva23_profile` 定向测试及全量 unit 45/45 通过。本轮 `c79babd` 增加 Zvkt slide1 scalar data boundary 测试，`vector_integer` 定向测试及全量 unit 45/45 通过。本轮 `5a491d5`、`d5764f3` 分别补 `vmadc.vi` 与 Zvkt `vctz.v`/`vcpop.v` 边界测试，`vector_carry`/`zvbb` 定向测试及全量 unit 45/45 通过。
- 同日 Zvkt `vsll.vv`/`vsra.vv` e64 固定移位 helper、RV64 Zvkt `vwmul.vx` 和 `integer_extend` 实际 handler 的局部反汇编审查；所检数据路径未见按乘数或源符号位分支。均是单个 GCC/宿主证据，不构成通用 DIEL 或恒定时延证明。新增 Zvkt `vadc`/`vsbc` 与 sign/zero extend 边界测试，`vector_carry`/`vector_integer` 通过；carry 的逐 handler代码生成审查仍未完成。细节见 [zvkt-audit.md](zvkt-audit.md)。
- 同日新增 RVV memory `vstart > vl` 空 body、EI64 indexed-segment 第二 field fault/restart、whole-register `m.step()` trap CSR/restart、widening add/sub EMUL=8 高半部 overlap、fractional-LMUL `vnclipu.wi` 和 `vnclipu.wv` 同基址 overlap 测试；U-only `mcounteren` 与 Zihpm CSR 验收已补。`vector_integer` 与 `vector_memory` 定向测试通过，全量 unit 45/45 通过。Clang 19.1.1 Release 下 `software_float`、标量差分 `fptest`、`vector_float` 均 1/1 通过；向量目标使用独立临时构建目录并设 `-fbracket-depth=512`，默认深度会因 `table.hpp` 391 项 fold 超限而编译失败，项目 CMake 未改。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)，时序审查见 [zkt-audit.md](zkt-audit.md) 和 [zvkt-audit.md](zvkt-audit.md)。
