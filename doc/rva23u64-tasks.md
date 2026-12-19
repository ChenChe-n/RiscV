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
- Added ordered indexed loads/stores and segment memory handlers with ordering, legality, mask, overlap, fault/restart, and static-gating coverage. Added segment field-fault and cross-page multi-byte restart cases.
- Implemented `vl1re*`–`vl8re*` and `vs1r`–`vs8r` whole-register memory operations. Tests cover every supported EEW and register count, alignment/reserved encodings, independence from `vl`/`vtype`, `vstart >= EVL` no-op behavior, and load/store memory-fault restart. Masked vector stores and indexed memory operations reject source-group overlap with `v0`; indexed stores reject overlapping data/index groups with differing EEWs. `vlm`/`vsm` now have Sv39 page-fault and `vstart` restart coverage.
- Fractional-EMUL unit-stride, strided, and fault-only-first segment loads now agnostic-fill the physical-register tail; indexed segment tails already covered this extent. Tests cover e32,mf2 across all three load forms, including fault-only-first `vl` shortening after a suppressed segment fault.
- Base FP64→FP32 narrowing tests cover all five rounding modes and NX; the `RVA23U64` profile integration test exercises FP32→FP64 and FP64→FP32 through instruction dispatch and checks NV/NX.
- `gating` verifies V-disabled state and dispatch absence plus enabled-state/table growth; selected scalar extensions have similar checks. Tests also cover mstatus/sstatus VS and SD behavior.

## Latest validation

Full G++ build and unit CTest passed **41/41** on 2026-12-20. The run includes whole-register memory and source-overlap checks, fractional-EMUL segment tails and FOF restart, all-frm narrowing, profile conversion, RVV memory restart, and static-gating coverage. MinGW GCC uses `-Wa,-mbig-obj` for the large `vector_float` test translation unit.

Platform notes: [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md), [zkt-audit.md](zkt-audit.md).
