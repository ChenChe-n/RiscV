#!/bin/bash
# Guest-side baseline vs 100 light ACTIVE tasks. Perf-only; never register in CTest.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PYTHON=${PYTHON:-python3}
N=${N:-100}
OUT=${OUT:-"context-storm-$(date +%Y%m%d-%H%M%S)"}
ROUNDS=${ROUNDS:-3}
DURATION=${DURATION:-30}
WARMUP=${WARMUP:-5}
SETTLE=${SETTLE:-5}
IVS=${IVS:-"1.0 0.2"}
IV_COUNT=0
for _iv in $IVS; do IV_COUNT=$((IV_COUNT + 1)); done
SAMPLES=$((IV_COUNT * ROUNDS * 3))
ABA_ROUNDS=$(((ROUNDS + 1) / 2))
BAB_ROUNDS=$((ROUNDS / 2))
BASE_PER_IV=$((ABA_ROUNDS * 2 + BAB_ROUNDS))
SWARMS_PER_IV=$((ABA_ROUNDS + BAB_ROUNDS * 2))
BASE_SAMPLES=$((IV_COUNT * BASE_PER_IV))
SWARMS=$((IV_COUNT * SWARMS_PER_IV))
EXPECTED=$((SAMPLES * DURATION + SAMPLES * WARMUP + SWARMS * SETTLE))
mkdir -p "$OUT"
exec > >(tee -a "$OUT/runner.log") 2>&1
command -v "$PYTHON" >/dev/null
command -v perl >/dev/null
printf 'CONTEXT_STORM_START date=%s n=%s rounds_per_interval=%s intervals_count=%s intervals="%s" samples=%s baseline_samples=%s swarm_samples=%s warmups=%s swarm_settles=%s duration_s=%s warmup_s=%s settle_s=%s out=%s expected_seconds=%s\n' \
    "$(date -Is)" "$N" "$ROUNDS" "$IV_COUNT" "$IVS" "$SAMPLES" "$BASE_SAMPLES" "$SWARMS" "$SAMPLES" "$SWARMS" "$DURATION" "$WARMUP" "$SETTLE" "$OUT" "$EXPECTED"

run_base() {
    label=$1 iv=$2 seconds=$3
    "$PYTHON" "$HERE/guest_cpu_bench.py" warmup "$WARMUP" | tee -a "$OUT/$label-warmup.log"
    "$PYTHON" "$HERE/guest_cpu_bench.py" measure "$DURATION" | tee -a "$OUT/$label.log"
}
run_swarm() {
    label=$1 iv=$2 seconds=$3
    "$HERE/light_swarm.sh" "$N" "$iv" >"$OUT/$label-swarm.log" 2>&1 & swarm_pid=$!
    trap 'kill "$swarm_pid" 2>/dev/null || true; wait "$swarm_pid" 2>/dev/null || true' RETURN
    # Wait until all tasks have initialized, then allow steady state.
    for _ in $(seq 1 300); do
        visible=$(grep -c '^cvm_ctx_swarm$' /proc/*/comm 2>/dev/null || true)
        visible=$(printf '%s\n' "$visible" | awk -F: '{n += $NF} END {print n+0}')
        [ "$visible" -ge "$N" ] && break
        sleep 0.1
    done
    [ "$visible" -ge "$N" ] || { echo "SWARM_STARTUP_FAIL visible=$visible requested=$N"; return 1; }
    sleep "$SETTLE"
    "$PYTHON" "$HERE/guest_cpu_bench.py" warmup "$WARMUP" | tee -a "$OUT/$label-warmup.log"
    "$PYTHON" "$HERE/guest_cpu_bench.py" measure "$DURATION" | tee -a "$OUT/$label.log"
    kill "$swarm_pid" 2>/dev/null || true
    wait "$swarm_pid" 2>/dev/null || true
    trap - RETURN
}

# Each triplet is A/B/A or B/A/B, with long measurement windows. IV (worker
# wake interval) is independent of target measurement duration.
for iv in $IVS; do
    key=${iv/./p}
    for ((r=1; r<=ROUNDS; ++r)); do
        if (( r % 2 )); then
            run_base "iv${key}-r${r}-base-a" "$iv" "$DURATION"
            run_swarm "iv${key}-r${r}-swarm" "$iv" "$DURATION"
            run_base "iv${key}-r${r}-base-b" "$iv" "$DURATION"
        else
            run_swarm "iv${key}-r${r}-swarm-a" "$iv" "$DURATION"
            run_base "iv${key}-r${r}-base" "$iv" "$DURATION"
            run_swarm "iv${key}-r${r}-swarm-b" "$iv" "$DURATION"
        fi
    done
done

echo "CONTEXT_STORM_DONE logs=$OUT"
