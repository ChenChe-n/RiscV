# cvm 项目长期约定

## 代码风格
- **禁止在 `tools/` 之外直接写位运算**（`& | << >> ~` 用于取字段或拼位域）。
  取字段一律 `tools::extract_bits<In, Out, bit_span{a, b}>`，
  多段拼接 `tools::select_extract_bits`，落位 `insert_bits` / `remap_bits`。
  位段用 `cvm::inst::bits`（opcode/rd/funct3/rs1/rs2/funct7）或 `cpu::inst::bits`
  （quadrant/opcode/compressed_funct3），不写裸数字位移。
  **唯一例外**：实现指令语义本身的按位运算（`or` 就是 `a | b`、`sll` 就是 `a << b`），
  这类没有替代品，保留直写。判断标准：是"取指令编码里的字段"还是"算结果值"。
- **注释精简**：只写概要，一到两行。详细行为靠代码本身表达，不写散文式说明、
  不写与 `struct span` 重复的 ASCII 位布局表、不写"参数顺序"之类的复述。
  每行注释都应有独立信息量。
- 中文注释；Doxygen `///` 用于公开接口，实现细节用 `//`。
- 格式：`.clang-format`（LLVM 基底，4 空格，`ColumnLimit: 0`，连续赋值对齐）。
- 字面量 `bit_span` 必须写 `tools::bit_span{a, b}`，不能用 `{{a,b}, ...}`（GCC 报
  too many initializers，clang 宽容）。

## 命名空间约定
`cvm` 顶层**只放组件**：`vcpu` / `vram` / `vio` / `vm`，以及指令编码 `inst`。其余沉入 `cvm::detail`：
- `cvm::detail::isa`（标签）+ `cvm::detail::isa_traits`（xlen）
- `cvm::detail::reg`（`reg_groups_of` / `empty` / `slot` / `bank` / `xreg32` / `xreg64` / `freg32`）
- `cvm::inst`（`R` / `I` / `S` / `B` / `U` / `J`，`bits`，`detail`）
外部代码只应写 `cvm::vcpu<...>` / `cvm::inst::R`，不依赖 detail 里的名字。

## 库的分层
- `tools/` 目录（原 `tools.hpp` 已删除）：纯位操作原语，不含任何指令知识。
  - `tools/core.hpp`：`bit_span` + `detail`（`width_v` / `no_bool` / `low_mask` /
    `span_mask` / `pack_offsets`）。
  - `tools/extract.hpp`：`extract_bits` / `select_extract_bits`。
  - `tools/insert.hpp`：`insert_bits` / `select_insert_bits`。
  - `tools/remap.hpp`：`remap_bits`（成对位段搬运，写入版 + 取值版），依赖 extract + insert。
  - `tools/sign_extend.hpp`：`sign_extend`。
  - `tools/tools.hpp`：聚合入口（`inst/core.hpp` 只包含这一个）。
- `inst/` 目录（原 `opcode.hpp` 已删除）：
- `inst/core.hpp`：公共部分——`bits`（六种格式共用的 opcode/rd/funct3/rs1/rs2/funct7 位段）
  与 `detail` 助手 `field` / `scatter` / `gather` / `place_imm` / `simm<W>`。
- `inst/<格式>.hpp`：`r/i/s/b/u/j` 各一文件，只写该格式的 `spans`、`imm_inst` / `imm_value`、
  `decoded`、`encode`、`decode`；encode 恒为 scatter + place_imm 两行。
- `inst/inst.hpp`：六种格式的聚合入口。
- `cpu/isa.hpp`：扩展标签（rv32i / rv64i / m / f）与 `isa_traits`（xlen）。
- `cpu/reg/core.hpp`：只做拼装（`reg_groups_of` 主模板 / `reg_slot` / `reg_bank`），
  不认识任何扩展，也不再提供寄存器类型模板。
- `cpu/reg/<扩展>.hpp`：每个扩展一个文件，自己定义寄存器结构体（`xreg32` / `xreg64` /
  `freg32`），再写 `reg_groups_of<该扩展>` 特化；基础 ISA 组里带 `pc`。
  新增扩展 = 加一个文件 + 在 `cpu.hpp` 加一行 include。
