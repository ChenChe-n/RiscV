# RVA23U64 工作交接

更新日期：2026-12-27

项目：`D:\mcmod\cvm`

当前状态：**目标持续推进；RVA23U64 尚未完成。**

## 总目标

修改 CVM，逐步补齐 `RVA23U64` profile 的强制功能，并为每项实现添加独立、有效的测试。扩展未启用时维持编译期零运行时开销。标量和向量 F/D 运算使用 Berkeley SoftFloat，避免依赖宿主机原生浮点语义。

范围和完成条件：

- `RVA23U64` 不要求 S-mode；H 扩展不在目标范围内。
- Zifencei、Zvbc 可以额外支持，但不作为 profile 完成门槛。
- 任务只有在实现和对应测试都通过后，才从待办清单移除。
- 最终完成还要通过 `doc/rva23u64-tasks.md` 中的 Zkt、Zvkt DIEL 验收和完整 profile/unit 验收。
- 允许并行分发工作；最多使用 1–4 个子 agent，优先复用已有 agent。并行任务需要划清文件写入范围，避免编码冲突，再统一集成、构建和回归。

## 测试约定

详细规则同步在 `doc/rva23u64-tasks.md`：

- 单个 CTest 项目独立运行时，以约 100 ms–1 s 为耗时目标；这是性能目标，不是超时门槛。
- 不设置会按 elapsed time 杀死测试的 `TIMEOUT`。不要因为测试耗时而终止有效测试。
- 修改后用 `ctest -j` 按可用 CPU 并发跑完整测试套件，优先提高总吞吐；并发套件无需满足单项约 1 秒。
- 测试按功能拆为独立项目。新增测试可以增加项目数，避免把多项长期测试堆在一个 CTest 项目中。
- 单项单独运行明显过慢时，优化工作量或拆分用例，同时保留有效断言。

## 已完成的基础工作

- Berkeley SoftFloat Release 3e 已 vendored，并通过 CMake 接入；上游 commit：`c7108fe3ed4138751b141840b1cc359af0f1d445`。
- 标量及向量 F/D 已使用 SoftFloat；已有并发状态隔离测试。
- 已通过 Windows x64 GCC 14.2 和 Clang 19.1.1 Release 样本检查 no-F/D 构建：SoftFloat 相关定义符号为 0；FP 构建包含相应 SoftFloat 符号。零开销结论目前只限于已检查的样本与 dispatch/寄存器路径。
- 标量浮点、Zfa、Zfhmin、RVV 整数和浮点、CSR/特权状态、CBO、压缩指令、U-mode profile 集成均已有大量边界及精确陷阱回归。
- `doc/rva23u64-tasks.md` 保存待办、测试约定和详细进展；`doc/zkt-audit.md`、`doc/zvkt-audit.md` 保存 DIEL 审计记录。

## 最近验证结果

截至任务文档最新记录：

