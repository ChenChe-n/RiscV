# JIT 目录与并行编写约定

本文约定 JIT 的目录组织与并行编写边界；设计语义以 `doc/jit-plan.md` 为准。

## 目录结构

```text
include/cvm2/jit/
  jit_vm.hpp                 公共入口：jit_vm<Backend, Ext...>，只做组合
  control/                   执行控制
    context.hpp              jit_run_context / 退出原因（页代码标志位、TLB 视图、entry_host）
    math_helpers.hpp         3C 纯计算 C++ helper（M 13 条、Zbb 18 条）与函数地址表
    step.hpp                 jit_step 自由函数入口
  cache/                     代码内存、分配、块/入口表、失效
    code_memory.hpp          平台双映射/刷新接口（零 OS 头）
    allocator.hpp            64B 起 2 倍大小类、独立 arena、空闲槽
    code_cache.hpp           物理页→块、线性块追加/搬迁、页桶 O(1) 整块失效、直查快表
    block.hpp                块与指令元数据（有序 instructions/body_offsets 紧凑查找）
  memory/                    JIT 专用地址表/TLB 与内存查询
    va_table.hpp             独立 VA→PA 表（权限/版本/宿主页指针）
    write_hook.hpp           物理 RAM 成功写入的通知表（按来源 storage 过滤）
  frontend/riscv/            客户机前端，与宿主架构无关
    instruction.hpp          宿主无关的 guest_op / decoded_instruction
    decode.hpp               RV64I/RV64C/RV64W 解码 + decode_for<Ext...> 扩展门控
  backend/                   后端公共 concept/traits
    concept.hpp              jit_emitter / jit_backend C++20 概念
  arch/x86-64/               宿主后端
    abi.hpp                  Win64/SysV x64 约定、固定寄存器
    encoder.hpp              只生成 x86-64 字节
    emitter.hpp              客户机状态访问原语、prologue/prologue_dispatch/exit 桩
    translate.hpp            后端指令分派
    translate/alu.hpp        ALU/比较
    translate/shift.hpp      移位
    translate/upper.hpp      LUI/AUIPC
    translate/word.hpp       RV64W 字长整数运算
    translate/load_store.hpp load/store TLB 快路径（含压缩访存 length=2）
    translate/math_ext.hpp   M/Zbb 纯计算 C++ helper 调用序列（3C）
    backend.hpp              backend tag / emitter_type / emit_instruction
  arch/riscv/                RISC-V 宿主后端（与 x86-64 同构的 abi/encoder/emitter/translate 文件）
```

宿主后端不能把客户机指令语义写进公共层，也不能把指令族发射序列堆在
`backend.hpp`/`emitter.hpp` 中；每条族在 `arch/<arch>/translate/*.hpp` 中实现。
tests 按同样功能拆分：`tests/unit/jit/{cache,control,frontend,memory,arch/x86_64}/`。

## 公共后端接口（控制层/缓存只依赖这些）

- `Backend::emitter_type`
- `Backend::emit_instruction(emitter_type&, const frontend::riscv::decoded_instruction&)`
  - 成功发射一条客户机指令的完整序列后返回 `true`；
  - 不属于本后端当前覆盖范围返回 `false`，控制层必须回退解释器；
  - 不负责块首 prologue/块尾 exit，由缓存重建块时调用 emitter 的
    `prologue(...)`/`exit_stub(...)`；
  - 每条成功发射的普通指令最后调用 `retire()` 一次。
- x86-64 的 emitter 原语（其他指令族文件只通过这些原语写序列）：
  - `prologue(x_offset, tlb_offset)`、`exit_stub(va_base_off, pc_off, retired_off, next_guest_offset)`
  - `set_va_context(va_base_off)`、`set_guest_offset(guest_off)`
  - `load_guest(host_dst, guest_reg)`、`store_guest(guest_reg, host_src)`（自动忽略 x0）
  - `load_imm(host_dst, uint64_t)`
  - `add_rr/sub_rr/and_rr/or_rr/xor_rr/slt_rr/sltu_rr(host_dst, host_src)`
  - `shift_left/shift_right/shift_arithmetic(host_dst)`，移位计数在宿主 RCX
  - `load_current_va(host_dst)`：读取运行时 `ctx->va_page_base + current_guest_offset`
  - `retire()`：递增专用计数寄存器（x86-64 为 R15）
