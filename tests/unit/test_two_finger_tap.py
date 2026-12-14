"""The two-finger tap over a game: nano-144's PhoneWindowManager.NanoTwoFingerTap and the copy of
its rule Linux's thimsy-padd builds from, nano/NanoTwoFingerTap.h (W40-D3d, docs/linux/DECISIONS.md
CU-W40-D3-7; FEATURE-GAPS Q-18, PARITY PA-33). nano-144 is the reference: these pins fail when the
Java changes and the header does not, or the other way round. The header's behaviour is padd's
gtests' (linux/src/thimsy-padd/tests/touch_tap_test.cpp).
"""
import os
import re

from tests import util
from tests.unit import test_screen_arrangement as arrangement

HEADER = os.path.join(util.ROOT, "nano", "NanoTwoFingerTap.h")
PADD = os.path.join(util.ROOT, "linux", "src", "thimsy-padd", "src", "core")
CHORDS_INC = os.path.join(util.ROOT, "libthimsy", "include", "thimsy", "padd_settings.d", "chords.inc")


def _block(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i)]


class TwoFingerTapPins(util.TestCase):
    @classmethod
    def setUpClass(cls):
        patch = util.slurp(arrangement.PATCH, text=True)
        cls.java = _block(patch, "private final class NanoTwoFingerTap", "private void nanoSummonQuickMenu")
        cls.summon = _block(patch, "private void nanoSummonQuickMenu", "private void nanoSummonApplications")
        cls.over_app = _block(patch, "private boolean nanoOverApp(", "private boolean nanoAppHasFocus")
        cls.registered = "registerPointerEventListener(new NanoTwoFingerTap(), DEFAULT_DISPLAY)" in patch
        cls.header = util.slurp(HEADER, text=True)

    def constant(self, name):
        m = re.search(r"constexpr (?:int64_t|int|double) %s = ([^;]+);" % name, self.header)
        self.assertIsNotNone(m, name)
        return m.group(1).strip()

    def test_android_watches_the_touchscreen_beside_the_app(self):
        # A pointer listener: the app gets every touch too, as padd opens the panel without a grab.
        self.assertTrue(self.registered)
        self.assertIn("SOURCE_TOUCHSCREEN", self.java)
        main = util.slurp(os.path.join(util.ROOT, "linux", "src", "thimsy-padd", "src", "main.cpp"), text=True)
        sync = _block(main, "void Daemon::syncTouchscreens()", "void Daemon::touchEvents(")
        self.assertNotIn("grab()", sync)
        self.assertNotIn("hide()", sync)

    def test_the_timings(self):
        self.assertIn("e.getEventTime() - mDownAt > 250", self.java)
        self.assertEqual(self.constant("kSecondDownMs"), "250")
        self.assertIn("e.getEventTime() - mTwoAt < 400", self.java)
        self.assertEqual(self.constant("kLiftMs"), "400")
        self.assertIn("tMs - downAt_ > kSecondDownMs", self.header)
        self.assertIn("tMs - twoAt_ < kLiftMs", self.header)

    def test_exactly_two_fingers_and_the_slop(self):
        self.assertIn("e.getPointerCount() != 2", self.java)
        self.assertIn("contacts != 2", self.header)
        # Twice ViewConfiguration's touch slop (8 dp in AOSP's config_viewConfigurationTouchSlop).
        self.assertIn("getScaledTouchSlop() * 2f", self.java)
        self.assertEqual(self.constant("kSlopTouchSlops"), "2")
        self.assertEqual(self.constant("kTouchSlopDp"), "8")
        self.assertIn("> mSlop", self.java)
        self.assertIn("> slopX_", self.header)

    def test_the_switch_is_off_by_default(self):
        m = re.search(r'getBoolean\("([^"]+)", (\w+)\)', self.java)
        self.assertEqual(m.groups(), ("persist.gammaos.nano.two_finger_quickmenu", "false"))
        self.assertIn('kProp = "%s"' % m.group(1), self.header)
        chords = util.slurp(CHORDS_INC, text=True)
        self.assertIn('THIMSY_PADD_KEY(kTwoFingerTapKey, "%s")' % m.group(1), chords)
        self.assertIn("THIMSY_PADD_WATCH(kTwoFingerTapKey)", chords)
        # nano-144 has no Settings row for it, so Linux adds none.
        self.assertNotIn("THIMSY_PADD_SETTING(kTwoFingerTapKey)", chords)
        self.assertIn("bool twoFingerTap = false;", util.slurp(os.path.join(PADD, "Chords.h"), text=True))

    def test_it_opens_the_quick_menu_only_over_an_app_with_the_menu_hidden(self):
        self.assertIn("nanoOverApp(", self.java)
        self.assertIn("nanoSummonQuickMenu(", self.java)
        self.assertIn('"sys.gammaos.nano.qs_summon", "1"', self.summon)
        self.assertIn('"sys.gammaos.nano.show_overlay", "1"', self.summon)
        self.assertIn('"sys.gammaos.nano.show_overlay", "0"', self.over_app)
        router = util.slurp(os.path.join(PADD, "Router.cpp"), text=True)
        tap = _block(router, "bool Router::twoFingerTap(", "int64_t Router::nextDeadlineNs()")
        self.assertIn("get(pp::kShowOverlayKey) == \"1\"", tap)
        self.assertIn("a.summon = 1;", tap)
