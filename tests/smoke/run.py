#!/usr/bin/env python3
"""Smoke tests of xted on a real pseudo-terminal: what the user sees and the files it writes.

Usage: tests/smoke/run.py [path/to/xted] [name ...]   (make smoke)
Every scenario runs in its own temporary folder, with its own configuration and state folders,
so the user's files and sessions are never touched."""
import glob
import os
import re
import signal
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vt import Run, ESC, UP, DOWN, RIGHT, LEFT, HOME, END, ENTER, BS, ctrl, alt  # noqa: E402

EXE = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].isidentifier() else "./xted")
ONLY = [a for a in sys.argv[1:] if a.isidentifier()]
SCENARIOS = []
failures = 0


def scenario(f):
    SCENARIOS.append(f)
    return f


def check(name, ok, detail=""):
    global failures
    print(("ok   " if ok else "FAIL ") + name)
    if not ok:
        failures += 1
        if detail:
            print("     " + detail.replace("\n", "\n     "))


class Box:
    """A temporary project folder with its own configuration and state."""

    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="xted-smoke-")
        self.cfg = os.path.join(self.dir, ".cfg")
        self.state = os.path.join(self.dir, ".state")
        os.makedirs(os.path.join(self.cfg, "xted"))
        os.makedirs(self.state)

    def path(self, name):
        return os.path.join(self.dir, name)

    def write(self, name, text):
        p = self.path(name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
        return p

    def read(self, name):
        with open(self.path(name)) as f:
            return f.read()

    def run(self, args, rows=24, cols=80, env=None, replies=None, exe=None):
        # the channel of the single instance is the box's: never the one of a real xted
        # and no graphical session: the copies never reach the clipboard of the desktop
        e = {"XDG_CONFIG_HOME": self.cfg, "XDG_STATE_HOME": self.state,
             "XTED_IPC": os.path.join(self.dir, ".ipc.sock"), "WAYLAND_DISPLAY": "", "DISPLAY": "",
             "XTED_UPDATE_CMD": ""}      # never GitHub: the scenarios give their own answer
        if env:
            e.update(env)
        # the scenarios count the rows from the top without the menu bar, but its own
        cfg = os.path.join(self.cfg, "xted", "config")
        text = open(cfg).read() if os.path.exists(cfg) else ""
        if "menubar" not in text:
            with open(cfg, "w") as f:
                f.write("menubar = off\n" + text)
        return Run(exe or EXE, args, rows, cols, e, cwd=self.dir, replies=replies)

    def close(self):
        shutil.rmtree(self.dir, ignore_errors=True)


def quit_(r, discard=False):
    r.type(ESC, ctrl("q"))
    if discard:
        r.type("n")
    return r.finish()


@scenario
def files_and_quit():
    b = Box()
    b.write("old.txt", "old\n")
    r = b.run(["old.txt"])
    t = r.screen().text()
    check("the hint of the keys is shown", "Ctrl+S" in t and "Alt+X" in t, t[-200:])
    quit_(r)
    r = b.run(["notes.txt"])
    t = r.screen().text()
    check("a new file opens with its name in the status bar", "notes.txt" in t and "New file" in t)
    r.type("hello world", ctrl("s"))
    check("Ctrl+S writes the file", os.path.exists(b.path("notes.txt")) and b.read("notes.txt").startswith("hello world"))
    r.type("!", ctrl("q"))
    check("quitting with changes asks", "unsaved" in r.screen().text().lower())
    r.type("n")
    st = r.finish()
    check("answering no quits without saving", st == 0 and b.read("notes.txt").startswith("hello world") and
          "!" not in b.read("notes.txt"), "exit %r" % st)
    b.close()


@scenario
def palette():
    b = Box()
    b.write("a.py", "x = 1\n")
    r = b.run(["a.py"])
    r.type(alt("x"))
    t = r.screen().text()
    check("Alt+X opens the palette in sections", "Actions · File" in t and "Save" in t and "Ctrl+S" in t)
    r.type("toggle auto-p")
    t = r.screen().text()
    check("a setting shows its value", "Toggle auto-pairs" in t and " on" in t)
    r.type(ENTER)
    t = r.screen().text()
    check("Enter on a setting changes it and the palette stays open", "Command" in t and " off" in t, t[-400:])
    r.type(ESC)
    check("Esc closes the palette", "Command ›" not in r.screen().text())
    r.type(alt("x"))
    t = r.screen().text()
    check("the palette opens again on the setting used last", "Toggle auto-pairs" in t)
    quit_(r)
    b.close()


@scenario
def italian():
    b = Box()
    b.write("a.txt", "x\n")
    r = b.run(["a.txt"], cols=140, env={"LANG": "it_IT.UTF-8"})
    r.type(alt("x"))
    t = r.screen().text()
    check("with LANG=it the palette is in Italian", "Azioni · File" in t and "Salva" in t, t[-300:])
    r.type("lingua")
    t = r.screen().text()
    check("the row of the language names its catalog file", "Italiano" in t and "lang/it" in t, t[-300:])
    quit_(r)
    b.close()


@scenario
def symbols_and_buffers():
    b = Box()
    b.write("m.c", "#include <stdio.h>\n\nstatic int add(int a, int b)\n{\n    return a + b;\n}\n\n"
                   "int main(void)\n{\n    return add(1, 2);\n}\n")
    b.write("n.txt", "other\n")
    r = b.run(["m.c", "n.txt"])
    r.type(ctrl("e"))
    t = r.screen().text()
    check("Ctrl+E lists the buffers", "Buffer" in t and "m.c" in t and "n.txt" in t)
    r.type(ESC, ctrl("t"))
    t = r.screen().text()
    check("Ctrl+T lists the functions with their parameters and lines",
          "Symbols" in t and "add" in t and "(int a, int b)" in t and "main" in t, t[-500:])
    r.type("mai", ENTER)
    check("choosing a symbol moves the cursor to it", "Ln 8" in r.screen().text())
    quit_(r)
    b.close()


@scenario
def search_bar():
    b = Box()
    b.write("s.txt", "alpha beta\nbeta gamma\n")
    r = b.run(["s.txt"], cols=100)
    r.type(ctrl("f"), "beta")
    t = r.screen().text()
    check("the search bar counts the matches", "1/2" in t, t[-200:])
    check("the search bar shows the keys it takes", "Alt+C" in t and "Alt+W" in t and "Esc" in t)
    r.type(ESC)
    quit_(r)
    b.close()


@scenario
def field_editing():
    b = Box()
    b.write("s.txt", "alpha beta\nbeta gamma\n")
    r = b.run(["s.txt"], cols=100)
    r.type(ctrl("f"), "gmma", LEFT, LEFT, LEFT, "a", 0.3)
    sc = r.screen()
    check("the search bar: a letter typed in the middle of the text", "Find: gamma" in sc.text()
          and "1/1" in sc.text(), sc.text()[-200:])
    check("and the cursor stays where it is typing", sc.r == 23 and sc.c == len("Find: ga"),
          (sc.r, sc.c))
    # Save as proposes the name of the file: changed in the middle and at the end, not retyped
    r.type(ESC, alt("s"), 0.3, HOME, "note", END, "\x1b[1;5D", "\x1b[3;5~", "md", 0.3)
    t = r.screen().lines()[-1]
    check("a prompt: Home, End, Ctrl+Left and Ctrl+Del in the name", t.startswith(
        "Save as: notes.md "), t)
    r.type(ENTER, 0.5)
    check("and the name is the one corrected", b.read("notes.md") == "alpha beta\nbeta gamma\n")
    quit_(r)
    b.close()


@scenario
def cat_view():
    md = "# Title\n\nSome **bold** text, then a list:\n\n- one\n- two\n\n```c\nint x;\n```\n"
    b = Box()
    b.write("doc.md", md)
    env = {"XDG_CONFIG_HOME": b.cfg, "XDG_STATE_HOME": b.state, "LANG": "C", "LC_ALL": "",
           "COLUMNS": "40", "NO_COLOR": ""}
    out = subprocess.run([EXE, "--cat", "doc.md"], cwd=b.dir, capture_output=True, text=True,
                         env=dict(os.environ, **env))
    check("--cat into a pipe: the text rendered, with no escape sequences and no spaces at the "
          "end", out.returncode == 0 and out.stdout.startswith("Title\n") and "bold text" in
          out.stdout and "\x1b" not in out.stdout and " \n" not in out.stdout and
          "int x;" in out.stdout and "**" not in out.stdout, out.stdout + out.stderr)
    check("as wide as $COLUMNS", max(len(x) for x in out.stdout.splitlines()) <= 40, out.stdout)
    out = subprocess.run([EXE, "--cat", "-"], input="*hi*\n", capture_output=True, text=True,
                         env=dict(os.environ, **env))
    check("--cat - reads stdin", out.returncode == 0 and out.stdout == "hi\n", repr(out.stdout))
    out = subprocess.run([EXE, "--cat", "nothere.md"], cwd=b.dir, capture_output=True, text=True,
                         env=dict(os.environ, **env))
    check("a file that is not there: a message and status 1",
          out.returncode == 1 and "nothere.md" in out.stderr, out.stderr)
    r = b.run(["--cat", "doc.md"], cols=60, env={"COLORTERM": "truecolor"})
    r.finish()
    check("--cat on a terminal: colours and bold, as wide as the terminal",
          r.status == 0 and b"\x1b[38;2;" in r.out and b"\x1b[1m" in r.out and
          b"\x1b[?1049h" not in r.out, r.out[:300])
    check("and the state of the editor is left alone", not os.listdir(b.state), os.listdir(b.state))

    r = b.run(["--view", "doc.md"], rows=12, cols=50)
    t = r.screen().text()
    check("--view shows the file rendered, no menu or tabs, and its keys",
          "Title" in t and "**" not in t and "Q quit" in t and "[Preview]" in t and
          "File  Edit" not in t, t)
    r.type("xyz", "\x7f", 0.3)
    check("typing changes nothing", "xyz" not in r.screen().text() and "read-only" not in
          r.screen().text(), r.screen().text())
    r.resize(12, 30)
    t = r.screen().text()
    check("a narrower terminal: the text is laid out again", "Title" in t and "bold" in t and
          all(len(x.rstrip()) <= 30 for x in r.screen().lines()), t)
    r.type(ctrl("f"), "two", ENTER, 0.3)
    check("Ctrl+F searches in it", "Find" not in r.screen().lines()[-1], r.screen().text())
    r.type("q")
    check("q leaves it", r.finish() == 0)
    check("with nothing of the editor's state written (session, recent files)",
          not os.listdir(b.state), os.listdir(b.state))

    # the other files: as they are into a pipe, coloured on a terminal, as sources in --view
    src = "int main(void)\r\n{\r\n\treturn 0; /* zero */\r\n}\r\n"
    b.write("a.c", src)
    out = subprocess.run([EXE, "--cat", "a.c"], cwd=b.dir, capture_output=True, env=dict(
        os.environ, **env))
    check("--cat of a source into a pipe: the very bytes of the file",
          out.returncode == 0 and out.stdout == src.encode(), repr(out.stdout))
    out = subprocess.run([EXE, "--cat", "--lang", "Markdown", "doc.md"], cwd=b.dir,
                         capture_output=True, text=True, env=dict(os.environ, **env))
    check("--lang Markdown: the source of a Markdown file", out.stdout == md, repr(out.stdout))
    out = subprocess.run([EXE, "--cat", "--lang", "nolang", "a.c"], cwd=b.dir,
                         capture_output=True, text=True, env=dict(os.environ, **env))
    check("--lang with no such language: a message and status 2",
          out.returncode == 2 and "nolang" in out.stderr, out.stderr)
    r = b.run(["--cat", "--lang", "sh", "-"], cols=60, env={"COLORTERM": "truecolor"})
    r.type("echo hi\n", "\x04", 0.3)
    r.finish()
    check("--cat --lang sh - on a terminal: stdin coloured as Shell",
          r.status == 0 and b"\x1b[38;2;" in r.out and b"echo" in r.out, r.out[:300])
    r = b.run(["--cat", "a.c"], cols=60, env={"COLORTERM": "truecolor"})
    r.finish()
    check("--cat of a source on a terminal: colours, tabs as spaces",
          r.status == 0 and b"\x1b[38;2;" in r.out and b"\t" not in r.out and
          b"\x1b[?1049h" not in r.out, r.out[:300])

    r = b.run(["--view", "a.c"], rows=12, cols=50)
    t = r.screen().text()
    check("--view of a source: the file itself, no menu or tabs",
          "return 0;" in t and "[Preview]" not in t and "Q quit" in t and "File  Edit" not in t, t)
    r.type("xyz", ENTER, "\x1b[B", 0.3)
    t = r.screen().text()
    check("typing changes nothing, the arrows move the cursor", "xyz" not in t and "Ln 2" in t, t)
    r.type("q")
    check("q leaves it", r.finish() == 0)
    check("and still nothing of the editor's state", not os.listdir(b.state), os.listdir(b.state))
    b.close()


@scenario
def hex_editor():
    b = Box()
    data = bytes(range(32)) + b"hello world\n"
    with open(b.path("bin.dat"), "wb") as f:
        f.write(data)
    r = b.run(["bin.dat"], rows=14, cols=80)
    check("a file with NUL bytes: the message says the key of the hex view",
          "Alt+Shift+H" in r.screen().text(), r.screen().lines()[-1])
    r.type(alt("H"), 0.4)
    t = r.screen().text()
    check("Alt+Shift+H shows the bytes: offset, hex, text",
          "00000000  00 01 02 03 04 05 06 07  08 09 0a 0b 0c 0d 0e 0f |................|" in t and
          "|hello world.    |" in t and "0x00000000" in t, t)
    r.type("41", "\t", "Z", 0.3)
    t = r.screen().text()
    check("two digits write a byte, Tab goes to the text column",
          "00000000  41 5a 02 03" in t and "|AZ.." in t and "[+]" in t, t)
    r.type("\x1b[2~", "!", 0.3)                       # Ins: typing inserts
    check("Ins: the typing inserts", "41 5a 21 02 03" in r.screen().text() and
          "INS" in r.screen().text(), r.screen().text())
    r.type(ctrl("g"), "0x20", ENTER, 0.3)
    check("Ctrl+G goes to an offset", "0x00000020" in r.screen().text(), r.screen().lines()[-2])
    r.type(ctrl("f"), '"world"', ENTER, 0.3)
    check("Ctrl+F finds a text", "0x00000027" in r.screen().text(), r.screen().lines()[-2])
    r.type(ctrl("s"), 0.3)
    with open(b.path("bin.dat"), "rb") as f:
        got = f.read()
    check("Ctrl+S writes the very bytes", got == b"AZ!" + data[2:], repr(got[:8]))
    r.type(alt("H"), 0.4)
    t = r.screen().text()
    check("Alt+Shift+H again: the text, with the cursor on the same byte",
          "Ln 2," in t and "AZ!" in t and "|AZ" not in t, t)
    quit_(r)
    b.close()


@scenario
def hex_compare():
    b = Box()
    with open(b.path("a.bin"), "wb") as f:
        f.write(b"0123456789abcdef0123")
    with open(b.path("b.bin"), "wb") as f:
        f.write(b"0123X56789abcdeY0123Z")
    env = {"XDG_CONFIG_HOME": b.cfg, "XDG_STATE_HOME": b.state, "LANG": "C", "LC_ALL": ""}
    out = subprocess.run([EXE, "--cat", "--hex", "a.bin"], cwd=b.dir, capture_output=True,
                         text=True, env=dict(os.environ, **env))
    check("--cat --hex into a pipe: as hexdump -C",
          out.returncode == 0 and out.stdout ==
          "00000000  30 31 32 33 34 35 36 37  38 39 61 62 63 64 65 66  |0123456789abcdef|\n"
          "00000010  30 31 32 33                                       |0123|\n"
          "00000014\n", out.stdout + out.stderr)
    out = subprocess.run([EXE, "--hex", "--diff", "a.bin"], cwd=b.dir, capture_output=True,
                         text=True, env=dict(os.environ, **env))
    check("--diff with one file: a message and status 2",
          out.returncode == 2 and "two files" in out.stderr, out.stderr)

    r = b.run(["--hex", "--diff", "a.bin", "b.bin"], rows=14, cols=150)
    t = r.screen().text()
    check("--hex --diff: the two files side by side in hex, the differences counted",
          t.count("00000000  30 31 32 33") == 2 and "3 differences" in t, t)
    r.type("\x1b[19~", 0.3)
    t = r.screen().text()
    check("F8 goes to the first difference", "0x00000004" in t and "Difference at" in t, t)
    r.type("\x1b[19~", "\x1b[19~", "\x1b[19;2~", 0.3)
    check("F8 again, Shift+F8 back", "0x0000000F" in r.screen().text(), r.screen().text())
    r.type(alt("x"), "List of the differences", ENTER, 0.4)
    t = r.screen().text()
    check("the list of the differences, in a pane below",
          "a.bin  |  b.bin: 3 differences, 3 bytes" in t and "0x00000004       1  34 | 58" in t,
          t)
    quit_(r)

    # the session keeps the hex view
    r = b.run(["a.bin"], rows=14, cols=100)
    r.type(alt("H"), 0.3, "\x1b[C", "\x1b[C", 0.2)
    quit_(r)
    r = b.run([], rows=14, cols=100)
    t = r.screen().text()
    check("the session opens the file again in hex, at its byte",
          "00000000  30 31 32 33" in t and "0x00000002" in t, t)
    quit_(r)

    r = b.run(["--view", "--hex", "b.bin"], rows=12, cols=100)
    t = r.screen().text()
    check("--view --hex: the bytes to read, no menu", "00000010  30 31 32 33 5a" in t and
          "File  Edit" not in t, t)
    r.type("41", 0.3)
    check("typing changes nothing", "00000000  30 31" in r.screen().text(), r.screen().text())
    r.type("q")
    check("q leaves it", r.finish() == 0)
    b.close()


def png_bytes(w, h, pixel):
    """A PNG of w x h RGB pixels, pixel(x, y) giving each one: written with the standard library."""
    import struct, zlib
    raw = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(w)) for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


