"""RetroArch's own menu combo following the hotkey combo (hotkey_combo_plan.md D6): Nano's
raComboSync (NanoHotkeys.cpp, as the patch ships it), built with g++ beside
tests/fixtures/nano_hotkeys and run over real config files; and Thimsy's default for it, L1 + R1 + Start +
Select. On Linux a config gets it once from the shipped profile's rule. On Android it goes with RetroArch's
Select hotkeys, which would block it: in the image's config (scripts/ra_menu_combo.py) and once in one that is
there already (NanoRaConfig.cpp raMenuComboOnce, NanoRaConfig_test.cpp RaMenuOnce). The rules for one pass are also held to
the devkeys cases (NanoHotkeyCombo.h raComboPass, test_nano_units.py test_hotkey_combo).
"""
import json
import os
import re
import shutil
import sys

from tests import util
from tests.unit import test_nano_units as units

FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
TESTS = ("RaMenuCombo.MovesToHoldStartAndBack", "RaMenuCombo.UniversalHotkeysOffPutsItBack",
         "RaMenuCombo.ACopyOfAMovedConfigIsPutBack", "RaMenuCombo.TheUsersValuesStay",
         "RaMenuCombo.TheMarkerWaitsForACardThatIsOut", "RaMenuCombo.ProvisioningAsksForEachConfigOnce",
         "RaMenuCombo.NotWhileRetroArchRuns", "RaMenuCombo.NotWhileRetroArchIsBeingLaunched",
         "RaMenuCombo.NoStickClicksKeepsItWhereRetroArchShipsIt",
         "RaMenuDefault.RetroArchsOwnBecomesL1R1StartSelectOnce",
         "RaMenuDefault.TheSevenNanoMovedBecomesItTooAndTheMarkerGoes",
         "RaMenuDefault.TheUsersOwnValuesStay", "RaMenuDefault.L3R3PickedLaterStillMoves",
         "RaMenuDefault.NotWhileRetroArchRuns", "RaMenuDefault.WithUniversalHotkeysAndControllerEnableOff",
         "RaMenuDefault.LinuxAlsoTakesNoneAndAMissingLineOnce", "RaMenuDefault.TheRightButtonConfirmsOnce",
         "CoreOptions.AMissingFileIsMadeWithTheValue", "CoreOptions.TheUsersValueStays",
         "CoreOptions.NotWhileRetroArchRunsButWithHotkeysOff")


sys.path.insert(0, os.path.join(util.ROOT, "scripts"))
import check_player_provisioning as checker  # noqa: E402
import ra_menu_combo  # noqa: E402

KEY = "input_menu_toggle_gamepad_combo"
SHIPPED = "nano/test/fixtures/buttonmap/retroarch/shipped/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg"


def shipped(*without):
    """The payload's pad hotkeys (without the ones named) among settings of other kinds."""
    return ("input_player1_l_btn = \"102\"\ninput_save_state = \"f2\"\ninput_load_state = \"f4\"\n"
            + "".join('%s = "%s"\n' % kv for kv in ra_menu_combo.SHIPPED if kv[0] not in without)
            + 'input_hold_fast_forward_btn = "nul"\n%s = "2"\nvideo_smooth = "false"\n' % KEY)


def rule_profile(rel):
    """A profile with only the menu combo's rule of the shipped one, its file left for the test to name."""
    with open(os.path.join(util.ROOT, *rel.split("/")), encoding="utf-8") as f:
        profile = json.load(f)
    rule, = [r for r in profile["provision"] if KEY in r.get("values", {})]
    return json.dumps({"id": "retroarch", "packages": ["com.retroarch.aarch64"],
                       "provision": [dict(rule, file="@DEF@")]})


