"""mods/device-keys.json, and PhoneWindowManager's resolver for it (ThimsyDeviceKeys.java).

Nano's resolver (NanoDeviceKeys.cpp) is tested in AOSP (gammaos_nano_unit_tests) on the same
fixture cases the Java one runs here, so the two pick the same keys. So is the hotkey combo
(hotkey_combo_plan.md): what persist.gammaos.hotkeys.combo resolves to and the chord over a game
(NanoHotkeyCombo.h, also run on the host by test_nano_units). ThimsyDeviceKeys.java and Nano's
cases are the ones the Thimsy patch ships.
"""
import json
import os
import re
import tempfile

from tests import util
from tests.unit import test_chord_release as chord_release
from tests.unit import test_screen_arrangement as arrangement

TABLE = os.path.join(util.MODS, "device-keys.json")
POLICY_REL = "frameworks/base/services/core/java/com/android/server/policy/ThimsyDeviceKeys.java"
NANO_FIXTURES_REL = "frameworks/base/cmds/gammaos-nano/test/fixtures/devkeys/"
ORG_JSON = os.path.join(util.AOSP, "libcore/json/src/main/java/org/json")
PADS = os.path.join(util.ROOT, "nano/ps3xmb/buttonmap/pads.json")
KL_02FD_REL = "frameworks/base/data/keyboards/Vendor_045e_Product_02fd.kl"
CASES = os.path.join(util.TESTS, "fixtures/device_keys/cases.json")
CHECK = os.path.join(util.TESTS, "fixtures/device_keys/DeviceKeysCheck.java")
TRIGGER_CASES = os.path.join(util.TESTS, "fixtures/device_keys/trigger_keys.json")
OTHER_CASES = os.path.join(util.TESTS, "fixtures/device_keys/other_controller.json")
PLAYER_CASES = os.path.join(util.TESTS, "fixtures/device_keys/player_one.json")
PLAYER_CHECK = os.path.join(util.TESTS, "fixtures/device_keys/PlayerOneCheck.java")
FN_HOLD_CASES = os.path.join(util.TESTS, "fixtures/device_keys/fn_hold.json")
PWM_REL = "frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"
# What an entry, one of its keys and its match may name (HOTKEYS.md, How a device's buttons are found): the
# readers drop a name they don't know without a word, so a slip would lose the device its buttons.
ENTRY_FIELDS = {"id", "name", "soc", "match", "function", "back", "fallback", "stick_clicks", "sticks",
                "built_in_pad", "verified"}
KEY_FIELDS = {"label", "prompt", "linux", "android", "gamepad_only"}
MATCH_PROP = r"^ro\.(gammaos\.device|board\.platform|product\.(vendor|odm|odm_dlkm)\.(model|manufacturer))$"
FIELDS = ("id", "function_linux", "function_android", "gamepad_only", "back_linux", "shared_back")

# The annotations libcore's org.json carries, so it compiles on its own.
TYPE_USE = ("@java.lang.annotation.Target({java.lang.annotation.ElementType.TYPE_USE, "
            "java.lang.annotation.ElementType.PARAMETER, java.lang.annotation.ElementType.METHOD, "
            "java.lang.annotation.ElementType.FIELD})\n")
STUBS = {
    "android/annotation/SystemApi.java":
        "package android.annotation;\n"
        "public @interface SystemApi { enum Client { PRIVILEGED_APPS, MODULE_LIBRARIES, SYSTEM_SERVER }\n"
        "  Client client() default Client.PRIVILEGED_APPS; }\n",
    "android/compat/annotation/UnsupportedAppUsage.java":
        "package android.compat.annotation;\n"
        "public @interface UnsupportedAppUsage { int maxTargetSdk() default 0; long trackingBug() default 0;\n"
        "  String implicitMember() default \"\"; String publicAlternatives() default \"\"; }\n",
    "libcore/util/NonNull.java": "package libcore.util;\n" + TYPE_USE + "public @interface NonNull {}\n",
    "libcore/util/Nullable.java": "package libcore.util;\n" + TYPE_USE + "public @interface Nullable {}\n",
}


def load_table():
    with open(TABLE) as f:
        return json.load(f, object_pairs_hook=no_duplicates)


def no_duplicates(pairs):
    """A JSON object, refused when a key is in it twice: the readers would not agree on which one counts."""
    keys = [k for k, _ in pairs]
    if len(set(keys)) != len(keys):
        raise AssertionError(f"a key twice in one object: {keys}")
    return dict(pairs)


def check_key(tc, key, where):
    tc.assertIsInstance(key, dict, where)
    tc.assertLessEqual(set(key), KEY_FIELDS, where)
    tc.assertTrue(key.get("label"), where)
    tc.assertIsInstance(key.get("linux"), int, where)
    tc.assertTrue(0 <= key["linux"] <= 0x2FF, where)
    if "android" in key:   # absent: no Android keycode on the raw pad (Nano only)
        tc.assertRegex(key["android"], r"^[A-Z][A-Z0-9_]*$", where)
        tc.assertFalse(key["android"].startswith("KEYCODE_"), where)
    tc.assertIn(key.get("gamepad_only", False), (True, False), where)
    if "prompt" in key:
        tc.assertIsInstance(key["prompt"], str, where)
        tc.assertTrue(key["prompt"], where)