- GCC Release 完整构建成功；最近一次完整 CTest 为 **55/55 无失败**，其中 3 个 guest 项因环境条件跳过，总耗时约 **0.90 秒**。
- 本轮 `build-rva23-gcc` 因 `csr.hpp` 变更完整 Release 重建 **114/114 成功**；`rva23_profile` 和 `priv` 定向测试各 **1/1 通过**，完整 `ctest -C Release -L unit -j` **48/48 通过**，总耗时 **7.26 秒**。修复无 S-mode 时 `mie/mip` 的 supervisor interrupt 位未硬连零问题，并增加 U-mode 不交付 SSIP 的 profile 回归。
- 随后 `vector_carry` 新增 RV32+V e64,m2 的 `.vx` scalar sign-extension 与 carry/borrow-in 对照用例，GCC Release 定向测试 **1/1 通过**；完整 unit CTest **48/48 通过**，总耗时 **0.66 秒**。没有修改 RVV handler，RVV 整数完整矩阵仍未验收。
- 本轮在 `vector_integer` 发现并修复 `vmv.s.x` 的 prestart 写回：`0 < vstart < vl` 时原 handler 会覆写 element 0，现仅 `vstart==0` 写 element 0。新增回归先失败后通过；GCC Release `vector_integer` 定向测试 **1/1 通过**，完整构建 **116/116** 成功，unit CTest **48/48 通过**，耗时 **10.16 秒**。
- 本轮新增 `vector_integer` 窄化 `.wv` mixed-EEW partial-overlap paired case：`vnsrl.wv`、`vnclipu.wv` 对重叠源组 trap 且状态不变，对 disjoint 源组执行并得到 `0x34`。定向测试 **1/1 通过**；完整 unit CTest **48/48 通过**，耗时 **0.71 秒**。EEW/EMUL 宽矩阵仍未验收。
- 本轮 `priv` 新增六种 IRQ 同时 pending 的优先级清除矩阵，以及 delegated SSIP / MEIP 在 M/S/U 的全局使能与抢占检查。`priv` 定向 CTest **1/1 通过**；完整 unit CTest **48/48 通过**，耗时 **0.65 秒**。未修改 CSR 运行时代码，CSR 宽矩阵仍未验收。
- 本轮修复 RVV `vf_unary1_estimate` 对所有 unary operation 无条件检查 `frm` 的问题：仅 `vfrec7` 编译期检查 reserved `frm` 并进入 rounding wrapper；`vfclass`、`vfrsqrt7` 忽略 reserved `frm`，新增回归验证分类结果、FCSR sticky flags、正常完成状态，且 `vfrec7` 仍精确陷阱。`vector_float` 定向 CTest **1/1 通过**，完整 Release 构建 **116/116 成功**，完整 unit CTest **48/48 通过**，耗时 **5.91 秒**。该窄切片已完成，RVV 浮点/Zvfhmin 宽矩阵仍未验收。
- 本轮为 `vsetvl rs1=x0, rd!=x0` 增加独立 AVL 回归：e8,m1 / VLMAX=16 时写回 `vl=16` 与 `rd=16`，并清除预置的非零 `vstart`。只补测试，运行时逻辑无需改动。`vector_config` 定向 CTest **1/1 通过**；完整 unit CTest **48/48 通过**，耗时 **0.51 秒**。RVV 配置宽矩阵仍未验收。
- 本轮新增 `vfredmin`/`vfredmax` 在 reserved `frm=5` 下保持正常执行和 FCSR 的配对回归，并扩展 RVA23 profile 的 VS Off→Dirty 用例，验证 vector payload 在陷阱后保留且重新启用后可继续参与运算。`vector_float`、`rva23_profile` 定向 CTest **2/2 通过**；完整 unit CTest **48/48 通过**，耗时 **0.56 秒**。未修改运行时代码，RVV 浮点与 profile 宽矩阵仍未验收。
- Linux 现状核对：`tools/console` 的真实 Debian 启动链（OpenSBI→U-Boot→GRUB→kernel→systemd）已在 `doc/roadmap.md` 记录到 `localhost login:`；该 VM 是 RV64GC 系列加 S/U、Sv39 与设备，未启用完整 RVA23U64 扩展。`tests/unit/linuxboot.cpp` 是较早的独立验收，只跑到 U-Boot/内核交接。`doc/performance.md` 记录现有 Linux 配置的页内快路径前后约 **34→50 Mops**、内核到 `/init` 约 **60→37 秒**；这是实现版本优化对比，不是 RV64GC 与 RVA23 的 A/B。完整 RVA23 Linux 登录和对应吞吐尚无证据，不得据此宣称两种配置性能接近或差距很大。
- Linux RVA23 对照进展（2026-12-28）：同一份已用 `e2fsck` 修复并只读复核的 `test-disk.raw` 快照用于 RV64GC/RVA23。RV64GC 到达 `localhost login: root (automatic login)` 的一次实测为 **271.27 秒**。RVA23 初次运行在 libc 的 `vmseq.vx` 编码 `0x6245c557` 触发 illegal instruction；GNU assembler 确认这是合法 `vmseq.vx`。修复 `vmseq.vv/vx`、`vmsne.vv/vx` 的 funct3 dispatch 后，RVA23 已到自动登录提示且未复现 panic。Linux 同时启动 `tty-shell` 和 generator 创建的 `console-getty`，竞争同一 `ttyS0`；shell 命令探测未能确认执行和返回值。RVA23 的一次登录计时脚本超时且日志后续出现重复提示，结果不可靠，因此当前**没有可报告的 RV64GC/RVA23 启动时间差**。完整 profile 与真实终端 I/O 仍待验收。
- 前一轮对更新后的 `software_float` 与 `vector_memory` 定向测试分别 **1/1 通过**；完整 unit CTest **48/48 通过**，耗时 **0.84 秒**。新增 FSGNJ.S/D 保留 `funct3=3` 精确陷阱检查和 `vl=9` 的 VLM/VSM 非整字节边界用例。详细记录见任务文档。
- 近期定向测试覆盖 `zba`、`zbb`/`zbs`、`zcb`、`zfa`、`zfhmin`、`vector_integer`、`vector_compare`、`vector_carry`、`vector_memory`、`vector_float`、`rva23_profile` 等，均有通过记录。
- Clang 19.1.1 Release 的 `zcb`、`software_float`、`vector_float` 有通过记录。
- Zkt/Zvkt 当前只有有限源码和反汇编审查，缺完整目标代码覆盖及适用平台恒定时延证据；不能据此宣称 DIEL 已证明。

