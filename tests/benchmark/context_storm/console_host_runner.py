#!/usr/bin/env python3
"""Windows-native one-console runner for the context-storm guest suite.

The runner always boots a disposable copy of the supplied image, uses the
console's FILEIN/FILEOUT channels, writes stderr to console-stats.log, and
records host CPU/process/memory samples. It never changes the source image.
The operator logs in at the console; after `--shell-marker` appears in FILEOUT,
the configured guest command is sent through FILEIN.
"""

import argparse
import base64
import ctypes
from ctypes import wintypes
import csv
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

EXPECTED_DISK_SHA256 = "7A8FF8C2D0919D781AD3D077595E7096EEDE99A0AABDDC3BE809F8DF281946BD"
EXPECTED_DISK_BYTES = 3_221_225_472


class FILETIME(ctypes.Structure):
    _fields_ = (("low", wintypes.DWORD), ("high", wintypes.DWORD))


class MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = (
        ("dwLength", wintypes.DWORD), ("dwMemoryLoad", wintypes.DWORD),
        ("ullTotalPhys", ctypes.c_ulonglong), ("ullAvailPhys", ctypes.c_ulonglong),
        ("ullTotalPageFile", ctypes.c_ulonglong), ("ullAvailPageFile", ctypes.c_ulonglong),
        ("ullTotalVirtual", ctypes.c_ulonglong), ("ullAvailVirtual", ctypes.c_ulonglong),
        ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
    )


kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
GetSystemTimes = kernel32.GetSystemTimes
GetSystemTimes.argtypes = (ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME))
GetSystemTimes.restype = wintypes.BOOL
GetProcessTimes = kernel32.GetProcessTimes
GetProcessTimes.argtypes = (wintypes.HANDLE, ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME),
                            ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME))
GetProcessTimes.restype = wintypes.BOOL
GlobalMemoryStatusEx = kernel32.GlobalMemoryStatusEx
GlobalMemoryStatusEx.argtypes = (ctypes.POINTER(MEMORYSTATUSEX),)
GlobalMemoryStatusEx.restype = wintypes.BOOL


def ft_value(ft):
    return (int(ft.high) << 32) | int(ft.low)


def system_times():
    idle, kernel, user = FILETIME(), FILETIME(), FILETIME()
    if not GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
        raise ctypes.WinError(ctypes.get_last_error())
    return ft_value(idle), ft_value(kernel), ft_value(user)


def process_times(handle):
    created, exited, kernel, user = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    if not GetProcessTimes(handle, ctypes.byref(created), ctypes.byref(exited),
                           ctypes.byref(kernel), ctypes.byref(user)):
        raise ctypes.WinError(ctypes.get_last_error())
    return ft_value(kernel) + ft_value(user)


def memory_load():
    state = MEMORYSTATUSEX()
    state.dwLength = ctypes.sizeof(state)
    if not GlobalMemoryStatusEx(ctypes.byref(state)):
        raise ctypes.WinError(ctypes.get_last_error())
    return state.dwMemoryLoad, state.ullAvailPhys


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            block = f.read(8 * 1024 * 1024)
            if not block:
                break
            h.update(block)
    return h.hexdigest().upper()


def append_filein(path, text):
    with open(path, "ab", buffering=0) as f:
        f.write(text.encode("utf-8"))


def ack_command(command, success_token, failure_token=None):
    """Print an acknowledgment only after the preceding shell command ran.

    Tokens are base64-encoded in the echoed input line, so FILEOUT's terminal
    echo cannot be mistaken for the command's acknowledgment.
    """
    def token_print(token):
        encoded = base64.b64encode(token.encode("ascii")).decode("ascii")
        return "printf '%%s\\n' \"$(printf '%%s' '%s' | base64 -d)\"" % encoded

    if failure_token is None:
        return command + "; " + token_print(success_token)
    return (command + "; if [ $? -eq 0 ]; then " + token_print(success_token) +
            "; else " + token_print(failure_token) + "; fi")


