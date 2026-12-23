#!/usr/bin/env python3
"""Start and frame times of two builds of nano-headless on one machine, in turns (AL-05): the old and the new
build alternate, so what else the machine does falls on both.

  python3 -m tests.e2e.nano_times old=<nano-headless> new=<nano-headless> [--rounds 15] [--seconds 6]

Each round starts Nano in its jail on the XMB home, takes the time from its first line to its first frame,
then counts the frames it draws and the processor time of all its threads. Nano's own loop keeps to 60 frames
a second, so the frame time shows only a frame that comes late; the processor time is what a frame costs. The
GL is the stub, so this is Nano's own work, which is what a change to Nano can change.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import shutil
import statistics
import sys
import tempfile
import time

from tests.e2e import nano_scenario

BOOT = {"boot": {"props": {"persist.gammaos.nano.ndstheme": "0", "persist.gammaos.nano.grab_input": "1"},
                 "display": {"width": 1280, "height": 720, "refresh_hz": 60, "pace": False}}}


def cpu_seconds(pid):
    """What the threads have run, from the scheduler: in nanoseconds, where /proc/<pid>/stat has steps of 10 ms."""
    total = 0
    for task in glob.glob("/proc/%d/task/*/schedstat" % pid):
        try:
            with open(task, encoding="ascii") as f:
                total += int(f.read().split()[0])
        except (FileNotFoundError, ProcessLookupError):   # a thread that has just ended
            pass
    return total / 1e9


def measure(binary, seconds, work):
    run = nano_scenario.HeadlessRun(binary, nano_scenario.parse(json.dumps(BOOT), "times"), work,
                                    assets=os.environ.get("THIMSY_NANO_ASSETS") or None)
    run.prepare()
    try:
        run.start()
        run.wait_for(lambda: run.presents() >= 1, 60000, "the first frame")
        events = run.events.since_start()
        first = next(e for e in events if e.get("ev") == "present")["t_ms"] - events[0]["t_ms"]
        time.sleep(4)   # the start's own work is over
        pid = run.jail.descendants(run.proc.pid)[-1]
        run.events.poll()
        a, frames_a, cpu_a = time.monotonic(), run.presents(), cpu_seconds(pid)
        time.sleep(seconds)
        run.events.poll()
        b, frames_b, cpu_b = time.monotonic(), run.presents(), cpu_seconds(pid)
        draws = [e.get("draws", 0) for e in run.events.since_start() if e.get("ev") == "present"][-50:]
        frames = frames_b - frames_a
        if frames < 50:
            raise SystemExit("%s drew only %d frames" % (binary, frames))
        return {"start_ms": first, "frame_us": (b - a) / frames * 1e6, "cpu_us": (cpu_b - cpu_a) / frames * 1e6,
                "draws": (draws[-1] - draws[0]) / (len(draws) - 1)}
    finally:
        run.stop()


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("builds", nargs=2, metavar="name=binary")
    ap.add_argument("--rounds", type=int, default=15)
    ap.add_argument("--seconds", type=float, default=6)
    ap.add_argument("--limit", type=float, default=5.0, help="how many per cent slower fails")
    args = ap.parse_args(argv)
    builds = [b.split("=", 1) for b in args.builds]
    got = {name: [] for name, _ in builds}
    work = tempfile.mkdtemp(prefix="nano-times-")
    try:
        for i in range(args.rounds):
            for name, binary in (builds if i % 2 == 0 else builds[::-1]):
                m = measure(binary, args.seconds, os.path.join(work, "%s-%d" % (name, i)))
                got[name].append(m)
                print("%2d %-4s start %5d ms, frame %7.1f us, processor %7.1f us, %.1f draws"
                      % (i + 1, name, m["start_ms"], m["frame_us"], m["cpu_us"], m["draws"]), flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    slower = []
    print("\n%-22s %12s %12s %9s   spread (old, new)" % ("median", builds[0][0], builds[1][0], "change"))
    for key, title in (("start_ms", "start, ms"), ("frame_us", "a frame, us"), ("cpu_us", "processor, us"),
                       ("draws", "draws in a frame")):
        old, new = ([m[key] for m in got[name]] for name, _ in builds)
        a, b = statistics.median(old), statistics.median(new)
        change = (b - a) / a * 100 if a else 0.0
        q = [statistics.quantiles(v, n=4) for v in (old, new)]
        print("%-22s %12.1f %12.1f %+8.2f%%   %.1f-%.1f, %.1f-%.1f" % (title, a, b, change, q[0][0], q[0][2], q[1][0], q[1][2]))
        if change > args.limit:
            slower.append(title)
    if slower:
        print("slower by more than %.0f %%: %s" % (args.limit, ", ".join(slower)), file=sys.stderr)
    return 1 if slower else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