精确的逐轮记录和适用范围以 `doc/rva23u64-tasks.md` 为准。不要把不同构建批次的目标计数混为一次结果。

## 尚未完成的验收任务

以下宽项仍保留在任务清单中，不能因已有大量测试而提前删除：

1. RVV 整数指令/编码/gating 完整矩阵。
2. RVV 浮点与 Zvfhmin 完整矩阵、依赖和状态语义。
3. RVV 配置、写回、mask/tail policy、`vstart` 全面核对。
4. EEW/EMUL、widening/narrowing、indexed/segment/mask overlap 成对合法与非法测试。
5. RVV load/store 跨页故障、部分提交、精确 `vstart`、重启完整清点。
6. mandatory CSR、counter、陷阱/中断、system、U-mode 可见性与 gating。
7. RV64F/D 逐指令矩阵，以及 F/D、Zfa、Zfhmin、RVV 的 SoftFloat profile 语义交叉审计。
8. 精确 mandatory VM 组合的 RVA23U64 U-mode 集成矩阵。
9. Zkt scalar 和 Zvkt 的 DIEL 完整验收。
10. 最终完整 profile 矩阵与 unit suite。

## Git 与工作区注意事项

交接时 `D:\mcmod\cvm` 显示分支为 `main...origin/main [ahead 576]`，并存在以下未跟踪内容：

- `Testing/`
- `build-fma-gcc.log`
- `build-softfloat-clang-build.log`
- `build-softfloat-clang-configure.log`
- `rva23-final-build.log`
- `widening-build.log`

这些内容来自既有工作区。继续工作前先检查其用途和内容；不要顺手删除或覆盖。新交接文档应作为独立变更纳入分批提交流程，是否提交由后续恢复工作时按项目习惯处理。

## 恢复工作时的接手步骤

1. 进入 `D:\mcmod\cvm`，查看 `git status --short --branch`、最近提交和未跟踪文件，确认工作区状态。
2. 阅读 `doc/rva23u64-tasks.md` 的待办及最后几条进展，避免重复已完成工作；对照本文件确认目标和测试约定。
3. 检查是否有仍在工作的子 agent；暂停期间创建/分派的 RVV shift/narrowing 与 Zvbb 审查状态此前未确认。恢复时复用现有 agent，并先明确各自文件范围。
4. 从待办中选择可独立验收的功能切片：实现/修复、添加对应独立测试、定向构建和测试、更新任务文档，然后分批提交。
5. 完成一组修改后，跑定向 CTest，再用最大并发跑完整套件；不设置时间杀测。
6. 只在对应功能和测试均通过后移除其待办项。DIEL 目标代码审查和时延证据未满足前，不标记 RVA23U64 最终完成。

## 目标原文

> 修改项目，添加测试和功能模块。保持当前的不启用0开销原则。逐渐补齐 `RVA23U64`。创建任务列表，每完成一项和测试，就从列表去除一项。
>
> 浮点切换为软件浮点，通过 CMake 包含一个高效率的软件浮点库，可以在 GitHub 或互联网搜索库，避免当前使用机器原生浮点的兼容性问题。可以适当通过子 agent 分发任务，加快效率；子 agent 尽量复用，不要每个只处理一次任务就丢弃。