# The name a hotkey prompt gives the button ("Mode + R1"): a short name as printed on it.
PROMPT = re.compile(r"^[^\s/()]{1,10}$")


def prompt_of(doc, entry):
    """devkeys::functionPrompt for a table entry: Back's name where Back doubles as the function button."""
    shared = entry.get("fallback") == "back"
    keys = entry.get("back" if shared else "function", doc["default"]["back" if shared else "function"])
    for key in keys:
        if key.get("prompt") or key.get("label"):
            return key.get("prompt") or key["label"]
    return "Back" if shared else "Anbernic"


class Table(util.TestCase):
    def test_shape(self):
        doc = load_table()
        self.assertEqual(doc.get("version"), 1)
        for field in ("function", "back"):
            for key in doc["default"][field]:
                check_key(self, key, f"default {field}")
        ids = set()
        for entry in doc["devices"]:
            where = entry.get("id")
            self.assertRegex(where or "", r"^[a-z0-9-]+$")
            self.assertNotIn(where, ids)
            self.assertLessEqual(set(entry), ENTRY_FIELDS, where)
            ids.add(where)
            self.assertTrue(entry.get("name"), where)
            self.assertTrue(entry.get("verified"), where)   # where the keys come from
            match = entry["match"]
            self.assertIsInstance(match, list, where)
            self.assertTrue(match, where)
            for alt in match:
                self.assertTrue(alt, where)
                for prop, want in alt.items():
                    self.assertRegex(prop, MATCH_PROP, where)
                    self.assertTrue(want, where)
                    for w in want if isinstance(want, list) else [want]:
                        self.assertIsInstance(w, str, where)
                        self.assertTrue(w, where)
                        # Nano and PhoneWindowManager read a trailing star as a prefix, but gammapad takes it as
                        # it is written (PadSlots.h selectBuiltInProfile): the built-in pad would not be player 1.
                        self.assertNotIn("*", w, where)
            for field in ("function", "back"):
                for key in entry.get(field, []):
                    check_key(self, key, f"{where} {field}")
            self.assertIn(entry.get("fallback", "none"), ("none", "back"), where)
            self.assertIn(entry.get("stick_clicks", True), (True, False), where)   # L3 and R3: the combo
            self.assertIn(entry.get("sticks", []), ([], ["left"], ["right"], ["left", "right"]), where)   # D-pad Acts As
            if entry.get("fallback") == "back":
                self.assertNotEqual(entry.get("back", doc["default"]["back"]), [], where)

    def test_every_android_device_has_a_back_button(self):
        """Nano makes holding the function button the way Home on a device with no Back key
        (devkeys::functionIsHome). ThimsyDeviceKeys.java does not follow that rule yet, so an entry with an
        empty "back" would behave one way in Nano and another over a game."""
        doc = load_table()
        for entry in [doc["default"]] + doc["devices"]:
            self.assertNotEqual(entry.get("back", doc["default"]["back"]), [], entry.get("id", "default"))

    def test_prompts_are_printed_names(self):
        """Every device's prompt name is a short button name, not a description like "Anbernic / Home"."""
        doc = load_table()
        for entry in [doc["default"]] + doc["devices"]:
            name = prompt_of(doc, entry)
            self.assertRegex(name, PROMPT, entry.get("id", "default"))
        cube = next(e for e in doc["devices"] if e["id"] == "anbernic-rgcube")
        self.assertEqual(prompt_of(doc, cube), "Anbernic")
        self.assertEqual(prompt_of(doc, doc["default"]), "Function")

    def test_rg_cube_keys_unchanged(self):
        """The Cube's own entry is the keys Thimsy always used: F10 from its pad, BUTTON_MODE, Back."""
        doc = load_table()
        cube = next(e for e in doc["devices"] if e["id"] == "anbernic-rgcube")
        self.assertIs(doc["devices"][0], cube)   # nothing can match before it
        self.assertEqual([(k["linux"], k["android"], k.get("gamepad_only", False)) for k in cube["function"]],
                         [(68, "F10", True), (316, "BUTTON_MODE", False)])
        self.assertEqual([(k["linux"], k["android"]) for k in cube["back"]], [(158, "BACK")])
        self.assertNotIn("fallback", cube)
        self.assertIn({"ro.product.vendor.model": "RGCUBE"}, cube["match"])
        # The Cube's key layout, which the entry relies on.
        kl = util.slurp(os.path.join(util.MODS, "keylayout/Vendor_484b_Product_1101.kl"), text=True)
        for line in ("key 68    F10", "key 316   BUTTON_MODE", "key 158   BACK"):
            self.assertRegex(kl, r"(?m)^" + r"\s+".join(map(re.escape, line.split())) + r"\s*$")


    def test_every_device_has_a_prompt_case(self):
        """The fixture pins each table entry's prompt name, and agrees with the table's own reading."""
        doc = load_table()
        with open(CASES) as f:
            cases = json.load(f)["cases"]
        by_id = {e["id"]: e for e in doc["devices"]}
        for case in cases:
            self.assertIn("function_prompt", case, case["name"])
            self.assertIn(case["id"], {*by_id, "default"}, case["name"])
            entry = by_id.get(case["id"], doc["default"])
            self.assertEqual(case["function_prompt"], prompt_of(doc, entry), case["name"])
        self.assertEqual(set(by_id) - {c["id"] for c in cases}, set())

    def test_home_function_devices(self):
        """Every device whose function button is Android's HOME is one the table says so for."""
        with open(CASES) as f:
            cases = json.load(f)["cases"]
        for case in cases:
            self.assertIn("home_function", case, case["name"])
            self.assertEqual(case["home_function"], "HOME" in case["function_android"], case["name"])
        cube = next(c for c in cases if c["id"] == "anbernic-rgcube")
        self.assertFalse(cube["home_function"])


