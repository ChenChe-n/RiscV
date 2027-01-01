# Context diagnostic console

`context_diag_linux_console` is an explicit measurement target. CMake generates
an instrumented copy of `examples/linux-console/console.cpp` under the build
tree, adds `isa::dbg_context_diag` to that copy's VM extension list, and inserts
`write_context_diag()` calls every five seconds and at normal exit. The normal
console and TTY sources and targets are unchanged. The target is
`EXCLUDE_FROM_ALL` and is not registered with CTest.

`CVM_CONSOLE_JIT=1` and `CVM_CONSOLE_RVA23=1` select the same RVA23U64 plus
vector guest profile as the `console_rva23_jit` performance benchmarks. The
measurement target does not define `CVM_CONSOLE_DEBUG_STATS`; its periodic data
comes from the explicit context diagnostic extension below.

The T0 `CTXDIAG` snapshot reports cumulative context and translation events,
including SFENCE request classes, global version bumps, scoped invalidations,
observer callbacks/fallbacks, metadata fallbacks, SATP/context changes, VA and
page-walk activity, JIT cache and native-link activity, and SYSTEM CSR fallback
counts. Compare adjacent snapshots over elapsed time for per-interval rates.
With T4 tracking enabled, `CTXPT` reports the page-table tracking totals:
`sfence_total`, clean elisions, dirty/unknown/scope-forced global fences,
avoided/forced global bumps, marked page-table pages, observer failures, and
write counts by source. T4 is off unless `CVM_CONSOLE_PT_TRACKING=1` is set;
`CTXPT` lines are emitted only when tracking is enabled.

Build it from the repository root with the same MinGW Release tree used for the
unit suites:

```powershell
cmake --build out/session/stubcache/build-on --target context_diag_linux_console -j 2
```

It writes cumulative snapshots to stderr as one line per sample:

```text
CTXDIAG sfence_vma=... sfence_all_va=... ... sfence_leaf_metadata_fallbacks=... ... system_csr_fallbacks=...
```

The complete field list and definitions are in `context_diag_stats`. A runner
can subtract successive lines and divide by elapsed sample time to get event
rates. `CVM_CONSOLE_STATS=1` also writes guest retired-step Mops to the same
stderr log. The existing file channels keep guest UART output and inbound
commands separate from counter data.

For T3 scoped SFENCE semantics, `sfence_vma` counts every legal instruction
after privilege/encoding checks, including the architectural no-op for a
noncanonical Sv39 VA. `sfence_all_va` and `sfence_all_asid` count x0 source
register encodings. `translation_version_bump_sfence` counts actual global
translation-version bumps (global x0,x0 fences and conservative fallback).
`sfence_scoped_invalidations` counts legal selective invalidation requests;
`sfence_observer_callbacks` counts JIT observer callbacks that selectively
invalidate VA and PC records; `sfence_observer_fallbacks` counts callback
failures or observer-table overflow, which conservatively bump the global
translation version. An empty observer list is not a fallback: no JIT observer
means there are no JIT-side VA/PC records to notify.
`sfence_leaf_metadata_fallbacks` counts a scoped request whose interpreter TLB,
JIT VA table, or PC sidecar had missing/inconsistent original leaf metadata;
the request then fails closed through one global mapping-epoch bump. A VA-specific
request needs each cached entry's leaf size to match precisely, while an all-VA
request does not need leaf-size metadata.
Thus an observed scoped SFENCE leaves `mapping_epoch` unchanged, while a global
fence or observer fallback advances it.

T4 page-table write tracking is opt-in and is disabled by default. A paged
`jit_vm` can enable it with `jit.enable_page_table_write_tracking()` immediately
after construction and before the first guest step or page walk. The tracker
does not discover page-table pages that were reached before activation. Enabling
advances the mapping epoch. An unknown tracker fails closed and keeps global
fences conservative; unknown is sticky after observer overflow or failure,
unobservable writable borrowed memory, JIT move/reset, or disabling an active
tracking interval. Reconstruct the memory/JIT to start a new known interval.

When tracking is enabled, a clean global SFENCE.VMA can elide its mapping-epoch
bump. Consequently, `translation_version_bump_sfence` counts actual bumps and
does not count a clean elision. A dirty or unknown scoped fence takes the global
fallback before T3 scoped invalidation or observer notification; T0's
`sfence_scoped_invalidations`, `sfence_observer_callbacks`, and
`sfence_observer_fallbacks` therefore do not describe that early fallback.
Interpreter or JIT sidecar leaf-metadata fallback is counted separately by
`sfence_leaf_metadata_fallbacks` and also advances the global mapping epoch once.
T4's `memory.page_table_tracking_counters()` snapshot distinguishes clean
elisions and dirty, unknown, and scoped causes, and reports avoided and forced
global bumps. `sfence_observer_callbacks` counts only SFENCE callbacks; PT mirror
callbacks are not included. Use both the CTXDIAG snapshot and T4 counter snapshot
for a complete measurement.

The generated console keeps page-table tracking disabled by default. To opt in
for a T4-on run, set `CVM_CONSOLE_PT_TRACKING=1`; the console enables tracking
before loading or stepping the guest and emits cumulative `CTXPT` lines beside
the `CTXDIAG` samples and at normal exit. Each `CTXPT` line includes the complete
counter snapshot, including writes by source. For T4-off runs, leave the variable
unset; CTXDIAG output remains available and no CTXPT lines are emitted.

The authoritative bitmap costs one byte per physical 4 KiB memory page, and
each paged memory object adds a 16-byte walk-observer bridge. JIT page mirrors
reuse the existing page-code flag bytes. Disabling tracking after activation
keeps global SFENCE bumps enabled and makes that tracker unknown, so it cannot
be re-enabled safely on the same memory object.

