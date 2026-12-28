# 多后端 JIT 定稿规格（2026-12-28）

用户已确认全部决策（1A–33A，例外 3C、27B、31C，其中 15A 随 12A 不适用）。
本文件是可执行规格；实现目录为 `include/cvm2/jit/`。公共层按控制/功能拆分：
`control/`、`cache/`、`memory/`、`backend/`、`frontend/riscv/`；宿主后端在
`jit/arch/<arch>/`（至少 `x86-64`、`riscv`），后端指令族发射序列再按
`arch/<arch>/translate/<族>.hpp` 分文件。目录与并行编写约定见 `doc/jit-modules.md`。

## 一、块/缓存/入口

- 缓存规范键：**客户机物理页 PPN + 页内偏移**；同物理页多个 VA 别名共享块。
  入口时传入运行时 guest VA 基准，AUIPC/出口 PC 用运行时 VA 计算。
- 每块带入口查找表：`guest 指令起始字节偏移 -> 宿主代码偏移`，分支目标落在块内
  任意指令起点可 O(1) 进入。
- 块从解释器执行的第一条未缓存指令地址创建；块内普通指令连续内联，无逐指令跳转；
  块只在单个 4K 页内（跨 VA 页/PA 页/页表不连续一律切开），页面边界与分支处结束。
- 未命中时：若前一条指令已在 JIT 块中且不是分支，把该块尾部陷阱替换为
  “新指令+陷阱”；否则新建块。非 JIT 指令：块在它之前结束退出，解释器执行该指令；
  下一条未缓存指令新建块。
- 可 JIT 指令（首版）：RV64I 基本整数 ALU/移位/比较、LUI、AUIPC、load/store
  （走 JIT TLB 快路径）。复杂纯计算（乘除、Zba/Zbb/Zbs/Zicond 等）后续可经
  helper 调用后继续块内；其余（分支/跳转、CSR/系统、fence、WFI/ecall/ebreak、
  原子、浮点/向量、MMIO、跨页/非对齐等）按非 JIT 指令由解释器执行。
- 分支/跳转（jal/jalr/条件分支/压缩跳转）全部由解释器执行；块在分支前结束，
  taken/not-taken 都经通用调度器查块或新建块；不保留 JIT→JIT 直接分支路径。

## 二、写失效

- 判断依据：被写物理地址字节范围与已翻译指令范围相交；相交则失效**覆盖相交范围
  的整个 JIT 块**（删除全部入口、代码槽回空闲表）。仅同页数据区被写、不与任何块
  指令范围相交时不失效。
- 当前执行块内 store 写到自身指令范围：写完后**立即提前退出当前块**。
- 写失败/未实际写（权限、页故障、失败 SC、部分失败）不触发。
- 触发源：JIT 内联 fast-path store、C++ helper store、MMIO/设备写、DMA/设备写 RAM、
  宿主 mem.write/write_phys/map_borrowed/测试装载器；JIT 写自己的 RW 代码内存除外。
- 失效只清 JIT 代码块缓存及入口，不清 VA→PA 表（映射/权限变更由 SATP/SFENCE.VMA
  等负责）。

## 三、JIT TLB 与内存访问

- JIT 内维护独立 VA→PA 表；C++ refill 通过现有内存子系统权威翻译/权限/PMP 检查
  填表。TLB 失效时默认**立即退出 JIT** 交解释器/调度器（12A）；后续可加 refill 后
  继续的优化选项。
- TLB 条目校验：版本号、VPN、有效位、R/W/X、U/S/SUM/MXR、PMP、普通可直访 RAM
  （非 MMIO/设备）、宿主页指针非空；命中至少重查版本号与权限位。
- SATP 写、SFENCE.VMA、特权/SUM/MXR/PMP 变化由解释器处理并统一递增 JIT TLB 版本。
- helper 调用成功后是否继续块内：仅复杂纯计算 helper 可继续；任何可能修改
  PC/CSR/特权/中断使能/页表的指令按非 JIT 提前退出。故障指令由解释器重新执行交付
  精确陷阱，JIT 计数不含未退休的故障指令。

## 四、步数/中断/退出

- `jit_step` 执行范围为 1 条指令到当前连续 JIT 块尾；中断、错误、主动进入解释器、
  WFI 等提前返回。
- 中断/定时器/WFI 检查：标准不要求立即的推迟到块尾/通用环境；WFI 为非 JIT 指令，
  块在它之前退出，由解释器执行 WFI。块被页边界切开，最大中断延迟约一页。
- 专用计数寄存器：每个后端固定一个 64 位宿主物理寄存器，每次进入 JIT 前清零，
  退出桩写出计数到 JIT 上下文供 C++ 读取；只统计 JIT 翻译执行并正常退休的普通
  指令（分支解释执行不计、非 JIT 回退不计、未退休故障指令不计）。