class KeyLayouts(util.TestCase):
    def test_gammapad_02fd_layout_maps_the_function_button(self):
        """A GammaPad virtual pad presenting as 045e:02fd must still deliver F10 (the Anbernic button)."""
        kl = arrangement.section_post(util.thimsy_patch(text=True), KL_02FD_REL)
        self.assertIsNotNone(kl, KL_02FD_REL)
        self.assertRegex(kl, r"(?m)^key\s+68\s+F10\s*$")

    def test_button_map_pad_matches_the_rg_cube_layout(self):
        """The button map's built-in pad (pads.json) gives each code the keycode the Cube's layout does.

        Nano finds the Button Map Button through pads.json, PhoneWindowManager through
        the key layout; if they disagree the chord is on another button over a game than in the menus.
        """
        with open(PADS) as f:
            pad = json.load(f)["pads"][0]
        self.assertEqual((pad["vendor"], pad["product"]), ("484b", "1101"))
        kl = util.slurp(os.path.join(util.MODS, "keylayout/Vendor_484b_Product_1101.kl"), text=True)
        keys = {int(c): name for c, name in re.findall(r"(?m)^key\s+(\d+)\s+(\w+)", kl)}
        axes = {int(c, 16): name for c, name in re.findall(r"(?m)^axis\s+0x([0-9a-fA-F]+)\s+(\w+)", kl)}
        for b in pad["buttons"]:
            self.assertEqual(keys.get(b["linux"]), b["android"], b["phys"])
        for a in pad["axes"]:
            self.assertEqual(axes.get(a["linux"]), a["android"], a)
        south = next(b for b in pad["buttons"] if b["phys"] == "south")
        self.assertEqual((south["label"], south["android"]), ("B", "BUTTON_A"))


