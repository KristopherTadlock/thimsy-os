"""Developer Options > Debugging Password (CU-DEBUG-PASSWORD): the menu's side of it.

The gate, the texts for each end and the row's rule run in nano/test/unit (NanoDebugGate_test.cpp,
menu_rows_caps_test.cpp), the seam in nano/platform/linux/tests/debug_seam_test.cpp. The menu sources
need the whole Nano (EGL, the platform), so, as test_rows_caps.py does, what they ask is read here: a row
that is not dispatched would open an empty Not Set / Set chooser whose write is refused.
"""
import json
import os
import re
import unittest

from tests import util
from tests.unit import test_dual_screen as dual

NANO = os.path.join(util.ROOT, "nano")


def read(name):
    return util.slurp(os.path.join(NANO, name), text=True)


class DebugPasswordRow(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read("NanoMenuPS3Menu.cpp")
        cls.tree = read("NanoMenuSettingsTree.cpp")
        cls.settings = read("NanoMenuSettings.cpp")

    def test_a_opens_the_keyboard_in_every_theme(self):
        """Before the chooser is filled: the row has no choices of its own."""
        self.assertIn('{"Debugging Password", SettingSource::kProp, nanodebug::kPasswordKey, "0", "0:Not Set,1:Set"},',
                      self.menu)
        body = dual.function(self.menu, "void NanoMenu::openBoundChooser(const Ps3SettingBinding* b) {")
        ask = "if (!strcmp(b->key, nanodebug::kPasswordKey)) { debugPasswordAsk(); return; }"
        self.assertIn(ask, body)
        self.assertLess(body.index(ask), body.index("mPs3DlgActive = true;"))
        self.assertEqual(body.index(ask), body.index("if ("))   # the first thing it asks

    def test_a_opens_the_keyboard_in_the_settings_tree(self):
        self.assertIn('b.action("debug_password", "Debugging Password",', self.tree)
        body = dual.function(self.tree, "void NanoMenu::handleSettingsTreeSelect() {")
        self.assertRegex(body, r'else if \(node\.id == "debug_password"\) \{\s+debugPasswordAsk\(\);')
        self.assertIn('if (id == "debug_password") return platform.has(nanoplat::Cap::DebugPassword);',
                      dual.function(self.tree, "static bool settingsActionAvailable(const std::string& id) {"))

    def test_the_keyboards_text_goes_to_the_gate(self):
        ask = dual.function(self.settings, "void NanoMenu::debugPasswordAsk() {")
        self.assertLess(ask.index("mDebugGate.ask()"), ask.index("openOskForPassword("))
        self.assertIn("if (debugPasswordSubmit(pw))", ask)
        submit = dual.function(self.settings, "bool NanoMenu::debugPasswordSubmit(const std::string& password) {")
        self.assertIn("return nanoseam::debug::setPassword(p);", submit)

    def test_every_end_says_the_gates_notice_and_reads_the_value_again(self):
        self.assertIn("    debugGateTick();", read("NanoMenuRender.cpp"))
        tick = dual.function(self.settings, "void NanoMenu::debugGateTick() {")
        self.assertIn('nanodebug::noticeFor(t, readSettingValue(SettingSource::kProp, nanodebug::kPasswordKey, "0") '
                      '== "1");', tick)
        refresh = tick[tick.index("if (n.refresh) {"):tick.index("if (*n.title)")]
        for step in ('mPs3BindCache.erase("Debugging Password");', "refreshBoundValuesInStack();",
                     "startSettingsValueRefresh();"):
            self.assertIn(step, refresh)
        self.assertIn('showXmbMessage(trDyn(n.title), *n.text ? trDyn(n.text) : "", n.frames);', tick)

    def test_every_notice_has_its_translations(self):
        """noticeFor returns its texts, so nano/test/i18n_check.py's trDyn() literals miss them."""
        body = dual.function(read("NanoDebugGate.h"), "inline Notice noticeFor(Gate::Tick t, bool passwordOwn) {")
        texts = {t for t in re.findall(r'"([^"]*)"', body) if t}
        self.assertEqual(len(texts), 8)
        folder = os.path.join(NANO, "ps3xmb", "i18n")
        files = [f for f in os.listdir(folder) if f.endswith(".json")]
        self.assertGreater(len(files), 15)
        for name in files:
            table = json.loads(util.slurp(os.path.join(folder, name), text=True))
            for text in texts:
                self.assertTrue(table.get(text), "%s: %s" % (name, text))

    def test_home_categories_lists_no_row_the_platform_lacks(self):
        """Theme Settings > Home Categories > Settings lists the static table's rows by itself: on Android it
        offered to hide Debugging Password, a row that is never there."""
        body = dual.function(
            self.menu, "void NanoMenu::buildCatItemVisibilityList(const std::string& catId, Ps3Level& out) {")
        check = "if (!ps3DataRowAvailable(d.name)) continue;"
        self.assertIn(check, body)
        self.assertLess(body.index(check), body.index("out.items.push_back(it);"))
        self.assertLess(body.index(check), body.index("emit(d.children,"))


if __name__ == "__main__":
    unittest.main()
