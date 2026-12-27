"""tools/bbread/bbread.c: what it prints for descriptors in a file, and that it never calls a broken
one good. Reading a real device needs one."""
import os
import shutil
import subprocess
import tempfile
import unittest

from tests import util


def billboard(modes=1, configured=b"\x02", preferred=0):
    """A Billboard capability with MODES DisplayPort modes."""
    body = (bytes([0x10, 0x0d, 0, modes, preferred]) + b"\x00\x80" + configured.ljust(32, b"\0")
            + b"\x21\x01\x01\x00" + b"\x01\xff\x00\x00" * modes)
    return bytes([len(body) + 1]) + body


def bos(*caps, total=None, count=None):
    data = b"".join(caps)
    total = 5 + len(data) if total is None else total
    return bytes([5, 0x0f]) + total.to_bytes(2, "little") + bytes([len(caps) if count is None else count]) + data


class Bbread(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which("cc")
        if not cc:
            raise unittest.SkipTest("no C compiler")
        d = tempfile.mkdtemp(prefix="thimsy-bbread-")
        cls.addClassCleanup(util.rmtree, d)
        cls.tool = os.path.join(d, "bbread")
        subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-o", cls.tool,
                        os.path.join(util.ROOT, "tools/bbread/bbread.c")], check=True)

    def decode(self, data, status):
        p = util.run([self.tool, "-d", self.write("descriptors", data)])
        self.assertEqual(p.returncode, status, p.stdout + p.stderr)
        return p.stdout

    def test_selftest_prints_the_sample(self):
        out = self.assertOk(util.run([self.tool, "--selftest"])).stdout
        for line in ("    ContainerID 76543210-ba98-fedc-0123-456789abcdef",
                     "    VCONN Power              0x8000: VCONN power not required",
                     "    bcdVersion               1.21",
                     "    bAdditionalFailureInfo   0x01 [bit0: alt mode failed - insufficient power]",
                     "    Alternate mode 0 (preferred)",
                     "      wSVID                0xff01 DisplayPort (VESA)",
                     "      bmConfigured state   10 Configuration attempted but unsuccessful",
                     "    dwAlternateModeVdo   0x00000c05",
                     "      DP caps: port UFP_D, signaling 0x1 (DP1.3), plug/captive, USB2 signaling may be used",
                     "SELFTEST PASSED"):
            self.assertIn(line, out.splitlines())
        self.assertNotIn("!!", out)

    def test_state_of_each_mode(self):
        out = self.decode(bos(billboard(5, b"\xe4\x01", preferred=2)), 0)
        self.assertEqual([line.split()[2] for line in out.splitlines() if "bmConfigured state" in line],
                         ["00", "01", "10", "11", "01"])
        self.assertIn("Alternate mode 2 (preferred)", out)

    def test_nothing_past_the_declared_length(self):
        out = self.decode(bos(billboard(), total=5, count=0), 0)
        self.assertIn("!! wTotalLength 5 != bytes available 53", out)
        self.assertNotIn("Billboard capability", out)

    def test_another_descriptor_type_is_no_capability(self):
        out = self.decode(bos(b"\x30\x99" + billboard()[2:]), 2)
        self.assertIn("!! descriptor type 0x99 where 0x10 expected, not decoded", out)
        self.assertNotIn("Billboard capability", out)

    def test_broken_bos_is_not_good(self):
        good = bos(billboard())
        for data in (good[:-1],                                 # cut short
                     good[:4],                                  # not even a header
                     bos(billboard(), count=2),                 # a capability missing
                     bos(billboard(), b"\x02", count=1),        # a byte left over
                     bos(b"\x04\x10\x0d\x00"),                  # too short for a Billboard capability
                     bos(billboard()[:4] + b"\x09" + billboard()[5:])):  # nine modes said, one there
            with self.subTest(data=data.hex()):
                self.assertIn("!!", self.decode(data, 2))

    def test_device_and_configuration(self):
        data = bytes.fromhex("120101020000004034127856000100000001" "090212000101008032" "090400000011000000")
        self.assertIn("class 0x11 Billboard", self.decode(data, 0))
        self.assertIn("!! truncated/invalid descriptor", self.decode(data[:-1], 2))

    def test_no_descriptors(self):
        for data in (b"", b"\x03\x99\x01"):
            self.assertIn("Unrecognized descriptor data", self.decode(data, 2))
        self.assertEqual(util.run([self.tool, "-d", self.tmp]).returncode, 1)
        self.assertEqual(util.run([self.tool, "-d", self.path("missing")]).returncode, 1)

    def test_watch_wants_a_number(self):
        for arg in ("abc", "5m", "-5", ""):
            self.assertEqual(util.run([self.tool, "-w", arg]).returncode, 64, arg)
