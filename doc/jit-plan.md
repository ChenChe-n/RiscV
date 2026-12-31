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
- 可 JIT 指令：RV64I 基本整数 ALU/移位/比较、LUI、AUIPC、load/store（走 JIT TLB 快路径）、
  压缩整数 ALU 与整数 load/store、M/Zbb 纯计算 helper（对应扩展在 `Ext...` 中启用时）；
  C.NOP / `C.ADDI x0` 提示规范化为无寄存器读写的块内 no-op（`decode_for` 仅在 `isa::c`
  启用时放行压缩 `jit_able`）；x86-64 原生链分支/跳转见下方 2026-12-29 条款，`fence`
  （`0x0f` funct3=0）与 Zifencei 启用时的 `fence.i` 内联为仅退休计数、留在原生链内继续执行。
  其余（CSR/系统、SFENCE.VMA、WFI/ecall/ebreak、原子、cbo.*、浮点/向量、MMIO、
  跨页/非对齐等）按非 JIT 指令由解释器执行。
- **【2026-12-29 用户新指令取代原 5A】JIT 分支与 JIT 块直接跳转**（支持后端，首版 x86-64；
  不支持的后端保留默认解释器回退）：条件分支（含压缩分支）、`jal`、`jalr`（含 `c.j`/`c.jr`/`c.jalr`）
  编译进 JIT 机器码执行，不再回退解释器；块以控制转移指令作为收尾指令，提供 JIT→JIT 原生直接跳转链。
- **原生跳转版本与重链协议**：
  - 支持原生跳转的块映像偏移 0 起为 **16 字节头**：`[0..8)` 存放该块的 64 位 `link_version`
    （全局单调递增，建块、追加改变布局/槽位搬迁时递增新版本并更新映像；偏移 16 起才是 `prologue_dispatch`，
    块记录 `dispatch_off`）。搬迁或失效释放槽位前必须先把旧槽头版本写 0 并刷新指令缓存，使指向旧槽的
    原生直跳版本校验必失败而不会跳进复用槽的错误代码。
  - 每个原生跳转点在机器码中预留**固定字节长度**的序列，含 **`movabs imm64` 完整 64 位立即数槽**
    （目标运行时 VA、目标块基址 `code.rx`、预期目标 64 位版本、目标主体宿主入口地址），
    原地改写仅写这 4 个 8 字节字段并刷新指令缓存，**绝不改变代码长度或布局**；所有链接初始为未链接态
    （目标块基址槽 = 0）。追加后该块链接偏移随尾部重建更新，原链接重置为未链接态并由下次访问重链。
  - 机器码每次执行原生跳转时依次检查：① 运行时目标 VA 与槽内预期目标 VA 相符（覆盖 `jalr` 动态目标与
    VA 别名变化）；② 目标块基址非 0（目标有 JIT 且已链接）；③ 目标块映像头部实时 64 位版本号等于槽内
    预期版本。三者全过且 R15 链内累计退休数未超 `chain_budget_instructions` 预算时，直接 `jmp`（不用 `call`）
    到目标块主体偏移，共享首轮 `prologue` 保存的 R12–R15 与栈帧、`R15` 连续累计退休数，更新运行时
    `ctx.va_page_base`/`guest_pc`；任一检查不符则记录 `link_src_pa/link_block_id/link_slot_id`、
    `exit_reason=exit_link_miss` 并把下一条目标 `guest_pc` 写出后交 C++，由 C++ 查询目标物理页与 JIT 块
    并**原地重新生成当前跳转点**（目标尚无 JIT 块时先走原冷路径建块/执行保证前进，下轮再链接）。
  - **jalr 次级目标缓存（2026-12-30 合入）**：`jalr` 主槽目标 VA 校验失败时，机器码不再直接退出，而是进入
    同一指令体内嵌的冷路径循环，线性检查 3 个 32 字节表项 `{预期目标 VA, 目标块基址, 预期 64 位块版本,
    目标宿主入口}`（表地址由 RIP 相对 LEA 定位）；任一项 VA/基址/版本有效即把命中宿主放入 R10 并经共享的
    `stop_pc`/链预算尾部跳转，全部未命中才以 `slot_id=0` 退出 `exit_link_miss` 交 C++ 重链。C++ 重链时把
    旧主槽旋转进 `table[0]`、`table[0]→table[1]`、`table[1]→table[2]`（LRU），再把新目标写入主槽；
    `native_link_site` 记录 `cache_table_off/cache_entries` 并随块追加一起平移。该缓存只用于
    `jalr`（含 `C.JR/C.JALR` 解码后的间接跳转），直接 branch/jal 保持原有单/双槽协议。实测 Linux 200M
    link-miss 减少 22.6%、吞吐 +4.9%，800M +3.4%。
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
- JIT translation tags are two independent 64-bit values: a stable context ID
  (SATP mode/root/ASID placeholder plus code/data privilege, SUM, and MXR) and a
  global mapping epoch. Context switches retain resident IDs; a 256-entry exact
  registry evicts by LRU and issues a fresh ID after eviction. `bump_version()`
  remains the compatible global invalidation primitive, while
  `invalidate_translation(jit_sfence_scope)` is the single SFENCE entry. T2
  conservatively bumps the global mapping epoch for every scope. PMP generation,
  mapping changes, and SFENCE therefore make old VA entries fail their full epoch
  tag without an O(N) clear; `reset()` still clears the table.
