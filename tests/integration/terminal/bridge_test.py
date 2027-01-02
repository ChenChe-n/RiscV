import os
import pty
import select
import subprocess
import termios
import time
import binascii

helper = os.path.abspath(__import__("sys").argv[1])
serial_master, serial_slave = pty.openpty()
serial_name = os.ttyname(serial_slave)
command = [__import__("sys").executable, helper, serial_name] if helper.endswith(".py") else [helper, serial_name]
proc = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
os.close(serial_slave)

def read_until(needle, timeout=8.0):
    data = bytearray()
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        ready, _, _ = select.select([serial_master], [], [], 0.1)
        if ready:
            try:
                data.extend(os.read(serial_master, 4096))
            except OSError:
                if proc.poll() is not None:
                    break
                time.sleep(0.05)
                continue
            if needle in data:
                return bytes(data)
    status = proc.poll()
    err = proc.stderr.read() if status is not None else b""
    raise AssertionError(f"timeout waiting for {needle!r}; got {bytes(data)!r}; status={status}; stderr={err!r}")

def send_resize(rows, cols, fragment=False):
    body = f"CVM;W;{rows};{cols}".encode()
    frame = f"\x1bP+CVM;W;{rows};{cols};{binascii.crc_hqx(body, 0xffff):04X}\x1b\\".encode()
    if fragment:
        for b in frame:
            os.write(serial_master, bytes([b]))
    else:
        os.write(serial_master, frame)

try:
    marker = read_until(b"\x1bP+CVM;READY\x1b\\")
    send_resize(31, 97, fragment=True)
    os.write(serial_master, b"stty size; echo BRIDGE_SIZE_ONE\r")
    first = read_until(b"\r\nBRIDGE_SIZE_ONE\r\n")
    assert b"31 97" in first, first
    send_resize(0, 5000)
    os.write(serial_master, b"stty size; echo BRIDGE_SIZE_CLAMPED\r")
    clamped = read_until(b"\r\nBRIDGE_SIZE_CLAMPED\r\n")
    assert b"1 1000" in clamped, clamped
    os.write(serial_master, b"printf 'BRIDGE_TERM=%s USER=%s\\n' \"$TERM\" \"$(id -un)\"; echo BRIDGE_ENV_OK\r")
    environment = read_until(b"\r\nBRIDGE_ENV_OK\r\n")
    assert b"BRIDGE_TERM=xterm-256color USER=root" in environment, environment

    os.write(serial_master, b"sleep 5\r")
    read_until(b"sleep 5\r\n")
    time.sleep(0.25)
    os.write(serial_master, b"\x1a")
    stopped = read_until(b"Stopped")
    os.write(serial_master, b"jobs -l; echo BRIDGE_JOBS_OK\r")
    jobs = read_until(b"\r\nBRIDGE_JOBS_OK\r\n")
    assert b"Stopped" in stopped and b"Stopped" in jobs, (stopped, jobs)
    os.write(serial_master, b"kill %1; echo BRIDGE_JOB_KILLED\r")
    read_until(b"BRIDGE_JOB_KILLED\r\n")

    command = ("python3 -c 'import signal; signal.signal(signal.SIGWINCH, "
               "lambda s,f: print(\"WINCH\",flush=True)); "
               "print(\"WINCH_READY\",flush=True); signal.pause()'\r").encode()
    os.write(serial_master, command)
    read_until(b"WINCH_READY\r\n")
    send_resize(42, 111)
    resized = read_until(b"WINCH\r\n")
    assert b"WINCH" in resized, resized
    os.write(serial_master, b"\x03")
    read_until(b"# ")

    keys = b"\x1b[A\x1b[H\x1b[F\x1b[3~\x1bOP\x1b[15~\x1b[24~\xe4\xb8\xad"
    invalid = b"\x1bP+CVM;W;31;97;0000\x1b\\"
    total = len(keys) + len(invalid)
    capture = ("python3 -c 'import os,tty,termios; old=termios.tcgetattr(0); "
               "tty.setraw(0); print(\"KEYREADY\",flush=True); d=b\"\"; "
               f"exec(\"while len(d)<{total}:\\n d+=os.read(0,{total}-len(d))\"); "
               "termios.tcsetattr(0,termios.TCSANOW,old); "
               "print(\"KEYHEX=\"+d.hex(),flush=True)'\r").encode()
    os.write(serial_master, capture)
    read_until(b"KEYREADY\n")
    os.write(serial_master, keys + invalid)
    expected_hex = (keys + invalid).hex().encode()
    keyout = read_until(b"KEYHEX=" + expected_hex)
    assert expected_hex in keyout, keyout
    os.write(serial_master, b"\x04")
    proc.terminate()
    proc.wait(timeout=5)
    print("Guest bridge PTY passed: root/TERM, job control, Ctrl-C, resize/clamp, SIGWINCH, key/UTF-8 and invalid-frame forwarding")
finally:
    if proc.poll() is None:
        proc.terminate()
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    os.close(serial_master)
