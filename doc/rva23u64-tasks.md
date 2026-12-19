# RVA23U64 implementation status

Target: incrementally complete mandatory `RVA23U64` support. Keep extensions statically gated so disabled features add no state, dispatch entries, or runtime checks. `Zifencei` is optional, S-mode is not required, and Zihpm implements its legal minimum.

## Open tasks

- [ ] **Zkt / Zvkt guarantees**: review compiler, source, and generated code; document verifiable timing properties. Existing audits are not a constant-time proof.
- [ ] **RVV memory and restart semantics**: finish the mask, fault, `vstart`, segment, and cross-page interaction matrix.
- [ ] **RVV overlap and EEW**: audit register-group overlap, `v0` restrictions, and tail/mask agnostic behavior across instruction families.
- [ ] **Profile acceptance**: the extension bundle contains the mandatory RVA23U64 v1.0 labels; finish the instruction/state/CSR behavior matrix and inspect Release output for static-gating overhead. The current profile test is a smoke test, not full conformance evidence.

## Implemented and covered

- Integrated Berkeley SoftFloat through CMake and moved scalar F/D arithmetic to bit-pattern APIs.
- Implemented broad RVA23 scalar support and RVV state, integer, floating-point, and memory functionality. See unit tests for per-instruction coverage.
- RVV additions include whole-register moves, `vrgatherei16`, slide and scalar-move forms, FP32↔FP64 and Zvfhmin FP16↔FP32 conversions, widening arithmetic and fused operations, reductions, unary approximation/classification, and bitwise sign injection.
- Added ordered indexed loads/stores and segment memory handlers with ordering, legality, mask, overlap, fault/restart, and static-gating coverage. Added segment field-fault and cross-page multi-byte restart cases. Indexed segment store tests also cover partially overlapping, differently sized register groups and a disjoint legal case.
- Masked integer/floating RVV handlers now reject wider source operands in `v0`, while same-EEW aliases and unmasked `v0` sources remain valid. Zvbb masked operations also reject `v0` as a data source when it is simultaneously read as the EEW=1 mask; unmasked `v0` data sources remain legal. Added `vrgatherei16` mixed-EEW source overlap checks, widening `.wv` overlap checks, and indexed-store source checks, with representative legal/illegal encoding tests. `vcompress.vm` tests also reject destination overlap with either the packed data group or selection mask.
- Zvbb count helpers now use `<bit>` operations instead of input-terminated loops; rotate formulas avoid the data-dependent zero-shift branch. Boundary tests cover zero, single-bit, high-bit, and all-ones inputs for every SEW. The complete Zvkt source/compiler timing audit remains open.
- Implemented `vl1re*`–`vl8re*` and `vs1r`–`vs8r` whole-register memory operations. Tests cover every supported EEW and register count, alignment/reserved encodings, independence from `vl`/`vtype`, `vstart >= EVL` no-op behavior, and load/store memory-fault restart. Ordinary unit-stride `vle8`/`vse8` tests now cover `vstart == vl` and `vstart > vl`, including no memory access and preservation of the entire load destination under `vta=1`. Masked vector stores and indexed memory operations reject source-group overlap with `v0`; indexed stores reject overlapping data/index groups with differing EEWs. `vlm`/`vsm` now have Sv39 page-fault and `vstart` restart coverage.
- Fractional-EMUL unit-stride, strided, and fault-only-first segment loads now agnostic-fill the physical-register tail; indexed segment tails already covered this extent. Tests cover e32,mf2 across all three load forms, including fault-only-first `vl` shortening after a suppressed segment fault.
- Base FP64→FP32 narrowing tests cover all five rounding modes and NX; the `RVA23U64` profile integration test exercises FP32→FP64 and FP64→FP32 through instruction dispatch and checks NV/NX.
- `gating` verifies V-disabled state and dispatch absence plus enabled-state/table growth; selected scalar extensions have similar checks. Tests also cover mstatus/sstatus VS and SD behavior.

## Latest validation

Incremental G++ builds for `zvbb`, `vector_integer`, and `vector_memory` succeeded; the full unit CTest passed **41/41** on 2026-12-20. The run includes masked Zvbb `v0` source legality, `vcompress.vm` destination overlap, indexed segment partial overlap, and unit-stride `vstart >= vl` no-access cases, alongside the previously listed coverage. MinGW GCC uses `-Wa,-mbig-obj` for the large `vector_float` test translation unit.

Platform notes: [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md), [zkt-audit.md](zkt-audit.md).
