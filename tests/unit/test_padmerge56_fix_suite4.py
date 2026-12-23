"""padmerge56 round 4.

  R2-NANO-1  an app Nano closes (Quit, Close Game / Close App, Kill All) is no longer left_pkg before the
             home takes over, so its gammapad session ends there.
  R2-NANO-2  one multitap record per RetroArch folder in the shared sidecar (NanoRaMultitap_test.cpp).
"""
import unittest

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.test_padmerge56_fix_nanomenus import function_text
from tests.unit.test_padmerge56_fix_nanoslots import NANO, live
from tests.unit.padmerge56_tier import slow_tier

# The two functions as shipped, over a property map.
HARNESS = r"""
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include "NanoSlots.h"
#define PROPERTY_VALUE_MAX 92
static std::map<std::string, std::string> props;
static int property_get(const char* k, char* v, const char* d) {
    snprintf(v, PROPERTY_VALUE_MAX, "%s", props.count(k) ? props[k].c_str() : d);
    return (int)strlen(v);
}
static int property_set(const char* k, const char* v) { props[k] = v; return 0; }
static bool property_get_bool(const char* k, bool d) { return props.count(k) ? props[k] == "1" : d; }
namespace android {
struct NanoMenu {
    bool mRunnerSessionActive = false;
    void appSessionForgetLeft(const std::string& pkg);
    void appSessionEndIfNoApp();
};
__BODY__
}
int main() {
    android::NanoMenu m;
    const char* left = "sys.gammaos.nano.left_pkg";
    const char* session = android::nanoslots::kSessionProp;
    auto run = [&](const char* closing) {
        props = {{left, "a.game"}, {session, "3;a.game"}, {"sys.gammaos.nano.app_launched", "0"}};
        if (closing) m.appSessionForgetLeft(closing);
        m.appSessionEndIfNoApp();
        printf("%s|%s\n", props[left].c_str(), props[session].c_str());
    };
    run(nullptr);    // left running: keeps its session
    run("b.other");  // another app closed: the kept one stays
    run("a.game");   // the kept app closed
    run("");         // Kill All
}
"""


@slow_tier
class ClosedAppsEndTheirSession(util.TestCase):
    def test_the_kept_session_ends_only_when_its_app_is_closed(self):
        src = live(f"{NANO}/NanoMenuInput.cpp")
        body = "".join(function_text(src, sig) + "\n" for sig in (
            "void NanoMenu::appSessionForgetLeft(const std::string& pkg) {",
            "void NanoMenu::appSessionEndIfNoApp() {"))
        self.write("NanoSlots.h", units.section_new_side(util.thimsy_patch(text=True), f"{NANO}/NanoSlots.h") + "\n")
        main = self.write("harness.cpp", HARNESS.replace("__BODY__", body))
        exe = self.path("harness")
        self.assertOk(util.run(["g++", "-std=c++17", "-Wall", "-Werror", "-I", self.tmp, "-o", exe, main]))
        proc = util.run([exe])
        self.assertOk(proc)
        kept, other, closed, every = proc.stdout.split()
        self.assertEqual(kept, "a.game|3;a.game")
        self.assertEqual(other, "a.game|3;a.game")
        for line in (closed, every):
            self.assertEqual(line, "|4;")


class EveryCloseForgetsFirst(unittest.TestCase):
    """The callers do not link on the host: their order on the patch's postimage."""

    def test_kill_all_close_and_quit(self):
        overlay = live(f"{NANO}/NanoMenuOverlay.cpp")
        kill = overlay.index('appSessionForgetLeft("");')
        self.assertLess(kill, overlay.index("overlayBecameHome();", kill))
        self.assertLess(overlay.index("overlayBecameHome();", kill), overlay.index("quickKillApps(true, ", kill))
        close = overlay.index("if (!pkg.empty()) appSessionForgetLeft(pkg);   // closed: its session ends at the home")
        self.assertLess(close, overlay.index("overlayBecameHome();   // the Quick Menu Close", close))
        quit_ = function_text(overlay, "void NanoMenu::overlayQuitToHome(bool keepApp) {")
        self.assertLess(quit_.index("else if (!pkg.empty()) appSessionForgetLeft(pkg);"),
                        quit_.index("overlayBecameHome();"))


if __name__ == "__main__":
    unittest.main()
