#!/usr/bin/env python3
"""Fixed-work CPU loop with guest scheduler/task accounting for context storms."""

import os
import resource
import sys
import time

SWARM_COMM = "cvm_ctx_swarm"
CLK_TCK = os.sysconf(os.sysconf_names["SC_CLK_TCK"])


def proc_stat():
    ctxt = processes = 0
    cpu = []
    with open("/proc/stat", encoding="ascii") as f:
        for line in f:
            if line.startswith("cpu "):
                cpu = [int(x) for x in line.split()[1:]]
            elif line.startswith("ctxt "):
                ctxt = int(line.split()[1])
            elif line.startswith("processes "):
                processes = int(line.split()[1])
    return ctxt, processes, cpu


def swarm_ticks():
    ticks = count = 0
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            raw = open("/proc/%s/stat" % name, "rb").read().decode("ascii", "replace")
        except OSError:
            continue
        end = raw.rfind(")")
        if end < 0 or raw[raw.find("(") + 1:end] != SWARM_COMM:
            continue
        fields = raw[end + 2:].split()
        try:
            ticks += int(fields[11]) + int(fields[12])
            count += 1
        except (IndexError, ValueError):
            pass
    return ticks, count


def cpu_delta(before, after):
    # /proc/stat: user, nice, system, idle, iowait, irq, softirq, ...
    delta = [b - a for a, b in zip(before, after)]
    return delta, sum(delta[:3]) + delta[5] if len(delta) > 5 else 0


def loop(seconds):
    x = 0x12345678
    loops = 0
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        for _ in range(50_000):
            x = (x * 1_103_515_245 + 12_345) & 0xFFFFFFFF
            loops += 1
    return loops, x


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in ("warmup", "measure"):
        raise SystemExit("usage: guest_cpu_bench.py warmup|measure SECONDS")
    mode = sys.argv[1]
    seconds = float(sys.argv[2])
    if seconds <= 0:
        raise SystemExit("SECONDS must be positive")
    if mode == "warmup":
        loops, checksum = loop(seconds)
        print("WARMUP seconds=%.3f loops=%d checksum=%d" % (seconds, loops, checksum), flush=True)
        return

    ctxt0, fork0, cpu0 = proc_stat()
    task0, tasks0 = swarm_ticks()
    self_cpu0 = resource.getrusage(resource.RUSAGE_SELF)
    procs0 = len([p for p in os.listdir("/proc") if p.isdigit()])
    start = time.monotonic()
    loops, checksum = loop(seconds)
    elapsed = time.monotonic() - start
    task1, tasks1 = swarm_ticks()
    self_cpu1 = resource.getrusage(resource.RUSAGE_SELF)
    ctxt1, fork1, cpu1 = proc_stat()
    procs1 = len([p for p in os.listdir("/proc") if p.isdigit()])
    delta, busy = cpu_delta(cpu0, cpu1)
    self_cpu_s = ((self_cpu1.ru_utime + self_cpu1.ru_stime) -
                  (self_cpu0.ru_utime + self_cpu0.ru_stime))
    load = open("/proc/loadavg", encoding="ascii").read().strip()
    print(
        "MEASURE seconds=%.4f loops=%d loops_per_s=%.2f checksum=%d "
        "ctxt_delta=%d ctxt_per_s=%.2f forks_delta=%d procs_before=%d procs_after=%d "
        "target_cpu_s=%.4f loops_per_target_cpu_s=%.2f swarm_tasks=%d "
        "swarm_cpu_ticks=%d swarm_cpu_s=%.4f cpu_user=%d cpu_system=%d "
        "cpu_idle=%d cpu_iowait=%d cpu_irq=%d cpu_busy=%d loadavg=%s"
        % (elapsed, loops, loops / elapsed, checksum, ctxt1 - ctxt0,
           (ctxt1 - ctxt0) / elapsed, fork1 - fork0, procs0, procs1,
           self_cpu_s, loops / self_cpu_s if self_cpu_s > 0 else 0.0,
           min(tasks0, tasks1), task1 - task0, (task1 - task0) / CLK_TCK,
           delta[0], delta[2], delta[3], delta[4], delta[5], busy, load),
        flush=True,
    )


if __name__ == "__main__":
    main()
