# SPDX-License-Identifier: MIT
"""The QEMU boot test (IMPLEMENTATION E.9; decision I8). Written, not run.

Boots a built qemu-aarch64-virt card with board/qemu-aarch64-virt/run-qemu.sh
and follows the serial console:
  1. waits (600 s under TCG) for "thimsy: rcS done", "thimsy-session: nano
     started" and "nano: first frame";
  2. sends Enter through QMP send-key, which thimsy-padd maps to BTN_SOUTH
     through qemu-virt.json's pad section, and waits for Nano's line for the
     opened menu;
  3. logs in on the serial getty (dev images) and, last, powers off through
     thimsy-prop (sys.powerctl), and waits for QEMU to exit;
  4. starts root_orders_probe.sh as a standalone emulator and as an app
     (ROOT-ORDERS): what a launch must not reach is refused, what it needs
     works;
  5. prints the boot clock's timeline (/run/thimsy/boot/*, uptime seconds).

It runs only when THIMSY_QEMU=1, with the card and kernel of a built
thimsy_qemu_aarch64_hw (THIMSY_QEMU_IMAGES, default
<repo>/work/linux/images/thimsy_qemu_aarch64_hw), qemu-system-aarch64 on
PATH and Unix sockets (not Windows). Otherwise it is skipped. Markers that
Nano does not print yet are environment variables (guesses until Phase 2b's
instrumentation lands): THIMSY_QEMU_SESSION_MARKER, THIMSY_QEMU_FRAME_MARKER,
THIMSY_QEMU_MENU_MARKER. THIMSY_QEMU_TIMEOUT overrides the 600 s.

The run-qemu.sh checks below need only a POSIX shell and always run.

    THIMSY_QEMU=1 python3 -m unittest discover -s tests -t . -p test_qemu_boot.py
"""
from __future__ import annotations

import base64
import json
import os
import queue
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from typing import Dict, List, Optional

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402

SHELLS = check_rcs.find_shells()
SH: Optional[List[str]] = SHELLS[0] if SHELLS else None
PROBE = HERE / "root_orders_probe.sh"
RUN_QEMU = LINUX / "board/qemu-aarch64-virt/run-qemu.sh"
IMAGES = Path(os.environ.get("THIMSY_QEMU_IMAGES",
                             str(REPO / "work/linux/images/thimsy_qemu_aarch64_hw")))
TIMEOUT = float(os.environ.get("THIMSY_QEMU_TIMEOUT", "600"))
MARKERS = [
    "thimsy: rcS done",
    os.environ.get("THIMSY_QEMU_SESSION_MARKER", "thimsy-session: nano started"),
    os.environ.get("THIMSY_QEMU_FRAME_MARKER", "nano: first frame"),
]
MENU_MARKER = os.environ.get("THIMSY_QEMU_MENU_MARKER", "nano: menu opened")  # (guess)
E9_APPEND = "root=/dev/vda3 rootfstype=erofs ro gpt init=/init console=ttyAMA0"


def probe_expectations() -> Dict[str, str]:
    """{check: what a launch must report}, from root_orders_probe.sh's own lines."""
    want: Dict[str, str] = {}
    for m in re.finditer(r"(?m)^(must|must_not) (\S+) ", PROBE.read_text(encoding="utf-8")):
        assert m.group(2) not in want, m.group(2)
        want[m.group(2)] = "works" if m.group(1) == "must" else "refused"
    return want


# The probe has ended. The console echoes what is typed at it (ash's line editing does, whatever stty
# says), so this is never typed as it is printed: probe_commands spells it with quotes in it.
PROBE_OVER = "probe-over"
# What thimsy-session writes to its log once it holds a launch for Nano (modules/Launch.cpp).
HOLD_LINE = "asked for; waiting for Nano to exit"


