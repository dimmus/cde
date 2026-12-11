#!/usr/bin/env python3
"""Run with xvfb-run -a python3 tools/bench/dtterm-regress.py.

Needs a built dtterm (or set DTTERM), Xvfb/xauth, xdotool, xwd, and a C
compiler with libX11 headers. Set DTTERM_FLAGS for extra startup arguments,
for example '-fa monospace -fs 12'. Run on a private display: this test sends input
and takes ownership of PRIMARY and CLIPBOARD. The exact-color check requires
an RGB888, depth-24 TrueColor Xvfb screen (the xvfb-run default).
"""

import os
from pathlib import Path
import select
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import tty
from contextlib import ExitStack
from unittest import SkipTest


SCRIPT = Path(__file__).resolve()
HERE = SCRIPT.parent
ENABLE = b"\x1b[?2004h"
DISABLE = b"\x1b[?2004l"
BEGIN = b"\x1b[200~"
END = b"\x1b[201~"
STATUS = b"\x1b[0n"
SELECTIONS = (
    ("PRIMARY", ("click", "2"), "primary-é雪"),
    ("CLIPBOARD", ("key", "Shift+Insert"), "clipboard-ßλ"),
)


def pty_peer(path):
    """Bridge the two directions of dtterm's PTY to the controller."""
    tty.setraw(0)
    with socket.socket(socket.AF_UNIX) as conn:
        conn.connect(path)
        while True:
            ready, _, _ = select.select([0, conn], [], [])
            if conn in ready:
                data = conn.recv(4096)
                if not data:
                    return
                while data:
                    data = data[os.write(1, data):]
            if 0 in ready:
                data = os.read(0, 4096)
                if not data:
                    return
                conn.sendall(data)


def run(*args, **kwargs):
    return subprocess.run(args, timeout=5, check=True, **kwargs).stdout


def managed(stack, *args, **kwargs):
    p = stack.enter_context(subprocess.Popen(args, **kwargs))

    def stop():
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(2)
            except subprocess.TimeoutExpired:
                p.kill()

    stack.callback(stop)
    return p


def eventually(get, expected, description):
    deadline = time.monotonic() + 3
    while True:
        actual = get()
        if actual == expected:
            return
        if time.monotonic() >= deadline:
            raise AssertionError(f"{description}: expected {expected!r}, got {actual!r}")
        time.sleep(0.02)


def equal(actual, expected):
    if actual != expected:
        raise AssertionError(f"expected {expected!r}, got {actual!r}")


class Terminal:
    def __init__(self, conn):
        self.conn = conn
        deadline = time.monotonic() + 5
        while True:
            search = subprocess.run(["xdotool", "search", "--onlyvisible",
                                     "--class", "^Dtterm$"], timeout=5,
                                    capture_output=True, text=True)
            if search.returncode == 0:
                self.window, = search.stdout.split()
                break
            if time.monotonic() >= deadline:
                raise RuntimeError("dtterm window did not appear")
            time.sleep(0.02)
        run("xdotool", "windowfocus", "--sync", self.window,
            "mousemove", "--window", self.window, "120", "100")

    def input(self, *, until=None):
        """Read input up to a fence, or until a short idle period after paste."""
        data = b""
        deadline = time.monotonic() + 2
        while True:
            left = deadline - time.monotonic()
            if until is None and data:
                left = min(left, 0.1)
            if left <= 0 or not select.select([self.conn], [], [], left)[0]:
                return data
            chunk = self.conn.recv(4096)
            if not chunk:
                raise RuntimeError("dtterm closed the PTY")
            data += chunk
            if until is not None and data.endswith(until):
                return data

    def control(self, data):
        # DSR replies after parsing preceding bytes; no guessed delay for modes.
        self.conn.sendall(data + b"\x1b[5n")
        equal(self.input(until=STATUS), STATUS)

    def utf8_stream(self):
        def cursor_after(data, column):
            self.conn.sendall(b"\x1b[H\x1b[2J" + data + b"\x1b[6n")
            expected = f"\x1b[1;{column}R".encode()
            equal(self.input(until=expected), expected)

        cursor_after("AПривет雪😀Z".encode(), 13)
        cursor_after(b"\xff\x80\xc0\xafZ", 6)
        cursor_after(b"\xed\xa0\x80\xf4\x90\x80\x80Z", 9)
        cursor_after(b"\xe2\x1b[4GZ", 5)
        cursor_after(b"\x1b%@" + "雪".encode() + b"\x1b%GZ", 4)
        cursor_after(b"\x1b(0lqk\x1b(BZ", 5)
        for data in ("Ж".encode(), "雪".encode(), "😀".encode()):
            for split in range(1, len(data)):
                self.control(b"\x1b[H\x1b[2J")
                self.conn.sendall(data[:split])
                time.sleep(0.05)
                expected = b"\x1b[1;2R" if len(data) == 2 else b"\x1b[1;3R"
                self.conn.sendall(data[split:] + b"\x1b[6n")
                equal(self.input(until=expected), expected)

    def title(self, value, terminator):
        self.conn.sendall(b"\x1b]2;" + value + terminator)
        eventually(lambda: run("xdotool", "getwindowname", self.window,
                               capture_output=True).rstrip(b"\n"), value, "WM_NAME")
        self.control(b"")

    def _xwd(self):
        dump = run("xwd", "-silent", "-nobdrs", "-id", self.window,
                   stdout=subprocess.PIPE)
        # Skip the XWD header and colormap entries (including their padding).
        header = struct.unpack_from(">25I", dump)
        return header, dump[header[0] + 12 * header[19]:]

    def screen(self):
        return self._xwd()[1]

    def extended_colors(self):
        header, _ = self._xwd()
        if (header[2:4] != (2, 24) or header[11] != 32 or
                header[13:17] != (4, 0xff0000, 0x00ff00, 0x0000ff)):
            raise SkipTest("requires a depth-24 RGB888 TrueColor XWD image")
        unpack = struct.Struct("<I" if header[7] == 0 else ">I").iter_unpack
        expected = (0x01d2ad, 0xeb2c5c, 0xaf87d7, 0x767676, 0x5c5cff, 0xffff00)
        self.control(b"\x1b[?25l\x1b[0m\x1b[2J\x1b[H"
                     b"\x1b[38;2;1;210;173;48;2;235;44;92mMMMMMMMM\x1b[0m\r\n"
                     b"\x1b[38;5;140;48;5;243mMMMMMMMM\x1b[0m\r\n"
                     b"\x1b[94;103mMMMMMMMM\x1b[0m")

        def missing_colors():
            pixels = {value & 0xffffff for value, in unpack(self.screen())}
            return tuple(f"#{color:06x}" for color in expected if color not in pixels)

        eventually(missing_colors, (), "missing exact RGB pixels")

    def scroll(self, key):
        # The x reaches the raw PTY after dtterm handles Home/End.
        run("xdotool", "key", key, "x")
        equal(self.input(until=b"x"), b"x")

    def clear_history(self):
        self.control(b"\x1b[?25l\x1b[2J\x1b[H" + b"".join(
            f"scrollback row {i:02d}\r\n".encode() for i in range(32)))
        bottom = self.screen()
        self.scroll("Home")
        if self.screen() == bottom:
            raise AssertionError("test setup: Home did not reveal scrollback")
        self.scroll("End")
        if self.screen() != bottom:
            raise AssertionError("test setup: End did not restore the visible screen")
        self.control(b"\x1b[3J")
        if self.screen() != bottom:
            raise AssertionError("CSI 3 J changed the visible screen")
        self.scroll("Home")
        if self.screen() != bottom:
            raise AssertionError("Home still reveals scrollback after CSI 3 J")


