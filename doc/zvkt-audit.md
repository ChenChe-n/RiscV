# Zvkt DIEL audit

## Normative scope

The implemented contract is checked against the official [RISC-V Vector Crypto specification, §32.1.2.15](https://docs.riscv.org/reference/isa/v20260120/unpriv/vector-crypto.html). Zvkt requires DIEL for all implemented instructions in its lists:

- all Zvbb and Zvbc instructions;
- the listed RVV add/sub, carry, compare, copy, extend, logical, multiply, multiply-add, merge, permute, shift, and slide instructions.

DIEL applies to every data operand, including elements outside the active body and masked-off lanes. `vl`, `vtype`, and a mask used to control execution are excluded. Gather indices and the `rs1` slide amount in `vslide[up|down].vx` are explicitly control operands and are excluded. This is a latency contract, not only a source-level no-branch rule.

CVM currently registers the Zvbb family and the listed base RVV families. No Zvbc `vclmul` handler or registration was found; this audit does not claim Zvbc support. `isa::zvkt` is compile-time metadata and does not itself prove that an execution path meets DIEL.

## Current evidence

- `zvbb.hpp` implements count-leading/trailing/population using fixed SWAR arithmetic. The G++ Release RV64 unary handler spot check found no `BSR`, `TZCNT`, `LZCNT`, or `POPCNT` instruction in the inspected function range. This only records generated instructions; it is not a host timing proof.
- The shared RVV `shift` handler in `vector.hpp` implements `vsll`, `vsrl`, and `vsra` for `.vv/.vx/.vi`. It now uses 3/4/5/6 fixed-distance stages for SEW 8/16/32/64, with shift-amount bits selecting candidates. A MinGW GCC 14.2 `-O3 -DNDEBUG` RV64 `vsll.vv` stage spot check showed immediate shifts and `cmov`, with no variable-count shift inside the inspected stage. The handler still has branches for configuration, loop control, and masking. This generated-code spot check does not establish operand-independent latency on every host CPU or compiler.
- Zvbb `vrol`/`vror` and `vwsll` plus RVV `vnsrl`/`vnsra` now use fixed-distance stages when `isa::zvkt` is statically enabled. Their non-Zvkt paths retain the prior operations. G++ 14.2 x86-64 Release spot checks of RV64 rotate, widening shift, and `vnsra.wv` stages showed fixed-distance shifts and conditional moves, with no variable-count shift inside inspected stages. This does not establish operand-independent latency on every host CPU or compiler.
- RVV multiply paths now select a fixed-round shift/add primitive when `isa::zvkt` is statically present. The primitive runs SEW rounds for 8/16/32/64-bit unsigned products; signed high-half and widening products use mask-based correction. The disabled path keeps the original native arithmetic behind `if constexpr`, with no runtime extension check. Tests cover low/high and widening products, integer MAC, widening MAC, vv/vx forms, all supported SEWs, and signedness boundaries.
- RVV integer comparison result bits use a mask-select writeback when `isa::zvkt` is statically present; builds without Zvkt retain the prior conditional write. Functional tests cover SEW 8/16/32/64, supported `.vv/.vx/.vi` forms, signed and unsigned boundaries, masking, `vstart`, and tail semantics. In the G++ 14.2 x86-64 Release PE binary `build-zvkt-gcc/bin/vector_compare.exe`, the representative RV64 `vmseq.vv` thunk (`compare_kind=equal`, `form=vv`, symbol `0x14007b640`) emits `cmp`/`sete` for the element comparison and `and`/`or` for mask-bit writeback. The inspected path has no conditional jump on the comparison result; the conditional at `0x14007b82c` follows a bit test of the `v0` execution mask, which Zvkt excludes as a control operand. Loop, legality, and mask-control branches remain. This is one compiler/host/form spot check, not a general DIEL or timing proof.
- `vmadc` and `vmsbc` now use bitwise carry/borrow formulas when `isa::zvkt` is statically present. Their original comparison path remains for builds without Zvkt. Boundary tests cover SEW 8/16/32/64, `.vv/.vx`, and carry/borrow-in enabled and disabled. A G++ 14.2 x86-64 Release disassembly spot check of the `vmadc/vmsbc` RV64 handlers found no conditional jump in the carry/borrow result computation or mask-bit writeback; remaining branches serve decode, legality, masking, and loop control. This does not establish fixed latency on other targets or on every host.
- The fixed-multiply primitive uses no data-dependent source branch or lookup. Its unit object disassembly contains no `mul`/`imul` in the runtime helper test, but this does not classify every emitted instruction in each handler or establish host operand-independent latency.
- Existing tests cover instruction results, masks, `vstart`, overlap, and edge values. Functional tests do not prove DIEL.

## Limits and next work

No general Zvkt DIEL claim is made. The multiplication change is functionally verified, but per-handler generated-code classification and host latency evaluation remain open. Continue the family audit over the full normative list, including inactive-lane data operands, then review each supported compiler/host target and obtain timing evidence where the target ISA does not itself define fixed latency. Do not infer DIEL from the presence of the `zvkt` tag or from absence of obvious C++ branches.
