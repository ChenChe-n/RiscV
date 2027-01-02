#!/bin/bash
# Spawn light ACTIVE tasks that repeatedly sleep briefly through select().
# The parent owns and reaps every child; no detached/idle sleepers remain.
set -eu
N=${1:-100}
IV=${2:-0.2}
case "$N:$IV" in *[!0-9.:]*) echo "invalid COUNT/INTERVAL" >&2; exit 2;; esac
PIDS=()
cleanup() {
    for pid in "${PIDS[@]}"; do kill "$pid" 2>/dev/null || true; done
    for pid in "${PIDS[@]}"; do wait "$pid" 2>/dev/null || true; done
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for ((i=0; i<N; ++i)); do
    perl -e '$0="cvm_ctx_swarm"; $iv=shift; while (1) { select(undef,undef,undef,$iv) }' "$IV" &
    PIDS+=("$!")
done
printf 'SWARM_READY requested=%d interval=%s pids=%s\n' "$N" "$IV" "${PIDS[*]}"
while :; do sleep 1; done
