"""ThimsyHotkeyController's key drivers (PhoneWindowManager's universal hotkeys), on a virtual clock.

A hotkey acts on the chord's press: the injected key goes down at once. A tapped key stays down for
TAP_HOLD_MS, so an emulator that reads its key state once a frame sees the press (a down and an up
sent together can land in one poll and never register).

The controller is the AOSP tree's where there is one, else the text the patch gives it; so is org.json, for
which fixtures/hotkeys/json has a small stand-in.
"""
import json
import os
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

CONTROLLER = "frameworks/base/services/core/java/com/android/server/policy/ThimsyHotkeyController.java"
ORG_JSON = os.path.join(util.AOSP, "libcore/json/src/main/java/org/json")
FIXTURES = os.path.join(util.TESTS, "fixtures/hotkeys")
HOLD = 100   # ThimsyHotkeyController.TAP_HOLD_MS
POLL, SETTLE = 250, 500   # SEQUENCE_RESUME_POLL_MS, SEQUENCE_RESUME_SETTLE_MS

F2, F4, F6, R, F, Q, NINE, SPACE, CTRL, ALT = 132, 134, 136, 46, 34, 45, 16, 62, 113, 57
META_CTRL = 0x1000 | 0x2000
META_ALT = 0x2 | 0x10

# The annotations libcore's org.json carries, so it compiles on its own.
TYPE_USE = ("@java.lang.annotation.Target({java.lang.annotation.ElementType.TYPE_USE, "
            "java.lang.annotation.ElementType.PARAMETER, java.lang.annotation.ElementType.METHOD, "
            "java.lang.annotation.ElementType.FIELD})\n")
