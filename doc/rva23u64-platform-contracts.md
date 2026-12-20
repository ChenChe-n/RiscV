# RVA23U64 memory/platform contracts

This VM implements these platform properties within its current single-hart, serialized `step()` execution model. They describe the VM's guest-visible memory model; they do not promise host timing, external-device behavior, or concurrent multi-hart execution.

| Extension | Implemented contract | Scope and limits | Regression coverage |
|---|---|---|---|
| Ziccif | Naturally aligned 32-bit instruction fetch uses one backend word access. With C enabled, a 32-bit instruction at an address congruent to 2 modulo 4 is assembled from two aligned halfword fetches. | A second-half fetch fault is reported as an instruction fetch fault. This is a backend access property, not a host-cycle guarantee. | `ziccif_aligned_word_fetch_is_single_backend_access`, `ziccif_unaligned_32bit_instruction_uses_halfword_fetches`, `ziccif_cross_page_halfword_fetch`, `ziccif_second_half_fault_propagates`. |
| Ziccrse | An uncontended constrained LR/SC loop makes progress; each successful physical write invalidates an overlapping reservation. | The tested guarantee is single-hart and serialized. It does not model competing harts or provide host-thread atomicity. Failed writes do not spuriously invalidate a reservation. | `ziccrse_constrained_lr_sc_progress`, `host_physical_store_invalidates_lr_sc_reservation`, plus AMO/LR-SC unit cases. |
| Ziccamoa | AMO operations execute as a serialized read-modify-write on ordinary RAM; all supported W/D AMO operations are tested. | No multi-hart concurrency is modeled. MMIO is rejected before read-modify-write, so devices are not treated as atomic memory. | `amo` unit suite, including operation, alignment, and MMIO rejection cases. |
| Zicclsm | Ordinary scalar and vector RAM loads/stores support misalignment, including accesses crossing page boundaries; page faults retain the failing address and vector restart state. | This guarantee covers the VM's RAM translation/access path. It does not assert that arbitrary MMIO devices accept unaligned transactions. | `zicclsm`, `vector_memory`, `zicclsm_sv39_vector_cross_page_and_restart`, `zicclsm_sv39_unit_segment_field_cross_page_fault_and_restart`, `zicclsm_sv39_unit_segment_nonzero_vstart_cross_page_fault_mask_restart`, and `zicclsm_sv39_unit_segment_store_field_cross_page_fault_and_restart`. |
| Supm | With RV64 PMLEN=7, user-effective data addresses are pointer-masked in bare or translated mode; MPRV selects the effective data privilege, and MXR disables masking. | Instruction fetch is not masked. M-mode data accesses are not masked unless MPRV selects U; translated addresses use the retained-width sign extension. | `supm` unit suite, including `mprv_mxr_controls_tagged_load_address_on_the_real_access_path` and masked-address fault/mtval cases. |
| Zicbop | PREFETCH.I/R/W are non-faulting hints and do not perform a memory or I/O access, including when executed in U mode with an inaccessible address. | The VM does not model a prefetch cache effect. | `zicbop` unit suite and `rva23u64_u_mode_zicbop_hints_ignore_inaccessible_addresses`. |
| Zic64b | Cache-block operations use a 64-byte block size. U-mode permissions follow `menvcfg` when S-mode is absent. | The VM has no modeled data cache. Inval/clean/flush validate access and complete without a modeled cache effect; zero writes the selected 64-byte physical block through the normal memory write path. | `cmo` unit suite, RVA23 profile U-mode CBO permission checks, and device-tree block-size checks in `dtb_isa`. |
| Za64rs | LR/SC reservation sets are 8 bytes, naturally aligned, and therefore no larger than the required 64 bytes. Writes overlapping the set invalidate it. | This is a single reservation for the VM's one hart. There is no claim about multi-hart interference or host parallelism. | `za64rs_reservation_bound_and_lr_sc_d`, AMO/LR-SC invalidation tests. |

## Validation

The current MinGW GCC build and unit suite provide regression evidence:

```text
cmake --build build-softfloat-cmake -j 8
ctest --test-dir build-softfloat-cmake -L unit --output-on-failure
```

The documented limits are intentional: a single-hart emulator contract must not be read as a multi-hart coherence guarantee or a constant-time host-execution guarantee.