- `cpu/cpu.hpp`：只放 `vcpu`（xlen 计算、`has<E>`、基础 ISA 校验），外加两项公开成员：
  `using regs_t = detail::reg::bank<Ext...>` 与 `static constexpr auto inst_map =`，
  后者是 `cpu::inst::make_inst_map<regs_t, Ext...>()`。
  **注意命名空间**：`namespace cvm` 里的裸 `inst::` 指的是编码层 `cvm::inst`，
  要写 `cpu::inst::`。
- `trap.hpp`：`trap : std::runtime_error` + `illegal_instruction{inst, pc}` +
  `memory_fault{addr, len, store}`。**全项目错误处理只用异常**，不做返回值模式
  （用户明确要求：返回值判断影响热路径性能）。异常对象不带格式化字符串，只存字段，
  需要时由调用方拼。`std::length_error` 仍留给宿主侧错误（如 vram 构造超限）。
- `vram/vram.hpp`：`cvm::vram`，块映射（一整块连续数组 + memcpy 访存）。
  **只有抛异常的接口**：`load<T>` / `store<T>` / `read` / `write`，越界抛
  `memory_fault`；原来的 `try_load` / `try_store` / `try_read` / `try_write`
  已全部删除。`in_range` 先判 `addr <= size_` 再减，避免 `addr + len` 回绕。
  用 `memcpy` 不用 `reinterpret_cast<T*>`（严格别名 UB）。`static_assert` 限定小端宿主。
  **分配走按需提交的虚拟内存**（Linux `mmap` + `MAP_NORESERVE`，Windows
  `VirtualAlloc`），不是 `new[]`：riscv-tests 的代码段在 0x8000_0000，需要
  2 GiB 以上地址空间，`new[]` 的值初始化会把 2 GiB 全 memset 一遍并吃掉物理页，
  mmap 只在实际触碰的页上提交。因此 vram 是 move-only（自管内存，无拷贝）。
- `vio/vio.hpp`：**保持空类**，当前没有 IO 需要，不做设备/MMIO。
- `vm/vm.hpp`：`template <class... Ext> class vm`，持有 `vcpu<Ext...>` + `vram` + `vio`。
  `step()` 执行一条：`execute(cpu_t::inst_map, regs(), mem_, io_, fetch(mem_, pc()))`。
  **`step` 传的是 `regs()`（`regs_t&`）而不是 `cpu_`**：`vcpu` 公有继承 `bank`，
  传 `cpu_` 虽然能靠隐式转换通过，但那样 `inst` 层就重新看见了 vcpu。
  另有 `reset()`（清零 CPU，内存保持）、`cpu()` / `regs()` / `mem()` / `io()` 访问器、`pc()`。
  `using vm32 = vm<detail::isa::rv32i>` 是常用配置。
  **只提供单步**，批量执行交给调用方循环（便于断点与限额）。
- `cvm.hpp`：统一入口，包含 `trap` / `vram` / `vio` / `cpu` / `modules/{rv32i,rv64i}` / `vm`。

## 指令分派（cpu/inst/）
- `core.hpp`：`any = 0xFF` 通配、`inst_info{opcode, funct3, funct7}`、
  `is_compressed` / `is_compressed_key` / `length`。压缩判据是 `inst[1:0] != 0b11`。
  还有 `fetch(const vram&, uint64_t pc)`：先读半字判长度，32 位再整字读一次，
  越界由 vram 抛 `memory_fault`。这是唯一需要"先 16 位后 32 位"的地方。