@scenario
def image_view():
    b = Box()
    red = png_bytes(40, 20, lambda x, y: (255, 0, 0) if x < 20 else (0, 0, 255))
    with open(b.path("red.png"), "wb") as f:
        f.write(red)
    with open(b.path("sky.png"), "wb") as f:
        f.write(png_bytes(8, 8, lambda x, y: (0, 200, 255)))
    b.write("notes.txt", "x\n")
    env = {"COLORTERM": "truecolor"}
    r = b.run(["red.png"], rows=16, cols=80, env=env)
    s = r.screen()
    t = s.text()
    check("an image opens as pixels: half blocks, its size in the status line",
          "\u2580" in t and "PNG  40\u00d720" in t and "fit" in t, t)
    row = s.lines().index(next(x for x in s.lines() if "\u2580" in x))
    cells = [s.back[row][x] for x in range(s.cols) if s.cells[row][x] == "\u2580"]
    check("the colors of the image: red on the left, blue on the right",
          cells and cells[0] == (255, 0, 0) and cells[-1] == (0, 0, 255), repr(cells[:3]))
    r.type("1", 0.3)
    check("1: a pixel for each half cell", "100%" in r.screen().text(), r.screen().lines()[-2])
    r.type("+", 0.3)
    check("+ zooms in", "150%" in r.screen().text(), r.screen().lines()[-2])
    r.type("0", 0.3)
    check("0: as large as the pane again", "(fit)" in r.screen().text(), r.screen().lines()[-2])
    r.type("\t", 0.3)
    check("Tab switches the checkerboard", "Checkerboard off" in r.screen().text(),
          r.screen().lines()[-1])
    r.type("\x1b[6~", 0.4)
    t = r.screen().text()
    check("PgDn: the next image of the folder, in its place", "sky.png (2 / 2)" in t and
          "PNG  8\u00d78" in t and "red.png" not in r.screen().lines()[0], t)
    r.type(alt("H"), 0.4)
    check("Alt+Shift+H: its bytes", "89 50 4e 47" in r.screen().text(), r.screen().text())
    r.type(alt("H"), 0.4)
    check("and back to the image", "PNG  8\u00d78" in r.screen().text(), r.screen().text())
    quit_(r)

    # the file browser shows the image it is on; Enter opens it
    r = b.run(["notes.txt"], rows=16, cols=80, env=env)
    r.type(ctrl("b"), 0.3)
    for _ in range(4):
        if "PNG  40\u00d720" in r.screen().text():
            break
        r.type("\x1b[B", 0.3)
    t = r.screen().text()
    check("the browser on an image: the pane shows it", "PNG  40\u00d720" in t and "\u2580" in t, t)
    r.type("\x1b[B", 0.3)
    check("on the next file: that one", "PNG  8\u00d78" in r.screen().text(), r.screen().text())
    r.type(ESC, 0.3)
    t = r.screen().text()
    check("Esc: the text again", "\u2580" not in t and "PNG" not in t, t)
    r.type(ctrl("b"), 0.3)
    for _ in range(4):
        if "PNG  8\u00d78" in r.screen().text():
            break
        r.type("\x1b[B", 0.3)
    r.type(ENTER, 0.4)
    t = r.screen().text()
    check("Enter opens it in a tab", "sky.png" in t and "PNG  8\u00d78" in t, t)
    quit_(r)

    out = subprocess.run([EXE, "--cat", "red.png"], cwd=b.dir, capture_output=True)
    check("--cat into a pipe: the bytes of the file", out.stdout == red, repr(out.stdout[:20]))
    r = b.run(["--cat", "red.png"], cols=30, env=env)
    r.finish()
    check("--cat on a terminal: the image in half blocks, as wide as the terminal",
          r.status == 0 and "\u2580".encode() in r.out and b"48;2;255;0;0" in r.out, r.out[:200])
    r = b.run(["--view", "red.png"], rows=12, cols=60, env=env)
    t = r.screen().text()
    check("--view: the image, no menu", "\u2580" in t and "File  Edit" not in t, t)
    r.type("q")
    check("q leaves it", r.finish() == 0)
    b.close()


SIXEL_TERM = {b"\x1b[16t": b"\x1b[6;20;10t", b"\x1b[c": b"\x1b[?62;4;22c"}
KITTY_TERM = {b"a=q": b"\x1b_Gi=31;OK\x1b\\", b"\x1b[16t": b"\x1b[6;20;10t",
              b"\x1b[c": b"\x1b[?62;22c"}


@scenario
def image_gfx():
    b = Box()
    with open(b.path("red.png"), "wb") as f:
        f.write(png_bytes(40, 20, lambda x, y: (255, 0, 0) if x < 20 else (0, 0, 255)))
    env = {"COLORTERM": "truecolor"}

    # a terminal with Sixel: asked once, the image drawn in it, half blocks under a menu
    r = b.run(["red.png"], rows=16, cols=80, env=env, replies=SIXEL_TERM)
    r.wait(0.5)
    s = r.screen()
    check("the terminal is asked about images once",
          r.out.count(b"\x1b[c") == 1 and r.out.count(b"a=q") == 1, repr(r.out[:300]))
    check("Sixel: the image as pixels, in the pane, no half blocks",
          [i[0] for i in s.images] == ["sixel"] and "\u2580" not in s.text() and
          "\"1;1;560;280" in s.images[0][3], repr([i[:3] for i in s.images]))
    n = len(s.images)
    r.type("\x1b[21~", 0.4)                # F10: the menu covers the pane
    s = r.screen()
    check("a menu over the image: half blocks until it closes",
          "\u2580" in s.text() and len(s.images) == n, s.text())
    r.type(ESC, 0.4)
    s = r.screen()
    check("closed: the image drawn again", len(s.images) == n + 1 and "\u2580" not in s.text(),
          repr([i[:3] for i in s.images]))
    r.type("1", 0.4)
    s = r.screen()
    size = re.search(r'"1;1;(\d+);(\d+)', s.images[-1][3])
    check("1:1 is a pixel of the image for a pixel of the screen (in whole cells)",
          size and int(size.group(1)) in (40, 50) and int(size.group(2)) in (20, 40) and
          "100%" in s.text(), s.images[-1][3][:40])
    r.type(alt("x"), "Images", 0.4)
    check("the palette shows how images are drawn", "auto (sixel)" in r.screen().text(),
          r.screen().text())
    r.type(ENTER, 0.4)
    check("Enter: the next way (kitty), the palette stays", "kitty" in r.screen().text(),
          r.screen().text())
    r.type(ESC, 0.4)
    s = r.screen()
    check("the list closed: the image drawn with kitty", s.images[-1][0] == "kitty",
          repr([i[:3] for i in s.images]))
    r.type(ctrl("q"), 0.3)
    r.finish()

    # kitty: the image goes away (deleted) when a list covers it
    r = b.run(["red.png"], rows=16, cols=80, env=env, replies=KITTY_TERM)
    r.wait(0.5)
    s = r.screen()
    check("kitty: the image drawn with its protocol", s.images and s.images[-1][0] == "kitty",
          repr([i[:3] for i in s.images]))
    r.type(alt("x"), 0.4)
    s = r.screen()
    check("a list over it: deleted, half blocks", s.images[-1][0] == "kitty-delete" and
          "\u2580" in s.text(), repr([i[:3] for i in s.images]))
    r.type(ESC, ctrl("q"), 0.3)
    r.finish()

    # images = blocks: nothing asked, nothing drawn but half blocks
    b.write(".cfg/xted/config", "menubar = off\nimages = blocks\n")
    r = b.run(["red.png"], rows=16, cols=80, env=env, replies=SIXEL_TERM)
    r.wait(0.5)
    check("images = blocks: the terminal is not asked",
          b"\x1b[c" not in r.out and not r.screen().images and "\u2580" in r.screen().text(),
          repr(r.out[:200]))
    r.type(ctrl("q"), 0.3)
    r.finish()
    b.write(".cfg/xted/config", "menubar = off\n")

    # --cat on a terminal with Sixel: the image, and the cursor under it
    r = b.run(["--cat", "red.png"], rows=16, cols=30, env=env, replies=SIXEL_TERM)
    r.finish()
    s = r.screen()
    check("--cat with Sixel: the image under the cursor, as wide as the terminal",
          r.status == 0 and s.images and s.images[0][0] == "sixel" and
          "\"1;1;40;20" in s.images[0][3], repr(r.out[-200:]))
    b.close()


@scenario
def light_theme():
    b = Box()
    b.write(".cfg/xted/config", "theme = light\n")
    b.write("a.txt", "x\n")
    r = b.run(["a.txt"], env={"COLORTERM": "truecolor"})
    r.type(alt("x"))
    raw = r.out
    check("the bars use the theme's text color as background", b"48;2;56;58;66" in raw)
    check("the cursor gets the theme's color (OSC 12)", b"\x1b]12;#383a42" in raw)
    quit_(r)

    # no cell keeps the terminal's own background: browser, separators, bottom rows
    text_bg, grey = (236, 236, 239), (222, 222, 228)
    b.write("sub/y.txt", "y\n")
    b.write(".cfg/xted/config", "theme = light\nkeybar = line\n")
    r = b.run(["a.txt"], env={"COLORTERM": "truecolor"})

    def bare():
        s = r.screen()
        return [(y, x) for y in range(s.rows) for x in range(s.cols) if s.back[y][x] is None]

    r.type(ctrl("b"))
    s = r.screen()
    edge = s.lines()[1].index("\u2502")
    check("light theme: browser and key bar have a background", not bare(), repr(bare()[:5]))
    check("light theme: the browser is grey, rows and the empty ones",
          s.back[2][0] == grey and s.back[12][0] == grey, repr((s.back[2][0], s.back[12][0])))
    check("light theme: the separator and the last row are as the text",
          s.back[2][edge] == text_bg and s.back[s.rows - 1][s.cols - 1] == text_bg,
          repr((s.back[2][edge], s.back[s.rows - 1][s.cols - 1])))
    r.type(ESC, "z", alt("x"), "split", ENTER)
    check("light theme: the line between two panes has a background",
          r.screen().lines()[2].count("\u2502") == 2 and not bare(), repr(bare()[:5]))
    r.type(ctrl("q"))
    check("light theme: a question has a background",
          "unsaved" in r.screen().text().lower() and not bare(), repr(bare()[:5]))
    r.type("n")
    r.finish()
    b.close()


@scenario
def jump_history():
    b = Box()
    b.write("a.txt", "".join("line %d\n" % i for i in range(1, 81)))
    r = b.run(["a.txt"])
    r.type(ctrl("g"), "40", ENTER)
    check("Ctrl+G goes to the line", "Ln 40" in r.screen().text(), r.screen().lines()[-2])
    r.type("\x1b[1;4D")                     # Alt+Shift+Left
    check("Alt+Shift+Left goes back to where the jump started", "Ln 1," in r.screen().text(),
          r.screen().lines()[-2])
    r.type("\x1b[1;4C")                     # Alt+Shift+Right
    check("Alt+Shift+Right goes forward again", "Ln 40" in r.screen().text(), r.screen().lines()[-2])
    quit_(r)
    b.close()


@scenario
def format_on_save():
    b = Box()
    # a fake formatter of the project, chosen by "auto" from its configuration file
    b.write(".git/HEAD", "")
    b.write(".prettierrc", "{}")
    tool = b.write("node_modules/.bin/prettier", "#!/bin/sh\ntr a-z A-Z\n")
    os.chmod(tool, 0o755)
    b.write(".cfg/xted/config", "format = auto\n")
    b.write("a.js", "let x = 1;\n")
    r = b.run(["a.js"])
    r.type(ctrl("s"))
    msg = r.screen().lines()[-1]
    check("Ctrl+S formats with the program the project declares", b.read("a.js") == "LET X = 1;\n"
          and "prettier" in msg and ".prettierrc" in msg, msg + " | " + b.read("a.js"))
    check("the formatted text is on the screen", r.screen().lines()[0].startswith("LET X = 1;"),
          r.screen().lines()[0])
    quit_(r)
    # a formatter that is not installed: the file is saved as it is
    b.write(".cfg/xted/config", "[javascript]\nformat = no-such-formatter-xted\n")
    b.write("b.js", "let y = 2;\n")
    r = b.run(["b.js"])
    r.type(END, " // ok", ctrl("s"))
    msg = r.screen().lines()[-1]
    check("a formatter that is missing: saved without formatting, and said",
          b.read("b.js") == "let y = 2; // ok\n" and "no-such-formatter-xted" in msg, msg)
    quit_(r)
    b.close()


@scenario
def git_blame_diff():
    if not shutil.which("git"):
        print("  (git is not installed: skipped)")
        return
    b = Box()
    b.write("a.txt", "uno\ndue\ntre\n")
    g = ["git", "-C", b.dir, "-c", "user.name=Ada Rossi", "-c", "user.email=ada@example.com"]
    subprocess.run(g + ["init", "-q"], check=True)
    subprocess.run(g + ["add", "a.txt"], check=True)
    subprocess.run(g + ["commit", "-q", "-m", "Primo commit"], check=True)
    b.write("a.txt", "uno\nDUE\ntre\nquattro\n")
    r = b.run(["a.txt"])
    r.type("\x1bB")                         # Alt+Shift+B
    msg = r.screen().lines()[-1]
    check("Alt+Shift+B: the author and the commit of the line", "Ada Rossi" in msg and
          "Primo commit" in msg, msg)
    r.type(DOWN, "\x1bB")
    msg = r.screen().lines()[-1]
    check("a changed line is in no commit yet", "not committed yet" in msg, msg)
    r.type("\x1bD")                         # Alt+Shift+D
    lines = r.screen().lines()
    text = "\n".join(lines)
    check("Alt+Shift+D: the differences from HEAD in a pane below", "[Diff] a.txt" in text and
          "-due" in lines and "+DUE" in lines and "+quattro" in lines and
          "2 lines added, 1 removed" in lines[-1], text)
    r.type(*([DOWN] * 7), ENTER)
    text = "\n".join(r.screen().lines())
    check("Enter on a line of the comparison goes there in the file", "Ln 4," in text, text)
    quit_(r)
    b.close()