class JavaResolver(util.TestCase):
    classes = None

    @classmethod
    def setUpClass(cls):
        cls.build_error = None
        cls.javac, cls.java = util.java_tools()
        if not (cls.javac and cls.java):
            cls.build_error = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        patch = util.thimsy_patch(text=True)
        resolver = arrangement.shipped_text(patch, POLICY_REL)
        if not (resolver and os.path.isdir(ORG_JSON)):
            cls.build_error = f"no AOSP tree at {util.AOSP}"
            return
        cls.work = tempfile.mkdtemp(prefix="thimsy-devkeys-")
        src = os.path.join(cls.work, "src")
        # The release's resolver, and Nano's cases with their table (the patch's, not a tree's copy).
        files = dict(STUBS)
        files["com/android/server/policy/ThimsyDeviceKeys.java"] = resolver
        cls.nano_cases = os.path.join(cls.work, "nano", "cases.json")
        for name in ("cases.json", "table.json"):
            text = arrangement.shipped_text(patch, NANO_FIXTURES_REL + name)
            if text is None:
                cls.nano_cases = None
                break
            os.makedirs(os.path.join(cls.work, "nano"), exist_ok=True)
            with open(os.path.join(cls.work, "nano", name), "w", encoding="utf-8") as f:
                f.write(text)
        for rel, text in files.items():
            os.makedirs(os.path.dirname(os.path.join(src, rel)), exist_ok=True)
            with open(os.path.join(src, rel), "w", encoding="utf-8") as f:
                f.write(text)
        sources = [os.path.join(src, rel) for rel in files]
        sources += [os.path.join(ORG_JSON, n) for n in sorted(os.listdir(ORG_JSON)) if n.endswith(".java")]
        sources += [CHECK]
        cls.classes = os.path.join(cls.work, "classes")
        os.makedirs(cls.classes)
        proc = util.run([cls.javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes, *sources], timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.build_error:
            self.skipTest(self.build_error)

    def resolve(self, cases_path):
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.DeviceKeysCheck", cases_path]))
        return json.loads(proc.stdout)["resolved"]

    def check_cases(self, cases_path):
        with open(cases_path) as f:
            cases = json.load(f)["cases"]
        got = self.resolve(cases_path)
        self.assertEqual(len(got), len(cases))
        for case, result in zip(cases, got):
            for field in FIELDS + tuple(f for f in ("back_android", "home_function", "function_prompt", "stick_clicks",
                                                      "sticks")
                                        if f in case):
                self.assertEqual(result[field], case[field], f"{case['name']}: {field}")

    def test_same_cases_as_nano(self):
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        self.check_cases(self.nano_cases)

    def test_back_release_same_as_nano(self):
        """Back acts on release: the decision PhoneWindowManager makes, on Nano's cases."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases) as f:
            cases = json.load(f)["back_release"]
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.DeviceKeysCheck", self.nano_cases]))
        got = json.loads(proc.stdout)["back_release"]
        self.assertEqual(got, [c["want"] for c in cases])

    def test_function_release_and_hold_same_as_nano(self):
        """The function button let go, and held 3 s (Home where it is HOME), on Nano's cases."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases) as f:
            doc = json.load(f)
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.DeviceKeysCheck", self.nano_cases]))
        got = json.loads(proc.stdout)
        self.assertEqual(got["function_release"], [c["want"] for c in doc["function_release"]])
        self.assertEqual(got["function_hold"], [c["want"] for c in doc["function_hold"]])

    def test_button_map_button_same_as_nano(self):
        """The keycode the Button Map Button arrives as, per device and gammapad state (NanoButtonMap.cpp)."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases) as f:
            cases = json.load(f)["button_map"]
        self.assertTrue(cases)
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.DeviceKeysCheck", self.nano_cases]))
        got = json.loads(proc.stdout)["button_map"]
        self.assertEqual(got, [c["want"] for c in cases], [c["name"] for c in cases])

    def test_hotkey_combo_same_as_nano(self):
        """What persist.gammaos.hotkeys.combo, the old Start + Select Hotkeys switch and the device's stick
        clicks give, on Nano's cases (NanoHotkeyCombo.h resolve)."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases, encoding="utf-8") as f:
            cases = json.load(f)["hotkey_combo"]
        self.assertGreaterEqual(len(cases), 10)
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["hotkey_combo"]
        self.assertEqual(len(got), len(cases))
        for case, r in zip(cases, got):
            self.assertEqual((r["value"], r["sticks"], r["label"]), (case["want"], case["sticks"], case["label"]),
                             case["name"])

    def test_combo_tap_same_as_nano(self):
        """When the app has a combo button down that was let go on its own (ThimsyDeviceKeys.nextTap)."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases, encoding="utf-8") as f:
            cases = json.load(f)["combo_tap"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["combo_tap"]
        self.assertEqual(len(got), len(cases))
        for case, answer in zip(cases, got):
            with self.subTest(case["name"]):
                self.assertEqual(answer, case["want"])

    def test_start_select_too_same_as_nano(self):
        """Start + Select is a hotkey combo beside L3 + R3 while a controller of player 1's has no stick clicks."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases, encoding="utf-8") as f:
            cases = json.load(f)["start_select_too"]
        self.assertGreaterEqual(len(cases), 8)
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["start_select_too"]
        self.assertEqual(got, [c["want"] for c in cases], cases)

    def test_combo_chord_same_as_nano(self):
        """The hotkey combo's chord over a game, PhoneWindowManager's (ThimsyDeviceKeys.comboStep), on
        Nano's cases: each press is kept from the app, one let go on its own is a tap, the second press arms,
        both from one controller and however far apart, a hotkey button waits and runs its hotkey as it is
        let go, Start + Select with L1 and R1 runs no hotkey and opens the emulator's menu, or gives the app
        all four where it has none, another key or a lost key-up ends it, a combo that changed drops it."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases, encoding="utf-8") as f:
            seqs = json.load(f)["combo_step"]
        self.assertGreaterEqual(len(seqs), 10)
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["combo_step"]
        self.assertEqual(len(got), len(seqs))
        for seq, steps in zip(seqs, got):
            self.assertEqual(len(steps), len(seq["steps"]), seq["name"])
            for n, (want, r) in enumerate(zip(seq["steps"], steps)):
                where = f"{seq['name']}, step {n}"
                self.assertEqual((r["act"], r["armed"]), (want["want"], want["armed"]), where)
                self.assertEqual(r["run"], want["key"] if "hotkey" in want["want"] else "", where)

    def test_a_wait_runs_only_if_nano_never_had_the_keys(self):
        """A hotkey that waited for its button's release runs only over the app, and only while Nano has not
        held the keys since the press (ThimsyDeviceKeys.waitMayRun)."""
        cases = [("still over the app", {}, True),
                 ("over the app with a fence from an earlier menu", {"fence_at_press": 5000, "fence_now": 5000}, True),
                 ("a menu is up at the release", {"over_app": False}, False),
                 ("Nano still holds the keys", {"drop_input": True}, False),
                 ("a menu came and went while the button was held", {"fence_now": 9000}, False),
                 ("and again", {"fence_at_press": 5000, "fence_now": 9000}, False)]
        with tempfile.TemporaryDirectory() as work:
            path = os.path.join(work, "waits.json")
            with open(path, "w", encoding="utf-8") as f:
                json.dump({"table": None, "cases": [], "wait_may_run": [c for _, c, _ in cases]}, f)
            got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes,
                                                     "com.android.server.policy.DeviceKeysCheck", path])).stdout)
        self.assertEqual(got["wait_may_run"], [want for _, _, want in cases], [name for name, _, _ in cases])

    def test_combo_other_buttons(self):
        """A pad button held keeps the combo from quitting: every one but the combo's own two, Start and
        Select too when the combo is L3 + R3."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        with open(self.nano_cases, encoding="utf-8") as f:
            cases = json.load(f)["combo_other_buttons"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["combo_other_buttons"]
        for case, keys in zip(cases, got):
            self.assertEqual(set(keys), set(case["has"]), case["combo"])
            self.assertFalse(set(keys) & set(case["lacks"]), case["combo"])

    def test_trigger_pad_button(self):
        """gammapad's Trigger Keys device (045e:0f02) sends a trigger pulled past half its travel as
        MACRO_1/MACRO_2; PhoneWindowManager takes them as BUTTON_L2/R2 for the chords, and only from that
        device and never injected (xbox_triggers_plan.md, ThimsyDeviceKeys.triggerPadButton)."""
        with open(TRIGGER_CASES, encoding="utf-8") as f:
            cases = json.load(f)["trigger_pad_button"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 TRIGGER_CASES])).stdout)
        self.assertEqual(got["trigger_pad_button"], [c["want"] for c in cases], [c["name"] for c in cases])
        self.assertEqual(got["trigger_held_keycodes"], [313, 314])

    def test_other_controller(self):
        """Controller Enable off: a key passes the hotkey combo by only from another controller than the combo's
        (ThimsyDeviceKeys.otherController). A keyboard, a node with keys alone and the further nodes of the same
        controller count with it."""
        with open(OTHER_CASES, encoding="utf-8") as f:
            cases = json.load(f)["other_controller"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 OTHER_CASES])).stdout)["other_controller"]
        self.assertEqual(got, [c["want"] for c in cases], [c["name"] for c in cases])

    def test_press_chords_once_per_hold(self):
        """anbernic-start (build 52): Anbernic + Start, + the Button Map Button and + the Switch Screen Button
        over a game act at most once per hold of the function button Nano owns, never under drop_input or
        for a press at or before the drop fence; the hold is the app's again only after its key-up or a fresh
        press over the game (ThimsyDeviceKeys.functionHoldOwnedByNano and pressChordSummons, one case each)."""
        with open(FN_HOLD_CASES, encoding="utf-8") as f:
            cases = json.load(f)["fn_hold"]
        self.assertGreaterEqual(len(cases), 15)
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 FN_HOLD_CASES])).stdout)["fn_hold"]
        self.assertEqual(len(got), len(cases))
        for case, steps in zip(cases, got):
            self.assertEqual(steps, case["want"], case["name"])

    def test_armed_press_only_over_the_app(self):
        """An L1/R1/L2/R2 (or any) press while the chord is armed runs its hotkey only over the game: behind a
        raised menu, with the Anbernic button still held from the chord, it goes to Nano and runs nothing;
        while Nano is letting the keys go it is swallowed; once the menu has closed with the button still
        held the hold's hotkeys work again and the game never gets a plain R1 (ThimsyDeviceKeys.armedPress)."""
        with open(FN_HOLD_CASES, encoding="utf-8") as f:
            cases = json.load(f)["armed_press"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 FN_HOLD_CASES])).stdout)["armed_press"]
        self.assertEqual(got, [c["want"] for c in cases], [c["name"] for c in cases])

    def test_function_hold_home(self):
        """The press chords know a HOME function key's hold from its press to its key-up, armed or not
        (ThimsyDeviceKeys.functionHoldHome)."""
        with open(FN_HOLD_CASES, encoding="utf-8") as f:
            cases = json.load(f)["fn_hold_home"]
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 FN_HOLD_CASES])).stdout)["fn_hold_home"]
        self.assertEqual(got, [c["want"] for c in cases], [c["name"] for c in cases])

    def test_combo_other_buttons_keep_the_trigger_buttons(self):
        """comboOtherButtons still lists BUTTON_L2/R2 (digital_triggers=1, pads with gammapad off): the
        trigger keys' held state is read beside it, not in it, so Nano's NanoHotkeyCombo.h parity holds."""
        if not self.nano_cases:
            self.skipTest("the patch has no Nano devkeys cases")
        got = json.loads(self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.DeviceKeysCheck",
                                                 self.nano_cases])).stdout)["combo_other_buttons"]
        for keys in got:
            self.assertIn(104, keys)
            self.assertIn(105, keys)
            self.assertNotIn(313, keys)
            self.assertNotIn(314, keys)

    def test_the_table(self):
        self.check_cases(CASES)

    def test_no_table_is_the_rg_cube(self):
        p = self.write("cases.json", json.dumps({"table": None, "cases": [{"props": {}}]}))
        (r,) = self.resolve(p)
        self.assertEqual(r["id"], "builtin")
        self.assertEqual(r["function_android"], ["F10", "BUTTON_MODE"])
        self.assertEqual(r["gamepad_only"], [True, False])
        self.assertEqual(r["back_android"], ["BACK"])
        self.assertFalse(r["shared_back"])
        self.assertFalse(r["home_function"])
        self.assertEqual(r["function_prompt"], "Anbernic")

    def test_malformed_table_is_the_rg_cube(self):
        for bad in ("", "{", "[]", "null"):
            self.write("t.json", bad)
            p = self.write("cases.json", json.dumps({"table": "t.json", "cases": [{"props": {"ro.product.vendor.model": "RG405M"}}]}))
            (r,) = self.resolve(p)
            self.assertEqual((r["id"], r["function_linux"], r["shared_back"]), ("builtin", [68, 316], False), bad)


