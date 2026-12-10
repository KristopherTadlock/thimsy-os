"""hakuX's hard disk stays on internal storage when its files follow the microSD card (hakuxhdd-1..7).

The host tests run the table and the plan (NanoEmuSync: emusync::internalOnly, planSplit) and the copy
engine's relocate flag (test_nano_units). These pin what only the device runs: Nano's wiring in
NanoSdMove.cpp, that the first-boot mod writes no disk path, and that the documents say the same."""
import os
import re

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
NANO = "frameworks/base/cmds/gammaos-nano"
SDMOVE = f"{NANO}/NanoSdMove.cpp"
SYNC_H = f"{NANO}/NanoEmuSync.h"
SYNC_CPP = f"{NANO}/NanoEmuSync.cpp"
JOB_H = f"{NANO}/NanoFileJob.h"
CATALOG = f"{NANO}/NanoBiosCatalog.cpp"


def doc(name):
    return util.slurp(os.path.join(util.ROOT, name), text=True)


class HakuxHdd(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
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
        self.assertLess(swap.index("sdTreeSame("), swap.index("unlink(kHakuxNative)"),
                        "the copy is checked before the link goes")
        self.assertLess(swap.index("rename(hakuxCopyName(n)"), swap.index("unlink(kHakuxNative)"))
        self.assertIn("rename(kHakuxSplit, kHakuxNative)", swap)
        self.assertNotIn("treeRemove(linkTarget", swap)   # the card's folder is never removed
        self.assertLess(swap.index("sdTreeSame("), swap.index("SYS_renameat2"))
        self.assertIn("RENAME_EXCHANGE", swap)   # one step, never a moment without native
        self.assertIn("opendir(linkTarget", swap)   # an unreadable card folder changes nothing
        self.assertIn("links.push_back(n)", swap)   # every other child stays reachable
        text2 = text
        self.assertIn("hakuxRestoreLeftover(*split)", text2)
        self.assertIn("{ ss.linkTargetThere = false; break; }", text2)   # a failed lstat is not no disk
        self.assertNotIn("treeRemove(cardFrom", text)
        self.assertIn("p.relocate = true;", text)
        self.assertNotRegex(text[text.index("if (sp.copyFromCard)"):text.index("if (sp.linkRest)")],
                            r"p\.move = true", "the card's disk is copied, not moved")
        self.assertIn("case kGroupHakux:", text)
        self.assertIn("return hakuxFinish();", text)

    def test_a_card_that_is_out_changes_nothing(self):
        text = self.added(SDMOVE)
        self.assertIn("ss.linkTargetThere", text)
        job = self.added(JOB_H)
        self.assertIn("bool relocate = false;", job)

    def test_the_link_forms_follow_the_card_for_the_parts_that_are_linked(self):
        text = self.added(SDMOVE)
        self.assertIn("for (const auto& part : split->linked)", text)
        self.assertIn("{hakuxApp.appRoot, hakux, kHakuxPkg}, part", text)

    def test_the_dashboard_c_drive_is_on_internal_storage(self):
        self.assertIn('case SLOT_HAKUX_C: return "unchanged";', self.added(CATALOG))
        self.assertIn("(the hard disk stays on internal storage)", doc("BIOS.md"))
        self.assertNotIn("emulator_config/hakux/native/hdd/Partition2", doc("BIOS.md"))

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
