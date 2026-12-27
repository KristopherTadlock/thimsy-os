"""Every row of the home menu's own table (nano/NanoMenuPS3Data.h) has a setting, a branch or a page behind it.
A row is known by its English name alone, so a renamed or new row without code behind it still builds, and then
does nothing or opens "This feature is not yet implemented.", as System Settings > Storage did on both platforms.
What a page's answers do is not checked: on Android, Yes on Restore Default Settings only closes the page until
the check on the Cube (CU-SEAM-SYS-10).

The menu needs the Android tree to build, so the table and what answers each row are read from the source.
"""
import os
import re
import unittest

from tests import util
from tests.unit import test_dual_screen as dual

TEXT = r'"((?:[^"\\]|\\.)*)"'
ROW = re.compile(r"^\s*\{" + TEXT + r",-?\d+,.*?,([012]),(?:nullptr,0|PS3CH\((\w+)\))\},?\s*(?://.*)?$", re.M)
# Settings > Display > External Display is built by buildExternalDisplaySubmenu, whose rows are its own kind.
BUILT = "kExternalDisplayCh"


def read(name):
    return util.slurp(os.path.join(util.ROOT, "nano", name), text=True)


def shipped(text):
    """TEXT without the parts NANO_XMB_HIDE_LEGACY leaves out."""
    kept, stack = [], []
    for line in text.split("\n"):
        if re.match(r"#\s*if", line):
            stack.append(not line.startswith("#if !NANO_XMB_HIDE_LEGACY"))
        elif re.match(r"#\s*else", line):
            stack[-1] = not stack[-1]
        elif re.match(r"#\s*endif", line):
            stack.pop()
        elif all(stack):
            kept.append(line)
    return "\n".join(kept)


def leaves(data):
    """(path, name, action) of every row that opens no submenu; the path is makeDataItem's id for it."""
    data = shipped(data)
    macro = re.search(r"#define NANO_SCREENCAL_ROWS\(WHICH\)((?:.*\\\n)+.*\n)", data)
    rows = macro.group(1).replace("\\\n", "\n")
    data = re.sub(r'NANO_SCREENCAL_ROWS\("\w+"\)', lambda _: rows, data.replace(macro.group(0), ""))
    tables = {}
    for m in re.finditer(r"Ps3DataItem (\w+)\[\] = \{(.*?)\n\};", data, re.S):
        tables[m.group(1)] = ROW.findall(m.group(2))
        starts = len(re.findall(r'^\s*\{"', m.group(2), re.M))
        assert starts == len(tables[m.group(1)]), f"{m.group(1)}: a row this test cannot read"
    found = []

    def walk(table, path):
        for name, action, children in tables[table]:
            if children == BUILT:
                continue
            if children:
                walk(children, f"{path}/{name}")
            else:
                found.append((f"{path}/{name}", name, int(action)))
    for cat, table in re.findall(r'^\s*\{"(\w+)",\s*"\w+",\s*\d,\s*(k\w+),', data, re.M):
        walk(table, cat)
    return found