def staging_operations(stage_root):
    """Build small FILEIN commands, waiting for an acknowledgment per chunk."""
    operations = []
    records = []
    sequence = 0

    def add(command, description, failure_token=None):
        nonlocal sequence
        sequence += 1
        success = "__CVM_STAGE_ACK_%04d__" % sequence
        failure = failure_token or "__CVM_STAGE_FAIL_%04d__" % sequence
        operations.append((ack_command(command, success, failure), success, failure, description))

    add("mkdir -p /tmp/context_storm/.stage", "create staging directory")
    for name in ("guest_cpu_bench.py", "light_swarm.sh", "run_abba.sh"):
        source = stage_root / name
        data = source.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        encoded = base64.b64encode(data).decode("ascii")
        temporary = "/tmp/context_storm/.stage/%s.b64" % name
        destination = "/tmp/context_storm/%s" % name
        add(": > '%s'" % temporary, "initialize %s" % name)
        for offset in range(0, len(encoded), 512):
            chunk = encoded[offset:offset + 512]
            add("printf '%%s' '%s' >> '%s'" % (chunk, temporary),
                "append %s chunk %d" % (name, offset // 512 + 1))
        verified = "__CVM_STAGE_VERIFIED_%s__" % name
        failed = "__CVM_STAGE_INVALID_%s__" % name
        check = (
            "actual_size=$(wc -c < '%s' | tr -d '[:space:]'); " % destination +
            "actual_sha=$(sha256sum '%s' | cut -d' ' -f1); " % destination +
            "if [ \"$actual_size\" = '%d' ] && [ \"$actual_sha\" = '%s' ]; then " %
            (len(data), digest) +
            "printf 'GUEST_STAGE_OK name=%s bytes=%%s sha256=%%s\\n' \"$actual_size\" \"$actual_sha\"; " % name +
            "rm -f '%s'; " % temporary +
            "else printf 'GUEST_STAGE_FAIL name=%s bytes=%%s sha256=%%s\\n' \"$actual_size\" \"$actual_sha\"; false; fi" % name
        )
        add("base64 -d '%s' > '%s' && %s" % (temporary, destination, check),
            "verify %s" % name, failed)
        records.append((name, len(data), digest))
    add("chmod +x /tmp/context_storm/light_swarm.sh /tmp/context_storm/run_abba.sh",
        "set guest script permissions")
    return operations, records


def main():
    if os.name != "nt":
        raise SystemExit("console_host_runner.py requires Windows host APIs")
    ap = argparse.ArgumentParser()
    ap.add_argument("--console", required=True, type=Path, help="canonical console executable")
    ap.add_argument("--opensbi", required=True, type=Path)
    ap.add_argument("--uboot", required=True, type=Path)
    ap.add_argument("--disk", required=True, type=Path, help="read-only source image to copy")
    ap.add_argument("--out", required=True, type=Path, help="new, empty result directory")
    ap.add_argument("--stage-dir", type=Path,
                    help="stage guest scripts through FILEIN after login, before the command")
    ap.add_argument("--console-source-commit", default="unknown",
                    help="source commit recorded for the canonical console binary")
    ap.add_argument("--console-sha256", help="expected SHA-256 of the canonical console binary")
    ap.add_argument("--shell-marker", default="# ", help="serial text indicating an interactive shell")
    ap.add_argument("--guest-command", default="bash /tmp/context_storm/run_abba.sh",
                    help="command sent after the shell marker is observed")
    ap.add_argument("--done-marker", default="CONTEXT_STORM_DONE", help="completion text in FILEOUT")
    ap.add_argument("--timeout", type=float, default=1800.0)
    ap.add_argument("--sample-period", type=float, default=1.0)
    args = ap.parse_args()

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    source_disk = args.disk.resolve(strict=True)
    if source_disk.stat().st_size != EXPECTED_DISK_BYTES:
        raise SystemExit("source disk size does not match approved current-main image")
    source_hash = sha256(source_disk)
    if source_hash != EXPECTED_DISK_SHA256:
        raise SystemExit("source disk SHA-256 does not match approved current-main image")

    disk_copy = out / "test-disk-disposable.raw"
    shutil.copyfile(source_disk, disk_copy)
    if disk_copy.stat().st_size != EXPECTED_DISK_BYTES or sha256(disk_copy) != source_hash:
        raise SystemExit("disposable disk copy failed verification")
    filein = out / "console-filein"
    fileout = out / "console-fileout.log"
    stats_path = out / "console-stats.log"
    csv_path = out / "host-samples.csv"
    filein.write_bytes(b"")

    env = os.environ.copy()
    env["CVM_OPENSBI"] = str(args.opensbi.resolve(strict=True))
    env["CVM_CONSOLE_FILEIN"] = str(filein)
    env["CVM_CONSOLE_FILEOUT"] = str(fileout)
    env["CVM_CONSOLE_STATS"] = "1"
    command = [str(args.console.resolve(strict=True)), str(args.uboot.resolve(strict=True)), str(disk_copy)]
    guest_command = args.guest_command
    stage_ops = []
    stage_records = []
    if args.stage_dir is not None:
        stage_root = args.stage_dir.resolve(strict=True)
        stage_ops, stage_records = staging_operations(stage_root)
        print("GUEST_STAGE_PLAN files=%d acknowledged_operations=%d source=%s" %
              (len(stage_records), len(stage_ops), stage_root), flush=True)
    console_path = args.console.resolve(strict=True)
    console_hash = sha256(console_path)
    if args.console_sha256 and console_hash != args.console_sha256.upper():
        raise SystemExit("canonical console SHA-256 did not match the reviewed binary")
    (out / "console-build.txt").write_text(
        "path=%s\nsource_commit=%s\nsha256=%s\nbytes=%d\n" %
        (console_path, args.console_source_commit, console_hash, console_path.stat().st_size),
        encoding="utf-8")
    print("CONSOLE_BINARY path=%s source_commit=%s sha256=%s bytes=%d" %
          (console_path, args.console_source_commit, console_hash, console_path.stat().st_size), flush=True)
    print("CONSOLE_START command=%r" % command, flush=True)
    print("DISK_COPY source_sha256=%s bytes=%d path=%s" %
          (source_hash, disk_copy.stat().st_size, disk_copy), flush=True)

    with open(stats_path, "wb") as stats, open(csv_path, "w", newline="", encoding="utf-8") as csv_file:
        writer = csv.writer(csv_file)
        writer.writerow(("elapsed_s", "host_cpu_busy_pct", "console_cpu_cores",
                         "windows_memory_load_pct", "available_physical_bytes"))
        process = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                   stderr=stats, cwd=args.console.resolve().parent)
        started = time.monotonic()
        prev_system = system_times()
        prev_process = process_times(process._handle)
        sent = False
        completed = False
        login_seen = False
        stage_index = 0
        stage_complete = not bool(stage_ops)
        serial_offset = 0
        serial_tail = ""
        while process.poll() is None:
            elapsed = time.monotonic() - started
            if elapsed > args.timeout:
                process.terminate()
                process.wait(timeout=30)
                raise TimeoutError("console/context-storm session exceeded timeout")
            time.sleep(args.sample_period)
            now = time.monotonic()
            current_system = system_times()
            current_process = process_times(process._handle)
            idle_delta = current_system[0] - prev_system[0]
            kernel_delta = current_system[1] - prev_system[1]
            user_delta = current_system[2] - prev_system[2]
            total_delta = kernel_delta + user_delta
            busy_pct = 100.0 * max(0, total_delta - idle_delta) / max(1, total_delta)
            proc_cpu_s = (current_process - prev_process) / 10_000_000.0
            memory_pct, available = memory_load()
            writer.writerow(("%.3f" % (now - started), "%.2f" % busy_pct,
                             "%.4f" % (proc_cpu_s / args.sample_period), memory_pct, available))
            csv_file.flush()
            prev_system, prev_process = current_system, current_process

            serial = ""
            if fileout.exists():
                with open(fileout, "rb") as serial_file:
                    serial_file.seek(serial_offset)
                    serial = serial_file.read().decode("utf-8", "replace")
                    serial_offset = serial_file.tell()
            serial = serial_tail + serial
            serial_tail = serial[-512:]
            if not login_seen and args.shell_marker in serial:
                login_seen = True
                print("GUEST_LOGIN_READY marker=%r elapsed_s=%.1f" % (args.shell_marker, now - started), flush=True)
                if stage_ops:
                    append_filein(filein, stage_ops[0][0] + "\n")
                    print("GUEST_STAGE_SENT item=%s" % stage_ops[0][3], flush=True)
            if login_seen and stage_ops and not stage_complete and stage_index < len(stage_ops):
                _, success_token, failure_token, description = stage_ops[stage_index]
                if failure_token in serial:
                    process.terminate()
                    process.wait(timeout=30)
                    raise RuntimeError("guest staging verification failed: %s" % description)
                if success_token in serial:
                    if description.startswith("verify "):
                        name = description.removeprefix("verify ")
                        record = next(item for item in stage_records if item[0] == name)
                        print("GUEST_STAGE_VERIFIED name=%s bytes=%d sha256=%s" % record, flush=True)
                    stage_index += 1
                    if stage_index < len(stage_ops):
                        append_filein(filein, stage_ops[stage_index][0] + "\n")
                        print("GUEST_STAGE_SENT item=%s" % stage_ops[stage_index][3], flush=True)
                    else:
                        stage_complete = True
                        append_filein(filein, guest_command + "\n")
                        sent = True
                        print("GUEST_COMMAND_SENT command=%r elapsed_s=%.1f" %
                              (args.guest_command, now - started), flush=True)
            elif login_seen and not stage_ops and not sent:
                append_filein(filein, guest_command + "\n")
                sent = True
                stage_complete = True
                print("GUEST_COMMAND_SENT command=%r elapsed_s=%.1f" %
                      (args.guest_command, now - started), flush=True)
            if sent and stage_complete and args.done_marker in serial:
                completed = True
                break

        if completed and process.poll() is None:
            # The console is intentionally stopped after the guest suite's
            # completion marker; its forced process status is not a test result.
            process.terminate()
            process.wait(timeout=30)
            rc = 0
        else:
            rc = process.wait(timeout=30)
    if not sent or not completed:
        raise SystemExit("console ended without both shell-ready and completion markers; inspect logs")
    print("CONTEXT_STORM_HOST_DONE rc=%d stats=%s serial=%s host_csv=%s" %
          (rc, stats_path, fileout, csv_path), flush=True)
    return rc


if __name__ == "__main__":
    sys.exit(main())
