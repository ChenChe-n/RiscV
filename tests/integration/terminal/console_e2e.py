#!/usr/bin/env python3
"""Manual full CVM console/guest-bridge test on a disposable disk copy.

Arguments: console, u-boot, OpenSBI, source disk, copy disk, bridge directory.
Run under Linux/WSL with the repo's console target and an updated Debian image.
"""
import fcntl
import hashlib
import json
import os
import pty
import secrets
import select
import struct
import subprocess
import sys
import termios
import time
from pathlib import Path
from console_e2e_sync import has_complete_line, prompt_present, stopped_job_line
from console_e2e_commands import curses_ready_packet, curses_shell_command

CONSOLE, UBOOT, OPENSBI, SOURCE, DISK, BRIDGE = map(Path, sys.argv[1:7])
EVIDENCE = DISK.parent
FILEIN = EVIDENCE / "console-e2e-filein.txt"
FILEOUT = EVIDENCE / "console-e2e-fileout.log"
FEED = EVIDENCE / "console-e2e-feed.txt"
STDERR = EVIDENCE / "console-e2e-stderr.log"
SUMMARY = EVIDENCE / "console-e2e-summary.json"
EXPECTED_SOURCE_SHA = "7a8ff8c2d0919d781ad3d077595e7096eede99a0aabddc3be809f8df281946bd"
BRIDGE_READY_TIMEOUT = 360
ROLLBACK_COMPLETION_TIMEOUT = 360


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def wait_until(predicate, timeout, label):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        pump()
        if predicate():
            return
        time.sleep(0.05)
    raise TimeoutError(f"timed out waiting for {label}; tail={bytes(serial[-6000:])!r}")


def pump():
    global fileout_offset
    ready, _, _ = select.select([master], [], [], 0)
    if ready:
        try:
            host_output.extend(os.read(master, 8192))
        except OSError:
            pass
    try:
        with FILEOUT.open("rb") as stream:
            stream.seek(fileout_offset)
            chunk = stream.read()
            fileout_offset += len(chunk)
            serial.extend(chunk)
            if len(serial) > 16 * 1024 * 1024:
                del serial[:-8 * 1024 * 1024]
    except FileNotFoundError:
        pass


def wait_line(token, timeout=240, label=None):
    marker = token.encode() if isinstance(token, str) else token
    wait_until(lambda: has_complete_line(serial, marker),
               timeout, label or marker.decode("ascii", "replace"))


def send_filein(command):
    end = time.monotonic() + 10
    while FILEIN.exists() and FILEIN.stat().st_size:
        pump()
        if time.monotonic() > end:
            raise TimeoutError("FILEIN did not drain before next command")
        time.sleep(0.05)
    FILEIN.write_bytes(command.encode() + b"\r")


def run_command(command, token, timeout=300):
    send_filein(command + f"; printf '%s\\n' '{token}'")
    wait_line(token, timeout, token)


def capture_live_diagnostics(stage):
    """Collect guest-side service state before the emulator is stopped."""
    print(f"Collecting live guest diagnostics at {stage}", flush=True)
    command = (
        "echo E2E_LIVE_DIAGNOSTICS_BEGIN; date -Is; "
        "echo E2E_INSTALL_STATUS_BEGIN; cat /var/log/cvm-serial-pty-status.log 2>&1; "
        "echo E2E_INSTALL_STATUS_END; echo E2E_UNIT_PROPERTIES_BEGIN; "
        "timeout 3s systemctl show cvm-serial-pty-takeover.service "
        "-p Type -p ActiveState -p SubState -p Result -p ExecMainStatus -p MainPID 2>&1 || true; "
        "echo E2E_UNIT_PROPERTIES_END; ps -eo pid,ppid,stat,wchan:32,comm,args 2>&1 | "
        "grep -E '(cvm-serial-pty|systemctl)' | head -40; "
        "timeout 4s journalctl -b --no-pager -n 30 -u 'cvm-serial-pty*' 2>&1 || true; "
        "echo E2E_LIVE_DIAGNOSTICS_DONE"
    )
    try:
        run_command(command, "E2E_LIVE_DIAGNOSTICS_DONE", 25)
    except TimeoutError as exc:
        print(f"Live diagnostic snapshot was interrupted or timed out: {exc}", flush=True)


