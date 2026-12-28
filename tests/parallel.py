"""Runs a folder's unittest files in several processes at once, for tests/run.sh with THIMSY_TEST_JOBS.

  python3 [options] tests/parallel.py JOBS START TOP [unittest options, such as -v or -k NAME]

The same tests as `python3 [options] -m unittest discover -s START -t TOP [unittest options]`: each
test*.py runs in a process of its own with the interpreter's options passed on, so its tests keep their
order and share nothing with another file's. The few files that would hold a run up run in several (SPLIT).
It also counts what one discover over the whole folder finds, and fails when the processes together ran
another number of tests: none can be lost here unseen.

THIMSY_IMAGE=android or linux leaves out the files that tests/images.txt gives to the other image alone.
THIMSY_TEST_PART=nano-units runs only the files of NANO_UNITS, and rest all others (GitHub's two jobs).
THIMSY_NEED_ALL=1 (an image's whole tests: tests/image.sh, GitHub) fails where a test was skipped for a reason
that tests/skips.txt does not have: a tool or library that is missing must not pass for a test that ran.
"""
from __future__ import annotations

import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
import unittest

RAN = re.compile(r"^Ran (\d+) tests? in ", re.M)
SKIPPED = re.compile(r"^(?:OK|FAILED) \(.*?skipped=(\d+)", re.M)

# The files that take longest, run first so that none is left alone at the end, and in how many processes: of
# n, the first has the tests 1, n + 1, 2n + 1 ... of the file. Only the time depends on this list: a file missing
# here, or a name here without a file, changes nothing else.
SPLIT = {
    "test_nano_units.py": 8,         # builds and runs some 80 of Nano's test programs, unless it reads cxx's results
    "test_nano_host.py": 1,          # make check-unit-0
    "test_nano_rescue.py": 4,        # 23 programs
    "test_nano_tree.py": 4,
    "test_gammapad.py": 3,
    "test_thimsy_pixel_grid.py": 2,
    "test_dolphin_replace.py": 2,
    "test_build_guard.py": 3,
}

# The files that read what Nano's unit programs printed in tests/run.sh cxx (THIMSY_NANO_UNIT_LOGS,
# tests/unit/test_nano_units.py), where it ran before them, and build those programs themselves elsewhere.
NANO_UNITS = {"test_nano_units.py", "test_nano_rescue.py", "test_dolphin_wii.py", "test_ds_layouts.py",
              "test_sysinfo.py", "test_trigger_pins.py", "test_screen_timeout.py",
              "test_padmerge56_fix_nanoslots.py", "test_padmerge56_fix_nanomenus.py"}

HERE = os.path.dirname(os.path.abspath(__file__))
IMAGES = ("android", "linux")
SKIP = re.compile(r"^skipped: (\S+): (.*)$", re.M)   # Result's lines


