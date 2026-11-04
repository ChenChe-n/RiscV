# cvm 项目长期约定

## 代码风格
- **禁止在 `tools/` 之外写取字段/拼位域的位运算**：一律 `tools::extract_bits<In,Out,tools::bit_span{a,b}>`、
  多段 `select_extract_bits`、落位 `insert_bits`/`remap_bits`。例外是指令语义本身的按位运算
  （`or` 即 `a|b`），判据「取编码字段 vs 算结果值」。字面量必须写 `tools::bit_span{a,b}`
  （`{{a,b}}` 被 GCC 判 too many initializers）。
- 注释精简（一两行）、中文；`///` 公开接口、`//` 实现细节。不写 ASCII 位布局表。
- `.clang-format`：LLVM 基底、4 空格、`ColumnLimit: 0`、连续赋值对齐。
- 全项目错误处理只用异常（用户要求，返回值判断伤热路径）；异常只存字段不存格式化串。

## 命名空间与分层
- `cvm` 顶层只有 `vcpu`/`vram`/`vio`/`vm` + 编码层 `inst`；其余在 `cvm::detail`（`isa` 标签、
  `isa_traits`、`reg` 拼装）。`namespace cvm` 里裸 `inst::` 指编码层，分派要写 `cpu::inst::`。
- `tools/` 纯位原语（core/extract/insert/remap/sign_extend）；`inst/` 的 `core.hpp` 放
  `bits`/`field`/`scatter`/`gather`/`place_imm`，`<格式>.hpp` 只写 spans/imm_inst/imm_value/
  decoded/encode/decode，encode 恒为 scatter + place_imm 两行。
- `cpu/isa.hpp`：标签 rv32i/rv64i/c/m/f/d/zicsr/zifencei/zicntr + `isa_traits`(xlen)。
- `cpu/reg/core.hpp` 只拼装（`reg_groups_of`/`empty`/`slot`/`bank`），不认识扩展；
  `cpu/reg/<扩展>.hpp` = 自定义状态 + `reg_groups_of` 特化，基础 ISA 组带 `pc`。新增扩展 =
  一文件 + `reg/reg.hpp` 一行 include；无状态就不特化（m、c 占零空间）。
- `reg/zicsr.hpp`：`machine_csr` 9 个 uint64（恒 64 位、不感知 XLEN，截断交调用方按地址
  read/write，未实现返回 false；WARL 在写入口收敛：mstatus=0x1888、mie/mip=0x888、
  mepc=~1（IALIGN=16 时 bit1 可写）、mtvec MODE≥2 收敛 direct。
- `reg/f.hpp`：`freg64`（f0–f31 + fcsr，FLEN 恒 64）+ `reg_groups_of<isa::f>`；**D 不引入新状态**
  （与 F 共组，不特化）。`has_freg` 供 zicsr 挂 fflags/frm/fcsr（0x001/0x002/0x003）。
- `reg/zicntr.hpp`：`counters{cycle,instret}` + `reg_groups_of<isa::zicntr>`；
  `counter_read` 只读 0xC00/1/2，RV32 另有 0xC80/1/2 高半部（RV64 返回 false）。
  无 mtime 设备，**time = cycle/8**（虚拟时间，确定性）。`has_counters` 供 zicsr 接链。
- `cpu/cpu.hpp`：`vcpu`（xlen、`has<E>`、`compressed = has<isa::c>`、基础 ISA 校验、
  `d` 依赖 `f` 的 static_assert），公开 `regs_t = detail::reg::bank<Ext...>` 与
  `inst_map = cpu::inst::make_inst_map<regs_t, xlen, Ext...>()`。
- `trap.hpp`：`trap : std::runtime_error` + `illegal_instruction{inst,pc}` +
  `misaligned_fetch{pc}` + `memory_fault{addr,len,store}` +
  `environment_call{type(ecall/ebreak),inst,len,pc}`。
  **所有精确异常抛出前都不改 pc**：故障类带故障指令地址；ECALL/EBREAK/C.EBREAK 抛
  `environment_call` 也不推进，宿主 catch 后自行写 `pc = e.resume_pc()`（= pc + len）。
  库只给恢复点、绝不代写；宿主不写就重放同一条陷入。`tick_counters` 在 execute 之后，
  故陷入指令不计入 instret。理由：与 mepc=异常指令地址一致，宿主才能重放或跳陷向量。