@scenario
def menu_bar():
    b = Box()
    b.write(".cfg/xted/config", "menubar = on\n")
    b.write("a.txt", "uno\ndue\n")
    r = b.run(["a.txt"], cols=110)
    top = lambda: r.screen().lines()[0]
    text = lambda: "\n".join(r.screen().lines())
    check("the menu bar on the top row, the buttons on the right", top().startswith("  File  Edit")
          and "Help" in top() and top().rstrip().endswith("Find") and
          r.screen().lines()[1] == "uno", text())
    click = lambda x, y: r.type("\x1b[<0;%d;%dM" % (x, y), "\x1b[<0;%d;%dm" % (x, y))
    r.type("x")
    click(top().index("Edit") + 1, 1)
    undo = next(i for i, l in enumerate(r.screen().lines()) if i > 0 and "Undo" in l)
    check("a click on a title opens its menu", "Ctrl+Z" in r.screen().lines()[undo] and
          "Paste" in text(), text())
    click(top().index("Edit") + 3, undo + 1)
    check("a click on an item runs it", r.screen().lines()[1] == "uno" and
          "Paste previous" not in text(), text())
    r.type("\x1b[21~", RIGHT, RIGHT, RIGHT, "l", ENTER)  # F10 (Edit, used last), View, Line numbers
    lines = r.screen().lines()
    check("F10 and the arrows; a setting switched keeps the menu open",
          lines[1].lstrip().startswith("1 uno") and "Line numbers" in text(), text())
    r.type(ESC)
    check("Esc closes it", "Show invisible" not in text(), text())
    click(top().index("Search") + 1, 1)
    check("an item shows every key of its command", "F3 · Alt+N" in text(), text())
    r.type(ESC)
    click(top().index("Options") + 1, 1)
    item = next(i for i, l in enumerate(r.screen().lines()) if "Menu bar" in l)
    click(top().index("Options") + 3, item + 1)
    r.type(ESC)
    check("the bar can be turned off", r.screen().lines()[0].lstrip().startswith("1 uno"), text())
    r.type("\x1b[21~")
    check("F10 shows it while a menu is open, the menu of the item run last",
          top().startswith("  File") and "Menu bar" in text() and "New file" not in text(), text())
    r.type(ESC)
    quit_(r, discard=True)
    # the list has a background of its own: not the text's, the browser's or the chosen row's
    b.write(".cfg/xted/config", "menubar = on\ntheme = light\n")
    r = b.run(["a.txt"], rows=20, cols=100, env={"COLORTERM": "truecolor"})
    r.type(ctrl("b"), "\x1b[21~")              # the browser has the focus: F10 works there too
    s = r.screen()
    row = next(i for i, l in enumerate(s.lines()) if "Open file" in l)
    c = s.lines()[row].index("Open file")
    backs = [s.back[row][c], s.back[row][90], s.back[17][3], s.back[row - 1][c]]
    check("the menu's background differs from the text, the browser and the chosen item",
          None not in backs and len(set(backs)) == 4, str(backs))
    r.type(ESC)
    quit_(r, discard=True)
    # a theme with the terminal's background (dark): the bar has colours too, not reverse video
    # with faint, which PuTTY shows as italic
    b.write(".cfg/xted/config", "menubar = on\ntheme = dark\n")
    r = b.run(["a.txt"], cols=100, env={"COLORTERM": "truecolor"})
    s = r.screen()
    check("with the dark theme the bar has a background of its own, no faint",
          s.back[0][3] is not None and b"\x1b[7;2m" not in r.since(0), str(s.back[0][:4]))
    quit_(r, discard=True)
    b.close()


@scenario
def file_start_end():
    b = Box()
    b.write("a.txt", "".join("riga %d\n" % i for i in range(1, 41)))
    b.write(".cfg/xted/config", "[keys]\nalt+shift+e = file_end\n")
    r = b.run(["a.txt"])
    status = lambda: r.screen().lines()[-2]
    r.type("\x1b[1;5F")                    # Ctrl+End
    check("Ctrl+End goes to the end of the file", "Ln 40," in status(), status())
    r.type(alt("x"), "Start of file", ENTER)
    check("the palette has Start of file", "Ln 1," in status(), status())
    r.type("\x1b[1;4D")                    # Alt+Shift+Left
    check("it is a jump: back goes to the end again", "Ln 40," in status(), status())
    r.type("\x1b[1;5H", "\x1bE")            # Ctrl+Home, then the key of [keys]
    check("file_end takes another key in [keys]", "Ln 40," in status(), status())
    quit_(r)
    b.close()


@scenario
def select_to_line_edges():
    b = Box()
    b.write("a.txt", "    uno due\nfine\n")
    b.write(".cfg/xted/config", "[keys]\nalt+shift+e = select_end\nalt+shift+a = line_start\n"
            "alt+shift+k = line_end\n")
    r = b.run(["a.txt"])
    r.type(END, "\x1b[1;2H", "X")          # Shift+Home: to the first non-blank
    check("Shift+Home selects to the start of the text of the line",
          r.screen().lines()[0] == "    X", r.screen().lines()[0])
    r.type("\x1b[H", "\x1b[H", alt("x"), "Select to line end", ENTER, "Y")   # Home twice: column 0
    check("the palette has Select to line end", r.screen().lines()[0] == "Y",
          r.screen().lines()[0])
    r.type(DOWN, "\x1b[H", "\x1bE", "Z")     # the key of [keys]
    check("select_end takes another key in [keys]", r.screen().lines()[1] == "Z",
          r.screen().lines()[1])
    r.type(UP, "\x1bA", "<", "\x1bK", ">")   # line_start and line_end on other keys
    check("line_start and line_end take other keys in [keys]", r.screen().lines()[0] == "<Y>",
          r.screen().lines()[0])
    r.type(alt("x"), "End of line", ENTER, "!")
    check("the palette has End of line", r.screen().lines()[0] == "<Y>!", r.screen().lines()[0])
    quit_(r, discard=True)
    b.close()


@scenario
def browser_long_names():
    b = Box()
    long = "un_nome_di_file_molto_lungo_per_il_browser.php"
    b.write("src/" + long, "x\n")
    b.write("src/a.txt", "x\n")
    r = b.run(["src/a.txt"], cols=100)
    text = lambda: "\n".join(r.screen().lines())
    r.type(ctrl("b"), 0.4)
    y = next(i for i, l in enumerate(r.screen().lines()) if l[:28].strip().endswith("src"))
    r.type("\x1b[<0;5;%dM" % (y + 1), "\x1b[<0;5;%dm" % (y + 1))   # a click opens src
    side = [l[:28] for l in r.screen().lines()]
    row = next((l for l in side if l.lstrip().startswith("un_nome")), "")
    check("a long name keeps its start and its extension, with \u2026 between",
          "\u2026" in row and row.rstrip().endswith(".php"), text())
    check("one column of indentation a level",
          any(l.startswith("    a.txt") for l in side), text())
    r.type(DOWN, DOWN)                      # a.txt, then the long one
    check("its whole name in the message row when it is chosen", long in r.screen().lines()[-1],
          text())
    r.type(UP)
    check("the name goes away on another entry", long not in r.screen().lines()[-1], text())
    quit_(r)
    b.close()


@scenario
def clipboard_history():
    b = Box()
    b.write("a.txt", "uno\ndue\ntre\n")
    r = b.run(["a.txt"])
    text = lambda: "\n".join(r.screen().lines())
    for _ in range(3):
        r.type("\x1b[H", "\x1b[1;2F", ctrl("c"), DOWN)    # each line copied: Home, Shift+End
    r.type("\x1bV")                          # Alt+Shift+V
    lines = r.screen().lines()
    rows = [l for l in lines if l.startswith(" tre") or l.startswith(" due") or
            l.startswith(" uno")]
    check("Alt+Shift+V lists the copies, newest first, with their size",
          len(rows) == 3 and rows[0].startswith(" tre") and "3 chars" in rows[0] and
          "Clipboard history" in text(), text())
    r.type("du", ENTER)
    check("filtered, Enter pastes the one chosen", r.screen().lines()[2] == "tredue", text())
    r.type("\x1bV")
    top = [l for l in r.screen().lines() if l.startswith(" due") or l.startswith(" tre")]
    check("the entry pasted is now the newest", top and top[0].startswith(" due"), text())
    r.type("\x1b[3~")                        # Del
    rows = [l for l in r.screen().lines() if l.startswith(" tre") or l.startswith(" due") or
            l.startswith(" uno")]
    check("Del takes the chosen entry away", len(rows) == 2 and
          not any(l.startswith(" due") for l in rows), text())
    r.type(ESC)
    quit_(r, discard=True)
    b.close()


@scenario
def word_delete_and_case():
    b = Box()
    b.write("a.txt", "uno due tre\nperché città\n")
    r = b.run(["a.txt"])
    text = lambda: "\n".join(r.screen().lines())
    row = lambda start: next((l for l in r.screen().lines() if l.startswith(start)), None)
    r.type(END, "\x08")                      # Ctrl+Backspace, as the terminal sends it
    check("Ctrl+Backspace deletes the word before the cursor",
          row("uno") == "uno due" and "Col 9" in text(), text())
    r.type("\x1b[H", "\x1b[3;5~")             # Home, Ctrl+Del
    check("Ctrl+Del deletes the word after it", row(" due") == " due" and "Col 1" in text(),
          text())
    r.type(DOWN, "\x1bU")                    # Alt+Shift+U on the word at the cursor
    check("Alt+Shift+U makes the word upper case", row("PERCH") == "PERCHÉ città", text())
    r.type("\x1b[H", "\x1b[1;2F", "\x1bL")    # the whole line, Alt+Shift+L
    check("Alt+Shift+L makes the selection lower case", row("perch") == "perché città", text())
    r.type("\x1bx", "Capitalize", ENTER)
    check("the palette capitalizes the words", row("Perch") == "Perché Città", text())
    quit_(r, discard=True)
    b.close()


@scenario
def encodings():
    b = Box()
    with open(b.path("a.bat"), "wb") as f:
        f.write(b"echo perch\xe8\r\n")
    r = b.run(["a.bat"])
    text = lambda: "\n".join(r.screen().lines())
    raw = lambda: open(b.path("a.bat"), "rb").read()
    status = lambda: r.screen().lines()[-2]
    check("a file that is not UTF-8 opens as Windows-1252",
          "echo perchè" in text() and "Windows-1252" in status(), text())
    y = len(r.screen().lines()) - 1
    x = status().index("Windows-1252") + 3
    r.type("\x1b[<0;%d;%dM" % (x, y), 0.05, "\x1b[<0;%d;%dm" % (x, y), 0.3)
    check("a click on the encoding lists the encodings", "Save with encoding" in text() and
          "UTF-16 LE" in text(), text())
    r.type("16 le", ENTER)
    check("the one chosen is written at once", raw() == "echo perchè\r\n".encode("utf-16")
          and "UTF-16 LE" in status(), repr(raw()))
    r.type("\x1bx", "Reopen with", ENTER, "1252", ENTER)
    check("reopened in another encoding, the bytes are read in it",
          "Windows-1252" in status() and "perch" not in text(), text())
    r.type("\x1bx", "Reopen with", ENTER, "16 le", ENTER, "\x1bx", "Save with", ENTER, "1252",
           ENTER)
    check("saved back in Windows-1252", raw() == b"echo perch\xe8\r\n", repr(raw()))
    r.type("\x1b[H", "Ω", ctrl("s"))
    check("a character it cannot write: asks to save in UTF-8",
          "Line 1: a character not in Windows-1252. Save in UTF-8? (y = yes, n = no)" in text(),
          text())
    r.type("y")
    check("yes: saved in UTF-8", raw() == "Ωecho perchè\r\n".encode() and "UTF-8" in status(),
          repr(raw()))
    quit_(r, discard=True)
    b.close()


@scenario
def crash_recovery():
    b = Box()
    b.write("a.txt", "uno\n")
    copies = lambda: glob.glob(os.path.join(b.state, "xted", "recover", "*.txt"))
    r = b.run(["a.txt"])
    r.type("XYZ")
    time.sleep(2.6)                         # the copy is written within 2 s of a change
    r.wait()
    check("a copy of the changes is written a little after them", len(copies()) == 1, str(copies()))
    r2 = b.run(["a.txt"], env={"XTED_IPC": b.path(".ipc2.sock")})
    t = r2.screen().text()
    check("the same file in a second xted: said", "is open in another xted too" in t, t[-300:])
    quit_(r2)
    os.kill(r.pid, signal.SIGKILL)          # a crash
    r.finish()
    check("after a crash the copy stays", len(copies()) == 1)
    b.write("b.txt", "altro\n")
    r = b.run(["b.txt"])
    text = lambda: "\n".join(r.screen().lines())
    check("at the start the copies left are said", "files to recover" in text(), text())
    r.type("\x1bx", "Recover files", ENTER)
    check("the list of the copies", "a.txt" in text(), text())
    r.type(ENTER)
    check("opening the file asks to recover the changes",
          "Recover the changes to «a.txt» not saved?" in text(), text())
    r.type("y")
    check("yes: the text of the copy", "XYZuno" in text() and "Changes recovered" in text(), text())
    r.type(ctrl("z"))
    check("Ctrl+Z goes back to the file", "XYZuno" not in text() and "uno" in text(), text())
    r.type(ctrl("q"), "n")
    r.finish()
    check("quitting without saving: the copy goes", copies() == [], str(copies()))
    # reopened by the session: the question at once
    r = b.run(["a.txt"])
    r.type("XW")
    time.sleep(2.6)
    r.wait()
    os.kill(r.pid, signal.SIGKILL)
    r.finish()
    r = b.run(["a.txt"])
    check("a file opened from the command line: asked at once",
          "Recover the changes to «a.txt»" in text(), text())
    r.type(ESC)
    check("Esc: the copy stays for later", len(copies()) == 1 and "for the next time" in text(),
          text())
    quit_(r)
    check("and it is still there after a quit", len(copies()) == 1)
    b.close()


@scenario
def theme_editor():
    b = Box()
    b.write("a.txt", "uno\n")
    b.write(".cfg/xted/config", "theme = light\n")
    r = b.run(["a.txt"], rows=30, cols=110, env={"COLORTERM": "truecolor"})
    text = lambda: "\n".join(r.screen().lines())
    r.type("\x1bx", "Edit theme", ENTER)
    check("the panel on the right, and a page of sample text",
          "Theme: light-mine" in text() and "Comments" in text() and "[Theme preview]" in text(),
          text())
    red = (255, 0, 0)
    r.type(DOWN, "#", "\x7f" * 7, "#ff0000")
    s = r.screen()
    check("a colour typed is shown at once on the rest of the screen, not on the panel",
          s.back[5][2] == red and s.back[5][100] != red, str((s.back[5][2], s.back[5][100])))
    r.type(ENTER)
    check("Enter keeps it", "#ff0000" in text() and r.screen().back[5][2] == red, text())
    r.type(ctrl("z"))
    check("Ctrl+Z: the colour of before", r.screen().back[5][2] != red, text())
    # the palette: Enter, the arrows show each colour on the screen, Enter keeps one
    before = r.screen().back[5][2]
    r.type(ENTER)
    check("Enter opens the palette under the list, the colour of the entry chosen",
          "[]" in text() and "choose" in text() and r.screen().back[5][2] == before, text())
    r.type(DOWN, DOWN, DOWN, DOWN)
    picked = r.screen().back[5][2]
    check("an arrow shows the colour of the cell on the rest of the screen",
          picked != before, str((picked, before)))
    r.type(ESC)
    check("Esc gives back the colour of before",
          r.screen().back[5][2] == before and "[]" not in text(), text())
    r.type(ENTER, DOWN, DOWN, DOWN, DOWN, ENTER)
    check("Enter keeps the colour chosen", r.screen().back[5][2] == picked and
          "palette" in text(), text())
    r.type(ctrl("z"))
    r.type(ctrl("s"))
    check("Ctrl+S asks for a name", "Theme name: light-mine" in text(), text())
    r.type(ENTER)
    path = os.path.join(b.cfg, "xted", "themes", "light-mine")
    check("saved among the user's themes, and in use",
          os.path.exists(path) and "name light-mine" in open(path).read() and
          "saved" in text(), text())
    r.type(DOWN, RIGHT, RIGHT, ESC)
    check("Esc with changes not saved asks", "are not saved. Close?" in text(), text())
    r.type("y")
    check("closed: the panel and the sample page go",
          "Theme:" not in text() and "[Theme preview]" not in text(), text())
    quit_(r)
    b.close()