class MenuRows(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read("NanoMenuPS3Menu.cpp")
        cls.data = read("NanoMenuPS3Data.h")
        start = cls.menu.index("static const Ps3SettingBinding kPs3Bindings[] = {")
        cls.bindings = set(re.findall(r"^\s*\{" + TEXT + r",\s*SettingSource::",
                                      cls.menu[start:cls.menu.index("\n};\n", start)], re.M))

    def binding(self, path, name):
        """ps3BindingForItem: a binding named by its path first, else one by the row's name."""
        for label in self.bindings:
            if "/" in label and path.endswith("/" + label):
                return label
        return name if name in self.bindings else None

    def nowhere(self, data):
        start = self.menu.index("        case PS3_DATA_LEAF: {")
        end = self.menu.index("            if (it.action == 1) openPs3Dialog(it);", start)
        branches = set(re.findall(r"it\.label == " + TEXT, self.menu[start:end]))
        dialog = dual.function(self.menu, "void NanoMenu::openPs3Dialog(const Ps3Item& it) {")
        pages = set(re.findall(r"\bn == " + TEXT, dialog[:dialog.index("// Fullscreen dialog page")]))
        start = self.menu.index("static const Ps3DlgTemplate kPs3DlgTemplates[] = {")
        pages |= set(re.findall(r"^  \{" + TEXT + ",", self.menu[start:self.menu.index("\n};\n", start)], re.M))
        found = []
        for path, name, action in leaves(data):
            if not (name in branches or self.binding(path, name) or action == 1 and name in pages):
                found.append(path)
        return found

    def test_every_row_leads_somewhere(self):
        self.assertGreater(len(leaves(self.data)), 200)
        self.assertEqual(self.nowhere(self.data), [])

    def test_a_renamed_row_is_caught(self):
        renamed = self.data.replace('{"Rescan Games",', '{"Scan Games Again",')
        self.assertNotEqual(renamed, self.data)
        self.assertEqual(self.nowhere(renamed), ["settings/Game Settings/Scan Games Again"])

    def test_storage_shows_the_space(self):
        """Its page and System Information's last lines are the same text."""
        dialog = dual.function(self.menu, "void NanoMenu::openPs3Dialog(const Ps3Item& it) {")
        self.assertRegex(dialog, r'n == "Storage"\) \{\s+mPs3DlgBody = buildStorageBody\(\);')
        settings = read("NanoMenuSettings.cpp")
        self.assertIn("buildStorageBody()", dual.function(settings, "std::string NanoMenu::buildSysInfoBody() {"))
        body = dual.function(settings, "std::string NanoMenu::buildStorageBody() {")
        self.assertIn("nanoseam::deviceinfo::storagePlaces()", body)
        self.assertIn('trDyn("%.1f GB free of %.1f GB")', body)

    def test_internet_radio_in_music_shows_no_on_or_off(self):
        """The row that opens the stations has the name of the setting that shows or hides it."""
        rows = [row for row in leaves(self.data) if row[1] == "Internet Radio"]
        self.assertEqual({path: self.binding(path, name) for path, name, _ in rows},
                         {"music/Internet Radio": None,
                          "settings/Music Settings/Internet Radio": "Music Settings/Internet Radio"})

    def test_media_folders_opens_its_own_columns_folders(self):
        """One such row in each of the three categories; the column decides whose folder list opens."""
        self.assertEqual([path for path, name, _ in leaves(self.data) if name == "Media Folders"],
                         ["photo/Media Folders", "music/Media Folders", "video/Media Folders"])
        for column, opens in (("Photo", "photoOpenFolders"), ("Music", "musicOpenFolders"),
                              ("Video", "videoOpenFolders")):
            self.assertIn(f'if (in{column}Cat && it.label == "Media Folders") {{ {opens}(); return; }}', self.menu)

    def test_a_row_hidden_under_its_old_name_stays_hidden(self):
        """hiddenItems (nano_categories.json) goes through currentRowId, whose new names are rows of the table
        and whose old ones are not; the renames themselves are menu_rows_caps_test.cpp's."""
        load = dual.function(self.menu, "void NanoMenu::loadCatOrder() {")
        self.assertRegex(load, r"const std::string id = menurows::currentRowId\(hv\.asString\(\)\);.*\n"
                               r"\s+if \(!id\.empty\(\)\) mHiddenItems\.insert\(id\);")
        rename = dual.function(read("NanoMenuRowRules.h"), "inline std::string currentRowId(std::string id) {")
        renamed = re.findall(r'\{"/([^"]+)", "/([^"]+)"\}', rename)
        self.assertIn(("Search for Media Servers", "Media Folders"), renamed)
        for old, new in renamed:
            self.assertIn('{"%s",' % new, self.data)
            self.assertNotIn('{"%s",' % old, self.data)

    def test_system_language_over_a_game_says_why_not(self):
        self.assertRegex(self.menu, r'if \(liveAppBehind\) photoShowBanner\(trDyn\("Close the game first\."\)\);\s+'
                                    r"else openLanguagePicker\(\);")


if __name__ == "__main__":
    unittest.main()