ANNOTATIONS = {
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


def controller():
    path = os.path.join(util.AOSP, CONTROLLER)
    if os.path.isfile(path):
        return util.slurp(path, text=True)
    return arrangement.new_file(util.thimsy_patch(text=True), CONTROLLER)


def ev(at, key, down, meta=0, repeat=0):
    return {"at": at, "key": key, "down": down, "meta": meta, "repeat": repeat}


class KeyDrivers(util.TestCase):
    classes = None

    @classmethod
    def setUpClass(cls):
        cls.build_error = None
        cls.javac, cls.java = util.java_tools()
        if not (cls.javac and cls.java):
            cls.build_error = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        cls.work = tempfile.mkdtemp(prefix="thimsy-hotkeys-")
        src = os.path.join(cls.work, "src")
        for rel, text in ANNOTATIONS.items():
            os.makedirs(os.path.dirname(os.path.join(src, rel)), exist_ok=True)
            with open(os.path.join(src, rel), "w") as f:
                f.write(text)
        sources = [os.path.join(src, rel) for rel in ANNOTATIONS]
        for top, _dirs, files in os.walk(os.path.join(FIXTURES, "stubs")):
            sources += [os.path.join(top, n) for n in sorted(files) if n.endswith(".java")]
        org_json = ORG_JSON if os.path.isdir(ORG_JSON) else os.path.join(FIXTURES, "json/org/json")
        sources += [os.path.join(org_json, n) for n in sorted(os.listdir(org_json)) if n.endswith(".java")]
        sources += [os.path.join(src, "ThimsyHotkeyController.java"),
                    os.path.join(FIXTURES, "HotkeyControllerCheck.java")]
        with open(sources[-2], "w", encoding="utf-8") as f:
            f.write(controller())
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

    def drive(self, steps, until):
        proc = self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.policy.HotkeyControllerCheck"],
                                      input=json.dumps({"steps": steps, "until": until})))
        return json.loads(proc.stdout)

    def test_hold_is_the_controllers(self):
        text = controller()
        self.assertIn(f"static final long TAP_HOLD_MS = {HOLD};", text)

    def test_tap_goes_down_at_once_and_up_after_the_hold(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False)])
        self.assertFalse(out["holding"])

    def test_tap_with_a_modifier_wraps_the_key(self):
        out = self.drive([{"at": 5, "run": {"driver": "key", "key": "F", "mods": ["CTRL"]}}], 1000)
        self.assertEqual(out["events"], [ev(5, CTRL, True, META_CTRL), ev(5, F, True, META_CTRL),
                                         ev(5 + HOLD, F, False, META_CTRL), ev(5 + HOLD, CTRL, False)])

    def test_same_key_again_lets_the_first_go_first(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}},
                          {"at": 30, "run": {"driver": "key", "key": "F2"}}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(30, F2, False), ev(30, F2, True),
                                         ev(30 + HOLD, F2, False)])

    def test_two_keys_overlap(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}},
                          {"at": 40, "run": {"driver": "key", "key": "F4"}, "action": "load_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(40, F4, True), ev(HOLD, F2, False),
                                         ev(40 + HOLD, F4, False)])

    def test_reset_lets_a_tap_go_at_once(self):
        """The Quick Menu, quit, an app change or sleep: no key is left down for the app."""
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}}, {"at": 20, "reset": True}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(20, F2, False)])

    def test_exit_lets_a_tap_go_before_the_app_closes(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}},
                          {"at": 20, "run": {"driver": "exit"}, "action": "quit"}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(20, F2, False)])

    def test_quit_tap_then_exit_sends_each_key_up_once(self):
        """ScummVM's quit: Ctrl+Q, then the exit if the app is still in front after timeout_ms."""
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "Q", "mods": ["CTRL"], "then": "exit",
                                            "timeout_ms": 3000}, "action": "quit"}], 5000)
        self.assertEqual(out["events"], [ev(0, CTRL, True, META_CTRL), ev(0, Q, True, META_CTRL),
                                         ev(HOLD, Q, False, META_CTRL), ev(HOLD, CTRL, False)])

    def quit_with_then(self, *steps, then="exit", timeout=10000):
        """A quit key, then the exit after TIMEOUT (10 s: Joey64), at 0; STEPS come after. The closes that follow."""
        spec = {"driver": "key", "key": "Q", "then": then, "timeout_ms": timeout}
        return self.drive([{"at": 0, "run": spec, "action": "quit"}, *steps], 30000)["closes"]

    def test_a_quit_that_did_not_close_the_app_falls_back(self):
        self.assertEqual(self.quit_with_then(), [{"at": 10000, "how": "exit"}])
        self.assertEqual(self.quit_with_then(then="force_stop", timeout=3000), [{"at": 3000, "how": "force_stop"}])
        # An app that was started outside Nano has no launch of its own: closed all the same.
        spec = {"driver": "key", "key": "Q", "then": "exit", "timeout_ms": 3000}
        out = self.drive([{"at": 0, "launch": ""}, {"at": 1, "run": spec, "action": "quit"}], 9000)
        self.assertEqual(out["closes"], [{"at": 3001, "how": "exit"}])

    def test_the_fallback_leaves_a_game_started_since_alone(self):
        """The emulator closed in time and the player started a game in it again: same package, another launch."""
        gone = {"at": 1500, "pkg": "com.example.home"}
        self.assertEqual(self.quit_with_then(gone), [])
        self.assertEqual(self.quit_with_then(gone, {"at": 4000, "launch": "2", "pkg": "com.example.emu"}), [])
        # Picked in Nano's menu while the old game still runs: the package is in front all along.
        self.assertEqual(self.quit_with_then({"at": 4000, "launch": "2"}), [])
        # The new game's own quit still falls back, once, at its own time.
        spec = {"driver": "key", "key": "Q", "then": "exit", "timeout_ms": 10000}
        self.assertEqual(self.quit_with_then(gone, {"at": 4000, "launch": "2", "pkg": "com.example.emu"},
                                             {"at": 6000, "run": spec, "action": "quit"}),
                         [{"at": 16000, "how": "exit"}])

    def test_toggle_tap_is_held_too(self):
        out = self.drive([{"at": 0, "run": {"driver": "key_toggle", "key": "SPACE"}, "action": "fast_forward"}], 1000)
        self.assertEqual(out["events"], [ev(0, SPACE, True), ev(HOLD, SPACE, False)])

    def test_key_hold_still_holds_until_toggled_off(self):
        spec = {"driver": "key_hold", "key": "R"}
        out = self.drive([{"at": 0, "run": spec, "action": "rewind"}], 5000)
        self.assertEqual(out["events"], [ev(0, R, True)])
        self.assertTrue(out["holding"])
        out = self.drive([{"at": 0, "run": spec, "action": "rewind"}, {"at": 900, "run": spec, "action": "rewind"}], 5000)
        self.assertEqual(out["events"], [ev(0, R, True), ev(900, R, False)])
        self.assertFalse(out["holding"])

    def test_a_tap_does_not_let_go_of_a_held_key(self):
        out = self.drive([{"at": 0, "run": {"driver": "key_hold", "key": "R"}, "action": "rewind"},
                          {"at": 50, "run": {"driver": "key", "key": "F2"}}], 5000)
        self.assertEqual(out["events"], [ev(0, R, True), ev(50, F2, True), ev(50 + HOLD, F2, False)])
        self.assertTrue(out["holding"])

    def test_a_new_hold_keeps_a_tap_held(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F2"}},
                          {"at": 10, "run": {"driver": "key_hold", "key": "R"}, "action": "rewind"}], 5000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(10, R, True), ev(HOLD, F2, False)])

    # key_sequence (disc_next in RetroArch: tray open, next disc, tray closed): each key tapped as the
    # key driver taps it, gap_ms apart; a second press waits for the first sequence to end.
    def test_disc_next_is_the_controllers_action(self):
        text = controller()
        self.assertIn('static final String DISC_NEXT = "disc_next";', text)
        self.assertIn("static final long SEQUENCE_GAP_MS = 150;", text)

    def test_sequence_taps_each_key_in_turn(self):
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}], 2000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False), ev(150, F4, True),
                                         ev(150 + HOLD, F4, False), ev(300, F2, True), ev(300 + HOLD, F2, False)])
        self.assertFalse(out["holding"])

    def test_sequence_gap_defaults_and_follows_the_profile(self):
        out = self.drive([{"at": 10, "run": {"driver": "key_sequence", "keys": ["F2", "F4"]},
                           "action": "disc_next"}], 2000)
        self.assertEqual(out["events"], [ev(10, F2, True), ev(10 + HOLD, F2, False), ev(160, F4, True),
                                         ev(160 + HOLD, F4, False)])
        out = self.drive([{"at": 0, "run": {"driver": "key_sequence", "keys": ["KEYCODE_F2", "F4"], "gap_ms": 400},
                           "action": "disc_next"}], 2000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False), ev(400, F4, True),
                                         ev(400 + HOLD, F4, False)])

    def test_sequence_with_a_modifier_wraps_each_key(self):
        out = self.drive([{"at": 0, "run": {"driver": "key_sequence", "keys": ["F", "Q"], "mods": ["CTRL"],
                                            "gap_ms": 200}, "action": "disc_next"}], 2000)
        self.assertEqual(out["events"], [ev(0, CTRL, True, META_CTRL), ev(0, F, True, META_CTRL),
                                         ev(HOLD, F, False, META_CTRL), ev(HOLD, CTRL, False),
                                         ev(200, CTRL, True, META_CTRL), ev(200, Q, True, META_CTRL),
                                         ev(200 + HOLD, Q, False, META_CTRL), ev(200 + HOLD, CTRL, False)])

    def test_a_second_press_waits_for_the_first_sequence(self):
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"},
                          {"at": 50, "run": seq, "action": "disc_next"}], 3000)
        first = [ev(0, F2, True), ev(HOLD, F2, False), ev(150, F4, True), ev(150 + HOLD, F4, False),
                 ev(300, F2, True), ev(300 + HOLD, F2, False)]
        second = [ev(450, F2, True), ev(450 + HOLD, F2, False), ev(600, F4, True), ev(600 + HOLD, F4, False),
                  ev(750, F2, True), ev(750 + HOLD, F2, False)]
        self.assertEqual(out["events"], first + second)

    def two_swaps(self, *steps, second):
        """Two disc swaps, the second's first key down at SECOND; STEPS come after the first press at 0."""
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        press = {"run": seq, "action": "disc_next"}
        out = self.drive([{"at": 0, **press}] + [{**s, **press} if s.pop("press", False) else s for s in steps], 3000)
        want = []
        for start in (0, second):
            for i, key in enumerate((F2, F4, F2)):
                want += [[start + 150 * i, key, True], [start + 150 * i + HOLD, key, False]]
        return [[e["at"], e["key"], e["down"]] for e in out["events"]], want

    def test_a_second_press_near_the_end_is_a_whole_sequence(self):
        """Disc 3: a second swap pressed as the first one's last key is down, or just let go. Its Page Up let
        go and pressed again at one instant is no press to RetroArch, and the tray would stay open."""
        for at in (301, 350, 399, 401, 449):
            got, want = self.two_swaps({"at": at, "press": True}, second=450)
            self.assertEqual(got, want, at)

    def test_a_handler_held_up_keeps_two_sequences_apart(self):
        """The handler stands still from before the last key's release (400) until after the first sequence's
        end (450): the second still starts 50 ms after the release, pressed before the stall or after it."""
        for steps in ([{"at": 50, "press": True}, {"at": 360, "stall": 470}],
                      [{"at": 350, "press": True}, {"at": 360, "stall": 470}],
                      [{"at": 360, "stall": 470}, {"at": 470, "press": True}]):
            got, want = self.two_swaps(*steps, second=520)
            want[5][0] = 470   # let go late
            self.assertEqual(got, want)

    def test_sequence_after_one_ended_starts_at_once(self):
        seq = {"driver": "key_sequence", "keys": ["F2", "F4"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"},
                          {"at": 1000, "run": seq, "action": "disc_next"}], 3000)
        self.assertEqual(out["events"][4:], [ev(1000, F2, True), ev(1000 + HOLD, F2, False), ev(1150, F4, True),
                                             ev(1150 + HOLD, F4, False)])

    def test_reset_holds_the_rest_of_a_sequence_until_the_app_is_back(self):
        """The Quick Menu over the game: the tap goes up at once, and the keys still to come wait (half a
        disc swap would leave RetroArch's tray open). Looked at every POLL ms; once the app is back in
        front, the next tap SETTLE ms after, then the rest gap_ms apart."""
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 50, "reset": True, "front": False},
                          {"at": 2000, "front": True}], 5000)
        back = 50 + 8 * POLL   # the first look with the app in front
        self.assertEqual(out["events"], [ev(0, F2, True), ev(50, F2, False),
                                         ev(back + SETTLE, F4, True), ev(back + SETTLE + HOLD, F4, False),
                                         ev(back + SETTLE + 150, F2, True), ev(back + SETTLE + 150 + HOLD, F2, False)])
        self.assertFalse(out["holding"])

    def test_a_sequence_waits_while_the_app_is_not_in_front(self):
        """Asleep or under the overlay without a reset: the next tap waits rather than queue in a frozen app."""
        seq = {"driver": "key_sequence", "keys": ["F2", "F4"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 120, "front": False},
                          {"at": 1000, "front": True}], 5000)
        back = 150 + 4 * POLL
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False),
                                         ev(back + SETTLE, F4, True), ev(back + SETTLE + HOLD, F4, False)])

    def test_a_press_while_one_waits_finishes_it(self):
        """The player presses again before it went on: the rest goes now, and no second sequence."""
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 200, "reset": True, "front": False},
                          {"at": 900, "front": True}, {"at": 1010, "run": seq, "action": "disc_next"}], 5000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False), ev(150, F4, True), ev(200, F4, False),
                                         ev(1010, F2, True), ev(1010 + HOLD, F2, False)])

    def test_another_launch_or_app_drops_the_rest(self):
        """A game launched from the overlay, or another app: the rest would land in it, so it goes."""
        seq = {"driver": "key_sequence", "keys": ["F2", "F4", "F2"], "gap_ms": 150}
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 50, "reset": True, "front": False},
                          {"at": 1000, "launch": "2"}, {"at": 2000, "front": True}], 5000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(50, F2, False)])
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 50, "reset": True, "front": False},
                          {"at": 1000, "pkg": "com.example.other", "front": True}], 5000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(50, F2, False)])
        # A new press there is a sequence of its own.
        out = self.drive([{"at": 0, "run": seq, "action": "disc_next"}, {"at": 50, "reset": True, "front": False},
                          {"at": 1000, "launch": "2", "front": True}, {"at": 1010, "run": seq, "action": "disc_next"}],
                         5000)
        self.assertEqual(out["events"][2:], [ev(1010, F2, True), ev(1010 + HOLD, F2, False), ev(1160, F4, True),
                                             ev(1160 + HOLD, F4, False), ev(1310, F2, True),
                                             ev(1310 + HOLD, F2, False)])

    def test_the_wait_and_its_timings_are_the_controllers(self):
        text = controller()
        self.assertIn(f"static final long SEQUENCE_RESUME_POLL_MS = {POLL};", text)
        self.assertIn(f"static final long SEQUENCE_RESUME_SETTLE_MS = {SETTLE};", text)

    def test_sequence_with_an_unknown_key_sends_nothing(self):
        """Half a disc swap would leave RetroArch's tray open."""
        for keys in (["F2", "NOT_A_KEY", "F2"], [], None):
            spec = {"driver": "key_sequence", "gap_ms": 150}
            if keys is not None:
                spec["keys"] = keys
            out = self.drive([{"at": 0, "run": spec, "action": "disc_next"}], 2000)
            self.assertEqual(out["events"], [], keys)

    # m64hk53: the key driver's "repeat", the key-down's repeat count.
    def test_a_tap_goes_down_with_no_repeat_by_default(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F4"}, "action": "load_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, F4, True, repeat=0), ev(HOLD, F4, False, repeat=0)])

    def test_repeat_is_the_downs_repeat_count(self):
        """One down that looks held (M64Plus FZ's hold check), one up with 0, nothing in between."""
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F4", "repeat": 10}, "action": "load_state"}],
                         1000)
        self.assertEqual(out["events"], [ev(0, F4, True, repeat=10), ev(HOLD, F4, False)])

    def test_repeat_leaves_the_modifiers_at_zero(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F", "mods": ["CTRL"], "repeat": 3}}], 1000)
        self.assertEqual(out["events"], [ev(0, CTRL, True, META_CTRL), ev(0, F, True, META_CTRL, repeat=3),
                                         ev(HOLD, F, False, META_CTRL), ev(HOLD, CTRL, False)])

    def test_a_negative_repeat_is_zero(self):
        out = self.drive([{"at": 0, "run": {"driver": "key", "key": "F4", "repeat": -5}}], 1000)
        self.assertEqual(out["events"], [ev(0, F4, True), ev(HOLD, F4, False)])


def shipped(name):
    with open(os.path.join(util.MODS, "hotkeys", name + ".json"), encoding="utf-8") as f:
        return json.load(f)["actions"]


class ShippedProfiles(util.TestCase):
    """The shipped profiles' specs, as the controller sends them (m64hk53)."""
    setUpClass = classmethod(KeyDrivers.setUpClass.__func__)
    tearDownClass = classmethod(KeyDrivers.tearDownClass.__func__)
    classes = None

    def setUp(self):
        super().setUp()
        if self.build_error:
            self.skipTest(self.build_error)

    drive = KeyDrivers.drive

    def test_m64plus_fz_save_load_fast_forward(self):
        """M64Plus FZ: F2 saves on its down; F4 is sent as a held key (repeat 10), so the hold for
        functions setting loads at once and only once; F6 is held while fast forward is on."""
        a = shipped("mupen64plus-fz")
        out = self.drive([{"at": 0, "run": a["save_state"], "action": "save_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, F2, True), ev(HOLD, F2, False)])
        out = self.drive([{"at": 0, "run": a["load_state"], "action": "load_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, F4, True, repeat=10), ev(HOLD, F4, False)])
        out = self.drive([{"at": 0, "run": a["fast_forward"], "action": "fast_forward"},
                          {"at": 2000, "run": a["fast_forward"], "action": "fast_forward"}], 3000)
        self.assertEqual(out["events"], [ev(0, F6, True), ev(2000, F6, False)])

    def test_scummvm_quick_save_is_alt_9_only(self):
        """ScummVM matches modifiers exactly (KeyState::hasFlags): Alt alone, no Shift, no Ctrl."""
        a = shipped("scummvm")
        out = self.drive([{"at": 0, "run": a["save_state"], "action": "save_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, ALT, True, META_ALT), ev(0, NINE, True, META_ALT),
                                         ev(HOLD, NINE, False, META_ALT), ev(HOLD, ALT, False)])

    def test_scummvm_quick_load_is_ctrl_9_only(self):
        a = shipped("scummvm")
        out = self.drive([{"at": 0, "run": a["load_state"], "action": "load_state"}], 1000)
        self.assertEqual(out["events"], [ev(0, CTRL, True, META_CTRL), ev(0, NINE, True, META_CTRL),
                                         ev(HOLD, NINE, False, META_CTRL), ev(HOLD, CTRL, False)])