def images() -> dict[str, str]:
    """tests/images.txt: what (a file, a folder with its last /, suite:NAME or program:NAME) -> android,
    linux or shared. What it does not name is shared."""
    found: dict[str, str] = {}
    with open(os.path.join(HERE, "images.txt"), encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            words = line.split("#", 1)[0].split()
            if not words:
                continue
            if len(words) < 2 or words[0] not in (*IMAGES, "shared") or words[1] in found:
                raise ValueError("tests/images.txt:%d: %s" % (number, line.strip()))
            found[words[1]] = words[0]
    return found


def image_of(path: str, table: dict[str, str]) -> str:
    """The image a test file is for: its own line's, else that of the nearest folder with one, else shared."""
    rel = os.path.relpath(os.path.abspath(path), os.path.dirname(HERE)).replace(os.sep, "/")
    while rel not in table and "/" in rel.rstrip("/"):
        rel = rel.rstrip("/").rsplit("/", 1)[0] + "/"
    return table.get(rel, "shared")


def wanted(found: list[str]) -> list[str]:
    """Those of the files FOUND that THIMSY_IMAGE and THIMSY_TEST_PART ask for."""
    image, part = os.environ.get("THIMSY_IMAGE") or "both", os.environ.get("THIMSY_TEST_PART") or "all"
    if image not in (*IMAGES, "both") or part not in ("nano-units", "rest", "all"):
        raise SystemExit("tests/parallel.py: THIMSY_IMAGE=%s THIMSY_TEST_PART=%s: no such image or part" % (image, part))
    if image != "both":
        table = images()
        found = [p for p in found if image_of(p, table) in (image, "shared")]
    if part != "all":
        found = [p for p in found if (os.path.basename(p) in NANO_UNITS) == (part == "nano-units")]
    return found


def allowed_skips() -> list[re.Pattern[str]]:
    """tests/skips.txt: the reasons for which a test may be skipped, each a regular expression for its start."""
    with open(os.path.join(HERE, "skips.txt"), encoding="utf-8") as f:
        return [re.compile(line) for line in f.read().splitlines() if line.strip() and not line.startswith("#")]


def files(start: str) -> list[str]:
    found = []
    for folder, dirs, names in os.walk(start):
        # As discover: a folder below the start is searched when it is a package.
        dirs[:] = sorted(d for d in dirs if os.path.isfile(os.path.join(folder, d, "__init__.py")))
        found += [os.path.join(folder, n) for n in sorted(names) if n.startswith("test") and n.endswith(".py")]
    rank = {name: i for i, name in enumerate(SPLIT)}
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


class PartLoader(unittest.TestLoader):
    """Finds every nth test from the PARTth on."""

    def __init__(self, part: int, of: int) -> None:
        super().__init__()
        self.part, self.of = part, of

    def discover(self, *args, **kwargs):
        def tests(suite):
            for t in suite:
                yield from tests(t) if isinstance(t, unittest.TestSuite) else (t,)
        return self.suiteClass(list(tests(super().discover(*args, **kwargs)))[self.part::self.of])


class Result(unittest.TextTestResult):
    """Names every skipped test and its reason, a line each, after the dots."""

    def stopTestRun(self) -> None:
        super().stopTestRun()
        for test, reason in self.skipped:
            self.stream.write("\nskipped: %s: %s" % (test.id().replace(" ", ""), " ".join(reason.split())))
        self.stream.write("\n")


class Runner(unittest.TextTestRunner):
    resultclass = Result


def count(start: str, top: str, options: list[str], leave_out: list[str]) -> int:
    """How many tests one discover finds, less those of the files to LEAVE_OUT."""
    def found(folder: str, pattern: str) -> int:
        loader = unittest.TestLoader()
        loader.testNamePatterns = patterns(options)
        return loader.discover(folder, pattern, top).countTestCases()
    return found(start, "test*.py") - sum(found(os.path.dirname(p), os.path.basename(p)) for p in leave_out)


def main(argv: list[str]) -> int:
    if argv[0] == "--part":   # one process of a SPLIT file's: --part PART OF [unittest discover's options]
        unittest.main(module=None, argv=["python3 -m unittest", "discover", *argv[3:]],
                      testLoader=PartLoader(int(argv[1]), int(argv[2])), testRunner=Runner)
    jobs, start, top, options = int(argv[0]), argv[1], argv[2], argv[3:]
    python, lock, began = interpreter(), threading.Lock(), time.monotonic()
    ran = skipped = 0
    bad: list[str] = []
    allowed = allowed_skips() if os.environ.get("THIMSY_NEED_ALL") == "1" else None
    missing: list[str] = []
    every = files(start)
    chosen = wanted(every)

    def run(path: str, part: int, of: int) -> None:
        nonlocal ran, skipped
        t0 = time.monotonic()
        how = ["-m", "unittest", "discover"] if of == 1 and allowed is None else [os.path.abspath(__file__), "--part", str(part), str(of)]
        proc = subprocess.run([*python, *how, "-s", os.path.dirname(path), "-t", top,
                               "-p", os.path.basename(path), *options],
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = proc.stdout.decode("utf-8", "replace")
        n = RAN.findall(out)
        s = SKIPPED.findall(out)
        # From Python 3.12 a file with nothing to run (a -k that names none of its tests) ends with 5.
        ok = bool(n) and (proc.returncode == 0 or (proc.returncode == 5 and n[-1] == "0"))
        with lock:
            print("== %s%s (%.1f s)" % (os.path.relpath(path, top).replace(os.sep, "/"),
                                        "" if of == 1 else ", part %d of %d" % (part + 1, of), time.monotonic() - t0))
            print(out.rstrip("\n"), flush=True)
            ran += int(n[-1]) if n else 0
            skipped += int(s[-1]) if s else 0
            if allowed is not None:
                missing.extend("%s: %s" % why for why in SKIP.findall(out) if not any(a.match(why[1]) for a in allowed))
            if not ok:
                bad.append(os.path.basename(path))

    # The files' processes share the C++ objects they build (tests/unit/test_nano_units.py): one process
    # running every file makes each of them once.
    with tempfile.TemporaryDirectory(prefix="thimsy-test-objects-") as objects:
        os.environ["THIMSY_TEST_OBJECTS"] = objects
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            work = [(path, part, of) for path in chosen for of in [SPLIT.get(os.path.basename(path), 1)]
                    for part in range(of)]
            for done in [pool.submit(run, *w) for w in work]:
                done.result()
    print("-" * 70)
    print("%s: ran %d tests in %.0f s, %d at once (skipped=%d)" % (start, ran, time.monotonic() - began, jobs, skipped))
    leave_out = [p for p in every if p not in chosen]
    if leave_out:
        print("%s: left out %d of %d files (THIMSY_IMAGE=%s THIMSY_TEST_PART=%s): %s" % (
            start, len(leave_out), len(every), os.environ.get("THIMSY_IMAGE", ""), os.environ.get("THIMSY_TEST_PART", ""),
            " ".join(sorted(os.path.basename(p) for p in leave_out))))
    if missing:
        bad.append("(%d skipped for want of something)" % len(missing))
        print("%s: skipped, though every test is to run here (tests/skips.txt has the reasons that are allowed):" % start)
        for line in sorted(missing):
            print("  " + line)
    want = count(start, top, options, leave_out)
    if ran != want:
        bad.append("(ran %d tests, but the folder has %d)" % (ran, want))
    if bad or not ran:
        print("%s: FAILED: %s" % (start, " ".join(sorted(bad)) or "no tests"), flush=True)
        return 1
    print("%s: OK" % start, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