- 宿主临时寄存器约定（x86-64）：0=RAX，1=RCX，2=RDX；
  固定：R12=guest x，R13=run context，R14=JIT TLB，R15=retired。

## 并行分工与文件所有权

| 子代理 | 独占文件 |
| --- | --- |
| `jit-x64` | `arch/x86-64/{abi,encoder,emitter,translate,backend}.hpp` 与后端核心测试 |
| `jit-x64-alu` | `arch/x86-64/translate/alu.hpp` 与 ALU 测试 |
| `jit-x64-shift` | `arch/x86-64/translate/shift.hpp` 与移位测试 |
| `jit-x64-upper` | `arch/x86-64/translate/upper.hpp` 与 LUI/AUIPC 测试 |
| `jit-frontend` | `frontend/riscv/{instruction,decode}.hpp` 与前端测试 |
| `jit-memory` | `memory/*`、`cvm2/memory/{memory,storage}.hpp` 的 JIT 查询部分与测试 |
| `jit-cache` | `cache/*` 与其测试 |
| `jit-control` | `jit_vm.hpp`、`control/*` 与控制测试 |
| `jit-riscv` | `arch/riscv/*` 与 RISC-V 后端测试 |

约定：

- 同一时刻只由对应子代理改上表文件；需要改别的子代理文件时先报告 lead。
- 不修改 `tests/CMakeLists.txt`；新增测试文件由 lead 统一接入 CMake。
- 不执行 `git commit`。不修改与 JIT 无关的源码。
- 现有解释器 `vm<Ext...>::step()` 行为/性能必须保持不变。
- 修改后至少编译 `jit_vm` 目标；涉及平台绑定或内存头时另跑对应目标。
- 工具链：Windows MinGW GCC `out/build/gcc`，Clang 与 MSVC 构建目录已有
  `out/build/win-clang`、`out/build/win-msvc`；Linux WSL `out/build/linux-gcc`、
  `out/build/linux-clang`。CMake 为 C++23、`-Wall -Wextra -Werror`。

## M2 共享契约（load/store 快路径、线性块布局、写失效回调）

### 1. `jit_run_context` 新字段（已落地于 `control/context.hpp`）

偏移（x86-64 LP64）：`x=0, tlb=8, va_page_base=16, guest_pc=24, retired=32, exit_reason=40`，
新增 `tlb_entries=48`（`va_table::entry*` 连续数组）、`tlb_count=56`、`tlb_version=64`
（C++ 进入 JIT 前从 `mem().jit_version()` 取）、`store_pa=72`、`store_len=80`。
退出码常量：`exit_block_end=0`、`exit_tlb_miss=1`、`exit_access_boundary=2`、
`exit_store_retired=3`。

### 2. `va_table` 供宿主机器码读取的条目布局（已落地于 `memory/va_table.hpp`）

- 机器码直接用 `cvm2::jit::va_table`：`data()`、`size()`（保证为 2 的幂）、`mask()`。
- 用 `sizeof(va_table::entry)` 与 `offsetof(va_table::entry, vpn/ppn/version/host_page/permissions/valid)`
  编码内存偏移，不要手写死偏移。权限位：`va_table::read=1, write=2, execute=4`。
- 命中条件（全部在 JIT 机器码内完成）：`(vpn & mask)` 索引 → `e.valid != 0` →
  `e.vpn == (ea >> 12)` → `e.version == ctx->tlb_version` →
  `(e.permissions & required_mask) == required_mask` → `e.host_page != nullptr`。
- 宿主数据地址 = `e.host_page + (ea & 0xfff)`（`host_page` 指向页首）。

### 3. load/store 发射语义（x86-64 与 riscv 一致）

