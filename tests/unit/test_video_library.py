"""NanoMenu's video library file (nano/NanoMenuVideo.cpp): which version of the scan its list is from."""

import os
import re
import unittest

NANO = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "nano")


class LibraryVersion(unittest.TestCase):
    """A new version reads files again that an older one read wrongly, once. A setting or a Resume position
    saved before that scan is through must not say that it was done: the files would keep the old values."""

    def setUp(self):
        with open(os.path.join(NANO, "NanoMenuVideo.cpp"), encoding="utf-8") as f:
            self.text = f.read()

    def body(self, name):
        start = self.text.index(f"\nvoid NanoMenu::{name}() {{")
        return self.text[start:self.text.index("\n}\n", start)]

    def test_a_save_keeps_the_version_the_list_was_read_by(self):
        save = self.body("saveVideoConfig")
        self.assertIn("VideoLibrary{mVideoCfgVersion, ", save)
        self.assertIn('root.set("version") = njson::Value::makeNumber(lib.version);', self.text)
        self.assertNotIn("kVideoMetaVersion", save)

    def test_only_a_finished_scan_raises_it(self):
        self.assertEqual(1, len(re.findall(r"mVideoCfgVersion = kVideoMetaVersion;", self.text)))
        drain = self.body("videoDrainScanResults")
        self.assertLess(drain.index("mVideos = std::move(mVideoScanResults);"),
                        drain.index("mVideoCfgVersion = kVideoMetaVersion;"))
        self.assertLess(drain.index("mVideoCfgVersion = kVideoMetaVersion;"), drain.index("saveVideoConfig();"))


if __name__ == "__main__":
    unittest.main()
