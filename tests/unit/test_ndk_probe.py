"""tools/android-launcher/ndk_probe.py: which of Nano's files it reads, and what it counts in them."""
import importlib.util
import os
import re

from tests import util

_spec = importlib.util.spec_from_file_location(
    "thimsy_ndk_probe", os.path.join(util.ROOT, "tools/android-launcher/ndk_probe.py"))
probe = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(probe)

BP = """cc_binary {
    name: "gammaos-nano",
    srcs: [
        "main.cpp",   // once "gone.cpp"
        "platform/firmware/*.cpp",
        "platform/firmware/Boot.cpp",
%s    ],
}

cc_binary {
    name: "other",
    srcs: ["other.cpp"],
}
"""


class Sources(util.TestCase):
    def tree(self, extra=""):
        self.write("nano/Android.bp", BP % extra)
        for f in ("main.cpp", "other.cpp", "platform/firmware/Volumes.cpp", "platform/firmware/Boot.cpp",
                  "platform/firmware/Boot.h", "platform/linux/Boot.cpp"):
            self.write("nano/" + f, "")
        return self.path("nano")

    def test_a_glob_is_its_files_each_once(self):
        self.assertEqual(["main.cpp", "platform/firmware/Boot.cpp", "platform/firmware/Volumes.cpp"],
                         probe.binary_sources(self.tree()))

    def test_an_entry_without_files_is_named(self):
        for entry in ("NanoGone.cpp", "platform/gone/*.cpp"):
            with self.assertRaises(SystemExit) as e:
                probe.binary_sources(self.tree('        "%s",\n' % entry))
            self.assertIn(entry, str(e.exception))

    def test_nanos_own_android_bp(self):
        nano = os.path.join(util.ROOT, "nano")
        srcs = probe.binary_sources(nano)
        firmware = {"platform/firmware/" + f for f in os.listdir(os.path.join(nano, "platform/firmware"))
                    if f.endswith(".cpp")}
        self.assertTrue(firmware)
        self.assertLessEqual(firmware, set(srcs))


class Privileged(util.TestCase):
    def test_chmod_counts_with_chown_and_mount(self):
        rx = dict(probe.PRIVILEGED)["chown/chmod/mount"]
        code = 'chmod(p, 0644); fchmod(fd, 0600); fchmodat(d, p, 0600, 0); chown(p, 1, 1); lchown(p, 1, 1); ' \
               'fchown(fd, 1, 1); umount2(p, 0); st.chmod(1);'
        self.assertEqual(7, len(re.findall(rx, code)))