- load（LB/LH/LW/LD/LBU/LHU/LWU）：先算 EA = x[rs1] + imm；非自然对齐或跨 4K 页
  (`(ea & 4095) + size > 4096`) → **当前指令退出 JIT**：设置 `ctx->guest_pc = ctx->va_page_base + current_guest_offset`
  （即本条故障/未命中指令的 VA，让解释器重执行本条）、写回 `ctx->retired`、恢复现场返回；
  本条不计入 `retire()`，`ctx->exit_reason = exit_tlb_miss` 或 `exit_access_boundary`。
  TLB 未命中同上（`exit_tlb_miss`）。命中则读宿主内存、按 funct3 符号/零扩展到 64 位、
  写 x[rd]（rd!=0）、`retire()`，继续块内下一条。
- store（SB/SH/SW/SD）：同样检查对齐/跨页与 TLB（要求 `write` 权限）；未命中/越界按
  “当前指令退出 JIT”处理。命中则写宿主内存、记录 `ctx->store_pa = 物理页基址 + 页内偏移`
  （即 `e.ppn << 12 | (ea & 4095)`，便于 C++ 按物理地址失效）和 `ctx->store_len = size`、
  `retire()`，并**立即跳到当前指令之后的块尾出口**（`guest_pc = current VA + length`，
  `exit_reason = exit_store_retired`）。store 后立刻退出可天然满足 7A（自修改代码
  写完立即退出），由 C++ 在返回后调 `invalidate_write(store_pa, store_len)`。

### 4. 线性块布局（共享 prologue_dispatch，无逐指令桩，严格 O(N) 体积）

块内机器码布局只有：`[prologue_dispatch][I0][I1]…[Ik][exit_stub]`。
- `prologue_dispatch(x_off, tlb_off, entry_host_ctx_off)` 是 emitter 新增原语：执行与
  `prologue` 相同的保存/装载（保存宿主 callee-saved、设置 R12=x、R13=ctx、R14=tlb、R15=0），
  末尾多一条 `load RAX, [ctx + entry_host_ctx_off]` + 间接跳 `jmp RAX`
  （RISC-V 对应 `ld t0, off(s3); jalr x0, t0, 0`）。因为跳转目标地址在运行时由 C++ 写进
  `ctx->entry_host`，机器码自身不含任何代码绝对地址，整体复制搬迁零重定位。
- `code_cache::block::entry(guest_off)` 返回主体指令 `I_j` 的字节偏移 `body_offsets[j]`；
  调用方（`jit_vm`）设 `ctx.entry_host = uint64_t(b->code.rx) + b->entry(guest_off)`，
  并始终从块起始偏移 0（`prologue_dispatch`）进入。旧的 `prologue(x_off, tlb_off)` 保留
  不动（供直接平铺序列的测试/工具使用）。
- `append` 完全不重新发射旧指令，也不生成入口桩：新 emitter `full` 先
  `append_bytes(old_prefix, body_end)` 复制未变的 `[prologue_dispatch + I0..Ik]` 字节，
  再只对**这一条新指令**调用 `Backend::emit_instruction`，最后发射一个 `exit_stub`。
  容量不足用 `alloc_.relocate` 搬迁。追加耗时与发射字节数均为 O(1)（复制前缀 O(N) memcpy），
  块总机器码大小严格 O(指令数)。

### 4b. 写失效 O(1) 与数据页 store 继续块（M5 性能）

- `invalidate_write` 只查 `[pa, pa+len)` 覆盖的物理页对应的 `pages_` 桶（O(页数) ≈ O(1)，
  禁止遍历全部物理页块表）；返回 `bool` 表示是否有块被移除（调用方可忽略）。
- `code_cache` 维护每个物理 4K 页一个 `uint8_t` 标志（原子 relaxed 访问，线程安全）：
  页上有 ≥1 个块则为 1，最后一块被移除/失效则为 0。通过 `page_code_flags()`（返回
  `const void*`/`const uint8_t*` 数据指针）和 `page_code_flag_count()` 暴露给 `jit_vm`，
  填进 `ctx.page_code_flags` / `ctx.page_code_flag_count`。