def player_one_lines(doc):
    """player_one.json as PlayerOneCheck reads it."""
    lines = []
    for case in doc["player_one"]:
        lines.append(["case", int(case.get("running", False)), int(case.get("merge", True)), int(case.get("after", False))])
        for place, d in enumerate(case["devices"], 1):
            if d is None:
                lines.append(["gone", place])
                continue
            name, vendor, product, sources, external, number = d[:6]
            lines.append(["device", d[6] if len(d) > 6 else place, name, vendor, product, sources, int(external), number])
    lines += [["merge", new, old] for new, old, _ in doc["merge_controllers"]]
    return "".join("\t".join(map(str, line)) + "\n" for line in lines)


class PlayerOne(util.TestCase):
    def test_player_one_devices(self):
        """Only player 1 has the hotkeys, with Controller Enable off too: the handheld's own controls and, with
        Merge Controllers on, the first external controller (ThimsyDeviceKeys.playerOneDevices and FirstPad),
        whichever others come and go; every controller where no built-in pad can be told. It needs a JDK and no
        AOSP tree, so that it runs on GitHub."""
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        with open(PLAYER_CASES, encoding="utf-8") as f:
            doc = json.load(f)
        resolver = arrangement.new_file(util.thimsy_patch(text=True), POLICY_REL)
        # The class reads its table with org.json, which nothing here asks for.
        files = {rel: text for rel, text in chord_release.STUBS.items() if rel.startswith("org/json/")}
        files["com/android/server/policy/ThimsyDeviceKeys.java"] = resolver
        with tempfile.TemporaryDirectory() as work:
            sources = [PLAYER_CHECK]
            for rel, text in files.items():
                sources.append(os.path.join(work, "src", rel))
                os.makedirs(os.path.dirname(sources[-1]), exist_ok=True)
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes, cases = os.path.join(work, "classes"), os.path.join(work, "cases.txt")
            with open(cases, "w", encoding="utf-8") as f:
                f.write(player_one_lines(doc))
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes, *sources], timeout=300))
            got = self.assertOk(util.run([java, "-cp", classes, "com.android.server.policy.PlayerOneCheck",
                                          cases])).stdout.split("\n")
        want = [(c["name"], "".join(map(str, c["want"]))) for c in doc["player_one"]]
        want += [(f"Merge Controllers {new!r}, before {old!r}", str(on)) for new, old, on in doc["merge_controllers"]]
        self.assertEqual(len(got), len(want) + 1)
        for (name, answer), line in zip(want, got):
            with self.subTest(name):
                self.assertEqual(line, answer)