- `vram`：整块连续 + memcpy，只有抛异常的 load/store/read/write；`in_range` 先判 `addr<=size_` 再减；
  按需提交虚拟内存（mmap MAP_NORESERVE / VirtualAlloc，因 riscv-tests 代码段在 0x8000_0000），
  故 move-only。`vio` 空类。
- `vm/vm.hpp`：`vm<Ext...>` = vcpu+vram+vio；`step()` = `execute(inst_map, regs(), mem_, io_,
  fetch<cpu_t::compressed>(mem_, pc()))` + `detail::reg::tick_counters(regs())`
  （提交后才递增，异常穿透不计；未启用 Zicntr 时 `if constexpr` 整段消失）。
  传 `regs()` 不传 `cpu_`。只提供单步（便于断点/限额）。
- `cvm.hpp` 统一入口。

## 指令分派（cpu/inst/）
- `core.hpp`：`any=0xFF`、`inst_info{opcode,funct3,funct7,funct7_mask}`、`is_compressed`
  （`inst[1:0]!=0b11`）、`fetch<HasC>`：无 C 一次整字读且 pc 须 4 对齐；有 C 先读半字判长度、
  pc 须 2 对齐；不对齐抛 `misaligned_fetch`。
- `handler.hpp`：`handler_fn<Regs> = void(*)(Regs&,vram&,vio&,uint32_t)`；首参必须是寄存器组
  `bank` 而非 vcpu（依赖只能 cpu→inst）。不用的形参不写名字（`-Werror`）。
- `registry.hpp` 扁平注册；`table.hpp` 组装：`cell{fn,funct7_row,explicit_funct3}` →
  `by_opcode[32][8]` + `by_quadrant[4][8]`（**按需存在**）+ `by_funct7[NFunct7Rows][128]`，
  `NFunct7Rows==0` 时维度写 1。表名即索引维度；32 位 opcode 只按 inst[6:2] 索引，
  压缩 funct3 在 inst[15:13]、32 位在 inst[14:12]。
- 优先级 4 个 pass：`(funct3==any?2:0)+(funct7==any?1:0)`，通配只补空缺
  （`explicit_funct3` 标记已落位）。
- **`funct7_mask`**（默认 0x7F，靠 NSDMI，core.hpp 有 static_assert 钉住）：融合乘加 rs3 占高
  5 位，只有 fmt[1:0] 属于指令；掩码不满时建表一次填满所有匹配 funct7，查找路径不变。
- 表体积大头是「`funct3=any` + 具体 funct7」为 8 个 funct3 各建一行相同的 1 KB 子表
  （F 的 0x53 组 10 条 = 80 KB）；合并同内容行可省 7/8，**未做**。
- `dispatch.hpp`：`lookup`（constexpr，nullptr 即非法）、`execute`（void，未注册抛异常）、
  `decoder`（`remove_cv_t` 吸收 const）、`registered`。不加 `noexcept`。`execute` 第二参直接写
  `Regs&`，不写 `type_identity_t`（否则 vcpu& 会静默转基类）。**无 C 时 lookup 对 16 位编码
  直接返回 nullptr**，否则 inst[6:2] 会撞上 32 位 opcode 格子。
- `modules/<扩展>.hpp` 自包含（实现 + 注册表），命名空间即扩展名（`rv32i::addi`、
  `rv64i::addw`、`rv32i_c::addi`、`f::fadd_s`、`m::mul`、`rv64m::mulw`、
  `zifencei::fence_i`、`f_c::flw`、`d_c::fld`），表名 `<扩展名>_set`。
