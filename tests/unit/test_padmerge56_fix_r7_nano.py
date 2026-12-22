"""padmerge56 review round 7, Nano.

  R3F-1  Controller Enable turned Off during a session: slots_gen and the last slots file stay until a
         restart, so every launch waited the whole 300 ms for a gammapad that no longer runs.
  R3F-2  the row light of External Controllers: no tint on the cursor row (the dot alone, plan section
         10.2) in the XMB and DSi lists, and the XMB tint fades with its row at the list's edges.

What runs is the shipped code, sliced out of the patch, over stand-ins for properties, clock and drawing.
"""
import unittest

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.test_padmerge56_fix_nanomenus import function_text
from tests.unit.test_padmerge56_fix_nanoslots import NANO, live

CXX = ["g++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror"]


def between(text, start, end):
    """TEXT from START (which must be there once) to the end of the first END after it."""
    assert text.count(start) == 1, (text.count(start), start)
    i = text.index(start)
    return text[i:text.index(end, i) + len(end)]


SESSION_HARNESS = r"""
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include "NanoSlots.h"
#define ALOGW(...) (void)(warned++, snprintf(logLine, sizeof logLine, __VA_ARGS__))
static int warned = 0;
static char logLine[256];
static std::map<std::string, std::string> props;
static int64_t now = 1000;
struct prop_info {};
static const prop_info* __system_property_find(const char* k) {
    static const prop_info found;
    return props.count(k) ? &found : nullptr;
}
static int property_set(const char* k, const char* v) { props[k] = v; return 0; }
static int fakeSleep(unsigned us) { now += us / 1000; return 0; }
#define usleep fakeSleep
struct Worker {   // std::thread's stand-in: runs at once, so the clock tells what the launch waited
    template <class F> explicit Worker(F f) { f(); }
    void detach() {}
};
namespace android {
namespace base {
static std::string GetProperty(const std::string& k, const std::string& d) {
    return props.count(k) && !props[k].empty() ? props[k] : d;
}
}
static int64_t uptimeMillis() { return now; }
struct LaunchTuple {   // NanoLaunchCommit.h's, for the one write the held start makes
    std::string start;
    LaunchTuple& retroarch(const char* v) { start = v; return *this; }
};
static void commitLaunch(const LaunchTuple& t) { props["service.bootanim.nano_retroarch"] = t.start; }
struct NanoMenu {
    std::atomic<bool> mLaunchTriggerHeld{false};
    int appSessionWrite(const std::string&) { return 8; }   // the seq after the slots file's last one
    void appSessionAckThenFire(int seq);
    static bool appSessionAnswered();
    static bool appSessionWait(int seq, const std::atomic<bool>* whileTrue);
    void fireHeldLaunchTrigger();
    void overlayWorker(bool startsApp, const std::string& pkg);
};
__BODY__
void NanoMenu::overlayWorker(bool startsApp, const std::string& pkg) {
__OVERLAY__
}
}
int main() {
    using namespace android;
    auto run = [](const char* what, bool published, const char* enable) {
        for (bool overlay : {false, true}) {
            props.clear();
            if (published) props[nanoslots::kSlotsGenProp] = "12";
            if (enable) props[nanoslots::kEnableKey] = enable;
            warned = 0;
            const int64_t t0 = now;
            NanoMenu m;
            if (overlay) {
                m.overlayWorker(true, "a.game");
            } else {
                m.mLaunchTriggerHeld.store(true);
                m.appSessionAckThenFire(8);
            }
            printf("%s %s waited=%d warned=%d started=%d\n", what, overlay ? "overlay" : "home", (int)(now - t0),
                   warned, overlay || props["service.bootanim.nano_retroarch"] == "1");
        }
    };
    run("off_since", true, "0");
    run("stored_true", true, "true");
    run("never", false, "1");
    run("on", true, "1");       // the answer never comes: the bound still holds
    run("unset", true, nullptr);
}
"""


class NoWaitWithoutGammapad(util.TestCase):
    def test_a_launch_waits_only_while_controller_enable_is_on(self):
        src = live(f"{NANO}/NanoMenuInput.cpp")
        body = "\n".join(function_text(src, sig) for sig in (
            "void NanoMenu::appSessionAckThenFire(int seq) {",
            "bool NanoMenu::appSessionAnswered() {",
            "bool NanoMenu::appSessionWait(int seq,",
            "void NanoMenu::fireHeldLaunchTrigger() {"))
        self.assertEqual(1, body.count("std::thread("))
        body = body.replace("std::thread(", "Worker(")
        overlay = between(live(f"{NANO}/NanoMenuOverlay.cpp"),
                          "        if (startsApp) {\n            const int seq = appSessionWrite(pkg);", "\n        }\n")
        # The last slots file gammapad left: session 7, this launch is 8.
        slots = self.write("slots", "boot b\nformat 1\nsession 7\nslot 1 live\n")
        header = units.section_new_side(util.thimsy_patch(text=True), f"{NANO}/NanoSlots.h") + "\n"
        self.assertEqual(1, header.count('"/data/misc/gammapad/slots"'))
        self.write("NanoSlots.h", header.replace('"/data/misc/gammapad/slots"', f'"{slots}"'))
        main = self.write("harness.cpp", SESSION_HARNESS.replace("__BODY__", body).replace("__OVERLAY__", overlay))
        exe = self.path("harness")
        self.assertOk(util.run(CXX + ["-I", self.tmp, "-o", exe, main]))
        proc = util.run([exe])
        self.assertOk(proc)
        got = dict(line.rsplit(" waited=", 1) for line in proc.stdout.splitlines())
        for where in ("home", "overlay"):
            for case in ("off_since", "stored_true", "never"):
                self.assertEqual("0 warned=0 started=1", got[f"{case} {where}"], f"{case} {where}")
            for case in ("on", "unset"):
                self.assertEqual("300 warned=1 started=1", got[f"{case} {where}"], f"{case} {where}")