- `handler.hpp`：`handler_fn<Regs> = void(*)(Regs&, vram&, vio&, uint32_t)`、`handler` concept、
  `thunk<Regs, Func>`（把模板版 `exec` 落成具体寄存器组的函数指针）。
  **所有指令处理器签名统一**：`static void exec(Regs& r, vram&, vio&, std::uint32_t raw)`。
  **首个参数是寄存器组（`bank<Ext...>`，含 x 与 pc），不是 vcpu**——依赖方向只能是
  cpu → inst，inst 不认识 vcpu；这样表也能在 vcpu 类内建（见下）。
  用不到的形参不写名字（`-Wextra` 会报 unused-parameter，`-Werror` 下直接失败）。
- `registry.hpp`：`entry<Func, Infos...>` + `register_function<Func, Infos...>()`
  （编译期校验编码范围）、`bundle<Es...>` + `merge(...)` 聚合。
- `table.hpp`：`cell{fn, funct7_row, explicit_funct3}` →
  `by_opcode[32][8]` + `by_quadrant[4][8]` + `by_funct7[NFunct7Rows][128]`。
  32 位 opcode 低两位恒 `0b11`，只按 `inst[6:2]` 索引；`by_funct7` 维度写
  `NFunct7Rows == 0 ? 1 : NFunct7Rows`（GCC 不允许 `array<T,0>::operator[]` 出现在常量求值里）。
  **表名即索引维度**：`by_opcode[opcode][funct3]`、`by_quadrant[quadrant][compressed_funct3]`、
  `by_funct7[cell.funct7_row][funct7]`。别再用 `cmp`（撞 compare）、`op32`（未说维度）、
  `sub`（未说是什么的下标）这类缩写。
- `dispatch.hpp`：`lookup(table, inst)`（`constexpr`，返回 `handler_fn`，nullptr 即非法；
  只给查询/反汇编用，执行路径不看这个返回值）、
  `execute(table, regs, mem, io, inst)`（**返回 void**，未注册即 `throw
  illegal_instruction(inst, regs.pc)`）、
  `decoder<Regs, bundle<Es...>>`（带 `remove_cv_t` 转发层吸收 `decltype(常量)` 的 const）、
  `dispatch(regs, mem, io, isa{}, inst)`、`registered<Regs>(isa{}, inst)`。
  `execute` / `dispatch` **不加 `noexcept`**：访存与非法指令都以异常穿透到 `vm::step` 的调用方。
  `execute` 第二个参数就是 `Regs&`，**不写 `type_identity_t`**：`Regs` 由表推导，
  传 `vcpu&` 会推导冲突、直接编译失败——这是故意的，指令层只接触寄存器组。
  调用方要自己在边界上做一次派生→基类的转换（`vm::regs()` 就是干这个的）。
- `inst.hpp`：`inst_set_of<Isa>`（ISA 标签 → 指令集合，未特化即空集）+
  `make_inst_map<Regs, Isa...>()`（按扩展列表合并建表）+ 上述聚合 include。
  各 `modules/<扩展>.hpp` 负责特化 `inst_set_of<isa::xxx>`。
- `modules/<扩展>.hpp`：**每个 ISA 扩展一个文件，自包含**——指令实现 + 该扩展的注册表
  都在里面。现有 `rv32i.hpp` / `rv64i.hpp`；以后 `m` / `f` / `zicsr` 之类一律放这里。
  `cpu/inst/` 只放分派骨架，不放具体指令。
  **命名空间即扩展名**：`rv32i::addi`、`rv64i::addw`、`rv32i_c::addi`（C 扩展去掉 `c_` 前缀，
  命名空间已表明分类）。以后 M 扩展就是 `m::mul`。
  **导出表名 = `<扩展名>_set`**（`rv32i_set` / `rv32i_c_set`），不能与命名空间同名。
- `modules/skeleton.hpp`：**只放跨扩展的实现原语，一条指令都不放**——
  类型推导（`xlen_of` / `sreg_t` / `shamt_width`）、`field_of`、`sext_to`、`sext_shl`、
  `address_of`、`creg_of`、各格式骨架（`exec_i` / `exec_r` / `exec_rw` / `exec_b` /
  `exec_load` / `exec_store`）、移位量提取（`shift_amount` / `imm_shamt` / `shamt_w` /
  `imm_shamt_w`）、C 扩展的 `cbits` 与 `cimm` 位段。
  判据：**"这条指令属于哪个扩展"写进扩展文件；"这个手法怎么实现"才进 skeleton**。