- `modules/zifencei.hpp` 只有 FENCE.I（0x0F/funct3=1）；**FENCE（funct3=0）仍属 I**。
  含 fence.i 用例的测试表必须显式挂 `isa::zifencei`（difftest 六张表、rvtests 八种 IsaKind）。
- 压缩浮点访存：`inst.hpp` 声明 `compressed_f_set<Xlen>`/`compressed_d_set<Xlen>`，
  f.hpp/d.hpp 特化 32/64，`merged_set` 只在 `has_c` 时按 F/D 启用情况 concat。
  **别把压缩规则塞进 `inst_set_of<f>`**，否则只启用 F 会让建表误判 `has_compressed`。
  实现是 `f::fp::compressed_memory<Bits,Store,Q0>`（Q0=3 位字段 / SP=5 位字段 + x2），
  D 只换 Bits。RV32 的 F 占 Q0/3、7 与 Q2/3、7；RV64 这些格子是 C.LD/C.SD/C.LDSP/C.SDSP，
  故 F 的 RV64 压缩表为空；D 的 Q0/1、5 与 Q2/1、5 两种 XLEN 都有。
- `modules/m.hpp`：`m_set`(8 条) + `rv64m_set`(5 条 *W)，`inst_set_for<isa::m,64>` 特化
  concat 两表（按 Xlen 挑表，同 `isa::c`）。**不用 `__int128`**：RV64 高位拆 32 位半字累加，
  MULH/MULHSU 在无符号高位上按补码权重扣负数贡献；除零与 MIN÷-1 必须先判（C++ 是 UB）；
  *W 复用 `exec_rw` 只算低 32 位再 `sext_to`。注册 0x33/0x3B、funct7=0x01。
- `modules/skeleton.hpp` 只放跨扩展原语（xlen_of/sreg_t/shamt_width/field_of/sext_to/
  address_of/exec_*/shift_amount/...），**一条指令都不放**；C 编码位段在独立 `modules/c.hpp`。
  `cimm::ldsp`（C.LDSP/C.FLDSP 共用）= `{{5,7},{12,13},{2,5}} <<3`，结果 bit0 来自 inst[5]；
  **不是** C.LWSP 位段 <<2（旧实现只在 offset ≤ 32 碰巧对）。
  判据「属于哪个扩展」→ 扩展文件；「这个手法怎么实现」→ skeleton。
- `rv64i.hpp` 只留 18 条 RV64 独有实现，其余 `using rv32i::xxx` / `using rv32i_c::xxx`
  （差异由 xlen 与 `if constexpr` 在实例化时决定）。`d.hpp` 同理，全是 `f::fp::*<64>` 的别名。
  `modules/f.hpp` 的 `namespace f::fp` 是两种格式共用的模板族（value/binop/sqrt_op/fused/
  sign_op/min_max/compare/classify/to_int/from_int/convert/move/memory/with_round/cast_to/fix_nan）。
- `modules/zicsr.hpp`：六条 csrr* 共用一个 `csr_access`；`csr_addr=bit_span{20,32}` 取无符号
  （**不能走 I::decode**，0xF11 会变负数）；注册必须 `funct7=any`（地址占满 inst[31:20]）。
  `csr_read` 链 = machine_csr → `has_counters` 的只读计数器 → `has_freg` 的 fflags/frm/fcsr；
  `csr_write` 不动计数器，故写只读地址一律抛非法指令。
- 移位量：I 型取 imm[4:0]，R 型取 **rs2 寄存器值的低 5 位**（不是编号）。

## 编译期裁切（零开销）
- `isa::c` 独立标签、不引入状态。`inst_set_for<Isa,Xlen>` 把 c 映射到 `compressed_set<Xlen>`
  （32/64 两版，因 c.jal 与 c.addiw 编码重叠）；未特化即编译失败。
- `make_table` 按规则是否含压缩 opcode 推出 `has_c`：`table<Regs,N,HasC>` 继承
  `quadrant_table<Regs,HasC>`，无 C 时是空基类经 EBO 不占空间，建表也不填 by_quadrant。
  `vcpu::compressed`、表的 `has_compressed`、`fetch<HasC>`、`lookup` 四处同源。
