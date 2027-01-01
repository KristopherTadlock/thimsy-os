"""gammapad's "D-pad Acts As" over sessions and menus (docs/linux/DECISIONS.md CU-DPAD-AXIS).

GamepadManager's own functions of the mode, the sessions and the slot tick run on the host in a stand-in class with the
rules they share with thimsy-padd (NanoDpadAxis.h): what counts as another game (its reset), what does not (a restart of
the daemon in a game, a session number read twice, a runner's session written again), and an emulator's own menu.
thimsy-padd's half is linux/src/thimsy-padd/tests/dpad_axis_test.cpp."""
from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_padmerge56_fix_r6_native as r6
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_gammapad import GP, PLANNER

DPAD = "frameworks/base/cmds/gammaos-nano/NanoDpadAxis.h"
CUT = ("void GamepadManager::launchedAgain(", "void GamepadManager::startSlotSession(", "void GamepadManager::endSlotSession() {",
       "void GamepadManager::followSession() {", "void GamepadManager::followDpadAxis() {",
       "void GamepadManager::chooseDpadAxis(", "void GamepadManager::resetDpadAxis() {", "void GamepadManager::dpadForMenu() {",
       "void GamepadManager::storeDpadAxis(bool choice) {",
       "void GamepadManager::startDpadAxis(", "void GamepadManager::tellDpadAxis() {", "void GamepadManager::slotTick() {")