class ChordHoldWiring(util.TestCase):
    """PhoneWindowManager uses the pure decisions above where the keys arrive (source pins on the patch's
    PhoneWindowManager.java section)."""

    @classmethod
    def setUpClass(cls):
        cls.pm = arrangement.section_post(util.thimsy_patch(text=True), PWM_REL)

    def setUp(self):
        super().setUp()
        if not self.pm:
            self.skipTest("the patch has no PhoneWindowManager section")

    def test_the_hold_owner_follows_every_function_key_before_the_drop_input_guard(self):
        pm = self.pm
        upd = pm.index("mNanoFnHoldOwnedByNano = ThimsyDeviceKeys.functionHoldOwnedByNano(mNanoFnHoldOwnedByNano,")
        guard = pm.index("if (nanoHoldsKeys\n")
        self.assertLess(upd, guard)
        self.assertIn("fresh && (nanoHoldsKeys || !nanoFunctionOverApp(policyFlags, homeFunctionKey)));", pm)
        # the key-up swallowed under drop_input still reaches the update (it comes first)
        self.assertLess(pm.index("final boolean anbernicKey = "), upd)

    def test_each_press_chord_asks_first(self):
        pm = self.pm
        self.assertIn("} else if (nanoPressChordMaySummon(event, true)) {\n"
                      "                nanoFnWait(event, ThimsyDeviceKeys.HOTKEY_APPLICATIONS);", pm)
        self.assertIn("if (nanoPressChordMaySummon(event, true)) {\n"
                      "                nanoFnWait(event, ThimsyDeviceKeys.HOTKEY_BUTTON_MAP);", pm)
        self.assertIn("if (nanoPressChordMaySummon(event, false)) {\n"
                      "                nanoFnWait(event, ThimsyDeviceKeys.HOTKEY_SWITCH_SCREEN);", pm)
        self.assertEqual(pm.count("nanoSummonApplications();"), 1)
        self.assertEqual(pm.count("nanoSummonButtonMap(nanoTrigger"), 1)
        self.assertEqual(pm.count('SystemProperties.set("sys.gammaos.nano.screen_swap",'), 1)

    def body(self, signature):
        at = self.pm.index(signature)
        return self.pm[at:self.pm.index("\n    }\n", at)]

    def test_every_hotkey_runs_as_its_button_is_let_go(self):
        """The owner, 2026-12-27: "hotkeys are always on key release". What a hotkey or chord does is only in
        nanoRunHotkey, whose only caller is the key-up of a chord's button; the presses only wait."""
        pm = self.pm
        run = self.body("private void nanoRunHotkey(int hotkey, KeyEvent event, boolean nanoTrigger) {")
        for act in ("nanoSummonApplications();", "nanoSummonButtonMap(nanoTrigger", "PhoneWindowManager::nanoToggleShader",
                    'SystemProperties.set("sys.gammaos.nano.screen_swap",',
                    *(f"nanoPostAction(ThimsyHotkeyController.{a});" for a in
                      ("QUIT", "SAVE_STATE", "LOAD_STATE", "FAST_FORWARD", "REWIND", "DISC_NEXT", "MENU"))):
            self.assertIn(act, run)
            self.assertEqual(pm.count(act), 1, act)
        up = self.body("private void nanoChordKeyUp(KeyEvent event, int policyFlags, boolean nanoTrigger) {")
        self.assertEqual(up.count("nanoRunHotkey("), 1)   # the function button's
        combo_up = self.body("private void nanoComboKeyUp(ThimsyDeviceKeys.ComboState s, int[] combo, KeyEvent event, boolean mayRun,")
        self.assertEqual(combo_up.count("nanoRunHotkey("), 1)   # the combo's, and the menu's
        self.assertEqual(up.count("nanoComboKeyUp("), 2)
        self.assertEqual(pm.count("nanoComboKeyUp("), 3)
        self.assertEqual(pm.count("nanoRunHotkey("), 3)
        self.assertIn("!event.isCanceled() && ThimsyDeviceKeys.waitMayRun(", up)
        self.assertIn("            if (!down) {\n"
                      "                mNanoChordKeys.delete(keyCode);\n"
                      "                nanoChordKeyUp(event, policyFlags, nanoTrigger);", pm)
        self.assertEqual(pm.count("nanoChordKeyUp(event"), 1)
        # The hold to quit's 1 s starts at the press, and ends with the button.
        self.assertLess(up.index('if (keyCode == nanoHotkeyButton("quit", -1)) mHandler.removeCallbacks(mNanoQuitHold);'),
                        up.index("isEmpty()"))

    def test_start_select_l1_r1_gives_the_kept_buttons_back(self):
        """The emulator's menu combo runs no hotkey. Where Thimsy opens no menu (RetroArch opens its own) those
        of the four that were kept go to the app, ahead of the last one, and their releases are no longer
        swallowed."""
        pm = self.pm
        give = pm.index("if ((act & ThimsyDeviceKeys.COMBO_GIVE_BACK) != 0) nanoGiveBack(event);")
        self.assertLess(give, pm.index("if ((act & ThimsyDeviceKeys.COMBO_WAIT) == 0) return false;"))
        back = self.body("private void nanoGiveBack(KeyEvent event) {")
        self.assertIn("mNanoChordKeys.delete(", back)
        # The Quit Game Button's hold went with the waits, before anything is given back.
        waits = pm.index("(s == mNanoCombo ? mNanoMenuCombo : mNanoCombo).waits.clear();")
        self.assertLess(waits, pm.index("mHandler.removeCallbacks(mNanoQuitHold);", waits))
        self.assertLess(pm.index("mHandler.removeCallbacks(mNanoQuitHold);", waits), give)
        # Nothing for a button that is up by now: its release would never come, and it would stay pressed.
        self.assertLess(back.index("nanoComboButtonHeld("), back.index("nanoSendKey(press, "))
        self.assertIn("for (KeyEvent press : mNanoMenuKeys) {", back)
        keys = arrangement.new_file(util.thimsy_patch(text=True), PWM_REL.replace("PhoneWindowManager", "ThimsyDeviceKeys"))
        self.assertIn("MENU_KEYS = {BUTTON_START, BUTTON_SELECT, BUTTON_L1, BUTTON_R1};", keys)
        self.assertIn("if (ThimsyDeviceKeys.MENU_KEYS[i] == keyCode) mNanoMenuKeys[i] = KeyEvent.obtain(event);", pm)
        self.assertEqual(pm.count("giveBackKey("), 1)
        ims = arrangement.section_post(util.thimsy_patch(text=True), PWM_REL.replace("policy/PhoneWindowManager", "input/InputManagerService"))
        self.assertIn("public void giveBackKey(KeyEvent event) {", ims)
        self.assertIn("WindowManagerPolicy.FLAG_FILTERED | WindowManagerPolicy.FLAG_PASS_TO_USER);", ims)

    def test_start_select_l1_r1_opens_the_emulators_menu(self):
        """The app in front has a menu when its own hotkey profile has a "menu" action; an app with no profile
        gets nothing (the fallback has none either). Asked only at the press that makes all four down, whichever it
        is, with Universal Hotkeys on. The others are let go in the app then, with real releases: YabaSanshiro 2
        pays no heed to the dispatcher's cancelled ones. Where that is not the hotkey combo a chord of its own has the menu alone."""
        pm = self.pm
        key = self.body("private boolean nanoComboKey(ThimsyDeviceKeys.ComboState s, int[] combo, KeyEvent event, int policyFlags) {")
        self.assertIn('final boolean overApp = (comboPress || four) && nanoComboOverApp(policyFlags);\n', key)
        # nanoComboOverApp asks for Universal Hotkeys too: off, nothing is kept from the game.
        self.assertIn('SystemProperties.getBoolean("persist.gammaos.hotkeys.enable", true)',
                      self.body("private boolean nanoComboOverApp(int policyFlags) {"))
        self.assertIn('final String app = four && overApp ? getForegroundAppPackageName() : null;\n'
                      '        final boolean menu = app != null && nanoHotkeys().hasMenu(app);\n', key)
        self.assertIn("nanoHotkeys().menuButton(app)", key)   # the profile's own_button (Flycast's Select)
        self.assertIn("nanoLetGo(event);", key)
        let_go = self.body("private void nanoLetGo(KeyEvent event) {")
        self.assertIn("nanoSendKey(KeyEvent.changeAction(press, KeyEvent.ACTION_UP), event.getEventTime());", let_go)
        self.assertIn("mNanoChordKeys.put(press.getKeyCode(), true);", let_go)   # its real release stays from the app
        self.assertIn("final boolean hotkeys = s == mNanoCombo || nanoStartSelectToo(nanoCombo());", key)
        self.assertIn("final int hotkey = hotkeys && armedPress", key)
        self.assertEqual(key.count("if (hotkeys && (act & "), 2)   # the hold to quit: started and cancelled
        self.assertIn("mNanoMenuCombo.waits.clear();", self.body("private void nanoWaitsBegin() {"))
        self.assertEqual(pm.count("hasMenu("), 1)
        controller = arrangement.new_file(util.thimsy_patch(text=True), PWM_REL.replace("PhoneWindowManager", "ThimsyHotkeyController"))
        self.assertIn('static final String MENU = "menu";', controller)
        has = controller[controller.index("boolean hasMenu(String pkg) {"):]
        has = has[:has.index("\n    }\n")]
        self.assertIn("actionSpec(profileOf(pkg), MENU)", has)
        self.assertNotIn("mFallback", has)
        self.assertIn("private synchronized JSONObject profileOf(String pkg) {", controller)   # the input thread's too
        self.assertEqual(controller.count("loadProfiles();"), 1)

    def test_a_reset_forgets_what_waits(self):
        reset = self.pm[self.pm.index("if (nanoChordKey && mNanoChordResetPending) {"):]
        reset = reset[:reset.index("\n        }\n")]
        self.assertIn("ThimsyDeviceKeys.comboReset(mNanoCombo);", reset)
        self.assertIn("ThimsyDeviceKeys.comboReset(mNanoMenuCombo);", reset)
        self.assertIn("mNanoFnWaits.clear();", reset)

    def test_the_helper_reads_drop_input_and_the_fence_and_keeps_the_armed_chord(self):
        pm = self.pm
        at = pm.index("private boolean nanoPressChordMaySummon(KeyEvent event, boolean raisesMenu)")
        body = pm[at:pm.index("\n    }\n", at)]
        self.assertIn("ThimsyDeviceKeys.pressChordSummons(mNanoFnHoldOwnedByNano,", body)
        self.assertIn("nanoDropInput(), event.getEventTimeNanos(), nanoDropFenceNs());", body)   # CLOCK_MONOTONIC ns
        self.assertIn('"1".equals(SystemProperties.get("sys.gammaos.nano.drop_input", "0"))', pm)
        self.assertIn('SystemProperties.getLong("sys.gammaos.nano.drop_fence_ns", 0)', pm)
        # review 2: a summon keeps the chord armed, so the hold's later presses stay hotkeys (or Nano's),
        # never plain presses to the game, and its HOME-ness stays for the press chords.
        self.assertNotIn("mNanoChordArmed = false;", body)
        self.assertIn("if (raisesMenu && act) mNanoFnHoldOwnedByNano = true;", body)

    def test_press_chords_read_the_holds_home_not_the_armed_chord(self):
        pm = self.pm
        self.assertEqual(pm.count("nanoFunctionOverApp(policyFlags, mNanoFnHoldHome)"), 3)
        self.assertNotIn("mNanoChordArmed && mNanoChordHome", pm)
        upd = pm.index("mNanoFnHoldHome = ThimsyDeviceKeys.functionHoldHome(mNanoFnHoldHome, down, fresh,")
        self.assertLess(upd, pm.index("if (nanoHoldsKeys\n"))

    def test_an_armed_hotkey_runs_only_over_the_app(self):
        pm = self.pm
        self.assertIn("final boolean overApp = nanoOverApp(policyFlags);\n"
                      "                switch (ThimsyDeviceKeys.armedPress(hotkeys, nanoAnbernicPhysicallyHeld(), overApp,\n"
                      "                        overApp && (nanoDropInput()\n"
                      "                                || event.getEventTimeNanos() <= nanoDropFenceNs()))) {", pm)
        self.assertIn("case ThimsyDeviceKeys.ARMED_PRESS_NANO:", pm)
        self.assertIn("case ThimsyDeviceKeys.ARMED_PRESS_SWALLOW:\n"
                      "                        mNanoChordUsed = true;\n"
                      "                        mNanoChordKeys.put(keyCode, true);\n"
                      "                        return 0;", pm)
        self.assertIn("case ThimsyDeviceKeys.ARMED_PRESS_HOTKEY: {", pm)
