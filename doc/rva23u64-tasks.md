# RVA23U64 实施与验收任务

## 目标

逐步实现并验收 RVA23U64 强制扩展。扩展关闭时保持编译期零运行时开销；标量及向量 F/D 使用 Berkeley SoftFloat。U64 不要求 S-mode，H 不在目标内；Zifencei、Zvbc 是额外支持，不作为 profile 完成门槛。任务只有在实现和对应测试都通过后才从待办删除，历史由 Git 保留。

## 测试运行约定

单个 CTest 项目在单独运行时，以约 100 ms–1 s 为耗时目标；这是性能目标，不是硬超时。CTest 不设置 `TIMEOUT`，不得因 elapsed time 终止测试。完整套件使用 `ctest -j` 按可用 CPU 并发运行，优先提高总吞吐；并发套件不要求每个项目都在 1 秒内结束。测试按功能拆成独立 CTest 项目，避免把新增长期测试全部塞进单个目标；单项单独运行过慢时，优化其工作量或拆分独立用例/目标，同时保留有效断言。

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

以下构建与测试数字是各条记录当时的快照，不表示当前测试注册数量或最新运行结果；当前结果请按测试文档重新查询。

- **SoftFloat 与零运行时开销**：Berkeley SoftFloat Release 3e（upstream commit `c7108fe3ed4138751b141840b1cc359af0f1d445`）由 CMake vendored target 接入；标量及向量 F/D 使用该库。GCC 14.2 与 Clang 19.1.1 Release 的 `software_float` 并发状态隔离测试均通过，测试目标链接 `Threads::Threads`。GCC/Clang Release 的 no-F/D `rv64i_alu.exe` 用 `nm --defined-only -C` 筛查 `softfloat|softfp|f16::|f32::|f64::` 均为 0 条；对应 FP 测试二进制分别匹配 213/671 条定义符号。寄存器堆通过 `bank` 的编译期条件槽位省略 F 状态，指令 map 根据启用扩展编译生成；此处的零开销结论限于上述 Windows x64 Release 样本和检查到的类型/dispatch 路径。
- **标量浮点**：已覆盖主要 F/D 算术、FMA、比较、分类、转换、访存、Zfa 和 Zfhmin 边界；近期补充了 NaN payload、canonical NaN、舍入、flags、无穷、FCVTMOD 有符号边界、FCVT.W.S 正范围端点相邻值、FCVT.W.S/D 负端点与相邻值、FCVT.WU.S/D 负零和负次正规数、FCVTMOD.W.D 零与正负最小次正规数、Zfa D-only 全指令在缺少 D 时的非法编码，以及保留编码；本轮补充动态 FROUNDNX.D 的 sticky flags/frm 保持和 reserved frm trap 精确状态，FCVT.H.D 正负 midpoint 的五种舍入、sticky flags 和 qNaN/sNaN boxing/flags，以及普通 FADD.S 动态 RUP 对 sticky flags/frm 的保持。逐条完整矩阵及全部状态交互仍待审计。
- **RVV**：已有广泛整数、浮点、配置、重叠、EEW/EMUL、Zvfhmin 和 fault/restart 测试。近期补充 widening/narrowing 与浮点 reduction NaN canonicalization、除法边界、RV32→SEW64 比较标量扩展、indexed 地址回绕、segment store fault 部分提交、whole-register 非零 vstart 下跨页元素 fault/restart、indexed segment EI64/EMUL=8 下 mask/vstart/字段故障重启、`vsetvli`/`vsetivli`/`vsetvl` AVL 上界与保留 vtypei，以及 `vsetvl`/mask/vstart 边界（含 `rd=x0,rs1=x0` 且 `vl=VLMAX` 时更新策略位），并覆盖 VLMAX 收缩时 `rd=rs1=x0` 的旧 vl 夹取和 signed `vwredsum.vs` 非零 vstart trap/清零；VS Off/vill trap 状态保持和零长度指令清除 vstart，以及 Zvkt `vmadc.vi` 的 vstart/carry/tail 写回、v0 carry-in 与目标别名、保留 vm 编码、`vmsbc.vx` 重启状态，以及 `vstart >= vl` 时比较目标保持、向量 `vfmin/vfmax.vf` sNaN flags/frm、`vfncvt.rod` 有限输入溢出与 flags，signed `vwredsum.vs` 非零 vstart trap/清零，`vector_float` e16 signed/unsigned/RTZ 转换 selectors 11/16/23 的结果与 flags，以及 Zfhmin 动态舍入与保留 frm trap 状态。DTB 的 modern/legacy ISA 字段现按启用标签报告 `zkt`、`zvkt`、`supm`。完整指令与非法编码矩阵尚未逐项验收。
- **RVA23U64 U-mode**：已有精确 profile VM 的 CSR/counter、异常/中断、LR/SC/AMO、FP/vector、CBO 权限和 Supm 交互覆盖。近期增加 Supm tagged pointer 下的 U-mode CBO.ZERO、VLE8/VSE8、Zicclsm misaligned LD/SD，以及 Zba SH1ADD 端到端检查。profile 近期又补充 HPM3 访问拒绝不退休、授权后重试，`cycle/time/instret` 各自的 `mcounteren` 拒绝、S-mode 存在时 `scounteren` 第二道门、无 S-mode 时 `medeleg/mideleg` 读写 trap、Zba SH1ADD U-mode 执行，MPRV+MPP=M 下 Supm 保留 tagged 地址、DTB 同步报告 `zkt`/`zvkt`/`supm`，以及 Zicclsm 的全部 RV64 标量 load/store 越界 fault 精确状态、Zbb CLZW/CTZW/CPOPW 高位隔离、Zcb C.NOT/C.ZEXT.B 独立 gating 与 RV32 运算结果、AMO fault 精确状态、CBO.ZERO 相邻块保留；完整跨扩展矩阵仍待审计。
- **最近构建与测试**：GCC Release 完整构建 118/118；本轮增量重编 `vector_integer` 和 `vector_float` 两个目标成功。非 benchmark CTest 54/54 无失败，其中 4 个 guest 项因环境条件跳过；本轮 `vector_integer`/`vector_float` 定向测试 2/2 通过；随后 `software_float`、`rv64c`、`priv` 改动目标重编成功，定向测试 3/3 通过。补充 RV64C 保留编码检查，并将 S-mode `sstatus` 读取断言从恒真改为核对 UXL=2。Clang 19.1.1 Release 下 `software_float` 和 `vector_float` 定向测试 2/2 通过。
- **SoftFloat/CMake 与零开销验收（2026-12-27）**：核实 pinned SoftFloat 3e、GCC/Clang Release 并发状态测试，以及无 F/D 样本的寄存器条件槽位、编译期 dispatch 和链接符号裁剪；`software_float` 两编译器均 1/1 通过。该清单项已完成并从待办移除。
- **DIEL**：Zkt 和 Zvkt 仍只有有限源码/反汇编抽查；操作形式与目标代码审查未完整，缺少适用平台恒定时延证据。两项 DIEL 门槛保持未完成。
- **近期 RVV 边界与并发回归**：masked integer MAC 拒绝 v0 作为数据源；vector compare 新增保留编码 precise-trap 与 LMUL=2 mask/source overlap 合法/非法配对；`vsetivli` 对保留 `vtypei[8:9]` 均验证 vill、vl、rd 和 vstart 状态。GCC Release 对应 `vector_mac`、`vector_compare`、`vector_config` 定向测试通过；全量 CTest `-j 16` 为 55/55 无失败，3 个 guest 项因环境条件跳过，总耗时约 0.80 秒。Zkt 审计新增 GCC 14.2/Clang 19.1.1 下五种 RV64 Zbb handler thunk 的有限反汇编记录；不构成 DIEL 证明。
- **浮点边界补测**：新增 FLI.S/D 保留 `rs2`/`funct3` 的 precise-trap 检查、FCVT.H.S malformed S NaN-box canonicalization 与 valid boxed sNaN 的 NV 对照，以及 `vfncvt` signed/unsigned narrowing saturation selectors 16/17/22/23、NV 和固定 RTZ 对 reserved `frm` 的保持。GCC Release `zfa`、`zfhmin`、`vector_float` 定向 CTest 各 1/1 通过；完整 `ctest -j` 55/55 无失败，3 个 guest 项因环境条件跳过，总耗时 0.84 秒。没有发现需要修改的浮点 handler 缺陷。
- **本轮 overlap、restart 与 profile 交叉检查**：新增最大目标 EMUL=m8 `vwmulu.vv` 高端 overlap 合法/低端 overlap非法成对回归；新增 unit-stride segment store 非零 `vstart` 跨页 fault/restart，核对字段部分提交、masked lane 保持与精确恢复；新增 U-mode `FS=Off`、`VS=Dirty` 下 `vfadd.vv` 的 precise trap 和状态不变。GCC Release `vector_integer`、`vector_memory`、`rva23_profile` 定向 CTest 均 1/1 通过；完整 `ctest -j` 55/55 无失败，3 个 guest 项跳过，总耗时 0.77 秒。Zkt 文档补充 GCC C.MUL RV32/RV64 handler-context 观察，仍缺 Clang 对应目标代码，且不构成 DIEL 证明。
- **标量地址/位操作与 CBO 补测**：新增 Zba RV32 SH1ADD/SH2ADD XLEN 回绕、SLLI.UW `shamt=63` 与保留位 precise trap；新增 Zbb ROLW/RORW/RORIW 高位输入隔离和符号扩展；新增 U-mode CBO.CLEAN/FLUSH 的 PMP 写拒绝，以及 CBO.INVAL 的 PMP 拒绝后开放读权限重试，核对 fault cause、`mepc/mtval`、退休与 block 数据。`zba`、`zbb`/`zbs`、`rva23_profile` 定向测试通过；Clang 19.1.1 Release `zcb` 1/1。GCC/Clang Release RV32/RV64 C.MUL handler-context 反汇编已记录，但仍不能证明平台级 DIEL。随后完整 GCC Release CTest `-j` 55/55 无失败，3 个 guest 项跳过，总耗时 0.90 秒。
- **Zicclsm 与原子对齐**：新增精确 RVA23U64 U-mode 集成回归，确认 Zicclsm 下 misaligned LR.D/SC.D/AMOADD.D 仍触发对应 load/store address-misaligned trap，并核对 mcause、mepc、mtval；GCC Release `rva23_profile` 定向测试通过。
- **本轮 RVV restart 与规范形式补充**：新增 `vsbc.vm=1` 保留编码 precise-trap 回归；新增 `e64,m8/EI16` ordered/unordered indexed load 高端 overlap 与 lane-14 fault/restart 组合，确认恢复时保留 lane 14、15 的索引。Zvkt 审计表已把规范家族缩写展开到具体 mnemonic/form，并将 carry/borrow 的 vm 编码与注册掩码分别列明；`vmv.v.[ivxs]` 中 `s` 的记法差异保留为待解释规范边界。对应 `vector_carry`、`vector_memory` 定向测试通过；随后完整 GCC Release CTest `-j` 55/55 无失败，3 个 guest 项跳过，总耗时 0.76 秒。DIEL 目标代码和时延证据仍不完整。
- **vset* 保留形式**：修复并测试 `rd=x0,rs1=x0` 在 VLMAX 变化或旧 vtype 为 vill 时的非法编码处理，确认 `vsetvli`/`vsetvl` trap 前不改写 `vtype`、`vl`、`vstart`；GCC Release `vector_config` 通过。
- **Zfa 舍入状态补测**：FROUND.S/D 的负零、负无穷，FROUNDNX.S/D 五种静态舍入模式、NX/sticky flags/frm 保持、精确输入和 reserved rm trap 均有新增回归；FLI.S 32 个 selector 核对完整 NaN-boxed 64 位结果。GCC Release `zfa` 通过，未发现实现缺陷。
- **U-mode MRET 权限补测**：新增真实取指路径测试，验证 U-mode MRET 以非法指令陷入并精确写入 mcause/mepc/mtval；GCC Release `priv` 通过。
- **Zbb/Zbs precise-trap 补测**：reserved RV32 BSETI 和已有非法 Zbb 编码现在核对 faulting PC 与 rd 不变；GCC Release `zbb`、`zbs` 定向测试 2/2 通过。
- **RVV carry vstart 边界**：补 `vstart == vl` 时 VADC/VMADC 完整目标向量保持（含 vta 尾部）并清零 vstart 的回归；GCC Release `vector_carry` 通过。
- **Zfhmin underflow**：补 FCVT.H.S 正负最小次正规数附近的 RNE/RUP/RDN、UF|NX 与 sticky flags 检查；GCC Release `zfhmin` 通过，未发现实现缺陷。
- **Zicclsm strided vector memory**：新增 e16 非对齐两 lane strided load/store，确认奇地址访问与小端字节布局；GCC Release `vector_memory` 通过。
- **Zvbc masked source v0 修复**：`vclmul.vv` masked form 现允许 v0 作为数据源，保留禁止 masked destination=v0 的约束；新增多 lane 回归，GCC Release `zvbc` 通过。
- **Zicbop fault suppression**：新增最大基址与大偏移的 PREFETCH.R 用例，确认不可访问目标仍不陷阱并退休；GCC Release `zicbop` 通过。
- **RV64C reserved encoding**：新增保留 C.ALU 编码精确陷阱状态检查，确认 PC 与 x10 不变；GCC Release `rv64c` 通过。
- **SoftFloat 并发状态隔离**：新增双线程同时执行 RNE/RUP midpoint 运算，检查各自结果、NX 与 rounding/tininess/flags 状态恢复。CMake 显式链接 `Threads::Threads`；GCC 14.2 与 Clang 19.1.1 Release 的 `software_float` 定向测试均通过。
- **CSRRS/CSRRC 写意图修复**：CSRRS/CSRRC 是否执行写操作按指令 `rs1` 字段是否为 x0 判定，不能按该寄存器当前值是否为零判定；对只读 `cycle` CSR 使用非零 `rs1` 编码且零值寄存器源，新增 CSRRS/CSRRC 精确非法指令状态回归。GCC 14.2 与 Clang 19.1.1 Release `priv` 定向测试均通过；两边全量构建 116/116、CTest `-j` 55/55 通过。
- **CBO permission/fault ordering**：补权限拒绝优先于目标地址越界故障的回归；GCC Release `cmo` 通过，未发现 handler 缺陷。
- **本轮 RVV 增量**：补上缺失的 `vrsub.vi` handler，按 5-bit signed immediate 执行 `simm5 - vs2`，覆盖四种 SEW、mask/tail policy、vstart、重叠、V gating；新增 RVA23U64 profile 的 U-mode 指令取址集成测试。`vector_integer` 与 `rva23_profile` 定向测试通过，GCC Release `unit` 标签 48/48 通过。RVV 整数全指令矩阵仍未验收，因此对应待办保留。
- **本轮 FCLASS 编码修正**：FCLASS.S/D 现在拒绝保留的非零 `rs2` 编码；新增精确非法指令测试，确认 PC 与目标寄存器不变。GCC Release 全量构建 118/118 成功，`software_float`、`vector_integer`、`rva23_profile` 定向测试 3/3 通过，unit 标签 48/48 通过。
- **最近统一验收（2026-12-27）**：GCC Release `cmake --build build-rva23-gcc -j 8` 全量构建 116/116 成功；完整 unit 标签 CTest 48/48 通过。之前 118/118 是旧构建图的计数，本次实际构建为 116/116。
- **RVV reduction reserved `frm` 与 VS 状态保留（2026-12-27）**：`vector_float` 新增 `vfredmin`/`vfredmax` 在 `frm=5` 下的配对执行用例，验证最小/最大结果正确且 FCSR 的 reserved `frm` 与 sticky flags 原样保留；handler 本来就未检查 `frm`，只补回归。`rva23_profile` 扩展 VS-Off 精确陷阱用例：陷阱前预置向量寄存器 payload，核对 trap 不改 payload；VS 恢复 Dirty 后再执行向量整数加法并核对结果，随后仍验证 FS-Off 的向量浮点陷阱。GCC Release 两个定向 CTest 2/2 通过；完整 unit CTest 48/48 通过，总耗时 0.56 秒。RVV 浮点和 profile 状态交互宽矩阵仍待验收。
- **`vsetvl` 的 rs1=x0 无限 AVL（2026-12-27）**：`vector_config` 新增独立回归，使用 e8,m1 的 VLMAX=16，预置较小 `vl` 与非零 `vstart`，执行 `vsetvl rd!=x0, rs1=x0`，验证 `vl` 与 `rd` 均写为 16 且 `vstart` 清零。handler 原有分支已符合 V 1.0 AVL 编码语义，无需改动运行时代码。GCC Release `vector_config` 定向 CTest 1/1 通过；完整 unit CTest 48/48 通过，总耗时 0.51 秒。RVV 配置全矩阵仍待验收。
- **RVV unary `frm` gating 修正（2026-12-27）**：`vf_unary1_estimate` 先前对 `vfclass`、`vfrsqrt7`、`vfrec7` 一律读取并验证 `frm`；新增回归复现 `frm=5` 时前两者错误陷阱。现在只在 `vfrec7` 的模板实例中编译 `frm` 检查与 `softfp::with_round`，`vfclass`/`vfrsqrt7` 执行路径无此运行时开销；用保留 `frm` 和已有 sticky flags 验证 class 分类结果、rsqrt 正常完成及 FCSR 保持，并确认 `vfrec7` 仍精确非法陷阱、状态不变。依据 [V 1.0 vfclass](https://docs.riscv.org/reference/isa/v20260120/unpriv/v-st-ext.html#14) 与 [vfrsqrt7](https://docs.riscv.org/reference/isa/v20260120/unpriv/v-st-ext.html#10) 的操作不依赖动态舍入模式语义。GCC Release `vector_float` 定向 CTest 1/1 通过；全量构建 116/116 成功；完整 unit CTest 48/48 通过，总耗时 5.91 秒。RVV 浮点/Zvfhmin 全矩阵仍未验收。
- **CSR pending 优先级与 M/S/U global enable（2026-12-27）**：`priv` 新增 pending 计算矩阵：六种 IRQ 同时 pending 后按 external/software/timer 和 M/S priority 顺序逐个清除，cause 顺序为 11、3、7、9、1、5；并覆盖 delegated SSIP 在 M 不交付、S 受 SIE 控制、U 可交付，以及 MEIP 在 M 受 MIE 控制、S/U 可抢占。GCC Release `priv` 定向 CTest 1/1 通过；完整 unit CTest 48/48 通过，总耗时 0.65 秒。该具体覆盖备注已移除，CSR/系统宽矩阵仍待验收。
- **窄化 `.wv` mixed-EEW partial overlap（2026-12-27）**：`vector_integer` 新增 `vnsrl.wv`、`vnclipu.wv` 的 paired case：e8,m2 下 `vs2=v16` (EEW16/EMUL=m4) 与 `vs1=v18` (EEW8/EMUL=m2) 重叠时精确 illegal trap，确认向量寄存器、`vstart`、PC 不变；改为 `vs1=v20` 后合法执行并逐条验证 `0x0340 >> 4 = 0x34`。GCC Release `vector_integer` 定向 CTest 1/1 通过；完整 unit CTest 48/48 通过，总耗时 0.71 秒。该 overlap 子项已覆盖并从具体补测备注移除，EEW/EMUL 总矩阵仍待验收。
- **`vmv.s.x` 尊重 prestart（2026-12-27）**：新增 `vector_integer` 回归覆盖 `0 < vstart < vl`、e8,m2、tail-undisturbed；先复现原 handler 将 element 0 从旧值覆写为标量的缺陷。修复为只在 `vstart==0` 时写 element 0，同时保留 `vstart>=vl` 无写回与既有 tail policy。依据 [V 1.0 Integer Scalar Move Instructions / vstart semantics](https://docs.riscv.org/reference/isa/v20260120/unpriv/v-st-ext.html#14)。GCC Release `vector_integer` 定向 CTest 1/1 通过；完整构建 116/116 成功，unit CTest 48/48 通过，总耗时 10.16 秒。RVV 整数与配置宽项仍未验收。
- **RV32 carry-chain `.vx` 符号扩展（2026-12-27）**：`vector_carry` 新增 RV32+V、e64,m2 回归，使用 `x3=0x80000000` 与两组 64-bit vector lane 验证 `vadc.vx`、`vsbc.vx` 数据结果，以及 `vmadc.vx`、`vmsbc.vx` 的 carry/borrow-in 开启和关闭结果；直接核对 scalar helper 的 RV32→SEW64 符号扩展。GCC Release `vector_carry` 定向 CTest 1/1 通过；完整 `ctest -C Release -L unit -j` 48/48 通过，总耗时 0.66 秒。没有发现 handler 缺陷；RVV 整数完整矩阵仍未完成，待办保留。
- **无 S-mode supervisor interrupt gating（2026-12-27）**：profile 回归先复现 `mie.SSIE`/`mip.SSIP` 在没有 S-mode 时仍可写回的问题，并确认该 pending 位能进入中断检查。按特权规范将 `mie`、`mip` 可写位和设备 pending 注入改为 `HasS` 编译期掩码；新增 `rva23_profile` 用例验证 CSR 读零、外部 pending 注入被忽略、MRET 到 U 后不交付 SSIP（规范见 [Machine-Level ISA](https://docs.riscv.org/reference/isa/priv/machine.html)）。`rva23_profile`、含 S-mode 的 `priv` 定向测试各 1/1 通过；GCC Release 完整构建 114/114 成功，`ctest -C Release -L unit -j` 48/48 通过，耗时 7.26 秒。此修复只改变无 S-mode profile 的 CSR/中断行为；完整 CSR/profile 待办仍未验收。
- **本轮精确编码与 packed-mask 边界回归（2026-12-27）**：`software_float` 新增 FSGNJ.S/D 保留 `funct3=3` 的非法指令与精确状态检查（PC、目标 FPR、`fcsr` 保持）；`vector_memory` 新增 `vl=9` 的 VLM/VSM 边界检查，确认 `ceil(vl/8)` 两字节可在 RAM 末端完整读写、最后 packed byte 的未使用位原样保留且后续完整字节 tail-agnostic。GCC Release 定向测试分别 1/1 通过；完整 `ctest -C Release -L unit -j` 为 48/48 通过，0.84 秒。RV64F/D、RVV memory 等宽项仍未完成，故待办保持不变。
- **CTest 单项耗时与全量并发（2026-12-27）**：单项目标约 100 ms–1 s，仅按独立运行的耗时衡量；CTest 不设 `TIMEOUT`，不按时间杀测试。GCC/Clang Release 全量构建分别 116/116；`ctest -j`（CTest 自动并发）两边均 55/55 无失败，guest 3 项因缺少交叉工具链跳过。单独运行 bench/fetchbench/stepfetchbench/fpbench：GCC 0.11/0.17/0.11/0.53 秒，Clang 0.12/0.94/0.11/0.69 秒。全套并行总耗时 GCC 0.72 秒、Clang 1.01 秒。先前临时 1 秒硬超时在并行压力下误杀测试，已移除；默认全套用 `ctest -j` 最大化利用可用 CPU。
- **零开销复核**：本轮对 GCC Release `rv64i_alu.exe` 做 `nm --defined-only -C` 抽查，未发现 SoftFloat/F16/F32/F64 实现符号；同构建 `software_float.exe` 找到 111 个 SoftFloat 相关定义符号。结论限于这两个当前 Windows x64 Release 样本。
- **SoftFloat 性能验收（2026-12-27）**：GCC 14.2.0 Release、Windows x64，AMD Ryzen 7 5800H（8C/16T）；`build-rva23-gcc/bin/fpbench.exe` 可在约 0.5 秒内复现标量/向量样本。完整 step 吞吐：整数 ADD 228.57 Mop/s、FADD.S 17.26、FMUL.S 17.37、FDIV.S 17.83、FSQRT.S 10.57、FMA.S 10.39、FADD.D 17.37、FDIV.D 16.97；直接 handler 的向量 VFADD.VV e32/e64 均 4 lane，分别 26.06/25.75 M lane/s。短测只作当前实现性能记录，不代表跨机器排名。no-F/D 的 `rv64i_alu.exe` 精确筛查 `softfloat|softfp|f16::|f32::|f64::` 为 0 条，`software_float.exe` 为 195 条；结论限于这两个构建样本。
- **WFI 权限补测**：精确 RVA23U64 profile 新增 M-mode `mstatus.TW=1` 的 WFI 检查：M 模式不因 TW 陷入，唤醒后退休并继续执行；`rva23_profile` 定向 CTest 通过。
- **Zcb 保留编码补测**：新增 `0x9C79` 在 Zcb/Zbb/Zba/M 全部启用时仍触发非法指令，并检查 PC 与目的寄存器不变；GCC Release `zcb` 定向 CTest 通过。
- **本轮编码与状态补测**：Zfa `FLI.S/D` selector 0–31 全表逐项核对，另覆盖 rs2/funct3/funct7 保留编码与 trap 精确状态；RVV 浮点动态舍入指令覆盖 `frm=5/6/7`、`vl=0`、`vstart=vl` 时的精确 trap 状态。`zcb`、`software_float`、`vector_float`、`rva23_profile` 定向测试 4/4 通过；GCC Release unit 标签 48/48 通过。
- **本轮统一回归**：本轮新增 M-mode WFI/TW、Zcb reserved encoding、FLI.S/D 全 selector 与非法字段、RVV 动态舍入 reserved-frm 边界后，GCC Release 定向 CTest `software_float|vector_float|zcb|rva23_profile` 4/4 通过；完整 unit 标签 48/48 通过。当前 RVV 配置与 fault/restart 审查还在进行，相关清单项保持未完成。
- **本轮 Zfhmin 与 RVV 状态补测**：补齐 H↔S/H↔D qNaN/sNaN、malformed NaN-box、NV 累加、reserved `rs2` 及无 D gating；`vsetvl` bit 8–63 每一位输入均检查 vill/状态清零；VSE8 非零 vstart 下跨 RAM 边界 fault/restart 检查部分提交和精确恢复 lane。相关 GCC Release 目标编译成功，完整 unit 标签再次 48/48 通过。
- **标量 U-mode profile 交叉路径**：精确 profile VM 通过 MRET 进入 U-mode 后，在同一条取指路径连续运行 Zbb CPOPW、Zbs BSETI、Zicond CZERO.EQZ、压缩 Zcb C.NOT 和 Zfa FLI.S，并逐条核对结果、权限级和 PC。`rva23_profile` 及随后完整 unit 标签 48/48 通过。
- **RVV 比较状态矩阵**：补充 e16 `vmsltu.vv` 在 masked、非零 `vstart`、`vl<VLMAX`、vma/vta 均 agnostic 条件下的比较结果、prestart 保留、tail 写回与 VLMAX 外位保留；`vector_compare` 定向测试通过。
- **新增 mandatory RVV/profile 回归**：补 `vcompress.vm=0` 保留编码的 precise trap（PC、vstart、vregs 不变）；在精确 RVA23 U-mode 路径中新增向量 FADD `1 + 2^-24`，确认用户设置的 RDN 产生 1.0、NX 置位，并经 U-mode `fflags` CSR 读回。另补 e16 `vmsltu.vv` 的 mask/vstart/tail 矩阵。定向 `vector_integer|vector_compare|rva23_profile` 3/3 通过，GCC Release unit 标签 48/48 通过。
- **Fault-only-first 首元素故障**：新增 VLEFF element 0 越界检查，确认 `memory_fault` 时原 `vl`、`vstart=0`、PC 和目的元素保持；`vector_memory` 定向测试通过。
- **DTB ISA 字符串**：legacy `riscv,isa` 不重复写入由 `i` 隐含的扩展；现代 `riscv,isa-extensions` 仍逐项列出启用 tags。新增隐含扩展回归，GCC Release `dtb_isa` 定向测试通过。
- **Linux RVA23 启动诊断（2026-12-28）**：Debian 13 libc 在 `vmseq.vx` 使用合法编码 `0x6245c557`；CVM 原先将 `vmseq.vx` 的 `funct3` 注册为 6（应为 4），`vmseq.vv` 也注册成 2（应为 0），`vmsne.vv/vx` 有同类偏差。GNU assembler 生成的六种 vmseq/vmsne vv/vx/vi 编码用于交叉核对；修正 dispatch 与 `vector_compare` 用例后，`vector_compare` 通过，完整 unit suite 48/48 通过。相同修复盘上 RVA23 已到自动 root 登录提示且不再 panic。RV64GC 单次登录记录为 271.27 秒；RVA23 稳定计时尚未取得。测试盘的 `tty-shell` 与 systemd `console-getty` 竞争 `ttyS0`，故 shell 输入/输出探测未完成；不可据此给出 profile 性能差值，RVA23 Linux 与串口 I/O 验收仍待完成。

- **本轮并发切片与回归**：Zfa 审查修复 `FMINM/FMAXM` 在 `+0/-0` 反向操作数次序下选错符号的问题；S、D 覆盖两种顺序，并检查结果位、PC 和 `fflags`。`zfa` 定向测试通过；统一 GCC Release 全构建 116/116、unit 标签 48/48 通过。RVV 配置与 U-mode CSR/counter 并行审查未发现可证实缺陷，未制造额外改动。
- **SoftFloat 标量性能样本（2026-12-27）**：GCC 14.2.0 Release，Windows x64；完整解释器单步整数 ADD 263.70 Mop/s（3.79 ns/op），FADD.S 17.34 Mop/s（57.68 ns/op），FMUL.S 10.70 Mop/s（93.49 ns/op），FDIV.S 10.76 Mop/s（92.90 ns/op），FSQRT.S 10.48 Mop/s（95.45 ns/op），FADD.D 17.39 Mop/s（57.49 ns/op），FDIV.D 17.26 Mop/s（57.92 ns/op）。这是早期标量样本；后续向量 F/D 基准、CPU 型号和更新后的性能验收记录见上文。宿主-only `fenv` 微基准测得清/读 flags 约 1.16 μs/次、两次 `fesetround` 额外约 1.19 μs；仅作对照，不代表 guest SoftFloat 路径。

- **RVV 掩码前缀与 RVA23 Linux 运行修复（2026-12-28）**：`mask_prefix` 把 `vmsif.m`（vs1=3）与 `vmsof.m`（vs1=2）选择子写反；glibc 2.44 的 RVV `strcpy`/`stpncpy`/`strcat` 用 `vmsif.m` 生成含 NUL 的掩码，CVM 上只写入 NUL 字节，导致 dash/libsystemd 字符串解析错误（外部命令 Permission denied/not found、INI 告警、登录循环）。用 guest libc 真实机器码的静态探针复现 CVM 27 项失败而 QEMU 0 失败；修正选择子、更新并新增 `vector_integer` 回归后 unit 49/49 通过。另补 Goldfish RTC（QEMU virt 同址 0x101000）：无 RTC 时客户机时钟停在盘上旧 timesync 时间（2026-12-18），TLS 证书尚未生效；RTC 使引导日志设置正确时间，`apt-get install strace` 成功（rc=0）。`console.cpp` 的 FILEOUT 增加每轮 flush，修复无换行提示符不落盘导致 FILEIN 异步通道卡住。日志与报告见 `out/session/rva23-linux/REPORT.md`。

- **RVA23 Linux 性能与 apt 收尾（Round 2，2026-12-28）**：同一 guest 脚本对比 CVM RVA23 与 QEMU：16MiB 上 sha256sum 58.90s vs 1.685s（35x，双方 DTB 都声明 zba/zbb/zbs 且均无 Zknh；sha256sum 依赖 libcrypto.so.3，属解释器紧凑循环开销）、gzip -1 4.0x、xz -1 4.6x、Python 2M 循环 13.2x；精简到仅 trixie main 且无 Translation 时 `apt-get update` 在 CVM 308s 返回 0（QEMU 42s），说明默认多源全量更新只是超出 900s 预算。另按 QEMU `timer_mod(event - tick_offset)` 语义，RTC 闹钟截止点在写 ALARM_LOW 时锁定到宿主时钟，客户机校时不再重定闹钟。日志见 `serial-round2cvm.log`、`serial-qemu-round2.log`。
