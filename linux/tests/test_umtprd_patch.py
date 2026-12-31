# SPDX-License-Identifier: MIT
"""The uMTP Responder patch (CU-MTP-STALL): an upload that stalls, is cancelled, reset, disabled or
cannot be written. The patched responder is built for the host with its endpoints on packet sockets
(linux/gpl/patches/umtprd/tests/harness.c) and driven as a computer drives it.

Needs Linux, gcc, patch and the source archive (THIMSY_UMTPRD_TARBALL, else Buildroot's download
folder); without them the run cases are skipped."""
import os
import pathlib
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCHES = ROOT / "linux/gpl/patches/umtprd"
TARBALL = pathlib.Path(os.environ.get("THIMSY_UMTPRD_TARBALL", ROOT / "work/linux/dl/umtprd/umtprd-1.8.1.tar.gz"))
STALL_MS = 1000
CHUNK = 8192        # the responder's read size (inc/buildconf.h)
BIG = 3 * CHUNK     # an upload of several reads

ENABLE, DISABLE, SETUP = 2, 3, 4
CANCEL, RESET = 0x64, 0x66
OK, STORE_TOO_LARGE = 0x2001, 0xA809

CAN_RUN = sys.platform == "linux" and shutil.which("gcc") and shutil.which("patch") and TARBALL.is_file()


class TestPatchFiles(unittest.TestCase):
    def test_every_patch_names_its_licence_and_origin(self):
        patches = sorted(PATCHES.glob("*.patch"))
        self.assertTrue(patches)
        for patch in patches:
            head = patch.read_bytes().split(b"\n--- ", 1)[0]
            self.assertIn(b"SPDX-License-Identifier: GPL-3.0-or-later", head.split(b"\n", 1)[0])
            self.assertIn(b"Written for Thimsy", head)
            self.assertNotIn(b"\r\n", patch.read_bytes())


def build(tmp):
    with tarfile.open(TARBALL) as tar:
        tar.extractall(tmp, filter="data")
    src = next(p for p in tmp.iterdir() if p.is_dir())
    for patch in sorted(PATCHES.glob("*.patch")):
        subprocess.run(["patch", "-p1", "--fuzz=0", "-i", str(patch)], cwd=src, check=True, capture_output=True)
    sources = [str(p) for p in (src / "src").rglob("*.c") if p.name != "umtprd.c"]
    flags = ["-I" + str(src / "inc"), "-Wall", "-Werror=implicit-function-declaration", f"-DUMTP_STALL_MS={STALL_MS}"]
    subprocess.run(["gcc", *flags, "-Dmain=umtprd_main", "-c", str(src / "src/umtprd.c"), "-o", str(tmp / "umtprd.o")],
                   check=True)
    subprocess.run(["gcc", *flags, str(PATCHES / "tests/harness.c"), *sources, str(tmp / "umtprd.o"),
                    "-o", str(tmp / "harness"), "-lpthread", "-lrt"], check=True)
    subprocess.run(["gcc", "-shared", "-fPIC", str(PATCHES / "tests/slow_write.c"), "-o", str(tmp / "slow.so"), "-ldl"],
                   check=True)


class Computer:
    """The responder and the computer on the other side of its endpoints."""

    def __init__(self, tmp, env=None, preexec=None):
        self.games = pathlib.Path(tempfile.mkdtemp(dir=tmp))
        pairs = [socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET) for _ in range(4)]
        self.ep0, self.bulk_in, self.bulk_out, self.interrupt = (mine for mine, _ in pairs)
        theirs = [t for _, t in pairs]
        self.log = self.games.with_suffix(".log")
        with open(self.log, "wb") as log:
            self.proc = subprocess.Popen(
                [str(tmp / "harness"), str(self.games), *(str(t.fileno()) for t in theirs)],
                pass_fds=[t.fileno() for t in theirs], stdout=log, stderr=log,
                env={**os.environ, **(env or {})}, preexec_fn=preexec)
        for t in theirs:
            t.close()
        self.bulk_in.settimeout(10)
        self.tx = 0
        self.event(ENABLE)
        self.command(0x1002, 1)
        self.response()

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        for s in (self.ep0, self.bulk_in, self.bulk_out, self.interrupt):
            s.close()

    def event(self, kind, request=0):
        self.ep0.send(struct.pack("<BBHHHB3x", 0x21, request, 0, 0, 0, kind))

    def command(self, code, *params):
        self.tx += 1
        self.bulk_out.send(struct.pack("<IHHI", 12 + 4 * len(params), 1, code, self.tx)
                           + b"".join(struct.pack("<I", p) for p in params))

    def response(self):
        return struct.unpack_from("<IHHI", self.bulk_in.recv(512))[2]

    def announce(self, name, size):
        """SendObjectInfo, then SendObject's command: the data is due."""
        self.command(0x100C, 0xFFFF0001, 0xFFFFFFFF)
        data = bytearray(0x35 + 2 * (len(name) + 1))
        struct.pack_into("<H", data, 4, 0x3000)
        struct.pack_into("<I", data, 8, size)
        data[0x34] = len(name) + 1
        data[0x35:] = (name + "\0").encode("utf-16-le")
        self.bulk_out.send(struct.pack("<IHHI", 12 + len(data), 2, 0x100C, self.tx) + data)
        assert self.response() == OK
        self.command(0x100D)

    def packets(self, size):
        """The data phase of a file of `size` bytes, one packet per read."""
        data = struct.pack("<IHHI", 12 + size, 2, 0x100D, self.tx) + b"x" * size
        return [data[i:i + CHUNK] for i in range(0, len(data), CHUNK)]

    def send(self, packets, pause=0.0):
        for p in packets:
            time.sleep(pause)
            self.bulk_out.send(p)

    def wait_log(self, text):
        end = time.monotonic() + 10
        while text not in self.log.read_text():
            assert time.monotonic() < end, self.log.read_text()
            time.sleep(0.02)

    def alive(self):
        """Answers a command, so neither thread is stuck."""
        self.command(0x1004)
        self.bulk_in.recv(512)
        return self.response() == OK


