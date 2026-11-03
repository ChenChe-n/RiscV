# cvm 项目长期约定

## 代码风格
- **禁止在 `tools/` 之外直接写位运算**（`& | << >> ~` 用于取字段或拼位域）。取字段一律
  `tools::extract_bits<In, Out, tools::bit_span{a, b}>`，多段拼接 `select_extract_bits`，
  落位 `insert_bits` / `remap_bits`。位段用 `cvm::inst::bits` 或 `cpu::inst::bits`，不写裸位移。
  **例外**：实现指令语义本身的按位运算（`or` 就是 `a | b`）。判据：取编码字段 vs 算结果值。
- **注释精简**：一两行概要。不写散文、不写与 `struct span` 重复的 ASCII 位布局表。
- 中文注释；`///` 用于公开接口，`//` 用于实现细节。
- 格式：`.clang-format`（LLVM 基底，4 空格，`ColumnLimit: 0`，连续赋值对齐）。
- 字面量 `bit_span` 必须写 `tools::bit_span{a, b}`，不能写 `{{a,b}}`（GCC 报 too many initializers）。

## 命名空间
`cvm` 顶层只放组件：`vcpu` / `vram` / `vio` / `vm` + 指令编码 `inst`。其余沉入 `cvm::detail`：
- `detail::isa`（扩展标签）+ `detail::isa_traits`（xlen）
- `detail::reg`（`reg_groups_of` / `empty` / `slot` / `bank` / `xreg32` / `xreg64` / `freg32`）
- `cvm::inst`（`R` / `I` / `S` / `B` / `U` / `J`，`bits`，`detail`）
外部代码只写 `cvm::vcpu<...>` / `cvm::inst::R`，不依赖 detail 里的名字。
**注意**：`namespace cvm` 里的裸 `inst::` 指编码层 `cvm::inst`，指令分派要写 `cpu::inst::`。

## 库的分层
- `tools/`（原 `tools.hpp` 已删）：纯位原语，无指令知识。`core.hpp`（`bit_span` + `width_v` /
  `low_mask` / `span_mask` / `pack_offsets`）、`extract.hpp`、`insert.hpp`、`remap.hpp`、
  `sign_extend.hpp`、聚合入口 `tools.hpp`。
- `inst/`（原 `opcode.hpp` 已删）：`core.hpp` 放 `bits` 与 `field`/`scatter`/`gather`/`place_imm`；
  `<格式>.hpp` 只写 `spans`/`imm_inst`/`imm_value`/`decoded`/`encode`/`decode`，encode 恒为
  scatter + place_imm 两行；`inst.hpp` 聚合。
- `cpu/isa.hpp`：扩展标签（rv32i / rv64i / m / f）+ `isa_traits`（xlen）。
- `cpu/reg/core.hpp`：只拼装（`reg_groups_of` / `empty` / `slot` / `bank`），不认识任何扩展。
- `cpu/reg/<扩展>.hpp`：自定义寄存器结构体 + `reg_groups_of<该扩展>` 特化，基础 ISA 组带 `pc`。
  新增扩展 = 一个文件 + `reg/reg.hpp` 一行 include。扩展无状态就不特化（如 `m.hpp`，占零空间）。
  `zicsr.hpp` = 机器模式 CSR：`machine_csr` 9 个 `uint64_t` 字段（mstatus/misa/mie/mtvec/
  mscratch/mepc/mcause/mtval/mip）+ 按地址 `read`/`write`（switch，未实现返回 false）。
  **不感知 XLEN**：恒存 64 位，截断交给调用方 `static_cast<xreg_t<Regs>>`；WARL 在写入口收敛。
  掩码：`mstatus=0x1888`、`mie/mip=0x888`、`mepc=~1`（bit0 恒 0；IALIGN=16 时 bit1 **可写**）、
  `mtvec` MODE≥2 收敛到 direct。挂上 `isa::zicsr` 后 `vcpu<rv32i>` 132 B → 208 B，热路径零影响。
- `cpu/cpu.hpp`：只放 `vcpu`（xlen 计算、`has<E>`、基础 ISA 校验），公开 `using regs_t` 与
  `static constexpr auto inst_map = cpu::inst::make_inst_map<regs_t, Ext...>()`。