- 实测：无 C 表恰好小 512 B；反汇编 `step` 取指只剩一条 `mov`（有 C 是 movzwl+mov）；
  `fetch<false>` 与裸 32 位读同速。Zicsr/F/D 的寄存器状态靠 `reg_groups_of` 特化，未启用即不存在。
- `test/gating.cpp` 固化断言（结构 + 行为：16 位非法、pc 对齐、csrrw/mul/fence.i 非法或正常、
  C 浮点压缩按 C+F/D 组合注册、Zicntr 计数/只读/隔离/reset），已接入 `make test`/`test-clang`；
  `difftest.cpp` 另有 14 条编译期 static_assert。
- `isa::zifencei` 零状态、只多一条已注册编码（表大小不变）；`isa::zicntr` 给 vcpu +16 B，
  启用后每步多两次 64 位自增（约 +0.1 ns），**未启用**才是零开销。
- `isa::m` 零状态：未启用时 8 条编码全非法；启用后 vcpu 不变，表**每注册一条 +1 KB
  funct7 行**（rv32 +8 KB、rv64 +13 KB）。`bench-isa` 上 rv32im 3.301 vs rv32i 3.310 ns，
  即「只涨表、不涨寄存器、不涨单步」。

## 多 CPU / A 扩展准备
- 库内**没有任何可变全局或静态数据成员**：`inst_map` 是 `static constexpr` 只读表，
  `vcpu` 无实例成员，状态全在 `bank`；handler 签名 `(Regs&,vram&,vio&,inst)` 显式传全部状态。
  双 hart 共享一份 vram、各自一份 regs_t，交错 100 轮与双线程各 2000 轮均验证不串
  （`test/multihart.cpp`，已接 `make test`/`test-clang`）。
- 唯一的隐式全局是**宿主线程级 fenv/MXCSR**。`with_round_fenv` 原来在 rm=RNE 时跳过
  `fesetround`（`saved` 直接写 `FE_TONEAREST`），宿主残留 RUP 会让 `fcvt.s.w` 结果错；
  已改成 `saved=fegetround()` 真值 + `round_guard`/`mxcsr_guard` RAII（异常穿透也还原）。
- 多 hart 还差三处结构改造：`vm` 只有单份 `cpu_` 且 `step()` 无 hart 参数（`vram` 按值
  持有，但同一 vm 内多 hart 天然共享，不必改所有权）；`handler_fn` 没有 hart 身份；
  `vram::load/store` 是裸 memcpy 非原子。A 的 per-hart reservation 可放
  `reg_groups_of<isa::a>`，跨 hart 写监视挂 `vio`/`vram`，**不用改 handler 签名**。
- A 编码：opcode 0x2F，funct5 在 inst[31:27]、aq/rl 在 [26:25]，注册须
  `funct7_mask=0x7C` + `funct7=funct5<<2`，否则 aq/rl 变体会漏注册。

## RVGC 差距（Zifencei / C 浮点压缩 / Zicntr 补齐后）
- G = I M A F D + Zicsr + Zifencei，RV64GC = G + C。I/M/F/D/Zicsr/Zifencei/Zicntr、
  C 的整数与浮点压缩访存均已实现并差分验收；**原版 riscv-tests 的 i/m/f/d/c 32/64
  全部跑通**（PASS 165）。**非特权指令主集只差 A**（11 条 AMO +
  LR/SC，riscv-tests 剩 29 个未实现全是它）；`ecall`/`ebreak`（含 C.EBREAK）已按精确异常
  交给宿主处理，不再只是推 pc。
- 完整 GC 还缺整套特权架构：mret/sret/wfi/sfence.vma、M/S/U 级、陷入与异常委托、
  mtvec 跳转、mcause/mtval 自动填写、MMU/PMP、定时器中断；CSR 只有 9 个 M 模式 +
  3 个 fcsr 视图 + Zicntr 计数器，缺 S/U、Zicbo、mhartid 等。fence/fence.i 都是 no-op，
  上多 hart + A 后需要真实内存屏障。