@scenario
def snippets():
    b = Box()
    b.write("a.c", "  printf(\"%d\\n\", $v);\n")
    b.write(".cfg/xted/snippets/C.snippets",
            "# Loop with an index\nsnippet fr\nfor (${1:i} = 0; $1 < n; $1++) {\n\t$0\n}\n"
            "endsnippet\n")
    r = b.run(["a.c"], rows=24, cols=90)
    text = lambda: "\n".join(r.screen().lines())
    # a snippet from the selection: it goes in the user's file, with the dollar doubled
    r.type("\x1bl", "\x1bx", "Snippet from selection", ENTER)
    check("Snippet from selection asks for a name", "Snippet name:" in text(), text())
    r.type("pf", ENTER)
    check("it is added to the file of the language, open on it",
          "snippet pf" in text() and "C.snippets" in text(), text())
    r.type(ctrl("s"))
    path = os.path.join(b.cfg, "xted", "snippets", "C.snippets")
    saved = open(path).read()
    check("saved with the indentation and the dollar written for a snippet",
          "snippet pf\nprintf(\"%d\\n\", $$v);\nendsnippet\n" in saved and
          "snippet fr" in saved, saved)
    # an error of the file is said when it is saved
    r.type("\x1b[1;5F", "snippet bad", ENTER, ctrl("s"))
    check("a snippet left open is said on saving",
          "Snippets: line" in text() and "without endsnippet" in text(), text())
    quit_(r, discard=True)
    # used from the suggestions: the mirrors follow what is typed
    b.write("b.c", "")
    r = b.run(["b.c"], rows=24, cols=90)
    r.type("fr")
    check("the popup offers it with its description", "Loop with an index" in text(), text())
    r.type(ENTER)
    check("Enter writes it, the first field chosen",
          r.screen().lines()[0] == "for (i = 0; i < n; i++) {", text())
    r.type("k")
    check("what is typed in a field is repeated where the field is written again",
          r.screen().lines()[0] == "for (k = 0; k < n; k++) {", text())
    r.type("\t", "x")
    check("Tab goes to the end, inside the block", r.screen().lines()[1].strip() == "x", text())
    # the list of the snippets
    r.type(ESC, "\x1b[1;5F", ENTER, "\x1bx", "Insert snippet", ENTER)
    check("Insert snippet lists them with their description and where they come from",
          "Loop with an index" in text() and "(user)" in text() and "pf" in text(), text())
    r.type("pf", ENTER)
    check("Enter writes the one chosen", 'printf("%d\\n", $v);' in text(), text())
    # the files: the language of the document first, then the user's or the project's
    r.type(ctrl("s"), "\x1bx", "Edit snippets", ENTER)
    check("Edit snippets lists the languages, the document's first",
          "Edit snippets of" in text() and
          text().split("Edit snippets of")[1].split("\n")[1].strip(" >") == "C", text())
    r.type(ENTER)
    check("then the user's file or the project's", "user" in text() and
          ".xted-snippets/C.snippets" in text(), text())
    r.type(DOWN, ENTER)
    check("the project's file opens, new, with the variables at the end of how it is written",
          "$TM_FILENAME_BASE" in text() and "six random digits" in text() and
          "C.snippets" in text(), text())
    r.type("\x1b[1;5H")
    check("and how a snippet is written at its start", "# Snippets for xted" in text() and
          "${1|a,b,c|}" in text(), text())
    r.type("\x1b[1;5F", "\x1bx", "Copy a built-in snippet", ENTER, "while", ENTER)
    check("a built-in snippet copied into the file open, of its language",
          "snippet while" in text() and "while (${1:cond}) {" in text(), text())
    # the suggestions while a snippet is written
    r.type("\x1b[1;5F", ENTER, "sn")
    check("at the start of a line: snippet, with what it is", "Start of a snippet" in text(),
          text())
    r.type(ENTER, "t", "\t", "\t", "x $TM_F")
    check("after $ the variables, with what they are",
          "TM_FILENAME" in text() and "the name of the file" in text(), text())
    r.type(ENTER)
    check("Enter writes the variable", "x $TM_FILENAME" in text(), text())
    r.type("\x1b[1;5F", ENTER, ENTER, "disable w")
    popup = [l for l in r.screen().lines() if "while" in l and "disable" not in l and
             "while (" not in l and "snippet while" not in l]
    check("after disable the built-in snippets of the language", popup, text())
    quit_(r, discard=True)
    # a choice: its items in the popup, the one taken goes in the field
    b.write(".cfg/xted/snippets/all.snippets",
            "snippet pick\nx = ${1|alfa,beta,gamma|};\nendsnippet\n")
    b.write("c.c", "")
    r = b.run(["c.c"], rows=24, cols=90)
    r.type("pick", ENTER)
    check("a choice shows its items, the first one written",
          r.screen().lines()[0] == "x = alfa;" and "beta" in text() and "gamma" in text(), text())
    r.type(DOWN, ENTER)
    check("Enter puts the item chosen in the field",
          r.screen().lines()[0] == "x = beta;" and "gamma" not in text(), text())
    quit_(r, discard=True)
    b.close()


@scenario
def shortcuts():
    b = Box()
    b.write("a.txt", "uno\n")
    r = b.run(["a.txt"], rows=24, cols=100)
    text = lambda: "\n".join(r.screen().lines())
    cf9 = "\x1b[20;5~"                     # Ctrl+F9
    r.type("\x1bx", "Keyboard shortcuts", ENTER)
    check("the list of the shortcuts, with the test of a key first",
          "Test a key" in text() and "Ctrl+S" in text() and "Ins add" in text(), text())
    r.type("Line numbers", ENTER)
    check("Enter waits for the new key", "Press the new key for «Line numbers»" in text(),
          text())
    r.type(cf9)
    check("the key pressed is the command's", "«Line numbers»: Ctrl+F9" in text() and
          "changed" in text(), text())
    r.type(ESC, cf9)
    check("and it works", r.screen().lines()[0].strip().startswith("1"), text())
    quit_(r)
    saved = open(os.path.join(b.cfg, "xted", "config")).read()
    check("written in [keys] of the configuration",
          "[keys]" in saved and "ctrl+f9 = toggle_numbers" in saved and
          "alt+g = none" in saved, saved)
    r = b.run(["a.txt"], rows=24, cols=100)
    r.type(cf9)
    check("still there when xted starts again", r.screen().lines()[0].strip().startswith("1"),
          text())
    r.type("\x1bx", "Keyboard shortcuts", ENTER, ENTER, cf9)
    check("the test of a key says what it does", "Ctrl+F9: Line numbers" in text(), text())
    r.type("\x1b[20;6~")
    check("or that it does nothing", "Ctrl+Shift+F9: no command" in text(), text())
    r.type(ESC, ESC)
    quit_(r)
    b.close()


@scenario
def macros():
    b = Box()
    b.write("a.txt", "mario\nanna\nluca\ngino\n")
    r = b.run(["a.txt"], rows=24, cols=100)
    text = lambda: "\n".join(r.screen().lines())
    lines = lambda: r.screen().lines()
    f9, sf9 = "\x1b[20~", "\x1b[20;2~"
    r.type(f9)
    check("F9 records: the status bar says so", "[REC]" in text(), text())
    r.type(HOME, "- ", END, ";", DOWN, f9)
    check("F9 again stops", "[REC]" not in text() and "Macro recorded: 6 keys" in text(), text())
    r.type(sf9)
    check("Shift+F9 plays it on the next line", lines()[:3] == ["- mario;", "- anna;", "luca"],
          text())
    r.type("\x1bx", "Play macro several times", ENTER, "2", ENTER)
    check("played again as many times as asked",
          lines()[:4] == ["- mario;", "- anna;", "- luca;", "- gino;"] and
          "Macro played 2 times" in text(), text())
    r.type(ctrl("z"))
    check("one Ctrl+Z takes all those back", lines()[2:4] == ["luca", "gino"], text())
    r.type("\x1bx", "Save macro", ENTER, "dash", ENTER)
    check("saved with a name", "Macro «dash» saved" in text(), text())
    quit_(r, discard=True)
    saved = open(os.path.join(b.cfg, "xted", "macros", "dash.macro")).read()
    check("the file of the macro is text", "type - \nend\ntype ;\ndown\n" in saved, saved)
    b.write("b.txt", "x\n")
    r = b.run(["b.txt"], rows=24, cols=100)
    r.type("\x1bx", "Macros\u2026", ENTER)
    check("Macros lists those saved", "dash" in text() and "Enter play" in text(), text())
    r.type(ENTER)
    check("Enter plays it", lines()[0] == "- x;", text())
    quit_(r, discard=True)
    b.close()


@scenario
def ai():
    b = Box()
    b.write("a.c", "int f(void)\n{\n    return 0;\n}\nint g;\n")
    fake = b.write("fake.sh",
                   "in=$(cat)\n"
                   "case \"$in\" in\n"
                   "*'=== CONVERSATION'*) printf 'reply %s\\n```\\ncode();\\n```\\n'"
                   " \"$(printf '%s\\n' \"$in\" | grep -c '^User:')\" ;;\n"
                   "*) echo 'Here it is:'; echo '```c'\n"
                   "   printf '%s\\n' \"$in\" | sed -n '/^=== PART/,/^=== END PART/p' |"
                   " sed '1d;$d' | tr a-z A-Z\n"
                   "   echo '```' ;;\n"
                   "esac\n")
    f2, sf2, send = "\x1bOQ", "\x1b[1;2Q", "\x1b\r"     # send: Alt+Enter
    r = b.run(["a.c"], rows=24, cols=100)
    text = lambda: "\n".join(r.screen().lines())
    lines = lambda: r.screen().lines()
    r.type(f2)
    check("with no «ai =» F2 offers claude -p", "use «claude -p»" in text(), text())
    r.type("n")
    check("refused, it says how to set it", "No AI command: set" in text(), text())
    r.type(f2, "y")
    cfg = b.read(".cfg/xted/config")
    check("taken, claude -p is saved as a model and F2 goes on",
          "ai = claude\n" in cfg and "[ai]\nclaude = claude -p\n" in cfg and
          "[AI] change:" in text(), cfg + text())
    r.type(ESC)                             # nothing is sent
    quit_(r)
    b.write(".cfg/xted/config", "ai = sh %s\n" % fake)
    r = b.run(["a.c"], rows=24, cols=100)
    r.type(DOWN, DOWN, f2)
    check("F2 opens a pane to write what to do with the function at the cursor",
          "[AI] change: lines 1-4" in text() and "Alt+Enter send" in text(), text())
    r.type("upper", 0.3)
    check("the instruction is written in the pane, the file below stays as it was",
          "upper" in text() and "int f(void)" in text(), text())
    r.type(send, 0.5)
    check("the proposal shows the differences in a pane",
          "[AI] proposal" in text() and "@@ upper @@" in text() and "-int f(void)" in text() and
          "+INT F(VOID)" in text() and "Enter applies the change" in text(), text())
    r.type(ENTER)
    check("Enter applies it and closes the pane",
          lines()[:4] == ["INT F(VOID)", "{", "    RETURN 0;", "}"] and "[AI]" not in text(),
          text())
    r.type(ctrl("z"))
    check("one Ctrl+Z takes it back", lines()[:3] == ["int f(void)", "{", "    return 0;"],
          text())
    r.type(f2, "x", send, 0.5, ESC)
    check("Esc discards a proposal", "Proposal discarded" in text() and
          lines()[0] == "int f(void)" and "[AI] proposal" not in text(), text())
    r.type("\x1b[1;5H", sf2, "hi", send, 0.5)
    check("Shift+F2 sends a message to the chat, shown in a pane",
          "> hi" in text() and "reply" in text() and "code();" in text(), text())
    r.type("\x1bo", UP, UP, ENTER)
    check("Enter on a code block of the chat puts it in the file", lines()[1] == "code();",
          text())
    f4 = "\x1bOS"
    hi = lambda: next(((y, l.index("> hi")) for y, l in enumerate(lines()) if "> hi" in l),
                      (-1, -1))
    below = hi()
    r.type(f4, 0.3)
    side = hi()
    check("F4 moves the chat beside the text, with all it holds",
          side[1] > 40 and side[0] < below[0] and "reply" in text() and
          "AI chat beside the text" in text() and lines()[1].startswith("code();"),
          text())
    r.type("x")
    check("the focus stays in the file", lines()[2].startswith("xint f(void)"), text())
    r.type(f4, 0.3)
    check("F4 again puts it back below", hi() == below and "reply" in text(), text())
    quit_(r, discard=True)
    r = b.run([], rows=24, cols=100)
    check("the chat open at exit comes back in the session, where it was",
          hi() == below and "reply 1" in text() and "code();" in text(), text())
    r.type(sf2, "again", send, 0.5, "\x1bo", "\x1b[1;5F", 0.2)
    check("and goes on with the same conversation", "reply 2" in text(), text())
    # from the chat (the focus is there), Enter out of a code block: a message of many lines,
    # with a paste; Esc keeps it for the next time
    r.type(ENTER, "line one", ENTER, "\x1b[200~two\nthree\x1b[201~", 0.3)
    check("Enter in the chat: the message has many lines and pastes",
          "[AI] message" in text() and "line one" in text() and "three" in text(), text())
    r.type(ESC, 0.3)
    check("Esc closes the pane, and no tab is left of it", "[AI] message" not in text(), text())
    r.type(ENTER, 0.3)
    check("and the text is there again", "line one" in text() and "three" in text(), text())
    r.type("\n", 0.5, "\x1bo", "\x1b[1;5F", 0.2)
    check("Ctrl+Enter (^J, as Windows Terminal sends it) sends it all, every line quoted",
          "> line one" in text() and "> two" in text() and "> three" in text() and
          "reply 3" in text(), text())
    quit_(r, discard=True)
    b.close()


@scenario
def ai_models():
    b = Box()
    b.write("a.c", "int x;\n")
    one = b.write("one.sh", "cat >/dev/null; printf '```\\nONE\\n```\\n'\n")
    two = b.write("two.sh", "cat >/dev/null; printf '```\\nTWO\\n```\\n'\n")
    three = b.write("three.sh", "cat >/dev/null; printf '```\\nTHREE\\n```\\n'\n")
    b.write(".cfg/xted/config", "ai = one\n\n[ai]\none = sh %s\ntwo = sh %s\n" % (one, two))
    f2, ins, send = "\x1bOQ", "\x1b[2~", "\x1b\r"
    r = b.run(["a.c"], rows=24, cols=110)
    text = lambda: "\n".join(r.screen().lines())
    r.type("\x1bx", "AI model", ENTER)
    check("AI model… lists the models of [ai], the one in use marked",
          "\u25cf one" in text() and "two" in text() and "Ctrl+E" in text(), text())
    r.type(DOWN, ENTER)
    check("Enter uses the model highlighted", "AI model: two" in text(), text())
    r.type(f2, "x", send, 0.5)
    check("F2 asks the model chosen", "+TWO" in text(), text())
    r.type(ESC, 0.2, "\x1bx", "AI model", ENTER, ins, "three", ENTER, "sh " + three, ENTER)
    check("Ins adds a model to the list", "three" in text() and "sh " + three in text(), text())
    cfg = b.read(".cfg/xted/config")
    check("the configuration keeps the models and the one in use",
          "ai = two\n" in cfg and "three = sh " + three in cfg and "one = sh " in cfg, cfg)
    r.type(ENTER, f2, "y", send, 0.5)
    check("the new model answers", "+THREE" in text(), text())
    quit_(r, discard=True)
    b.close()


@scenario
def soft_wrap():
    b = Box()
    long = ("Un paragrafo lungo che va a capo nel pannello invece di scorrere di lato "
            "fino alla fine.")
    item = "- una voce di elenco con abbastanza parole da andare a capo"
    b.write("a.md", "# T\n" + long + "\n" + item + "\nfine\n")
    r = b.run(["a.md"], cols=40, rows=12)
    lines = r.screen().lines()
    status = lambda: r.screen().lines()[-2]
    check("a long line of Markdown goes on in the rows below",
          lines[1].startswith("Un paragrafo") and "fine." in "".join(lines[2:5]) and
          all(len(l) <= 40 for l in lines), "\n".join(lines))
    item = next(i for i, l in enumerate(lines) if l.startswith("- una"))
    check("the rows of a list item start under its text", lines[item + 1].startswith("  "),
          "\n".join(lines))
    r.type(DOWN, DOWN)
    check("Down goes to the next row of the same line", "Ln 2," in status(), status())
    r.type("\x1bZ")                         # Alt+Shift+Z
    lines = r.screen().lines()
    check("Alt+Shift+Z turns it off: the line scrolls sideways",
          lines[3] == "fine" and "wrapped" in lines[-1], "\n".join(lines))
    quit_(r)
    # the popup of the suggestions covers the line under it, which goes on after it
    b.write("b.txt", "7 riga\nqui\n8 riga lunga di prova con\n")
    r = b.run(["b.txt"], cols=40, rows=8)
    r.type(DOWN, END, " ri")
    row = r.screen().lines()[2]
    check("the text after the popup is the one under its end", row.endswith(" di prova con")
          and "a lunga" not in row, row)
    quit_(r, discard=True)
    b.close()


