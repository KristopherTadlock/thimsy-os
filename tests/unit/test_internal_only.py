"""Azahar's and Vita3K's whole user folder stays on internal storage when their files follow the
microSD card (internalonly-1..6).

The host tests run the table and the plans (NanoEmuSync: emusync::internalOnly, planWhole,
wholeReturnFolder; test_nano_units). These pin what only the device runs: Nano's wiring in
NanoSdMove.cpp, and that the documents say the same."""
import os
import re

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
NANO = "frameworks/base/cmds/gammaos-nano"
SDMOVE = f"{NANO}/NanoSdMove.cpp"
SYNC_CPP = f"{NANO}/NanoEmuSync.cpp"
SYNC_H = f"{NANO}/NanoEmuSync.h"
CATALOG = f"{NANO}/NanoBiosCatalog.cpp"


def doc(name):
    return util.slurp(os.path.join(util.ROOT, name), text=True)


class InternalOnly(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = monaudio.sections(cls.patch)

    def added(self, rel):
        self.assertIn(rel, self.sections, f"the patch doesn't change {rel}")
        return monaudio.added(self.sections[rel])

    def block(self, text, start, end):
        a = text.index(start)
        return text[a:text.index(end, a)]

    def test_the_table_has_a_whole_entry_for_each(self):
        text = self.added(SYNC_CPP)
        self.assertIn('{"azahar", "org.azahar_emu.azahar", "", {"*"}, {}, true}', text)
        self.assertIn('{"vita3k", "org.vita3k.emulator", "", {"*"}, {}, true}', text)
        self.assertIn("wholeInternalFor", text)
        self.assertIn("bool whole = false;", self.added(SYNC_H))
        # hakuX stays the split kind: internalOnlyFor never answers for a whole one.
        self.assertIn("!t.whole && pkg == t.pkg", text)

    def test_nothing_of_theirs_is_moved_to_the_card_or_pointed_there(self):
        text = self.added(SDMOVE)
        mine = self.block(text, "auto wholeAt = [&]", "if (packageInstalled(kSeedlessPkg))")
        for gone in ('card + "/vita3k"', 'card + "/azahar"', "p.move = true", "linkTo",
                     'azaharTreeUri(volume, "emulator_config/azahar")', "sdGameExts(\"azahar\")"):
            self.assertNotIn(gone, mine, f"the whole-folder block has no {gone}")
        self.assertNotIn('mSdMoveEmuDirs["vita3k"] = to;', text)
        self.assertNotIn('mSdMoveEmuDirs["azahar"] = card + "/azahar";', text)
        # The old re-pointing at the card is gone from the relocate step.
        self.assertNotIn('sdUriGrant(kAzaharPkg, volume, "emulator_config/azahar")', text)
        self.assertIn("emusync::wholeInternalFor(kVita3kPkg)", text)
        self.assertIn("emusync::wholeInternalFor(kAzaharPkg)", text)

    def test_an_earlier_move_is_copied_back_and_the_card_copy_stays(self):
        text = self.added(SDMOVE)
        mine = self.block(text, "auto wholeAt = [&]", "if (packageInstalled(kSeedlessPkg))")
        self.assertEqual(2, len(re.findall(r"p\.relocate = true;", mine)))   # Vita3K's one, Azahar's parts
        self.assertIn("emusync::planWhole(ws)", mine)
        self.assertEqual(2, len(re.findall(r"emusync::wholeReturnFolder\(", mine)))
        self.assertIn("sdAzaharSpot(", mine)
        self.assertEqual(2, mine.count("nanofilejob::treeRemove(copy);"))   # only its own earlier .nano-new
        self.assertNotIn("treeRemove(from", text)
        self.assertNotIn("treeRemove(part.first", text)
        self.assertIn("wp.cardOut", mine)
        # the copy is compared with the card's, never replaces what is there, then the rename
        put = self.block(text, "static bool sdCopyReady", "static uint64_t sdInternalSpare")
        self.assertLess(put.index("sdTreeSame(from, copy)"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertLess(put.index("sdSpot(dest) == emusync::Spot::Holds"), put.index("rmdir(dest.c_str())"))
        self.assertLess(put.index("rmdir(dest.c_str())"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertLess(put.index("sdChownTree(copy"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertIn("restorecon", put)
        self.assertNotIn("unlink(from", put)
        self.assertNotIn("sdRemoveTree(from", put)

    def test_the_emulator_is_pointed_at_the_copy_only_once_it_is_in_place(self):
        text = self.added(SDMOVE)
        vita = self.block(text, "        case kGroupVita3k: {", "        case kGroupAzahar: {")
        self.assertLess(vita.index("sdPutCopyInPlace("), vita.index("sdVita3kPointAt(it->second)"))
        self.assertIn("vita3kSetPrefPath(cfg, folder)", self.block(text, "static bool sdVita3kPointAt", "static bool sdAzaharPointAt"))
        self.assertIn("if (!sdPutCopyInPlace(", vita)
        az = self.block(text, "        case kGroupAzahar: {", "        case kGroupSeedless: {")
        self.assertLess(az.index("sdPutCopyInPlace("), az.index("sdAzaharPointAt(it->second)"))
        point = text[text.index("static bool sdAzaharPointAt"):]
        point = point[:point.index("\n}\n")]
        self.assertLess(point.index("sdUriGrant(kAzaharPkg"), point.index('"CITRA_DIRECTORY"'))
        self.assertIn('azaharTreeUri("primary", rel)', point)
        self.assertIn("sdStopIfRunning", vita)
        self.assertIn("sdStopIfRunning", az)

    def test_a_problem_says_it_stays_on_the_card(self):
        text = self.added(SDMOVE)
        self.assertIn("static bool sdReturnGroup(int group)", text)
        self.assertIn("was not brought back to internal storage", text)
        self.assertIn("It stays on the microSD card.", text)
        self.assertIn("The copy on the microSD card was kept", text)

    def test_the_users_own_card_folder_stays(self):
        text = self.added(SDMOVE)
        self.assertEqual(2, text.count("== emusync::DataAt::OwnCardFolder) onThisCard("))

    def test_the_bios_listing_says_unchanged(self):
        text = self.added(CATALOG)
        self.assertIn("unchanged (Azahar's folder stays on internal storage)", text)
        self.assertIn("unchanged (Vita3K's folder stays on internal storage)", text)
        bios = doc("BIOS.md")
        self.assertIn("unchanged (Azahar's folder stays on internal storage)", bios)
        self.assertNotIn("emulator_config/azahar", bios)
        self.assertNotIn("emulator_config/vita3k", bios)

    def test_documents(self):
        readme = doc("README.md")
        self.assertIn("Vita3K and Azahar are not moved", readme)
        self.assertIn("Azahar and Vita3K are the same, but whole", readme)
        self.assertNotIn("Vita3K (its whole memory card and", readme)
        self.assertNotIn("The move never copies games: Azahar's 3DS games", readme)
        od = doc("OWNER_DECISIONS_45.md")
        for n in range(1, 7):
            m = re.search(rf"^### internalonly-{n}: .*?(?=^### |^## |\Z)", od, re.M | re.S)
            self.assertIsNotNone(m, f"OWNER_DECISIONS_45 has no internalonly-{n}")
            self.assertIn("To change", m.group(0), f"internalonly-{n} says how to change it")
        todo = doc("TODO.md")
        self.assertIn("Azahar and Vita3K on internal storage (internalonly", todo)
        self.assertIn("-from-microsd", todo)

    def test_azahar_parts_are_all_or_nothing(self):
        text = self.added(SDMOVE)
        az = self.block(text, "        case kGroupAzahar: {", "        case kGroupSeedless: {")
        # every part is checked before any is renamed, and a failed rename puts the earlier ones back
        self.assertLess(az.index("sdCopyReady(part.first, part.second)"), az.index("sdPutCopyInPlace("))
        self.assertIn("for (const auto& d : done) rename(d.first.c_str(), d.second.c_str());", az)
        self.assertIn("ps.st_gid, true)", az)   # compared once, not again in the put

    def test_a_card_folder_with_nothing_in_it_still_moves_the_emulator_off_the_card(self):
        text = self.added(SDMOVE)
        self.assertIn("p.pointOnly = true;", self.added(SYNC_CPP))
        mine = self.block(text, "auto wholeAt = [&]", "if (packageInstalled(kSeedlessPkg))")
        self.assertEqual(2, mine.count("wp.pointOnly"))
        self.assertIn("sdVita3kPointAt(kVita3kDefPref)", mine)
        self.assertIn("sdAzaharPointAt(kAzaharBackBase)", mine)
        # not while the emulator runs in the look after a game
        self.assertEqual(2, len(re.findall(r"wp\.pointOnly && \(!mSdMoveQuiet \|\| !sdPkgRunning\(", mine)))

    def test_a_bring_back_keeps_internal_storage_room_for_the_system(self):
        text = self.added(SDMOVE)
        mine = self.block(text, "auto wholeAt = [&]", "if (packageInstalled(kSeedlessPkg))")
        self.assertEqual(2, mine.count("p.spare = sdInternalSpare();"))
        spare = self.block(text, "static uint64_t sdInternalSpare", "static bool sdVita3kPointAt")
        self.assertIn("1024ull * 1024 * 1024", spare)
        self.assertIn("/ 20", spare)
        job = self.added(f"{NANO}/NanoFileJob.cpp")
        self.assertIn("std::max(t.spare, kv.second.spare)", job)
        self.assertIn("uint64_t spare = 0;", self.added(f"{NANO}/NanoFileJob.h"))

    def test_the_look_after_a_game_words_a_bring_back_as_one(self):
        text = self.added(SDMOVE)
        self.assertIn("are still on the microSD card", text)
        self.assertIn("Bring them back with Game Settings > Move Emulator Files to microSD.", text)