def expected_guest_identity_command():
    """Record and verify staged install inputs before executing install.sh."""
    names = ("install.sh", "cvm-serial-pty.service", "start-worker.sh", "cvm-serial-pty.py",
             "cvm-serial-pty-takeover.service", "cvm-serial-pty-rollback.service",
             "rollback.sh", "rollback-worker.sh")
    lines = [
        "cd /tmp/cvm-bridge && { wc -c " + " ".join(names) +
        "; sha256sum " + " ".join(names) +
        "; } | tee /var/log/cvm-e2e-staged-identity.log"
    ]
    checks = []
    for name in names:
        path = BRIDGE / name
        size = path.stat().st_size
        sha = digest(path)
        checks.append(f'[ "$(wc -c <{name})" = "{size}" ]')
        checks.append(f'[ "$(sha256sum {name} | cut -c1-64)" = "{sha}" ]')
    lines.append("if " + " && ".join(checks) +
                 "; then echo E2E_STAGED_IDENTITY_OK; else echo E2E_STAGED_IDENTITY_FAIL; fi")
    return "; ".join(lines)


def set_host_size(rows, cols):
    fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))


def transfer_file(path, data):
    encoded = __import__("base64").b64encode(data).decode("ascii")
    send_filein(f": >/tmp/cvm-bridge/{path}.b64")
    for at in range(0, len(encoded), 1200):
        index = at // 1200
        chunk = encoded[at:at + 1200]
        send_filein(f"printf '%s' '{chunk}' >>/tmp/cvm-bridge/{path}.b64; echo E2E_XFER_{path}_{index}")
        token = f"E2E_XFER_{path}_{index}".encode()
        wait_line(token, 60, f"transfer {path} chunk {index}")
    send_filein(f"base64 -d /tmp/cvm-bridge/{path}.b64 >/tmp/cvm-bridge/{path}")
    wait_until(lambda: FILEIN.exists() and FILEIN.stat().st_size == 0, 10, f"decode {path}")


if digest(SOURCE) != EXPECTED_SOURCE_SHA or SOURCE.stat().st_size != 3221225472:
    raise RuntimeError("source disk does not match the lead-provided updated image baseline")
if not DISK.exists():
    raise RuntimeError(f"expected a separately prepared disposable copy: {DISK}")
copy_before = digest(DISK)
if copy_before != EXPECTED_SOURCE_SHA and os.environ.get("CVM_E2E_ALLOW_MODIFIED_COPY") != "1":
    raise RuntimeError("fresh disk copy hash differs from source image")

FILEIN.write_bytes(b"")
FILEOUT.write_bytes(b"")
STDERR.write_bytes(b"")
FEED.write_text("E2E_FEED_ARM\techo E2E_FEED_DELIVERED\\r\n", encoding="ascii")
env = os.environ.copy()
env.update({
    "CVM_OPENSBI": str(OPENSBI),
    "CVM_NET": "1",
    "CVM_CONSOLE_FILEIN": str(FILEIN),
    "CVM_CONSOLE_FILEOUT": str(FILEOUT),
    "CVM_CONSOLE_FEED": str(FEED),
})
master, slave = pty.openpty()
set_host_size = lambda rows, cols: fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
set_host_size(31, 97)
saved_termios = termios.tcgetattr(slave)
fileout_offset = 0
serial = bytearray()
host_output = bytearray()
with STDERR.open("wb") as err:
    proc = subprocess.Popen([str(CONSOLE), str(UBOOT), str(DISK)], stdin=slave, stdout=slave,
                            stderr=err, env=env, close_fds=True)
os.set_blocking(master, False)
started = time.monotonic()
checks = {}

