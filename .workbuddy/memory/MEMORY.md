# cvm 项目长期约定

## 铁律
- **位运算只在 `tools/`**：取字段/拼位域一律 `extract_bits<In,Out,tools::bit_span{a,b}>`、
  `select_extract_bits`、`insert_bits`/`remap_bits`；例外是指令语义自身的按位运算（`or` 即 `a|b`），
  判据「取编码字段 vs 算结果值」。字面量写 `tools::bit_span{a,b}`（`{{a,b}}` 被 GCC 判 too many initializers）。
- 注释精简（一两行）、中文；`///` 公开接口、`//` 实现细节；不写 ASCII 位布局表。
  `.clang-format`：LLVM 基底、4 空格、`ColumnLimit: 0`。
- 错误处理只用异常（返回值判断伤热路径）；异常只存字段不存格式化串。
- **全部测试在 WSL 内**（用户要求）；Makefile 用 sed 把 `$(CURDIR)` 转 `/mnt/<盘符>/...`。
- **差分是唯一验收**，不要写 Python 参考模型或自造编码器；测试与基准都用 `-O2`，
  禁用 `-Os`/`-Ofast`（`-Ofast` 实测破坏 fflags 语义，fptest 挂 60+ 条）。
- Git：作者 `chen-c` <1663914536@qq.com>（仅 `git config --local`）；提交信息一行中文，
  前缀 `fix:`/`feat:`；`core.autocrlf=false` + `* text=auto eol=lf`，CRLF 新文件提交后
  `rm -f <f> && git checkout -- <f>` 刷成 LF；`.workbuddy/memory` 入库，构建产物忽略。

## 架构
- `cvm` 顶层只有 `vcpu`/`vram`/`vio`/`vm` + 编码层 `inst`；其余在 `cvm::detail`
  （`isa` 标签、`isa_traits`、`reg` 拼装）。`namespace cvm` 里裸 `inst::` 是编码层，分派写 `cpu::inst::`。
- `tools/` 纯位原语；`inst/core.hpp` 放 `bits`/`field`/`scatter`/`gather`/`place_imm`，
  `<格式>.hpp` 只写 spans/imm_inst/imm_value/decoded/encode/decode，encode 恒两行。
- `cpu/reg/core.hpp` 只拼装（`reg_groups_of`/`empty`/`slot`/`bank`），不认识扩展；
  `cpu/reg/<扩展>.hpp` = 状态 + 特化，基础 ISA 组带 `pc`。新增扩展 = 一文件 + `reg/reg.hpp` 一行 include；
  无状态就不特化（m、c 占零空间）。`vcpu` 公有继承 `bank`。
- `reg/zicsr.hpp`：`machine_csr` 9 个 uint64（恒 64 位、不感知 XLEN，截断交调用方），按地址
  read/write、未实现返回 false；WARL 在写入口收敛（mstatus=0x1888、mie/mip=0x888、
  mepc=~1、mtvec MODE≥2 收敛 direct）。`reg/f.hpp`：`freg64`（f0–f31 + fcsr，FLEN 恒 64），
  **D 不引入新状态**；`has_freg` 供 zicsr 挂 fflags/frm/fcsr（0x001/2/3）。
- `trap.hpp`：`trap : runtime_error` + `illegal_instruction`/`misaligned_fetch`/`memory_fault`/
  `environment_call`。**精确异常抛出前都不改 pc**；ECALL/EBREAK 也不推进，宿主 catch 后自行写
  `pc = e.resume_pc()`，库绝不代写（不写就重放）。
- `vram` 整块连续 + memcpy，越界抛 `memory_fault`；`in_range` 先判 `addr<=size_` 再减；
  mmap MAP_NORESERVE / VirtualAlloc 按需提交（代码段在 0x8000_0000），故 move-only。
  `vio` 是机器级共享状态（目前只有 A 的写监视表，见下）。
- `vm/vm.hpp`：`step()` = `tick_cycle` → `execute(inst_map, regs(), mem_, io_, fetch<compressed>(...))`
  → `tick_instret`；只提供单步。`cvm.hpp` 统一入口。

## Zicntr（三个计数器互不相干）
- `reg/zicntr.hpp` 的 `counters{cycle,instret,epoch,time_base,time_frozen}`，per-hart，无可变全局。
- **CYCLE = 模拟周期数**：`step()` 在取指前 `tick_cycle`，一次 step 一个周期，
  **异常/陷入穿透时时钟照走**；故 `rdcycle` 读到含当前周期的计数。