@unittest.skipUnless(CAN_RUN, "needs Linux, gcc, patch and the umtprd source archive")
class TestUpload(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        cls.tmp = pathlib.Path(cls.dir.name)
        build(cls.tmp)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def computer(self, **kw):
        c = Computer(self.tmp, **kw)
        self.addCleanup(c.close)
        return c

    def half(self, c, name="game.bin"):
        c.announce(name, BIG)
        c.send(c.packets(BIG)[:2])
        time.sleep(0.1)
        self.assertTrue((c.games / name).exists())
        return c.games / name

    def test_a_whole_upload(self):
        c = self.computer()
        c.announce("game.bin", BIG)
        c.send(c.packets(BIG))
        self.assertEqual(c.response(), OK)
        self.assertEqual((c.games / "game.bin").stat().st_size, BIG)
        c.wait_log(f"upload ended: done, {BIG} of {BIG} bytes")

    def test_pauses_under_the_limit_are_not_a_stall(self):
        c = self.computer()
        c.announce("game.bin", BIG)
        c.send(c.packets(BIG), pause=STALL_MS * 0.6 / 1000)
        self.assertEqual(c.response(), OK)

    def test_a_write_longer_than_the_limit_is_not_a_stall(self):
        c = self.computer(env={"LD_PRELOAD": str(self.tmp / "slow.so"), "SLOW_WRITE_MS": str(STALL_MS * 2)})
        c.announce("game.bin", CHUNK)
        c.send(c.packets(CHUNK))
        self.assertEqual(c.response(), OK)
        self.assertEqual((c.games / "game.bin").stat().st_size, CHUNK)

    def test_a_stall_ends_the_responder_and_deletes_the_half_file(self):
        c = self.computer()
        file = self.half(c)
        self.assertEqual(c.proc.wait(timeout=10), 3)
        self.assertFalse(file.exists())
        log = c.log.read_text()
        self.assertIn(f"stalled, nothing from the host for 1 s, {2 * CHUNK - 12} of {BIG} bytes, "
                      "the incomplete file is deleted", log)
        self.assertIn("ending the responder", log.strip().splitlines()[-1])

    def test_a_stall_before_the_first_data_packet(self):
        c = self.computer()
        c.announce("game.bin", BIG)
        self.assertEqual(c.proc.wait(timeout=10), 3)
        self.assertFalse((c.games / "game.bin").exists())

    def test_a_file_that_was_there_before_is_not_deleted(self):
        c = self.computer()
        (c.games / "save.srm").write_bytes(b"old")
        file = self.half(c, "save.srm")
        self.assertEqual(c.proc.wait(timeout=10), 3)
        self.assertTrue(file.exists())
        self.assertIn("the incomplete file stays", c.log.read_text())

    def test_other_files_stay(self):
        c = self.computer()
        (c.games / "other.bin").write_bytes(b"old")
        self.half(c)
        c.proc.wait(timeout=10)
        self.assertEqual((c.games / "other.bin").read_bytes(), b"old")

    def test_all_bytes_without_the_closing_packet_keeps_the_file(self):
        c = self.computer()
        size = CHUNK - 12   # ends on a full read, so a zero-length packet is due
        c.announce("game.bin", size)
        c.send(c.packets(size))
        self.assertEqual(c.proc.wait(timeout=10), 3)
        self.assertEqual((c.games / "game.bin").stat().st_size, size)

    def aborted(self, reason, act):
        c = self.computer()
        file = self.half(c)
        act(c)
        c.wait_log(f"upload ended: {reason}")
        self.assertFalse(file.exists())
        return c

    def test_cancel(self):
        c = self.aborted("cancelled by the host", lambda c: c.event(SETUP, CANCEL))
        self.assertIn("Cancel Request", c.log.read_text())
        self.assertTrue(c.alive())

    def test_device_reset(self):
        c = self.aborted("device reset by the host", lambda c: c.event(SETUP, RESET))
        self.assertIn("Device Reset Request", c.log.read_text())
        self.assertTrue(c.alive())

    def test_cancel_before_the_first_data_packet(self):
        c = self.computer()
        c.announce("game.bin", BIG)
        time.sleep(0.1)
        c.event(SETUP, CANCEL)
        c.wait_log("upload ended: cancelled by the host, 0 of")
        self.assertFalse((c.games / "game.bin").exists())
        self.assertTrue(c.alive())

    def test_disable_frees_a_reader_nothing_else_wakes(self):
        c = self.aborted("the USB function was disabled", lambda c: c.event(DISABLE))
        self.assertIn("USB function disabled", c.log.read_text())
        c.event(ENABLE)
        c.command(0x1002, 1)
        self.assertEqual(c.response(), OK)

    def test_told_to_end(self):
        c = self.aborted("the responder was told to end", lambda c: c.proc.send_signal(signal.SIGTERM))
        self.assertEqual(c.proc.wait(timeout=10), 0)

    def test_a_write_error_reaches_the_host(self):
        def limit():
            import resource
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (CHUNK + 100, CHUNK + 100))

        c = self.computer(preexec=limit)
        c.announce("game.bin", BIG)
        c.send(c.packets(BIG))   # the rest is still taken
        self.assertEqual(c.response(), STORE_TOO_LARGE)
        self.assertFalse((c.games / "game.bin").exists())
        c.wait_log("write failed (File too large)")
        self.assertTrue(c.alive())


if __name__ == "__main__":
    unittest.main()
