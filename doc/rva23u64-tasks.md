# RVA23U64 implementation status

Target: fill the mandatory `RVA23U64` profile incrementally. Keep extensions statically gated so disabled extensions add no state, dispatch entries, or runtime checks. `Zifencei` is optional; the U profile does not require S-mode. Zihpm implements its legal minimum behavior.

## Open tasks

- [ ] **Zkt / Zvkt platform guarantees**: complete compiler, source, and generated-code review; document what timing guarantees can actually be verified. Existing audits are not a constant-time proof.
- [ ] **RVV memory conformance**: audit remaining mask and restart combinations across memory forms; ordered indexed-segment field faults and cross-page multi-byte faults now have focused restart coverage.
- [ ] **RVV overlap and EEW audit**: check each instruction's register-group overlap, masked `v0` restrictions, and agnostic behavior.
- [ ] **Remaining RVV functionality**: continue remaining floating widening/status interactions and memory exception semantics. Ordered/unordered single-width sum, min/max, and widening sum reductions are implemented for SEW=32/64 or SEW=32→64, as applicable.
- [ ] **Profile and zero-overhead acceptance**: verify the complete `RVA23U64` instruction/state/ISA matrix, then compare enabled/disabled register sizes, dispatch tables, and Release code for static removal of extension-specific checks.

## Recent completed work

- Integrated Berkeley SoftFloat through CMake and moved F/D arithmetic to bit-pattern APIs.
- Added broad scalar RVA23 support and RVV state, integer, floating, and memory functionality; see source tests for per-instruction coverage.
- Added RVV whole-register moves, `vrgatherei16.vv`, `vfslide1up/down.vf`, floating scalar moves, `vfwadd/vfwsub` narrow-/wide-source forms, `vfwmul.vv/.vf`, and `vfwmacc/vfwnmacc/vfwmsac/vfwnmsac.vv/.vf`.
- Added ordered indexed NF=1 `vloxei*`/`vsoxei*` handlers and tests for all index EEW/data SEW combinations, ordering, masks, `vstart`, overlap, illegal encodings, static gating, and Supm/Sv39 fault restart. Added unit-stride segment-store field fault/restart coverage, including exact `mtval`, partial field commits, nonzero `vstart`, and masked-lane restart. Added ordered indexed-segment field-fault/restart coverage and SEW=16 cross-page load/store fault-address and restart coverage, including the implementation’s split-store partial-byte behavior. Existing Sv39 coverage also checks unit-stride, strided, indexed, and segment accesses.
- Added single-width `vfredosum/usum.vs`, `vfredmin/max.vs`, and widening `vfwredosum/vfwredusum.vs`, with SoftFloat flags/rounding, mask/seed behavior, overlap, tail, legality, and static-gating tests. Added independent RMM tie cases, FCSR CSR-alias-to-vector-operation coverage, and generated OF/UF flag cases with sticky-flag and frm preservation checks. A fixed-point audit found no missing instruction family among the reviewed RVV 1.0 operations. Added mstatus/sstatus tests for VS/SD behavior with and without V.
- Implemented the RVV `VFUNARY1` family: `vfrec7.v`, `vfrsqrt7.v`, and `vfclass.v`; retained `vfsqrt.v`. Added SEW=32/64 approximation-table, boundary, special-value, flags, mask/vstart/overlap, encoding, and static-gating coverage.
- Implemented `vfsgnj.vv/.vf`, `vfsgnjn.vv/.vf`, and `vfsgnjx.vv/.vf` as bitwise operations. Tests cover SEW=32/64, NaN payload preservation, mask/vstart/tail behavior, unchanged flags, encoding, and static gating.

## Latest validation

G++ `vector_memory` build and focused CTest passed (**1/1**, 2026-12-20) after ordered indexed, ordered indexed-segment, segment-store, and cross-page element coverage. A full build was attempted; MinGW G++ failed compiling the unrelated `vector_float` test object (`too many sections`), so the full suite was not rerun for this change. G++ gating and `rva23_profile` CTests also passed (**2/2**, 2026-12-20); current gate checks cover compile-time register and dispatch-table sizing for selected extensions. The prior full unit suite passed **41/41** before this change.

Platform notes: [rva23u64-platform-contracts.md](rva23u64-platform-contracts.md), [zkt-audit.md](zkt-audit.md).