def selection(stack, helper, name, payload):
    owner = managed(stack, str(helper), name, stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE)
    owner.stdin.write(payload)
    owner.stdin.close()
    if not select.select([owner.stdout], [], [], 5)[0] or owner.stdout.readline() != b"ready\n":
        raise RuntimeError(f"could not own {name} selection")


def tests(term):
    failures = 0

    def check(label, fn, *args):
        nonlocal failures
        try:
            fn(*args)
        except SkipTest as err:
            print(f"SKIP {label}: {err}", flush=True)
        except AssertionError as err:
            print(f"FAIL {label}: {err}", flush=True)
            failures += 1
        else:
            print(f"PASS {label}", flush=True)

    def paste(mode, gesture, expected):
        term.control(mode)
        run("xdotool", *gesture)
        equal(term.input(), expected)

    for state, mode, bracket in (
        ("initial/off", b"", False),
        ("on", ENABLE, True),
        ("DECRST/off", DISABLE, False),
        ("DECSTR/off", ENABLE + b"\x1b[!p", False),
        ("RIS/off", ENABLE + b"\x1bc", False),
    ):
        for name, gesture, text in SELECTIONS:
            expected = text.encode() + b"\rsecond\tline\rend"
            if bracket:
                expected = BEGIN + expected + END
            check(f"{name} {state}", paste, mode, gesture, expected)

    check("CSI 3 J clears history only", term.clear_history)
    check("UTF-8 scalar widths, split input and malformed recovery", term.utf8_stream)
    check("OSC 2 BEL", term.title, b"dtterm OSC BEL", b"\x07")
    check("OSC 2 ST", term.title, b"dtterm OSC ST", b"\x1b\\")
    check("SGR exact RGB, indexed and bright ANSI", term.extended_colors)
    return int(bool(failures))


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--pty-peer":
        return pty_peer(sys.argv[2])
    if sys.argv[1:] == ["--help"]:
        print(__doc__)
        return 0
    if len(sys.argv) != 1:
        raise SystemExit(__doc__)
    if not os.environ.get("DISPLAY"):
        raise SystemExit(__doc__)
    for exe in ("xdotool", "xwd", "cc"):
        if not shutil.which(exe):
            raise SystemExit(f"dtterm-regress: missing {exe}")
    dtterm = os.environ.get("DTTERM", str(HERE.parents[1] / "programs/dtterm/dtterm"))
    flags = shlex.split(os.environ.get("DTTERM_FLAGS", ""))
    with ExitStack() as stack:
        work = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="dtterm-regress-")))
        helper = work / "selection"
        run("cc", "-o", str(helper), str(HERE / "dtterm-selection.c"), "-lX11")
        for name, _, text in SELECTIONS:
            selection(stack, helper, name,
                      text.encode() + b"\x07\nse\x00cond\tli\x1bne\rend\x08\x7f")
        server = stack.enter_context(socket.socket(socket.AF_UNIX))
        path = str(work / "pty")
        server.bind(path)
        server.listen(1)
        server.settimeout(8)
        managed(stack, dtterm, *flags, "-geometry", "80x12", "+sb", "-sl", "100",
                "-xrm", "*blinkRate: 0", "-e", sys.executable, "-I", str(SCRIPT),
                "--pty-peer", path, stdin=subprocess.DEVNULL,
                env=dict(os.environ, HOME=str(work),
                         LC_ALL=os.environ.get("DTTERM_LOCALE", "C.UTF-8")))
        conn, _ = server.accept()
        return tests(Terminal(stack.enter_context(conn)))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as err:
        sys.exit(f"dtterm-regress: {err}")