- store TLB 命中后：若 `ctx.page_code_flags != nullptr` 且 store 物理页号 PPN 小于
  `page_code_flag_count` 且该页标志字节为 0，则写完 **直接 `retire()` 并继续块内下一条**
  （不退出、不设 `store_len`，保持 `store_len=0`）。若标志为 1（同页可能有代码重叠）
  或标志不可用，按原逻辑写 `store_pa`/`store_len` 并立即以 `exit_store_retired` 退出，
  C++ 返回后调 O(1) `invalidate_write(store_pa, store_len)`。

### 5. 写失效回调（memory → jit_vm，不往 `memory` 加数据成员）

- 固定 API（`include/cvm2/jit/memory/write_hook.hpp`，`namespace cvm2::jit`，全部 `noexcept`）：
  - `int register_write_hook(void* ctx, void (*fn)(void*, std::uint64_t pa, std::uint64_t len))`：返回槽号 0..7 或 -1；
  - `void unregister_write_hook(int slot)`；
  - `void notify_write(std::uint64_t pa, std::uint64_t len)`：由内存成功写入路径调用；
  - `std::size_t active_write_hooks()`。
- 通过 `include/cvm2/jit/memory/write_hook.hpp`（头文件内联静态原子表，无 OS 头）维护
  最多 8 个监听槽：原子 `{fn, ctx}`。`jit_vm` 构造注册、析构注销（`jit_vm` 不可拷贝，
  移动也禁止或妥善处理注销）。无监听者时开销为一个原子 load + 分支。
- 在成功修改客户机物理 RAM 的路径调用 `jit_notify_write(pa, len)`：至少覆盖
  `storage`/`memory` 的 `store`/`store_phys`/`write`/`write_mapping`/`write_dma`
  （含 `map_borrowed` 区域）；
  **失败的写、权限拒绝的写不调用**；`jit_vm::mem()` 返回的内存上的宿主写也自然经过这里。
- `memory::write()` 是宿主物理数据写：保留失效并通知相交代码块，但不作废翻译缓存；
  宿主改页表或映射控制数据必须使用 `write_mapping()`，它保留旧 `write()` 的全局
  翻译/JIT 代数失效行为。设备 DMA 使用 `write_dma()`，也不自动作废翻译；客户机修改
  页表后仍须按 RISC-V 规则执行 `sfence.vma`。
- 注意 `cvm2::memory` **不得新增非静态数据成员**（已实测 MSVC 14.51 下仅增加一个
  `uint64_t` 成员就会导致 `memory`/`rv64i_alu` 崩溃，疑似基类/[[msvc::no_unique_address]] 布局
  相关编译器缺陷）；版本号改用已有翻译缓存版本或 storage 基类中已有机制，必要时独立排查。


## 后续性能与正确性落地补充（相对上文早期 M2 描述的最新状态）

- **前端覆盖**：`decode.hpp` 已支持 RV64I ALU/shift/LUI/AUIPC、RV64W 字运算、压缩整数 ALU 与压缩 load/store，
  并新增基础 RV64C 字运算 `C.ADDIW`/`C.SUBW`/`C.ADDW`（`length=2` 映射 `addiw`/`subw`/`addw`）。压缩可 JIT 编码共
  **32,027** 种（穷举核对）。与 QEMU 三方差分 308/308 通过、307/307 与 QEMU 一致。M/Zbb 31 条纯计算经 C++ helper
  调用后继续块内（3C）。
- **分支与 5A**：条件分支/`jal`/`jalr`/压缩跳转分支仍由解释器执行、块在分支前结束、无 JIT→JIT 直接跳转。
  `vm::jit_exec_control_fast` 直调原解释器 handler `exec()`，`decode` 位提取和 `exec_b/i/r/rw` 强制内联、分派单层化。
  **分支中断节流计数器修复**：外层不再前自减 `--timer_countdown_`，改在 `timer_countdown_ <= 1 || timer_dirty()` 时
  交给 `sample_irqs` 自身完成 `1→0` 自减并重置周期，消除无符号下溢回绕导致的 `refresh_timer` 永久停摆（旧 bug 在 Linux
  启动 `jiffies` 等待环卡死，新回归测试 `control_timer_irq_refresh` 在旧代码上验证必失败）。
