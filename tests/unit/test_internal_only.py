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
        # only its own earlier .nano-new, removed on the job's thread (review 51: GBs after a power cut)
        self.assertEqual(2, mine.count("p.removeFirst = {copy};"))
        self.assertNotIn("treeRemove(", mine)
        self.assertNotIn("treeRemove(from", text)
        self.assertNotIn("treeRemove(part.first", text)
        self.assertIn("wp.cardOut", mine)
        # the copy is compared with the card's, never replaces what is there, then the rename
        put = self.block(text, "static bool sdCopyReady", "static uint64_t sdInternalSpare")
        self.assertLess(put.index("sdTreeSame(from, copy)"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertLess(put.index("sdSpot(dest) == emusync::Spot::Holds"), put.index("rmdir(dest.c_str())"))
        self.assertLess(put.index("rmdir(dest.c_str())"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertLess(put.index("sdChownTree(copy"), put.index("rename(copy.c_str(), dest.c_str())"))
        self.assertIn("sdRelabel(dest, true, 120000);", put)   # restorecon, through FileOps (W39-SYNC035B)
        self.assertNotIn("unlink(from", put)
        self.assertNotIn("sdRemoveTree(from", put)

    def test_the_emulator_is_pointed_at_the_copy_only_once_it_is_in_place(self):
        text = self.added(SDMOVE)
        vita = self.block(text, "        case kGroupVita3k: {", "        case kGroupAzahar: {")
        self.assertLess(vita.index("sdPutCopyInPlace("), vita.index("sdVita3kPointAt(it->second)"))
        self.assertIn("vita3kSetPrefPath(cfg, folder)", self.block(text, "static bool sdVita3kPointAt", "static bool sdAzaharPointAt"))
        self.assertIn("if (!sdPutCopyInPlace(", vita)
        az = self.block(text, "        case kGroupAzahar: {", "        case kGroupSeedless: {")
        self.assertLess(az.index("sdPutCopyInPlace("), az.index("sdAzaharSetDir(it->second)"))
        # Review 51: the grant (which can wait) before the renames, so only the settings write is left
        # between them and Azahar using the folder.
        self.assertLess(az.index("sdCopyReady(part.first, part.second)"), az.index("if (!sdAzaharGrantAt(it->second)) return false;"))
        self.assertLess(az.index("sdAzaharGrantAt(it->second)"), az.index("sdPutCopyInPlace("))
        grant = self.block(text, "static bool sdAzaharGrantAt", "static bool sdAzaharSetDir")
        self.assertIn('sdUriGrant(kAzaharPkg, "primary"', grant)
        point = self.block(text, "static bool sdAzaharSetDir", "static bool sdAzaharPointAt")
        self.assertIn('azaharTreeUri("primary", rel)', point)
        self.assertIn("return sdAzaharGrantAt(folder) && sdAzaharSetDir(folder);", text)
        self.assertIn("sdStopIfRunning", vita)
        self.assertIn("sdStopIfRunning", az)

    def test_a_failed_pointing_leaves_no_copy_in_place(self):
        """Review 51: the copy renamed into place goes back to its .nano-new name when the emulator
        cannot be pointed at it, where the engine removes the failed group's files."""
        text = self.added(SDMOVE)
        vita = self.block(text, "        case kGroupVita3k: {", "        case kGroupAzahar: {")
        self.assertIn("if (hadCopy) rename(dest.c_str(), copy.c_str());", vita)
        self.assertLess(vita.index("if (sdVita3kPointAt(it->second)) return true;"), vita.index("if (hadCopy) rename("))
        az = self.block(text, "        case kGroupAzahar: {", "        case kGroupSeedless: {")
        after = az[az.index("if (sdAzaharSetDir(it->second)) return true;"):]
        self.assertIn("for (const auto& d : done) rename(d.first.c_str(), d.second.c_str());", after)

    def test_planning_runs_under_the_move_lock(self):
        """Review 51: the planning removes earlier .nano-new / native.<n>-new copies and points emulators,
        so kEmuMoveLock is taken (not waited for) before any of it, and kept by the move that starts."""
        text = self.added(SDMOVE)
        start = self.block(text, "void NanoMenu::emuMoveStart() {", "bool NanoMenu::emuMoveAuto() {")
        lock = start.index("flock(moveLock.fd, LOCK_EX | LOCK_NB)")
        self.assertLess(lock, start.index("p.removeFirst = {copy};"))
        self.assertLess(lock, start.index("hakuxRecover();"))
        self.assertLess(lock, start.index("sdVita3kPointAt(kVita3kDefPref)"))
        self.assertEqual(1, start.count("open(kEmuMoveLock"))
        self.assertIn("mEmuMoveLockFd = moveLock.fd;", start)
        self.assertIn("moveLock.fd = -1;", start)

    def test_a_folder_on_a_card_that_is_out_is_said(self):
        """Review 51: Vita3K's or Azahar's folder on a card that is not in (or not readable on this one)
        changes nothing, but the move says so (the look after a game only logs it), and that notice is
        not replaced by "already on the microSD card". Re-pointing it is the owner's choice."""
        text = self.added(SDMOVE)
        mine = self.block(text, "auto wholeAt = [&]", "if (packageInstalled(kSeedlessPkg))")
        self.assertEqual(2, mine.count("if (wp.cardOut || (ws.at == emusync::DataAt::Internal && onAbsentCard(from))) sayCardOut("))
        start = self.block(text, "void NanoMenu::emuMoveStart() {", "bool NanoMenu::emuMoveAuto() {")
        say = start[start.index("auto sayCardOut = [&]"):start.index("auto onAbsentCard = [&]")]
        self.assertIn("sdMoveNotice(msg);", say)
        self.assertIn("files are on a microSD card that is not in", say)
        self.assertIn("if (!mSdMoveAdopt && !saidCardOut) sdMoveNotice(", start)

    def test_only_an_adoptions_sync_takes_the_folder_setting_from_the_card(self):
        """Review 51: a fresh install's Vita3K that first started on its own folder is not switched by
        the next sync to the card's folder (the card's copy wins with no base): syncs other than an
        adoption's keep the app's pref-path and CITRA_DIRECTORY; the move does the switching, and says so."""
        text = self.added(SDMOVE)
        keep = self.block(text, "static std::string sdKeepWholeFolder(", "// Keeps the settings in app folders")
        self.assertIn("pkg == kVita3kPkg && path == kVita3kConfig", keep)
        self.assertIn("pkg == kAzaharPkg && path == kAzaharPrefs", keep)
        self.assertIn('{"CITRA_DIRECTORY", "LIME3DS_DIRECTORY"}', keep)
        self.assertIn("if (!adopt && emusync::wholeInternalFor(it.pkg)) tc = sdKeepWholeFolder(it.pkg, f.a, tc, ta);", text)
        self.assertIn("t = sdKeepWholeFolder(it.pkg, f.a, t, appNow);", text)
        self.assertIn("if (!adopt && f.sa >= 0 && emusync::wholeInternalFor(it.pkg)) {", text)

    def test_a_finished_copy_is_compared_without_what_the_engine_skips(self):
        text = self.added(SDMOVE)
        same = self.block(text, "static bool sdTreeSame(", "static void sdChownTree(")
        self.assertIn("nanofilejob::isTempName(e->d_name)", same)
        self.assertIn("bool isTempName(const char* name);", self.added(f"{NANO}/NanoFileJob.h"))

    def test_a_problem_says_it_stays_on_the_card(self):
        text = self.added(SDMOVE)
        self.assertIn("static bool sdReturnGroup(int group, bool hakuxBack = false)", text)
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
        # Review 51: Azahar's grant can wait 20 s, never on the render thread (Nano's 8 s watchdog): on a
        # thread of its own holding a copy of the move lock; a failure is said by the home.
        az = mine[mine.index("if (wp.pointOnly && (!mSdMoveQuiet || !sdPkgRunning(kAzaharPkg)))"):]
        self.assertLess(az.index("std::thread([lockFd, quiet]()"), az.index("sdAzaharPointAt(kAzaharBackBase)"))
        self.assertIn("fcntl(moveLock.fd, F_DUPFD_CLOEXEC, 0)", az)
        self.assertIn("if (!quiet) sAzaharPointFailed = true;", az)
        tick = self.block(text, "void NanoMenu::emuSdTick() {", "const int64_t now = elapsedRealtime();")
        self.assertIn("sAzaharPointFailed.exchange(false)", tick)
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

    def test_another_card_is_not_named_for_a_folder_it_does_not_hold(self):
        """Review 51: a card adopted while the one an earlier build moved Vita3K's or Azahar's folder to is
        out names their folder only when it holds their data (a copy of that card). An empty card (or one
        with only their settings) would have the move point them at internal storage with nothing, or copy
        back only app/, and the card that is out would never be named again: it stays the card-out case."""
        text = self.added(SDMOVE)
        guard = self.block(text, "static std::string sdRepointFor(", "static bool sdHakuxDiskThere(")
        self.assertIn("emusync::wholeInternalFor(pkg)", guard)
        self.assertIn("sdWholeDataThere(pkg, now)", guard)
        self.assertIn("return text;", guard)
        data = self.block(text, "static bool sdWholeDataThere(", "static std::string sdRepointFor(")
        self.assertIn('strcasecmp(e->d_name, "app") != 0', data)   # the sync's copies are not its data
        self.assertIn("azaharMoveParts(raw,", data)
        absent = self.block(text, "static void emuRepointAbsent(const std::string& card, const std::function<bool(const std::string&)>& installed,\n"
                                  "                             std::set<std::pair<std::string, std::pair<std::string, std::string>>>* grants) {",
                            "static void emuCardLinksForm(const std::string& id) {")
        self.assertIn("const std::string n = sdRepointFor(f.second, t, id);", absent)
        # The sync's card copy coming into the app is held to the same rule (a reinstall's card win).
        self.assertEqual(2, text.count("sdRepointFor(it.pkg, cardText, cardId)"))
        self.assertNotIn("emusync::repoint(cardText", text)

    def test_azahar_is_not_started_while_its_folder_is_set_on_a_thread(self):
        """Review 51: Azahar's point-only grant runs on its own thread (never the render thread), and an overlay
        launch of Azahar waits for it, so Azahar never saves its old folder back over the write."""
        text = self.added(SDMOVE)
        self.assertIn("static std::atomic<bool> sAzaharPointing{false};", text)
        start = self.block(text, "void NanoMenu::emuMoveStart() {", "bool NanoMenu::emuMoveAuto() {")
        thread = start[start.index("sAzaharPointing = true;"):]
        self.assertLess(thread.index("std::thread([lockFd, quiet]() {"), thread.index("sAzaharPointing = false;"))
        self.assertLess(thread.index("sdAzaharPointAt(kAzaharBackBase)"), thread.index("sAzaharPointing = false;"))
        waits = self.block(text, "bool NanoMenu::overlayLaunchWaits(", "\n}\n")
        self.assertIn("if (pkg == kAzaharPkg && sAzaharPointing.load()) return true;", waits)

    def test_a_switch_to_the_from_microsd_folder_is_said(self):
        """Review 51: a bring-back into <folder>-from-microsd (the emulator's own folder holds files: a card
        of another device, Use the Card's) says the emulator now uses it and where its own folder is,
        last in the move's lines, and the look after a game offers it rather than doing it silently."""
        text = self.added(SDMOVE)
        start = self.block(text, "void NanoMenu::emuMoveStart() {", "bool NanoMenu::emuMoveAuto() {")
        self.assertIn("if (target != base) sdAskFirst.insert(kGroupVita3k);", start)
        self.assertIn("if (target != base) sdAskFirst.insert(kGroupAzahar);", start)
        self.assertIn("sdAskFirst.count(p.group) ? cap + 1 :", start)
        finish = self.block(text, "void NanoMenu::sdMoveFinish(", "void NanoMenu::sdMoveConflictDialog(")
        self.assertIn("now uses the files from the microSD card, in %s. Its own folder, %s, was kept as it was.", finish)
        self.assertIn("emusync::kReturnSuffix", finish)
        self.assertIn("sdMoveNotice(sdJoinLines(switched, \" \"));", finish)
        self.assertIn("say = sdJoinLines(switched, \" \")", finish)   # in the clash dialog too