- **注册是扁平的（每条编码一条规则），嵌套表在组装时生成**。
- 优先级靠 4 个 pass 分层，与注册顺序无关：
  `pass = (funct3==any ? 2 : 0) + (funct7==any ? 1 : 0)`，pass 0..3 依次落位。
  通配只补空缺（`cell.spec` 标记具体 funct3 已落位，通配不得覆盖）。
- 压缩指令的 **funct3 在 `inst[15:13]`**，32 位指令在 `inst[14:12]`；两者不要混用。
- 移位量：I 型取 `imm[4:0]`（高位属 funct7），R 型取 **rs2 寄存器值的低 5 位**——不是寄存器编号。
  两处都用 `tools::extract_bits<..., tools::bit_span{0, 5}>`，不写 `& 0x1F`。

## 验证要求
**全部测试在 WSL 内执行**（用户明确要求）：`make test` / `make test-clang` /
`make bench` / `make bench-clang` / `make qemu-ref` 都通过 `wsl.exe` 调起。
cvm 与 qemu 同环境才有可比性，不要在 Windows 侧编译运行。
Makefile 里用 `sed` 把 `$(CURDIR)` 转成 `/mnt/<盘符>/...`——`wslpath` 在
make 展开时会丢，不要用。

**差分测试是唯一验收标准**：`make test` 与 `make test-clang` 都必须全绿。
`test/difftest.cpp` 生成 `.s` → `riscv64-unknown-elf-gcc` 汇编、
`riscv64-unknown-elf-objdump` 取权威编码、`qemu-riscv32/64` 执行 →
与本项目逐字段比对（寄存器、pc、内存采样）。编码与语义都来自外部真工具，
不做自证。**不要写 Python 参考模型或自造编码器**（用户明确要求用真正工程软件）。
双编译器：GCC 14.2 + clang 19.1.7，`-Wall -Wextra -Werror` 零告警；
clang 额外过 `-Wconversion -Wsign-conversion -Wpedantic`。
WSL 内的 clang 用 `clang-19` 包 + `update-alternatives` 注册成 `clang++`。

**差分测试的执行开销要压住**：`test/difftest.cpp` 已在 WSL 内运行时直接调
`bash run.sh`（靠 `WSL_DISTRO_NAME` 判断），不再套一层 `wsl.exe`——那要走一次
Windows 往返，每组多 0.4 s。四组用例的外部工具链并发跑（`std::thread` 各调
`prepare`），比对仍按 rv32i / rv32c / rv64i / rv64c 固定顺序输出。
执行时间 **4.3 s → 0.7 s**；`make test` 的剩余时间几乎全在编译（约 4.5 s，
模板实例化 + 4 张 constexpr 表），别去动它。`run.sh` 里 gcc 加了 `-pipe`。

**riscv-tests 是第二道验收（`make rvtests`）**：直接跑上游
`riscv-software-src/riscv-tests` 的 `p` 系列（物理地址、单核）。
依赖 WSL 内 `qemu-system-misc`（`qemu-system-riscv32/64`）、`gdb-multiarch`，
以及仓库副本（默认 `~/tools/riscv-tests`，用 `RISCV_TESTS` 覆盖）。

- **停靠点统一为 `test_end`**：`test/rvtests/env/riscv_test.h` 在代码末尾放
  `test_end: j test_end`。cvm 侧 `pc == test_end` 即停；qemu 侧 gdb
  `break test_end` → continue → `monitor pmemsave` 导出
  `[0x8000_0000, +64 KiB)`。两侧停在同一处才好逐字节比内存。
- **定制 env 只动启动/结束骨架**，测试本体与 `test_macros.h` 全部来自上游：
  去掉 `INIT_PMP` / `INIT_SATP` / `mtvec` / `medeleg` / `mstatus` / `mret`
  （cvm 没有 CSR 与特权级），`PASS`/`FAIL` 不再 `ecall`（cvm 没有陷入机制，
  `ecall` 目前只推进 pc）。改这两处不影响任何一条被测指令的语义。