- **INSTRET = 成功退休指令数**：只在 `execute` 正常返回后 `tick_instret`，陷入指令不计。
  理想 CPI=1 且无异常时两者相等是正确结果，但绝不再是同一个动作；每次陷入拉开 1 的差。
- `counters::advance_cycles(n)` 供宿主注入访存等待/陷入惩罚等额外周期，不影响 INSTRET。
- **TIME = 真实时间**：复位时取 `steady_clock` 纪元 + 64 位 `time_base`，按 1 MHz 恒定频率
  整数换算（`time_now()`），与执行速度解耦；`time_frozen=true` 时恒为基值，供可重放差分。
  宿主可在复位后注入 `time_base` 对齐 RTC。
- `counter_read` 读 0xC00/1/2，RV32 另有 0xC80/1/2 高半部，RV64 上 *h 保留（返回 false）；
  `has_counters` 接进 `csr_read` 链，`csr_write` 不认这些地址（写即非法）。
- 未启用 Zicntr 时两处 tick 由 `if constexpr` 整段消失；启用后每步两条 64 位自增（约 +0.03~0.15 ns）。
- 测试：`gating.cpp` 覆盖异常三类（非法/不对齐/访存越界）+ 连续陷入 + `advance_cycles` +
  RV32 *h + RV64 完整 64 位 TIME + hart 隔离 + reset；`envtrap.cpp` 覆盖 ecall 后的解耦。

## 指令分派（cpu/inst/）
- `core.hpp`：`any=0xFF`、`inst_info{opcode,funct3,funct7,funct7_mask}`、`is_compressed`
  （inst[1:0]!=0b11）、`fetch<HasC>`：无 C 一次整字读且 pc 须 4 对齐；有 C 先读半字判长度、
  pc 须 2 对齐；不对齐抛 `misaligned_fetch`。
- `handler_fn<Regs> = void(*)(Regs&,vram&,vio&,uint32_t)`；首参必须是 `bank` 而非 vcpu
  （依赖只能 cpu→inst）。不用的形参不写名字（`-Werror`）。`execute` 第二参直接写 `Regs&`，
  不写 `type_identity_t`（否则派生→基类转换悄悄成立）。
- `table.hpp`：`cell{fn,funct7_row,explicit_funct3}` → `by_opcode[32][8]` +
  `by_quadrant[4][8]`（按需存在）+ `by_funct7[NFunct7Rows][128]`。32 位 opcode 只按
  inst[6:2] 索引；压缩 funct3 在 inst[15:13]、32 位在 inst[14:12]。优先级 4 个 pass：
  `(funct3==any?2:0)+(funct7==any?1:0)`，通配只补空缺。
- `funct7_mask`（默认 0x7F，NSDMI + static_assert 钉住）：FMADD 的 rs3 占高 5 位；
  掩码不满时建表填满所有匹配 funct7，查找路径不变。表体积大头是「funct3=any + 具体 funct7」
  为 8 个 funct3 各建一行 1 KB 子表，合并同内容行可省 7/8，**未做**。
- `dispatch.hpp`：`lookup`（constexpr，nullptr 即非法）、`execute`、`decoder`（`remove_cv_t`）、
  `registered`；不加 `noexcept`。**无 C 时 lookup 对 16 位编码直接返回 nullptr**，
  否则会撞上 32 位 opcode 格子。
- `modules/<扩展>.hpp` 自包含（实现 + 注册表），命名空间即扩展名，表名 `<扩展名>_set`。
  `skeleton.hpp` 只放跨扩展原语、**一条指令都不放**；C 编码位段在独立 `modules/c.hpp`。
  判据「属于哪个扩展」→ 扩展文件，「这个手法怎么实现」→ skeleton。
- `zifencei.hpp` 只有 FENCE.I（0x0F/funct3=1），**FENCE 仍属 I**；含 fence.i 的用例表必须
  显式挂 `isa::zifencei`。`m.hpp` 不用 `__int128`（RV64 高位拆 32 位半字累加），
  除零与 MIN÷-1 必须先判（C++ 是 UB），`inst_set_for<isa::m,64>` 按 Xlen concat 两表。
- 压缩浮点访存：`compressed_f_set<Xlen>`/`compressed_d_set<Xlen>` 只在 `has_c` 且启用 F/D 时并入
  `merged_set`，**别塞进 `inst_set_of<f>`**；实现是 `f::fp::compressed_memory<Bits,Store,Q0>`。
  RV64 的 Q0/3、7 与 Q2/3、7 被 C.LD/C.SD/C.LDSP/C.SDSP 占用，故 F 的 RV64 压缩表为空，
  D 两种 XLEN 都有。`cimm::ldsp` = `{{5,7},{12,13},{2,5}} <<3`，**不是** C.LWSP 位段 <<2。
