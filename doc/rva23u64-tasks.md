# RVA23U64 进度

目标：逐步补齐 `RVA23U64`，扩展关闭时由编译期门控裁切，不增加运行时检查或状态。`Zifencei` 可选；S-mode 不属于目标；Zihpm 按规范最低要求实现。

## 待完成

- [ ] **Zvkt**：继续覆盖规范要求的全部指令/数据操作数，并补齐逐 handler 代码生成与时延证据。现有 rotate、shift、比较、carry/borrow、count、slide1 和部分乘法仅有定点审查与功能测试；不宣称完整 DIEL。见 [zvkt-audit.md](zvkt-audit.md)。
- [ ] **RVV memory/restart**：补齐缺页重启、跨页和不同访存模式组合；新增 unit-stride load/store 的 XLEN 地址回绕与 vstart 重启测试，并补 indexed-segment load/store 的 overlap 与 EEW 合法性边界。
- [ ] **RVV overlap/EEW**：继续核对融合运算、mixed-EEW、`v0` 与 agnostic 写回；widening/narrowing 高端 overlap、`vnclipu.wi/.wv` 同基址及 `vwmaccus.vx` 已补测。
- [ ] **Profile acceptance**：继续检查剩余状态、CSR、权限与扩展组合；U-only 计数器权限、Zihpm 最低实现、Zicond 和 U-mode 向量/CSR 已覆盖。

## 已完成范围

Berkeley SoftFloat 已集成，标量 F/D 与向量浮点使用软件浮点。RVA23 标量扩展及主要 RVV 整数、浮点、掩码、归约和内存指令已实现并持续补测。新增可选 `Zvbc`：实现 e64 `vclmul.vv/.vx`、`vclmulh.vv/.vx`，固定 64 轮无数据分支；扩展门控、RV32 标量零扩展、mask/tail、重叠、非法 SEW 和 DTB 报告均有测试。扩展关闭时不增加寄存器状态或运行时分支。

## 最近验证

- 2026-12-20：G++ 14.2 Linux x86-64 全量 unit **46/46 通过**。Zvbc 定向测试与 DTB ISA 测试通过；Release `vclmul.vv` 乘法内环的 G++ 反汇编抽查未见由乘数位控制的分支，细节见 [zvkt-audit.md](zvkt-audit.md)。为兼容 Linux `uint64_t` 的 `unsigned long` typedef，Zvbb 边界测试改为显式 `std::array<uint64_t, 5>`；`vector_memory` 的 69 个内部用例也已通过，覆盖从 `vstart=1` 恢复时 base+offset 按 XLEN 回绕，以及 indexed-segment load 禁止 index 重叠、store 同 EEW 允许重叠而 mixed-EEW 拒绝。
- 窄化证据仍按平台/编译器记录，不视为通用恒定时延证明。最近一次 Zvkt handler 代码生成审查见 [zvkt-audit.md](zvkt-audit.md)。

平台约定见 [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md)。