@scenario
def go_to_definition():
    b = Box()
    b.write("util.h", "int twice(int a);\n")
    b.write("util.c", "#include \"util.h\"\n\nint twice(int a)\n{\n    return a * 2;\n}\n")
    b.write("main.c", "#include \"util.h\"\n\nint main(void)\n{\n    return twice(2);\n}\n")
    r = b.run(["main.c"])
    status = lambda: r.screen().lines()[-2]
    r.type(DOWN, DOWN, DOWN, DOWN, *([RIGHT] * 13))
    r.type("\x1b[24~")                     # F12
    check("F12 opens the file with the body of the function",
          "util.c" in status() and "Ln 3," in status(), status())
    r.type("\x1b[1;4D")                    # Alt+Shift+Left
    check("Alt+Shift+Left comes back", "main.c" in status() and "Ln 5," in status(), status())
    r.type(UP, UP, UP, UP)
    lines = r.screen().lines()
    y = next(i for i, l in enumerate(lines) if "return twice" in l)
    x = lines[y].find("twice") + 2
    r.type("\x1b[<16;%d;%dM" % (x + 1, y + 1), 0.05, "\x1b[<16;%d;%dm" % (x + 1, y + 1), 0.3)
    check("Ctrl+click on the name goes to its definition",
          "util.c" in status() and "Ln 3," in status(), status())
    quit_(r)
    b.close()


@scenario
def current_function():
    b = Box()
    b.write("a.c", "int g;\n\nstatic int twice(int a)\n{\n    return a * 2;\n}\n")
    r = b.run(["a.c"])
    status = lambda: r.screen().lines()[-2]
    check("outside a function no scope is shown", " in " not in status(), status())
    r.type(DOWN, DOWN, DOWN, DOWN)
    check("the status bar names the function of the cursor", "in twice" in status(), status())
    quit_(r)
    b.write(".cfg/xted/config", "current_function = off\n")
    r = b.run(["a.c"])
    r.type(DOWN, DOWN, DOWN, DOWN)
    check("current_function = off hides it", "in twice" not in status() and "Ln 5" in status(),
          status())
    quit_(r)
    b.close()


@scenario
def recent_files():
    b = Box()
    b.write("sub/a.txt", "1\n2\n3\nfour\n")
    b.write("b.txt", "b\n")
    r = b.run(["sub/a.txt"])
    r.type(DOWN, DOWN, DOWN)
    quit_(r)
    r = b.run(["b.txt"])
    r.type("\x1bP")                          # Alt+Shift+P
    t = r.screen().text()
    check("Alt+Shift+P lists the recent files, without the one shown",
          "Recent files" in t and "a.txt" in t and "/sub" in t and "b.txt" not in t, t[-700:])
    r.type(ENTER)
    t = r.screen().text()
    check("Enter opens it where the cursor was", "a.txt" in t and "Ln 4" in t, t[-300:])
    quit_(r)
    b.close()


@scenario
def windows_scripts():
    b = Box()
    b.write("a.bat", "@echo off\nset \"P=%~dp0bin\"\n")
    b.write("b.ps1", "$x = \"Hi $name\"\n")
    var = b"38;2;156;220;254"                  # the variable colour of the dark theme
    b.write("c.lua", "local s = \"x\" -- note\n")
    b.write("d.kt", "val s = \"Hi $who\"\n")
    b.write("e.swift", "let s = \"Hi \\(who)\"\n")
    b.write("f.pl", "my $s = \"Hi $who\";\n")
    b.write("g.ini", "; note\n[core]\n")
    for name, lang, word in (("a.bat", "Batch", b"%~dp0"), ("b.ps1", "PowerShell", b"$name"),
                             ("c.lua", "Lua", None), ("d.kt", "Kotlin", b"$who"),
                             ("e.swift", "Swift", b"\\("), ("f.pl", "Perl", b"$who"), ("g.ini", "INI", None)):
        r = b.run([name], env={"COLORTERM": "truecolor"})
        check("%s: the language is %s" % (name, lang), lang in r.screen().text(), r.screen().lines()[-2])
        if word:
            check("%s: the variable in the string has its colour" % name, var + b"m" + word in r.out, r.out[-400:])
        else:                                   # the comment colour of the dark theme
            mark = b"-- note" if name.endswith(".lua") else b"; note"
            check("%s: the comment has its colour" % name, b"38;2;106;153;85m" + mark in r.out, r.out[-400:])
        quit_(r)
    b.close()


@scenario
def theme_list():
    b = Box()
    b.write("a.txt", "x\n")
    r = b.run(["a.txt"], rows=24, env={"COLORTERM": "truecolor"})

    def corner():
        return r.screen().back[2][40]      # an empty row of the text

    r.type(alt("t"))
    t = r.screen().text()
    check("Alt+T lists the themes", all(n in t for n in ("dark", "light", "nord", "dracula",
          "gruvbox-dark", "contrast", "dos-blue", "gruvbox-light", "github-light", "solarized-light")), t[-600:])
    r.type(DOWN, DOWN)
    check("the highlighted theme is shown at once", corner() == (46, 52, 64), repr(corner()))
    r.type(ESC)
    check("Esc goes back to the theme in use",
          corner() is None and "solarized-light" not in r.screen().text(), repr(corner()))
    r.type(alt("t"), "drac", ENTER)
    check("Enter keeps the theme", corner() == (40, 42, 54) and
          "Theme: dracula" in r.screen().text(), repr(corner()))
    r.type(alt("x"), "change theme", ENTER)
    t = r.screen().text()
    check("the palette opens the list too", "solarized-light" in t and "nord" in t, t[-600:])
    r.type(ESC)
    check("closing it keeps the theme", corner() == (40, 42, 54), repr(corner()))
    quit_(r)
    b.close()


@scenario
def save_settings():
    b = Box()
    b.write("a.py", "x = 1\n")
    r = b.run(["a.py"])
    r.type(alt("x"), "indentation: 2", ENTER, ESC)
    r.type(alt("x"), "save settings", ENTER)
    t = r.screen().text()
    check("Save settings asks where", "Save where" in t and "User" in t and "Project" in t, t[-500:])
    r.type(ENTER)
    cfg = b.path(".cfg/xted/config")
    check("the user's file gets the indentation", os.path.exists(cfg) and "indent_width = 2" in open(cfg).read())
    quit_(r)
    b.close()


@scenario
def imports():
    b = Box()
    b.write("a.c", "int main(void)\n{\n    \n}\n")
    r = b.run(["a.c"])
    r.type(DOWN, DOWN, END, "strle", 0.3, ENTER, ctrl("s"))
    check("C: choosing strlen adds #include <string.h>", b.read("a.c").startswith("#include <string.h>\n"), b.read("a.c"))
    r.type(ctrl("z"), ctrl("s"))
    check("one Undo takes back the include and the call (the typed word stays)",
          b.read("a.c") == "int main(void)\n{\n    strle\n}\n", b.read("a.c"))
    quit_(r, discard=True)
    b.write("p.py", "def f():\n    \n")
    r = b.run(["p.py"])
    r.type(DOWN, END, "os.getc", 0.3, ENTER, ctrl("s"))
    check("Python: os.getcwd adds import os", b.read("p.py").startswith("import os\n"), b.read("p.py"))
    quit_(r, discard=True)
    b.write("w.js", "const path = require('path');\n\nfunction f() {\n    \n}\n")
    r = b.run(["w.js"])
    r.type(DOWN, DOWN, DOWN, END, "fs.readF", 0.3, ENTER, ctrl("s"))
    check("JavaScript: fs.readFile adds the require in the file's style",
          "const fs = require('fs');" in b.read("w.js"), b.read("w.js"))
    quit_(r, discard=True)
    b.close()


@scenario
def go_and_rust():
    b = Box()
    b.write("main.go", "package main\n\nimport \"os\"\n\nfunc main() {\n\t\n}\n")
    r = b.run(["main.go"])
    r.type(DOWN, DOWN, DOWN, DOWN, DOWN, END, "fmt.Printl", 0.3, ENTER, ctrl("s"))
    check("Go: fmt.Println turns the import into a block with \"fmt\"",
          b.read("main.go").startswith("package main\n\nimport (\n\t\"fmt\"\n\t\"os\"\n)\n"), b.read("main.go"))
    quit_(r, discard=True)
    b.write("main.rs", "fn main() {\n    \n}\n")
    r = b.run(["main.rs"])
    r.type(DOWN, END, "HashMap::ne", 0.3, ENTER, ctrl("s"))
    check("Rust: HashMap::new adds use std::collections::HashMap;",
          b.read("main.rs").startswith("use std::collections::HashMap;\n\nfn main()"), b.read("main.rs"))
    quit_(r, discard=True)
    b.close()

    # symbols of other files: a package of the Go module, a module of the Rust crate
    b = Box()
    b.write("go.mod", "module example.com/app\n")
    b.write("store/store.go", "package store\n\nfunc Open(path string) error {\n\treturn nil\n}\n")
    b.write("cmd/main.go", "package main\n\nfunc main() {\n\t\n}\n")
    r = b.run(["cmd/main.go"])
    r.type(DOWN, DOWN, DOWN, END, "store.Op", 0.4, ENTER, ctrl("s"))
    check("Go: store.Open of the module adds import \"example.com/app/store\"",
          b.read("cmd/main.go").startswith("package main\n\nimport \"example.com/app/store\"\n\nfunc main()"),
          b.read("cmd/main.go"))
    quit_(r, discard=True)
    b.write("Cargo.toml", "[package]\nname = \"app\"\n")
    b.write("src/net.rs", "pub fn fetch(url: &str) -> String {\n    String::new()\n}\n")
    b.write("src/main.rs", "mod net;\n\nfn main() {\n    \n}\n")
    r = b.run(["src/main.rs"])
    r.type(DOWN, DOWN, DOWN, END, "fetc", 0.4, ENTER, ctrl("s"))
    check("Rust: fetch of another module adds use crate::net::fetch; after the mods",
          b.read("src/main.rs").startswith("mod net;\n\nuse crate::net::fetch;\n\nfn main()"), b.read("src/main.rs"))
    quit_(r, discard=True)
    b.close()


@scenario
def java_imports():
    b = Box()
    b.write("pom.xml", "<project/>\n")
    b.write("src/main/java/com/acme/util/TextUtils.java",
            "package com.acme.util;\n\npublic class TextUtils {\n    public static String shout(String s) {\n"
            "        return s;\n    }\n}\n")
    b.write("src/main/java/com/acme/app/Main.java",
            "package com.acme.app;\n\nimport java.util.Map;\n\npublic class Main {\n    void f() {\n        \n    }\n}\n")
    r = b.run(["src/main/java/com/acme/app/Main.java"])
    r.type(DOWN, DOWN, DOWN, DOWN, DOWN, DOWN, END, "Collections.so", 0.4, ENTER, ctrl("s"))
    check("Java: Collections.sort adds import java.util.Collections; in order",
          "import java.util.Collections;\nimport java.util.Map;\n" in b.read("src/main/java/com/acme/app/Main.java"),
          b.read("src/main/java/com/acme/app/Main.java"))
    quit_(r, discard=True)
    b.write("src/main/java/com/acme/app/Main.java",
            "package com.acme.app;\n\nimport java.util.Map;\n\npublic class Main {\n    void f() {\n        \n    }\n}\n")
    r = b.run(["src/main/java/com/acme/app/Main.java"])
    r.type(DOWN, DOWN, DOWN, DOWN, DOWN, DOWN, END, "TextUt", 0.4, ENTER, ctrl("s"))
    check("Java: a class of another package adds its import in a group of its own",
          "import java.util.Map;\n\nimport com.acme.util.TextUtils;\n\npublic class Main" in
          b.read("src/main/java/com/acme/app/Main.java"), b.read("src/main/java/com/acme/app/Main.java"))
    quit_(r, discard=True)
    b.close()


@scenario
def csharp_usings():
    b = Box()
    b.write("Acme.sln", "\n")
    b.write("App/App.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup>\n"
            "    <ImplicitUsings>enable</ImplicitUsings>\n  </PropertyGroup>\n</Project>\n")
    src = "using System.Text;\n\nnamespace Acme.App;\n\npublic class P\n{\n    void F()\n    {\n        \n    }\n}\n"
    b.write("App/P.cs", src)
    r = b.run(["App/P.cs"])
    r.type(DOWN * 8, END, "Regex.IsMat", 0.4, ENTER, ctrl("s"))
    check("C#: Regex.IsMatch adds using System.Text.RegularExpressions; in order",
          b.read("App/P.cs").startswith("using System.Text;\nusing System.Text.RegularExpressions;\n\nnamespace"),
          b.read("App/P.cs"))
    quit_(r, discard=True)
    b.write("App/P.cs", src)
    r = b.run(["App/P.cs"])
    r.type(DOWN * 8, END, "File.ReadAllTe", 0.4, ENTER, ctrl("s"))
    check("C#: File needs no using with the project's implicit usings",
          b.read("App/P.cs").startswith("using System.Text;\n\nnamespace") and "File.ReadAllText(" in b.read("App/P.cs"),
          b.read("App/P.cs"))
    quit_(r, discard=True)
    b.close()


@scenario
def dotenv_file():
    b = Box()
    b.write(".env.local", "# local settings\nAPP_NAME=\"My App\"\nDB_PORT=5432\nexport API_URL=http://x/#a\n")
    r = b.run([".env.local"])
    t = r.screen().text()
    check(".env.local is a Dotenv file", "Dotenv" in t, t[-400:])
    r.type(ctrl("t"), 0.3)
    t = r.screen().text()
    check("Ctrl+T lists its variables", "APP_NAME" in t and "DB_PORT" in t and "API_URL" in t, t[-600:])
    r.type(ESC)
    quit_(r)
    b.write(".git/HEAD", "ref: refs/heads/main\n")
    b.write("config.php", "<?php\n\n")
    r = b.run(["config.php"])
    r.type(DOWN, "$port = env('DB", 0.3, "_", 0.4)
    t = r.screen().text()
    check("env(' suggests the variables of .env with their file", "DB_PORT" in t and ".env.local" in t, t[-600:])
    r.type(ENTER, ctrl("s"))
    check("accepting writes the name", "env('DB_PORT')" in b.read("config.php"), b.read("config.php"))
    quit_(r, discard=True)
    b.close()


@scenario
def palette_cursor():
    b = Box()
    b.write(".cfg/xted/config", "theme = light\n")
    b.write("a.txt", "text\n")
    r = b.run(["a.txt"])
    r.type(alt("x"), "toggle auto-p", 0.3)
    s = r.screen()
    line = s.lines()[s.r]
    # the bar's background is the theme's text colour, the cursor's too: on it, it is not seen
    check("the cursor of a list's query is after it, on a field in the text's colours",
          line[:s.c].endswith("toggle auto-p") and s.back[s.r][s.c] != s.back[s.r][0] and
          s.back[s.r][s.c] == s.back[0][0], repr((line, s.c, s.back[s.r][s.c], s.back[s.r][0])))
    r.type(ESC)
    quit_(r)
    b.close()


@scenario
def palette_colors():
    b = Box()
    b.write("a.c", "int main(void) { return 0; }\n")
    r = b.run(["a.c"])
    r.type(alt("x"), "Colors", 0.3)
    t = r.screen().text()
    check("Alt+X has Colors with what auto found", "Colors" in t and "auto (256)" in t, t[-800:])
    r.type(ENTER, 0.3)
    t = r.screen().text()
    check("Enter switches to truecolor at once", "truecolor" in t and b"\x1b[38;2;" in r.out[-6000:], t[-800:])
    r.type(ESC)
    quit_(r)
    b.close()