class Sync(util.TestCase):
    def test_linux_has_the_default(self):
        """The profile's rule brings 3 to a config that is there already (its first boot's file has it:
        linux/tests/test_retroarch_config.py)."""
        rule, = json.loads(rule_profile("mods/hotkeys/linux/retroarch.json"))["provision"]
        self.assertEqual((rule["mode"], rule["always"]), ("onceIfDefault", True))
        self.assertEqual(rule["values"], {KEY: "3", "menu_swap_ok_cancel_buttons": "false"})
        header = util.slurp(os.path.join(util.ROOT, "nano", "NanoHotkeyCombo.h"), text=True)
        self.assertIn('kRaComboDefault = "3";', header)

    def test_ra_menu_combo_sync(self):
        """2 becomes 7 while the combo is L3 + R3 and Universal Hotkeys is on, and comes back when
        either changes, in RetroArch's default config and the one its launches pass. A copy of a
        moved config (RetroArch's folder moved to the card, or back) is put back too: the marker is
        one for all the files. The user's own values stay, and nothing is done while RetroArch runs. On a
        device without stick clicks a stored L3 + R3 is Start + Select, so nothing moves."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("ra_combo")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "ra_combo_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"),
                                os.path.join(work, "NanoProvisionFile.cpp")] + util.nano_rust(work) + ["-o", exe], timeout=300))
        cfgs = self.path("cfgs")
        os.makedirs(cfgs)
        proc = self.assertOk(util.run([exe], env=dict(
            os.environ, THIMSY_WORK=os.path.realpath(cfgs),
            THIMSY_LINUX_RULE=rule_profile("mods/hotkeys/linux/retroarch.json"))))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in TESTS:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))


class Image(util.TestCase):
    """Android's image: RetroArch's menu on L1 + R1 + Start + Select, without the Select hotkeys that block it."""

    def run_step(self, text):
        cfg = self.path("retroarch.cfg")
        with open(cfg, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        self.assertOk(util.run_script("ra_menu_combo", cfg))
        with open(cfg, encoding="utf-8", newline="") as f:
            return f.read()

    def test_the_payloads_config(self):
        """The combo is 3, the hotkey button and every pad hotkey are off, the two that a controller's autoconfig
        profile could bring back on a button no pad has, and the config is marked as settled. The
        keyboard hotkeys (which Thimsy's own hotkeys press), the players' binds and the rest stay."""
        off = "".join('%s = "%s"\n' % (k, "1000" if k in ra_menu_combo.BLOCKED else "nul")
                      for k, _v in ra_menu_combo.SHIPPED)
        want = ('input_player1_l_btn = "102"\ninput_save_state = "f2"\ninput_load_state = "f4"\n' + off
                + 'input_hold_fast_forward_btn = "nul"\n%s = "3"\nvideo_smooth = "false"\n' % KEY
                + 'thimsy_menu_combo_set = "true"\n')
        got = self.run_step(shipped())
        self.assertEqual(got, want)
        self.assertEqual(ra_menu_combo.problems(got), [])
        self.assertEqual(self.run_step(got), want)   # a second run changes nothing

    def test_the_fixture_of_the_shipped_config(self):
        """The lines of it the button map's tests have: Select is the hotkey button and L3 + R3 the menu there."""
        text = util.slurp(os.path.join(util.ROOT, *SHIPPED.split("/")), text=True)
        self.assertIn('input_enable_hotkey_btn = "109"\n', text)
        self.assertIn('%s = "2"\n' % KEY, text)
        for line in text.splitlines():
            key, value = ra_menu_combo.setting(line)
            if key and ra_menu_combo.pad_hotkey(key) and ra_menu_combo.bound(value):
                self.assertIn((key, value), ra_menu_combo.SHIPPED)
        self.assertEqual(ra_menu_combo.problems(self.run_step(text)), [])

    def test_a_hotkey_the_payload_gains(self):
        """A pad hotkey this list does not know, or on a mouse button, is taken out too."""
        got = self.run_step(shipped() + 'input_pause_toggle_btn = "106"\ninput_ai_service_mbtn = "2"')
        self.assertIn('input_pause_toggle_btn = "nul"\ninput_ai_service_mbtn = "nul"\nthimsy_', got)

    def test_no_autoconfig_profile_brings_its_own(self):
        """RetroArch takes a "nul" hotkey from the controller's autoconfig profile. The menu's and fast forward's,
        which some profiles have, are off for good: also where the config had them off, or no line."""
        for text in (shipped().replace('input_menu_toggle_btn = "189"', 'input_menu_toggle_btn = "nul"'),
                     shipped("input_menu_toggle_btn", "input_toggle_fast_forward_btn")):
            got = self.run_step(text)
            for key in ra_menu_combo.BLOCKED:
                self.assertEqual(got.count('%s = "1000"\n' % key), 1)
            self.assertEqual(ra_menu_combo.problems(got), [])
            says, = ra_menu_combo.problems(got.replace('input_menu_toggle_btn = "1000"', 'input_menu_toggle_btn = "nul"'))
            self.assertIn("autoconfig profile", says)

    def test_a_config_without_the_combo(self):
        got = self.run_step('video_smooth = "false"\n')
        self.assertEqual(got, 'video_smooth = "false"\n%s = "3"\ninput_menu_toggle_btn = "1000"\n'
                              'input_toggle_fast_forward_btn = "1000"\nthimsy_menu_combo_set = "true"\n' % KEY)

    def test_what_must_not_ship(self):
        """The combo beside a hotkey button that is one of its four, and a pad hotkey with no hotkey button."""
        combo = '%s = "3"\ninput_toggle_fast_forward_btn = "1000"\n' % KEY
        for button in ("102", "103", "108", "109"):
            says, = ra_menu_combo.problems(combo + 'input_enable_hotkey_btn = "%s"\n' % button)
            self.assertIn("the menu does not open", says)
        self.assertEqual(ra_menu_combo.problems(combo + 'input_enable_hotkey_btn = "110"\n'), [])
        for bind in ('input_rewind_btn = "97"', 'input_save_state_axis = "+7"', 'input_menu_toggle_btn = "189"',
                     'input_screenshot_mbtn = "2"'):
            says, = ra_menu_combo.problems(combo + bind + '\ninput_menu_toggle_btn = "1000"\n')
            self.assertIn("fires on its own", says)
        self.assertEqual(ra_menu_combo.problems(shipped()), [])   # as before: guarded, and the combo is 2

    def test_nano_has_the_same_list(self):
        """What Nano takes for Thimsy's own on an install that is there already, and the mark both leave."""
        cpp = util.slurp(os.path.join(util.ROOT, "nano", "NanoRaConfig.cpp"), text=True)
        table = cpp[cpp.index("kRaShippedHotkeys[] = {"):]
        table = table[:table.index("};")]
        self.assertEqual(tuple(re.findall(r'\{"(\w+)", "([^"]+)"\}', table)), ra_menu_combo.SHIPPED)
        header = util.slurp(os.path.join(util.ROOT, "nano", "NanoRaConfig.h"), text=True)
        self.assertIn('kRaMenuSetKey = "%s";' % ra_menu_combo.MARK, header)
        self.assertIn('kRaNoButton = "%s";' % ra_menu_combo.NO_BUTTON, header)
        self.assertIn('kRaBlockedHotkeys[] = {"%s"};' % '", "'.join(ra_menu_combo.BLOCKED), header)

    def test_emulator_support_does_not_promise_retroarchs_combo(self):
        """Settings > Hotkeys > Emulator Support says the four buttons where Thimsy sends the key. RetroArch's
        combo is its own setting and may be another: the button map shows what it is."""
        cpp = util.slurp(os.path.join(util.ROOT, "nano", "NanoMenuPS3Menu.cpp"), text=True)
        build = cpp[cpp.index("void NanoMenu::buildGpHotkeySupport("):]
        build = build[:build.index("\n}\n")]
        self.assertIn('if (menu && bmap::menuDriverIsKey(menu->getString("driver")))\n            it.desc += " (" + '
                      'bmap::translate("L1 + R1 + Start + Select"', build)
        self.assertNotIn("menu_elsewhere", build)

    def test_a_card_that_comes_in_later_is_settled_before_a_game(self):
        """Nano's watcher of RetroArch's config asks for the sync, which has the once-only step too
        (NanoRaConfig_test ACardThatComesInLaterIsSettledByTheSync), as launches change to a card's config."""
        cpp = util.slurp(os.path.join(util.ROOT, "nano", "NanoMenuPS3Folder.cpp"), text=True)
        watch = cpp[cpp.index("void NanoMenu::retroarchConfigWatchStart() {"):]
        watch = watch[:watch.index("\n}\n")]
        self.assertRegex(watch, r"if \(cfg != seen && [^\n]*kRaDefCfgDir\) != 0\) nanohotkeys::raComboSync\(\);\n\s*seen = cfg;")


class Check(util.TestCase):
    """scripts/check_player_provisioning.py's check of it fails on each mistake."""

    def tree(self, rel=None, change=None):
        root = self.path("root")
        shutil.rmtree(root, ignore_errors=True)
        for name in ("mods/10-update-emulators.sh", "mods/hotkeys/retroarch.json"):
            to = os.path.join(root, *name.split("/"))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            text = util.slurp(os.path.join(util.ROOT, *name.split("/")), text=True)
            if name == rel:
                new = change(text)
                self.assertNotEqual(new, text)
                text = new
            with open(to, "w", encoding="utf-8", newline="") as f:
                f.write(text)
        return root

    def test_the_shipped_files(self):
        self.assertEqual(checker.check_retroarch_menu_combo(self.tree()), 0)

    def test_the_image_without_the_step(self):
        root = self.tree("mods/10-update-emulators.sh", lambda t: t.replace("ra_menu_combo.py", "gone.py"))
        self.assertGreater(checker.check_retroarch_menu_combo(root), 0)

    def test_the_step_before_the_trigger_keys(self):
        def first(text):
            at = text.index('python3 -I "$MODS/../scripts/ra_menu_combo.py"')
            end = text.index('retroarch.cfg"\n', at) + len('retroarch.cfg"\n')
            step, rest = text[at:end], text[:at] + text[end:]
            start = rest.index("python3 -I - ")
            return rest[:start] + step + rest[start:]
        self.assertGreater(checker.check_retroarch_menu_combo(self.tree("mods/10-update-emulators.sh", first)), 0)

    def test_a_rule_that_sets_a_part_of_it(self):
        for key in (KEY, "input_enable_hotkey_btn", "input_save_state_axis"):
            def rule(text, key=key):
                profile = json.loads(text)
                profile["provision"].append({"file": "/x", "format": "cfg", "mode": "once", "values": {key: "3"}})
                return json.dumps(profile)
            self.assertGreater(checker.check_retroarch_menu_combo(self.tree("mods/hotkeys/retroarch.json", rule)), 0)

    def test_the_step_leaves_a_half_of_it(self):
        """The combo changed alone (the hotkey button stays), and the hotkey button taken alone."""
        made = ra_menu_combo.set_up
        for half in (lambda t: (t.replace('%s = "2"' % KEY, '%s = "3"' % KEY), []),
                     lambda t: (t.replace('input_enable_hotkey_btn = "109"', 'input_enable_hotkey_btn = "nul"')
                                 .replace('%s = "2"' % KEY, '%s = "3"' % KEY), [])):
            ra_menu_combo.set_up = half
            try:
                self.assertGreater(checker.check_retroarch_menu_combo(self.tree()), 0)
            finally:
                ra_menu_combo.set_up = made
