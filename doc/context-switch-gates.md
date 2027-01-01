# Context-switch and JIT-invalidation gates

This document defines correctness and performance gates for work that changes
SATP/context selection, SFENCE.VMA handling, mappings, code invalidation, native
links, or their counters. The scripts in `tests/benchmark/context_storm/` are
manual performance tools; none are registered with CTest.

## Test inventory

Current deterministic coverage is split across these unit executables:

- `unit.jit.control.context_reuse`: two address spaces sharing code while
  mapping one data VA differently; A/B/A reuse; native-link target retargeting;
  PTE edit followed by global SFENCE; physical code-write invalidation.
- `unit.jit.memory.context_token`: exact context/permission tokens, SFENCE and
  PMP invalidation, mapping generation changes, and 700 token issues to prove
  eviction beyond the 256-entry registry does not reuse tokens.
- `unit.jit.control.native_branch`: PTE remap, SFENCE, cross-page links,
  unmapped target faults, and borrowed executable-page replacement.
- `unit.jit.memory.write_hook`: code-write hook ranges and notification
  filtering.
- `unit.jit.control.context_storm`: twelve actual Sv39 roots alternated in
  ascending and descending order; identical code/data VAs resolve to
  context-specific PAs; PTE replacement plus SFENCE and borrowed backing-page
  replacement are checked by executed JIT loads.
- `unit.jit.control.context_diag` (owned by T0): counter correctness for the
  optional diagnostic extension. The snapshot is available at
  `vm.debug().context_diag.value` when `isa::dbg_context_diag` is in the
  extension list. T4 page-table counters are available from
  `vm.mem().page_table_tracking_counters()`.

The test suite does not encode unmerged API semantics as expected failures.
T1-T4 are integrated on the current main base; keep deterministic tests aligned
with those public semantics as later changes land.

## Routine gates

Every change to context or invalidation code should run the affected unit set
in both JIT modes, followed by the full unit suite before merge:

```sh
cmake --build out/build/<mode> --target jit_control_context_storm jit_control_context_reuse jit_control_native_branch jit_memory_context_token jit_memory_write_hook jit_control_context_diag
ctest --test-dir out/build/<mode> --output-on-failure -L unit -R 'unit\.jit\.(control\.(context_storm|context_reuse|native_branch|context_diag)|memory\.(context_token|write_hook))'
cmake --build out/build/<mode> --target unit-tests
ctest --test-dir out/build/<mode> --output-on-failure -L unit -j
```

Run once with JIT enabled and once with JIT disabled. On Windows the expected
baseline is 103 pass plus 5 environment skips (108 registered). On Linux, keep
the existing baseline failures distinct from new failures: `unit.jit.control_tlb_retry`,
`unit.jit.control_fast_path`, and `unit.jit.x64_math_ext`; five guest-dependent
tests are expected skips. A gate report must list exact counts, names, and
whether each failure existed on the same base revision.

Counter assertions belong in deterministic unit tests only when they prove an
invariant (for example, an A/B/A hit does not create another translation, a
global fence invalidates every context, or an evicted token is not reused).
Do not use elapsed-time assertions in CTest. Scheduler and page-walk counters
are diagnostic evidence, not a substitute for checking the returned value,
trap, or active physical mapping.

## Manual performance suite

The guest runner has two scheduler-storm intensities: 100 Perl `select()` loops
with a 1.0-second and 0.2-second wake interval. Each target measurement lasts
30 seconds by default (configurable with `DURATION`), after a five-second
warmup and five seconds of swarm steady state. Three A/B/A or B/A/B triplets
run at each interval. The script prints the expected total duration before it
starts (670 seconds, about 11m10s at defaults, excluding guest boot/login).
The default order is 4 A/B/A triplets and 2 B/A/B triplets: 10 baseline windows,
8 swarm windows, 18 warmups, and 8 swarm settles. These are
lightweight active tasks; the swarm script owns and reaps its children and does
not leave detached idle sleepers. Raw per-sample output is kept in a
timestamped result directory. `guest_cpu_bench.py` records target loops/s,
target CPU seconds, loops per target CPU second, guest context switches/s,
process/fork deltas, guest CPU tick deltas, load average, and swarm task CPU
ticks/count.