- `zicsr.hpp`：六条 csrr* 共用一个 `csr_access`；`csr_addr=bit_span{20,32}` 取无符号
  （**不能走 I::decode**，0xF11 会变负数）；注册必须 `funct7=any`。`csr_read` 链 =
  machine_csr → `has_counters` → `has_freg`；`csr_write` 不动计数器。
- 移位量：I 型取 imm[4:0]，R 型取 **rs2 寄存器值的低 5 位**（不是编号）。

## 编译期裁切
- `isa::c` 零状态，`inst_set_for<Isa,Xlen>` 把 c 映射到 `compressed_set<Xlen>`（32/64 两版）；
  `make_table` 按规则是否含压缩 opcode 推出 `has_c`，`table` 继承 `quadrant_table<Regs,HasC>`，
  无 C 时 EBO 不占空间；`vcpu::compressed`、表 `has_compressed`、`fetch<HasC>`、`lookup` 四处同源。
- 实测：无 C 表恰好小 512 B；`fetch<false>` 与裸 32 位读同速。Zicsr/F/D 靠 `reg_groups_of`
  特化，未启用即不存在；`zifencei` 零状态表大小不变；`m` 零状态但每注册一条 +1 KB funct7 行。
- `test/gating.cpp` 固化结构 + 行为断言；`difftest.cpp` 另有 14 条编译期 static_assert。

## 多 hart（真并行，已实现）
- 库内**没有任何可变全局或静态数据成员**：`inst_map` 是 `static constexpr` 只读表，`vcpu` 无实例成员，
  状态全在 `bank`；handler 显式传全部状态。隐式全局只有宿主线程级 fenv/MXCSR
  （`with_round_fenv` 取 `fegetround()` 真值 + RAII）与宿主只读 `steady_clock`（TIME 时钟源）。
- `basic_vm<Harts, Ext...>`（`vm<Ext...>` = `basic_vm<1, Ext...>`）= `std::array<cpu_t,Harts>`
  + 一份 vram + 一份 vio；`step(h)`/`regs(h)`/`pc(h)`，无参版本默认 hart 0。
  **`step(h)` 是唯一线程安全的入口**，绕开它直接 `execute`（rvtests 为控计数）只能单线程用。
  Harts==1 时停靠检查是 `if constexpr` 整段消失，`std::array<cpu_t,1>` 与裸成员同尺寸。
- 构造时给每个 hart 分配 `resv.slot = i`、把 TIME 纪元统一到同一时刻（否则 rdtime 差几微秒）。
  `reset()` 顺带清 `resv()` 与 `excl()`；不得与运行中的 hart 并发。
- 宿主停止某 hart **必须**调 `halt_hart(h)`（重启 `wake_hart`）：独占区把「已停」当作停靠，
  否则别人进区会一直等一个再也不会出现的指令边界。`set_concurrent(false)` 供一线程内轮转，
  默认 `Harts>1` 即真并行。

## 独占区与数据面（真并行）
- `vio/exclusive.hpp` 的 `exclusive_region`：ticket 排队 + 每 hart 一个停靠位。
  `step(h)` 顶部只做一次 acquire 读（`free()`），有人占才进 `gate()`；慢路径全 seq_cst——
  「我停了」与「有人要停」是一对 store-load 交叉，弱序会双双漏看。宽限期 = 其它 hart 都停在
  指令边界，这一条同时关掉了 `note_store` 的 `live_` 窗口，不需要 epoch/RCU。
- LR/SC 在独占区里跑（`a::region` RAII，异常穿透也放行），SC 的「读计数 + 写内存」因此原子；
  **AMO 不进区**，直接 `atomic_ref` 的 fetch_*/CAS——锁密集的客户机不会退化成串行。
- aq/rl → `atomic_thread_fence(acquire/release)`；`fence`/`fence.i` → `acq_rel` 屏障
  （x86 上全是纯编译器屏障，零指令）。
- `vram::load/store`：`access_ok` 把「越界 + 自然对齐」合成一次无分支计算
  （`(addr & (len-1)) | ((size_-addr-len)>>63)`），热路径一个分支；对齐走
  `atomic_ref(relaxed)`（x86 一条 mov），未对齐退回 memcpy 按非原子处理（规范允许）。
  取指走 `load_aligned<T>`（fetch 已保证对齐），少一个分支。`read/write/bytes` 是宿主视图，
  不得与运行中的 hart 并发。

