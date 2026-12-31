"""Exact UART marker and prompt matching for console_e2e.py."""


def has_complete_line(data, token):
    """Match a whole terminated line after recognized leading terminal controls."""
    marker = token.encode() if isinstance(token, str) else token
    for raw_line in data.split(b"\n")[:-1]:
        if raw_line.endswith(b"\r"):
            raw_line = raw_line[:-1]
        while True:
            if raw_line.startswith(b"\r"):
                raw_line = raw_line[1:]
                continue
            if raw_line.startswith(b"\x1b["):
                end = 2
                while end < len(raw_line) and 0x30 <= raw_line[end] <= 0x3F:
                    end += 1
                while end < len(raw_line) and 0x20 <= raw_line[end] <= 0x2F:
                    end += 1
                if end < len(raw_line) and 0x40 <= raw_line[end] <= 0x7E:
                    raw_line = raw_line[end + 1:]
                    continue
            if (len(raw_line) >= 2 and raw_line[0] == 0x1B and
                    0x30 <= raw_line[1] <= 0x3F):
                raw_line = raw_line[2:]
                continue
            break
        if raw_line == marker:
            return True
    return False


def prompt_present(data, prompt):
    """Match an unterminated prompt only at the current stream end."""
    marker = prompt.encode() if isinstance(prompt, str) else prompt
    if not data.endswith(marker):
        return False
    before = data[:-len(marker)]
    return (before.endswith(b"\x1b[?2004h") or
            before.endswith(b"\r") or before.endswith(b"\n"))


def stopped_job_line(data):
    return any(line.lstrip(b"\r").startswith(b"[1]+") and b"Stopped" in line
               for line in data.split(b"\n")[:-1])
