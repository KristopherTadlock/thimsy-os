# SPDX-License-Identifier: MIT
"""The boot screen's side in the init scripts (linux/docs/init.md, "The boot screen"), against
test_rcs.py's fake root and fake tools: thimsy-splash started once and early, never waited for and not
on a charger's start; the status keys the scripts write, each at the step it names and each known to
nano/bootscreen/NanoBootStatus.h; the language written only after persist.props was seen to.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_boot_screen.py
"""
from __future__ import annotations

import os
import re
import sys
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))

from test_rcs import INITD, WorldCase, needs_links, needs_sh, write_lf  # noqa: E402

BOOT = "run/thimsy/boot/"
OVERLAY = LINUX / "board/common/rootfs-overlay"
ORDER = "erase-2"


def scripts_text() -> str:
    files = [OVERLAY / "etc/init.d/rcS", OVERLAY / "etc/init.d/S00base"]
    return "\n".join(f.read_text(encoding="utf-8") for f in files)


class TestStatusKeys(unittest.TestCase):
    def test_every_key_is_in_nanos_table(self) -> None:
        header = (LINUX.parent / "nano/bootscreen/NanoBootStatus.h").read_text(encoding="utf-8")
        table = header[header.index("kStatusTexts[]"):]
        table = table[:table.index("};")]
        consts = dict(re.findall(r'constexpr const char (kStatus\w+)\[\] = "([\w-]+)"', header))
        known = set(re.findall(r'\{"([\w-]+)", "', table)) | {consts[c] for c in re.findall(r"\{(kStatus\w+), \"", table)}
        used = set(re.findall(r"(?m)^\s*(?:\[.*\] \|\| )?thimsy_status ([\w-]+)$", scripts_text()))
        self.assertEqual(used, {"starting", "storage-check", "reset", "update", "services"})
        self.assertLessEqual(used, known)

    def test_translated_lines_are_in_every_language(self) -> None:
        import json
        header = (LINUX.parent / "nano/bootscreen/NanoBootStatus.h").read_text(encoding="utf-8")
        lines = re.findall(r'\{(?:"[\w-]+"|kStatus\w+), "([^"]+)", true\}', header)
        self.assertEqual(len(lines), 6)
        files = sorted((LINUX.parent / "nano/ps3xmb/i18n").glob("*.json"))
        self.assertGreaterEqual(len(files), 21)
        for f in files:
            words = json.loads(f.read_text(encoding="utf-8"))
            for line in lines:
                self.assertTrue(words.get(line), "%s: %s" % (f.name, line))


class TestStartTexts(unittest.TestCase):
    """What the start system says (linux/docs/update.md): the program has only the pictures that
    nano-bootpack --start draws from this table."""

    def test_the_programs_keys_and_every_language(self) -> None:
        import json
        header = (LINUX.parent / "nano/bootscreen/NanoBootStatus.h").read_text(encoding="utf-8")
        table = header[header.index("kStartTexts[]"):]
        table = table[:table.index("};")]
        found = re.findall(r'\{("\w+"|kStartHint), ((?:"[^"]*"\s*)+), \d, \d\}', table)
        texts = {k.strip('"'): "".join(re.findall(r'"([^"]*)"', t)) for k, t in found}
        self.assertEqual(set(texts), {"check", "install", "verify", "back", "kStartHint", "battery", "card",
                                      "other", "file"})
        used = set()
        code = (LINUX.parent / "rust/crates/thimsy-start/src/screen.rs").read_text(encoding="utf-8")
        used |= {k for k in texts if '=> "%s"' % k in code}
        self.assertEqual(used, set(texts) - {"kStartHint"})
        # And its numbers, which thimsy-start has again: it draws in Rust what nano-bootpack previews in C++.
        picture = (LINUX.parent / "rust/crates/thimsy-start/src/picture.rs").read_text(encoding="utf-8")
        for theirs, its in (('kStartHint[] = "hint"', 'HINT: &str = "hint"'), ("kStartRows = 4", "ROWS: i32 = 4"),
                            ("kStartCharsRow = 1", "CHARS_ROW: i32 = 1"),
                            ("* 0.036f * 1.4f + 0.5f)", "* 0.036 * 1.4 + 0.5)")):
            self.assertIn(theirs, header)
            self.assertIn(its, picture)
        for f in sorted((LINUX.parent / "nano/ps3xmb/i18n").glob("*.json")):
            words = json.loads(f.read_text(encoding="utf-8"))
            for line in texts.values():
                self.assertTrue(words.get(line), "%s: %s" % (f.name, line))

    def test_what_nano_says_of_an_update(self) -> None:
        """Every sentence of Nano's Linux Updater and of the dialogs around it."""
        import json
        nano = LINUX.parent / "nano"
        code = (nano / "platform/linux/Updater.cpp").read_text(encoding="utf-8")
        reasons = code[code.index("std::string reasonText"):]
        reasons = reasons[:reasons.index("\n}\n")]
        texts = ["".join(re.findall(r'"([^"]*)"', t))
                 for t in re.findall(r'(?:return |filled\()((?:"[^"]*"\s*)+)', reasons)]
        self.assertGreater(len(texts), 14)
        ask = code[code.index('"There is no room to keep'):]
        texts.append("".join(re.findall(r'"([^"]*)"', ask[:ask.index(";")])))
        flow = (nano / "NanoMenuOta.cpp").read_text(encoding="utf-8")
        result = flow[flow.index("nanoseam::updateResult(&version)"):]
        texts += re.findall(r'trDyn\("([^"]+)"\)', result[:result.index("updateResultShown")])
        for f in sorted((nano / "ps3xmb/i18n").glob("*.json")):
            words = json.loads(f.read_text(encoding="utf-8"))
            for t in texts:
                self.assertTrue(words.get(t), "%s: %s" % (f.name, t))