- `trap.hpp`：`trap : std::runtime_error` + `illegal_instruction{inst, pc}` +
  `memory_fault{addr, len, store}`。**全项目错误处理只用异常**，不做返回值模式（用户要求：
  返回值判断影响热路径）。异常只存字段不存格式化串。`std::length_error` 留给宿主侧错误。
- `vram/vram.hpp`：整块连续数组 + memcpy 访存；只有抛异常的 `load<T>`/`store<T>`/`read`/`write`；
  `in_range` 先判 `addr <= size_` 再减，避免回绕；`static_assert` 限小端宿主。
  **分配走按需提交的虚拟内存**（Linux `mmap`+`MAP_NORESERVE`，Windows `VirtualAlloc`）：
  riscv-tests 代码段在 0x8000_0000，`new[]` 的值初始化会 memset 2 GiB 并吃光物理页。
  因此 move-only。
- `vio/vio.hpp`：空类，不做设备/MMIO。
- `vm/vm.hpp`：`vm<Ext...>` 持 `vcpu` + `vram` + `vio`；`step()` =
  `execute(inst_map, regs(), mem_, io_, fetch(mem_, pc()))`。传 `regs()` 而不是 `cpu_`：
  否则 inst 层重新看见 vcpu。另有 `reset()`（清 CPU 保内存）与各访问器；`vm32 = vm<rv32i>`。
  **只提供单步**，批量交给调用方（便于断点与限额）。
- `cvm.hpp`：统一入口，含 trap / vram / vio / cpu / modules{rvs,i} / vm。

## 指令分派（cpu/inst/）
- `core.hpp`：`any = 0xFF` 通配、`inst_info{opcode, funct3, funct7}`、`is_compressed` / `length`
  （判据 `inst[1:0] != 0b11`）、`fetch(const vram&, uint64_t pc)`（先读半字判长度，32 位再整字读）。
- `handler.hpp`：`handler_fn<Regs> = void(*)(Regs&, vram&, vio&, uint32_t)`、`handler` concept、
  `thunk<Regs, Func>`。**签名统一**，首个参数是寄存器组（`bank<Ext...>`，含 x 与 pc）**不是 vcpu**
  ——依赖只能 cpu → inst。用不到的形参不写名字（`-Werror` 下 unused-parameter 直接失败）。
- `registry.hpp`：`entry<Func, Infos...>` + `register_function`（编译期校验编码范围）+
  `bundle` / `merge`。**注册是扁平的**，嵌套表在组装时生成。
- `table.hpp`：`cell{fn, funct7_row, explicit_funct3}` → `by_opcode[32][8]` +
  `by_quadrant[4][8]` + `by_funct7[NFunct7Rows][128]`。32 位 opcode 低两位恒 `0b11`，只按
  `inst[6:2]` 索引；维度写 `NFunct7Rows == 0 ? 1 : NFunct7Rows`（GCC 不允许
  `array<T,0>::operator[]` 出现在常量求值）。**表名即索引维度**，不用 `cmp`/`op32`/`sub`。
- `dispatch.hpp`：`lookup`（constexpr，nullptr 即非法，仅供查询/反汇编）、`execute`
  （返回 void，未注册即 `throw illegal_instruction(inst, regs.pc)`）、`decoder`（`remove_cv_t`
  吸收 `decltype(常量)` 的 const）、`dispatch`、`registered`。**不加 `noexcept`**：异常要穿透。
  `execute` 第二参直接写 `Regs&`，不写 `type_identity_t`——传 `vcpu&` 会推导冲突、编译失败，这是故意的。
- 优先级靠 4 个 pass：`pass = (funct3==any ? 2 : 0) + (funct7==any ? 1 : 0)`，通配只补空缺
  （`explicit_funct3` 标记具体 funct3 已落位）。
- 压缩指令 funct3 在 `inst[15:13]`，32 位在 `inst[14:12]`，别混。移位量：I 型取 `imm[4:0]`，
  R 型取 **rs2 寄存器值的低 5 位**（不是寄存器编号），都用 `extract_bits<..., bit_span{0,5}>`。