@scenario
def alt_arrows_putty():
    b = Box()
    b.write("a.txt", "first\n")
    b.write("b.txt", "second\n")
    r = b.run(["a.txt"])
    # two panes, a.txt and b.txt: Alt+Right and Alt+Left move between them
    r.type(alt("\\"), 0.2, ctrl("p"), "b.txt", 0.5, ENTER, 0.3)

    def active():
        # the pane the cursor is in: left or right of the middle
        return "left" if r.screen().c < r.cols // 2 else "right"

    # PuTTY: ESC before the arrow's own sequence; xterm and KiTTY: CSI 1;3C
    for seq, label in (("\x1b\x1b[C", "ESC ESC [ C"), ("\x1b[1;3C", "CSI 1;3C")):
        before = active()
        r.type(seq, 0.3)
        after = active()
        check("Alt+Right as " + label + " goes to the other document",
              before != after and "[C" not in r.screen().text() and "OC" not in r.screen().text(), after)
    before = active()
    r.type("\x1b\x1b[D", 0.3)
    check("Alt+Left as ESC ESC [ D goes back", active() != before and "[D" not in r.screen().text(), active())
    quit_(r)
    check("no text was typed into the files", b.read("a.txt") == "first\n" and b.read("b.txt") == "second\n",
          b.read("a.txt") + b.read("b.txt"))
    # PuTTY's Ctrl+Right is ESC O C (the cursor keys are in normal mode): a word to the right
    b.write("w.txt", "alpha beta gamma\n")
    r = b.run(["w.txt"])
    c0 = r.screen().c
    r.type("\x1bOC", 0.3)
    c1 = r.screen().c
    r.type(RIGHT, 0.3)
    c2 = r.screen().c
    check("ESC O C is Ctrl+Right (a word), ESC [ C one character", c1 - c0 >= 5 and c2 - c1 == 1, (c0, c1, c2))
    quit_(r)
    b.close()


@scenario
def glyphs_ascii():
    b = Box()
    b.write("src/main.c", "int main(void) { return 0; }\n")
    b.write("docs/a.txt", "x\n")
    r = b.run(["src/main.c"])
    r.type(ctrl("b"), 0.4)
    t = r.screen().text()
    check("the file browser marks folders with \u25b8 and draws a \u2502 border (unicode, the default)",
          "\u25b8 docs" in t and "\u2502" in t, t[:600])
    r.type(ESC, alt("x"), "Glyphs", 0.3, ENTER, 0.3, ESC, 0.3)
    t = r.screen().text()
    check("Glyphs: windows draws \u25ba, which every Windows font has", "\u25ba docs" in t and "\u2502" in t
          and "\u25b8" not in t, t[:600])
    r.type(alt("x"), "Glyphs", 0.3, ENTER, 0.3, ESC, 0.3)
    t = r.screen().text()
    check("Glyphs: ascii draws + and | in their place", "+ docs" in t and "|" in t and "\u2502" not in t
          and "\u25ba" not in t, t[:600])
    r.type(ctrl("q"), 0.3)
    b.close()


@scenario
def keys_row():
    b = Box()
    b.write("a.txt", "text\n")
    r = b.run(["a.txt"], cols=120)
    last = lambda: r.screen().lines()[-1]
    check("at start the message row lists the common keys", "Ctrl+S save" in last() and "F1 help" in last()
          and "Alt+X commands" in last() and "Ctrl+F find" in last(), last())
    time.sleep(5.6)                     # longer than a message lasts (r.type(n) stops when quiet)
    r.wait(0.3)
    check("they stay, with no time limit", "Ctrl+S save" in last(), last())
    r.type(ctrl("s"), 0.3)
    check("a message goes on the left, the keys stay on the right", last().startswith(" 1 lines") and
          "written" in last() and "Ctrl+Q quit" in last(), last())
    s = r.screen()
    y, text_bg, keys_x = s.rows - 1, s.back[s.rows - 1][s.cols - 1], last().index("Ctrl+Q")
    note = s.back[y][0]
    check("the message is a block in a colour of its own, the keys are not",
          note is not None and note != text_bg and s.back[y][1] == note
          and s.back[y][keys_x] == text_bg, repr((note, text_bg, s.back[y][keys_x])))
    r.type(ctrl("g"), "x", ENTER, 0.3)
    s = r.screen()
    check("an error has a colour of its own",
          last().startswith(" Invalid format") and s.back[y][1] not in (None, note, text_bg),
          repr((last(), s.back[y][1], note)))
    time.sleep(5.6)
    r.wait(0.3)
    check("and when it is gone they come back", "Ctrl+S save" in last(), last())
    quit_(r)
    r = b.run(["a.txt"], cols=50)
    check("a narrow terminal shows the first ones that fit", "^S save" in last() and "^G" not in last()
          and len(last().rstrip()) <= 50, last())
    quit_(r)
    b.close()


@scenario
def version_and_credits():
    import subprocess
    out = subprocess.run([EXE, "--version"], capture_output=True, text=True, env=dict(os.environ, LANG="C", LC_ALL=""))
    check("xted --version prints the version and the credits",
          out.returncode == 0 and out.stdout.startswith("xted 0.22.1\nCopyright (C) 2026 David Bigagli\nMIT license")
          and "https://xted.dev\nhttps://github.com/lejubila/xted\n" in out.stdout,
          out.stdout)
    b = Box()
    r = b.run([], cols=100)
    t = r.screen().text()
    check("with nothing to open the start screen shows name, version, credits and keys",
          "xted 0.22.1" in t and "a text editor for the terminal" in t and "Copyright (C) 2026 David Bigagli" in t
          and "https://xted.dev" in t and "F1 help" in t, t)
    # the terminal reports the focus (ESC [ I) as soon as xted starts: that is no key
    r.type("\x1b[I", 0.3, "\x1b[O", 0.2, "\x1b[I", 0.3)
    check("the focus events the terminal sends leave the start screen", "xted 0.22.1" in r.screen().text(),
          r.screen().text())
    r.type("x", 0.3)
    t = r.screen().text()
    check("the first key takes it away", "xted 0.22.1" not in t and "Copyright" not in t, t)
    r.type(alt("x"), "About", 0.3, ENTER, 0.3)
    t = r.screen().text()
    check("About xted shows the version and the credits in a page of its own",
          "[About]" in t and "xted 0.22.1" in t and "MIT license" in t and
          "https://xted.dev" in t and "https://github.com/lejubila/xted" in t, t[:800])
    r.type(ctrl("w"), ctrl("q"), 0.3, "n", 0.3)
    b.write("a.txt", "x\n")
    r = b.run(["a.txt"])
    check("opening a file shows no start screen", "Copyright" not in r.screen().text())
    quit_(r)
    b.close()
    b = Box()                           # no session to restore: the start screen again
    r = b.run([], cols=100, env={"LANG": "it_IT.UTF-8"})
    t = r.screen().text()
    check("the start screen follows the language", "un editor di testo per il terminale" in t
          and "licenza MIT" in t, t)
    r.type(alt("x"), "Informazioni", 0.3, ENTER, 0.3)
    t = r.screen().text()
    check("Informazioni su xted in Italian", "Licenza MIT" in t, t[:800])
    r.type(ctrl("w"), ctrl("q"), 0.3)
    b.close()


@scenario
def yaml_file():
    b = Box()
    b.write(".github/workflows/ci.yml", "name: CI\non: [push]\njobs:\n  build:\n    runs-on: ubuntu-latest\n"
            "    steps:\n      - uses: actions/checkout@v4\n      - run: |\n          make\n          make test\n")
    r = b.run([".github/workflows/ci.yml"])
    t = r.screen().text()
    check("a .yml file is YAML", "YAML" in t, t[-300:])
    r.type(ctrl("t"), 0.3)
    t = r.screen().text()
    check("Ctrl+T lists its keys, dashes included", "runs-on" in t and "steps" in t and "jobs" in t, t[-700:])
    r.type(ESC)
    quit_(r)
    b.close()


@scenario
def json_file():
    b = Box()
    b.write("package.json", '{"name": "app", "version": "1.0.0", "scripts": {"test": "make test"}}\n')
    r = b.run(["package.json"])
    r.type(alt("x"), "Format JSON", 0.3, ENTER, 0.3, ctrl("s"), 0.3)
    check("Format JSON writes one key a line, indented",
          b.read("package.json").startswith('{\n  "name": "app",\n  "version": "1.0.0",\n  "scripts": {\n'),
          b.read("package.json"))
    r.type(ctrl("t"), 0.3)
    t = r.screen().text()
    check("Ctrl+T lists the keys", "version" in t and "scripts" in t and "test" in t, t[-600:])
    r.type(ESC, ctrl("g"), "2", ENTER, END, ",", 0.2, ctrl("s"), 0.3)
    last = r.screen().lines()[-1]
    check("saving an invalid JSON says where the error is", "JSON: line 2, column 17" in last, last)
    r.type(ctrl("g"), "1", ENTER, alt("x"), "Check JSON", 0.3, ENTER, 0.3)
    t = r.screen().text()
    check("Check JSON moves the cursor to the error", "Ln 2, Col 17" in t, t[-300:])
    quit_(r, discard=True)
    b.close()


@scenario
def markdown_preview():
    b = Box()
    b.write("notes.md", "# Notes\n\nSome **bold** text.\n\n- first\n- second\n")
    b.write("a.txt", "plain\n")
    r = b.run(["notes.md"], cols=120)
    r.type(alt("u"), 0.4)
    t = r.screen().text()
    rows = r.screen().lines()
    check("Alt+U opens the rendered preview beside the document",
          "[Preview] notes.md" in t and "\u2022 first" in t and "Some bold text." in t, t[:900])
    check("the source keeps the cursor", r.screen().c < 60, r.screen().c)
    r.type(DOWN, DOWN, END, " More", 0.4)
    check("the preview follows the edits", "Some bold text. More" in r.screen().text(), r.screen().text()[:900])
    r.type(alt("u"), 0.3)
    check("Alt+U again closes it", "[Preview]" not in r.screen().text())
    r.type(alt("u"), 0.3)
    quit_(r, discard=True)
    r = b.run([], cols=120)
    t = r.screen().text()
    check("the session brings the preview back as a preview", "[Preview] notes.md" in t and "\u2022 first" in t,
          t[:600])
    quit_(r)
    r = b.run(["a.txt"])
    r.type(alt("u"), 0.3)
    check("a file that is not Markdown has no preview", "Not a Markdown document" in r.screen().text())
    quit_(r)
    b.close()


def click_label(r, label):
    """Clicks (press and release) on the button of the message row that shows label."""
    row = r.screen().lines()[-1]
    x = row.find(label)
    if x < 0:
        return False
    y = r.rows
    r.type("\x1b[<0;%d;%dM" % (x + 2, y), 0.05, "\x1b[<0;%d;%dm" % (x + 2, y), 0.3)
    return True


@scenario
def context_keys():
    b = Box()
    b.write("a.txt", "text here\nthe end\n")
    b.write("b.txt", "other\n")
    r = b.run(["a.txt", "b.txt"], cols=124)
    last = lambda: r.screen().lines()[-1]
    check("editing: the keys of editing", "Ctrl+S save" in last() and "Ctrl+F find" in last(), last())
    click_label(r, "Ctrl+F find")
    check("a click on Ctrl+F find opens the search", "Find:" in last(), last())
    check("a prompt with no hints of its own has Enter and Esc as buttons", "Esc" in last(), last())
    r.type(ESC, 0.2)
    r.type("\x1b[1;2C" * 4, 0.2)               # Shift+Right: a selection
    check("a selection: copy, cut, comment", "Ctrl+C copy" in last() and "Ctrl+X cut" in last(), last())
    click_label(r, "Ctrl+C copy")
    r.type(ctrl("e"), 0.3)
    check("a list: Enter, the arrows, Esc", "Enter choose" in last() and "Esc close" in last(), last())
    click_label(r, "Esc close")
    check("a click on Esc close closes the list", "Enter choose" not in last(), last())
    r.type(DOWN, END, ENTER, "te", 0.4)
    check("the suggestions: Tab accept", "Tab accept" in last(), last())
    click_label(r, "Tab accept")
    r.type(" ", ctrl("v"), 0.2, ctrl("s"), 0.3)
    check("Tab accept completed the word, Ctrl+C copy copied", "\ntext text\n" in b.read("a.txt"), b.read("a.txt"))
    r.type("x", ctrl("q"), 0.3)
    check("a question: its answers as buttons", "y yes" in last() and "n no" in last() and "Esc cancel" in last(), last())
    click_label(r, "n no")
    r.finish()
    check("a click on n no answers it: xted quits without saving", r.status == 0 and "textx" not in b.read("a.txt"),
          b.read("a.txt"))
    b.close()


@scenario
def context_keys_more():
    b = Box()
    b.write("n.md", "# T\n")
    b.write("d.json", "{}\n")
    b.write("m.c", "int main(void)\n{\n    return 0;\n}\n")
    b.write("w.txt", "one two one two\n")
    last = lambda: r.screen().lines()[-1]
    for name, want in (("n.md", "Alt+U preview"), ("d.json", "format"), ("m.c", "Ctrl+T symbols")):
        r = b.run([name], cols=140)
        check(name + ": the keys of its language", want in last(), last())
        if name == "d.json":
            # a command with no key: the button runs it
            click_label(r, "format")
            check("a click on format (no key) runs Format JSON", "JSON: 1 lines" in last(), last())
        quit_(r)
    r = b.run(["m.c"], cols=140)
    r.type(alt("\\"), 0.2, alt("e"), 0.2)
    check("resize mode: the arrows and Esc", "Esc done" in last(), last())
    r.type(ESC, 0.2, alt("q"), 0.2, ctrl("b"), 0.4)
    check("the file browser: open, close folder, back to the text", "Enter open" in last() and
          "Esc back to the text" in last(), last())
    click_label(r, "Esc back to the text")
    check("a click on it gives the keys back to the text", "Ctrl+S save" in last(), last())
    r.type(ctrl("b"), 0.2, ctrl("b"), 0.2)
    r.type(DOWN, END, ENTER, "for", 0.3, "\t", 0.3)
    check("a snippet: Tab next field, Esc", "Tab next field" in last(), last())
    quit_(r, discard=True)
    r = b.run(["w.txt"], cols=140)
    r.type(alt("w"), 0.2, ctrl("d"), 0.3)
    check("several cursors: next occurrence, Esc one cursor", "Esc one cursor" in last(), last())
    r.type(ESC, ESC, 0.2, ctrl("f"), 0.3)
    check("the search bar: its keys", "Alt+C" in last(), last())
    before = r.out
    click_label(r, "Alt+C")
    check("a click on Alt+C turns the option on (shown bold)", len(r.out) > len(before) and "Alt+C" in last(), last())
    quit_(r)
    b.close()


@scenario
def keybar_options():
    b = Box()
    b.write("a.txt", "one\ntwo\n")
    b.write(".cfg/xted/config", "keybar = line\n")
    r = b.run(["a.txt"], cols=120)
    lines = lambda: r.screen().lines()
    check("keybar = line: the keys in a row of their own above the messages", "Ctrl+S save" in lines()[-2]
          and "Ctrl+S" not in lines()[-1], "\n".join(lines()[-3:]))
    r.type(ctrl("s"), 0.3)
    check("a message leaves them in their row", "written" in lines()[-1] and "Ctrl+S save" in lines()[-2],
          "\n".join(lines()[-2:]))
    row = lines()[-2]
    x = row.find("Ctrl+F find")
    r.type("\x1b[<0;%d;%dM" % (x + 2, r.rows - 1), 0.3)
    check("a click on their row works too, and holds the button down until let go",
          "Find:" in lines()[-1] and b"\x1b[7m" in r.out, lines()[-1])
    r.type("\x1b[<0;%d;%dm" % (x + 2, r.rows - 1), 0.2, ESC, 0.2)
    r.type(alt("x"), "key bar", 0.3, ENTER, 0.3)
    check("Key bar in the palette: off hides them", "off" in lines()[-1] and
          "Ctrl+S save" not in "\n".join(lines()[-2:]), "\n".join(lines()[-2:]))
    r.type(ENTER, 0.3, ESC, 0.3)
    check("and again: back in the message row", "Ctrl+Q quit" in lines()[-1], lines()[-1])
    quit_(r)
    b.write(".cfg/xted/config", "")
    r = b.run(["a.txt"], cols=60)
    check("a narrow terminal: short names (^S, M-x) to show more keys", "^S save" in lines()[-1] and
          "M-x commands" in lines()[-1], lines()[-1])
    quit_(r)
    b.close()