LIGHT_HARNESS = r"""
#include <cmath>
#include <cstdio>
#include <vector>
struct Item { bool padRow; };
static float gLight = 1.0f, tint, dot;
static float extPadLightAlpha(const Item&) { return gLight; }
static void drawRoundedRect(float, float, float, float, float, float, float, float, float a) { tint = a; }
static void ps3FillCircle(float, float, float, float, float, float, float a) { dot = a; }
namespace ps3 {   // NanoMenuPS3.h
constexpr float ALPHA_FOCUS = 1.0f, ALPHA_INACTIVE = 0.48f;
static float devS(float v) { return v; }
static float devY(float v) { return v; }
}
static void xmb(const char* what, bool isActive, float y, float alphaMul, float mPs3ChromeIconReveal, float clock) {
    const float fTop = 0.0f, fBot = 720.0f, tx = 0, ty = 0, availW = 100, tSize = 20;
    const Item it{true};
    auto pspClockTextFade = [&] { return clock; };
    tint = dot = 0;
    for (int once = 0; once < 1; once++) {
__XMB_ALPHA__
        alpha *= pspClockTextFade();   // the file's own line there: AOSP base's, so not in the patch
__XMB_LIGHT__
    }
    printf("%s %.4f %.4f\n", what, tint, dot);
}
static void dsi(const char* what, int i, int sel) {
    const std::vector<Item> items{{true}, {true}};
    const float bx = 0, bw = 100, bh = 24, rowY = 0;
    auto X = [](float v) { return v; };
    auto Y = X, S = X;
    auto ndsRecolor = [](float&, float&, float&) {};
    (void)sel;   // so that a drawer without the rule fails on what it draws, not on a warning
    tint = dot = 0;
__DSI_LIGHT__
    printf("%s %.4f %.4f\n", what, tint, dot);
}
int main() {
    xmb("shown", false, 300, 1, 1, 1);
    xmb("crossfade", false, 300, 0.5f, 1, 1);
    xmb("cursor", true, 300, 1, 1, 1);
    xmb("top_edge", false, 10, 1, 1, 1);       // 10 of 40: a quarter
    xmb("bottom_edge", false, 710, 1, 1, 1);   // 10 of 20: half
    xmb("reveal", false, 300, 1, 0.5f, 1);
    xmb("clock", false, 300, 1, 1, 0.25f);
    dsi("dsi", 0, 1);
    dsi("dsi_cursor", 1, 1);
    gLight = 0.5f;                             // the light's own last 250 ms
    xmb("fading", false, 300, 1, 1, 1);
    dsi("dsi_fading", 0, 1);
}
"""


class RowLightDrawing(util.TestCase):
    def test_no_tint_on_the_cursor_row_and_it_fades_with_its_row(self):
        xmb = live(f"{NANO}/NanoMenuPS3Menu.cpp")
        render = live(f"{NANO}/NanoMenuRender.cpp")
        src = LIGHT_HARNESS
        for mark, text in {
            "__XMB_ALPHA__": between(xmb, "            float alpha = (isActive ? ps3::ALPHA_FOCUS : ps3::ALPHA_INACTIVE)",
                                     "if (alpha <= 0.01f) continue;"),
            "__XMB_LIGHT__": between(xmb, "            if (it.padRow) {\n                const float padLight", "\n            }\n"),
            "__DSI_LIGHT__": between(render, "        if (items[i].padRow) {\n            const float padLight", "\n        }\n"),
        }.items():
            src = src.replace(mark, text)
        main = self.write("light.cpp", src)
        exe = self.path("light")
        self.assertOk(util.run(CXX + ["-o", exe, main]))
        proc = util.run([exe])
        self.assertOk(proc)
        got = {n: (float(t), float(d)) for n, t, d in (line.split() for line in proc.stdout.splitlines())}
        want = {
            "shown": (0.16, 0.48), "crossfade": (0.08, 0.24), "cursor": (0.0, 1.0),
            "top_edge": (0.04, 0.12), "bottom_edge": (0.08, 0.24), "reveal": (0.08, 0.24),
            "clock": (0.04, 0.12), "fading": (0.08, 0.24),
            "dsi": (0.25, 1.0), "dsi_cursor": (0.0, 1.0), "dsi_fading": (0.125, 0.5),
        }
        self.assertEqual(want.keys(), got.keys())
        for name, (tint, dot) in want.items():
            self.assertAlmostEqual(tint, got[name][0], places=3, msg=name)
            self.assertAlmostEqual(dot, got[name][1], places=3, msg=name)


if __name__ == "__main__":
    unittest.main()