- `modules/<扩展>.hpp`：**每个缩展一个文件、自包含**（指令实现 + 该扩展注册表）。
  **命名空间即扩展名**（`rv32i::addi` / `rv64i::addw` / `rv32i_c::addi` / 以后 `m::mul`），
  **导出表名 = `<扩展名>_set`**。
- `modules/skeleton.hpp`：只放跨扩展实现原语（`xlen_of`/`sreg_t`/`shamt_width`/`field_of`/
  `sext_to`/`address_of`/`creg_of`/`exec_*`/`shift_amount`/`cimm` 位段），**一条指令都不放**。
  判据：「属于哪个扩展」→ 扩展文件；「这个手法怎么实现」→ skeleton。
- `modules/zicsr.hpp`：六条 `csrr*`。`csr_addr = bit_span{20,32}` 取无符号地址（**不能走 I::decode**，
  否则 0xF11 变负数）。六个共用一个 `csr_access<write_mode, Immediate>`，别名导出 `zicsr::csrrw`
  等六个名字。地址未实现即 `throw illegal_instruction`；源为 0 时 `csrrs/csrrc` 整条不写。
  **注册必须 `funct7 = any`**（地址占满 inst[31:20]），此时建表走 `slot.fn` 直落、不占 funct7 行。

## 验证要求
**全部测试在 WSL 内执行**（用户明确要求）。Makefile 用 `sed` 把 `$(CURDIR)` 转 `/mnt/<盘符>/...`
（`wslpath` 在 make 展开时会丢）。

**差分测试是唯一验收标准**：`make test` + `make test-clang` 全绿。`test/difftest.cpp` 生成 `.s` →
`riscv64-unknown-elf-gcc` 汇编、`objdump` 取权威编码、`qemu-riscv32/64` 执行 → 逐字段比对。
**不要写 Python 参考模型或自造编码器**（用户要求用真正工程软件）。
双编译器 GCC 14.2 + clang 19.1.7 零告警；clang 额外过 `-Wconversion -Wsign-conversion -Wpedantic`
（WSL 内用 `clang-19` 包 + `update-alternatives` 注册成 `clang++`）。
执行开销：已在 WSL 内就直接 `bash run.sh`（靠 `WSL_DISTRO_NAME` 判断），别再套 `wsl.exe`
（一趟 Windows 往返 0.4 s）；四组 `prepare` 并发，比对按固定顺序输出。4.3 s → 0.7 s。
剩余时间几乎全在编译（模板实例化 + 4 张 constexpr 表），别再动。

**riscv-tests 是第二道验收（`make rvtests`）**：跑上游 `p` 系列（物理地址、单核）。依赖
WSL 内 `qemu-system-misc`、`gdb-multiarch`、仓库副本（默认 `~/tools/riscv-tests`，`RISCV_TESTS` 覆盖）。
- **停靠点统一 `test_end`**：`test/rvtests/env/riscv_test.h` 代码末放 `test_end: j test_end`。
  cvm 看 pc，qemu 用 gdb `break test_end` → `monitor pmemsave [0x8000_0000,+64 KiB)`。
- **定制 env 只动启动/结束骨架**：去掉 PMP/SATP/mtvec/medeleg/mstatus/mret，PASS/FAIL 不再
  `ecall`。测试本体与 `test_macros.h` 全来自上游。
- 判据三档：PASS（两边到 test_end + 内存逐字节同 + TESTNUM=gp=1）/ FAIL / N/A（cvm 抛异常）。
- 基线：**PASS 100 / FAIL 0 / 未实现 50**（rv32ui 42、rv32uc 1、rv64ui 54、rv64uc 1、
  rv32/64zicsr 各 1 全过；um/ua 全 N/A，缺 M / A）。套件内按 `hardware_concurrency` 并发，
  94 s → 11 s（全部 10 组 13 s）。
- **自测用例放 `test/rvtests/isa/<套件>/`**，`Suite::local = true` 时源码根换成它，
  env 与 qemu 链路照旧。qemu-user 见到 M 模式 CSR 直接 SIGILL，所以 CSR 只能走 system 链路。
- `fence.i` 属 Zifencei，`-march=rv32i` 不含它，要加 `_zifencei`。
- **qemu 7.2 不在写入时强制 `mepc[0]=0`**（读回保留），比规范宽松；差分用例里给偶数规避。