## 验证
- **全部测试在 WSL 内**（用户要求）。Makefile 用 sed 把 `$(CURDIR)` 转 `/mnt/<盘符>/...`。
- **差分是唯一验收**：`make test` = `difftest`(233 条：51/28/62/35/22/35，rv64c 含 64/504
  大偏移) + `fptest`(169 条：60/4/60/37/4/4，后四组含 rv32fc/rv32fdc/rv64fdc 压缩访存)
  + `gating` + `multihart` + `envtrap`（陷入契约）；`make test-clang` 同理。
  GCC 14.2 + clang 19.1.7 零告警（clang 加 `-Wconversion -Wsign-conversion -Wpedantic`）。
  `difftest` 的 ecall/ebreak 用例 `skip_qemu`，宿主 catch `environment_call` 后按 resume_pc 推进。
  `difftest.cpp` 生成 .s → riscv64-unknown-elf-gcc 汇编、objdump 取权威编码、qemu 执行 → 逐字段比对。
  `fptest.cpp` 整段跑完再比结果区（每例 8 B 结果 + 4 B fflags）；FCase 的 `in_d`/`out_d` 选
  flw/fld、`int_in`/`int_out` 走 x5/a0、`nf` 源数、`frm` 测 dyn。**操作数按槽宽（xlen64?8:4）步进**。
  压缩访存走独立 `gen_asm_c`：每例 512 B 槽、偏移取到 124/252/248/504，`inst` 字段可含多行，
  逐行缩进后拼进汇编；用 objdump 确认生成的是 2 字节编码（别名显示省略 `c.` 前缀）。
  **不要写 Python 参考模型或自造编码器**。
- 已在 WSL 内就直接 `bash run.sh`（判 `WSL_DISTRO_NAME`），六组 prepare 并发；剩余时间几乎全在编译。
- **riscv-tests（`make rvtests`）**：上游 p 系列，依赖 qemu-system-misc/gdb-multiarch/仓库副本
  （默认 `~/tools/riscv-tests`，`RISCV_TESTS` 覆盖）。统一停靠 `test_end`（cvm 看 pc、qemu 用 gdb
  `break test_end` + `monitor pmemsave [0x8000_0000,+64 KiB)`）；定制 env 只动启动/结束骨架。
  判据 PASS/FAIL/N/A（cvm 抛异常）。**基线 PASS 165 / FAIL 0 / 未实现 29**（只剩 A；
  历史 100/0/50 → M 后 121/0/29 → F/D 官方套件接入后 165/0/29）。
  官方 i/m/f/d/c 的 32/64 全覆盖：rv32ui 42、rv32uc 1、rv32um 8、rv32uf 11、rv32ud 10、
  rv64ui 54、rv64uc 1、rv64um 13、rv64uf 11、rv64ud 12，加自测 zicsr 2；
  A 的 rv32ua 10 / rv64ua 19 全 N/A。
  **F/D 套件的三个前提**：①定制 env 必须保留上游 `RVTEST_FP_ENABLE`（`csrs mstatus` 置 FS
  + `csrwi fcsr,0`），qemu 复位 FS=0 会让首条浮点指令陷入、gdb 永远断不到 `test_end`；
  ②`IsaKind` 要同时挂 `isa::f`/`isa::d` + `isa::zicsr` + `isa::zifencei`（init 与宏里的
  `fsflags` 都是 CSR 指令）；③march 写 `rv32ifd_zicsr_zifencei` 等，**别写成 `rv32ifdc`**——
  末尾的 `c` 是压缩扩展，会让汇编器生成 16 位指令而 cvm 表没启用 C，全表 N/A。
  `rv32ud/move.S` 是上游自带 TODO（用了仅 RV64 的 `fmv.d.x`/`fmv.x.d`），RV32 汇编不过，
  `Suite::skip` 显式跳过并在标题注明。套件内按 `hardware_concurrency` 并发 94s→11s。
  自测用例放 `test/rvtests/isa/<套件>/`（`Suite::local`）。
  所有 `IsaKind` 都挂 `isa::zifencei`（march 带 `_zifencei`）；
  `run_cvm` 绕开 `vm::step`，循环里要手动 `tick_counters(regs)` 与 step 语义一致。
  qemu 7.2 不强制 `mepc[0]=0`（比规范宽松）。