## Per-run artifacts

Use one directory per condition, for example:

```text
out/session/context-diag/baseline-68/
out/session/context-diag/select100-iv1.0/
out/session/context-diag/select100-iv0.2/
```

Each directory should retain:

| File | Contents |
| --- | --- |
| `console.stderr.log` | `[host]` Mops and cumulative `CTXDIAG` samples |
| `serial.log` | Guest UART transcript via `CVM_CONSOLE_FILEOUT` |
| `control.in` | `CVM_CONSOLE_FILEIN` command handoff file |
| `guest-proc.csv` | Timestamp, process count, cumulative `/proc/stat` ctxt and CPU fields |
| `worker-loops.csv` | Timestamp and aggregate loop completions from the Perl workers |

Run the console against the authorized disposable boot artifacts, passing the
U-Boot image and disposable disk explicitly. The caller owns the run directory
and console lifetime:

```powershell
$run = 'out/session/context-diag/baseline-68'
New-Item -ItemType Directory -Force $run | Out-Null
$env:CVM_CONSOLE_STATS = '1'
$env:CVM_CONSOLE_FILEIN = "$run/control.in"
$env:CVM_CONSOLE_FILEOUT = "$run/serial.log"
& 'out/session/stubcache/build-on/bin/context_diag_linux_console.exe' `
    'PATH_TO_AUTHORIZED/u-boot.bin' 'PATH_TO_DISPOSABLE/disk.raw' `
    2> "$run/console.stderr.log"
```

Use a separate console invocation and artifact directory for each condition.
The baseline is the idle 68-process guest. For each active case, send the
following shell script through `control.in`, replacing `IV` with `1.0` and
`0.2` respectively. Every worker blocks in the requested `select` timeout and
does no extra idle sleep; the sampler is separate from the 100 worker loops.
The guest prints `CTXGUEST` lines to UART, which the console stores in
`serial.log`.

```sh
rm -f /tmp/context-diag-worker-*.count /tmp/context-diag-worker-*.tmp
iv=IV
for id in $(seq 1 100); do
    perl -MTime::HiRes=time -e '
        my ($id, $iv) = @ARGV;
        $0 = "ctxdiag-worker-$id";
        my $loops = 0;
        my $next = time + 5;
        while (1) {
            select(undef, undef, undef, $iv);
            ++$loops;
            if (time >= $next) {
                my $tmp = "/tmp/context-diag-worker-$id.tmp";
                if (open my $fh, ">", $tmp) {
                    print {$fh} "$loops\n";
                    close $fh;
                    rename $tmp, "/tmp/context-diag-worker-$id.count";
                }
                $next = time + 5;
            }
        }
    ' "$id" "$iv" >/dev/null 2>&1 &
done
perl -MTime::HiRes=time -e '
    $| = 1;
    $0 = "ctxdiag-sampler";
    my ($prev_loops, $prev_total, $prev_idle, $prev_ctxt, $prev_t) = (0, 0, 0, 0, time);
    while (1) {
        select(undef, undef, undef, 5);
        my ($total, $idle, $ctxt) = (0, 0, 0);
        open my $stat, "<", "/proc/stat" or next;
        while (<$stat>) {
            if (/^cpu\s+(.*)/) {
                my @v = split /\s+/, $1;
                $total += $_ for @v;
                $idle = ($v[3] // 0) + ($v[4] // 0);
            } elsif (/^ctxt\s+(\d+)/) {
                $ctxt = $1;
            }
        }
        close $stat;
        opendir my $proc, "/proc" or next;
        my $procs = scalar grep { /^\d+$/ } readdir $proc;
        closedir $proc;
        my $loops = 0;
        for my $path (glob "/tmp/context-diag-worker-*.count") {
            if (open my $count, "<", $path) {
                my $line = <$count> // 0;
                close $count;
                $loops += $line;
            }
        }
        my $now = time;
        my $dt = $now - $prev_t;
        my $dtotal = $total - $prev_total;
        my $didle = $idle - $prev_idle;
        my $dloops = $loops - $prev_loops;
        printf "CTXGUEST t=%.1f procs=%d ctxt=%d ctxt_per_s=%.2f cpu_total=%d cpu_idle=%d cpu_busy_pct=%.2f loops=%d loops_per_s=%.2f\n",
            $now, $procs, $ctxt, ($ctxt - $prev_ctxt) / $dt,
            $total, $idle, ($dtotal ? 100 * ($dtotal - $didle) / $dtotal : 0),
            $loops, $dloops / $dt;
        ($prev_loops, $prev_total, $prev_idle, $prev_ctxt, $prev_t) =
            ($loops, $total, $idle, $ctxt, $now);
    }
' &
```

Stop the workers from the guest with `pkill -f '^ctxdiag-worker-'`; then use
the console exit key or command protocol to end the console cleanly. The final
`CTXDIAG` line is emitted on normal exit. Parse `CTXGUEST` records from
`serial.log` into `guest-proc.csv` and `worker-loops.csv` while retaining the
original log.

For each interval calculate/check:

* context switches per second from `CTXGUEST ctxt_per_s`;
* guest CPU busy percent from `CTXGUEST cpu_busy_pct`;
* target loops per second from `CTXGUEST loops_per_s`;
* console Mops from the interval values in `[host]` lines in `console.stderr.log`;
* each counter rate from adjacent `CTXDIAG` snapshots divided by elapsed time.

The shell command workers do not print their counts to the UART, so serial
throughput remains separately measurable. Keep the raw files above with the
result table. Do not run these commands until the lead assigns the exclusive
guest benchmark slot and confirms the disposable disk and console boundaries.
