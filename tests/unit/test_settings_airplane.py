"""Settings > Network & Internet > Airplane Mode turns the radios, as the Quick Menu's Airplane Mode
does (owner's answer of 2026-12-11; Thimsy Linux's PARITY PA-89). The Settings tree's toggle used to
store global airplane_mode_on only, which turns no radio: Android's connectivity service turns the
radios on its broadcast, which `cmd connectivity airplane-mode` sends. The toggle now runs that
command after its write, off the render thread.

The source is what patches/thimsy/0001-thimsy.patch leaves in NanoMenuSettingsTree.cpp.
"""
from tests import util
from tests.unit import test_screen_arrangement as arrangement

REL_TREE = "frameworks/base/cmds/gammaos-nano/NanoMenuSettingsTree.cpp"


class SettingsTreeAirplaneMode(util.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(arrangement.PATCH, encoding="utf-8") as f:
            cls.post = arrangement.section_post(f.read(), REL_TREE)

    def toggle(self):
        # settingsToggleValue from its new value to the ROM rescan that follows the write.
        return arrangement.block(self.post, 'newVal = isOn ? "0" : "1";', "// ROM scan-behaviour")

    def test_the_toggle_runs_the_quick_menus_command_after_its_write(self):
        body = self.toggle()
        self.assertIn('if (n.key == "airplane_mode_on")', body)
        on = body.index("cmd connectivity airplane-mode enable 2>/dev/null")
        off = body.index("cmd connectivity airplane-mode disable 2>/dev/null")
        write = body.index("writeSettingValue(n.source, n.key, newVal);")
        self.assertLess(write, min(on, off))

    def test_the_stored_value_decides_one_toggle_at_a_time(self):
        # Review 52: each thread applies airplane_mode_on as it is when it runs, one at a time, so two quick
        # toggles can't leave the radios the opposite of the row. On (1) enables airplane mode.
        body = self.toggle()
        self.assertIn("static std::mutex order;\n            std::lock_guard<std::mutex> lk(order);", body)
        self.assertIn('if [ \\"$(settings get global airplane_mode_on 2>/dev/null)\\" = 1 ]; then "\n'
                      '                   "cmd connectivity airplane-mode enable 2>/dev/null; "\n'
                      '                   "else cmd connectivity airplane-mode disable 2>/dev/null; fi"', body)

    def test_the_command_runs_off_the_render_thread(self):
        self.assertIn("std::thread([] {", self.toggle())
        self.assertIn("}).detach();", self.toggle())