class TestPack(unittest.TestCase):
    """The ready-made picture's build (package/thimsy-nano/thimsy-nano.mk)."""

    MK = LINUX / "package/thimsy-nano/thimsy-nano.mk"

    def test_every_panel_has_its_size(self) -> None:
        import json
        text = self.MK.read_text(encoding="utf-8")
        found = re.search(r"(?m)^THIMSY_NANO_BOOT_SIZES = (.+)$", text)
        assert found is not None
        sizes = found.group(1).split()
        self.assertIn(re.search(r"(?m)^THIMSY_NANO_BOOT_DEFAULT = (\S+)$", text).group(1), sizes)  # type: ignore[union-attr]
        files = sorted(LINUX.glob("board/*/devices/*.json"))
        self.assertGreaterEqual(len(files), 3)
        for f in files:
            panel = json.loads(f.read_text(encoding="utf-8")).get("panel")
            if not panel:
                continue
            w, h = panel["width"], panel["height"]
            if panel.get("rotation", 0) in (90, 270):
                w, h = h, w
            self.assertIn("%dx%d" % (w, h), sizes, f.name)

    def test_the_fonts_it_draws_with_are_staged(self) -> None:
        mk = self.MK.read_text(encoding="utf-8")
        fonts = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_FONTS_INSTALL_STAGING = YES", fonts)
        staged = fonts[fonts.index("define THIMSY_FONTS_INSTALL_STAGING_CMDS"):]
        staged = staged[:staged.index("endef")]
        used = re.findall(r"\$\(THIMSY_NANO_BOOT_FONTS\)/(\S+)", mk)
        self.assertEqual(len(used), 6)
        for name in used:
            self.assertIn(",%s,$(STAGING_DIR))" % name, staged)