try:
    wait_until(lambda: prompt_present(serial, b"root@localhost:~# "),
               1800, "initial root auto-login prompt")
    checks["kernel_boot_and_old_root_login"] = True

    run_command("echo E2E_FILEIN_OK", "E2E_FILEIN_COMMAND_DONE")
    wait_line("E2E_FILEIN_OK", 20, "FILEIN output")
    checks["filein"] = True
    run_command("printf '\\033[31mE2E_ANSI_UTF8:中\\033[0m\\n'", "E2E_ANSI_COMMAND_DONE", 20)
    if b"\x1b[31mE2E_ANSI_UTF8:" not in host_output or "中".encode() not in host_output:
        raise RuntimeError("ANSI or UTF-8 guest output was not preserved on host stdout")
    checks["ansi_and_utf8_output"] = True

    update = ("printf '%s\\n' 'deb https://mirrors.tuna.tsinghua.edu.cn/debian-security "
              "trixie-security main' >/tmp/cvm-e2e-sources.list; "
              "mkdir -p /tmp/cvm-e2e-lists/partial; "
              "apt_ok=0; "
              "for attempt in 1 2 3; do "
              "if apt-get update -o Dir::State::lists=/tmp/cvm-e2e-lists "
              "-o Dir::Etc::sourcelist=/tmp/cvm-e2e-sources.list "
              "-o Dir::Etc::sourceparts=- -o APT::Get::List-Cleanup=0 "
              "-o Acquire::Languages=none >/tmp/cvm-e2e-apt.log 2>&1 && "
              "grep -q 'Get:.*mirrors.tuna.tsinghua.edu.cn' /tmp/cvm-e2e-apt.log && "
              "grep -q '^Fetched [1-9]' /tmp/cvm-e2e-apt.log; then "
              "cat /tmp/cvm-e2e-apt.log; echo E2E_APT_UPDATE_OK; apt_ok=1; break; fi; "
              "cat /tmp/cvm-e2e-apt.log; sleep 5; "
              "done; if [ \"$apt_ok\" -eq 0 ]; then echo E2E_APT_UPDATE_FAILED; fi")
    run_command(update, "E2E_APT_UPDATE_DONE", 300)
    checks["apt_update"] = has_complete_line(serial, b"E2E_APT_UPDATE_OK")
    if not checks["apt_update"]:
        raise RuntimeError("TUNA apt-get update did not complete successfully")
    send_filein("mkdir -p /tmp/cvm-bridge")
    wait_until(lambda: FILEIN.exists() and FILEIN.stat().st_size == 0, 10, "bridge staging directory")
    for filename in ("cvm-serial-pty.py", "cvm-serial-pty.service", "start-worker.sh", "install.sh",
                     "rollback.sh", "rollback-worker.sh", "cvm-serial-pty-takeover.service",
                     "cvm-serial-pty-rollback.service"):
        transfer_file(filename, (BRIDGE / filename).read_bytes())
    run_command("cd /tmp/cvm-bridge && python3 -m py_compile cvm-serial-pty.py && python3 -c 'import platform; print(platform.machine())'", "E2E_RISCV_PYTHON_DONE", 120)
    checks["riscv64_python_bridge"] = has_complete_line(serial, b"riscv64")
    if not checks["riscv64_python_bridge"]:
        raise RuntimeError("guest Python bridge did not report riscv64 runtime")

    send_filein(expected_guest_identity_command())
    wait_until(lambda: has_complete_line(serial, b"E2E_STAGED_IDENTITY_OK") or
               has_complete_line(serial, b"E2E_STAGED_IDENTITY_FAIL"),
               60, "staged file size and SHA identity")
    if has_complete_line(serial, b"E2E_STAGED_IDENTITY_FAIL"):
        raise RuntimeError("staged bridge script sizes or hashes differ from the host sources")

    install = ("chmod +x /tmp/cvm-bridge/cvm-serial-pty.py && "
               "if TERMINFO=/usr/share/terminfo sh /tmp/cvm-bridge/install.sh "
               "/tmp/cvm-bridge/cvm-serial-pty.py; then echo E2E_INSTALL_SCHEDULED; "
               "else echo E2E_INSTALL_FAILED; fi")
    send_filein(install)
    try:
        wait_until(lambda: has_complete_line(serial, b"E2E_INSTALL_SCHEDULED") or
                   has_complete_line(serial, b"E2E_INSTALL_FAILED"),
                   180, "executed install completion marker")
        if has_complete_line(serial, b"E2E_INSTALL_FAILED"):
            capture_live_diagnostics("install-failed")
            raise RuntimeError("guest install script returned failure; live diagnostics captured")
        checks["install_scheduled_marker"] = True
        wait_until(lambda: serial.endswith(b"\x1bP+CVM;READY\x1b\\") or
                   b"\x1bP+CVM;READY\x1b\\" in serial,
                   BRIDGE_READY_TIMEOUT, "guest bridge readiness DCS marker")
    except TimeoutError:
        capture_live_diagnostics("install-or-ready-timeout")
        raise
    bridge_active_check = ("grep -q 'takeover-worker-started' /var/log/cvm-serial-pty-status.log && "
                           "grep -q 'bridge-started' /var/log/cvm-serial-pty-status.log && "
                           "[ \"$(systemctl show -p Result --value cvm-serial-pty-takeover.service)\" = success ] && "
                           "[ \"$(systemctl show -p ExecMainStatus --value cvm-serial-pty-takeover.service)\" = 0 ] && "
                           "[ \"$(systemctl is-active cvm-serial-pty.service)\" = active ] && "
                           "echo E2E_BRIDGE_ACTIVE_OK || echo E2E_BRIDGE_ACTIVE_FAIL")
    run_command(bridge_active_check, "E2E_BRIDGE_ACTIVE_DONE", 30)
    checks["installer_worker_started_bridge"] = has_complete_line(serial, b"E2E_BRIDGE_ACTIVE_OK")
    checks["bridge_ready_marker_and_root_pty"] = True
    run_command("printf 'E2E_TERM=%s\\n' \"$TERM\"; id -un", "E2E_LOGIN_ENV_DONE", 30)
    checks["root_auto_login_term"] = (has_complete_line(serial, b"E2E_TERM=xterm-256color") and
                                      has_complete_line(serial, b"root"))
    masked_check = ("e1=$(systemctl is-enabled tty-shell.service 2>/dev/null || true); "
                    "e2=$(systemctl is-enabled serial-getty@ttyS0.service 2>/dev/null || true); "
                    "if [ \"$e1\" = masked ] && [ \"$e2\" = masked ] && "
                    "grep -q 'old-gettys-masked' /var/log/cvm-serial-pty-status.log; "
                    "then echo E2E_OLD_GETTYS_MASKED_OK; else echo E2E_OLD_GETTYS_MASKED_FAIL; fi")
    run_command(masked_check, "E2E_MASKS_CHECK_DONE", 30)
    checks["both_old_gettys_masked"] = has_complete_line(serial, b"E2E_OLD_GETTYS_MASKED_OK")
    inactive_check = ("a1=$(systemctl is-active tty-shell.service 2>/dev/null || true); "
                      "a2=$(systemctl is-active serial-getty@ttyS0.service 2>/dev/null || true); "
                      "if [ \"$a1\" = inactive ] && [ \"$a2\" = inactive ]; "
                      "then echo E2E_OLD_GETTYS_INACTIVE_OK; else echo E2E_OLD_GETTYS_INACTIVE_FAIL; fi")
    run_command(inactive_check, "E2E_GETTYS_INACTIVE_DONE", 30)
    checks["both_old_gettys_inactive"] = has_complete_line(serial, b"E2E_OLD_GETTYS_INACTIVE_OK")
    getty_process_check = ("if pgrep -af '[a]getty.*ttyS0|[t]ty-shell'; then "
                          "echo E2E_OLD_GETTY_PROCESS_FOUND; else echo E2E_NO_OLD_GETTY_PROCESS; fi")
    run_command(getty_process_check, "E2E_GETTY_PROCESS_CHECK_DONE", 30)
    checks["no_orphan_getty_process"] = has_complete_line(serial, b"E2E_NO_OLD_GETTY_PROCESS")

    run_command("stty size; echo E2E_SIZE_31_97", "E2E_SIZE_31_97_DONE", 30)
    if not has_complete_line(serial, b"31 97"):
        raise RuntimeError("initial host size was not applied to guest PTY")
    checks["initial_stty_size"] = True

    set_host_size(42, 111)
    time.sleep(0.5)
    run_command("stty size; echo E2E_SIZE_42_111", "E2E_SIZE_42_111_DONE", 30)
    if not has_complete_line(serial, b"42 111"):
        raise RuntimeError("resized host dimensions were not applied to guest PTY")
    checks["resized_stty_size"] = True

    winch_cmd = ("python3 -c 'import signal; signal.signal(signal.SIGWINCH, "
                 "lambda s,f: print(\"E2E_WINCH_RECEIVED\",flush=True)); "
                 "print(\"E2E_WINCH_READY\",flush=True); signal.pause()'")
    run_command(winch_cmd, "E2E_WINCH_READY", 30)
    set_host_size(44, 113)
    wait_line("E2E_WINCH_RECEIVED", 30, "foreground SIGWINCH")
    send_filein("\x03")
    checks["foreground_sigwinch"] = True

    curses_token = secrets.token_hex(8)
    curses_app = curses_shell_command(curses_token)
    send_filein(curses_app + "; printf '%s\\n' 'E2E_CURSES_COMMAND_DONE'")
    ready_packet = curses_ready_packet(curses_token)
    wait_until(lambda: ready_packet in serial, 30, "initialized curses input handshake")
    set_host_size(46, 115)
    wait_line("E2E_CURSES_RESIZED", 30, "full-screen app resize event")
    checks["full_screen_curses_resize"] = True
    wait_line("E2E_CURSES_DONE", 30, "curses wrapper exit")
    wait_line("E2E_CURSES_COMMAND_DONE", 30, "shell after full-screen app")

    send_filein("sh -c 'echo E2E_JOB_STARTED; exec sleep 30'")
    wait_line("E2E_JOB_STARTED", 30, "foreground job start")
    send_filein("\x1a")
    wait_until(lambda: stopped_job_line(serial), 30, "Ctrl-Z job control status line")
    run_command("jobs -l", "E2E_JOBS_LISTED", 30)
    checks["job_control_ctrl_z"] = stopped_job_line(serial)
    run_command("kill %1; echo E2E_JOB_KILLED", "E2E_JOB_KILLED", 30)
    send_filein("sh -c 'echo E2E_CTRL_C_JOB_STARTED; exec sleep 30'")
    wait_line("E2E_CTRL_C_JOB_STARTED", 30, "interruptible foreground job")
    send_filein("\x03")
    run_command("echo E2E_CTRL_C_RECOVERED", "E2E_CTRL_C_RECOVERED", 30)
    checks["ctrl_c_recovery"] = has_complete_line(serial, b"E2E_CTRL_C_RECOVERED")

    key_bytes = b"\x1b[A\x1b[B\x1b[C\x1b[D\x1b[H\x1b[F\x1b[5~\x1b[6~\x1b[2~\x1b[3~\x1bOP\x1b[15~\x1b[24~\xe4\xb8\xad"
    capture = ("python3 -c 'import os,tty,termios; old=termios.tcgetattr(0); tty.setraw(0); "
               "print(\"E2E_KEYS_READY\",flush=True); d=b\"\"; "
               f"exec(\"while len(d)<{len(key_bytes)}:\\n d+=os.read(0,{len(key_bytes)}-len(d))\"); "
               "termios.tcsetattr(0,termios.TCSANOW,old); print(\"E2E_KEYS=\"+d.hex(),flush=True)'")
    send_filein(capture + "; printf '%s\\n' 'E2E_KEYS_COMMAND_QUEUED'")
    wait_line("E2E_KEYS_READY", 30, "raw key capture program")
    os.write(master, key_bytes)
    wait_line(b"E2E_KEYS=" + key_bytes.hex().encode(), 30, "exact key and UTF-8 forwarding")
    checks["keys_and_utf8"] = True

    run_command("echo E2E_FEED_ARM", "E2E_FEED_ARM_DONE", 30)
    wait_line("E2E_FEED_DELIVERED", 30, "FEED channel")
    checks["feed"] = True
    checks["fileout_raw_uart"] = (b"\x1bP+CVM;READY\x1b\\" in serial and
                                   has_complete_line(serial, b"E2E_FILEIN_OK"))
    checks["ready_marker_filtered_from_stdout"] = b"\x1bP+CVM;READY\x1b\\" not in host_output

    rollback_offset = len(serial)
    send_filein("sh /tmp/cvm-bridge/rollback.sh")
    wait_line("E2E_ROLLBACK_SCHEDULED", 30, "executed rollback queue marker")
    rollback_done = b"\x1bP+CVM;E2E_ROLLBACK_RESTORED\x1b\\"
    wait_until(lambda: rollback_done in serial[rollback_offset:],
               ROLLBACK_COMPLETION_TIMEOUT, "executed rollback completion DCS")
    rollback_shell_ready = False
    for attempt in range(5):
        token = f"E2E_ROLLBACK_SHELL_READY_{attempt}_{secrets.token_hex(8)}"
        try:
            run_command(f"printf '%s\\n' '{token}'", token, 15)
            rollback_shell_ready = True
            break
        except TimeoutError:
            continue
    if not rollback_shell_ready:
        raise TimeoutError("restored tty-shell did not answer bounded unique echo handshakes")
    checks["rollback_shell_handshake"] = True
    rollback_worker_check = ("if grep -q 'rollback-restored' /var/log/cvm-serial-pty-status.log; "
                             "then echo E2E_ROLLBACK_WORKER_OK; else echo E2E_ROLLBACK_WORKER_FAIL; fi")
    run_command(rollback_worker_check, "E2E_ROLLBACK_WORKER_LOGGED_DONE", 30)
    rollback_check = ("b=/root/cvm-serial-pty-backup; ok=1; "
                      "[ ! -e /etc/systemd/system/cvm-serial-pty.service ] || ok=0; "
                      "[ ! -e /etc/systemd/system/cvm-serial-pty-takeover.service ] || ok=0; "
                      "[ ! -e /etc/systemd/system/cvm-serial-pty-rollback.service ] || ok=0; "
                      "for u in tty-shell.service serial-getty@ttyS0.service; do "
                     "case $u in tty-shell.service) n=tty-shell;; *) n=serial-getty;; esac; "
                     "e=$(systemctl is-enabled $u 2>/dev/null || true); "
                     "a=$(systemctl is-active $u 2>/dev/null || true); "
                     "[ \"$e\" = \"$(cat $b/$n.enabled)\" ] || ok=0; "
                     "[ \"$a\" = \"$(cat $b/$n.active)\" ] || ok=0; done; "
                     "[ $ok = 1 ] && echo E2E_ROLLBACK_STATES_OK")
    run_command(rollback_check, "E2E_ROLLBACK_CHECK", 30)
    checks["rollback_restored_both_unit_states"] = has_complete_line(serial, b"E2E_ROLLBACK_STATES_OK")
    checks["rollback_worker_status"] = has_complete_line(serial, b"E2E_ROLLBACK_WORKER_OK")
    bridge_orphan_check = ("if [ \"$(systemctl is-active cvm-serial-pty.service 2>/dev/null || true)\" = inactive ] && "
                           "! pgrep -af '[c]vm-serial-pty.py' >/dev/null; "
                           "then echo E2E_NO_ORPHAN_BRIDGE; else echo E2E_ORPHAN_BRIDGE_FOUND; fi")
    run_command(bridge_orphan_check, "E2E_NO_ORPHAN_CHECK", 30)
    checks["no_orphan_bridge"] = has_complete_line(serial, b"E2E_NO_ORPHAN_BRIDGE")

    run_command("sync", "E2E_SYNC_BEFORE_EXIT", 30)
    os.write(master, b"\x01x")
    proc.wait(timeout=20)
    checks["ctrl_a_x_exit"] = proc.returncode == 0
    checks["terminal_modes_restored"] = termios.tcgetattr(slave) == saved_termios
    if not checks["terminal_modes_restored"]:
        raise RuntimeError("host PTY termios was not restored after Ctrl-A X")

    master2, slave2 = pty.openpty()
    fcntl.ioctl(master2, termios.TIOCSWINSZ, struct.pack("HHHH", 31, 97, 0, 0))
    saved2 = termios.tcgetattr(slave2)
    proc2 = subprocess.Popen([str(CONSOLE), str(UBOOT), str(DISK)], stdin=slave2,
                             stdout=slave2, stderr=subprocess.DEVNULL, env=env, close_fds=True)
    ready = bytearray()
    end = time.monotonic() + 20
    while time.monotonic() < end and b"Ctrl-A X" not in ready:
        readable, _, _ = select.select([master2], [], [], 0.1)
        if readable:
            try: ready.extend(os.read(master2, 1024))
            except OSError: break
    if b"Ctrl-A X" not in ready:
        proc2.kill(); proc2.wait(); raise RuntimeError("second console did not enter interactive terminal mode")
    proc2.terminate()
    proc2.wait(timeout=20)
    checks["terminal_modes_restored_after_sigterm"] = termios.tcgetattr(slave2) == saved2
    os.close(master2); os.close(slave2)
    if not checks["terminal_modes_restored_after_sigterm"]:
        raise RuntimeError("host PTY termios was not restored after SIGTERM")
finally:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill(); proc.wait()
    try:
        checks["terminal_modes_restored_after_cleanup"] = termios.tcgetattr(slave) == saved_termios
    except OSError:
        checks["terminal_modes_restored_after_cleanup"] = False
    os.close(master); os.close(slave)
    source_after = digest(SOURCE)
    copy_after = digest(DISK)
    summary = {
        "console": str(CONSOLE), "console_sha256": digest(CONSOLE),
        "source_disk_sha256_before_after": [EXPECTED_SOURCE_SHA, source_after],
        "copy_disk_sha256_before_after": [copy_before, copy_after],
        "checks": checks, "elapsed_s": round(time.monotonic() - started, 3),
        "console_exit_code": proc.returncode, "serial_log": str(FILEOUT),
        "stderr_log": str(STDERR), "disk_copy": str(DISK),
    }
    SUMMARY.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2), flush=True)
    if source_after != EXPECTED_SOURCE_SHA or not all(checks.values()):
        raise RuntimeError("TTY guest end-to-end check failed; inspect evidence files")
