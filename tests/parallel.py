"""Runs a folder's unittest files in several processes at once, for tests/run.sh with THIMSY_TEST_JOBS.

  python3 [options] tests/parallel.py JOBS START TOP [unittest options, such as -v or -k NAME]

The same tests as `python3 [options] -m unittest discover -s START -t TOP [unittest options]`: each
test*.py runs whole, in a process of its own with the interpreter's options passed on, so its tests keep
their order and share nothing with another file's. It also counts what one discover over the whole folder
finds, and fails when the files together ran another number of tests: none can be lost here unseen.
"""
from __future__ import annotations

import concurrent.futures
import os
import re
import subprocess
import sys
import threading
import time
import unittest

RAN = re.compile(r"^Ran (\d+) tests? in ", re.M)
SKIPPED = re.compile(r"^(?:OK|FAILED) \(.*?skipped=(\d+)", re.M)

# The files that take longest, first, so that none is left running alone at the end. Only an order: a file
# missing here, or a name here without a file, changes nothing else.
FIRST = ()


def files(start: str) -> list[str]:
    found = []
    for folder, dirs, names in os.walk(start):
        # As discover: a folder below the start is searched when it is a package.
        dirs[:] = sorted(d for d in dirs if os.path.isfile(os.path.join(folder, d, "__init__.py")))
        found += [os.path.join(folder, n) for n in sorted(names) if n.startswith("test") and n.endswith(".py")]
    rank = {name: i for i, name in enumerate(FIRST)}
    return sorted(found, key=lambda p: rank.get(os.path.basename(p), len(rank)))


def interpreter() -> list[str]:
    """This interpreter with the options it was started with (-I, -B, -W ...)."""
    argv = getattr(sys, "orig_argv", [sys.executable, "-I"])
    options = []
    for arg in argv[1:]:
        if arg.endswith("parallel.py"):
            break
        options.append(arg)
    return [sys.executable, *options]


def patterns(options: list[str]) -> list[str] | None:
    """The -k options, as unittest reads them."""
    names = []
    for i, arg in enumerate(options):
        if arg == "-k":
            names += options[i + 1:i + 2]
        elif arg.startswith("-k"):
            names.append(arg[2:])
    return [n if "*" in n else "*%s*" % n for n in names] or None


def count(start: str, top: str, options: list[str]) -> int:
    loader = unittest.TestLoader()
    loader.testNamePatterns = patterns(options)
    return loader.discover(start, top_level_dir=top).countTestCases()


def main(argv: list[str]) -> int:
    jobs, start, top, options = int(argv[0]), argv[1], argv[2], argv[3:]
    python, lock, began = interpreter(), threading.Lock(), time.monotonic()
    ran = skipped = 0
    bad: list[str] = []

    def run(path: str) -> None:
        nonlocal ran, skipped
        t0 = time.monotonic()
        proc = subprocess.run([*python, "-m", "unittest", "discover", "-s", os.path.dirname(path), "-t", top,
                               "-p", os.path.basename(path), *options],
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = proc.stdout.decode("utf-8", "replace")
        n = RAN.findall(out)
        s = SKIPPED.findall(out)
        # From Python 3.12 a file with nothing to run (a -k that names none of its tests) ends with 5.
        ok = bool(n) and (proc.returncode == 0 or (proc.returncode == 5 and n[-1] == "0"))
        with lock:
            print("== %s (%.1f s)" % (os.path.relpath(path, top).replace(os.sep, "/"), time.monotonic() - t0))
            print(out.rstrip("\n"), flush=True)
            ran += int(n[-1]) if n else 0
            skipped += int(s[-1]) if s else 0
            if not ok:
                bad.append(os.path.basename(path))

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for done in [pool.submit(run, path) for path in files(start)]:
            done.result()
    print("-" * 70)
    print("%s: ran %d tests in %.0f s, %d at once (skipped=%d)" % (start, ran, time.monotonic() - began, jobs, skipped))
    want = count(start, top, options)
    if ran != want:
        bad.append("(ran %d tests, but the folder has %d)" % (ran, want))
    if bad or not ran:
        print("%s: FAILED: %s" % (start, " ".join(sorted(bad)) or "no tests"), flush=True)
        return 1
    print("%s: OK" % start, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