Build the clean throughput target separately from the explicit diagnostic pair.
The throughput target is generated from final main's `console.cpp` with
target-specific compile definitions exactly `CVM_CONSOLE_RVA23=1` and
`CVM_CONSOLE_JIT=1`, plus the
production `terminal.cpp` and platform network source; it has no
`CVM_CONSOLE_DEBUG_STATS` and no `isa::dbg_context_diag`. It reads
`CVM_T4_TRACKING` once immediately after JIT construction and before firmware
loading or a page walk. Unset, empty, or `0` prints and flushes one
`[ctx-config] T4=off` line. Any other nonempty value prints and flushes
`[ctx-config] T4=on` after enabling tracking; enable failure prints an error and
exits before firmware load. Both modes use this same binary and code layout.

```powershell
cmake --build E:\temp\t5-final-throughput --target context_storm_throughput_console console_rva23_jit --parallel 2
```

Use `E:\temp\t5-final-throughput\bin\context_storm_throughput_console.exe`
for the T5 generated throughput copy and
`E:\temp\t5-final-throughput\examples\linux-console\console_rva23_jit.exe`
for the unmodified production console target. Baseline anchors `e7d4701` and
`c6df4ae9cb34637a4c4bb1839c15a2a23295c4f9` must each be configured in their own
E: build directory with MinGW Release, examples ON, tests OFF, and built using
only `console_rva23_jit`; those binaries predate the T4 API and are marked
T4-unsupported. Record source commit, exact compiler/build flags, path, size,
and SHA-256 for each binary. Pair e7, c6, final T4-off, and final T4-on in the
same schedule, preserving every raw sample. Throughput acceptance uses the
non-CTXDIAG binaries only.

Build the explicit diagnostic pair from integrated main with the exact targets
below. Both generated console copies include `isa::dbg_context_diag` and print
`write_context_diag(std::cerr, m.debug())` plus complete `CTXPT` page-table
counter snapshots every stats interval and at exit. `context_storm_console_t4_off` leaves tracking at
its default-off state. `context_storm_console_t4_on` calls
`m.enable_page_table_write_tracking(true)` immediately after JIT VM construction,
before firmware loading or any guest step/page walk; it exits before loading
firmware if enablement fails and logs an activation marker. These are opt-in,
`EXCLUDE_FROM_ALL` targets and are not registered with CTest:

```powershell
cmake --preset gcc
cmake --build out/build/gcc --target context_storm_console_t4_off context_storm_console_t4_on --parallel 2
```

Use `out/build/gcc/bin/context_storm_console_t4_off.exe` for T4-off and
`out/build/gcc/bin/context_storm_console_t4_on.exe` for T4-on. The runner
records the selected executable's SHA-256 and size in `console-build.txt`.
CTXDIAG is compile-time instrumentation: the generated pair includes
`isa::dbg_context_diag`, and snapshots are read-only at
`m.debug().context_diag.value`; emitted `CTXDIAG` lines come from
`write_context_diag`. T4 counters are emitted in `CTXPT` lines from
`m.mem().page_table_tracking_counters()`. These generated targets have
diagnostic instrumentation overhead and are for mechanism/counter comparisons;
use an unmodified integrated-main console for final throughput acceptance.

Log in interactively; after the strong `root@localhost:~# ` marker appears in
FILEOUT, the runner stages each guest script through small FILEIN commands and
waits for a distinct acknowledgment before sending the next chunk. For each
script, the guest checks exact byte count and SHA-256 against the host source;
success/failure and the verified values appear in `console-fileout.log` and the
runner output. The source disk is SHA-256/size checked against the approved
current-main image, copied to the new result directory, and only that disposable
copy is passed to the console. No SSH connection is used during the campaign:

```powershell
python D:\temp\cvm-amophys\tests\benchmark\context_storm\console_host_runner.py `
  --console D:\temp\cvm-amophys\out\build\gcc\bin\context_storm_console_t4_off.exe `
  --console-source-commit ff7719dd7a5cfb87e6251157bf1ace3471a8712d `
  --opensbi D:\mcmod\cvm\.disks\fw_dynamic.bin `
  --uboot D:\mcmod\cvm\.disks\u-boot.bin `
  --disk D:\mcmod\cvm\.disks\test-disk.raw `
  --out D:\temp\ctx-storm-results\pilot-01 `
  --stage-dir D:\temp\cvm-amophys\tests\benchmark\context_storm `
  --shell-marker 'root@localhost:~# ' `
  --timeout 600 `
  --guest-command 'cd /tmp/context_storm && IVS="1.0" ROUNDS=1 DURATION=30 WARMUP=5 SETTLE=5 ./run_abba.sh'
```

