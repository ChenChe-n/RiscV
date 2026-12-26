# RVA23U64 实施与验收任务

目标：逐步实现并验收 RVA23U64 强制扩展。扩展关闭时保持编译期零运行时开销；F/D 使用 Berkeley SoftFloat。`Zifencei` 和 `Zvbc` 是项目额外支持，不作为 RVA23U64 完成门槛；U64 不要求 S-mode，H 不在本目标内。每项完成并通过对应测试后，从待办区删除，Git 历史保留实现记录。

## 待办

- [ ] **RVV 整数指令清点**：按 V 1.0 指令表核对 `vector.hpp` 中整数算术、比较、carry/borrow、移位、扩展、乘法、MAC、reduction 与合法编码；补缺项及非法编码、compile-time gating 测试。覆盖 `vector_integer`、`vector_compare`、`vector_carry`、`vector_mac`。
- [ ] **RVV permutation 与 mask 清点**：逐项对照 mask、merge、slide、gather、compress、whole-register 指令的编码与行为；补缺项及 source/destination overlap、mask/vstart 测试。覆盖 `vector_integer`。
- [ ] **RVV 浮点与 Zvfhmin 清点**：逐项对照 vector F/D 与强制 `Zvfhmin` 转换/访存指令；核对 SEW、舍入、异常标志、NaN boxing 和 gating，补缺项。覆盖 `vector_float`、`zfhmin`、`rva23_profile`。
- [ ] **RVV 配置和写回策略**：逐类核对 `vtype`/SEW/LMUL、mask、tail、`vstart`、`vl=0`、agnostic/undisturbed 行为；覆盖多 LMUL 和边界条件。覆盖 `vector_state`、`vector_config`、`vector_integer`、`vector_compare`、`vector_carry`、`vector_mac`、`vector_float`。
- [ ] **RVV EEW/EMUL 与 overlap 矩阵**：完成 widening/narrowing、mask overlap、indexed/ordered-indexed、segment、非法 EEW/EMUL 的合法/非法成对覆盖。覆盖 `vector_integer`、`vector_mac`、`vector_memory`。
- [ ] **RVV 访存 fault 与 restart**：核对普通/有序/索引/segment load-store 的跨页 fault、精确 `vstart`、部分完成状态、mask 与非对齐访问；确保失败时只提交规范允许的部分状态。覆盖 `vector_memory`、`zicclsm`、`rva23_profile`。
- [ ] **CSR/counter/system 指令与 gating**：核对强制 CSR/计数器、ECALL/EBREAK/MRET/WFI、扩展依赖和 U-mode 可见性。覆盖 `gating`、`priv`、`envtrap`、`rva23_profile`。
- [ ] **RV64F/D 指令矩阵**：逐条覆盖标量浮点算术、比较、转换、访存、舍入模式和异常标志；单独覆盖 Zfa、Zfhmin 及关闭扩展时的非法编码。覆盖 `software_float`、`zfa`、`zfhmin`、`rva23_profile`。
- [ ] **浮点 profile 语义矩阵**：以 SoftFloat 为执行路径，核对 F/D、Zfa、Zfhmin 的舍入模式、异常标志、NaN/NaN-boxing、边界值和 U-mode 状态使能；补发现的差异。覆盖 `software_float`、`zfa`、`zfhmin`、`vector_float`、`rva23_profile`。
- [ ] **RVA23U64 U-mode integration**：在无 S-mode 的精确 mandatory VM 组合核对 CSR 可见性、异常/中断交付、CBO 权限和 ISA/DTB 声明一致性。覆盖 `rva23_profile`、`cmo`、`dtb_isa`。
- [ ] **Profile 最终验收**：前述功能项和两项 DIEL 验收都完成后，用精确的 RVA23U64 mandatory VM 运行跨扩展集成矩阵；核对标签、ISA/DTB 声明、CSR 与运行时行为一致，并运行完整 unit suite。任何失败回到对应功能项修复。

## DIEL 验收（单独跟进，但属于最终 Profile 完成条件）

- [ ] **Zkt scalar DIEL**：按 [Zkt 审计](zkt-audit.md) 的规范指令列表审查源代码与受支持目标代码，并补适用平台的时延证据。标签、功能测试或单个反汇编样本不能单独证明 DIEL。
- [ ] **Zvkt DIEL**：按 [Zvkt 审计](zvkt-audit.md) 的完整规范指令及操作数列表（含 inactive lanes）审查实现和目标代码，并补适用平台的时延证据。功能验收可先独立完成；最终宣称 RVA23U64 profile 完成仍须满足此项。

## 已验证进展