def probe_commands(kind: str) -> List[str]:
    """What is typed at the console to run root_orders_probe.sh as a launch of this kind, line by
    line: a console takes only so much at once. Nano is told to exit as soon as the session holds
    the launch, as Nano does by itself after its own request."""
    script, out = "/storage/ports/probe.sh", "/storage/ports/probe.%s.out" % kind
    name = "probe-" + kind
    spec = {"definition": name, "argv": ["/bin/sh", script, out], "hook": "none", "cwd": "/storage/ports"}
    lines = ["rm -f %s %s; mkdir -p /storage/.config/thimsy/emulators" % (script, out)]
    lines += ["echo %s >>/run/probe.b64" % part
              for part in base64.encodebytes(PROBE.read_bytes()).decode("ascii").split()]
    lines += [
        "base64 -d /run/probe.b64 >%s; rm -f /run/probe.b64" % script,
        "echo '%s' >/storage/.config/thimsy/emulators/%s.json" % (json.dumps({"kind": kind}), name),
        "echo '%s' >/run/thimsy/launch.json" % json.dumps(spec),
        "thimsy-prop set sys.thimsy.session.request 9%d:launch" % len(kind),
        "for i in $(seq 40); do grep -q 'launch of %s .*%s' /run/thimsy/log/session.log && break; sleep 0.1; done; "
        "kill $(cat /run/thimsy/nano.pid)" % (name, HOLD_LINE),
        "for i in $(seq 120); do grep -qx end %s 2>/dev/null && break; sleep 1; done; "
        "sed 's/^/probe-line /' %s; echo %s\"%s\"" % (out, out, PROBE_OVER[:6], PROBE_OVER[6:]),
    ]
    return lines


def _skip_reason() -> Optional[str]:
    if os.environ.get("THIMSY_QEMU") != "1":
        return "THIMSY_QEMU=1 is not set (E.9: written, not run)"
    if SH is None:
        return "no POSIX shell"
    if not hasattr(socket, "AF_UNIX") or os.name == "nt":
        return "QMP over a Unix socket needs Linux"
    if shutil.which(os.environ.get("QEMU", "qemu-system-aarch64")) is None:
        return "qemu-system-aarch64 is not on PATH"
    for f in ("Image", "thimsy-qemu-virt.img"):
        if not (IMAGES / f).is_file():
            return "no built card: %s is missing" % (IMAGES / f)
    return None


class Serial:
    """QEMU's stdout (the serial console), read on a thread, line by line."""

    def __init__(self, proc: "subprocess.Popen[bytes]") -> None:
        self.proc = proc
        self.lines: "queue.Queue[str]" = queue.Queue()
        self.seen: List[str] = []
        self.t0 = time.monotonic()
        t = threading.Thread(target=self._pump, daemon=True)
        t.start()

    def _pump(self) -> None:
        assert self.proc.stdout is not None
        buf = b""
        while True:
            ch = self.proc.stdout.read(1)
            if not ch:
                break
            buf += ch
            if ch == b"\n" or buf.endswith(b"login: "):
                line = buf.decode("utf-8", "replace").rstrip("\r\n")
                sys.stdout.write("[%7.2f] %s\n" % (time.monotonic() - self.t0, line))
                self.lines.put(line)
                buf = b""

    def wait_for(self, needle: str, timeout: float) -> str:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                line = self.lines.get(timeout=1)
            except queue.Empty:
                if self.proc.poll() is not None:
                    raise AssertionError("QEMU exited (%s) before %r" % (self.proc.returncode, needle))
                continue
            self.seen.append(line)
            if needle in line:
                return line
        raise AssertionError("no %r within %.0f s" % (needle, timeout))

    def send(self, text: str) -> None:
        assert self.proc.stdin is not None
        self.proc.stdin.write(text.encode())
        self.proc.stdin.flush()


