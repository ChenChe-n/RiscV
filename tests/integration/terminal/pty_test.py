import fcntl
import os
import pty
import select
import struct
import sys
import termios
import time

probe = os.path.abspath(sys.argv[1])
pid, master = pty.fork()
if pid == 0:
    os.execv(probe, [probe])

def set_size(rows, cols):
    fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))

def collect(timeout=3.0):
    end = time.monotonic() + timeout
    out = b""
    while time.monotonic() < end:
        ready, _, _ = select.select([master], [], [], 0.1)
        if ready:
            try:
                out += os.read(master, 4096)
            except OSError:
                break
    return out

set_size(31, 97)
os.write(master, b"r")
boot = collect(1.0)
assert b"SIZE=31,97\n" in boot, boot
keys = b"\x1b[A\x1b[H\x1b[F\x1b[3~\x1bOP\xe4\xb8\xad"
os.write(master, keys)
observed = collect(1.0)
expected = b"".join(f"BYTE={b:02x}\n".encode() for b in keys)
assert expected in observed, (expected, observed)
set_size(42, 111)
os.write(master, b"r")
resized = collect(1.0)
assert b"SIZE=42,111\n" in resized, resized
os.write(master, b"q")
_, status = os.waitpid(pid, 0)
assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0, status
print("PTY input bytes and size update passed: 31x97 -> 42x111")