- Berkeley SoftFloat 由 CMake 构建并用于标量/向量 F/D；无浮点配置的 `rv64i` 不链接 SoftFloat 运行时代码。
- 标量 SoftFloat 的 VM.step 集成测试已扩展并通过 `software_float`：FADD.S/D RNE/RUP 舍入和 NX、sNaN/qNaN、±0、FCVT.S.D/FCVT.D.S、FS-Off trap，以及静态 rm=5/6 和动态 frm=5/6 的 illegal trap；修复了 scalar arithmetic/sqrt/FMA/conversion 以前把保留舍入模式默认为 RNE 的问题，陷阱不提交结果或 flags。MinGW GCC `software_float` 8/8、`zfa` 6/6、`zfhmin` 3/3 通过。F/D 全指令矩阵仍待核对；RVV dynamic frm 还需独立审计。
- RV64A 指令矩阵已通过 MinGW GCC `amo`：补齐保留 funct5/funct3、LR.D 的 rs2 保留字段、A 扩展 gating、AMO.W/LR.W 符号扩展和 D 宽度自然对齐；测试发现并修复 LR 非零 rs2 被接受的问题。
- RV64I 基础整数 ALU 与 W 运算部分已由新建的 `rv64i_alu` VM 测试通过：寄存器/立即数算术、逻辑、比较、移位、W 结果符号扩展和保留移位编码均覆盖；控制流、访存和 CSR/system 仍待核对。
- Zbb 标量指令及 RV64 word forms 已由 `zbb` 定向测试核对，覆盖 ANDN/ORN/XNOR、MIN/MAX、rotate、count/extension/ORC.B/REV8、RV64 W 变体和保留编码；word rotate 新增负结果符号扩展断言。
- Zbs 的 BSET/BCLR/BINV/BEXT register 与 immediate forms、RV64/ RV32 最高位和 register index 截断已由 `zbs` 定向测试核对；扩展关闭和 RV32 超宽立即数保留位均验证非法。
- Zicond 两条指令已通过 `zicond` 定向测试：RV32/RV64 对零与非零条件分别核对 CZERO.EQZ/NEZ，扩展关闭时两条编码均未注册，且寄存器状态不增长。
- Zvbb 指令表与 operand forms 已由 `zvbb` 和 `rva23_profile` 定向测试核对：vandn、vrol/vror、vwsll、vbrev/vbrev8/vrev8、vclz/vctz/vcpop；覆盖 SEW 8–64、mask/vstart/overlap、非法选择器和 V-only gating。Zvkt DIEL 证据仍独立待办。
- Zimop 与 Zcmop 的扩展功能测试已通过 `zimop`/`zcmop`：MOP.R 全 32 selector、MOP.RR 全 8 selector、C.MOP.N 全 8 编码，关闭时非法、启用后 MOP.R 写零且 C.MOP.N 保持状态不变。
- Zawrs、Zihintpause、Zihintntl 定向测试均通过：WRS 保留 active reservation 并拒绝保留字段；PAUSE/NTL 在扩展开关下保持规范提示行为，覆盖普通与压缩 NTL 编码。
- Zic64b cache-block 大小契约由 `cmo` 与 `dtb_isa` 定向测试核对并通过：CBO.ZERO 清零 PA 对齐的完整 64-byte block，设备树声明一致。
- Zicbop non-faulting hint 契约已通过 `zicbop` 与 `rva23_profile`：I/R/W exact encoding、保留编码拒绝、dispatch 无内存/I/O 副作用，U-mode 不可访问地址测试通过。
- Ziccif/Ziccrse/Ziccamoa/Za64rs 契约已通过 `ziccif` 与 `amo`：取指访问与二段 fault、序列化 W/D AMO、受限 LR/SC progress、8-byte reservation set、自然对齐和成功写入失效均有测试证据；MMIO AMO 被拒绝。
- Zicclsm misaligned RAM 契约已通过 `zicclsm` 与 `vector_memory`：scalar 16/32/64-bit unaligned access、跨页访问和 vector segment/index fault restart 有对应覆盖。
- Supm U-mode/MPRV pointer-masking 契约已通过 `supm`：bare/translated address masking、MXR 关闭遮蔽、M-mode fetch 不遮蔽、RV32 不接受 PMLEN=7 及 masked/unmasked fault address 均有真实访存测试。
- Zicbom/Zicboz CBO 语义与 U-mode 权限已通过 `cmo` 和 `rva23_profile`：CBO.ZERO 以 PA 64-byte block 为单位清零，越界失败不部分写入，重叠 reservation 失效，U-mode 权限按 profile CSR 控制。
- U-mode trap delivery 的 ECALL、illegal instruction、instruction/data page fault 已由 `envtrap`、`priv`、`rva23_profile` 覆盖；M-mode `mepc/mtval/mcause` 精确值、MRET 返回点和失败访存不产生部分写入的相关用例均通过。
- Zba 的 RV32/RV64 指令集裁切和全部 8 条 RV64 操作已由 `zba` 定向测试核对：SH1/2/3ADD、ADD.UW、SH1/2/3ADD.UW、SLLI.UW；关闭扩展与 RV32 下全部 RV64 专属编码均不可分派。
- Zcb 当前指令家族和依赖矩阵已通过 MinGW GCC `zcb`：覆盖压缩 byte/half 访存、ZEXT/SEXT/NOT、M 的 C.MUL、Zbb/Zba gating、RV32 裁切，并补了 Q0 保留操作码拒绝测试。
- RV64C 的 Q0/Q1/Q2 整数和 D 压缩指令矩阵已补齐并通过 MinGW GCC `rv64c`：覆盖 ADDI4SPN/ADDIW/LUI/移位/ALU/跳转分支、LW/LD/SW/SD、栈访存、FLD/FSD 与 stack 形式、保留编码和无 D gating。测试发现并修复 ADDI4SPN 零立即数、ADDIW/LWSP/LDSP 零目的寄存器、JR x0 的非法编码处理。
- RV64M 的 13 条指令已补真实 VM 执行覆盖：MUL/MULH/MULHSU/MULHU、DIV/DIVU/REM/REMU 与 RV64 的 MULW/DIVW/DIVUW/REMW/REMUW；测试覆盖乘积高半部、符号、除零和有符号除法溢出，MinGW GCC 定向测试 `m` 通过。
- 本轮补上 V 1.0 的 `vwredsumu.vs`、`vwredsum.vs`，覆盖 SEW 8/16/32、全部合法 LMUL、扩展和回绕、mask、overlap、非法 EEW/组边界/`vstart` 及扩展关闭；单宽 reduction 增加 SEW=16 覆盖，并修正 LMUL>1 时 scalar reduction tail 不应越过单寄存器写入的问题。 浮点单宽和 widening reduction 的非零 `vstart` 非法陷阱现在也会按规范清零并由测试检查。
- 近期已验证的改动还包括 CSR `rd=x0` 读取优化及计数测试、indexed load EEW overlap 修复、M/MPRV/Supm/CBO 精确异常覆盖、Zvkt gather 与算术边界、`vfmv.v.f` 广播、Zfa signaling NaN 标志，以及完整 profile VM 中 U-mode 执行 Zvbb `vbrev.v` 和 `vwredsumu.vs`；`Zvkt` 标签由 profile 编译期断言核对，其 DIEL 证据仍未完成。历史记录见 Git 提交。
- MinGW GCC Release unit suite 最近一次为 48/48 通过，包含新增的 `m`、`rv64c` 目标；`zcb` 定向测试也通过。
- RVV indexed store 跨页 fault/restart 新增有序与无序测试：lane 0 已提交，lane 1 从 0x8FFF 跨到未映射页时报告精确 store fault 并令 `vstart=1`；映射第二页后重放完成。MinGW GCC 下 `vector_memory` 全部 84/84 通过。RVV 访存完整清点仍待完成。
- RV64I 控制流/访存新增 `machine.step()` 覆盖：六种分支的正反向 taken/not-taken 与 signed/unsigned 比较、JAL/JALR 链接和 bit0 清零、LB/LBU/LH/LHU/LW/LWU/LD 符号扩展及 SB/SH/SW/SD 数据宽度；out-of-range LD/SD 精确报告地址/宽度/类型并保持 PC 与目的寄存器状态；FENCE 普通、TSO、保留 fm 和非零 rd/rs1 编码均退休。发现并修复 IALIGN=32 下 taken branch/JAL/JALR 的半字目标未在控制转移指令上陷入、链接寄存器可能先写入的问题；陷阱携带目标地址，`mepc` 保留控制转移指令地址，`mtval` 记录目标，普通取指对齐陷阱仍记录自身 pc。IALIGN=16 接受半字目标，not-taken branch 忽略编码目标。新增 bank 静态 ISA 属性，仅供 `if constexpr` 使用；MinGW GCC `rv64i_alu` 12/12、`gating` 2/2、`rva23_profile` 27/27 通过；已覆盖 RV64I 控制流/访存矩阵、RV32 对 RV64 专属访存/W 编码的拒绝、保留字段、故障副作用和 IALIGN 差异，该清单项已完成。
