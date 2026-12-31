"""padmerge56 review fixes, cluster "provisioning and per-emulator rules".

One test per concrete case fixed here (the C++ cases are in
NanoDolphinWii_test.cpp, tests/fixtures/nano_hotkeys/player_provision_test.cpp and the phase 4
harness; these are the ones that need Python or the real YabaSanshiro 2 source):

- patch 0012 applied to the REAL pinned YabaSanshiro 2 source (skips where it is not unpacked, like
  0011's test; THIMSY_YABA_SRC=<the unpacked 1.20.55 folder> runs it, see the tests section of README.md), with the Kotlin it inserts checked against what that source declares;
- requirement 9, "Don't change the hotkey setup for emulators": the hotkey side of every shipped
  profile (id, name, packages, note, actions) and every provisioning rule it had before this work
  are still there exactly, compared by digest with the files of nano-144 (1db06f9f).
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile

from tests import util

ROOT = util.ROOT
HOTKEYS = os.path.join(util.MODS, "hotkeys")
YABA_PATCHES = os.path.join(ROOT, "tools", "yabasanshiro2", "patches")
P0012 = os.path.join(YABA_PATCHES, "0012-players-follow-their-device.sh")
KT = "yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt"
REAL_SOURCE = os.environ.get("THIMSY_YABA_SRC", "/root/ysrc55/tree/yabasanshiro-1.20.55")


def digest(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True, separators=(",", ":")).encode()).hexdigest()[:16]


# nano-144 (1db06f9f): digest of {id, name, packages, note, actions}, and of each provision rule, per
# profile. Computed from the files at that commit; a profile that changed its hotkeys, or dropped or
# edited a rule it already had, fails here.
BASE_HOTKEYS = {
    "armsx2.json": ("36f4fdd136c77b57", ["67d601667a255c47"]),
    # Azahar's, SeedlessDS's and WatermelonDS's notes lost their "not with L3 + R3" (CU-COMBO-DEFAULT); the binds
    # are as before.
    "azahar.json": ("43b7127479999b30", ["6f152e48edc886db", "872e68d9880b3358"]),
    # Dolphin's and Joey64's notes speak of the menu combo too (CU-ARCD-RA-MENU-8); the binds are as before.
    "dolphin.json": ("4acb795a78af9f76", ["da0f2a4347dba761", "da4058e8d317a70d", "82cd22b6481b4f5c",
                                          "0c99537fddf0632e"]),
    "fallback.json": ("3584c06f92585d21", []),
    "flycast.json": ("fe175a6411859500", ["bd1e9a60e4b8ee53"]),
    "hakux.json": ("c7a5d5765ad171da", []),
    # Quit's time to close is 10 s on both builds since linux-next's Joey64 port (b8042e6d; nano-144 has 5 s):
    # its binds are nano-144's.
    "joey64.json": ("e48d8d58cd4d6b01", ["139c79d149517397"]),
    # The "Thimsy" profile is made with Universal Hotkeys off too ("always"; nano-144's rule is 0b7b24476f53d64c):
    # players 2-4 are given it then as well. What the rule writes is nano-144's.
    "mupen64plus-fz.json": ("a2606f7a9bea03a3", ["c1582bb98af4d63e", "8dfa0028e03e1e33"]),
    "ppsspp.json": ("fa4c739d74c0b1f7", ["280ce517ebfb0c9a", "29a3edae84d4d5a2", "bb733f2a0cfe8c84"]),
    # RetroArch's and YabaSanshiro 2's shader rules name the border shader, not sharp bilinear (CU-BORDER-DEFAULT-1).
    "retroarch.json": ("5738c8c04614756d", ["2803d3bc84e09539", "b8809f44e9d39f23", "ce035b365776c6a2",
                                            "bbf333889b5c8643"]),
    "scummvm.json": ("a4529c95891927bd", []),
    # SeedlessDS's note speaks of L3 and R3 too (CU-ARCD-21); the hotkeys are as before.
    "seedlessds.json": ("3dfe1951f4809b9e", ["3ccc542d466df695", "dd8edf53741755db", "b21d388af60a99c1",
                                             "8b6f11c7c29013ab"]),
    "vita3k.json": ("e0753cb2356dbce4", []),
    "watermelonds.json": ("18a74f46c9d9438a", ["c0dd1b5bba297a8e", "f2c736eff489f4ee", "666b0b981ce6f7ce"]),
    "yabasanshiro2.json": ("8a83b36dbce7dfa3", ["9954a7d19efeeb1c"]),
}

# The one action added since, for L1 + R1 + Start + Select (CU-ARCD-RA-MENU-8), checked apart from the digests.
# RetroArch opens its menu itself; the fallback, for apps without a profile, sends nothing.
MENU = {name: {"driver": "key", "key": "BACK"} for name in BASE_HOTKEYS if name not in ("fallback.json", "retroarch.json")}
MENU["flycast.json"] = {"driver": "key", "key": "BACK", "own_button": "BUTTON_SELECT"}
MENU["mupen64plus-fz.json"] = {"driver": "key", "key": "MENU"}
MENU["scummvm.json"] = {"driver": "key", "key": "F5", "mods": ["CTRL"]}


class EmulatorHotkeysAsShipped(util.TestCase):
    def test_hotkey_side_of_every_profile_is_unchanged(self):
        """Requirement 9: the hotkey binds, names, notes and packages of every shipped emulator profile
        are what nano-144 shipped; only player-binding rules and the menu combo's key were added."""
        names = sorted(f for f in os.listdir(HOTKEYS) if f.endswith(".json"))
        self.assertEqual(names, sorted(BASE_HOTKEYS), "a profile was added or removed: record its base digest")
        for name in names:
            with open(os.path.join(HOTKEYS, name), encoding="utf-8") as f:
                now = json.load(f)
            head = {k: now[k] for k in ("id", "name", "packages", "note", "actions") if k in now}
            head["actions"] = dict(head["actions"])
            self.assertEqual(head["actions"].pop("menu", None), MENU.get(name), f"{name}: the menu combo's key")
            want_head, want_rules = BASE_HOTKEYS[name]
            self.assertEqual(digest(head), want_head, f"{name}: hotkeys, name, note or packages changed")
            have = [digest(r) for r in now.get("provision", [])]
            for i, rule in enumerate(want_rules):
                self.assertIn(rule, have, f"{name}: shipped provision rule {i} was changed or dropped")
            # The old rules keep their order among themselves (a rule may need the file an earlier one made).
            order = [have.index(r) for r in want_rules]
            self.assertEqual(order, sorted(order), f"{name}: shipped rules reordered")

    def test_no_player_rule_touches_a_hotkey_file_or_key(self):
        """Dolphin's Hotkeys.ini, and any hotkey key of any emulator, are never named by a player rule."""
        for name in os.listdir(HOTKEYS):
            if not name.endswith(".json"):
                continue
            with open(os.path.join(HOTKEYS, name), encoding="utf-8") as f:
                rules = json.load(f).get("provision", [])
            for r in rules:
                is_player = (r.get("mode") == "onceIfDefault" or r.get("format") in
                             ("ini_section", "json_players", "json_slots"))
                if is_player:
                    self.assertNotIn("Hotkeys.ini", r["file"], name)
                    for key in (r.get("values") or {}):
                        self.assertFalse(key.lower().startswith(("hotkeys/", "hotkey")), f"{name}: {key}")