## A 扩展（已实现）
- 状态：`reg/a.hpp` 的 `reservation{block, epoch, valid, slot}` 放 `reg_groups_of<isa::a>`，
  slot 由 `basic_vm` 按 hart 编号分配（手工搭 regs 的宿主须自己配，否则只会互相顶掉槽）。
- 共享：`vio/reservation.hpp` 的 `reservation_monitor`——每 hart 一个槽（块基址 + 写事件计数）、
  `live_` 位掩码做门控。保留集 = 含寻址字的 **8 字节自然对齐块**（严于规范的「含全部字节」），
  计数是事件数故 ABA 也抓得到；无哈希 → 块外写绝不伪失败。
- 写路径：所有客户机写走 `store_mem<Regs>(mem, io, ...)`，`has_a` 时先
  `if (!resv().idle()) resv().note_store(...)`。**`note_write`/`store_mem` 必须
  `[[gnu::always_inline]] inline`、`note_store` 必须 `CVM_NOINLINE`**：钩子一旦整体内联进 handler，
  sw/fsw/c.sw 就失去叶子资格（写密度实测钩子 +0.8~1.2 ns/步；这个组合 +0.3）。
- 注册：opcode 0x2F，**funct7=any**（aq/rl 因此不参与匹配），funct3 分宽度（2=.W、3=.D，
  .D 只在 `inst_set_for<isa::a,64>` 注册）→ 22 条只占 2 格、**0 个 funct7 子表行**。
  SC 无论成败都清零 valid 并 disarm。
- 对齐：LR/SC/AMO 强制自然对齐，抛 `misaligned_access`；普通 load/store 仍处理未对齐。

## RVGC 差距
- **非特权主集已齐**（I/M/F/D/C/A + Zicsr/Zifencei/Zicntr），riscv-tests p 系列 194/0/0；
  ecall/ebreak 按精确异常交给宿主。完整 GC 还缺整套特权架构：mret/sret/wfi/sfence.vma、
  M/S/U、陷入委托、mtvec 跳转、mcause/mtval、MMU/PMP、定时器中断；CSR 只有 9 个 M 模式 +
  3 个 fcsr 视图 + Zicntr。fence/fence.i 已落成 `acq_rel` 屏障（SMP 前提已满足）。

## 验证
- `make test` = `difftest`(233) + `fptest`(169) + `gating` + `amo` + `multihart`(含真并行) + `envtrap`；
  `make test-clang` 同理。GCC 14.2 / clang 19.1.7 零告警（clang 加
  `-Wconversion -Wsign-conversion -Wpedantic`）。`difftest` 生成 .s → 交叉汇编、objdump 取权威
  编码、qemu 执行 → 逐字段比对；`fptest` 整段跑完再比结果区（8 B 结果 + 4 B fflags），
  操作数按槽宽（xlen64?8:4）步进；压缩访存走独立 `gen_asm_c`（objdump 确认 2 字节编码）。
  ecall/ebreak 用例 `skip_qemu`，宿主 catch 后按 resume_pc 推进。
- **riscv-tests（`make rvtests`）**：上游 p 系列，默认 `~/tools/riscv-tests`（`RISCV_TESTS` 覆盖），
  依赖 qemu-system-misc/gdb-multiarch。统一停靠 `test_end`（cvm 看 pc、qemu 用 gdb 断点 +
  `pmemsave [0x8000_0000,+64 KiB)`）；定制 env 只动启动/结束骨架。
  **基线 PASS 194 / FAIL 0 / 未实现 0**。F/D 三前提：①保留上游 `RVTEST_FP_ENABLE`
  （qemu 复位 FS=0 会卡死）；②IsaKind 同时挂 f/d + zicsr + zifencei；③march 写
  `rv32ifd_zicsr_zifencei`，**别写 `rv32ifdc`**。`rv32ud/move.S` 上游 TODO，用 `Suite::skip`。
  `run_cvm` 绕开 `vm::step`，循环里手动 `tick_cycle` → `execute` → `tick_instret`。

## 性能基线
- `make bench`：RV32I GCC -O2 单步 **3.8~4.2 ns ≈ 240~260 Mop/s**（跨时段漂移 ±10~20%，
  同机重复三次才可分辨）；clang 慢 20~35%。每个微基准都要过 `keep()` 编译屏障。
