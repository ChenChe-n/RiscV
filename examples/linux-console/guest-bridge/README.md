# Guest serial-to-PTY bridge

The default guest helper uses the installed Python 3 standard library and needs
no compiler. On a RISC-V guest with the TUNA apt source configured:

```sh
apt-get update
apt-get install -y python3 ncurses-term
chmod +x cvm-serial-pty.py
./install.sh ./cvm-serial-pty.py
```

`cvm-serial-pty.c` and `build.sh` remain available when a guest C compiler is
already installed; the same systemd unit and installer can install that binary.

`install.sh` saves the existing `tty-shell.service`, its drop-in, and the
`serial-getty@ttyS0.service` unit/drop-in under `/root/cvm-serial-pty-backup`.
It installs the helper and service unit, then schedules `start-worker.sh` in a
separate transient systemd unit two seconds later. The worker disables and
masks both old serial login units, records each step in
`/var/log/cvm-serial-pty-status.log`, and starts the bridge. The delay lets the
invoking root serial shell return before systemd stops its agetty cgroup. The
installer records each old unit's enabled and active state; rollback restores
those states along with the saved service files and drop-ins. Kernel boot output through
`console=ttyS0` remains enabled. The bridge runs a root login Bash on a PTY
with `TERM=xterm-256color`; the helper restarts Bash if it exits and systemd
restarts the helper if it fails. Run `rollback.sh` to restore the saved units.

The host sends `ESC P +CVM;W;<rows>;<cols>;<CRC16> ESC \\`. CRC is CRC-16/CCITT-FALSE
(poly 0x1021, init 0xffff) over ASCII `CVM;W;<rows>;<cols>`. Values are clamped
to 1..1000. The guest parser buffers at most 64 bytes, consumes only a complete
valid packet, and forwards malformed/oversized sequences byte-for-byte to the
PTY. The bridge emits `ESC P +CVM;READY ESC \\` once after owning the UART and
starting the PTY shell. The host waits for that exact marker before sending any
resize packet; without it the host stays in plain serial mode. The host hides
only this marker from stdout; `CVM_CONSOLE_FILEOUT` and FEED matching retain
the raw UART bytes.

PTY resize uses `TIOCSWINSZ`, so the kernel updates `stty size` and sends
SIGWINCH to the PTY foreground process group. No terminal dimensions are
injected through `CVM_CONSOLE_FILEIN`.
