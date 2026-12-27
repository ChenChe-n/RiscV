# Zkt implementation and source audit

## Scope and conclusion

The audit starts from [RISC-V Scalar Cryptography Extensions v1.0.1, §31.6](https://docs.riscv.org/reference/isa/v20260120/unpriv/scalar-crypto.html), which defines a limited data-independent execution latency (DIEL) instruction subset. The subset covers only the listed instructions that a core implements; it does not imply full Zkt-list coverage. Conditional branches, loads/stores, and division/remainder are outside the Zkt guarantee. `orc.b` and Zicond `czero.*` are also not listed. Zcb's `c.mul`, `c.not`, and `c.zext.b` are listed.

**Result:** CVM registers a partial overlap with the Zkt list. The form matrix below distinguishes registration, handler/source inspection, and generated-code evidence. Only selected handlers have source-level observations, and only a few representative paths have been disassembled. This is not enough to establish DIEL for any complete instruction family. Guest instruction bits select decode paths and architectural register slots; VM fetch/dispatch, memory, the host compiler, and the host CPU are outside any guarantee made here.

`isa::zkt` in `include/cvm2/isa/isa.hpp` is compile-time metadata. The DTB reports the enabled `zkt` extension name, but CVM does not claim the DIEL platform guarantee or Zkt conformance. Implementing one of these instructions does not itself establish that guarantee.

The RVA23U64 profile bundle in `tests/unit/rva23_profile.cpp` includes `rv64i`, `m`, `c`, `zbb`, `zcb`, and `zkt`, matching the implemented overlap in the table below; it does not include scalar cryptographic K extensions.

## Normative forms and implementation matrix

The matrix uses the instruction forms listed in the cited Scalar Cryptography Extensions §31.6 as its denominator. “Registered” means the form has a matching entry in the current compile-time instruction table (or, for Zcb, the compressed dispatcher predicate). “Source reviewed” records only what the named C++ handler does; it is not evidence of DIEL. No row below has exhaustive generated-code or latency evidence, so every implemented form remains **DIEL unverified**.

### Base integer (`rv32i.hpp`, `rv64i.hpp`)

| Normative form | RV32 registration and handler | RV64 registration and handler | Source review | Generated-code / timing evidence |
| --- | --- | --- | --- | --- |
| `LUI`, `AUIPC` | Registered: `rv32i::lui`, `rv32i::auipc` | Registered: `rv64i::lui`, `rv64i::auipc` | Handler bodies not audited in this pass | Not audited |
| `ADDI`, `SLTI`, `SLTIU`, `XORI`, `ORI`, `ANDI` | Registered individually; handlers in `rv32i` use `exec_i` | Registered individually; RV64 aliases/handlers use `exec_i` | `exec_i` decode and register indexing derive from `raw`; operation lambdas are fixed arithmetic/logic/comparison. Operand-dependent code generation not exhaustively reviewed | Not audited per form |
| `SLLI`, `SRLI`, `SRAI` | Registered individually in `rv32i` | Registered individually in `rv64i`, including RV64 shamt encodings | Shift amount derives from instruction bits; handler/helper generated code not fully reviewed | Not audited per form |
| `ADD`, `SUB`, `SLL`, `SLT`, `SLTU`, `XOR`, `SRL`, `SRA`, `OR`, `AND` | Registered individually; `rv32i` R handlers | Registered individually; RV64 table uses RV64/aliased R handlers | `exec_r` source and operation bodies use instruction-derived register indices. `SLT*` is a value comparison; no source-level guest branch is implied. Full machine-code review absent | Not audited per form |
| `ADDIW`, `SLLIW`, `SRLIW`, `SRAIW`, `ADDW`, `SUBW`, `SLLW`, `SRLW`, `SRAW` | Not registered (RV64-only normative forms) | Registered individually in `rv64i`; handlers use `exec_rw` where applicable | Fixed-width operation source; generated code not exhaustively reviewed | Not audited per form |
| Listed I-form HINT encodings (including destination `rd=x0` where specified by the ISA) | Encodings may reach the listed handlers; normative DIEL requirement excludes HINT forms | Same | No separate HINT timing audit | Excluded by normative rule |

### Multiply (`m.hpp`, `rv64i.hpp`)

| Normative form | Registration and actual handler | Source review | Generated-code / timing evidence |
| --- | --- | --- | --- |
| RV32/RV64 `MUL` | `m_set`: `m::mul`; `exec_r` with unsigned native-width product | Fixed multiply expression; register slots selected from instruction fields | RV32 `MUL` was disassembled once and showed `imul`; RV64 and other operand/rd forms not exhaustively disassembled. Host multiply latency not measured/proven |
| RV32/RV64 `MULH`, `MULHSU`, `MULHU` | `m_set`: `m::mulh`, `m::mulhsu`, `m::mulhu`; `exec_r` → `mul_hi_ss/su/uu` | Helpers inspected at source level: fixed partial products and sign-mask arithmetic, with no identified operand-dependent source branch/table lookup | One RV64 `MULH` path was spot-checked; remaining handlers, RV32 paths, encodings, compiler output and timing are unverified |
| RV64 `MULW` | RV64 M table: `rv64m::mulw`; `exec_rw` → `mul_w_op` | Fixed low-word product and sign extension in source | Not audited in generated code; host multiply latency not proven |
| `DIV*`, `REM*`, `DIVW*`, `REMW*` | Registered in M tables | Excluded by normative Zkt list (division/remainder) | Out of scope |

### Compressed base (`C` / `Zca`, `rv32i.hpp`, `rv64i.hpp`)

| Normative form | RV32 registration and actual handler | RV64 registration and actual handler | Source review | Generated-code / timing evidence |
| --- | --- | --- | --- | --- |
| `C.NOP`, `C.ADDI` | `rv32i_c::addi` | `rv64i_c::addi` (alias of shared implementation) | Same handler; `raw` provides immediate/register fields. `rd=x0` HINT encodings are normatively excluded | Not audited |
| `C.ADDIW` | Not registered | `rv64i_c::addiw` | Instruction-derived fields; source path not exhaustively checked for all encodings | One MinGW GCC 14.2.0 `rv64i,c,zkt` handler-context object inspected: reserved `rd=x0` branches to illegal-instruction construction; the valid arithmetic path uses `addl`, sign extension, and register write with no operand-value branch in that path. No latency proof; all other encodings/builds unreviewed |
| `C.LUI` | `rv32i_c::addi16sp_lui` | `rv64i_c::addi16sp_lui` | Shared handler branches on encoded `rd` to distinguish `C.ADDI16SP` from `C.LUI`; branch condition is instruction bits | Not audited |
| `C.SRLI`, `C.SRAI`, `C.ANDI`, `C.SUB`, `C.XOR`, `C.OR`, `C.AND` | `rv32i_c::shift_logic` | `rv64i_c::shift_logic` | Shared handler switches on instruction fields, then applies fixed shifts/logic/arithmetic; source-level form selection reviewed, emitted code not | Not audited |
| RV64 `C.SUBW`, `C.ADDW` | Not registered | `rv64i_c::shift_logic` | Same instruction-field dispatch; RV32 rejects the corresponding reserved encodings | Not audited |
| `C.SLLI` | `rv32i_c::slli` | `rv64i_c::slli` | Instruction-derived immediate and register selection | Not audited |
| `C.MV` | `rv32i_c::stack` | `rv64i_c::stack` | Handler branches on encoded bit 12 / `rs2` to distinguish compressed forms; `C.MV` data move itself has no source-level operand-dependent branch | Not audited |
| `C.ADD` | `rv32i_c::stack` | `rv64i_c::stack` | Same dispatcher; arithmetic itself is fixed addition | Not audited |
| Other compressed forms in shared handlers | Registered (e.g. branches, loads/stores, jumps) | Registered | Not on the normative Zkt list or otherwise outside this table | Out of scope |

### Zcb compressed forms (`zcb.hpp`)

| Normative form | Registration gate and actual handler | Source review | Generated-code / timing evidence |
| --- | --- | --- | --- |
| RV32/RV64 `C.MUL` | `zcb::is_encoding<Xlen, HasZbb, HasZba, HasM>` recognizes the encoding only when `HasM`; `zcb::dispatcher<...>::exec` executes `c.x.ld(rdp) * c.x.ld(rs2p)` | Predicate/dispatch conditionals depend on compressed instruction bits. The multiply path loads and stores register-bank slots indexed by instruction-selected register fields; no operand-value-dependent conditional branch or variable loop was observed in that path | GCC 14.2.0 MinGW and Clang 19.1.1 x86-64 Windows GNU, both CMake Release (`-O3 -DNDEBUG`): actual RV32 and RV64 `dispatcher<...,false,false,true>::exec<bank<rv32i/rv64i,c,zcb,m>,...>` bodies were inspected in `build-mingw/tests/CMakeFiles/zcb.dir/unit/zcb.cpp.obj` and `build-clang-win/tests/CMakeFiles/zcb.dir/unit/zcb.cpp.obj` with Binutils `objdump -C -d`. In the Clang COFF sections, the RV32 C.MUL path at offset `0x9a` and RV64 path at `0x9e` follow an exact compressed-instruction comparison and branch, then load register-bank slots indexed from instruction fields, execute `imul`, and store the result. The inspected C.MUL path has no operand-value-dependent conditional branch or variable loop; surrounding dispatcher branches select instruction forms from public instruction bits. `zcb` CTest passes under both GCC and Clang. This is a bounded two-compiler/two-XLEN codegen observation, not a DIEL or latency proof |
| RV32/RV64 `C.NOT` | `is_encoding` unconditional for Zcb; dispatcher `value = ~value` path | Instruction-field comparisons choose operation; NOT itself has no operand-dependent source branch | Not exhaustively disassembled; no timing proof |
| RV32/RV64 `C.ZEXT.B` | `is_encoding` unconditional for Zcb; dispatcher `value &= 0xFF` path | Instruction-field comparisons choose operation; mask itself has no operand-dependent source branch | Not exhaustively disassembled; no timing proof |

### Zbb forms included by the normative bitmanip list (`zbb.hpp`)

| Normative form | RV32 registration and actual handler | RV64 registration and actual handler | Source review | Generated-code / timing evidence |
| --- | --- | --- | --- | --- |
| `ANDN`, `ORN`, `XNOR` | `zbb_set`: `zbb::andn`, `zbb::orn`, `zbb::xnor`; `exec_r` | Same shared registrations and handlers | Fixed bitwise expressions; register indices are instruction-derived | RV32 `ANDN` spot-checked. RV64 `ORN`/`XNOR` handler-context thunks inspected with MinGW GCC 14.2.0 and Clang 19.1.1 Release objects: see generated-code review below. No latency proof |
| `ROL`, `ROR` | `zbb_set`: `zbb::rotate_reg<true,false>` / `<false,false>` | Same base forms | `std::rotl`/`std::rotr`; rotate count is an operand and generated implementation has not been checked for all forms | One representative rotate was spot-checked; no latency proof |
| `RORI` | `zbb_set`: `zbb::rotate_imm<false>` | Same base form | Immediate comes from instruction; handler includes an RV32-only reserved-shamt check selected at compile time | Not exhaustively disassembled; no latency proof |
| RV64 `ROLW`, `RORW`, `RORIW` | Not registered | `zbb_rv64_set`: `rotate_reg<true,true>`, `<false,true>`, `rotate_imm<true>` | Fixed 32-bit rotate then sign extension in source | All three RV64 handler-context thunks inspected with MinGW GCC 14.2.0 and Clang 19.1.1 Release objects: see generated-code review below. No latency proof |
| `REV8` | `zbb_rv32_set`: `zbb::rev8`, exact RV32 encoding | `zbb_rv64_set`: `zbb::rev8`, exact RV64 encoding | Handler checks `raw` against the XLEN-specific immediate then performs `std::byteswap`; check uses public instruction bits | RV32/RV64 fixed byte-swap spot check reported previously, but no exhaustive encoding/handler audit or timing proof |
| Other Zbkb/Zbkc/Zbkx forms (`PACK*`, `BREV8`, `ZIP/UNZIP`, `CLMUL*`, `XPERM*`, etc.) | No corresponding registrations found in current Zbb/Zbkb/Zbkc/Zbkx module set | No corresponding registrations found | Not implemented as these extension instructions; therefore no CVM handler to audit | Not applicable |

The C/Zcb/M/Zbb rows above identify current registrations and source handlers, not conformance. The disassembly samples cover selected RV32/RV64 `SLT`, multiply, Zbb and Zcb paths, including the five RV64 Zbb forms reviewed below. They do not establish DIEL for any full instruction form or encoding. In particular, no timing measurements, taint-based analysis, compiler-output matrix, or exhaustive per-form disassembly is present. For `C.MUL`, GCC has a bounded RV32/RV64 handler-context sample; Clang generated-code evidence and the remaining compressed dispatcher paths remain gaps.

## Source dependency review and boundaries

The source observations are limited to handlers named in the matrix:

- Base integer forms share `exec_i`, `exec_r`, and `exec_rw` helpers in `skeleton.hpp`. Their decode fields and architectural register slots come from `raw`; individual helper instantiations and emitted code have not all been reviewed. A value-producing compare such as `SLT` must not be conflated with a guest conditional branch.
- M multiplication handlers call `exec_r`/`exec_rw`. The `mul_hi_uu`, `mul_hi_ss`, and `mul_hi_su` helper source was inspected for operand-dependent branches and table lookups; no such source construct was identified. This says nothing about compiler lowering or host multiply latency.
- Zbb `ANDN`/`ORN`/`XNOR` use fixed bitwise expressions; rotate handlers call `std::rotl`/`std::rotr`; `REV8` uses `std::byteswap` after checking the encoded immediate. The specific RV64 `ORN`, `XNOR`, `ROLW`, `RORW`, and `RORIW` thunk contexts have the limited compiler-output observations below; these are not complete per-form compiler-output reviews. `ORC.B` is implemented but is not on the normative Zkt list.
- Compressed C forms share handlers such as `shift_logic` and `stack`, which branch/switch on compressed instruction fields to select an operation. The Zcb dispatcher likewise selects operations from `raw`; it also contains memory/fault paths. The source-level operation descriptions in the matrix do not establish compiled DIEL.
- Conditional branches, loads/stores, division/remainder, Zicond `CZERO.*`, and `ORC.B` are not part of the cited Zkt DIEL subset. This exclusion is about normative scope, not a CVM timing claim.

The C++ abstract machine does not promise constant-time code generation. Public instruction bits can affect decode branches and register-array addresses. The matrix does not audit secret-dependent guest control flow, caches/TLBs, instruction fetch, translation, interrupts, host exceptions, or devices.

## G++ Release handler-context machine-code spot check

### Configuration and method

The available MinGW Release configuration is `D:\mcmod\cvm\build-mingw`: CMake reports `CMAKE_BUILD_TYPE=Release`, `CMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG`, compiler `D:/Scoop/Scoop/apps/mingw-winlibs-llvm-ucrt/current/bin/g++.exe`. The compiler reports MinGW-w64 x86_64-ucrt-posix-seh GCC 14.2.0; its `objdump` is GNU Binutils 2.43.1.

For a current handler-context object, I compiled the following wrapper source from standard input (no project source or test file was created). It instantiates the real `vcpu` instruction maps and `execute` path for RV32 and RV64 with M, Zbb, C, and Zcb enabled; the emitted object contains the actual specialized handler thunks and compressed dispatcher.

```cpp
#include "cvm2/cvm2.hpp"
using c32 = cvm2::vcpu<cvm2::isa::rv32i, cvm2::isa::m, cvm2::isa::zbb, cvm2::isa::c, cvm2::isa::zcb>;
using c64 = cvm2::vcpu<cvm2::isa::rv64i, cvm2::isa::m, cvm2::isa::zbb, cvm2::isa::c, cvm2::isa::zcb>;
extern "C" __declspec(noinline) void audit_rv32(c32::regs_t& r, c32::vram_t& m, c32::vio_t& io, std::uint32_t i) {
    (void)cvm2::detail::exec::execute(c32::inst_map, r, m, io, i);
}
extern "C" __declspec(noinline) void audit_rv64(c64::regs_t& r, c64::vram_t& m, c64::vio_t& io, std::uint32_t i) {
    (void)cvm2::detail::exec::execute(c64::inst_map, r, m, io, i);
}
```

The exact compile/disassembly commands were:

```powershell
$repo='D:\mcmod\cvm'
$bin='D:\Scoop\Scoop\apps\mingw-winlibs-llvm-ucrt\current\bin'
$sf="$repo\third_party\berkeley-softfloat-3\source\include"
$src=@'
#include "cvm2/cvm2.hpp"
using c32 = cvm2::vcpu<cvm2::isa::rv32i, cvm2::isa::m, cvm2::isa::zbb, cvm2::isa::c, cvm2::isa::zcb>;
using c64 = cvm2::vcpu<cvm2::isa::rv64i, cvm2::isa::m, cvm2::isa::zbb, cvm2::isa::c, cvm2::isa::zcb>;
extern "C" __declspec(noinline) void audit_rv32(c32::regs_t& r, c32::vram_t& m, c32::vio_t& io, std::uint32_t i) { (void)cvm2::detail::exec::execute(c32::inst_map, r, m, io, i); }
extern "C" __declspec(noinline) void audit_rv64(c64::regs_t& r, c64::vram_t& m, c64::vio_t& io, std::uint32_t i) { (void)cvm2::detail::exec::execute(c64::inst_map, r, m, io, i); }
'@
$src | & "$bin\g++.exe" -std=c++23 -O3 -DNDEBUG -DTHREAD_LOCAL=thread_local -Wall -Wextra -Werror -I "$repo\include" -I $sf -x c++ -c -o "$env:TEMP\cvm_zkt_vm_handlers.o" -
& "$bin\objdump.exe" -drwC "$env:TEMP\cvm_zkt_vm_handlers.o"
```

No tests or VM program were run. I also inspected existing G++ Release unit object `build-mingw/tests/CMakeFiles/zbb.dir/unit/zbb.cpp.obj`; its demangled symbols include RV32 and RV64 `thunk<..., zbb::andn/orn/xnor/rotate_reg/rotate_imm/rev8>` specializations. The temporary object above independently provides actual VM-map handler contexts for the representative instructions below.

A second wrapper object was compiled from standard input, with the actual `rv64i,c,zkt` compile-time bundle, to inspect the Zkt-listed RV64 `C.ADDIW` handler rather than infer enabled behavior from an ordinary `rv64c` binary:

```cpp
#include "cvm2/cvm2.hpp"
using c64 = cvm2::vcpu<cvm2::isa::rv64i, cvm2::isa::c, cvm2::isa::zkt>;
extern "C" __declspec(noinline) void audit_zkt_c_addiw(
    c64::regs_t& r, c64::vram_t& m, c64::vio_t& io, std::uint32_t i) {
    (void)cvm2::detail::exec::execute(c64::inst_map, r, m, io, i);
}
```

The object was compiled with GCC 14.2.0 and `-std=c++23 -O3 -DNDEBUG -DTHREAD_LOCAL=thread_local -Wall -Wextra -Werror`, using the project and SoftFloat include directories. `nm -C` identifies the emitted symbol as `thunk<bank<rv64i,c,zkt>, vram<rv64i,c,zkt>, vio, rv64i_c::addiw>` at object offset `0`. In its disassembly, the `rd == x0` check at offsets `0x15–0x18` branches to construction of an illegal-instruction result; that condition derives from the compressed instruction encoding. The valid path assembles/sign-extends the 6-bit immediate, executes a 32-bit `add`, sign-extends the result with `cltq`, and stores it to the instruction-selected integer register. No branch on either integer operand's value appears in the inspected arithmetic path. This is one GCC/Windows x86-64 handler instantiation, not a full VM-dispatch audit or constant-latency proof.

### Observed machine code

- **RV32 `SLT`:** the handler compares the two register values and emits `setl` for the result (`cmp` at offset `0x2c`, `setl` at `0x30`). The conditional jump at `0x12` tests the decoded destination register (`rd == x0`) and skips the write; its condition comes from instruction bits, not either compared operand. RV64 `SLT` likewise emits `cmp`/`setl`.
- **M multiply:** RV32 `MUL` emits a register multiply (`imul`). RV64 `MULH` emits four partial `imul` instructions (offsets `0x54`, `0x5b`, `0x5f`, `0x63`) followed by shifts/adds and the sign correction's AND/subtract. The inspected `MULH` handler has an early conditional jump for the encoded `rd == x0` case; no operand-conditioned branch or data-indexed lookup was observed in the multiply/correction sequence.
- **Zbb:** RV32/RV64 `ANDN` emits `not` plus `and`; `ROL`/`ROR` emit the host rotate instructions; `REV8` emits `bswap`. The `REV8` handler has branches on the encoded operation/width (`raw`), then uses the fixed byte-swap instruction. These instructions use register-array loads/stores selected by instruction-derived register numbers, not operand-value table lookups.
- **Zcb:** the real RV32/RV64 compressed dispatcher was emitted in the object. Its decode branches are driven by the compressed instruction word. In its RV32 and RV64 `C.MUL` paths, the arithmetic is emitted as `imul` using register slots selected from instruction fields. The dispatcher also contains unrelated C/Zcb decode, memory, and trap paths; this spot check does not claim those paths have constant latency.

The check is sufficient to establish that handler-context disassembly is feasible and to record the above concrete emitted instructions for this specific compiler/target/configuration. It is not an exhaustive instruction-by-instruction disassembly of every listed encoding, nor a timing measurement.

### RV64 Zbb `ORN`/`XNOR` and word-rotate handler-context review

I additionally inspected the existing Release object `tests/CMakeFiles/zbb.dir/unit/zbb.cpp.obj` in both `build-mingw` and `build-clang-win`. CMake reports `Release` and `-O3 -DNDEBUG` for both. The configured compiler paths are `D:/Scoop/Scoop/apps/mingw-winlibs-llvm-ucrt/current/bin/g++.exe` (GCC 14.2.0, x86-64 MinGW-w64 UCRT) and `D:/Scoop/Scoop/apps/mingw-winlibs-llvm-ucrt/current/bin/clang++.exe` (Clang 19.1.1, target `x86_64-w64-windows-gnu`). GNU `objdump` from that toolchain (Binutils 2.43.1) was used with `-drwC`. `nm -C` confirms that the object contains the specialized thunk symbols below; these are emitted instruction handlers instantiated in the unit-test translation unit, not an inference from the source expression alone.

The checked handler paths are:

- `thunk<bank<rv64i,zbb>, vram<rv64i,zbb>, vio, zbb::orn>`
- `thunk<bank<rv64i,zbb>, vram<rv64i,zbb>, vio, zbb::xnor>`
- `thunk<bank<rv64i,zbb>, vram<rv64i,zbb>, vio, zbb::rotate_reg<true,true>>` (`ROLW`)
- `thunk<bank<rv64i,zbb>, vram<rv64i,zbb>, vio, zbb::rotate_reg<false,true>>` (`RORW`)
- `thunk<bank<rv64i,zbb>, vram<rv64i,zbb>, vio, zbb::rotate_imm<true>>` (`RORIW`)

In both compiler objects, `ORN` lowers to a NOT plus OR sequence, and `XNOR` to XOR plus NOT. `ROLW` and `RORW` lower to 32-bit `rol`/`ror` with the register-derived count in `cl`, followed by sign extension (`movslq` or equivalent); `RORIW` lowers to 32-bit `ror` with the instruction-derived immediate count, then sign extension. The visible conditional jump in each inspected thunk is controlled by the decoded destination register being zero (`rd == x0`), and skips the destination write. For `RORIW`, GCC emits an explicit destination-zero test before the rotate; Clang checks the destination field and takes the same destination-zero path. The register-rotate and bitwise thunks likewise branch around the write when the decoded `rd` is zero. No conditional branch controlled by the source register values or rotate result was observed in these five emitted paths.

This describes only the named handler-context paths in these two Windows x86-64 Release objects. It does not show that all guest encodings, full VM dispatch, other compiler builds, host CPUs, or execution timing are data-independent. Observing no operand-value-conditioned branch in these snippets is not a general constant-time or DIEL proof; no timing or taint experiment was performed.

## Limits

This audit establishes source dependencies and selected machine-code facts for MinGW GCC 14.2.0 and Clang 19.1.1, x86-64, `-O3 -DNDEBUG`, with the listed VM ISA bundles. It does not prove constant latency of host `imul`, `rol`/`ror`, compiler-generated code, cache behavior, or the complete VM; it does not cover LTO, different compiler releases/options, other host architectures, or every encoding. Source-level absence of a secret-derived branch is not a compiler constant-time contract. Therefore CVM makes no universal or platform-level constant-time claim for Zkt.
