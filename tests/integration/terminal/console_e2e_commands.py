"""Guest command builders shared with host-side syntax regressions."""


def curses_ready_packet(token):
    if not token or any(ch not in "0123456789abcdef" for ch in token):
        raise ValueError("curses readiness token must be lowercase hexadecimal")
    return f"\x1bP+CVM;E2E_CURSES_READY;{token}\x1b\\".encode("ascii")


def curses_python_source(token):
    ready_hex = curses_ready_packet(token).hex()
    return (
        "import curses\n"
        "import sys\n"
        "resize_seen = []\n"
        "def app(s):\n"
        "    s.keypad(True)\n"
        "    s.addstr(0, 0, \"E2E_CURSES_READY\")\n"
        "    s.refresh()\n"
        "    s.timeout(500)\n"
        "    while s.getch() != -1:\n"
        "        pass\n"
        f"    sys.stdout.write(bytes.fromhex(\"{ready_hex}\").decode(\"ascii\"))\n"
        "    sys.stdout.flush()\n"
        "    s.timeout(-1)\n"
        "    while True:\n"
        "        if s.getch() == curses.KEY_RESIZE:\n"
        "            resize_seen.append(True)\n"
        "            return\n"
        "curses.wrapper(app)\n"
        "sys.stdout.write(chr(13) + chr(10))\n"
        "sys.stdout.flush()\n"
        "if resize_seen:\n"
        "    print(\"E2E_CURSES_RESIZED\", flush=True)\n"
        "print(\"E2E_CURSES_DONE\", flush=True)\n"
    )


def curses_shell_command(token):
    source = curses_python_source(token)
    return "python3 -c 'exec(\"\"\"" + source + "\"\"\")'"
