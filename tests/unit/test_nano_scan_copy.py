#!/usr/bin/env python3
"""The background scans read their own copy of what the render thread owns, and the copy has what they read (CU-NANO-HEAP).

The scan's thread once walked mXmbSystems while the render thread added, removed or edited a system: freed
memory. forceRescanAllSystems now copies only the fields the scan needs, so a field read later but not
copied would be silently empty. The music, photo and video scans copied the library on their own thread, which
is the same fault: the copy must be made where they are started. This reads the sources, comments cut."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

NANO = Path(__file__).resolve().parents[2] / "nano"


def body(text: str, name: str) -> str:
    """The definition of a function whose name is `name`, or ""."""
    m = re.search(r"^(?![\s#/])[^;\n]*?\b%s\([^;{]*\{\n.*?^\}" % name, text, re.M | re.S)
    return m.group(0) if m else ""


class TestScanCopy(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.text = re.sub(r"//[^\n]*", "", (NANO / "NanoMenuXmb.cpp").read_text(encoding="utf-8"))
        # The scan and every function it hands a system to.
        cls.scan, todo = {}, ["bgScanThreadFunc"]
        while todo:
            name = todo.pop()
            if name in cls.scan:
                continue
            cls.scan[name] = body(cls.text, name)
            todo += re.findall(r"\b(\w+)\((?:[^();]*,\s*)?sys\s*[,)]", cls.scan[name])

    def test_the_functions_are_found(self) -> None:
        self.assertLessEqual({"bgScanThreadFunc", "buildScanCandidates", "folderScanDepths"}, set(self.scan))
        self.assertEqual([n for n, b in self.scan.items() if not b], [])

    def test_the_scan_never_reads_the_menus_own_list(self) -> None:
        self.assertEqual([n for n, b in self.scan.items() if "mXmbSystems" in b], [])

    def test_every_field_the_scan_reads_is_copied(self) -> None:
        copied = set(re.findall(r"\bto\.(\w+) = from\.\1;", body(self.text, "forceRescanAllSystems")))
        read = {f for b in self.scan.values() for f in re.findall(r"\bsys\.(\w+)", b)}
        self.assertIn("romDir", read)
        self.assertEqual(sorted(read - copied), [])
        self.assertEqual(sorted(copied - read), [])


class TestMediaScanCopies(unittest.TestCase):
    # file, the scan's worker, what starts it, the lists the render thread replaces
    SCANS = (
        ("NanoMenuMusic.cpp", "musicScanThreadFunc", "musicScanAsync", ("mMusicFolders", "mMusicTracks")),
        ("NanoMenuPhotos.cpp", "photoScanThreadFunc", "photoScanAsync", ("mPhotoFolders", "mPhotos")),
        ("NanoMenuVideo.cpp", "videoScanThreadFunc", "videoScanAsync", ("mVideoFolders", "mVideos")),
    )

    def test_the_library_is_copied_where_the_scan_is_started(self) -> None:
        for file, worker, start, lists in self.SCANS:
            with self.subTest(scan=worker):
                text = re.sub(r"//[^\n]*", "", (NANO / file).read_text(encoding="utf-8"))
                run, begin = body(text, "NanoMenu::" + worker), body(text, "NanoMenu::" + start)
                self.assertTrue(run and begin)
                for name in lists:
                    self.assertNotRegex(run, r"\b%s\b" % name)
                    self.assertRegex(begin, r"std::thread\(\[this,[^;{]*\b%s\b[^;{]*\] \{\s*%s\(" % (name, worker))


if __name__ == "__main__":
    unittest.main()
