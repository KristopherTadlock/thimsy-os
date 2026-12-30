"""ARMSX2's settings kept on the microSD card (owner report 2026-12-10; OWNER_DECISIONS_45.md armsx2cfg-1
to -7).

With the SD option on, ARMSX2's data folder must be <card>/emulator_config/armsx2. Started with a card in
and no folder chosen, ARMSX2 makes its own folder on the card (Android/data/com.armsx2/files), which
Android deletes with the app; Move Emulator Files used to count that as "already on the card" and leave
it. These are source pins for the wiring (the folder test, the rewrites and the copy engine's merge are
host tested in NanoAppFiles_test.cpp and NanoFileJob_e2e_test.cpp, run by test_nano_units.py) and the
docs that go with it.
"""
import os

from tests import util
from tests.unit import test_nano_units as units



def body(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


class Armsx2SdSettings(util.TestCase):
    @classmethod
    def setUpClass(cls):
        patch = util.thimsy_patch(text=True)
        cls.move, cls.filesh, cls.job, cls.jobh = units.nano_sources(
            ["NanoSdMove.cpp", "NanoAppFiles.h", "NanoFileJob.cpp", "NanoFileJob.h"], patch)
        for text in (cls.move, cls.filesh, cls.job, cls.jobh):
            assert text is not None
        cls.files = util.slurp(os.path.join(util.ROOT, "rust", "crates", "nano-core", "src", "app_files.rs"), text=True)

    def test_its_own_folder_on_the_card_is_merged_not_left(self):
        """emuMoveStart: ARMSX2's data folder that is its own app folder on the card is a source (a merge
        that keeps it, newest file wins, what it replaces saved, ARMSX2 pointed at the copy); a folder
        elsewhere on the card is still left, and any other source still moves."""
        start = self.move.index("if (packageInstalled(kArmsx2Pkg)) {")
        block = self.move[start:self.move.index("if (packageInstalled(kScummvmPkg))", start)]
        self.assertIn("sdIsAppPrivateFolder(from, sd, kArmsx2Pkg)", block)
        self.assertIn("(twin || !onThisCard(kGroupArmsx2, from))", block)
        self.assertIn("p.replaceOlder = p.saveReplaced = p.relocate = true;", block)
        self.assertIn('p.skipDirs = {"bios", "cache", "logs"};', block)            # resources come along
        self.assertIn('p.skipDirs = {"bios", "cache", "resources", "logs"};', block)   # the move as before
        self.assertIn("p.move = true;", block)
        self.assertEqual(block.count("p.move = true;"), 1)                       # the merge never moves
        self.assertIn('mSdMoveEmuDirs["armsx2-twin"] = "1";', block)
        self.assertIn('p.backup = backup + "/armsx2";', block)

    def test_the_pointing_and_the_rewrites(self):
        relocate = body(self.move, "bool NanoMenu::fileJobRelocate(int group)")
        arm = relocate[relocate.index("case kGroupArmsx2: {"):relocate.index("case kGroupScummvm: {")]
        self.assertIn('sdPrefsSet(&prefs, "systemDir", it->second)', arm)
        self.assertLess(arm.index("if (!sdArmsx2IniFollow(mSdMoveEmuDirs)"), arm.index('"systemDir"'))   # its files first
        self.assertIn("was kept", arm)
        follow = body(self.move, "static bool sdArmsx2IniFollow(")
        self.assertIn("armsx2RewriteIni(*t, from, to, bios, twin)", follow)
        self.assertIn("armsx2RewriteJson(*t, from, to)", follow)
        self.assertIn('to + "/armsx2-settings.json"', follow)
        self.assertLess(follow.index("if (!twin) return ok;"), follow.index("armsx2RewriteJson"))

    def test_the_card_copy_is_looked_at_after_each_game(self):
        """No new trigger: the look after a game and a card's adoption already run emuMoveStart."""
        tick = body(self.move, "void NanoMenu::emuSdTick()")
        self.assertIn("mSdMoveAuto = mSdMoveAdopt = mSdMoveQuiet = true;\n        emuMoveStart();", tick)
        self.assertIn("mEmuSdRecheck = true;", tick)

    def test_helpers_and_engine_fields(self):
        self.assertIn("bool sdIsAppPrivateFolder(const std::string& path", self.filesh)
        self.assertIn("std::string armsx2RewriteJson(", self.filesh)
        self.assertIn("bool resourcesFollow = false);", self.filesh)
        self.assertIn('is_in_card_folder(path, card, &[b"/Android/data/", package].concat())', self.files)
        self.assertIn("bool relocate = false;", self.jobh)
        self.assertIn("bool saveReplaced = false;", self.jobh)
        # The pointing runs for a pair that only relocates; its originals are never deleted.
        self.assertIn("p.move || p.relocate", self.job)
        self.assertIn("auto skipped = [&](const Pair& pr) { return !pr.move || failed(pr.group); };", self.job)
        self.assertIn("pr.saveReplaced && !pr.backup.empty()", self.job)
        self.assertIn("COPY_NEW | COPY_FSYNC", self.job)   # a saved file is never overwritten

    def test_a_second_merge_keeps_what_the_first_saved_and_an_unset_folder_finds_the_twin(self):
        self.assertIn('".nanosave" + std::to_string(k)', self.job)   # a backup is never overwritten
        block = self.move[self.move.index("if (packageInstalled(kArmsx2Pkg)) {"):]
        block = block[:block.index("if (packageInstalled(kScummvmPkg))")]
        self.assertIn('sd + "/Android/data/" + kArmsx2Pkg + "/files"', block)
        self.assertLess(block.index("if (!chosen) {"), block.index("const bool twin ="))

    def test_the_docs(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn("ARMSX2 keeps all of its data in one folder, `emulator_config/armsx2`", readme)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        section = decisions[decisions.index("## armsx2cfg:"):]
        for n in range(1, 8):
            self.assertIn(f"### armsx2cfg-{n}:", section)
        self.assertGreaterEqual(section.count("- To change:"), 6)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("### ARMSX2's settings on the microSD card (build 50", todo)
        for check in ("reboot, take the card out", "Uninstall ARMSX2", "two-twins case", "Card out, start ARMSX2"):
            self.assertIn(check, todo)
