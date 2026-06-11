#!/usr/bin/env python3
"""Dev tool: drive flipctld in a pty and print the final screen as ASCII.

A minimal VT100 output emulator -- just enough to capture the ANSI terminal
backend: cursor addressing, screen erase, and SGR (ignored for layout). This
mirrors the proto's tools/capture.py, but execs the C binary and sets the pty
window size, since the ANSI backend centers via TIOCGWINSZ rather than $LINES.

Usage: tools/capture.py MANIFEST [key ...]   keys: up down left right enter
       (also `wait:<seconds>` to let a running command stream)
"""
import fcntl
import os
import pty
import re
import select
import struct
import sys
import termios
import time

KEYS = {"up": b"\x1b[A", "down": b"\x1b[B", "right": b"\x1b[C",
        "left": b"\x1b[D", "enter": b"\r"}
ROWS, COLS = 24, 80
BIN = os.environ.get("FLIPCTLD", "./flipctld")


class Screen:
    def __init__(self):
        self.cells = [[" "] * COLS for _ in range(ROWS)]
        self.r = self.c = 0

    def feed(self, data):
        i = 0
        while i < len(data):
            ch = data[i]
            if ch == "\x1b":
                m = re.match(r"\x1b\[([0-9;?]*)([a-zA-Z])", data[i:])
                if m:
                    self._csi(m.group(1), m.group(2))
                    i += m.end()
                    continue
                i += 2 if i + 1 < len(data) else 1
                continue
            if ch == "\r":
                self.c = 0
            elif ch == "\n":
                self.r = min(ROWS - 1, self.r + 1)
            elif ch == "\x08":
                self.c = max(0, self.c - 1)
            elif ch >= " ":
                if self.r < ROWS and self.c < COLS:
                    self.cells[self.r][self.c] = ch
                self.c += 1
            i += 1

    def _csi(self, params, final):
        p = [int(x) if x else 0 for x in params.replace("?", "").split(";")]
        if final == "H":
            self.r = max(0, (p[0] or 1) - 1)
            self.c = max(0, (p[1] if len(p) > 1 else 1) - 1)
        elif final == "J":
            self.cells = [[" "] * COLS for _ in range(ROWS)]
        elif final == "K":
            for c in range(self.c, COLS):
                self.cells[self.r][c] = " "

    def render(self):
        lines = ["".join(row).rstrip() for row in self.cells]
        while lines and not lines[-1]:
            lines.pop()
        while lines and not lines[0]:
            lines.pop(0)
        return "\n".join(lines)


def main():
    manifest = sys.argv[1]
    keys = sys.argv[2:]
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["TERM"] = "xterm"
        os.execvp(BIN, [BIN, manifest])
    # Tell the child it lives in an 80x24 window.
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", ROWS, COLS, 0, 0))
    scr = Screen()

    def drain(wait):
        end = time.time() + wait
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    return
                scr.feed(chunk.decode("utf-8", "replace"))

    drain(0.6)
    for key in keys:
        if key.startswith("wait:"):
            drain(float(key.split(":", 1)[1]))
            continue
        os.write(fd, KEYS.get(key, key.encode()))
        drain(0.4)
    print(scr.render())
    try:
        for _ in range(6):
            os.write(fd, b"q")
            drain(0.1)
    except OSError:
        pass
    try:
        os.close(fd)
    except OSError:
        pass
    os.waitpid(pid, 0)


if __name__ == "__main__":
    main()