class Qmp:
    def __init__(self, path: str, timeout: float = 30) -> None:
        end = time.monotonic() + timeout
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)  # type: ignore[attr-defined]
                self.sock.connect(path)
                break
            except OSError:
                if time.monotonic() > end:
                    raise
                time.sleep(0.2)
        self.f = self.sock.makefile("rwb")
        json.loads(self.f.readline())          # the greeting
        self.cmd("qmp_capabilities")

    def cmd(self, name: str, **args: object) -> dict:
        msg = {"execute": name}
        if args:
            msg["arguments"] = args  # type: ignore[assignment]
        self.f.write((json.dumps(msg) + "\n").encode())
        self.f.flush()
        while True:
            reply = json.loads(self.f.readline())
            if "return" in reply or "error" in reply:
                if "error" in reply:
                    raise AssertionError("QMP %s: %s" % (name, reply["error"]))
                return reply["return"]

    def close(self) -> None:
        self.sock.close()


@unittest.skipIf(_skip_reason() is not None, _skip_reason() or "")
class QemuBootTest(unittest.TestCase):
    def probe_launch(self, serial: Serial, kind: str) -> None:
        """root_orders_probe.sh as a launch of this kind, through thimsy-session as any."""
        before = len(serial.seen)
        for line in probe_commands(kind):
            serial.send(line + "\n")
            time.sleep(0.02)
        serial.wait_for(PROBE_OVER, 180)
        got = {}
        for line in serial.seen:
            m = re.match(r"probe-line (works|BROKEN|refused|REACHED) (\S+)$", line)
            if m:
                got[m.group(2)] = m.group(1)
        self.assertEqual(got, probe_expectations(), kind)
        nano_back = any(MARKERS[2] in line for line in serial.seen[before:])   # it may have been quicker
        serial.seen = [line for line in serial.seen if not line.startswith("probe-line ")]
        serial.send("rm -f /storage/ports/probe.* /storage/.config/thimsy/emulators/probe-%s.json\n" % kind)
        if not nano_back:
            serial.wait_for(MARKERS[2], 120)   # the launch over, Nano is back

    def test_boot_menu_poweroff(self) -> None:
        assert SH is not None
        work = Path(tempfile.mkdtemp(prefix="thimsy-qemu-"))
        qmp_path = str(work / "qmp.sock")
        proc = subprocess.Popen(
            SH + [RUN_QEMU.as_posix(), "--images", str(IMAGES), "--work", str(work / "card.img"),
                  "--qmp", qmp_path],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        serial = Serial(proc)
        qmp: Optional[Qmp] = None
        try:
            for m in MARKERS:
                serial.wait_for(m, TIMEOUT)
            qmp = Qmp(qmp_path)
            qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ret"}])
            serial.wait_for(MENU_MARKER, 120)
            # The dev image's serial getty (dev.fragment): root, no password.
            serial.send("\n")
            serial.wait_for("login:", 60)
            serial.send("root\n")
            time.sleep(2)
            serial.send("cat /run/thimsy/boot/* >/dev/null 2>&1; "
                        "for f in /run/thimsy/boot/*; do echo \"bootclock ${f##*/} $(cat $f)\"; done\n")
            serial.wait_for("bootclock", 60)
            for kind in ("standalone", "app"):
                self.probe_launch(serial, kind)
            serial.send("thimsy-prop set sys.powerctl shutdown\n")
            proc.wait(timeout=120)
            self.assertEqual(proc.returncode, 0)
            print("boot clock:")
            for line in serial.seen:
                m = re.match(r"bootclock (\S+) (\S+)", line)
                if m:
                    print("  %-20s %s s" % m.groups())
        finally:
            if qmp is not None:
                qmp.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            shutil.rmtree(str(work), ignore_errors=True)


class ProbeTest(unittest.TestCase):
    """root_orders_probe.sh itself; what it finds is the QEMU test's."""

    def test_the_checks(self) -> None:
        want = probe_expectations()
        refused = {n for n, w in want.items() if w == "refused"}
        # Each way to one of root's orders that ROOT-ORDERS closes has its check.
        self.assertLessEqual({"root", "nano-group", "store-run", "store-persist", "settings-folder", "reset-flag",
                              "launch-file", "link-to-settings", "nano-root", "signal-nano", "signal-session", "keys-write", "uinput", "disks",
                              "ssh-loopback", "ssh-loopback6", "ssh-own-address"}, refused)
        self.assertLessEqual({"internal-storage", "emulator-settings", "tmp", "pad-read", "time-zone"},
                             set(want) - refused)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_parses(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n", PROBE.as_posix()], stderr=subprocess.PIPE, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_the_end_is_not_what_was_typed(self) -> None:
        # The console echoes every line, so a marker in one would end the wait before the probe ran.
        for kind in ("standalone", "app"):
            for line in probe_commands(kind):
                self.assertNotIn(PROBE_OVER, line)
                self.assertIsNone(re.match(r"probe-line ", line))
        if SH is not None:
            last = probe_commands("app")[-1].rsplit("; ", 1)[1]
            r = subprocess.run(SH + ["-c", last], stdout=subprocess.PIPE, universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), PROBE_OVER)

    def test_nano_is_told_to_exit_once_the_launch_is_held(self) -> None:
        # The session starts a launch when Nano has gone, and Nano goes only after a request of its own.
        lines = probe_commands("standalone")
        asks = next(i for i, ln in enumerate(lines) if "sys.thimsy.session.request" in ln)
        self.assertIn("kill $(cat /run/thimsy/nano.pid)", lines[asks + 1])
        self.assertIn(HOLD_LINE, lines[asks + 1])
        launch = (LINUX / "src/thimsy-session/src/modules/Launch.cpp").read_text(encoding="utf-8")
        self.assertIn('ctx.log("launch of " + a_.spec.definition + " (" + a_.spec.kind + ") %s");' % HOLD_LINE, launch)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_the_typed_lines_parse(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n"], input="\n".join(probe_commands("app")).encode(), stderr=subprocess.PIPE,
                           timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_it_finds_a_program_of_nanos(self) -> None:
        """The checks on Nano's side name a process that is there: the session removes nano.pid
        before a launch starts."""
        assert SH is not None
        text = PROBE.read_text(encoding="utf-8")
        self.assertNotIn("nano.pid", text)
        body = text[text.index("proc=${PROBE_PROC"):text.index("in_group_nano() {")]
        with tempfile.TemporaryDirectory() as d:
            for pid, uid in (("12", 0), ("340", 1000), ("345", 1001)):
                (Path(d) / pid).mkdir()
                (Path(d) / pid / "status").write_text("Name:\tx\nUid:\t%d\t%d\t%d\t%d\n" % ((uid,) * 4),
                                                      encoding="utf-8", newline="\n")
            env = dict(os.environ, PROBE_PROC=Path(d).as_posix())
            r = subprocess.run(SH + ["-c", body + "\nnano_pid"], env=env, stdout=subprocess.PIPE,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), "340")
            shutil.rmtree(str(Path(d) / "340"))
            r = subprocess.run(SH + ["-c", body + "\nnano_pid"], env=env, stdout=subprocess.PIPE,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.stdout.strip(), "")

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_the_verdicts(self) -> None:
        """A check that succeeds is REACHED or works, one that fails is refused or BROKEN."""
        assert SH is not None
        text = PROBE.read_text(encoding="utf-8")
        head = text[:text.index("# opens_write FILE")]
        with tempfile.TemporaryDirectory() as d:
            script, out = Path(d) / "p.sh", Path(d) / "out"
            script.write_text(head + "must_not a true\nmust_not b false\nmust c true\nmust d false\n",
                              encoding="utf-8", newline="\n")
            subprocess.run(SH + [script.as_posix(), out.as_posix()], check=True, timeout=60)
            self.assertEqual(out.read_text().split("\n")[:4], ["REACHED a", "refused b", "works c", "BROKEN d"])


@unittest.skipIf(SH is None, "no POSIX shell found")
class RunQemuScriptTest(unittest.TestCase):
    """run-qemu.sh's command line (E.9), without QEMU."""

    def dry(self, *args: str) -> str:
        assert SH is not None
        env = dict(os.environ)
        env.pop("QEMU", None)
        r = subprocess.run(SH + [RUN_QEMU.as_posix(), "--dry-run"] + list(args), env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)
        return r.stdout.strip()

    def test_parses(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n", RUN_QEMU.as_posix()], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_e9_command_line(self) -> None:
        out = self.dry("--images", "/imgs", "--qmp", "/tmp/q.sock")
        self.assertTrue(out.startswith("qemu-system-aarch64 -M virt "), out)
        for part in ("-smp 4", "-m 1024", "-nographic", "-no-reboot", "-kernel /imgs/Image",
                     "-append '%s'" % E9_APPEND,
                     "-drive file=/imgs/thimsy-qemu-virt.run.img,if=virtio,format=raw",
                     "-device virtio-gpu-pci,xres=640,yres=480", "-device virtio-keyboard-pci",
                     # an empty PXE ROM: QEMU 8.2.2 in Ubuntu does not start without the file
                     "-device virtio-net-pci,netdev=net0,romfile= ",
                     "-qmp unix:/tmp/q.sock,server,nowait"):
            self.assertIn(part, out)
        self.assertRegex(out, r"-accel (tcg -cpu max|kvm -cpu host)")

    def test_options(self) -> None:
        out = self.dry("--kernel", "/k/Image", "--card", "/c/card.img", "--in-place",
                       "--append", "loglevel=7", "--smp", "2", "--mem", "2048", "--", "-s")
        self.assertIn("-kernel /k/Image", out)
        self.assertIn("-drive file=/c/card.img,if=virtio,format=raw", out)
        self.assertIn("-append '%s loglevel=7'" % E9_APPEND, out)
        self.assertIn("-smp 2 -m 2048", out)
        self.assertTrue(out.endswith(" -s"), out)
        self.assertNotIn("-qmp", out)

    def test_panel(self) -> None:
        self.assertIn("-device virtio-gpu-pci,xres=1280,yres=800 ", self.dry("--panel", "1280x800"))
        dev = json.loads((LINUX / "board/qemu-aarch64-virt/devices/qemu-virt.json").read_text(encoding="utf-8"))
        self.assertIn("-device virtio-gpu-pci,xres=%(width)d,yres=%(height)d " % dev["panel"], self.dry())

    def test_help_is_the_usage_text(self) -> None:
        assert SH is not None
        out = subprocess.run(SH + [RUN_QEMU.as_posix(), "--help"], stdout=subprocess.PIPE,
                             universal_newlines=True, timeout=60).stdout.strip().split("\n")
        self.assertTrue(out[0].startswith("Usage: "), out[0])
        self.assertRegex("\n".join(out), r"(?m)^ +--panel WxH ")
        self.assertIn("romfile=", "\n".join(out))   # to the header's last line, and no further
        self.assertNotIn("set -eu", out)

    def test_bad_arguments(self) -> None:
        assert SH is not None
        for args in (["--grow", "x"], ["--bogus"], ["--kernel"], ["--panel"], ["--panel", "640"],
                     ["--panel", "x480"], ["--panel", "640x"], ["--panel", "640x480x2"],
                     ["--panel", "640x480,edid=off"]):
            r = subprocess.run(SH + [RUN_QEMU.as_posix(), "--dry-run"] + args,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               universal_newlines=True, timeout=60)
            self.assertEqual(r.returncode, 2, (args, r.stdout))

    def test_device_json_maps_enter_to_south(self) -> None:
        dev = json.loads((LINUX / "board/qemu-aarch64-virt/devices/qemu-virt.json").read_text(
            encoding="utf-8"))
        self.assertEqual(dev["id"], "qemu-virt")
        self.assertIn({"source": "virtio-keyboard", "code": "KEY_ENTER", "to": "BTN_SOUTH"},
                      dev["pad"]["buttons"])


if __name__ == "__main__":
    unittest.main()
