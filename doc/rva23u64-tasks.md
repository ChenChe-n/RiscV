# RVA23U64 implementation status

Target: fill the mandatory `RVA23U64` profile incrementally. Keep extensions statically gated so disabled extensions add no state, dispatch entries, or runtime checks. `Zifencei` is optional; the U profile does not require S-mode. Zihpm implements its legal minimum behavior.

## Open tasks

- [ ] **Zkt / Zvkt platform guarantees**: complete compiler, source, and generated-code review; document what timing guarantees can actually be verified. Existing audits are not a constant-time proof.
- [ ] **RVV memory conformance**: audit remaining mask and restart combinations across memory forms; ordered indexed-segment field faults and cross-page multi-byte faults now have focused restart coverage.
- [ ] **RVV overlap and EEW audit**: check each instruction's register-group overlap, masked `v0` restrictions, and agnostic behavior.
- [ ] **Remaining RVV functionality**: continue auditing memory exception semantics and instruction interactions. Base `vfwcvt.f.f.v`/`vfncvt.f.f.w` now support FP32↔FP64 with D; Zvfhmin provides FP16↔FP32. Ordered/unordered single-width sum, min/max, and widening sum reductions are also implemented.
- [ ] **Profile and zero-overhead acceptance**: finish the `RVA23U64` instruction/state/ISA matrix and Release-code inspection. `gating` now directly verifies V-disabled state and `vsetvli` dispatch absence, plus enabled-state/table growth; selected scalar extensions have similar checks.

## Recent completed work

- Integrated Berkeley SoftFloat through CMake and moved F/D arithmetic to bit-pattern APIs.
- Added broad scalar RVA23 support and RVV state, integer, floating, and memory functionality; see source tests for per-instruction coverage.
- Added RVV whole-register moves, `vrgatherei16.vv`, `vfslide1up/down.vf`, floating scalar moves, base FP32↔FP64 `vfwcvt.f.f.v`/`vfncvt.f.f.w` alongside Zvfhmin FP16↔FP32 forms, `vfwadd/vfwsub` narrow-/wide-source forms, `vfwmul.vv/.vf`, and `vfwmacc/vfwnmacc/vfwmsac/vfwnmsac.vv/.vf`.
- Added ordered indexed NF=1 `vloxei*`/`vsoxei*` handlers and tests for all index EEW/data SEW combinations, ordering, masks, `vstart`, overlap, illegal encodings, static gating, and Supm/Sv39 fault restart. Added unit-stride segment-store field fault/restart coverage, including exact `mtval`, partial field commits, nonzero `vstart`, and masked-lane restart. Added ordered indexed-segment field-fault/restart coverage and SEW=16 cross-page load/store fault-address and restart coverage, including the implementation’s split-store partial-byte behavior. Existing Sv39 coverage also checks unit-stride, strided, indexed, and segment accesses.
- Added single-width `vfredosum/usum.vs`, `vfredmin/max.vs`, and widening `vfwredosum/vfwredusum.vs`, with SoftFloat flags/rounding, mask/seed behavior, overlap, tail, legality, and static-gating tests. Added independent RMM tie cases, FCSR CSR-alias-to-vector-operation coverage, and generated OF/UF flag cases with sticky-flag and frm preservation checks. A fixed-point audit found no missing instruction family among the reviewed RVV 1.0 operations. Added mstatus/sstatus tests for VS/SD behavior with and without V.
- Implemented the RVV `VFUNARY1` family: `vfrec7.v`, `vfrsqrt7.v`, and `vfclass.v`; retained `vfsqrt.v`. Added SEW=32/64 approximation-table, boundary, special-value, flags, mask/vstart/overlap, encoding, and static-gating coverage.
- Implemented `vfsgnj.vv/.vf`, `vfsgnjn.vv/.vf`, and `vfsgnjx.vv/.vf` as bitwise operations. Tests cover SEW=32/64, NaN payload preservation, mask/vstart/tail behavior, unchanged flags, encoding, and static gating.

## Latest validation

Full G++ build and unit CTest passed (**41/41**, 2026-12-20), including base FP32↔FP64 vector conversion, masked segment-load legality, ordered indexed, segment-store, cross-page memory coverage, and V state/dispatch gate assertions. `gating` and `rva23_profile` are included in that run. Added MinGW-GCC `-Wa,-mbig-obj` for `vector_float` to handle its COFF section count; compile-time size and dispatch checks currently cover selected extensions.

Platform notes: [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md), [zkt-audit.md](zkt-audit.md).