- helper 调用成功后是否继续块内：仅复杂纯计算 helper 可继续；任何可能修改
  PC/CSR/特权/中断使能/页表的指令按非 JIT 提前退出。故障指令由解释器重新执行交付
  精确陷阱，JIT 计数不含未退休的故障指令。
- 运行时上下文契约（x86-64 load/store 快路径）：
  - `ctx.page_code_flags` 由 `jit_vm` 在构造时保证**非空且覆盖全部 guest RAM 物理页**；
    A 扩展的 LR/SC 预约未解除时发布全 1 数组，强制每次 store 走保守退出并记录
    `store_pa/store_len`，块尾由 `finish_block` 调 `resv().note_store()`；因此 store 快路径
    只做 `flags[ppn]` 字节测试，不再检查数组指针为空或 ppn 越界。
  - `ctx.store_len` 在每次原生入口由 `run_block_common` 清零，只有保守 store 退出路径
    才会把它置为非零并立即退出当前块；数据页续跑路径无需重复清零。
  - 所有写入 `va_table` 的条目都来自 `memory::jit_query_page()`，它拒绝没有宿主页指针的
    页；有效 TLB 条目的 `host_page` 因而保证非空，load/store 命中路径不再单独做空指针分支。
  - x86-64 入口（prologue）把 `ctx.tlb_entries`/`ctx.tlb_version`/`ctx.tlb_mask` 分别常驻在
    callee-save 的 RBX/RBP/R14（每次 C++ 入口重新装载、退出恢复调用者值），load/store 快路径
    直接用寄存器寻址 TLB 表并比较完整 context ID 与 mapping epoch；`va_table::entry` 是 48 字节，
    新增 8 字节 context ID，并保留 `load_ok`/`store_ok` 字节（`insert` 时按权限生成、`clear()` 清零），权限检查由 16 位掩码
    4 条指令缩成单条 `cmp byte [entry+load_ok/store_ok], 0; je`。分支条件第二操作数直接用内存
    操作数比较，压缩分支（C.BEQZ/C.BNEZ）用 `test` 代替清零寄存器比较。
  - Layout impact: the 512-entry VA table adds 4 KiB (40→48 B/entry); the 16K PC
    dispatch slots grow by 256 KiB (32→48 B/slot); each native direct/JALR
    snapshot grows by 8 B (40→48 B). `jit_run_context` appends one 8-byte ID at
    offset 184, preserving earlier offsets. The resident context registry is
    6,192 B (256×24 B plus metadata); plain bare/no-PMP `memory<rv32i>` remains
    72 B. The bounded SFENCE observer state adds one 16-byte shared pointer to
    paged memory; T4's walk-observer bridge adds another 16 bytes. T3 carries
    the original leaf shift through interpreter TLB entries and Sv39 fast slots.
    Generated `va_table::entry` remains 48 bytes; its leaf shifts live in a
    parallel host-only sidecar synchronized on insert, overwrite, invalidation,
    clear, and move. MinGW GNU 14.2 measures
    `sizeof(memory<rv32i, sv32>) == 6,352 B`,
    `sizeof(memory<rv64i, sv39>) == 7,160 B`, and the Sv39 S/U configuration
    at 7,584 B. The protected bare `memory<rv64i, mode_s>` remains 6,688 B.
    A VA-scoped fence matches each cached entry against the VA aligned to that
    entry's original leaf size, invalidating every 4 KiB fragment of the selected
    superpage while retaining other leaves inside the maximum-range window.
    Missing or inconsistent leaf metadata fails closed to a global epoch bump;
    `CTXDIAG sfence_leaf_metadata_fallbacks` counts this case. All-VA scopes do
    not need leaf metadata.
    T4's authoritative PT bitmap uses one byte per physical 4 KiB page;
    per-JIT mirrors reuse the existing page-code flag byte. Tracking is default
    off and is enabled explicitly with `jit.enable_page_table_write_tracking()`
    before the first guest step or page walk. Unknown state is sticky and keeps
    global fences conservative; disabling an active interval also makes it
    unknown, so callers must create a new memory/JIT to re-enable safely.
    `CTXDIAG` reports actual SFENCE translation-version bumps, while T4's
    `page_table_tracking_counters()` reports clean elisions and the causes of
    forced global bumps. Dirty/unknown scoped fallbacks happen before T3's
    scoped observer notification, so both counter snapshots are needed when
    measuring T4.
    Generated load/store paths add context-ID load/check and hash work;
    native links add two full-width tag comparisons. Code-size impact is therefore
    per emitted load/store or native-link site, while the exact emitted byte delta
    depends on backend encoding and link-cache mode.
  - 动态指令混合与宿主寄存器缓存（2026-12-30）：实测 200M Linux 负载中压缩指令约 40.7%，ALU/word 约 57%，
    x15/x14 为最热客户机寄存器（各占 rd/rs1 前列）。x86-64 入口把 guest x15→RSI、x14→RDI（Win64 均为
    callee-saved；SysV 在 math helper 与 TLB retry 调用前后显式保存/恢复 RSI/RDI），prologue 从 x[] 装载、
    所有退出路径写回；`load_guest/store_guest` 与直接 ALU/shift/LUI/分支比较/缓存值存储路径对该两寄存器
    直接使用宿主寄存器操作（如 `addi x15,x15,imm` 直接 `add rsi,imm`），别名冲突的安全情况自动走通用路径。
    实测 800M Linux 负载配对 +1.57%（5/5 胜），200M 基本持平。
  - 翻译热路径（2026-12-30，运行时剖析发现逐条翻译占 20–30%）：emitter 提供 `reserve`，`code_cache::create`
    预留 4096B、`append` 指令/退出桩 emitter 分别预留 2048/512B（消除 std::vector 逐字节扩容的多次堆分配），
    `native_links_` 预留 4 项；`control.hpp` 的跳转补丁列表改为固定数组（控制指令零堆分配）；
    `code_cache::append` 重写为**原地追加**：容量足够时只在旧 `body_end` 写入新指令字节与新退出桩，不再重建并
    复制整个块镜像；超容量时才走原有 `relocate` 协议（先置零版本头并刷新、搬迁后补写新头/新版本/清零新链接槽、
    最后一次 flush），元数据、版本号与 flush 次数语义与旧实现完全一致。实测 Linux 200M 配对 +16.84%
    （10/10 胜，250.3→290.3 Mops）、800M +11.08%（5/5 胜，365.9→408.2 Mops）。
  - 运行时与翻译再优化（2026-12-30 后续，基于 rdtsc 按时与 1ms RIP 采样发现的 C++/翻译瓶颈）：
    * **eager 整段直译**：x86 native 后端在未命中块时一次扫描同页直线指令到首个控制转移（含）/非 JIT 指令之前/页边界/256 条上限，
      用一个 emitter 一次性发射 header+prologue+全部指令体+exit stub，一次分配/拷贝/清零版本头/刷新，并建立全部
      body 偏移与索引；后端拒绝某条后续指令时保留已成功的前缀（不再让整段 fallback）。`jit_diff`/console/生产默认
      eager；单元测试目标用 `CVM_TEST_LAZY_TRANSLATION` 保持旧 lazy 默认并新增显式 eager 用例。实测 200M +6.59%
      （10/10 胜）、800M +4.20%（5/5 胜），fallback 计数与基线完全一致，jit_entries 200M 1.69M→1.28M、800M 6.70M→3.69M。
    * **rawview encoder/scratch 复用**：x86 encoder 内部改为原始增长缓冲 + 零拷贝 `std::span<const uint8_t>` 视图片段，
      仅 `take()` 物化 vector；code_cache 复用 create/instr/stub 三个 scratch emitter（避免每次翻译堆分配/释放），
      实测 200M +1.98%（8/10）、800M +0.44%（4/5）（此前“缓冲后再物化拷贝”的 rawbuf 原型因多一次整块拷贝回退）。
    * **fastdispatch**：`jit_step_slow` 先查已有块 `find_fast` 再决定是否取指/解码；不再在 create/原地 append 后递增
      全局 `code_epoch`（仅块搬迁 rx 变化时递增，避免每翻译一条指令就作废全部 pc_slot）；`resolve_code_page` 合并为
      单次 VA 表探测。实测基本中性（200M -0.33% 均值/+0.90% 中位，800M -0.05%/+0.03%），保留。
    * **tlbquery**：Sv39/Sv32 新增 `jit_phys_of(va, acc)`：命中解释器 `translation_cache` 时直接复核权限并返回
      `e->pa | offset`，未命中才走完整页表遍历填充；`memory::jit_query_page` 的三个查询改走该路径（原实现每次
      JIT TLB 重填做三次完整页表遍历）。实测 Linux 200M 配对中位 +2.51%（9/10 胜，321.0→329.3 Mops）、
      800M +1.61%（4/5 胜，439.1→446.2 Mops）。
    * **JAL funct3 修复**：x86-64 后端原先把 32 位 JAL 的 `inst[14:12]`（属于立即数）误当作 funct3 并要求为 0，
      导致大量 JAL 被后端拒绝：timebreak3 显示 800M 下 70,012 次、200M 下 64,392 次 `create_run` 失败的
      100% 是 JAL（每次失败约 588/626 ticks，外加解释器回退与重新翻译）。现在只对 JALR 要求 funct3=0，
      并新增带非零立即数位 [14:12] 的后端发射与端到端 JAL 回归测试。单独实测：200M 配对 +4.68%（10/10 胜）、
      800M +3.04%（5/5 胜）。
    * **CBO.ZERO 快路径**：CBO.ZERO 写权限与普通 store 相同，改用 `jit_phys_of(va, store)` 复用翻译缓存
      （失败时回退旧 `cmo_translate_sv39` 保留原有 fault 细节）；新增 `write_cmo_zero` 保留 LR/SC 保留集通知与
      JIT 代码写钩子，但不再因普通数据清零而递增翻译/JIT 代数（guest store 语义；页表修改仍要求显式
      SFENCE.VMA）。CMO CLEAN/FLUSH/INVAL 与宿主/设备 `write` 路径不变。单独实测：200M +2.75%（10/10 胜）、
      800M +1.24%（4/5 胜）。
    * **instruction-body cache 未保留**：曾实现 create_run 的 32K 槽直接映射 + 8MiB arena 指令体缓存
      （load/store/AUIPC 按 guest offset 分开键，控制指令排除）；功能测试正确，但配对实测 200M -2.07%
      （3/10 胜）、800M -1.31%（0/5 胜），已回退。
    * **组合收益**（JAL 修复 + CBO.ZERO 快路径，相比 `baa940f` 运行时）：200M 中位 328.08→354.91 Mops
      （配对均值 +7.95%，10/10 胜）；800M 447.64→468.03 Mops（+5.69%，5/5 胜）。全门禁：OFF/ON 单元各
      104（99 pass + 5 配置性 skip）、QEMU 差分 308/308（jit_share 99.95%）、MSVC 10 对象 /W4 /WX 零告警、
      RISC-V 交叉（123/123、31,501/0、143/0）、Release 2 次干净启动到 root shell（103.0s / 99.6s），0 段错误。