HARNESS = r'''
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include "NanoDpadAxis.h"
#include "PadSlots.h"

namespace da = android::dpadaxis;
struct Gate { void setTrack(bool) {} };
struct Transformer {
    da::Mode mode = da::Mode::Dpad;
    da::Mode dpadAxis() const { return mode; }
    void setDpadAxis(da::Mode m) { mode = m; }
};
struct Browser {
    int opens = 0;
    bool active = false;
    void opened() { ++opens; }
    bool isActive() const { return active; }
};
struct Lifecycle {
    void startSession(const std::string&, int) {}
    void endSession() {}
};
static bool appHasFocus(bool, const std::string& fg, bool, bool) { return fg.rfind("app.", 0) == 0; }

class GamepadManager {
public:
    GamepadManager() { android::base::SetProperty(da::kBuiltinSticksKey, "none"); }
    std::unique_ptr<Browser> mBrowserMode = std::make_unique<Browser>();
    std::unique_ptr<Transformer> mTransformer = std::make_unique<Transformer>();
    Gate mTriggerGate;
    Lifecycle mLifecycle;
    android::padslots::SeqTracker mSessionSeqTracker;
    android::padslots::PlayersTable mPlayers;
    android::base::CachedProperty mFgPkgProp{"sys.gammaos.gamepad.fg_pkg"};
    android::base::CachedProperty mDpadAxisProp{da::kModeKey}, mDpadResetProp{da::kResetKey}, mBuiltinSticksProp{da::kBuiltinSticksKey};
    da::Sticks mSticks;
    da::Mode mDpadMode = da::Mode::Dpad;
    bool mDpadChosen = false, mDpadFresh = false, mDpadRead = false, mDpadSay = false, mDpadReset = true, mGameHasPad = true, mMenu = false;
    bool mSessionFromFg = false, mSessionsFound = false, mSlotsDirty = false, mSlotInitDone = true, mCompanionRetry = false;
    int mDpadWait = 0;
    int64_t mSessionSeq = 0;
    std::string mDpadSeen, mSessionPkg, mLastFgPkg;

    void planPendingMembers() {}
    void handleSlotCommands() { followSession(); }
    void reconcileSlotDevices() {}
    void updateGate() {}
    void readPlayersTxt(bool) {}
    void applyCompanionGrabs() {}
    void eraseDueVibrate() {}
    void publishSlots() {}
    void ensureTriggerKeys() {}
    void syncSources() {}
    bool menuTakesPad() { return mMenu; }
    bool menuTakesPadFromModes() { return mMenu; }
    bool overApp() { return !mMenu && !mSessionPkg.empty(); }

    void launchedAgain(const std::string& pkg);
    void startSlotSession(const std::string& pkg, bool fromFg);
    void endSlotSession();
    void followSession();
    void followDpadAxis();
    void chooseDpadAxis(da::Mode mode);
    void resetDpadAxis();
    void dpadForMenu();
    void storeDpadAxis(bool choice = false);
    void startDpadAxis(const std::string& pkg, bool fromFg);
    void tellDpadAxis();
    void slotTick();

    void session(const char* value) { android::base::SetProperty("sys.gammaos.gamepad.session", value); turn(); }
    void front(const char* pkg) { android::base::SetProperty("sys.gammaos.gamepad.fg_pkg", pkg); turn(); }
    // As run(): the start's own session value is no news.
    void turn() {
        if (!mStarted) mSessionSeqTracker.initFrom(android::base::GetProperty("sys.gammaos.gamepad.session", ""));
        mStarted = true;
        slotTick();
        followDpadAxis();
    }
    bool mStarted = false;
};

@CUT@

static int failed = 0;
#define EXPECT(c) do { if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
static std::string prop(const char* key) { return android::base::GetProperty(key, ""); }
static void clean() {
    for (const char* key : {da::kModeKey, da::kResetKey, da::kKeptKey, da::kSaidKey, "sys.gammaos.gamepad.session",
                            "sys.gammaos.gamepad.fg_pkg", da::kDefaultKey}) android::base::SetProperty(key, "");
}

int main() {
    {   // a game, another one of the same app (a new number of Nano's), the same number again
        clean();
        GamepadManager m;
        m.turn();
        m.session("1;app.retroarch");
        m.front("app.retroarch");
        m.chooseDpadAxis(da::Mode::Left);
        m.turn();
        EXPECT(m.mTransformer->mode == da::Mode::Left && prop(da::kModeKey) == "left");
        const int opens = m.mBrowserMode->opens;
        m.turn();
        EXPECT(m.mDpadMode == da::Mode::Left && m.mBrowserMode->opens == opens);
        m.session("2;app.retroarch");
        EXPECT(m.mDpadMode == da::Mode::Dpad && prop(da::kModeKey) == "dpad" && m.mBrowserMode->opens == opens + 1);
        EXPECT(m.mSessionPkg == "app.retroarch");
        // Home and back is no end of an app Nano started: its choice stays.
        m.chooseDpadAxis(da::Mode::Left);
        m.front("");
        m.front("app.retroarch");
        EXPECT(m.mDpadMode == da::Mode::Left);
        m.session("3;app.other");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // with the reset off none of it changes the mode
        clean();
        android::base::SetProperty(da::kResetKey, "0");
        GamepadManager m;
        m.turn();
        m.session("1;app.one");
        m.chooseDpadAxis(da::Mode::Right);
        m.session("2;app.one");
        m.session("3;app.two");
        EXPECT(m.mDpadMode == da::Mode::Right && prop(da::kKeptKey) == "right");
    }
    {   // a runner's session is written again as its package comes to the front
        clean();
        GamepadManager m;
        m.turn();
        m.session("1;runner:one");
        m.chooseDpadAxis(da::Mode::Left);
        m.session("2;runner:one");
        EXPECT(m.mDpadMode == da::Mode::Left);
        m.session("3;runner:two");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    for (bool nanos : {false, true}) {   // the daemon starts again in a game; an event of the pad comes before the first tick
        clean();
        android::base::SetProperty(da::kModeKey, "left");
        android::base::SetProperty("sys.gammaos.gamepad.fg_pkg", "app.game");
        if (nanos) android::base::SetProperty("sys.gammaos.gamepad.session", "7;app.game");
        GamepadManager m;
        m.followDpadAxis();
        m.turn();
        EXPECT(m.mDpadMode == da::Mode::Left && m.mTransformer->mode == da::Mode::Left);
        EXPECT(m.mSessionPkg == "app.game");
        m.front("app.next");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
        m.session("8;app.next");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // the four buttons that open an emulator's menu
        const struct { da::Mode mode, then; } cases[] = {{da::Mode::Right, da::Mode::Dpad}, {da::Mode::Both, da::Mode::Dpad},
                                                         {da::Mode::Left, da::Mode::Left}, {da::Mode::Dpad, da::Mode::Dpad}};
        for (const auto& c : cases) {
            clean();
            GamepadManager m;
            m.turn();
            m.session("1;app.one");
            m.chooseDpadAxis(c.mode);
            m.turn();
            const std::string said = prop(da::kSaidKey);
            m.dpadForMenu();
            m.turn();
            EXPECT(m.mDpadMode == c.then);
            EXPECT((prop(da::kSaidKey) != said) == (c.mode != c.then));
        }
        clean();
        GamepadManager m;
        m.turn();
        m.session("1;app.browser");
        m.chooseDpadAxis(da::Mode::Both);
        m.mBrowserMode->active = true;   // it has the D-pad itself
        m.dpadForMenu();
        EXPECT(m.mDpadMode == da::Mode::Both);
        m.mBrowserMode->active = false;
        m.mMenu = true;   // the buttons are Nano's menu's
        m.dpadForMenu();
        EXPECT(m.mDpadMode == da::Mode::Both);
    }
    {   // Nano's default comes with a game's session, for its package and Nano's own runner only
        clean();
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.one");
        m.session("1;app.one");
        EXPECT(m.mDpadMode == da::Mode::Left && prop(da::kModeKey) == "left" && prop(da::kSaidKey) == "");
        m.session("2;app.other");   // written for another package
        EXPECT(m.mDpadMode == da::Mode::Dpad);
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.two");
        m.session("3;runner:one");
        EXPECT(m.mDpadMode == da::Mode::Left);
        m.session("4;");   // the end: a new number with no package
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // the same app launched again takes the new default
        clean();
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.one");
        m.session("1;app.one");
        android::base::SetProperty(da::kDefaultKey, "right;game;app.one");
        m.session("2;app.one");
        EXPECT(m.mDpadMode == da::Mode::Right);
    }
    {   // an app Android brought up by itself takes none
        clean();
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.one");
        m.front("app.one");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // the daemon starting again in a game applies nothing
        clean();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.game");
        android::base::SetProperty("sys.gammaos.gamepad.session", "7;app.game");
        android::base::SetProperty("sys.gammaos.gamepad.fg_pkg", "app.game");
        GamepadManager m;
        m.followDpadAxis();
        m.turn();
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // reset off: a default is not kept, the player's choice comes back, the game's own setting comes first
        clean();
        android::base::SetProperty(da::kResetKey, "0");
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.one");
        m.session("1;app.one");
        EXPECT(m.mDpadMode == da::Mode::Left && prop(da::kKeptKey) == "");
        m.chooseDpadAxis(da::Mode::Right);
        EXPECT(prop(da::kKeptKey) == "right");
        m.session("2;app.one");
        EXPECT(m.mDpadMode == da::Mode::Right);
        android::base::SetProperty(da::kDefaultKey, "dpad;game;app.one");
        m.session("3;app.one");
        EXPECT(m.mDpadMode == da::Mode::Dpad && prop(da::kKeptKey) == "right");
    }
    {   // with a left stick nothing is taken
        clean();
        android::base::SetProperty(da::kBuiltinSticksKey, "left");
        GamepadManager m;
        android::base::SetProperty(da::kBuiltinSticksKey, "left");
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "right;game;app.one");
        m.session("1;app.one");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // Quick Resume: the runner's session, then the handoff to RetroArch, both take RetroArch's default
        clean();
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.retroarch");
        m.session("1;runner:libretro");
        EXPECT(m.mDpadMode == da::Mode::Left);
        m.session("2;app.retroarch");
        EXPECT(m.mDpadMode == da::Mode::Left && prop(da::kModeKey) == "left");
    }
    for (bool adopted : {true, false}) {   // the runner's session is there before gammapad's first look at the mode
        clean();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.retroarch");
        GamepadManager m;
        if (adopted) {   // as slotStart does with a standing runner session
            m.mSticks = {false, false};
            m.startSlotSession("runner:libretro", false);
        } else {   // written between the daemon's start and its first tick
            m.mSessionSeqTracker.initFrom("");
            m.mStarted = true;
            m.followDpadAxis();
            android::base::SetProperty("sys.gammaos.gamepad.session", "1;runner:libretro");
        }
        m.turn();
        EXPECT(m.mDpadMode == da::Mode::Left && m.mTransformer->mode == da::Mode::Left);
    }
    {   // an emulator kept running and brought back keeps its mode
        clean();
        GamepadManager m;
        m.turn();
        android::base::SetProperty(da::kDefaultKey, "dpad;game;app.one");
        m.session("1;app.one");
        m.chooseDpadAxis(da::Mode::Right);
        android::base::SetProperty(da::kDefaultKey, da::keepValue("app.one").c_str());
        m.session("2;app.one");
        EXPECT(m.mDpadMode == da::Mode::Right);
        m.session("3;app.two");
        EXPECT(m.mDpadMode == da::Mode::Dpad);
    }
    {   // the reset turned off keeps the mode the player chose, and not a default
        clean();
        android::base::SetProperty(da::kDefaultKey, "left;builtin;app.one");
        GamepadManager m;
        m.turn();
        m.session("1;app.one");
        android::base::SetProperty(da::kResetKey, "0");
        m.turn();
        EXPECT(prop(da::kKeptKey) == "");
        android::base::SetProperty(da::kResetKey, "1");
        m.turn();
        m.chooseDpadAxis(da::Mode::Right);
        m.turn();
        android::base::SetProperty(da::kResetKey, "0");
        m.turn();
        EXPECT(prop(da::kKeptKey) == "right");
        m.session("2;app.one");
        EXPECT(m.mDpadMode == da::Mode::Right);
    }
    std::printf("done, %d failed\n", failed);
    return failed ? 1 : 0;
}
'''


class DpadActsAs(r6.HostCase):
    def test_sessions_and_menus(self):
        patch = util.thimsy_patch(text=True)
        # All of these are the patch's own functions: no AOSP base needed.
        section = arrangement.section(patch, f"{GP}/GamepadManager.cpp")
        manager = "\n".join(line[1:] for line in section.split("\n") if line[:1] == "+")
        cut = "".join(dual.function(manager, signature) + "\n}\n" for signature in CUT)
        self.run_program({"PadSlots.h": arrangement.new_file(patch, f"{GP}/PadSlots.h"),
                          "NanoPadMerge.h": arrangement.new_file(patch, PLANNER),
                          "NanoDpadAxis.h": arrangement.new_file(patch, DPAD),
                          "harness.cpp": HARNESS.replace("@CUT@", cut)},
                         ["harness.cpp"], ["-Wno-extra", "-Wno-unused-function"])

    def test_the_four_buttons_reach_it(self):
        section = arrangement.section(util.thimsy_patch(text=True), f"{GP}/GamepadManager.cpp")
        self.assertIn("+        if (ev.value == 1 && mTriggerGate.lastOfFour(ev.code)) dpadForMenu();", section)


if __name__ == "__main__":
    import unittest
    unittest.main()
