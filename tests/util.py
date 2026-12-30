"""Shared helpers for the Thimsy build tests (standard library only).

THIMSY_TEST_MODE (set by tests/run.sh) picks the tests that run: "quick" (the default), "slow" or
"all". A test or class decorated with @slow runs in "slow" and "all"; every other test in "quick"
and "all".
"""

import atexit
import hashlib
import importlib.util
import os
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPTS = os.path.join(ROOT, "scripts")
MODS = os.path.join(ROOT, "mods")
TESTS = os.path.join(ROOT, "tests")
SHIMS = os.path.join(TESTS, "shims")
MODE = os.environ.get("THIMSY_TEST_MODE", "quick")
AOSP = os.path.expanduser(os.environ.get("AOSP", "~/gammaos-src"))
AOSP_HOST_BIN = os.path.join(AOSP, "out/host/linux-x86/bin")
# The real build cache: tests that need its downloads copy what they use and never write to it.
TEST_CACHE = os.environ.get("THIMSY_TEST_CACHE")


# {file: [tests that skipped without it]}, for vendor_file()'s line at the end of the run.
_ABSENT = {}


def slow(obj):
    obj.thimsy_slow = True
    return obj


class TestCase(unittest.TestCase):
    """A test case with the quick/slow selection and a scratch directory (self.tmp)."""

    def setUp(self):
        method = getattr(self, self._testMethodName)
        is_slow = getattr(method, "thimsy_slow", False) or getattr(type(self), "thimsy_slow", False)
        if is_slow and MODE not in ("slow", "all"):
            self.skipTest("slow test (tests/run.sh slow)")
        if not is_slow and MODE == "slow":
            self.skipTest("quick test")
        self.tmp = tempfile.mkdtemp(prefix="thimsy-test-")
        self.addCleanup(rmtree, self.tmp)

    def path(self, *parts):
        return os.path.join(self.tmp, *parts)

    def write(self, rel, data, mode=None):
        """Writes DATA (str or bytes) to self.tmp/REL, making its folders; returns the path."""
        p = self.path(rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data.encode() if isinstance(data, str) else data)
        if mode is not None:
            os.chmod(p, mode)
        return p

    def assertFails(self, proc, *needles):
        """PROC exited non-zero and its stderr (or stdout) says each of NEEDLES."""
        out = proc.stdout + proc.stderr
        self.assertNotEqual(proc.returncode, 0, f"expected a failure, got:\n{out}")
        for needle in needles:
            self.assertIn(needle, out)

    def assertOk(self, proc):
        self.assertEqual(proc.returncode, 0, f"exit {proc.returncode}:\n{proc.stdout}{proc.stderr}")
        return proc


def rmtree(path):
    """rm -rf, including folders a test left without permissions. Only PATH and what is under it get
    their mode changed, never the folder PATH is in (/tmp)."""
    top = os.path.abspath(path)

    def fix(func, p, _exc):
        parent = os.path.dirname(os.path.abspath(p))
        if parent == top or parent.startswith(top + os.sep):
            os.chmod(parent, 0o755)
        if not os.path.lexists(p):   # gone with a folder removed below
            return
        if os.path.isdir(p) and not os.path.islink(p):
            os.chmod(p, 0o755)
            # An unreadable folder: shutil could not list it, so its contents are still there.
            shutil.rmtree(p, onerror=fix if func is not os.rmdir else None)
        else:
            if os.name == "nt":   # Windows deletes no read-only file, and git's objects are read-only
                os.chmod(p, 0o600)
            func(p)
    if os.path.lexists(path):
        shutil.rmtree(path, onerror=fix)


def vendor_file(test, path):
    """PATH, a vendor module or image under out/. They are not in git, so a fresh clone and CI lack them:
    TEST is then skipped, and the run's last line names each missing file, so that a green run does not
    pass for a check of the real modules. With THIMSY_NEED_VENDOR_MODULES=1 TEST fails instead."""
    if os.path.isfile(path):
        return path
    rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
    if os.environ.get("THIMSY_NEED_VENDOR_MODULES") == "1":
        test.fail("THIMSY_NEED_VENDOR_MODULES=1, but there is no %s" % rel)
    if not _ABSENT:
        atexit.register(_say_absent)
    _ABSENT.setdefault(rel, []).append(test.id())
    test.skipTest("no %s" % rel)


def _say_absent():
    print("%sNOT CHECKED against the real vendor files, which are not in git: %d tests skipped (%s)" % (
        "::warning::" if os.environ.get("GITHUB_ACTIONS") == "true" else "", sum(map(len, _ABSENT.values())),
        ", ".join("%s: %d" % (rel, len(tests)) for rel, tests in sorted(_ABSENT.items()))), file=sys.stderr)


