#!/usr/bin/python3
"""Raw UART to an auto-login root PTY with framed window resizing."""
import errno
import fcntl
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import termios
import time
import tty

READY = b"\x1bP+CVM;READY\x1b\\"
PREFIX = b"\x1bP+CVM;W;"
ST = b"\x1b\\"
LIMIT = 64
stopping = False


def stop_handler(_signum, _frame):
    global stopping
    stopping = True


def crc16(data):
    crc = 0xffff
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xffff if crc & 0x8000 else (crc << 1) & 0xffff
    return crc


def parse_resize(packet):
    if not packet.startswith(PREFIX) or not packet.endswith(ST):
        return None
    fields = packet[len(PREFIX):-len(ST)].split(b";")
    if len(fields) != 3 or len(fields[2]) != 4:
        return None
    if any(not field or len(field) > 4 or not field.isdigit() for field in fields[:2]):
        return None
    try:
        supplied = int(fields[2], 16)
    except ValueError:
        return None
    if any(c not in b"0123456789ABCDEF" for c in fields[2]):
        return None
    if crc16(b"CVM;W;" + fields[0] + b";" + fields[1]) != supplied:
        return None
    return (max(1, min(1000, int(fields[0]))), max(1, min(1000, int(fields[1]))))


def encode_resize(rows, cols):
    rows, cols = max(1, min(1000, rows)), max(1, min(1000, cols))
    body = f"CVM;W;{rows};{cols}".encode("ascii")
    return PREFIX + f"{rows};{cols};{crc16(body):04X}".encode("ascii") + ST


def write_all(fd, data):
    view = memoryview(data)
    while view:
        try:
            n = os.write(fd, view)
            view = view[n:]
        except InterruptedError:
            continue


def attach_pty(slave_fd):
    os.setsid()
    fcntl.ioctl(slave_fd, termios.TIOCSCTTY, 0)


def main(serial_path="/dev/ttyS0"):
    global stopping
    old_termios = None
    serial_fd = os.open(serial_path, os.O_RDWR | os.O_NOCTTY)
    master = slave = -1
    child = None
    saved_handlers = {}
    pending = bytearray()
    parser_state = 0
    try:
        old_termios = termios.tcgetattr(serial_fd)
        tty.setraw(serial_fd, termios.TCSANOW)
        attrs = termios.tcgetattr(serial_fd)
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        attrs[2] |= termios.CLOCAL | termios.CREAD | termios.CS8
        attrs[2] &= ~(termios.CSTOPB | termios.PARENB)
        termios.tcsetattr(serial_fd, termios.TCSANOW, attrs)

        for sig in (signal.SIGTERM, signal.SIGINT):
            saved_handlers[sig] = signal.signal(sig, stop_handler)
        master, slave = pty.openpty()
        fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
        slave_name = os.ttyname(slave)
        env = os.environ.copy()
        env.update({"TERM": "xterm-256color", "HOME": "/root"})
        child = subprocess.Popen(
            ["/bin/login", "-f", "root"],
            stdin=slave, stdout=slave, stderr=slave, close_fds=True,
            preexec_fn=lambda: attach_pty(slave), env=env,
        )
        initial = bytearray()
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and child.poll() is None:
            ready, _, _ = select.select((master,), (), (), 0.25)
            if master in ready:
                try:
                    data = os.read(master, 512)
                except OSError as exc:
                    if exc.errno == errno.EIO:
                        continue
                    raise
                if data:
                    initial.extend(data)
                    write_all(serial_fd, data)
                    if b"# " in initial:
                        break
        if child.poll() is not None or b"# " not in initial:
            raise RuntimeError("root auto-login getty did not reach its shell prompt")
        write_all(serial_fd, READY)
        current_size = (24, 80)

        while not stopping:
            readable, _, _ = select.select((serial_fd, master), (), (), 0.5)
            if serial_fd in readable:
                try:
                    data = os.read(serial_fd, 512)
                except InterruptedError:
                    continue
                for byte in data:
                    if parser_state == 0:
                        if byte == 0x1b:
                            pending.append(byte)
                            parser_state = 1
                        else:
                            write_all(master, bytes((byte,)))
                    elif parser_state == 1:
                        pending.append(byte)
                        if byte == ord("P"):
                            parser_state = 2
                        else:
                            write_all(master, pending)
                            pending.clear()
                            parser_state = 0
                    else:
                        pending.append(byte)
                        if pending.endswith(ST):
                            size = parse_resize(bytes(pending))
                            if size is None:
                                write_all(master, pending)
                            else:
                                current_size = size
                                fcntl.ioctl(master, termios.TIOCSWINSZ,
                                            struct.pack("HHHH", size[0], size[1], 0, 0))
                            pending.clear()
                            parser_state = 0
                        elif len(pending) >= LIMIT:
                            write_all(master, pending)
                            pending.clear()
                            parser_state = 0
            if master in readable:
                try:
                    data = os.read(master, 512)
                except OSError as exc:
                    if exc.errno == errno.EIO:
                        data = b""
                    else:
                        raise
                if data:
                    write_all(serial_fd, data)
            if child.poll() is not None:
                child = subprocess.Popen(
                    ["/bin/login", "-f", "root"],
                    stdin=slave, stdout=slave, stderr=slave, close_fds=True,
                    preexec_fn=lambda: attach_pty(slave), env=env,
                )
    finally:
        if pending:
            try:
                write_all(master, pending)
            except OSError:
                pass
        if child is not None and child.poll() is None:
            try:
                os.killpg(child.pid, signal.SIGHUP)
                child.wait(timeout=3)
            except (ProcessLookupError, subprocess.TimeoutExpired):
                child.kill()
                child.wait()
        if old_termios is not None:
            termios.tcsetattr(serial_fd, termios.TCSANOW, old_termios)
        for sig, handler in saved_handlers.items():
            signal.signal(sig, handler)
        for fd in (master, slave, serial_fd):
            if fd >= 0:
                os.close(fd)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyS0"))
    except KeyboardInterrupt:
        raise SystemExit(130)
