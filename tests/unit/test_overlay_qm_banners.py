"""W40-D3b (OVERLAY-QM, CU-W40-D3-4): banners and pop-ups over a game on Linux.

The overlay's layer is the overlay layer seam's (CU-OVERLAY-SEAM). Linux's plane-hook layer has no
SurfaceControl, so the shared code that asks whether the overlay has its layer asks the seam's ready(),
not mFlingerSurfaceControl: the parked banner (an app's toast, the session's low-battery notice) and a
pop-up's raise over a game then work on Linux as on nano-144. On Android ready() and
mFlingerSurfaceControl agree in overlay mode (both come from the one create). The crop stays the
firmware's: Linux's layer shows the whole buffer, transparent around the banner.
"""
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NANO = os.path.join(ROOT, "nano")
RENDER = "NanoMenuRender.cpp"
PROMPT = "NanoMenuPrompt.cpp"
LINUX_LAYER = "platform/linux/OverlayLayer.cpp"


class OverlayBanners(unittest.TestCase):
    def left(self, rel):
        with open(os.path.join(NANO, rel), encoding="utf-8") as f:
            return f.read()

    def test_the_parked_banner_asks_the_seam(self):
        render = self.left(RENDER)
        tick = render[render.index("void NanoMenu::bannerParkedTick()"):render.index("void NanoMenu::bannerLayerRelease(bool hide)")]
        self.assertNotIn("mFlingerSurfaceControl != nullptr", tick)
        show = tick[tick.index("const bool show ="):tick.index(";", tick.index("const bool show ="))]
        # Asked last, so the seam binds Linux's target only when a banner is drawn.
        self.assertTrue(show.rstrip().endswith("nanoseam::overlaylayer::ready()"))
        release = render[render.index("void NanoMenu::bannerLayerRelease(bool hide)"):render.index("void NanoMenu::renderParkedBanner()")]
        self.assertNotIn("mFlingerSurfaceControl != nullptr", release)
        self.assertIn("if (mBannerLayerShown && nanoseam::overlaylayer::ready()) {", release)

    def test_a_pop_up_over_a_game_asks_the_seam(self):
        prompt = self.left(PROMPT)
        self.assertIn('if (!mOverlayShown && !nanoseam::overlaylayer::ready()) return "no layer";', prompt)
        self.assertNotIn("mFlingerSurfaceControl == nullptr", prompt)
        self.assertIn('#include "platform/seams/OverlayLayer.h"', prompt)

    def test_linux_shows_the_whole_buffer(self):
        layer = self.left(LINUX_LAYER)
        crop = layer[layer.index("void setCrop("):layer.index("void setOpaque(")]
        self.assertIn('sendToHook("show");', crop)
        self.assertIn('sendToHook("hide");', crop)
        self.assertNotIn("crop ", crop.split("{", 1)[1].replace("// ", ""))
        self.assertNotIn("TODO(OVERLAY-QM)", layer)

    def body(self, rel, head, end):
        src = self.left(rel)
        at = src.index(head)
        return src[at:src.index(end, at)]

    def test_a_pop_up_never_stays_up_where_it_is_not_seen(self):
        """PR 160: a pop-up that was up and armed when the screen went off took Right and Cross in the dark."""
        covered = self.body(PROMPT, "const char* NanoMenu::promptCoveredReason() {", "\n}")
        for why in ("boot screen", "first setup", "system update", "screen off"):
            self.assertIn('return "%s";' % why, covered)
        busy = self.body(PROMPT, "const char* NanoMenu::promptBusyReason() {", "\n}")
        self.assertIn("if (const char* covered = promptCoveredReason()) return covered;", busy)
        poll = self.body(PROMPT, "void NanoMenu::promptPoll() {", "\n}")
        self.assertIn("if (const char* covered = promptCoveredReason()) promptSetAside(covered);", poll)
        aside = self.body(PROMPT, "void NanoMenu::promptSetAside(const char* why) {", "\n}")
        self.assertIn("promptBusy(d.req.id, d.seq);", aside)
        self.assertNotIn("answer(", aside)
        # The panel Nano turns off itself: its loop stands still there, so the pop-up goes first.
        sleep = self.body("NanoMenuInput.cpp", "bool NanoMenu::enterDrmSleep(bool alreadyAsleep) {", "videoHardFree();")
        self.assertIn('promptSetAside("screen off");', sleep)

    def test_the_cpu_quick_menus_presses_answer_no_pop_up(self):
        rescue = 'if (property_get_bool("sys.gammaos.nano.rescue_active", false)) return'
        key = self.body(PROMPT, "bool NanoMenu::promptKey(", "\n}")
        self.assertLess(key.index(rescue), key.index("mPromptDlg.key("))
        touch = self.body(PROMPT, "void NanoMenu::promptTouchFrame() {", "\n}")
        self.assertLess(touch.index(rescue), touch.index("mPromptLayout.allow.contains("))

    def test_a_busy_request_is_read_again(self):
        """thimsy-session publishes its question once: a Nano that was busy looks again by itself."""
        poll = self.body(PROMPT, "void NanoMenu::promptPoll() {", "\n}")
        again = poll.index("now - mPromptBusyMs >= nanoprompt::kBusyAgainMs")
        self.assertLess(again, poll.index("__system_property_find(nanoprompt::kReqProp)"))
        self.assertIn("mPromptReqSerial = 0;", poll[again:poll.index("}", again)])
        # Every "busy" goes through the one place that notes the time.
        self.assertEqual(self.left(PROMPT).count('"busy", 0)'), 1)

    def test_the_parked_home_keeps_the_pop_ups_until_the_hand_over_is_written(self):
        park = self.body(PROMPT, "void NanoMenu::promptPark() {", "\n}")
        self.assertIn('"handoff").c_str()) != 0) return;', park)
        self.assertLess(park.index("!= 0) return;"), park.index("mPromptOwner = false;"))


class FullScreenPicturesKeepTheOverlayOpaque(unittest.TestCase):
    """PR 160: the music player's Canyon and Globe and the time zone globe left a blending behind that
    makes holes in the overlay's alpha: over a running game, the game shone through the edges of the
    player's text and through its darkened panels, which are drawn after them."""

    PICTURES = ("NanoMenuMusicCanyon.cpp", "NanoMenuMusicGlobe.cpp", "NanoMenuPS3Globe.cpp")

    def alpha_factors(self, rel):
        """The alpha factors (source, destination) of the last blending the file sets."""
        with open(os.path.join(NANO, rel), encoding="utf-8") as f:
            calls = re.findall(r"^ *glBlendFunc(?:Separate)?\(([^)]*)\);", f.read(), re.M)
        return [a.strip() for a in calls[-1].split(",")][-2:]

    def test_a_panel_drawn_after_it_leaves_no_hole(self):
        for rel in self.PICTURES:
            for a in (0.0, 0.45, 0.5, 1.0):   # a text's soft edge, the player's darkening, solid
                value = {"GL_ONE": 1.0, "GL_SRC_ALPHA": a, "GL_ONE_MINUS_SRC_ALPHA": 1.0 - a}
                src, dst = self.alpha_factors(rel)
                with self.subTest(file=rel, alpha=a):
                    self.assertAlmostEqual(a * value[src] + 1.0 * value[dst], 1.0)