After the pilot is reviewed, the full campaign uses a fresh empty output path,
`--timeout 1800`, and the default `run_abba.sh` settings:

```powershell
python D:\temp\cvm-amophys\tests\benchmark\context_storm\console_host_runner.py `
  --console D:\temp\cvm-amophys\out\build\gcc\bin\context_storm_console_t4_on.exe `
  --console-source-commit ff7719dd7a5cfb87e6251157bf1ace3471a8712d `
  --opensbi D:\mcmod\cvm\.disks\fw_dynamic.bin `
  --uboot D:\mcmod\cvm\.disks\u-boot.bin `
  --disk D:\mcmod\cvm\.disks\test-disk.raw `
  --out D:\temp\ctx-storm-results\full-01 `
  --stage-dir D:\temp\cvm-amophys\tests\benchmark\context_storm `
  --shell-marker 'root@localhost:~# ' `
  --timeout 1800 `
  --guest-command 'bash /tmp/context_storm/run_abba.sh'
```

The canonical runner sets `CVM_CONSOLE_FILEIN`, `CVM_CONSOLE_FILEOUT`, and
`CVM_CONSOLE_STATS=1`; stderr is preserved as `console-stats.log`, guest serial
output as `console-fileout.log`, and Windows host samples as `host-samples.csv`.
The host collector records process CPU cores, whole-host CPU busy percentage,
Windows memory-load percentage, and available physical memory. Windows has no
Unix-style load average, so the report uses those native system-pressure
signals. Guest-side `/proc` metrics are gathered by the benchmark itself. The
pilot has 3 measured windows and 1 swarm settle: 110 seconds after login/staging,
with a 600-second total timeout. The full run has 18 windows and 8 settles: 670
seconds after login/staging, with a 1800-second timeout. Each output directory
includes the verified disposable disk image (3,221,225,472 bytes),
`console-build.txt`, serial and stats logs, host CSV, and raw per-window guest
logs. The CSV is about 10 KB for the pilot and 60 KB for the full run; the
remaining logs are expected to stay below 1 MB in addition to the disk copy.

FILEOUT and console-stats logging add serial/file I/O during the emulator run;
retain those artifacts and do not compare them with a non-console host benchmark
as if they had identical I/O. Do not append an extra interactive console
benchmark during the scheduler measurement. Any comparison that can compete for
the emulator host requires a unique benchmark slot from the lead. Image copy,
warmup, sampling, and result collection happen only after that slot is granted.

Optional future control: 100 sleeping threads in one process can distinguish
address-space/SFENCE costs from task-switch costs. It is not part of the initial
gate until its workload and CPU accounting are comparable to the process swarm.

## Performance interpretation

Use paired samples and report each triplet, medians, means, win counts, host
CPU/load, and per-task calibration. Normalize expected target throughput by the
measured target CPU share (`loops_per_target_cpu_s`); do not treat a wall-clock
throughput change as a JIT regression if the target received a different CPU
share. Compare 1.0-second and 0.2-second intervals independently and keep all
raw logs.

Pilot sanity references from the old e7 console (not final-candidate acceptance
values) are 366–374 Mops and 120–127k target loops/s for baseline; at 1.0s
interval, about 276 Mops and 90k loops/s for the 100-task storm, with about 190
guest context switches/s after accounting for worker CPU. Earlier 0.2s observations
from that setup were about 48.6k loops/s against a pure CPU-share estimate of
75–79k; treat them as historical and re-establish all values on the integrated
revision and host.
Basic unit tests remain free of wall-clock thresholds.

## Integration closeout

After T0-T4 land, independently run full OFF/ON unit suites, the context/JIT
stress tests above, and paired perf runs on the integrated main commit. Include
revision IDs, commands, pass/fail/skip totals, raw result paths, host state, and
known baseline failures. Do not merge or rewrite production changes from this
gate branch; the lead owns integration and merge decisions.
