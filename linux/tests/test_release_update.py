# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""tools/release_update.py on small update files: a release's step file, what stops it, and the record.
Run with: python3 -m unittest tests.test_release_update (from linux/)."""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import random
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List, Optional

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import release_update as ru  # noqa: E402
from release_update import mkupdate  # noqa: E402

DEV = "anbernic-rg-arc-d"


class ReleaseUpdateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="release-update-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.releases = self.tmp / "releases"
        self.releases.mkdir()
        rnd = random.Random(7)
        self.blocks = [bytes(rnd.choices(range(256), k=4096)) for _ in range(40)]
        self.old = self.whole("1.0.0", self.blocks)

    def programs(self, programs: Dict[str, bytes]) -> str:
        out = self.tmp / "programs"
        shutil.rmtree(str(out), True)
        entries = []
        for pid, data in programs.items():
            sha = hashlib.sha256(data).hexdigest()
            name = "%s-%s.img" % (pid, sha[:12])
            (out / "opt" / pid).mkdir(parents=True)
            (out / "opt" / pid / name).write_bytes(data)
            entries.append({"id": pid, "group": pid, "folder": pid, "file": name, "size": len(data), "sha256": sha,
                            "version": "1.2"})
        (out / "programs.json").write_text(json.dumps({"format": 1, "programs": entries}), encoding="utf-8")
        return str(out)

    def whole(self, version: str, blocks: List[bytes], device: str = DEV, boot: bytes = b"b" * 700,
              programs: Optional[Dict[str, bytes]] = None) -> str:
        root, img = self.tmp / "root", self.tmp / "boot"
        root.write_bytes(b"".join(blocks))
        img.write_bytes(boot)
        out = str(self.tmp / ("%s-%s-full.update.tar" % (version, device)))
        mkupdate.write_whole(out, {"device": device, "family": "rk3566", "layout": "rk3566-1", "version": version},
                             str(img), str(root), programs=self.programs(programs) if programs else None)
        return out

    def make(self, new: str, old: Optional[str], updater: Optional[str] = None, **more: bool) -> Optional[str]:
        with contextlib.redirect_stdout(io.StringIO()) as self.said:
            return ru.make(new, old, str(self.tmp / "out"), updater, str(self.releases), **more)

    def newer(self, changed: int = 3, version: str = "1.1.0") -> str:
        return self.whole(version, [os.urandom(4096) if i < changed else b for i, b in enumerate(self.blocks)])

    def test_the_first_release_has_only_its_whole_file(self) -> None:
        self.assertIsNone(self.make(self.old, None))
        self.assertIn("the first release", self.said.getvalue())
        with self.assertRaisesRegex(ValueError, "nothing to start from"):
            self.make(self.newer(), self.old)

    def test_a_step_from_the_release_before(self) -> None:
        path = ru.record(self.old, str(self.releases))
        entry = json.loads(Path(path).read_text(encoding="utf-8"))["releases"]
        self.assertEqual([(e["version"], e["file"]) for e in entry],
                         [("1.0.0", "thimsy-linux-1.0.0-full-%s.update.tar" % DEV)])
        step = self.make(self.newer(), self.old)
        assert step is not None
        self.assertEqual(os.path.basename(step), "thimsy-linux-1.0.0-to-1.1.0-%s.update.tar" % DEV)
        kv, problems = mkupdate.read(step)
        self.assertEqual((problems, kv["kind"], kv["from.version"]), ([], "step", "1.0.0"))
        self.assertLess(os.path.getsize(step), os.path.getsize(self.old) / 3)
        self.assertEqual(os.listdir(str(self.tmp / "out")), [os.path.basename(step)])   # nothing of the check

    def test_the_programs_a_step_carries(self) -> None:
        old = self.whole("1.0.0", self.blocks, programs={"ppsspp": b"p" * 5000, "scummvm": b"s" * 900})
        ru.record(old, str(self.releases))
        blocks = [b"x" * 4096] + self.blocks[1:]
        step = self.make(self.whole("1.1.0", blocks, programs={"ppsspp": b"p" * 5000, "scummvm": b"t" * 900, "joey64": b"j" * 90}), old)
        assert step is not None
        self.assertIn("2 of 3 programs are in it", self.said.getvalue())
        self.assertRegex(self.said.getvalue(), "scummvm +0.0 MB +1.2\n")
        self.assertNotIn("ppsspp", self.said.getvalue())
        self.assertEqual(mkupdate.read(step)[1], [])
        # The system alone changed.
        self.make(self.whole("1.1.1", blocks, programs={"ppsspp": b"p" * 5000, "scummvm": b"s" * 900}), old)
        self.assertIn("0 of 2 programs are in it", self.said.getvalue())

    def test_a_build_that_changed_every_program(self) -> None:
        old = self.whole("1.0.0", self.blocks, programs={"ppsspp": b"p" * 5000, "scummvm": b"s" * 900})
        ru.record(old, str(self.releases))
        new = self.whole("1.1.0", [b"x" * 4096] + self.blocks[1:],
                         programs={"ppsspp": b"q" * 5000, "scummvm": b"t" * 900, "joey64": b"j" * 90})
        with self.assertRaisesRegex(ValueError, "all 2 programs changed .*--all-programs-changed"):
            self.make(new, old)
        self.assertIsNotNone(self.make(new, old, all_programs=True))

    def test_the_first_release_with_programs_on_the_games_drive(self) -> None:
        ru.record(self.old, str(self.releases))
        new = self.whole("1.1.0", [b"x" * 4096] + self.blocks[1:], programs={"ppsspp": b"p" * 5000})
        self.assertIsNotNone(self.make(new, self.old))
        self.assertIn("1 of 1 programs are in it", self.said.getvalue())

    def test_the_old_file_must_be_the_published_one(self) -> None:
        ru.record(self.old, str(self.releases))
        with self.assertRaisesRegex(ValueError, "--old is needed"):
            self.make(self.newer(), None)
        rebuilt = self.whole("1.0.0-b", self.blocks[:-1] + [b"x" * 4096])
        with self.assertRaisesRegex(ValueError, "not the file published last"):
            self.make(self.newer(), rebuilt)
        ru.record(self.newer(), str(self.releases))
        with self.assertRaisesRegex(ValueError, "not the file published last"):
            self.make(self.newer(5, "1.2.0"), self.old)      # one release was left out

    def test_no_step_where_most_has_changed(self) -> None:
        ru.record(self.old, str(self.releases))
        self.assertIsNotNone(self.make(self.newer(20), self.old))
        self.assertIsNone(self.make(self.newer(21, "1.1.1"), self.old))
        self.assertIn("no step from 1.0.0", self.said.getvalue())

    def test_what_is_not_two_releases_of_one_handheld(self) -> None:
        ru.record(self.old, str(self.releases))
        with self.assertRaisesRegex(ValueError, "both files are version"):
            self.make(self.newer(3, "1.0.0"), self.tmp_copy())
        cut = self.tmp / "cut.update.tar"
        cut.write_bytes(Path(self.newer()).read_bytes()[:-20000])
        with self.assertRaises(Exception):
            self.make(str(cut), self.old)
        step = self.make(self.newer(), self.tmp_copy())
        with self.assertRaisesRegex(ValueError, "no whole update file"):
            self.make(str(step), self.tmp_copy())

    def tmp_copy(self) -> str:
        """The published file: newer(3, "1.0.0") writes over self.old's name."""
        path = str(self.tmp / "published.update.tar")
        if not os.path.exists(path):
            self.whole("1.0.0", self.blocks)
            shutil.copy(self.old, path)
        return path

    def test_a_version_is_recorded_once(self) -> None:
        ru.record(self.old, str(self.releases))
        with self.assertRaisesRegex(ValueError, "recorded already"):
            ru.record(self.old, str(self.releases))

    @unittest.skipIf(os.name == "nt", "a script as the program")
    def test_the_handhelds_program_must_agree(self) -> None:
        ru.record(self.old, str(self.releases))
        updater = self.tmp / "updater"
        for body, ok in (('exec "%s" -c "import sys; sys.path.insert(0, \'%s\'); import mkupdate; '
                          'mkupdate.rebuild(sys.argv[1], sys.argv[2], open(sys.argv[3], \'wb\'))" "$2" "$3" "$4"'
                          % (sys.executable, os.path.dirname(mkupdate.__file__)), True),
                         ('cp "$3" "$4"', False), ("exit 1", False)):
            updater.write_text("#!/bin/sh\n" + body + "\n")
            updater.chmod(0o755)
            if ok:
                self.assertIsNotNone(self.make(self.newer(), self.old, str(updater)))
                continue
            shutil.rmtree(str(self.tmp / "out"))
            with self.assertRaisesRegex(ValueError, "does not give the new system with"):
                self.make(self.newer(), self.old, str(updater))
            self.assertEqual(os.listdir(str(self.tmp / "out")), [])

    def test_the_recorded_releases_are_well_formed(self) -> None:
        for f in sorted(Path(ru.RELEASES).glob("*.json")):
            data = json.loads(f.read_text(encoding="utf-8"))
            self.assertEqual(data["device"], f.stem)
            for e in data["releases"]:
                self.assertRegex(e["sha256"], "^[0-9a-f]{64}$")


if __name__ == "__main__":
    unittest.main()