- **判据三档**：PASS（两边都到 `test_end`、内存逐字节相同、`TESTNUM`=gp=1）/
  FAIL / N/A（cvm 抛非法指令或访存异常 = 该扩展未实现）。
- 基线：**PASS 98 / FAIL 0 / 未实现 50**。rv32ui 42、rv32uc 1、rv64ui 54、
  rv64uc 1 全过；rv32um 8、rv64um 13、rv32ua 10、rv64ua 19 全 N/A（缺 M / A）。
- 每个用例要起一次 qemu + gdb，串行时九成时间在等进程；套件内按
  `hardware_concurrency` 并发、端口逐一分配，**94 s → 11 s**。
- 灵敏度：把 `rv32i::and_` 的 `a & b` 改成 `a | b`，`rv32ui/and` 立刻报
  FAIL（`TESTNUM cvm=5 qemu=1`），随后恢复。

**性能基准**：`make bench`（GCC + `-O2`）/ `make bench-clang`。
`test/bench.cpp` 用真实编码的程序驱动 `vm::step`，并把单步拆成
「取指 / 查表 / 处理器执行」三段分别计时。改热路径前后都要跑一次对比。
基线（RV32I，GCC 14.2 `-O2`，WSL 内）：**单步约 3.75 ns/op，即 266 Mop/s**；
其中查表 1.58、函数指针调用边界 1.67、取指 0.93，处理器内部算术本身接近 0
（`fence` 与 `add` 同为 1.6 ns）。clang 19 明显更慢（4.3~6.2 ns），
差异来自函数指针调用与热函数布局，以 GCC 数据为准。

**与 QEMU 的对照**（`make qemu-ref`，同一 WSL 环境、同一段 RV32I 循环）：
| 程序 | cvm (GCC) | qemu `-singlestep` | qemu JIT |
|---|---|---|---|
| 5 条/圈 | 6.87 ns | 9.99 ns | 0.16 ns |
| 10 条/圈 | 5.16 ns | 9.69 ns | 0.22 ns |

cvm 比 QEMU 的「近似解释执行」快 1.5~1.9 倍，比默认 TCG JIT 慢 23~43 倍。
`-singlestep` 是每指令一个 TB、不做链接，是 QEMU 里最接近解释器的配置。
**分支指令是短板**：条件分支成立比无条件跳转贵约 11~15 ns/圈，
所以高分支密度（5 条一圈）会把均值从 5 ns 拉到 7 ns。

## 踩过的坑
- **「funct7 快速路径」测不出收益**：把 `f7[sub][0]` 复制进 `cell.fn`，让 funct7==0 的编码
  少走一次子表加载，A/B（同机交替、min-of-24）没有可分辨差异，已回退。
  说明查表那两级不是关键路径——间接调用的目标由 BTB/历史预测给出，前端不必等表。
  想再削只能上单层 32K 表（isolated 测出 -0.5 ns/条，但表涨到 256 KB）。
- **条件分支「贵」其实贵在立即数解码，不是「成立」本身**：`exec_b` 里 `cond ? target : pc+4`
  被编译成 `je` + 8 条位拼装（B 型立即数分散在 inst[31]/[7]/[30:25]/[11:8]），
  成立时多走这 8 条，约 2 ns。之前记的「成立比不成立贵 11~15 ns/圈」就是这个乘以圈内分支数。
  拿「成立 / 不成立」两段程序直接比 **必须换算成每圈再比**：成立那段会跳过被跳过的指令，
  按 ns/op 直接读会得出相反的结论。
- **`select_extract_bits` 的 Spans 必须从低位到高位排列**：`pack_offsets` 让
  Spans[0] 落在结果 bit0。C 扩展立即数若按规范的书写顺序（高位在前）填，整段位序会反。
  已踩：`addi4spn`、`lw_sw` 两组全反，`C.LDSP` 移位量还多乘了 2。
  新增 C 立即数位段时，先写出「结果第 0 位来自 inst 的哪一位」再填。