- `make bench-isa`（18 配置）：**zicsr/f/d/A 与 XLEN 对热路径零开销**，无 C 的 7 个配置都在
  3.3~3.5 ns，尽管表 18 KB→270 KB、vcpu 132 B→472 B；**启用 C 是唯一有代价的开关**
  （+0.4~0.7 ns，`fetch<true>` 的 load→branch→load 依赖链）。绝对值只能表内横比。
  另有写密度程序（8 store + 计数 + 回跳）专量 A 的钩子：**+0.3 ns/步**（只有这个差值是可信的，
  它的绝对值在 3.3~5.0 ns 之间随构建漂移 ±1.5 ns——全是 execute 的循环对齐噪声，
  跨构建比绝对值没有意义）。
- `make bench-fp`：浮点算术 **15.7~16.4 ns ≈ 62 Mop/s**；现用 MXCSR 直取（`__SSE2__`，
  `-DCVM_NO_MXCSR` 可关），`fcvt.*.from.int` 仍走 x87。剩余 ~14 ns 是「每步读标志」地板；
  不碰 fflags 上限 180 Mop/s，故 **200 Mop/s 在保持 fflags 语义下不可达**。
- `make bench-flags`（16 组）：**只有「是否内联」是数量级开关**（-O0 117.9、-Os 8.33、
  -fno-inline 45.1 ns）；-O1/O2/O3/-march/-flto 差 3~5% = 代码布局噪声。

## 踩过的坑
- 官方 F/D 套件暴露 4 个 fptest 没测出的浮点 bug（差分不能替代官方套件）：NaN 转整数一律 max、
  RV64 `FCVT.WU.*` 要 `sext_to`、跨格式转换要传播 NaN 载荷、`FSGNJ*` 两操作数都要 NaN-box 检查；
  `FMV.X.*` 反之必须纯位搬移。x86 NaN 带符号位，须 `fix_nan` 换成 0x7FC0_0000；
  FEQ 安静比较、FLT/FLE 信号比较；RMM 靠「RNE + 平局残差修正」。
- `select_extract_bits` 的 Spans **必须低位到高位**、不能重叠；C.LDSP 位段靠 objdump 反推，
  小 offset 用例会让错误位段「假绿」。大对象 NSDMI 在 GCC 常量求值不可靠，建表要显式赋初值。
- `sll`/`srl`/`sra` 取 rs2 **值**而非编号；差分夹具按「读取宽度」步进是错的（RV64 单精度
  要 8 字节步进 + flw 读低 4 字节）。objdump 注释会伪装标签；`-Waddress` 把可折叠的
  `lookup(...)!=nullptr` 判恒真，测试要转 `uintptr_t`；`decltype(常量)` 带 const，要 `remove_cv_t`。
- 异常穿透让热函数失去叶子资格（step 多约 7 条 push/sub rsp），用户已确认接受。

## 外部基准（CoreMark 接入要点）
- WSL 的 `riscv64-unknown-elf-gcc 12.2.0` **没有 newlib**（缺 crt0.o/-lc/-lgloss），但 libgcc
  multilib 齐全。故必须 freestanding：`PORT_DIR=barebones`（自带 ee_printf）、自写 crt0.S + link.ld、
  `-nostdlib -nostartfiles -lgcc -mno-relax -fno-builtin -ffreestanding`。
  **`-mno-relax` 是硬要求**：crt0 不初始化 gp，gp 相对寻址会静默读错地址。
- `cvm` 没有 MMIO（vio 只有 A 的监视表、vram 纯内存），输出走约定内存缓冲；计时用 `rdcycle`
  （须挂 zicsr+zicntr 且必须走 `vm::step()`，否则 ticks 恒 0）；退出用 ecall 抛
  `environment_call`。内核 `include/` 无需改动，只新增 `test/coremark/` + 宿主驱动 + Makefile 目标。
- 客户机时间用 `rdcycle`/虚拟主频 → 确定性的 CoreMark/MHz（无异常程序里 CYCLE==INSTRET）；
  衡量模拟器快慢必须报宿主墙钟 steps/s、ns/step。`rdtime` 是真实时钟、跨次不可复现，
  性能横比别用它。固定 `-DITERATIONS=N` 并注明非合规分数。
- 裸机 core_portme 要实现 `barebones_clock()`、`portable_init()`、`uart_send_char()` 三处 `#error`；
  RV64 必须把 `ee_ptr_int` 改成 `uintptr_t`。