- **PC 分派缓存**：16K 槽（`pc_slot_bits=14`）×48B 直接映射 PC 表，完整保存 context ID、mapping epoch、64-bit `code_epoch_` 与目标载荷。
  相对旧 32B 槽增加 256 KiB；PA code cache 仍按物理地址键控。
- **VA 表与 TLB**：`va_table` 类默认 256 项，`jit_vm` 实例化为 512 项（L1 友好）。x86-64 `translate/load_store.hpp` 实现计划 12A
  允许的 **refill 后继续块内**：对齐通过后 TLB miss 调 `ctx.tlb_retry_fn`（C++ `tlb_retry_refill`，走权威 `jit_query_page` 检查
  并要求 `info.version == ctx.tlb_version`、非空宿主直访页），成功则 `jmp rel32` 回指令起点重试（保证一次命中、不自旋），
  失败（MMIO/页故障/权限拒绝）才按 `exit_tlb_miss` 交解释器。对齐后因 4096 可被 1/2/4/8 整除不可能跨页，去掉了死代码跨页检查。
  RISC-V 宿主后端保持默认 12A TLB miss 退出（已用 qemu-riscv64 验证 123/123 与 31,501 检查全过）。
- **上下文 identity 与 mapping epoch**：两者独立且均为完整 64-bit 标签。`set_ctx` 只选择包含 SATP mode/root/ASID placeholder、代码/数据特权级、SUM、MXR 的稳定 context ID；切换不推进 mapping epoch。256 项、24 B/项的精确 registry 为 6,192 B，LRU 淘汰后永不复用旧 ID。`bump_version()` 兼容地推进全局 mapping epoch；`invalidate_translation(jit_sfence_scope)` 是唯一 SFENCE 入口，T2 对所有范围保守全局递增。映射、PMP 与 SFENCE 让各上下文的 VA 记录统一过期；普通宿主数据写与 DMA 只按物理代码范围通知，不推进 mapping epoch。
- **VA/native 布局**：`va_table::entry` 与 JALR 二级记录均为 48 B，分别比旧 40 B 多 8 B；默认 256 项表多 2 KiB，`jit_vm` 的 512 项表多 4 KiB。native direct link 也独立比较 context ID、mapping epoch。`jit_run_context` 在既有字段后追加 8 B context ID，不移动旧字段偏移。MinGW GNU 14.2 下，裸 `memory<rv32i>` 为 72 B、`memory<rv64i, sv39>` 为 7,000 B、受保护裸 `memory<rv64i, mode_s>` 为 6,688 B、Sv39+S+U 为 7,424 B。
- **代码体积与编码**：x86-64 编码采用 disp8 偏移、短立即数形式与 `C7` 64 位立即数存储；访存序列共享单一弹栈 `ret` 尾并合并
  `permissions+valid` 一次 16 位读单分支检查。`prologue`/`prologue_dispatch` 精简为 22B/26B（自零化 `xor` 与直接内存间接跳）。
  访存指令机器码较初始版减少近一半。多次实验证明逐指令入口桩或跨指令写直达寄存器缓存会因代码膨胀在 Linux 负载净退步，已回退。
- **中断与计数器**：块尾仍每块调用 `vm_.jit_block_sample_irqs()`（保持宏中断测试兼容），解释器 `vm::step()` 原始路径不变；
  专用 R15 计 JIT 正常退休普通指令，`jit_step` 分支/非 JIT 回退不计入 `last_steps()`。
- **测试与工具链验证**：宏 OFF 与 `CVM_TEST_JIT=ON` 全量 unit 均 100% 通过。MinGW GCC、Linux GCC、Clang（Windows GNU 与 Linux）、
  MSVC 14.51 关键 JIT 目标编译与测试通过；MSVC `/W4 /WX`（无 `/wd4244`）零告警。
