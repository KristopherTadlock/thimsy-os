#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""One table of a start's times, from the loader's first mark to Nano's first picture.

Usage:
  boot_times.py FOLDER [FOLDER ...]

FOLDER is a start's folder of a development image's card, /storage/.bootlog/<n> (S00devlog writes it;
thimsy-boot-log.tar.gz holds one), or a folder of such folders. Each start is a column; with more than one
the median comes after them. "step" is the time since the row above. All times are seconds.

Two clocks are put together. U-Boot stamps its stages with the ARM counter (bootstage/, U-Boot's own marks);
the kernel's log, the scripts, thimsy-session and Nano count from a zero that the kernel sets later. boot/clock
(the program boot-clock) holds one reading of both, so their difference is known:
- with bootstage/ and boot/clock every row is on the counter, and "hidden kernel time" is what passed between
  U-Boot's start_kernel mark and the kernel's zero;
- with bootstage/ alone the kernel's zero is taken to be the start_kernel mark, so the hidden time is missing;
- without bootstage/ (an older loader) the rows are on the kernel's clock, and the loader is not in the table.

The counter does not start at power-on: the boot ROM and the memory setup come before it, about 0.3 to 0.5 s
(FlipBase's film of its own RK3566 device). Only a film shows those. The kernel's log runs about 5 ms ahead of
the other kernel times (another clock), and the scripts' marks are to 10 ms.

Exit status: 0 a table was printed, 2 usage or a folder without anything to read.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import re
import statistics
import struct
import sys
from pathlib import Path
from typing import Dict, List, NamedTuple, Optional, Tuple

KERNEL_START = "start_kernel"   # U-Boot's last mark: it jumps to the kernel next
FIRST_PICTURE = "Nano: first picture (flip #0)"
KERNEL_ZERO = "kernel's clock starts"

# The first line that matches, in the kernel's log.
DMESG = (
    ("kernel: card ready", re.compile(r"\bmmcblk\d+: mmc\d+:\w+ SD\b")),
    ("kernel: /dev/fb0", re.compile(r"\bfb0: \S+ frame buffer device")),
    ("kernel: root mounted", re.compile(r"\bVFS: Mounted root\b")),
    ("kernel: /init runs", re.compile(r"\bRun /init as init process")),
    ("kernel: the rest of the memory is set up", re.compile(r"\bnode 0 deferred pages initialised in \d+ms")),
    ("kernel: touchscreen ready", re.compile(r"\binput: Goodix Capacitive TouchScreen as\b")),
    ("kernel: GPU ready (panfrost)", re.compile(r"\[drm\] Initialized panfrost\b")),
)
SESSION = (
    ("session: starts", re.compile(r"^thimsy-session starting\b")),
    ("session: Nano started", re.compile(r"^nano started \(")),
    ("session: deferred services start", re.compile(r"^deferred services starting\b")),
)
SPLASH = (                              # thimsy-splash's own lines (nano/platform/linux/splash/splash_main.cpp)
    ("boot screen: picture written", re.compile(r"^the boot screen is up\b")),
    ("boot screen: panel lit", re.compile(r"^the panel is on\b")),
)
NANO = (
    ("Nano: empty first frame (DRM splash)", re.compile(r"\bNanoMenu DRM splash: .*\bOK at T\+")),
    ("Nano: main() runs", re.compile(r"\bmain: the program is loaded")),
    ("Nano: boot sequence", re.compile(r"\bGammaOS Nano starting\.\.\.")),
    ("Nano: fonts and icons ready (worker)", re.compile(r"\bstartup preload: worker done\b")),
    ("Nano: GL starts", re.compile(r"\bNanoMenu: DRM boot path\b")),
    ("Nano: pads opened", re.compile(r"\bWatching /dev/input for hotplug\b")),
    ("Nano: menu on the screen", re.compile(r"\bthe menu's first frame is on the screen\b")),
    ("Nano: games scan starts", re.compile(r"\blaunching background scan thread\b")),
    ("Nano: main loop", re.compile(r"\bNanoMenu: entering main loop")),
    (FIRST_PICTURE, re.compile(r"\bNanoMenu AHB flip #0\b")),
)
# How often Nano waited for the card before the menu (thimsy-session's BootEnd module).
CARD_WAITS = re.compile(r"\bNano waited for the card (\d+) times")
TUNING = re.compile(r"\bmmc\d+: tuning execution failed")
NUMBER = re.compile(r"\d+(?:\.\d+)?")


class Start(NamedTuple):
    name: str
    loader: Dict[str, float]           # U-Boot's marks, seconds on the counter
    spent: Dict[str, float]            # U-Boot's sums of time spent, seconds
    kernel: Dict[str, float]           # everything after, seconds on the kernel's clock
    zero: Optional[float]              # the counter when the kernel's clock was 0
    tuning_failures: int
    card_waits: Optional[int] = None

    @property
    def offset(self) -> float:
        """What puts a kernel time on this start's column."""
        if self.zero is not None:
            return self.zero
        return self.loader.get(KERNEL_START, 0.0)

    @property
    def hidden(self) -> Optional[float]:
        if self.zero is None or KERNEL_START not in self.loader:
            return None
        return self.zero - self.loader[KERNEL_START]

    def rows(self) -> Dict[str, float]:
        out = {"U-Boot: " + k: v for k, v in self.loader.items()}
        out.update((k, v + self.offset) for k, v in self.kernel.items())
        if self.zero is not None:
            out[KERNEL_ZERO] = self.zero
        return out


def text_of(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def first_matches(lines: List[Tuple[float, str]], wanted) -> Dict[str, float]:
    out: Dict[str, float] = {}
    for at, text in lines:
        for label, rx in wanted:
            if label not in out and rx.search(text):
                out[label] = at
    return out


def stamped(text: str, rx: str, scale: float = 1.0) -> List[Tuple[float, str]]:
    return [(float(m.group(1)) * scale, m.group(2)) for m in re.finditer(rx, text, re.M)]


def read_bootstage(folder: Path) -> Tuple[Dict[str, float], Dict[str, float]]:
    """The marks and the sums of time in a copy of /proc/device-tree/bootstage: one folder per record with
    "name" and "mark" or "accum", a 32-bit big-endian count of microseconds."""
    marks: List[Tuple[int, str]] = []
    spent: Dict[str, float] = {}
    records = sorted(p for p in folder.iterdir() if p.is_dir()) if folder.is_dir() else []
    for rec in records:
        name = text_of(rec / "name").rstrip("\0\n") or rec.name
        for kind in ("mark", "accum"):
            try:
                raw = (rec / kind).read_bytes()
            except OSError:
                continue
            if len(raw) != 4:
                continue
            us = struct.unpack(">I", raw)[0]
            if kind == "mark":
                marks.append((us, name))
            else:
                spent[name] = us / 1e6
    out: Dict[str, float] = {}
    for us, name in sorted(marks):
        label, n = name, 1
        while label in out:
            n += 1
            label = "%s (%d)" % (name, n)
        out[label] = us / 1e6
    return out, spent


def read_clock(text: str) -> Optional[float]:
    """boot/clock: the counter, in seconds, at the moment the kernel's clock was 0."""
    values = dict(re.findall(r"^(counter|frequency|boottime_ns)=(\d+)$", text, re.M))
    if len(values) != 3 or int(values["frequency"]) == 0:
        return None
    zero = int(values["counter"]) / int(values["frequency"]) - int(values["boottime_ns"]) / 1e9
    return zero if zero >= 0 else None


def read_start(folder: Path) -> Start:
    dmesg = text_of(folder / "dmesg.txt")
    kernel = first_matches(stamped(dmesg, r"^(?:<\d+>)?\[\s*(\d+\.\d+)\] (.*)$"), DMESG)
    kernel.update(first_matches(stamped(text_of(folder / "log/session.log"), r"^(\d+\.\d+) (.*)$"), SESSION))
    kernel.update(first_matches(stamped(text_of(folder / "log/splash.log"), r"^(\d+\.\d+) (.*)$"), SPLASH))
    waits = CARD_WAITS.search(text_of(folder / "log/session.log"))
    nano = stamped(text_of(folder / "log/nano/nano.log"), r"^(\d+) (.*)$", 0.001)
    if nano:
        kernel["Nano: first line"] = nano[0][0]
    kernel.update(first_matches(nano, NANO))
    # The scripts' marks, whatever they are called: a file with one number, seconds of uptime.
    boot = folder / "boot"
    for f in sorted(boot.iterdir()) if boot.is_dir() else []:
        value = text_of(f).strip() if f.is_file() and f.name != "clock" else ""
        if NUMBER.fullmatch(value):
            kernel["mark: " + f.name] = float(value)
    loader, spent = read_bootstage(folder / "bootstage")
    return Start(folder.name, loader, spent, kernel, read_clock(text_of(boot / "clock")), len(TUNING.findall(dmesg)),
                 int(waits.group(1)) if waits else None)


def is_start(folder: Path) -> bool:
    return (folder / "dmesg.txt").is_file() or (folder / "boot").is_dir()


def folders(paths: List[str]) -> List[Path]:
    out: List[Path] = []
    for p in map(Path, paths):
        found = [p] if is_start(p) else sorted(
            (d for d in (p.iterdir() if p.is_dir() else []) if is_start(d)),
            key=lambda d: (len(d.name), d.name))
        if not found:
            raise ValueError("%s: no start's logs there" % p)
        out.extend(found)
    return out


def show(value: Optional[float]) -> str:
    return "-" if value is None else "%.3f" % value


def table(starts: List[Start]) -> str:
    columns = [s.rows() for s in starts]
    many = len(starts) > 1
    middle = {k: statistics.median([c[k] for c in columns if k in c]) for c in columns for k in c}
    head = ["", *(s.name for s in starts), *(["median"] if many else []), "step"]
    lines, before = [head], None
    for label in sorted(middle, key=lambda k: middle[k]):
        at = middle[label]
        lines.append([label, *(show(c.get(label)) for c in columns), *([show(at)] if many else []),
                      show(None if before is None else at - before)])
        before = at

    def extra(label: str, values: List[Optional[float]]) -> None:
        known = [v for v in values if v is not None]
        if known:
            lines.append([label, *map(show, values), *([show(statistics.median(known))] if many else []), ""])

    lines.append([])
    extra("loader, counter's start to start_kernel", [s.loader.get(KERNEL_START) for s in starts])
    extra("hidden kernel time", [s.hidden for s in starts])
    extra("kernel's clock to the first picture", [s.kernel.get(FIRST_PICTURE) for s in starts])
    for name in sorted({n for s in starts for n in s.spent}):
        extra("U-Boot spent in " + name, [s.spent.get(name) for s in starts])
    if any(s.tuning_failures for s in starts):
        lines.append(["SD card tuning failed (times)", *(str(s.tuning_failures) for s in starts)])

    if any(s.card_waits is not None for s in starts):
        lines.append(["Nano waited for the card before the menu (times)",
                      *("-" if s.card_waits is None else str(s.card_waits) for s in starts)])

    widths = [max(len(r[i]) for r in lines if len(r) > i) for i in range(len(head))]
    text = "\n".join("  ".join([r[0].ljust(widths[0]), *(v.rjust(w) for v, w in zip(r[1:], widths[1:]))]).rstrip()
                     if r else "" for r in lines)
    notes = []
    old = [s.name for s in starts if not s.loader]
    if old:
        notes.append("On the kernel's clock, without the loader (no bootstage/): " + ", ".join(old))
    guessed = [s.name for s in starts if s.loader and s.zero is None]
    if guessed:
        notes.append("No boot/clock, so the hidden kernel time is missing from every later row: " + ", ".join(guessed))
    if any(s.loader for s in starts):
        notes.append("The counter starts about 0.3 to 0.5 s after power-on.")
    return text + "\n" + "".join("\n" + n for n in notes) + ("\n" if notes else "")


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="One table of a start's times (see the head of this file).")
    ap.add_argument("folder", nargs="+", help="/storage/.bootlog/<n>, or a folder of them")
    args = ap.parse_args(argv)
    try:
        starts = [read_start(f) for f in folders(args.folder)]
    except ValueError as e:
        print("boot_times: %s" % e, file=sys.stderr)
        return 2
    if not any(s.rows() for s in starts):
        print("boot_times: no times in these folders", file=sys.stderr)
        return 2
    print(table(starts), end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