@scenario
def new_file():
    b = Box()
    b.write("a.txt", "uno\n")
    b.write("sub/b.txt", "due\n")
    r = b.run(["a.txt"], cols=110)
    last = lambda: r.screen().lines()[-1]
    text = lambda: r.screen().text()
    r.type(ctrl("n"), 0.3)
    check("Ctrl+N: a new empty buffer, no name asked", "New buffer" in last() and "[Untitled]" in text(),
          last())
    r.type("ciao", ctrl("s"), 0.3)
    check("Ctrl+S on it asks the name", "Save as:" in last(), last())
    r.type("sub/nuovo.txt", ENTER, 0.3)
    check("and writes it", b.read("sub/nuovo.txt") == "ciao\n" or b.read("sub/nuovo.txt") == "ciao",
          repr(b.read("sub/nuovo.txt")))
    # the file browser: a click selects the folder sub
    r.type(ctrl("b"), 0.3)
    rows = r.screen().lines()
    y = next(i for i, l in enumerate(rows) if " sub" in l[:25])
    x = rows[y].index("sub")
    r.type("\x1b[<0;%d;%dM" % (x + 2, y + 1), 0.05, "\x1b[<0;%d;%dm" % (x + 2, y + 1), 0.3)
    r.type(ctrl("n"), 0.3)
    check("Ctrl+N in the browser asks a name in the selected folder", "New file: sub/" in last(), last())
    r.type("x.txt", ENTER, 0.4)
    check("the file is made empty and opened", os.path.exists(b.path("sub/x.txt")) and
          os.path.getsize(b.path("sub/x.txt")) == 0 and "created" in last(), last())
    r.type(ctrl("b"), 0.2, "\x1b[1~", 0.1, "\x1b[18~", 0.3)          # Home, F7
    check("F7: a new folder", "New folder:" in last(), last())
    r.type("nuova", ENTER, 0.4)
    check("made and shown", os.path.isdir(b.path("nuova")) and "nuova" in text(), last())
    r.type("\x1b[12~", 0.3)                                         # F2 on it
    check("F2 renames: the name to change", "Rename to: nuova" in last(), last())
    r.type("2", ENTER, 0.4)
    check("renamed", os.path.isdir(b.path("nuova2")) and not os.path.exists(b.path("nuova")), last())
    r.type("\x1b[3~", 0.3)                                          # Del
    check("Del asks first", "Delete the folder" in last(), last())
    r.type("y", 0.4)
    check("an empty folder is deleted", not os.path.exists(b.path("nuova2")) and "deleted" in last(), last())
    b.write("esterno.txt", "x\n")
    r.type("\x1b[I", 0.4)                                           # the window comes back
    check("a file made by another program shows when the window comes back", "esterno.txt" in text(),
          text()[:500])
    r.type(ESC, ctrl("q"), 0.3, "n", 0.3)
    r.finish()
    b.close()


@scenario
def single_instance():
    b = Box()
    b.write("a.txt", "uno\n")
    b.write("b.txt", "due\nseconda riga\n")
    b.write("sub/c.txt", "tre\n")
    r = b.run(["a.txt"], cols=100)
    env = {"XDG_CONFIG_HOME": b.cfg, "XDG_STATE_HOME": b.state, "XTED_IPC": b.path(".ipc.sock")}
    out = subprocess.run([EXE, "--remote", "b.txt:2", "sub/c.txt"], cwd=b.dir, env=dict(os.environ, **env),
                         capture_output=True, timeout=10)
    check("xted --remote hands the files to the open xted and ends at once", out.returncode == 0, out)
    r.type("", 0.5)
    t = r.screen().text()
    check("they are opened there as buffers", "b.txt" in t and "c.txt" in t and
          "2 files opened from the desktop" in t, t[-300:])
    r.type(ctrl("e"), 0.3)
    check("all of them in the list of buffers", "a.txt" in r.screen().text() and
          "b.txt" in r.screen().text(), r.screen().text()[-400:])
    r.type(ESC, 0.2)
    # with a prompt open the files wait for it to be answered
    r.type(ctrl("o"), 0.2)
    subprocess.run([EXE, "--remote", "a.txt"], cwd=b.dir, env=dict(os.environ, **env), timeout=10)
    r.type("", 0.4)
    check("not while a prompt waits", "Open file:" in r.screen().lines()[-1], r.screen().lines()[-1])
    r.type(ESC, 0.4)
    check("then they open", "a.txt» opened from the desktop" in r.screen().lines()[-1], r.screen().lines()[-1])
    quit_(r)
    # none listening: --remote opens its own xted
    r = b.run(["--remote", "b.txt"], cols=100)
    check("with no xted open, --remote starts as usual", "due" in r.screen().text(), r.screen().text()[:200])
    quit_(r)
    # single_instance = off: it does not listen
    b.write(".cfg/xted/config", "single_instance = off\n")
    r = b.run(["a.txt"], cols=100)
    out = subprocess.run([EXE, "--remote", "b.txt"], cwd=b.dir, env=dict(os.environ, **env), capture_output=True,
                         timeout=10, input=b"")
    check("single_instance = off: no one takes them", "b.txt" not in r.screen().text(), r.screen().text()[:200])
    quit_(r)
    b.close()


@scenario
def utf16_file():
    b = Box()
    text = "[.ShellClassInfo]\r\nLocalizedResourceName=Città\r\n"
    with open(b.path("desktop.ini"), "wb") as f:
        f.write(b"\xff\xfe" + text.encode("utf-16-le"))
    r = b.run(["desktop.ini"], cols=100)
    t = r.screen().text()
    check("a UTF-16 file is shown as text", "LocalizedResourceName=Città" in t and "^@" not in t, t[:300])
    check("the status bar says its encoding", "UTF-16 LE" in t and "CRLF" in t, t[-300:])
    r.type(END, "!", ctrl("s"), 0.3)
    data = open(b.path("desktop.ini"), "rb").read()
    check("saved back in UTF-16 with its BOM", data == b"\xff\xfe" + "[.ShellClassInfo]!\r\nLocalizedResourceName=Città\r\n".encode("utf-16-le"),
          data[:60])
    quit_(r)
    b.close()


@scenario
def desktop_launcher():
    b = Box()
    b.write("a.txt", "uno\n")
    b.write("sub/b.txt", "due\nseconda\nterza\n")
    # fake terminals: they write how they were called; PATH has only them (never a real one)
    fake = b.path("fake")
    os.makedirs(fake)
    def fake_term(name):
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n{ echo %s; for a in \"$@\"; do echo \"$a\"; done; pwd; } > %s\n"
                    % (name, b.path("called." + name)))
        os.chmod(os.path.join(fake, name), 0o755)

    for name in ("konsole", "xdg-terminal-exec", "myterm"):
        fake_term(name)
    env = dict(os.environ, XDG_CONFIG_HOME=b.cfg, XDG_STATE_HOME=b.state, XTED_IPC=b.path(".ipc.sock"),
               PATH=fake, XDG_CURRENT_DESKTOP="KDE")
    env.pop("TERMINAL", None)
    run = lambda *args: subprocess.run([EXE, "--desktop"] + list(args), cwd=b.dir, env=env,
                                       stdin=subprocess.DEVNULL, capture_output=True, timeout=10)
    called = lambda n: open(b.path("called." + n)).read().split("\n") if os.path.exists(b.path("called." + n)) else None

    # an xted open: the files go to it, no terminal is started
    r = b.run(["a.txt"], cols=100)
    out = run("sub/b.txt:2")
    r.type("", 0.5)
    check("--desktop hands the files to the open xted", out.returncode == 0 and "b.txt" in r.screen().text() and
          called("xdg-terminal-exec") is None, (out, r.screen().text()[-200:]))
    quit_(r)

    # none open: a terminal with xted in it, in the folder of the first file
    out = run("sub/b.txt:3")
    c = called("xdg-terminal-exec")
    check("none open: the terminal is started (xdg-terminal-exec first)", c is not None and c[1] == EXE and
          c[2] == b.path("sub/b.txt") + ":3:1", (out, c))
    check("in the folder of the file", c is not None and os.path.realpath(c[3]) == os.path.realpath(b.path("sub")), c)
    # its default terminal is one that can take the identity of xted: that one, started by us
    ident = "io.github.lejubila.xted"
    for name in ("ptyxis", "kitty", "alacritty", "foot", "wezterm"):
        fake_term(name)
    with open(os.path.join(fake, "xdg-terminal-exec"), "w") as f:
        f.write("#!/bin/sh\n[ \"$1\" = --print-id ] && echo org.gnome.Ptyxis.desktop:new-window\n")
    out = run("a.txt")
    c = called("ptyxis")
    check("the default of xdg-terminal-exec is ptyxis: a window with the identity of xted",
          c is not None and c[1:5] == ["--standalone", "--gapplication-app-id=" + ident, "--", EXE], repr((out, c)))
    os.remove(os.path.join(fake, "xdg-terminal-exec"))
    for name, words in (("kitty", ["--class", ident]), ("alacritty", ["--class", ident, "-e"]),
                        ("foot", ["--app-id=" + ident]),
                        ("wezterm", ["start", "--always-new-process", "--class", ident, "--"])):
        b.write(".cfg/xted/config", "terminal = %s\n" % name)
        run("a.txt")
        c = called(name)
        check("terminal = %s: its words for the identity of xted" % name,
              c is not None and c[1:len(words) + 2] == words + [EXE], c)
    b.write(".cfg/xted/config", "")
    for name in ("ptyxis", "kitty", "alacritty", "foot", "wezterm"):
        os.remove(os.path.join(fake, name))
    out = run("a.txt")
    c = called("konsole")
    check("then the terminal of the desktop (KDE: konsole -e)", c is not None and c[1] == "-e" and c[2] == EXE, c)
    b.write(".cfg/xted/config", "terminal = myterm --flag\n")
    out = run()
    c = called("myterm")
    check("terminal = in the configuration wins, with its words", c is not None and c[1] == "--flag" and c[2] == EXE and
          len(c) == 5, c)
    b.write(".cfg/xted/config", "")
    for name in ("konsole", "myterm"):
        os.remove(os.path.join(fake, name))
    out = run("a.txt")
    check("no terminal at all: said, and an error", out.returncode == 1 and b"terminal" in out.stderr, out)
    b.close()


@scenario
def desktop_clipboard():
    b = Box()
    b.write("a.txt", "uno\ndue\n")
    # fake wl-copy and wl-paste: the clipboard is a file of the box
    fake, clip = b.path("fake"), b.path("clip")
    os.makedirs(fake)
    for name, body in (("wl-copy", "/bin/cat > %s" % clip), ("wl-paste", "[ -f %s ] && exec /bin/cat %s; exit 1" % (clip, clip))):
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n" + body + "\n")
        os.chmod(os.path.join(fake, name), 0o755)
    r = b.run(["a.txt"], cols=100, env={"WAYLAND_DISPLAY": "wayland-test", "PATH": fake, "SSH_CONNECTION": "",
                                         "SSH_TTY": ""})
    r.type(ctrl("c"), 0.5)
    check("Ctrl+C: the line goes to the desktop's clipboard (wl-copy)", os.path.exists(clip) and
          open(clip).read() == "uno\n", open(clip).read() if os.path.exists(clip) else None)
    with open(clip, "w") as f:
        f.write("dal desktop\r\n")
    r.type(DOWN, END, ctrl("v"), ctrl("s"), 0.5)
    check("Ctrl+V: what another program copied (CR LF as LF)", b.read("a.txt") == "uno\ndue" + "dal desktop\n" + "\n",
          repr(b.read("a.txt")))
    quit_(r)
    # a graphical session without the programs: OSC 52, and a hint once
    os.remove(os.path.join(fake, "wl-copy"))
    r = b.run(["a.txt"], cols=140, env={"WAYLAND_DISPLAY": "wayland-test", "PATH": fake})
    r.type(ctrl("c"), 0.5)
    check("no wl-copy: the copy says what to install", "wl-clipboard" in r.screen().lines()[-1] and
          b"\x1b]52;c;" in r.out, r.screen().lines()[-1])
    r.type(ctrl("c"), 0.5)
    check("only once", "wl-clipboard" not in r.screen().lines()[-1], r.screen().lines()[-1])
    quit_(r, discard=True)
    b.close()


@scenario
def numbers_and_invisibles():
    b = Box()
    b.write("a.c", "int x;   \n\tif (a)\t{\n\nfine")
    b.write("w.txt", "uno\r\ndue\r\n")
    r = b.run(["a.c"], rows=10, cols=60)
    lines = lambda: r.screen().lines()
    r.type(alt("g"), 0.3)
    check("Alt+G: the line numbers in a margin", lines()[0].startswith("  1 int x;") and lines()[3].startswith("  4 fine"),
          repr(lines()[:4]))
    # a click on a number selects the line, a drag more lines
    r.type("\x1b[<0;2;2M", 0.05, "\x1b[<32;2;3M", 0.05, "\x1b[<0;2;3m", 0.2, ctrl("c"), 0.3)
    r.type(ctrl("e"), 0.1, ESC, 0.1)
    r.type(ctrl("n"), 0.2, ctrl("v"), 0.2)
    check("a drag over the numbers selects whole lines", "\tif (a)\t{" in r.screen().text() or
          "if (a)" in r.screen().text(), r.screen().text()[:300])
    r.type(ctrl("w"), 0.2, "n", 0.3)
    check("Ctrl+W leaves an empty buffer in the pane", "[Untitled]" in lines()[0], repr(lines()[:2]))
    r.type(alt(","), 0.2, alt("j"), 0.3)
    t = lines()[1:]                         # under the tabs: the empty buffer is one of them
    check("Alt+J: trailing spaces, tabs and line ends shown", t[0].startswith("  1 int x;\u00b7\u00b7\u00b7\u21b5") and
          t[1].startswith("  2 \u2192") and "\u2192 {\u21b5" in t[1] and t[3].startswith("  4 fine") and
          "\u21b5" not in t[3], repr(t[:4]))
    quit_(r)
    r = b.run(["w.txt"], rows=10, cols=60)
    check("a CR LF file: \u00b6 at the line ends (the settings stay off unless saved)",
          not lines()[0].startswith("  1"), repr(lines()[:2]))
    r.type(alt("j"), 0.3)
    check("CR LF shown as \u00b6", lines()[0] == "uno\u00b6" or lines()[0].startswith("uno\u00b6"), repr(lines()[:2]))
    quit_(r)
    b.write(".cfg/xted/config", "line_numbers = on\n[Text]\nshow_invisibles = on\n")
    r = b.run(["w.txt"], rows=10, cols=60)
    check("line_numbers in the config, show_invisibles for a language", lines()[0].startswith("  1 uno\u00b6"),
          repr(lines()[:2]))
    quit_(r)
    r = b.run(["w.txt"], rows=10, cols=22)
    check("a pane too narrow for them: no numbers", lines()[0].startswith("uno"), repr(lines()[:2]))
    quit_(r)
    b.close()


@scenario
def overwrite_mode():
    b = Box()
    b.write("a.txt", "abcdef\nuno\n")
    r = b.run(["a.txt"], cols=80)
    r.type("\x1b[2~", 0.3)                                     # Ins
    check("Ins: overwrite mode, said in the status bar and with an underlined cursor",
          "OVR" in r.screen().lines()[-2] and b"\x1b[4 q" in r.out, r.screen().lines()[-2])
    r.type("XY(", ctrl("s"), 0.3)
    check("typing goes over the characters (and no automatic pair)", b.read("a.txt") == "XY(def\nuno\n",
          repr(b.read("a.txt")))
    r.type(DOWN, END, "!!", ctrl("s"), 0.3)
    check("at the end of a line it adds", b.read("a.txt") == "XY(def\nuno!!\n", repr(b.read("a.txt")))
    r.type(ctrl("z"), ctrl("z"), ctrl("s"), 0.3)
    check("undo takes it back", b.read("a.txt") == "abcdef\nuno\n", repr(b.read("a.txt")))
    r.type("\x1b[2~", 0.3, "Z", ctrl("s"), 0.3)
    check("Ins again: insert mode, the terminal's cursor", "OVR" not in r.screen().lines()[-2] and
          b"\x1b[0 q" in r.out and b.read("a.txt").startswith("Z"), repr(b.read("a.txt")))
    quit_(r)
    b.close()