def load_script(name):
    """Imports scripts/NAME.py as a module, without running its main()."""
    spec = importlib.util.spec_from_file_location("thimsy_" + name, os.path.join(SCRIPTS, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# How long run() waits for a program it killed at its timeout to go.
KILL_WAIT = 30


class RunTimeout(subprocess.TimeoutExpired):
    """run()'s timeout: a subprocess.TimeoutExpired whose message also says what the kill found
    (NOTE). TimeoutExpired's own message names only the command and the timeout."""

    def __init__(self, cmd, timeout, note, output=None, stderr=None):
        super().__init__(cmd, timeout, output=output, stderr=stderr)
        self.note = note

    def __str__(self):
        return f"{super().__str__()}: {self.note}"


def _group_states(pgid):
    """{pid: state letter} of the processes in process group PGID (Linux /proc; {} elsewhere)."""
    states = {}
    try:
        names = os.listdir("/proc")
    except OSError:
        return states
    for name in names:
        if not name.isdigit():
            continue
        try:
            with open(f"/proc/{name}/stat", encoding="utf-8", errors="replace") as f:
                stat_line = f.read()
            # pid (comm) state ppid pgrp ...: comm can hold spaces and parentheses.
            fields = stat_line[stat_line.rindex(")") + 2:].split()
            if int(fields[2]) == pgid:
                states[int(name)] = fields[0]
        except (OSError, ValueError, IndexError):
            continue
    return states


def _kill_group(proc):
    """Kills PROC and every process it started that kept its process group (run() starts it in a
    session of its own), so no helper is left running with the output pipes open."""
    if hasattr(os, "killpg"):
        try:
            os.killpg(proc.pid, signal.SIGKILL)
            return
        except OSError:   # the group is gone already (or was never made)
            pass
    try:
        proc.kill()
    except OSError:
        pass


def android_rust_files():
    """The files and folders under rust/ that Android's build has a copy of (patch_series.sh), a folder as a file in it:
    what a stand-in for the repository needs before the scripts take its rust/ for whole."""
    names = re.search(r'(?m)^THIMSY_RUST_ANDROID="(.*)"$',
                      slurp(os.path.join(ROOT, "tools", "nano-tree", "patch_series.sh"), text=True)).group(1)
    return [name + "/lib.rs" if name.endswith("/src") else name for name in names.split()]


_NANO_RUST = []
# What a layer over Nano's Rust includes; nano_rust puts them beside the sources.
NANO_RUST_HEADERS = ("NanoFfi.h", "NanoFfiCall.h", "NanoFfiWire.h")


def nano_rust(work=None):
    """What a g++ line needs that has one of Nano's files whose code is Rust: the library, which rust/build.sh makes
    (its compiler is downloaded the first time) where the C++ suites have theirs, --gc-sections and the C libraries it
    calls (nano/NanoFfi.h). It goes after the sources. WORK: a folder that the sources were copied to, which gets the headers of it."""
    if work:
        for name in NANO_RUST_HEADERS:
            shutil.copyfile(os.path.join(ROOT, "nano", name), os.path.join(work, name))
    if not _NANO_RUST:
        if sys.platform != "linux" or os.uname().machine != "x86_64":
            raise unittest.SkipTest("Nano's Rust library is built on x86-64 Linux")
        key = run(["cksum"], input=ROOT).stdout.split()[0]
        out = os.path.join(os.path.expanduser("~"), ".cache", "thimsy", "rust-" + key)
        proc = run(["bash", os.path.join(ROOT, "rust", "build.sh"), "x86_64-unknown-linux-gnu", os.path.join(out, "lib"),
                    "libnano_ffi.a"], env={"THIMSY_RUST_TARGET_DIR": os.path.join(out, "target")}, timeout=900)
        if proc.returncode:
            raise AssertionError("rust/build.sh failed:\n" + proc.stderr)
        _NANO_RUST.append(os.path.join(out, "lib", "libnano_ffi.a"))
    libraries = [lib for lib, header in (("-lz", "zlib.h"), ("-lcrypto", "openssl/evp.h"))
                 if os.path.exists(os.path.join("/usr/include", header))]
    return [_NANO_RUST[0], "-Wl,--gc-sections", "-Wl,--as-needed", *libraries]


def run(cmd, env=None, cwd=None, input=None, timeout=120, path_prepend=()):
    """Runs CMD; returns the CompletedProcess with text stdout and stderr. Past TIMEOUT it is killed,
    with every process it started (its own session and process group), and RunTimeout (a
    subprocess.TimeoutExpired) raised, as subprocess.run does; but the wait for it to go is bounded
    (KILL_WAIT), so a program the kill can't end (stuck in the kernel, D state, as in a global sync()
    on a drive that never answers) fails its test instead of blocking the run. The message says
    which processes of it were in D state then, if any."""
    full_env = dict(os.environ)
    full_env.update(env or {})
    if path_prepend:
        full_env["PATH"] = os.pathsep.join(list(path_prepend) + [full_env.get("PATH", "")])
    proc = subprocess.Popen(cmd, env=full_env, cwd=cwd, stdin=subprocess.PIPE if input is not None else None,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace",
                            start_new_session=True)
    try:
        out, err = proc.communicate(input, timeout=timeout)
    except subprocess.TimeoutExpired:
        _kill_group(proc)
        try:
            out, err = proc.communicate(timeout=KILL_WAIT)
        except subprocess.TimeoutExpired:
            states = _group_states(proc.pid)
            stuck = sorted(pid for pid, state in states.items() if state == "D")
            if stuck:
                note = (f"still running {KILL_WAIT} s after it was killed (pid {proc.pid}): pid "
                        f"{', '.join(map(str, stuck))} in D state (stuck in the kernel); look before "
                        f"running more tests")
            else:
                left = ", ".join(f"{pid} ({state})" for pid, state in sorted(states.items())) or "none"
                note = (f"its output still open {KILL_WAIT} s after it (pid {proc.pid}) and its process "
                        f"group were killed, by a process outside the group (left in the group: {left}; "
                        f"none in D state)")
            raise RunTimeout(cmd, timeout, note) from None
        raise RunTimeout(cmd, timeout, f"killed with its process group (pid {proc.pid})",
                         output=out, stderr=err) from None
    except BaseException:   # interrupted: the program goes too, as with subprocess.run
        _kill_group(proc)
        raise
    return subprocess.CompletedProcess(cmd, proc.returncode, out, err)


def find_bash():
    """bash by its path, or None. On Windows only Git's own: the bare name, and the first bash on PATH outside
    Git Bash (System32's), start WSL. bin/bash.exe puts Git's grep, cp and the rest on PATH itself."""
    if os.name != "nt":
        return shutil.which("bash")
    for path in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe"):
        if os.path.isfile(path):
            return path
    return None


def run_script(name, *args, **kw):
    """Runs scripts/NAME.py with ARGS the way build.sh does (python3 -I)."""
    return run([sys.executable, "-I", os.path.join(SCRIPTS, name + ".py"), *map(str, args)], **kw)


def which(tool):
    """TOOL on PATH, or in the AOSP host build's bin folder; None when neither has it."""
    return shutil.which(tool) or shutil.which(tool, path=AOSP_HOST_BIN)


def need(testcase, *tools):
    """Skips TESTCASE unless every tool is found; returns a PATH prefix list for the ones found."""
    dirs = []
    for tool in tools:
        found = which(tool)
        if not found:
            testcase.skipTest(f"{tool} isn't on PATH or in {AOSP_HOST_BIN}")
        d = os.path.dirname(found)
        if d not in dirs:
            dirs.append(d)
    return dirs


def _javac_major(javac):
    """javac's major version (8 for "javac 1.8.0_x", 17 for "javac 17.0.x"); 0 when unknown."""
    try:
        proc = subprocess.run([javac, "-version"], capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return 0
    words = (proc.stdout + proc.stderr).split()
    if "javac" not in words or words.index("javac") + 1 >= len(words):
        return 0
    parts = words[words.index("javac") + 1].split(".")
    try:
        major = int(parts[0])
        return int(parts[1]) if major == 1 and len(parts) > 1 else major
    except ValueError:
        return 0


def java_tools():
    """(javac, java) for Java 11 or later: the PATH's, JAVA_HOME's, or the AOSP tree's prebuilt
    JDK (AOSP, or /aosp/gammaos in the thimsy-aosp distro), so a Java check runs where no JDK is
    installed; an older JDK is passed over; (None, None) when none has both. With THIMSY_NEED_JAVA=1
    (GitHub) that fails instead: a skip would leave every Java check unrun and the run green."""
    dirs = []
    if shutil.which("javac") and shutil.which("java"):
        dirs.append(os.path.dirname(shutil.which("javac")))
    if os.environ.get("JAVA_HOME"):
        dirs.append(os.path.join(os.environ["JAVA_HOME"], "bin"))
    for top in (AOSP, "/aosp/gammaos"):
        for jdk in ("jdk17", "jdk21"):
            dirs.append(os.path.join(top, "prebuilts", "jdk", jdk, "linux-x86", "bin"))
    for d in dirs:
        javac, java = os.path.join(d, "javac"), os.path.join(d, "java")
        if os.path.isfile(javac) and os.path.isfile(java) and _javac_major(javac) >= 11:
            return javac, java
    if os.environ.get("THIMSY_NEED_JAVA") == "1":
        raise AssertionError("THIMSY_NEED_JAVA=1, but no JDK 11 or later on PATH, in JAVA_HOME or in "
                             "the AOSP tree's prebuilts")
    return None, None


_userns = None


def have_userns():
    global _userns
    if _userns is None:
        try:
            _userns = subprocess.run(["unshare", "-Ur", "true"], capture_output=True).returncode == 0
        except OSError:
            _userns = False
    return _userns


def need_userns(testcase, *tools):
    """Skips TESTCASE without user namespaces or one of TOOLS. With THIMSY_NEED_USERNS=1 (GitHub's quick
    tests) it fails instead: there a skip would leave the mods and the first-boot hooks unchecked."""
    missing = [t for t in tools if not which(t)]
    why = "no user namespaces (unshare -Ur)" if not have_userns() else "no " + ", ".join(missing) if missing else ""
    if why and os.environ.get("THIMSY_NEED_USERNS") == "1":
        testcase.fail("THIMSY_NEED_USERNS=1, but " + why)
    if why:
        testcase.skipTest(why)


def shim_dir(parent, *names, extra=None):
    """A folder in PARENT holding the named shims from tests/shims (and EXTRA {name: script})."""
    d = os.path.join(parent, "shims")
    os.makedirs(d, exist_ok=True)
    for name in names:
        os.symlink(os.path.join(SHIMS, name), os.path.join(d, name))
    for name, text in (extra or {}).items():
        p = os.path.join(d, name)
        with open(p, "w") as f:
            f.write(text)
        os.chmod(p, 0o755)
    return d


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def manifest(top):
    """{relative path: (kind, sha256 or link target, mode)} for everything under TOP."""
    out = {}
    for dirpath, dirnames, filenames in os.walk(top):
        for name in sorted(dirnames + filenames):
            p = os.path.join(dirpath, name)
            rel = os.path.relpath(p, top)
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                out[rel] = ("link", os.readlink(p), 0)
            elif stat.S_ISDIR(st.st_mode):
                out[rel] = ("dir", "", stat.S_IMODE(st.st_mode))
            else:
                out[rel] = ("file", sha256_file(p), stat.S_IMODE(st.st_mode))
    return out


def manifest_diff(a, b):
    """Readable differences between two manifests."""
    lines = []
    for rel in sorted(set(a) | set(b)):
        if a.get(rel) != b.get(rel):
            lines.append(f"{rel}: {a.get(rel)} -> {b.get(rel)}")
    return "\n".join(lines)


def slurp(path, text=False):
    """The contents of PATH (bytes, or str decoded as UTF-8 with TEXT, whatever the locale's
    encoding: Windows' cp1252 can't read the build's files)."""
    if not text:
        with open(path, "rb") as f:
            return f.read()
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


_THIMSY_PATCH = None
_THIMSY_PATCH_TEXT = None


def thimsy_patch(text=False):
    """The logical Thimsy patch's bytes (the patches/thimsy/ series
    concatenated, or the old single file on nano-144), cached; str decoded
    as UTF-8 with TEXT, like slurp."""
    global _THIMSY_PATCH, _THIMSY_PATCH_TEXT
    if _THIMSY_PATCH is None:
        tool_dir = os.path.join(ROOT, "tools", "nano-tree")
        if tool_dir not in sys.path:
            sys.path.insert(0, tool_dir)
        from nanotree.series import read_series_dir
        _THIMSY_PATCH = read_series_dir(os.path.join(ROOT, "patches", "thimsy"))
        if _THIMSY_PATCH is None:
            raise AssertionError("no Thimsy patch under patches/thimsy/")
    if not text:
        return _THIMSY_PATCH
    if _THIMSY_PATCH_TEXT is None:   # 32 MB: decoded once, not for each test that reads it
        _THIMSY_PATCH_TEXT = _THIMSY_PATCH.decode("utf-8")
    return _THIMSY_PATCH_TEXT


def thimsy_patch_file(directory):
    """The logical Thimsy patch written as one file in DIRECTORY (for tools
    that take a patch path, e.g. git apply); returns its path."""
    path = os.path.join(directory, "thimsy.patch")
    with open(path, "wb") as f:
        f.write(thimsy_patch())
    return path