## 性能基线
- `make bench`：RV32I GCC -O2 单步 **3.8~4.2 ns ≈ 240~260 Mop/s**（跨时段 ±10%，WSL 重启/负载
  会漂移 20%，同机重复三次可分辨）；拆段取指 0.9 / 查表 1.5 / handler 1.5（不可相加）。
  clang 慢 20~35%；比 qemu `-singlestep` 快 1.5~1.9 倍，比 TCG JIT 慢 20~40 倍。
- `test/bench.cpp` 每个微基准都要过 `keep()` 编译屏障，否则 clang 把 lookup/fence 折叠成 0 ns。
- `make bench-isa`（`test/isabench.cpp`）：17 种 ISA 配置（含 rv32im/rv64im/rv32imfdc_zicsr、
  rv32i_zif_zicntr、rv32i_zifencei、rv32gc_zicntr）跑同一段 10 条/圈 ALU 程序，
  3 遍×2 轮、正反序交错取最小（单遍连续测会有 10%+ 抖动，别直接下结论）。结论：
  **zicsr/f/d 与 XLEN 对热路径零开销**——无 C 的 7 个配置都在 3.44~3.55 ns（±3%），
  尽管表从 18 KB 涨到 270 KB、vcpu 从 132 B 涨到 472 B；**启用 C 是唯一有代价的开关**
  （rv32ic 3.95、rv64ic 4.20 ns，+0.4~0.7 ns）：`fetch<true>` 每步先读半字判长度，
  完整 step 里形成 load→branch→load 依赖链；单独量 fetch 只差 0.15 ns，因微基准里那条
  分支被优化得更干净。体积印证裁切：+c 恰好 +512 B 且 vcpu 不变，+d 表翻倍但寄存器 0 B。
  绝对值比 `make bench` 快约 10%（框架、取最小次数、代码布局不同），**只能表内横比**。
  新一轮同表：rv32i 3.492 / rv32i_zifencei 3.485（一条表项零开销、表仍是 18432 B）、
  rv32i_zif_zicntr 3.400（vcpu 152 B，噪声内）、rv32gc_zicntr 3.892 vs
  rv32imfdc_zicsr 3.746（+0.15 ns，即启用 Zicntr 后每步两次自增的代价）。
- `make bench-fp`（`test/fpbench.cpp`）：浮点算术 **15.7~16.4 ns ≈ 62 Mop/s**（整数 1/4）；
  flw/fsw 3.6、fmv.x.w 1.3、fld 1.8、fcvt.*.from.int 85 ns。
  历史 fenv 版 68~70 ns / 14.5 Mop/s：`feclearexcept` 单条 68 ns（glibc x86 走 x87
  fnstenv/fldenv）、fetestexcept 11、fesetround 10、fegetround 0；**所有算术指令耗时相同**是定位线索。
  现 `with_round` 在 x86（`__SSE2__`，可 `-DCVM_NO_MXCSR` 关）直取 MXCSR：只动 6 个标志位与
  RC(bit13-14)，掩码/DAZ/FTZ 保留，标志干净且舍入不变时连写都不做；反汇编确认 addss 落在
  ldmxcsr 与 stmxcsr 之间。`fcvt.*.from.int` 仍走 `with_round_x87`（long double→目标格式是
  x87 fstp，只改 MXCSR 会让 rup/rdn 失效）。剩余 ~14 ns 是「每步读标志」的地板；
  完全不碰 fenv 上限 5.56 ns / 180 Mop/s，故 **200 Mop/s 在保持 fflags 语义下不可达**。
