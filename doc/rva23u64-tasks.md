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

- Berkeley SoftFloat 已由 CMake 集成到标量和向量 F/D。SoftFloat archive 当前会被默认全构建并作为 `cvm` 的 INTERFACE 静态链接输入；MinGW GCC 产物中，no-F/D 的 `rv64i_alu.exe` 没有任何 `softfloat`、`f16_`、`f32_` 或 `f64_` 符号，而 `software_float.exe` 含 F32/F64 SoftFloat 运算符号。这证明该 no-F/D 样本没有带入 SoftFloat 运行时代码，不代表构建期零成本或所有配置的穷尽证明。标量非法 `rm/frm=5/6` 精确陷入且不提交 flags/结果。
- 标量 F/D 已覆盖主要算术、FMA、比较、分类、转换和 FLW/FSW/FLD/FSD；近期补了 conversion 舍入/NaN/溢出、访存对齐和边界 fault、D gating。全指令与完整边界矩阵仍待完成。本批并行补充 Zfa FROUND.S/D 五模式与动态 frm、FMINM/FMAXM/FLTQ/FLEQ 的 NaN 与有序语义，Zvfhmin 窄化溢出和微小非正规舍入/flags，以及 indexed segment 的 index EMUL 上限边界；全套 CTest 通过。 本批另补标量 FCVT.H.S 五舍入模式的正负中点与 flag 累积。 本批再补 FMIN/FMAX.S/D 的双 qNaN、qNaN+sNaN 与有符号零矩阵。
- RVV permutation/mask 测试清点已完成。近期并行补测还包括 vadd/vsub 合法 operand form × SEW 的 mask/vstart 回绕矩阵、vl=0 下四种 vta/vma 组合、widening MAC 目的组对齐，以及 strided e16 跨页 load/store fault/restart（精确 vstart 和部分提交）。另补 indexed segment index-EMUL 上限边界。本批全构建 118/118，排除 benchmark 的 CTest 54/54 无失败（48 unit 全通过，4 项因环境跳过）；RVV 整数、浮点、EEW/EMUL 和 fault/restart 总清点仍待完成。 本批再补 vmfeq/vmfne/vmflt/vmfle 的 vv/vf、SEW=32/64、qNaN/sNaN 两侧与 NV 矩阵，以及 Zicclsm 下普通 LD 与 LR/AMO 对齐要求的成对验证。
- RVV `vrsub.vx` 已补入，`vector_integer` 67/67 通过。新增测试覆盖 RV64 e8/e16/e32/e64、RV32 e64 标量符号扩展、反向操作数（scalar − vector）与 SEW 回绕，以及 mask、非零 `vstart`、vma/vta 写回。RVV 整数指令矩阵和更广泛边界清点仍待完成。
- RVV mask scalar/prefix 修正：`vcpop.m`/`vfirst.m` 的 `vm=0` 过滤和非零 `vstart` trap，`vmsbf.m`/`vmsif.m`/`vmsof.m` 的 mask、vma、重叠与非零 `vstart` 规则；覆盖三种 prefix 在 vma=0/1 下的结果。`vector_integer` 67/67 通过。
- RVV trap/config 边界补测：mask-prefix 在 overlap 或非法 vtype 同时成立时仍报告 `vstart=0`；`vsetivli`/`vsetvl` 补 AVL=VLMAX−1/VLMAX/VLMAX+1，`vsetvl` 补 RV32/RV64 vill 符号位。定向 `vector_integer` 67/67、`vector_config` 6/6 通过。
- 额外 profile/边界覆盖：精确 RVA23U64 VM 的 U-mode vector F32 加法（SoftFloat）端到端执行；Supm PMLEN=0 下 MPRV tagged load 访问故障和原始 `mtval`；标量 FROUND/FROUNDNX、Zfhmin 舍入边界及 unsigned 无效转换饱和。定向测试 `rva23_profile` 31/31、`software_float` 17/17、`supm` 11/11 通过。
- RVA23U64 profile 已覆盖 mandatory VM 执行、U-mode CSR/counter/system、异常/中断、FP/vector 状态和 CBO 权限交互。DTB 现补上 V、Zvbb、Zvbc、Zvfhmin 的现代/legacy ISA 报告与启用/关闭对照；Zicclsm 也会在启用时报告现代/legacy ISA 属性。其余未完成扩展仍需按完整实现与测试证据逐项加入。 另补 U-mode cycle/time/instret 精确可见值验证；Supm 补 MPRV 下 tagged misaligned load 的实际掩码地址读取验证。 本批又补 CBO.ZERO 的 U-mode 双 CBZE gate 和未对齐块地址，以及 WRS.NTO/STO 后保留 reservation 的 SC 往返测试。 本批新增精确 RVA23U64 VM 的 U-mode LR.D、SC.D、AMOADD.D 集成执行与内存提交验证。
- 主要已验收独立模块包括 RV64A/M/C、RV64I、Zba/Zbb/Zbs/Zicond、Zcb/Zimop/Zcmop、Zawrs、Zihintpause/Zihintntl、Zicbop、Zicbom/Zicboz/Zic64b、Zicclsm、Supm、Zvbb 与向量 widening reductions。
- 本轮补充 `FCVTMOD.W.D` 的模回绕、RTZ、NX/NV、NaN/Inf 与非法舍入编码测试；补充 Zvkt `vmadc`/`vmsbc` 在四种 SEW、vv/vx、带/不带 carry-in 下的边界矩阵；并补 U-mode 在 MIE=0 时接收已使能机器中断的回归测试。MinGW GCC Release 增量全构建成功；排除 7 个 benchmark 后 CTest 54/54 无失败，4 个 guest 测试因环境跳过。
- 本轮修复 RV32 e64 饱和 `.vx` 标量操作数的 XLEN 符号扩展，补齐 `vsaddu/vsadd/vssubu/vssub` 与 `vxsat` 测试；Zvfhmin 下拒绝不属于其转换子集的 `vfncvt.rod.f.f.w`；另补 FMA 单次舍入判别、Zvfhmin narrowing 舍入/非法编码、以及 U-mode instret 读取与退休后中断交付的组合边界。GCC Release 全构建 112/112 成功；排除 7 个 benchmark 后 CTest 54/54 无失败（4 个 guest 项因环境跳过）。
- 本轮额外补充 Zvfhmin widening/narrowing 对正负零、正负无穷及精确转换 flags 的测试；标量 FMA 融合单次舍入边界覆盖 S/D（分别精确得到 −2^-46、−2^-104）。`software_float` 与 `vector_float` 定向 CTest 均通过。RVV config 与 vector-memory 审计未发现有充分证据支持的新缺陷；因此没有添加猜测性实现改动。
- 本轮补充 SC.D 在无 reservation 时仍对目标地址执行 store/PMA 检查的 fault 回归，以及 Zfa FROUND/FROUNDNX 的 S/D qNaN、sNaN canonical NaN 与 NV 测试；另覆盖 e64 `vwmaccu.vx` 累加回绕。新增 U-mode Supm+CBO.ZERO tagged-pointer 集成测试及 indexed RVV load/store 在 XLEN 地址回绕下从非零 `vstart` 重启的测试。GCC Release 全构建 112/112 成功；排除 benchmark 的 CTest 54/54 无失败（4 个 guest 项因环境跳过）。
- 随后并行补充 `FROUNDNX.S/D` 对正负无穷保持原位型且不置 flags，以及 `vsetvl rd=x0,rs1=x0` 在新旧 VLMAX 相等时沿用当前 `vl`、更新 `vtype` 并清除 `vstart`。定向 `software_float` 和 `vector_config` 均通过。
- 本轮 RVV 专项继续补齐：修正 Zvfhmin widening/narrowing 转换对 qNaN/sNaN 的结果为 canonical NaN，同时保留 sNaN 的 NV；新增 `vdivu/vdiv/vremu/vrem` 的 e64 除零、INT64_MIN/−1 商余边界；增加 RV64 Supm 拒绝 PMLEN=8 后继续使用 PMLEN=7 的 U-mode 检查。`vector_float`、`vector_integer`、`supm` 定向测试通过。
- 另外补充有 S-mode 时 U-mode `CBO.CLEAN/FLUSH` 必须同时通过 `menvcfg.CBCFE` 和 `senvcfg.CBCFE` 的回归，以及标量 `FSGNJ.S/D` 对 qNaN/sNaN payload 和既有 flags 的保持测试。定向 `cmo` 与 `software_float` 通过。
- U-mode profile 又补上向量 `VLE8/VSE8` 经 Supm tagged base pointer 的端到端读写；RVV fault/restart 测试补查 segment store 在 faulting field 上保持原值，并由已有重启用例验证之后可重放提交。`rva23_profile`、`vector_memory` 定向测试通过。
- 标量和向量 SoftFloat 浮点回归在 GCC 与 Clang 19.1.1 Release 配置下均通过；Clang 定向 `software_float`、`vector_float` 2/2。
- Zkt/Zvkt 目前只有功能测试及有限源码/反汇编抽查。尚无完整操作形式逐项目标代码审查，也无宿主平台恒定时延证据；不能据此宣称 DIEL 已验收。
- 最近 MinGW GCC Release 全构建 118/118 成功；最新排除 benchmark 的 CTest 54/54 无失败（48 pass、4 项环境跳过），`difftest` 与 `fptest` 通过。最近两批继续补充标量/向量 FP NaN 矩阵、Zicclsm 普通访存与原子对齐、CBO 权限、WRS reservation 往返，以及 DTB 的 V/Zvbb/Zvbc/Zvfhmin 报告。最近完整 CTest 61/61 无失败（5 项环境跳过，7 个 benchmark 通过）。I-only 差分参考使用不含 C 的 assembler march。