- **差分测试里外部程序是整段连续执行**：内存跨用例累积，本地 vram 必须建在循环外；
  分支用例的跳转目标含标记指令，本地只跑一条，故 x1 不参与比对，改比「是否跳转」。
- **objdump 注释会伪装成标签**：`<case_0+0x16c>` 出现在指令行末尾，若按 `<case_` 匹配会把
  后续指令误挂到 case_0。判据是「`<` 是否在行内第一个冒号之前」。
- **`vcpu` 公有继承 `bank`，所以 `execute(tab, cpu, ...)` 能被隐式转换放过**：只要签名写成
  `type_identity_t<Regs>&` 之类，派生类→基类引用就会悄悄成立，"传 reg"的约束形同虚设。
  `inst` 层的签名必须直接写 `Regs&`，副作用是调用方得自己在边界做转换（`vm::regs()`）。
  **这是有意的**：编译失败比"能编译但依赖方向被破坏"好。
- **异常穿透会让热函数失去"叶子函数"资格**：`-O2` 实测 `step()` 因 EH 表生成
  `push/push/sub rsp` 栈帧（约 7 条指令），`vram::load` 也从原来的 8 条涨到 12 条。
  这是"错误一律抛异常"的固定成本，用户已确认接受（不要改回 bool 返回值模式）。
  将来若真要削，方向是 `[[gnu::always_inline]]` 内联边界检查，而不是加回返回值。
- **类模板内部不能用自身类型建 `static constexpr` 表**：`vcpu` 在类体里还不完整，
  表构造要读 `x.ld` 就报 `invalid application of 'sizeof' to an incomplete type`。
  clang 19 更糟——成员变量模板 + 默认实参推迟（`template <class Self = vcpu>`
  `static constexpr auto m = make<Self>()`）会让它直接 ICE 崩溃。
  **正解**：签名首个参数改成寄存器组 `Regs`，用基类 `bank<Ext...>` 作键——基类在类内是完整的，
  顺带把 inst → cpu 的依赖彻底去掉。
- **`-Waddress` 会把可折叠的 `lookup(...) != nullptr` 判为恒真**（`the address of 'thunk' will
  never be NULL`），测试里应比对具体处理器地址或改用 `registered`。
- **`sll` / `srl` / `sra` 曾把 `d.rs2` 当移位量**——那是寄存器编号，不是寄存器值。
  结果移位只由编码里的 rs2 编号决定，与寄存器内容无关。功能用例没抓到，因为当时 rs2 都取 x0。
  修法：`shift_amount<Cpu>(c, d.rs2)` 先取值再取低 5 位。
  教训：每条指令的用例都要让操作数取**非平凡值**，否则写错也测不出来。
- **大对象上的 NSDMI（默认成员初始化）在 GCC 常量求值中不可靠**：`cell` 原本写
  `funct7_row = no_funct7_row`，运行期正确、`static constexpr` 求值时它变成 0（被当成"已有子表 0"），
  导致具体注册整条丢失。修法：去掉 NSDMI，在建表函数里显式双循环赋初值。
  排查时先后误怀疑空结构体实参、引用改状态、constexpr 函数缓存，真正原因在 NSDMI。
- 函数指针转 `void*` 不能 `static_cast`，用 `!= nullptr` 或 `reinterpret_cast`。
- `decltype(常量)` 带 `const`，模板偏特化会匹配不上，需一层 `remove_cv_t` 转发。

## Git 约定
- 作者 `chen-c` <1663914536@qq.com>，仅配在仓库级（`git config --local`），不动全局。
- **提交信息固定格式**：`fix: xxxxxxxxxxxx`，一行，小写 `fix` + 冒号 + 空格 + 中文简述。
- `core.autocrlf = false` + `.gitattributes` 的 `* text=auto eol=lf` 统一 LF。
- `.workbuddy/memory` 入库（项目约定要跟仓库走）；构建产物由 `.gitignore` 排除。