class Yaba0012OnTheRealSource(util.TestCase):
    """RM8: patch 0012 was tested only on a stand-in file. Here it runs on the pinned 1.20.55
    Yabause.kt, and the Kotlin it adds is checked against what that file declares (what a compile
    would complain about: an undeclared identifier, a missing import, a lateinit not marked)."""

    def setUp(self):
        super().setUp()
        if not shutil.which("bash") or not shutil.which("python3"):
            self.skipTest("needs bash and python3")
        if not os.path.isfile(os.path.join(REAL_SOURCE, KT)):
            self.skipTest(f"no unpacked YabaSanshiro 1.20.55 source at {REAL_SOURCE}: unpack "
                          "yabasanshiro-src-1.20.55.tar.gz (url and sha256 in tools/yabasanshiro2/build.sh) "
                          "and set THIMSY_YABA_SRC=<its yabasanshiro-1.20.55 folder>; "
                          "patch 0012 is otherwise only grepped as text in test_padmerge56.py")
        self.top = tempfile.mkdtemp(prefix="thimsy-yaba12r-")
        self.addCleanup(shutil.rmtree, self.top, True)
        dest = os.path.join(self.top, KT)
        os.makedirs(os.path.dirname(dest))
        shutil.copyfile(os.path.join(REAL_SOURCE, KT), dest)
        with open(dest, "rb") as f:
            self.before = f.read().decode("utf-8")
        ran = subprocess.run(["bash", P0012, self.top], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stderr)
        with open(dest, "rb") as f:
            raw = f.read()
        self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), "only CRLF line ends, as the source")
        self.after = raw.decode("utf-8").replace("\r\n", "\n")
        self.before = self.before.replace("\r\n", "\n")

    def added(self):
        """The lines the patch added (a multiset difference: the patch only inserts and rewrites a few
        calls)."""
        old = {}
        for line in self.before.split("\n"):
            old[line] = old.get(line, 0) + 1
        out = []
        for line in self.after.split("\n"):
            if old.get(line, 0) > 0:
                old[line] -= 1
            else:
                out.append(line)
        return out

    def test_what_the_added_code_needs_is_declared_in_the_real_file(self):
        # ::padManager.isInitialized needs a lateinit property.
        self.assertRegex(self.before, r"(?m)^\s*(private\s+)?lateinit var padManager\b")
        # PreferenceManager (androidx) is already imported and used for the same two preferences.
        self.assertIn("import androidx.preference.PreferenceManager", self.before)
        self.assertIn('getString("pref_player1_inputdevice", "65535")', self.before)
        # What the helpers call on the pad manager and the activity exists in the original file.
        self.assertRegex(self.before, r"padManager\.onKeyUp\(keyCode, event\)")
        self.assertIn("fun updateInputDevice()", self.before)
        self.assertRegex(self.before, r"padManager\.setPlayer1InputDevice\(")
        self.assertRegex(self.before, r"padManager\.getId\(inputType\)")
        # The three listener callbacks and the two input overrides the patch edits, once each.
        for sig in ("override fun onInputDeviceAdded(i: Int) {", "override fun onInputDeviceRemoved(i: Int) {",
                    "override fun onGenericMotionEvent(event: MotionEvent): Boolean {",
                    "override fun dispatchKeyEvent(event: KeyEvent): Boolean {"):
            self.assertEqual(self.before.count(sig), 1, sig)
        self.assertTrue("override fun onInputDeviceChanged(i: Int) {}" in self.before)

    def test_every_thimsy_identifier_used_is_declared_once(self):
        text = "\n".join(self.added())
        used = set(re.findall(r"\bthimsy[A-Z]\w*", text))
        declared = set(re.findall(r"(?:fun|val|var)\s+(thimsy[A-Z]\w*)", text))
        self.assertTrue(declared)
        # Helpers of earlier patches (0005, 0007) that the real file gets only with them are not 0012's.
        earlier = {"thimsyHotkey", "thimsyIsHotkey", "thimsyExit", "thimsySaveState", "thimsyLoadState",
                   "thimsyToggleFastForward"}
        for ident in sorted(used - declared - earlier):
            self.fail(f"{ident} is used by 0012 but declared nowhere in what it adds")
        for ident in declared:
            self.assertEqual(len(re.findall(r"(?:fun|val|var)\s+%s\b" % ident, self.after)), 1, ident)

    def test_braces_and_parentheses_stay_balanced(self):
        """What the patch adds opens and closes as many braces, parentheses and brackets as it takes out
        (compared as a net change of the whole file, so a replaced line cannot hide an unclosed one)."""
        def net(text, open_, close):
            text = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', text)   # strings
            text = re.sub(r"//[^\n]*", "", text)                   # comments
            return text.count(open_) - text.count(close)
        for open_, close in ("{}", "()", "[]"):
            self.assertEqual(net(self.after, open_, close), net(self.before, open_, close), open_ + close)

    def test_the_filter_sits_before_the_menu_and_the_pad_manager(self):
        a = self.after
        # dispatchKeyEvent: the filter runs before any of the original body (the menu, the dialogs, the pads).
        fn = a[a.index("override fun dispatchKeyEvent(event: KeyEvent): Boolean {"):]
        self.assertLess(fn.index("thimsyAllowInput(event.deviceId)"), fn.index("padManager.onKeyDown("))
        self.assertLess(fn.index("thimsyAllowInput(event.deviceId)"), fn.index("menuShowing"))
        mo = a[a.index("override fun onGenericMotionEvent(event: MotionEvent): Boolean {"):]
        self.assertLess(mo.index("thimsyAllowInput(event.deviceId)"), mo.index("menuShowing"))
        # Removal releases held keys before re-attaching (the old pad is still selected then).
        rm = a[a.index("override fun onInputDeviceRemoved(i: Int) {"):]
        self.assertLess(rm.index("thimsyReleaseHeld(i)"), rm.index("updateInputDevice()"))

    def test_the_stored_preference_is_never_written_by_the_patch(self):
        text = "\n".join(self.added())
        self.assertNotIn("putString", text)
        self.assertNotIn(".edit()", text)
        # Player 1's fallback is for the session: the attach uses the effective descriptor only.
        self.assertIn("padManager.setPlayer1InputDevice(thimsyEffectiveP1)", self.after)

    def test_second_run_is_refused_on_the_real_source(self):
        ran = subprocess.run(["bash", P0012, self.top], capture_output=True, text=True)
        self.assertNotEqual(ran.returncode, 0)
        self.assertIn("already patched", ran.stderr)