**性能基准**：`make bench` / `make bench-clang`。基线（RV32I，GCC `-O2`，WSL，跨时段 ±10%）：
**单步 3.8~3.9 ns ≈ 250~260 Mop/s**；拆段取指 0.9 / 查表 1.5 / handler 指针调用 1.5（直接 1.0），
三段不可相加（有并行重叠）。clang 慢 20~35%，以 GCC 为准。比 qemu `-singlestep` 快 1.5~1.9 倍，
比 TCG JIT 慢 20~40 倍。
`test/bench.cpp` 每个微基准都要过 `keep()` 编译屏障（`asm volatile("" : "+r"(v))`），否则 clang
把 `lookup`/`fence` 整段常量折叠成 0 ns；`fence` 被合并成 `pc += 64`、`const` 函数指针被去虚化
两处失真无法消除。

## 踩过的坑
- **`select_extract_bits` 的 Spans 必须从低位到高位**（`pack_offsets` 让 Spans[0] 落结果 bit0）。
  C 扩展立即数按规范书写顺序（高位在前）填会整段位序反。已踩 `addi4spn`、`lw_sw`；`C.LDSP`
  移位量还多乘了 2。新增时先写「结果第 0 位来自 inst 哪一位」。
- **大对象的 NSDMI 在 GCC 常量求值里不可靠**：`cell` 写 `funct7_row = no_funct7_row`，运行期对、
  constexpr 求值时变 0（被当成"已有子表 0"），具体注册整条丢失。修法：去 NSDMI，建表函数里显式赋初值。
- **类模板内部不能用自身类型建 `static constexpr` 表**（`vcpu` 不完整）。clang 19 用
  `template <class Self = vcpu>` 还会 ICE。正解：签名首参改寄存器组，用基类 `bank` 作键。
- **`vcpu` 公有继承 `bank`**，所以签名写 `type_identity_t<Regs>&` 会让派生类→基类转换悄悄成立。
  inst 层必须直接写 `Regs&`，调用方自己转换（`vm::regs()`）。
- **异常穿透让热函数失去叶子资格**：`step()` 因 EH 表生成 `push/push/sub rsp`（约 7 条），
  `vram::load` 8 → 12 条。这是"一律抛异常"的固定成本，用户已确认接受。
- **`sll`/`srl`/`sra` 曾把 `d.rs2` 当移位量**（那是寄存器编号）。修法 `shift_amount<Cpu>(c, d.rs2)`
  先取值再取低 5 位。教训：用例的操作数要取**非平凡值**，否则写错也测不出。
- **条件分支"贵"贵在立即数解码**：`exec_b` 的 `cond ? target : pc+4` 编译成 `je` + 8 条 B 型
  位拼装，成立时多走 8 条约 2 ns。按 ns/op 直接比成立/不成立会得出相反结论，必须换算成每圈。
- **「funct7 快速路径」测不出收益**（A/B 同机交替 min-of-24 无可分辨差异）：两级查表不在关键路径，
  间接调用目标由 BTB 给出。已回退。想再削只有单层 32K 表（-0.5 ns/条，但表 256 KB）。
- **objdump 注释会伪装成标签**：`<case_0+0x16c>` 出现在行尾，判据是「`<` 是否在行内第一个冒号之前」。
- **差分测试的外部程序是整段连续执行**：内存跨用例累积，本地 vram 建在循环外；分支用例本地只跑
  一条，x1 不参与比对。
- **`-Waddress` 会把可折叠的 `lookup(...) != nullptr` 判为恒真**，测试里应比具体处理器地址。
- 函数指针转 `void*` 不能 `static_cast`；`decltype(常量)` 带 `const`，偏特化要一层 `remove_cv_t`。

## Git 约定
- 作者 `chen-c` <1663914536@qq.com>，仅仓库级 `git config --local`。
- **提交信息固定格式**：`fix: 中文简述`，一行，小写 `fix` + 冒号 + 空格。
- `core.autocrlf = false` + `.gitattributes` 的 `* text=auto eol=lf`。
- `.workbuddy/memory` 入库；构建产物由 `.gitignore` 排除。