## 四、步数/中断/退出

- `jit_step` 执行范围（支持原生链的后端）为从入口块起沿原生 JIT→JIT 链接链执行，受
  `chain_budget_instructions` 链预算（当前为 **512**，2026-12-30 由 256 提升：800M 配对 +2.84%/5 胜 5，200M 中位 +0.95%/6 胜 8，36 项 IRQ/step 测试全过）、非 JIT 指令、错误/陷阱、WFI、链接未命中重链或 `stop_pc` 边界限制返回。
  链预算或 `stop_pc` 边界以 `exit_chain_budget` 返回通用环境，块/链边界照常做中断采样与写失效处理；
  `run_until` 通过上下文 `stop_pc` 由机器码在跳往目标前拦截目标等于停点的跳转，保证精确停在 `stop_pc`。
- 中断/定时器/WFI 检查：标准不要求立即的推迟到块尾/通用环境；WFI 为非 JIT 指令，
  块在它之前退出，由解释器执行 WFI。块被页边界切开，最大中断延迟约一页。
- 专用计数寄存器：每个后端固定一个 64 位宿主物理寄存器，每次进入 JIT 前清零，
  退出桩写出计数到 JIT 上下文供 C++ 读取；统计 JIT 翻译执行并正常退休的指令
  （支持原生链后端上 JIT 内联执行的分支也计入退休计数；仍交解释器回退执行的非 JIT 指令与未退休故障指令不计入
  JIT 计数，但总退休预算按 `last_total_steps()` 含回退退休计算）。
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