- 「只在 MXCSR 脏时才 ldmxcsr」是基准陷阱（真实浮点几乎每步置 NX）；靠硬件累积标志会被
  fix_nan/min_max/残差里的 `ucomiss` 污染（qNaN 置 IE）。
- 手写浮点编码：`funct5` 要左移 2 位才是 funct7（FMUL=0x08、FDIV=0x0C，不是 0x10/0x18），
  错了会静默落到 fsgnj.s 或直接非法。
- `make bench-flags`（`test/flagbench.sh` + `.cpp`）：16 组编译参数横比
  （`-O0/O1/O2/O3/Os/Ofast`、`-march=native`、`-mtune=native`、`-flto`、`-no-pie`、
  `-fno-inline`、clang O2/O3）；先全编译再 3 遍正反序取最小。
  **只有「是否内联」是数量级开关**：gcc -O2 3.28 / -O1 3.31 / -O3 3.19 / -Ofast 3.18 /
  -march 3.15 / -flto 3.12 ns（3~5% 排序不稳定，同批二进制重测 5 次会换序 = 代码布局噪声）；
  -O0 117.9、-Os 8.33、-O2 -fno-inline 45.1 ns。
  `-O2 -fno-align-*` 掉到 3.51（布局约占 8%）；给 -Os 补 `-finline-functions` 或对齐选项
  都救不回（8.40 / 8.75），是常量传播/内联 pass 层面差异，不是单一开关。
  **clang 慢 11~20%**（clang-O2 3.96 vs gcc-O2 3.28；clang-O3-march 3.50 差距最小）。
  浮点 14.6~16.3 ns 几乎不动（~14 ns 是 MXCSR 地板），只有 -Ofast 快 8%，但**实证破坏
  正确性**：fptest 挂 60+ 条（fflags 恒 0、NaN 变 0xFFC00000、RMM 平局失效）。
  取指微基准 0.25 / 0.52 ns 是 1 / 2 周期布局二值跳变，不随 -O 级别单调；最小循环体
  -O2/-O3 汇编一致，别拿它单独下结论。建议正确性测试与基准都用 -O2，禁用 -Os/-Ofast。

## 踩过的坑
- **官方 F/D 套件暴露的 4 个浮点语义 bug**（自建 fptest 157 条全没覆盖，说明差分用例
  不能替代官方套件）：
  ①`cast_to` 对 NaN 曾按符号返回 min/max，规范是**一律 max**（负 NaN 也要 0x7fffffff），
  只有 -inf 才给 min → rv32uf/fcvt_w test 42；
  ②`FCVT.WU.*` 在 RV64 必须把 32 位结果**符号扩展**到 XLEN（用 `sext_to<Regs>`），
  零扩展只在 RV32 碰巧对 → rv64uf/fcvt_w test 19（宏里 `lw a3` 本身会符号扩展）；
  ③跨格式 `FCVT.S.D/FCVT.D.S` **不传播 NaN 载荷**，输入 NaN 一律给目标格式的规范 NaN，
  `fix_nan` 的「qNaN 输入放行载荷」只对同格式算术成立 → rv64ud/fcvt test 12；
  ④`FSGNJ/SGNJN/SGNJX` 直接 `bits_of` 取低位是错的，**两个操作数都要走 `V::load`**
  吃单精度 NaN-box 检查（高位非全 1 → 规范 NaN，连符号位也取规范 NaN 的），
  否则未装箱的 D 值会被当成普通 float → rv64ud/move test 40、50。
  `FMV.X.S/FMV.X.D` 反过来必须保持位搬移语义，不能做 box 检查。
- `select_extract_bits` 的 Spans **必须低位到高位**（结果 bit0 来自 Spans[0]）；C 立即数按规范
  书写顺序填会整段位序反。新增时先写「结果第 0 位来自 inst 哪一位」。Spans 不能有重叠位
  （旧 `cimm::fldsp` 就重叠了 inst[4:3]）。**C.LDSP/C.FLDSP 的位段靠 objdump 反推**：
  `{{5,7},{12,13},{2,5}} <<3`；小 offset 用例会让错误位段「假绿」，必须测 64/504。