- `jit_step` 返回值仍为 `trap_ptr`（正常空/异常返回）；本次执行步数经 `jit_vm`
  成员/输出读取，并同步 `debug.stats.steps`。
- `debug::run_until` 的 `stop_pc`/`max_steps`/逐指令 visit 只在块边界/退出后检查。
- `jit_vm<Backend, Ext...>` 内部持有/包装 `vm<Ext...>`，提供与 vm 一致的
  `regs()/mem()/io()/pc()/waiting()/reset()/debug()` 访问器；`jit_step` 为成员函数
  并提供自由函数别名；`debug::run_until` 支持 `jit_vm`。
- 分配失败（OOM/VA 预留失败）：该块回退解释器，清该页 JIT 缓存，记录诊断计数，
  不抛异常。

## 五、代码段分配与搬迁

- 每个大小类（64B 起 ×2：64/128/256/512/1024/2048/4096/8192…无上限）各自独立
  双映射（RW/RX 别名）虚拟段，预留例如 1TiB 虚拟地址、按宿主页懒提交；用 bump
  指针 + 空闲槽列表管理；一类段满时追加新段。段基址页对齐，槽位按类大小自然对齐。
- 扩容：追加指令前容量不足则升到下一大小类分配新槽、复制机器码、追加新指令+陷阱、
  更新块基址与入口表，旧槽立即回空闲表。
- **无重定位**：后端生成的宿主机器码必须位置无关——helper 调用/退出陷阱/外部引用
  经固定寄存器中的表或绝对间接跳转，块内仅有随块一起移动的相对局部标签；搬迁只做
  分配新地址+复制指令。
- 平台内存/指令缓存刷新由 `jit_code_memory` 注入接口实现；OS 实现放宿主绑定，
  `include/cvm2/jit/` 不含 OS 头。

## 六、多后端与验收

- 公共层 `include/cvm2/jit/` 按功能拆分：`control/` 放运行时上下文/执行控制，
  `cache/` 放分配器/双映射接口/块与入口表/失效，`memory/` 放独立 JIT VA→PA 表与
  内存查询，`frontend/riscv/` 放宿主无关客户机解码。
- 后端 `jit/arch/<arch>/`：只提供汇编编码器、ABI traits（参数/callee-saved/栈对齐/
  影子空间）、固定寄存器映射、helper 调用序列、出口/陷阱桩、指令缓存刷新；公共层
  不含任何架构指令编码。指令→宿主序列按族分文件（如 x86-64 的
  `translate/alu.hpp`、`shift.hpp`、`upper.hpp`），由不同子代理并行编写。
- `arch/x86-64`：必须同时覆盖 **Windows x64 MinGW GCC、Clang、MSVC 与 Linux SysV x64**
  （27B）。
- `arch/riscv`：RV64GC Linux 宿主为目标；当前环境用交叉编译 + `qemu-riscv64`
  用户态宿主自测并记录已验证范围（28A）。
- 正确性：**给大部分现有测试加编译宏入口**（31C）：当编译环境传入 JIT 宏时，测试
  通过公共别名/入口改用 `jit_vm` 运行，其余仍用解释器；同时为新实现补每条指令/每种
  失效/搬迁/回退路径的 JIT 专用测试与解释器/QEMU 逐项差分。
- 性能口径（按用户最新指令修订，优先级最高）：核心目标是 JIT 在**实际 Linux 负载**
  （Linux 启动负载）上达到 **500 Mops**，不以玩具单元测试或微基准达标代替。
  流程门槛：在实测 JIT 吞吐达到 **≥100 Mops** 且**快于同负载解释器**之前，禁止运行
  长时间完整系统启动流程；Linux 启动在达标后用于正确性验证与最终性能验收（日常迭代
  用短时有界 Linux 启动负载段测 Mops，快速且不跑长流程）。另保留整数循环微基准对照、
  16MiB gzip/xz/sha256、精简源 apt 与 QEMU 对照数据及冷/热分解。

## 七、里程碑

- M0：公共骨架（code_memory 接口、分配器/arenas、VA 表、backend concept、
  frontend/riscv 目录、jit_vm 包装与回退解释器、平台绑定 Windows/POSIX、单测、
  JIT 测试宏入口）。
- M1：x86-64 编码器/ABI/最小 RV64I 直译（整数/LUI/AUIPC/load-store helper/TLB），
  块创建/追加/入口表，解释器差分测试。
- M2：JIT TLB 快路径、写失效回调、搬迁移交、跨页/分支/非 JIT 规则、Windows/POSIX
  x64 双 ABI 验证。
- M3：Linux JIT console 目标、FILEIN/FILEOUT、网络/apt、JIT 测试宏覆盖大部分测试。
- M4：RISC-V 宿主机后端（同一 concept）+ 交叉编译/qemu-riscv64 自测。
- M5：性能优化、全量回归、文档与日志归档。