@needs_sh
class TestBootScreen(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.standard()
        self.w.mounted_root("179:19")
        self.started = self.w.root / "splash-started"

    def status(self) -> str:
        return self.w.read(BOOT + "status")

    def recorder(self, tool: str, fail: bool = False) -> Path:
        """Makes a fake tool that notes the status shown while it runs."""
        out = self.w.root / ("status-at-" + tool)
        write_lf(self.w.bin / tool, '#!/bin/sh\ncat "$THIMSY_ROOT/run/thimsy/boot/status" >> "$THIMSY_ROOT/%s"\nexit %d\n'
                 % (out.name, 1 if fail else 0))
        os.chmod(str(self.w.bin / tool), 0o755)
        return out

    def wait_started(self) -> None:
        end = time.monotonic() + 20
        while not self.started.exists():
            self.assertLess(time.monotonic(), end, "thimsy-splash was not started")
            time.sleep(0.02)

    def test_a_plain_start(self) -> None:
        self.w.run(INITD + "/S00base", "start")
        self.wait_started()
        self.assertEqual(self.started.read_text(), "started\n")
        self.assertEqual(self.status(), "starting\n")
        self.assertEqual(self.w.read(BOOT + "lang"), "\n")   # nothing chosen yet: English

    def test_the_whole_of_rcs_ends_in_services(self) -> None:
        self.w.run(INITD + "/rcS")
        self.assertEqual(self.status(), "services\n")

    def test_nothing_waits_for_it(self) -> None:
        write_lf(self.w.bin / "thimsy-splash",
                 '#!/bin/sh\necho started > "$THIMSY_ROOT/splash-started"\n'
                 'i=0; while [ ! -e "$THIMSY_ROOT/let-go" ] && [ "$i" -lt 300 ]; do sleep 0.1; i=$((i + 1)); done\n'
                 'echo ended > "$THIMSY_ROOT/splash-ended"\n')
        os.chmod(str(self.w.bin / "thimsy-splash"), 0o755)
        try:
            self.w.run(INITD + "/S00base", "start")
            self.assertTrue((self.w.root / BOOT / "s00-done").exists())
            self.assertFalse((self.w.root / "splash-ended").exists())
        finally:
            (self.w.root / "let-go").write_text("")
            self.wait_started()
            end = time.monotonic() + 20
            while not (self.w.root / "splash-ended").exists() and time.monotonic() < end:
                time.sleep(0.05)

    def test_no_picture_on_a_chargers_start(self) -> None:
        self.w.cmdline("root=PARTUUID=x thimsy.boot_reason=charger")
        self.w.run(INITD + "/S00base", "start")
        time.sleep(0.5)
        self.assertFalse(self.started.exists())
        self.assertEqual(self.status(), "starting\n")   # Nano paints the picture when Power is held there

    def test_a_missing_program_fails_nothing(self) -> None:
        (self.w.bin / "thimsy-splash").unlink()
        self.assertEqual(self.w.run(INITD + "/S00base", "start").returncode, 0)
        self.assertTrue((self.w.root / BOOT / "s00-done").exists())

    def test_the_language_comes_from_the_settings(self) -> None:
        self.w.write("storage/.config/thimsy/persist.props", "persist.sys.locale=zh-Hant-TW\npersist.x=1\n")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read(BOOT + "lang"), "zh-Hant-TW\n")

    @needs_links
    def test_a_planted_settings_file_is_not_read(self) -> None:
        self.w.write("elsewhere", "persist.sys.locale=de-DE\n")
        (self.w.root / "storage/.config/thimsy").mkdir(parents=True, exist_ok=True)
        os.symlink(str(self.w.root / "elsewhere"), str(self.w.root / "storage/.config/thimsy/persist.props"))
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.w.read(BOOT + "lang"), "\n")

    def test_the_storage_check(self) -> None:
        shown = self.recorder("e2fsck")
        self.w.run(INITD + "/S00base", "start", env={"THIMSY_FAKE_FAIL": "mount-ext4"})
        self.assertEqual(shown.read_text(), "storage-check\n")

    def test_a_factory_reset(self) -> None:
        self.w.run(INITD + "/S00base", "start")
        self.w.write("storage/.config/thimsy/persist.props", "persist.sys.locale=de-DE\n")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw 0 0\n")
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.status(), "reset\n")
        self.assertEqual(self.w.read(BOOT + "lang"), "\n")   # the language went with the settings

    def test_an_updates_first_start(self) -> None:
        self.w.cmdline("root=PARTUUID=x thimsy.slot=next")
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.status(), "update\n")

    def test_the_trees_given_again_after_an_update(self) -> None:
        self.w.run(INITD + "/S00base", "start")
        self.w.write("storage/.config/thimsy/.owner", "2\n")
        self.w.reboot()
        shown = self.recorder("chown")
        self.w.run(INITD + "/S00base", "start")
        self.assertIn("update", shown.read_text().split())
        self.assertEqual(self.status(), "update\n")
        self.w.reboot()   # and a plain start after it says nothing of an update
        self.w.run(INITD + "/S00base", "start")
        self.assertEqual(self.status(), "starting\n")


if __name__ == "__main__":
    unittest.main()