- 大对象 NSDMI 在 GCC 常量求值里不可靠（`cell.funct7_row` 变 0 → 具体注册整条丢失）；
  建表函数里显式赋初值。
- 类模板内部不能用自身类型建 `static constexpr` 表（vcpu 不完整，clang 19 用默认模板参数还 ICE）；
  正解是签名首参改寄存器组、用基类 `bank` 作键。
- `vcpu` 公有继承 `bank`，故 `type_identity_t<Regs>&` 会让派生→基类转换悄悄成立；inst 层写 `Regs&`。
- 异常穿透让热函数失去叶子资格（`step()` 多约 7 条 push/sub rsp）；用户已确认接受。
- `sll`/`srl`/`sra` 曾把 `d.rs2` 当移位量（那是编号）。**用例操作数要取非平凡值**，否则写错测不出。
- 浮点夹具按「读取宽度」步进是错的：`.data` 按槽宽排，RV64 单精度要 8 字节步进 + flw 读低 4 字节；
  原来 f11 恒读到 0，退化输入让 50 条「全过」是假绿。
- x86 生成的 NaN 带符号位（`inf−inf`/`0/0`/`sqrt(−x)` → 0xFFC0_0000），RISC-V 只认规范
  0x7FC0_0000，须显式换（`fix_nan`：无 NaN 输入或任一 sNaN → 规范 NaN；安静 NaN 输入放行载荷）。
- FEQ 是安静比较，FLT/FLE 是信号比较（后者对 qNaN 也置 nv）；fmin/fmax 的 ±0 定序判据是
  `max != signbit(a)`。
- **RMM（rm=4）靠「RNE + 平局修正」**：宿主无此模式，只在 `rm==rm_rmm` 时另算精确残差
  （加减 2Sum、乘除/开方一次 fma、融合乘加两积两和），`|e|==ulp/2` 才取两候选里绝对值大的
  （RNE 取偶，可能同一个）；子正规区间半 ulp 不可表示，仍按 RNE。灵敏度验证：把 `rm_rmm`
  临时改成 9，三套各炸 6 条。
- 平局用例构造：f32 `2.5ulp = 0x34A0_0000`，f64 `2.5ulp = 0x3CC4_0000_0000_0000`；
  除法/开方构造不出精确平局（商要 25 位有效位），只走一遍分支。
- 条件分支「贵」贵在 B 型立即数解码（`je` + 8 条位拼装），比 ns/op 要换算成每圈。
- 「funct7 快速路径」测不出收益（两级查表不在关键路径，间接调用目标由 BTB 给出），已回退；
  想再削只有单层 32K 表（-0.5 ns/条，但 256 KB）。
- objdump 注释会伪装标签（`<case_0+0x16c>`），判据「`<` 在行内第一个冒号之前」；
  `-Waddress` 会把可折叠的 `lookup(...)!=nullptr` 判为恒真，测试里比具体处理器地址，
  或用运行时 `reinterpret_cast<std::uintptr_t>(lookup(...)) != 0` helper；
  函数指针转 `void*` 不能 `static_cast`；`decltype(常量)` 带 const，偏特化要 `remove_cv_t`。
  单步冒烟里别把指令和测试数据写在同一地址（后者会覆盖前者），基址寄存器指到别处即可。
- 差分测试的外部程序整段连续执行，内存跨用例累积，本地 vram 建在循环外。

## Git 约定
- 作者 `chen-c` <1663914536@qq.com>，仅仓库级 `git config --local`。
- 提交信息一行中文简述，前缀 `fix:` 或 `feat:`。
- `core.autocrlf = false` + `.gitattributes` 的 `* text=auto eol=lf`；新文件若在工作区是 CRLF，
  提交后用 `rm -f <f> && git checkout -- <f>` 刷成 LF，避免下次 `git add` 的 warning。
- `.workbuddy/memory` 入库；构建产物由 `.gitignore` 排除。
