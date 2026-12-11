"""W40-D3b (OVERLAY-QM, CU-W40-D3-4): banners and pop-ups over a game on Linux.

The overlay's layer is the overlay layer seam's (CU-OVERLAY-SEAM). Linux's plane-hook layer has no
SurfaceControl, so the shared code that asks whether the overlay has its layer asks the seam's ready(),
not mFlingerSurfaceControl: the parked banner (an app's toast, the session's low-battery notice) and a
pop-up's raise over a game then work on Linux as on nano-144. On Android ready() and
mFlingerSurfaceControl agree in overlay mode (both come from the one create). The crop stays the
firmware's: Linux's layer shows the whole buffer, transparent around the banner.
"""
import os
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
