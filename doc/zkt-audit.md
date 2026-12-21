# Zkt implementation and source audit

## Scope and conclusion

The audit starts from [RISC-V Scalar Cryptography Extensions v1.0.1, §31.6](https://docs.riscv.org/reference/isa/v20260120/unpriv/scalar-crypto.html), which defines a limited data-independent execution latency (DIEL) instruction subset. The subset covers only the listed instructions that a core implements; it does not imply full Zkt-list coverage. Conditional branches, loads/stores, and division/remainder are outside the Zkt guarantee. `orc.b` and Zicond `czero.*` are also not listed. Zcb's `c.mul`, `c.not`, and `c.zext.b` are listed.

**Result:** CVM implements a partial overlap with the Zkt list. The source paths for the listed arithmetic operations audited below do not intentionally branch on operand values or use operand values as lookup-table indices. Branches and register-array indices do depend on instruction bits, and the VM's surrounding fetch/dispatch, memory system, host compiler, and host CPU remain outside any constant-time guarantee. The machine-code review is a bounded G++/x86-64 spot check, not a proof of host DIEL or universal constant-time behavior.

`isa::zkt` in `include/cvm/cpu/isa.hpp` is compile-time metadata only. CVM does not advertise a Zkt platform contract through device-tree/profile discovery. Implementing one of these instructions does not mean the VM claims Zkt conformance.

The RVA23U64 profile bundle in `tests/unit/rva23_profile.cpp` includes `rv64i`, `m`, `c`, `zbb`, `zcb`, and `zkt`, matching the implemented overlap in the table below; it does not include scalar cryptographic K extensions.

## Instruction-by-instruction implementation overlap

| Zkt-list family | Implemented here | Source and dispatch path | Audit notes |
| --- | --- | --- | --- |
| RV32I/RV64I integer ALU | `ADD`, `ADDI`, `SUB`, `SLT`, `SLTU`, `SLTI`, `SLTIU`, `AND`, `ANDI`, `OR`, `ORI`, `XOR`, `XORI`, `SLL`, `SLLI`, `SRL`, `SRLI`, `SRA`, `SRAI`; `LUI`, `AUIPC` | `rv32i.hpp`; shared RV32 integer handlers are also registered for RV64 in `rv64i.hpp` | Comparisons produce a value; they are not guest conditional-branch handlers. Register selection comes from instruction fields. RV32/RV64 word-width behavior is selected at compile time. |
| RV64 integer word ALU | `ADDW`, `ADDIW`, `SUBW`, `SLLW`, `SLLIW`, `SRLW`, `SRLIW`, `SRAW`, `SRAIW` | `rv64i.hpp` | Fixed-width operation and sign extension. No guest memory access in these ALU paths. |
| M multiply | RV32/RV64 `MUL`, `MULH`, `MULHSU`, `MULHU`; RV64 `MULW` | `m.hpp`; RV64 word multiply uses `exec_rw` | `MUL`/`MULW` use native unsigned multiply. High-half multiply uses `mul_hi_uu`; signed forms apply sign-bit masks then AND/subtract in `mul_hi_ss`/`mul_hi_su`. Compile-time XLEN selection is not operand-dependent. **DIV/REM and RV64 DIVW/DIVUW/REMW/REMUW are excluded.** |
| Zbb operations on the Zkt list | `ANDN`, `ORN`, `XNOR`, `ROL`, `ROR`, `RORI`, `REV8`; RV64 also `ROLW`, `RORW`, `RORIW` | `zbb.hpp`, registered in the RV32/RV64 Zbb instruction sets | Logical ops use bitwise expressions; rotates use `std::rotl`/`std::rotr`; `REV8` uses fixed byte reversal. **`ORC.B` is implemented by CVM but is outside the Zkt list and is excluded from this audit's coverage.** Other Zbkb/Zbkc/Zbkx list members, including `PACK*`, `BREV8`, `ZIP/UNZIP`, `CLMUL*`, and `XPERM*`, are not implemented as those extensions here. |
| Base C arithmetic operations on the Zkt list | `C.NOP`, `C.ADDI`, RV64 `C.ADDIW`, `C.LUI`, `C.SRLI`, `C.SRAI`, `C.ANDI`, `C.SUB`, `C.XOR`, `C.OR`, `C.AND`, RV64 `C.SUBW`/`C.ADDW`, `C.SLLI`, `C.MV`, `C.ADD` | `rv32i.hpp` (`rv32i_c`); RV64 registrations in `rv64i.hpp` (`rv64i_c`). Encodings dispatch through the compressed instruction table. | Decoder/handler branches select by compressed instruction fields. Those fields also select architectural register indices; operand values are not used as register indices in these operations. Other C branches (for example `C.BEQZ`/`C.BNEZ`) are not included. |
| Zcb operations on the Zkt list | `C.MUL`, `C.NOT`, `C.ZEXT.B` | `zcb.hpp`, `zcb::dispatcher<Xlen, HasZbb, HasZba, HasM>` reached through the compressed-instruction dispatch path | `C.MUL` is decoded only when the required C/Zcb/M configuration is enabled. For these arithmetic paths, operation selection uses the compressed instruction word and the register indices encoded in it. Other Zcb memory instructions are outside the Zkt list. |

This table is the implemented overlap, not the complete normative Zkt list. In particular, no claim is made for unimplemented Zbkb, Zbkc, or Zbkx operations. Zicond is not a substitute for the listed Zbb instructions, and `czero.eqz`/`czero.nez` are not included.

## Source dependency and secret-data review

- `rv32i` and `rv64i` ALU handlers call the fixed helpers in `skeleton.hpp` (`exec_i`, `exec_r`, and `exec_rw`). They decode `rd`, `rs1`, `rs2`, and immediates from the instruction word, read/write the corresponding architectural register slots, and advance `pc`. The `SLT*` value comparison is data-dependent computation; it is not a C++ conditional selecting a guest control-flow target. The guest conditional branch handlers (`exec_b`, `C.BEQZ`, `C.BNEZ`, and similar) are outside the audited Zkt instruction set.
- M multiply handlers call `exec_r`/`exec_rw`. `mul_hi_uu` has only compile-time XLEN selection; its RV64 path uses fixed partial products, shifts, and additions. `mul_hi_ss`/`mul_hi_su` derive masks from sign bits and use AND/subtraction. The source contains no operand-dependent `if`, loop, or table lookup in those multiply helpers. `div_*`/`rem_*` helpers contain data-dependent conditions and division operators, but they are explicitly excluded from the Zkt scope.
- Zbb rotate/logical handlers operate on register values with fixed bitwise/rotate operations. `REV8` chooses its encoding/width path using `raw`; the byte-swap itself is fixed. `zbb::or_combine_byte` implements `orc.b`, but that instruction is excluded.
- C arithmetic handlers and the Zcb dispatcher make decode decisions from `raw` (the guest instruction). For `C.MUL`, `C.NOT`, and `C.ZEXT.B`, register indexes come from instruction fields and the data operation is multiply, bitwise NOT, or mask. The Zcb dispatcher also implements loads/stores and has memory/fault paths; those paths are not evidence for the listed arithmetic subset and are not covered by this DIEL audit.
- These handler-local observations do not cover data-dependent guest control flow in the program, cache/TLB behavior, instruction fetch/dispatch costs, host exception paths, interrupts, memory translation, or device behavior. Public instruction bits and instruction-derived register indexes can still affect VM control flow and memory locations. The C++ abstract machine gives no constant-time guarantee; another compiler, flags, LTO, or host target may introduce different branches, helper calls, or memory behavior.

## G++ Release handler-context machine-code spot check

### Configuration and method

The available MinGW Release configuration is `D:\mcmod\cvm\build-mingw`: CMake reports `CMAKE_BUILD_TYPE=Release`, `CMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG`, compiler `D:/Scoop/Scoop/apps/mingw-winlibs-llvm-ucrt/current/bin/g++.exe`. The compiler reports MinGW-w64 x86_64-ucrt-posix-seh GCC 14.2.0; its `objdump` is GNU Binutils 2.43.1.

For a current handler-context object, I compiled the following wrapper source from standard input (no project source or test file was created). It instantiates the real `vcpu` instruction maps and `execute` path for RV32 and RV64 with M, Zbb, C, and Zcb enabled; the emitted object contains the actual specialized handler thunks and compressed dispatcher.

```cpp
#include "cvm/cvm.hpp"
using c32 = cvm::vcpu<cvm::isa::rv32i, cvm::isa::m, cvm::isa::zbb, cvm::isa::c, cvm::isa::zcb>;
using c64 = cvm::vcpu<cvm::isa::rv64i, cvm::isa::m, cvm::isa::zbb, cvm::isa::c, cvm::isa::zcb>;
extern "C" __declspec(noinline) void audit_rv32(c32::regs_t& r, c32::vram_t& m, c32::vio_t& io, std::uint32_t i) {
    (void)cvm::detail::exec::execute(c32::inst_map, r, m, io, i);
}
extern "C" __declspec(noinline) void audit_rv64(c64::regs_t& r, c64::vram_t& m, c64::vio_t& io, std::uint32_t i) {
    (void)cvm::detail::exec::execute(c64::inst_map, r, m, io, i);
}
```

The exact compile/disassembly commands were:

```powershell
$repo='D:\mcmod\cvm'
$bin='D:\Scoop\Scoop\apps\mingw-winlibs-llvm-ucrt\current\bin'
$sf="$repo\third_party\berkeley-softfloat-3\source\include"
$src=@'
#include "cvm/cvm.hpp"
using c32 = cvm::vcpu<cvm::isa::rv32i, cvm::isa::m, cvm::isa::zbb, cvm::isa::c, cvm::isa::zcb>;
using c64 = cvm::vcpu<cvm::isa::rv64i, cvm::isa::m, cvm::isa::zbb, cvm::isa::c, cvm::isa::zcb>;
extern "C" __declspec(noinline) void audit_rv32(c32::regs_t& r, c32::vram_t& m, c32::vio_t& io, std::uint32_t i) { (void)cvm::detail::exec::execute(c32::inst_map, r, m, io, i); }
extern "C" __declspec(noinline) void audit_rv64(c64::regs_t& r, c64::vram_t& m, c64::vio_t& io, std::uint32_t i) { (void)cvm::detail::exec::execute(c64::inst_map, r, m, io, i); }
'@
$src | & "$bin\g++.exe" -std=c++23 -O3 -DNDEBUG -DTHREAD_LOCAL=thread_local -Wall -Wextra -Werror -I "$repo\include" -I $sf -x c++ -c -o "$env:TEMP\cvm_zkt_vm_handlers.o" -
& "$bin\objdump.exe" -drwC "$env:TEMP\cvm_zkt_vm_handlers.o"
```

No tests or VM program were run. I also inspected existing G++ Release unit object `build-mingw/tests/CMakeFiles/zbb.dir/unit/zbb.cpp.obj`; its demangled symbols include RV32 and RV64 `thunk<..., zbb::andn/orn/xnor/rotate_reg/rotate_imm/rev8>` specializations. The temporary object above independently provides actual VM-map handler contexts for the representative instructions below.

### Observed machine code

- **RV32 `SLT`:** the handler compares the two register values and emits `setl` for the result (`cmp` at offset `0x2c`, `setl` at `0x30`). The conditional jump at `0x12` tests the decoded destination register (`rd == x0`) and skips the write; its condition comes from instruction bits, not either compared operand. RV64 `SLT` likewise emits `cmp`/`setl`.
- **M multiply:** RV32 `MUL` emits a register multiply (`imul`). RV64 `MULH` emits four partial `imul` instructions (offsets `0x54`, `0x5b`, `0x5f`, `0x63`) followed by shifts/adds and the sign correction's AND/subtract. The inspected `MULH` handler has an early conditional jump for the encoded `rd == x0` case; no operand-conditioned branch or data-indexed lookup was observed in the multiply/correction sequence.
- **Zbb:** RV32/RV64 `ANDN` emits `not` plus `and`; `ROL`/`ROR` emit the host rotate instructions; `REV8` emits `bswap`. The `REV8` handler has branches on the encoded operation/width (`raw`), then uses the fixed byte-swap instruction. These instructions use register-array loads/stores selected by instruction-derived register numbers, not operand-value table lookups.
- **Zcb:** the real RV32/RV64 compressed dispatcher was emitted in the object. Its decode branches are driven by the compressed instruction word. In its RV32 and RV64 `C.MUL` paths, the arithmetic is emitted as `imul` using register slots selected from instruction fields. The dispatcher also contains unrelated C/Zcb decode, memory, and trap paths; this spot check does not claim those paths have constant latency.

The check is sufficient to establish that handler-context disassembly is feasible and to record the above concrete emitted instructions for this specific compiler/target/configuration. It is not an exhaustive instruction-by-instruction disassembly of every listed encoding, nor a timing measurement.

## Limits

This audit establishes source dependencies and selected machine-code facts for MinGW GCC 14.2.0, x86-64, `-O3 -DNDEBUG`, with the listed VM ISA bundles. It does not prove constant latency of host `imul`, `rol`/`ror`, compiler-generated code, cache behavior, or the complete VM; it does not cover LTO, different compiler releases/options, other host architectures, or every encoding. Source-level absence of a secret-derived branch is not a compiler constant-time contract. Therefore CVM makes no universal or platform-level constant-time claim for Zkt.
