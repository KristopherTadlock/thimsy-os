"""hakuX's hard disk stays on internal storage when its files follow the microSD card (hakuxhdd-1..7).

The host tests run the table and the plan (NanoEmuSync: emusync::internalOnly, planSplit) and the copy
engine's relocate flag (test_nano_units). These pin what only the device runs: Nano's wiring in
NanoSdMove.cpp, that the first-boot mod writes no disk path, and that the documents say the same."""
import os
import re

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
SDMOVE = f"{NANO}/NanoSdMove.cpp"
SYNC_H = f"{NANO}/NanoEmuSync.h"
SYNC_CPP = f"{NANO}/NanoEmuSync.cpp"
JOB_H = f"{NANO}/NanoFileJob.h"
JOB_CPP = f"{NANO}/NanoFileJob.cpp"
CATALOG = f"{NANO}/NanoBiosCatalog.cpp"


def doc(name):
    return util.slurp(os.path.join(util.ROOT, name), text=True)


class HakuxHdd(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = monaudio.sections(cls.patch)

    def added(self, rel):
        self.assertIn(rel, self.sections, f"the patch doesn't change {rel}")
        return monaudio.added(self.sections[rel])

    def test_the_table_names_the_disk_and_the_states(self):
        text = self.added(SYNC_CPP)
        self.assertRegex(text, r'\{"hakux", "com\.rfandango\.haku_x", "files/native", \{"hdd", "hdd-\*", "\.restore\*"\}, \{"states"\}\}')
        self.assertIn("planSplit", self.added(SYNC_H))

    def test_the_whole_native_folder_is_never_linked_again(self):
        text = self.added(SDMOVE)
        # No addLinked call names the whole folder: only the table's linked parts (states).
        # The one call on the folder itself finishes an earlier build's move (the folder is a link then,
        # so addLinked adds only what that move left behind, never a link).
        calls = [m.start() for m in re.finditer(r"addLinked\(kHakuxNative,", text)]
        self.assertEqual(1, len(calls))
        self.assertIn("if (sp.leftoverFirst)", text[calls[0] - 200:calls[0]])
        self.assertIn('std::string(kHakuxNative) + "/" + l', text)   # the parts: each child of the table's linked list
        self.assertIn("emusync::internalOnlyFor(kHakuxPkg)", text)
        self.assertIn("split->linked", text)

    def test_the_old_link_is_replaced_after_a_verified_copy_and_the_card_copy_stays(self):
        text = self.added(SDMOVE)
        swap = text[text.index("static bool hakuxSwap"):text.index("static bool hakuxFinish")]
        self.assertLess(swap.index("sdTreeSame("), swap.index("unlinkat(files.fd, kNativeName, 0)"),
                        "the copy is checked before the link goes")
        self.assertLess(swap.index("renameat(files.fd, copyName(n).c_str(), split.fd, n.c_str())"),
                        swap.index("unlinkat(files.fd, kNativeName, 0)"))
        self.assertIn("renameat(files.fd, kSplitName, files.fd, kNativeName)", swap)
        self.assertNotIn("treeRemove(linkTarget", swap)   # the card's folder is never removed
        self.assertLess(swap.index("sdTreeSame("), swap.index("SYS_renameat2"))
        self.assertIn("RENAME_EXCHANGE", swap)   # one step, never a moment without native
        self.assertIn("opendir(linkTarget", swap)   # an unreadable card folder changes nothing
        self.assertIn("links.push_back(n)", swap)   # every other child stays reachable
        text2 = text
        self.assertIn("hakuxRestoreLeftover(*split, &relabel)", text2)
        self.assertIn("{ ss.linkTargetThere = false; break; }", text2)   # a failed lstat is not no disk
        self.assertNotIn("treeRemove(cardFrom", text)
        self.assertIn("p.relocate = true;", text)
        self.assertNotRegex(text[text.index("if (folderOk && sp.copyFromCard)"):text.index("if (folderOk && sp.linkRest)")],
                            r"p\.move = true", "the card's disk is copied, not moved")
        self.assertIn("case kGroupHakux:", text)
        self.assertIn("return hakuxFinish();", text)

    def test_a_never_started_hakux_gets_the_cards_disk_before_its_first_start(self):
        """Review 51: no `files` folder yet (hakuX never started) still makes files/native, as the app's,
        so the card's hdd is copied in (with the system's room kept on internal storage) and the states
        link is there; a folder that cannot be made changes nothing."""
        text = self.added(SDMOVE)
        block = text[text.index("if (packageInstalled(kHakuxPkg)) {"):text.index("if (mSdMoveQuiet) {")]
        self.assertIn('ss.parentThere = lstat("/data/data/com.rfandango.haku_x", &st) == 0', block)
        self.assertNotIn("ss.parentThere = lstat(kHakuxFiles", block)
        self.assertIn('folderOk = sdAppMkdirs("/data/data/com.rfandango.haku_x", kHakuxNative, &made);', block)
        self.assertLess(block.index("folderOk = sdAppMkdirs("), block.index("if (folderOk && sp.copyFromCard)"))
        self.assertIn("p.spare = sdInternalSpare();", block[block.index("if (folderOk && sp.copyFromCard)"):])
        # A file with an internal-only name on the card is linked, never a reason to keep the link for good.
        swap = text[text.index("static bool hakuxSwap"):text.index("static bool hakuxFinish")]
        self.assertIn("|| (lstat((linkTarget + \"/\" + n).c_str(), &ks) == 0 && !S_ISDIR(ks.st_mode))) {", swap)

    def test_a_never_started_hakux_links_to_the_cards_disk_until_it_is_copied(self):
        """Review 51: hakuX never started, with a hard disk on the card: `native` is first the old
        whole-folder link to the card's folder, so the copy is the migration (copied, then swapped). A
        copy left out (no room) leaves hakuX on the card's disk, as the summary says, not on a blank one
        of its own that the card's would never replace (copyNames skips a disk that is there)."""
        text = self.added(SDMOVE)
        block = text[text.index("if (packageInstalled(kHakuxPkg)) {"):text.index("if (mSdMoveQuiet) {")]
        link = block.index("&& symlink(target.c_str(), kHakuxNative) == 0")
        self.assertIn("sdHakuxDiskThere(cardNative)", block[:link])
        self.assertIn("mSdMoveAuto && !mSdMoveQuiet && lstat(kHakuxNative, &st) != 0 && errno == ENOENT", block[:link])
        self.assertIn("const std::string target = sdLinkTarget(cardNative, kHakuxPkg);", block[:link])
        self.assertLess(link, block.index("emusync::SplitState ss;"))   # planned as a link from then on

    def test_the_app_folders_are_changed_by_descriptor(self):
        """Review 51: hakuX's folders are its own, so root's chown, renames and links in them go by
        descriptor, never through a link it could put in place of a part meanwhile."""
        text = self.added(SDMOVE)
        chown = text[text.index("static void sdChownAt("):text.index("// The old whole-folder link")]
        self.assertIn("openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)", chown)
        self.assertIn("fchownat(dfd, name, uid, gid, AT_SYMLINK_NOFOLLOW)", chown)
        self.assertIn("fdopendir(fd)", chown)
        self.assertIn("nanofilejob::openNoFollow(", chown)
        self.assertNotIn("opendir(path", chown)
        self.assertNotIn("lchown(path", chown)
        swap = text[text.index("static bool hakuxSwap"):text.index("static bool hakuxFinish")]
        self.assertIn("nanofilejob::openNoFollow(kHakuxFiles, O_PATH | O_DIRECTORY)", swap)
        self.assertIn("nanofilejob::treeRemoveAt(files.fd, kSplitName)", swap)
        self.assertIn("symlinkat((linkTarget + \"/\" + l).c_str(), split.fd, l.c_str())", swap)
        self.assertIn("syscall(SYS_renameat2, files.fd, kSplitName, files.fd, kNativeName, 2", swap)
        for old in ("mkdir(kHakuxSplit", "rename(hakuxCopyName", "unlink(kHakuxNative)", "rmdir(kHakuxSplit)",
                    "treeRemove(kHakuxSplit)"):
            self.assertNotIn(old, swap)
        fin = text[text.index("static bool hakuxFinish"):text.index("// Azahar and Vita3K keep their whole user folder")]
        self.assertIn("renameat(files.fd, (\"native.\" + n + \"-new\").c_str(), native.fd, n.c_str())", fin)
        self.assertNotIn("rename(hakuxCopyName", fin)
        self.assertIn("bool treeRemoveAt(int dfd, const char* name);", self.added(JOB_H))

    def test_a_retry_finds_room_and_a_label(self):
        """Review 51: an earlier try's copy and a native.split a stop left built beside the link are
        removed on the copy's thread (not the render thread) before the room is counted; an hdd a stop
        left unlabelled is labelled again."""
        text = self.added(SDMOVE)
        block = text[text.index("if (packageInstalled(kHakuxPkg)) {"):text.index("if (mSdMoveQuiet) {")]
        self.assertIn("p.removeFirst = {hakuxCopyName(n)};", block)
        self.assertIn("if (ss.folderLink && n == copyNames.front()) p.removeFirst.push_back(kHakuxSplit);", block)
        self.assertNotIn("treeRemove(", block)
        self.assertIn("hakuxRelabel(*split, &relabel);", block)
        self.assertIn("hakuxRelabelAside(std::move(relabel));", block)
        relabel = text[text.index("static void hakuxRelabel("):text.index("static bool sdTreeSame(")]
        self.assertIn('lgetxattr(kHakuxNative, "security.selinux"', relabel)
        # What an earlier build labelled is only the folder: what is in it is looked at too.
        self.assertIn("if (hakuxLabelled(p, want, wn)", relabel)
        # A whole hard disk takes longer than the render thread may wait.
        aside = relabel[relabel.index("static void hakuxRelabelAside("):]
        self.assertIn("std::thread(", aside)
        self.assertIn("sdRelabel(p, true, 120000);", aside)   # W39-SYNC035B: restorecon through FileOps
        self.assertIn("std::vector<std::string> removeFirst;", self.added(JOB_H))
        self.assertIn("for (const auto& r : pr.removeFirst) {", self.added(JOB_CPP))

    def test_a_card_that_is_out_changes_nothing(self):
        text = self.added(SDMOVE)
        self.assertIn("ss.linkTargetThere", text)
        # Review 51: but it is said (the look after a game only logs it).
        self.assertIn("if (ss.folderLink && !ss.leftover && !ss.linkTargetThere) {", text)
        self.assertIn("sayCardOut(kGroupHakux, cardFrom);", text)
        job = self.added(JOB_H)
        self.assertIn("bool relocate = false;", job)

    def test_another_card_takes_the_old_links_place_only_with_a_disk(self):
        """Review 51: a card adopted while the card an earlier build linked `native` to is out re-points
        that whole-folder link only to a folder holding a hard disk (a copy of that card). An empty card
        would get `native` swapped for a real folder with no disk, and the disk on the card that is out
        would never be copied in: the link stays, the card-out case (hakuxhdd-3)."""
        text = self.added(SDMOVE)
        disk = text[text.index("static bool sdHakuxDiskThere("):text.index("static void emuCardLinks(")]
        self.assertIn("emusync::staysInternal(*split, e->d_name)", disk)
        self.assertIn("S_ISDIR(st.st_mode)", disk)
        self.assertIn("const std::string n = to(buf, l.first.pkg, path == hakux);", text)
        self.assertIn("if (whole && n != t && !sdHakuxDiskThere(n)) {", text)
        # the form kept in step before each start is unchanged for every link
        self.assertIn("emuCardLinks(id, [](const std::string& t, const std::string& pkg, bool) { return sdLinkTarget(t, pkg, t); });", text)

    def test_a_disk_coming_back_is_worded_as_a_bring_back(self):
        """Review 51: hakuX's disk copied from the card into internal storage is a bring-back, as Vita3K's
        and Azahar's folders are: the look after a game says it is still on the card, and a problem
        says it was not brought back to internal storage (not "left on the microSD card")."""
        text = self.added(SDMOVE)
        self.assertIn("(hakuxBack && group == kGroupHakux)", text)
        self.assertIn('mSdMoveEmuDirs["hakux-back"] = kHakuxNative;', text)
        self.assertIn("const int k = sdReturnGroup(g, p.relocate) ? 1 : 0;", text)
        self.assertIn("sdReturnGroup(p.group, hakuxBack) ? kBack : 0", text)
        self.assertEqual(2, text.count('emuMoveSummary(mFileJobProblems, mSdMoveLeftOnCard, true, !sdEmuDir(mSdMoveEmuDirs, "hakux-back").empty())')
                         + text.count('emuMoveSummary(mFileJobProblems, mSdMoveLeftOnCard, false, !sdEmuDir(mSdMoveEmuDirs, "hakux-back").empty())'))

    def test_the_link_forms_follow_the_card_for_the_parts_that_are_linked(self):
        text = self.added(SDMOVE)
        self.assertIn("for (const auto& part : split->linked)", text)
        self.assertIn("{hakuxApp.appRoot, hakux, kHakuxPkg}, part", text)

    def test_the_dashboard_c_drive_is_on_internal_storage(self):
        self.assertIn('case SLOT_HAKUX_C: return "unchanged";', self.added(CATALOG))
        self.assertIn("(the hard disk stays on internal storage)", doc("BIOS.md"))
        # The card's path is Linux's alone (CU-HAKUX-LINUX-6): named once, and as Linux's.
        parts = doc("BIOS.md").split("emulator_config/hakux/native/hdd/Partition2")
        self.assertEqual(2, len(parts))
        self.assertTrue(parts[0].endswith("Linux: `"), parts[0][-60:])

    def test_the_first_boot_mod_writes_no_disk_path(self):
        mod = util.slurp(os.path.join(util.MODS, "47-hakux-folder.sh"), text=True)
        for word in ("native", "hdd", "qcow2", "emulator_config"):
            self.assertNotIn(word, mod, f"hakuX has no setting for its disk; the mod must not name {word}")

    def test_documents(self):
        readme = doc("README.md")
        self.assertIn("hakuX's hard disk stays on internal storage", readme)
        self.assertNotIn("its `native` folder: hard disk, save", readme)
        od = doc("OWNER_DECISIONS_45.md")
        for n in range(1, 8):
            m = re.search(rf"^### hakuxhdd-{n}: .*?(?=^### |^## |\Z)", od, re.M | re.S)
            self.assertIsNotNone(m, f"OWNER_DECISIONS_45 has no hakuxhdd-{n}")
            self.assertIn("To change", m.group(0), f"hakuxhdd-{n} says how to change it")
        todo = doc("TODO.md")
        self.assertIn("hakuxhdd", todo)
        self.assertIn("hakuX's hard disk stays on internal storage", doc("sdcard_speed_findings.md"))