@scenario
def unsaved_buffers():
    b = Box()
    b.write("a.txt", "file vero\n")
    store = os.path.join(b.state, "xted", "unsaved")
    texts = lambda: sorted(f for f in os.listdir(store) if f.endswith(".txt")) if os.path.isdir(store) else []
    r = b.run([], cols=100)
    r.type("nota uno", 0.2, ctrl("n"), 0.2, "nota due", 0.2)
    time.sleep(2.6)
    r.type("", 0.2)
    check("the buffers with no file are written a little after they change", texts() == ["1.txt", "2.txt"], texts())
    r.type(ctrl("q"), 0.5)
    r.finish()
    check("quitting asks nothing for them", r.status == 0, r.status)
    r = b.run(["a.txt"], cols=100)
    t = r.screen().text()
    check("the next time they are back, the file of the command line in front",
          "file vero" in t and "2 unsaved buffers restored" in t, t[-300:])
    check("as buffers with no file, to be saved", r.screen().lines()[0].count("[Untitled]*") == 2,
          r.screen().lines()[0])
    r.type(alt("."), 0.3)
    check("with their text", "nota uno" in r.screen().text(), r.screen().text()[:200])
    r.type(ctrl("w"), 0.3)
    check("closing one asks, as before", "unsaved changes" in r.screen().lines()[-1], r.screen().lines()[-1])
    r.type("n", 0.3)
    time.sleep(2.6)
    r.type("", 0.2)
    check("closed with no: its copy goes", texts() == ["2.txt"], texts())
    for _ in range(3):
        if "nota due" in r.screen().text():
            break
        r.type(alt("."), 0.3)
    r.type(ctrl("s"), 0.3, "salvato.txt", ENTER, 0.4)
    time.sleep(2.6)
    r.type("", 0.2)
    check("saved with a name: no longer kept", texts() == [] and os.path.exists(b.path("salvato.txt")),
          (texts(), os.listdir(b.dir)))
    r.type(ctrl("n"), 0.2, "terza", 0.2)
    time.sleep(2.6)
    # a second xted: the first keeps the buffers, this one asks as before
    r2 = b.run([], cols=100)
    check("a second xted does not take them", "unsaved buffers restored" not in r2.screen().text(),
          r2.screen().text()[-200:])
    r2.type("altro", 0.2, ctrl("q"), 0.4)
    check("and asks for its own", "unsaved changes" in r2.screen().lines()[-1], r2.screen().lines()[-1])
    r2.type("n", 0.3)
    r2.finish()
    r.type(ctrl("q"), 0.5, "n", 0.3)
    r.finish()
    b.write(".cfg/xted/config", "keep_unsaved = off\n")
    r = b.run([], cols=100)
    check("keep_unsaved = off: nothing restored", "unsaved buffers restored" not in r.screen().text(),
          r.screen().text()[-200:])
    r.type("x", ctrl("q"), 0.4)
    check("and quitting asks", "unsaved changes" in r.screen().lines()[-1], r.screen().lines()[-1])
    r.type("n", 0.3)
    r.finish()
    b.close()


@scenario
def markdown_keys():
    b = Box()
    b.write("n.md", "titolo\nuna parola\n")
    b.write("a.txt", "parola\n")
    r = b.run(["n.md"], cols=100)
    r.type(alt("\""), 0.2, DOWN, "\x1b[H", "\x1b[1;2C" * 3, alt("b"), 0.2, ctrl("s"), 0.3)
    check("Alt+Shift+2 (Alt+\") a heading, Alt+B bold on the selection",
          b.read("n.md") == "## titolo\n**una** parola\n",
          repr(b.read("n.md")))
    r.type(alt("i"), 0.2, ctrl("u"), 0.2, "https://x.it", ctrl("s"), 0.3)
    check("Alt+I italic, Ctrl+U a link with url to type over",
          b.read("n.md") == "## titolo\n***[una](https://x.it)*** parola\n", repr(b.read("n.md")))
    quit_(r)
    r = b.run(["a.txt"], cols=100)
    r.type(alt("b"), 0.3)
    check("outside Markdown they do nothing, and say why", "Markdown" in r.screen().lines()[-1] and
          b.read("a.txt") == "parola\n", r.screen().lines()[-1])
    quit_(r)
    b.close()


@scenario
def markdown_suggestions():
    b = Box()
    b.write("n.md", "# Prima parte\n\n")
    b.write("img/logo.png", "")
    r = b.run(["n.md"], cols=100)
    last = lambda: r.screen().lines()[-1]
    r.type(ctrl("e"), ESC, "\x1b[1;5F", "##", 0.4)
    check("## at the start of a line: the headings, with what they are",
          "Heading 2" in r.screen().text() and "Tab accept" in last(), r.screen().text()[-500:])
    r.type("\t", "Seconda", 0.2, ENTER, "- uno", ENTER, "due", ENTER, ENTER, 0.2, ctrl("s"), 0.3)
    check("Tab takes it; Enter goes on with the list, and ends it on an empty item",
          b.read("n.md") == "# Prima parte\n## Seconda\n- uno\n- due\n\n", repr(b.read("n.md")))
    r.type("![logo](im", 0.4)
    check("in a link: the files of the folder", "img/logo.png" in r.screen().text(), r.screen().text()[-400:])
    r.type("\t", ") e [su](#", 0.4)
    check("after #: the anchors of the headings", "#prima-parte" in r.screen().text() and
          "#seconda" in r.screen().text(), r.screen().text()[-400:])
    r.type("\t", ")", ctrl("s"), 0.3)
    check("accepted into the text", b.read("n.md").endswith("![logo](img/logo.png) e [su](#prima-parte)\n") or
          b.read("n.md").endswith("![logo](img/logo.png) e [su](#seconda)\n"), repr(b.read("n.md")))
    quit_(r)
    b.close()


@scenario
def help_page():
    b = Box()
    b.write("a.txt", "text\n")
    r = b.run(["a.txt"], rows=40)
    r.type("\x1bOP")
    t = r.screen().text()
    check("F1 opens the help page with the commands and their keys",
          "xted 0.22.1: help" in t and "Copyright (C) 2026 David Bigagli, MIT license" in t and "Ctrl+S" in t and "Save" in t and "[Help]" in t, t[:600])
    r.type("x")
    check("the help page cannot be changed", "read-only" in r.screen().text())
    r.type(ctrl("w"))
    t = r.screen().text()
    check("Ctrl+W closes it and the file is back", "[Help]" not in t and "text" in t)
    quit_(r)
    r = b.run(["a.txt"], rows=40, env={"LANG": "it_IT.UTF-8"})
    r.type("\x1bOP")
    t = r.screen().text()
    check("the help page follows the language", "xted 0.22.1: guida" in t and "Salva" in t, t[:400])
    quit_(r)
    b.close()


@scenario
def panes_and_quick_open():
    b = Box()
    b.write("one.txt", "1\n")
    b.write("sub/two.txt", "2\n")
    r = b.run(["one.txt"])
    r.type(alt("\\"))
    check("Alt+\\ splits the pane", "│" in r.screen().text())
    r.type(ctrl("p"), "two", 0.5)
    t = r.screen().text()
    check("Ctrl+P finds the files of the project", "sub/two.txt" in t, t[-300:])
    r.type(ENTER)
    check("choosing one opens it", "two.txt" in r.screen().lines()[0])
    quit_(r)
    b.close()



@scenario
def pane_buffers():
    b = Box()
    b.write("one.txt", "first\n")
    b.write("two.txt", "second\n")
    r = b.run(["one.txt"])
    r.type(alt("\\"), 0.3)
    t = r.screen().text()
    check("a new pane has an empty buffer of its own", "│" in t and "[Untitled]" in t and
          t.count("first") == 1, t[:400])
    r.type(ctrl("p"), "two", 0.5, ENTER, 0.3)
    t = r.screen().text()
    check("a file opened in it takes the empty buffer's place", "two.txt" in t and
          "second" in t and "[Untitled]" not in t, t[:400])
    r.type(ctrl("w"), 0.3)
    t = r.screen().text()
    check("Ctrl+W leaves an empty buffer in the pane", "[Untitled]" in t and "second" not in t
          and "first" in t, t[:400])
    r.type(alt("q"), 0.3)
    t = r.screen().text()
    check("closing the pane closes its empty buffer", "│" not in t and "[Untitled]" not in t and
          "first" in t, t[:400])
    r.type(alt("\\"), 0.3)
    quit_(r)
    r = b.run([])
    t = r.screen().text()
    check("the session gives the empty pane an empty buffer again, not the file",
          "│" in t and "[Untitled]" in t and t.count("first") == 1, t[:400])
    quit_(r)
    b.close()


@scenario
def buffer_numbers():
    b = Box()
    b.write("one.txt", "first\n")
    b.write("two.txt", "second\n")
    b.write("three.md", "title\n")
    r = b.run(["one.txt", "two.txt", "three.md"])
    t = r.screen().text()
    check("every tab shows the digit of its Alt key",
          any("1 one.txt" in l and "2 two.txt" in l and "3 three.md" in l
              for l in r.screen().lines()), t[:400])
    r.type(alt("1"), 0.3)
    check("Alt+1 shows the first buffer", "first" in r.screen().text(), r.screen().text()[:400])
    r.type(alt("9"), 0.3)
    check("Alt+9 shows the last one", "title" in r.screen().text(), r.screen().text()[:400])
    r.type(alt("!"), 0.3)
    check("Alt+Shift+1 (Alt+!) makes a heading", "# title" in r.screen().text(),
          r.screen().text()[:400])
    r.type(alt("\\"), 0.3, alt("2"), 0.3)
    t = r.screen().text()
    check("Alt+2 changes only the active pane", "│" in t and "second" in t and "# title" in t,
          t[:400])
    r.type(alt("8"), 0.3)
    check("a place with no buffer says so", "No buffer 8" in r.screen().text(),
          r.screen().text()[-300:])
    r.type(alt("x"), "buffer", 0.4)
    t = r.screen().text()
    check("the palette lists the buffers open, with their names", "Buffer 2" in t and
          "two.txt" in t and "Buffer 4" in t and "Buffer 5" not in t and "Last buffer" not in t,
          t[-900:])
    r.type(ESC, "\x1b[21~", 0.3)
    for _ in range(6):
        if "Split pane" in r.screen().text():
            break
        r.type(RIGHT, 0.2)
    t = r.screen().text()
    check("so does the View menu", "Buffer 1: one.txt" in t and "Buffer 3: three.md" in t and
          "Buffer 5" not in t, t)
    r.type(ESC, 0.2)
    quit_(r, discard=True)
    b.close()



@scenario
def save_browse():
    b = Box()
    b.write("a.txt", "alpha\n")
    b.write("docs/old.txt", "old\n")
    os.makedirs(b.path("Beta"))
    r = b.run(["a.txt"], cols=100)
    last = lambda: r.screen().lines()[-1]
    r.type(alt("s"), 0.3)
    check("the prompt of Save as says that Tab browses", "Tab browses" in last(), last())
    r.type("\t", 0.4)
    t = r.screen().text()
    check("Tab lists the folder of the file: folders first, then the files",
          "Save here:" in t and "a.txt" in t and t.index("Beta/") < t.index("docs/") and
          "new folder" in t, t[-900:])
    r.type("doc", 0.3, ENTER, 0.3)
    t = r.screen().text()
    check("typing filters and Enter goes into the folder", "old.txt" in t and
          "/docs/a.txt" in t, t[-900:])
    r.type("\x1b[2~", 0.3, "drafts", ENTER, 0.4)
    t = r.screen().text()
    check("Ins makes a folder and goes into it", "/docs/drafts/a.txt" in t, t[-900:])
    r.type(ENTER, 0.3)
    check("Enter puts the path into the prompt", last().startswith("Save as: ") and
          "/docs/drafts/a.txt" in last(), last())
    r.type(ENTER, 0.5)
    check("and the file is written there", b.read("docs/drafts/a.txt") == "alpha\n")
    quit_(r)
    b.close()


@scenario
def select_mode():
    b = Box()
    b.write("a.txt", "alpha beta\ngamma\nlast\n")
    r = b.run(["a.txt"], cols=100)
    t0 = lambda: r.screen().text()
    r.type("\x00", 0.3)
    t = t0()
    check("Ctrl+Space starts the selection mode: SEL and its keys", " SEL " in t and "copy" in t and
          "lines" in t and "done" in t, t[-600:])
    r.type("w", "z", 0.2, "y", 0.3)
    t = t0()
    check("w selects a word, z does not type, y copies and ends it", " SEL " not in t and
          "z" not in t.split("\n")[0], t[-600:])
    r.type(END, ctrl("v"), 0.3)
    check("Ctrl+V pastes what y copied", "alpha betaalpha" in t0(), t0()[:300])
    r.type(DOWN, "\x1b[18~", 0.3, "V", 0.3)
    check("F7 and V select whole lines", "SEL LINES" in t0(), t0()[-600:])
    r.type("d", 0.3)
    t = t0()
    check("d cuts the lines", "gamma" not in t and "last" in t and " SEL" not in t, t[:300])
    r.type("\x00", "l", 0.2, ESC, 0.3)
    check("Esc ends it", " SEL " not in t0(), t0()[-600:])
    quit_(r)
    b.close()


@scenario
def update_check():
    b = Box()
    b.write("a.txt", "uno\n")
    r = b.run(["a.txt"], cols=100, env={"XTED_UPDATE_CMD": "echo xted-9.9.9-linux-x86_64"})
    r.type("", 0.8)
    lines = r.screen().lines()
    status = lines[-2]
    check("a newer version: a message and a mark on the status bar",
          "\u2191 9.9.9" in status and "xted 9.9.9 is available" in lines[-1],
          "\n".join(lines[-3:]))
    x = status.index("\u2191")
    r.type("\x1b[<0;%d;%dM" % (x + 1, len(lines) - 1), "\x1b[<0;%d;%dm" % (x + 1, len(lines) - 1),
           0.4)
    t = r.screen().text()
    check("a click on the mark opens the page of how to update", "[Update]" in t and
          "install.sh | sh" in t and "install.ps1 | iex" in t, t[:900])
    quit_(r)
    r = b.run(["a.txt"], cols=100)
    r.type("", 0.4)
    check("the next start knows it without asking", "\u2191 9.9.9" in r.screen().lines()[-2],
          r.screen().lines()[-2])
    r.type(alt("x"), "updates at start", 0.3, ENTER, 0.3, ESC, 0.3)
    check("the palette turns the check off, and the mark goes",
          "\u2191" not in r.screen().lines()[-2], r.screen().text()[-600:])
    quit_(r)
    b.close()
    # installed from a package: its own command, not install.sh
    b = Box()
    b.write("usr/share/xted/package", "deb xted_@_amd64.deb\n")
    os.makedirs(b.path("usr/bin"))
    shutil.copy(EXE, b.path("usr/bin/xted"))
    b.write("a.txt", "uno\n")
    r = b.run(["a.txt"], cols=100, env={"XTED_UPDATE_CMD": "echo xted-9.9.9-linux-x86_64"},
              exe=b.path("usr/bin/xted"))
    r.type("", 0.8)
    r.type(alt("x"), "check for updates", 0.3, ENTER, 0.4)
    t = r.screen().text()
    check("an xted from a package gives the command of the package",
          "apt install ./xted_9.9.9_amd64.deb" in t and "install.sh" not in t, t[:900])
    quit_(r)
    b.close()


@scenario
def command_lists():
    b = Box()
    b.write(".cfg/xted/config", "[run]\nhello = echo hello-saved\n")
    b.write("a.txt", "pear\napple\n")
    r = b.run(["a.txt"])
    r.type(alt("k"), 0.3)
    t = r.screen().text()
    check("Alt+K opens the list of the filters, with its keys", "Filter ›" in t and "keep" in t,
          t[-500:])
    r.type("sort", 0.3)
    t = r.screen().text()
    check("what is typed is the first row", "Filter with: sort" in t, t[-500:])
    r.type(ENTER, 0.5)
    check("Enter runs it through the text", r.screen().lines()[0].startswith("apple"),
          r.screen().text()[:200])
    r.type(alt("k"), 0.3)
    t = r.screen().text()
    check("the filter run last is in the list", "Recent" in t and "sort" in t, t[-500:])
    r.type(ESC, alt("r"), 0.3)
    t = r.screen().text()
    check("Alt+R lists the commands kept in the configuration", "Saved" in t and "hello" in t and
          "echo hello-saved" in t, t[-500:])
    r.type(ENTER, 1.0)
    t = r.screen().text()
    check("Enter runs the one chosen", "hello-saved" in t and "$ echo hello-saved" in t, t[-800:])
    r.type(alt("x"), "Formatter", 0.3, ENTER, 0.3)
    t = r.screen().text()
    check("Formatter… lists the choices for the language", "Formatter (plain text)" in t and
          "auto" in t and "Other command" in t, t[-800:])
    r.type(ESC)
    quit_(r)
    b.close()

def main():
    if not os.access(EXE, os.X_OK):
        print("no executable: " + EXE)
        return 2
    for f in SCENARIOS:
        if ONLY and f.__name__ not in ONLY:
            continue
        print("== " + f.__name__)
        try:
            f()
        except Exception:
            check(f.__name__ + " ran to the end", False, traceback.format_exc())
    print("%s" % ("smoke: all passed" if not failures else "smoke: %d failed" % failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
