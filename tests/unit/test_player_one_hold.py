"""Controller Enable off: another player's controller neither starts, ends nor spoils a hold of player 1's where
Nano takes the hotkey itself (NanoMenu::fdHotkeys; who player 1 is there: NanoFirstPad_test).

  Back in the menus  held 1 to 3 s where it doubles as the function button (backKey); elsewhere a Back let go after
                     the 3 s of the way home is marked held, and the home's top level stays (CU-BACK-GAMES-8)
  Quick Resume       the splash's Back held for 3 s (NanoMenu.cpp, backPhysicallyDown)
  a pop-up           the function button's release opens the Quick Menu (promptKey)

What runs is the shipped code, sliced out of nano/, over stand-ins for the clock, the devices and the menu.
Without g++ it skips.
"""
import pathlib
import re
import shutil
import subprocess
import unittest

from tests import util

NANO = pathlib.Path(__file__).resolve().parents[2] / "nano"
CXX = ["g++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function"]

HARNESS = r"""
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "NanoBackHold.h"
#include "NanoDeviceKeysRules.h"

static int64_t now = 0;
static std::map<int, std::deque<struct input_event>> queued;   // what each device has to read
static std::set<int> down;                                     // the devices whose Back is down

static ssize_t fakeRead(int fd, struct input_event* ev, size_t size) {
    if (queued[fd].empty()) return -1;
    *ev = queued[fd].front();
    queued[fd].pop_front();
    return (ssize_t)size;
}
static int fakeKeys(int fd, unsigned char* state) {
    if (down.count(fd)) state[KEY_BACK / 8] = (unsigned char)(state[KEY_BACK / 8] | (1 << (KEY_BACK % 8)));
    return 0;
}
#define read(fd, ev, size) fakeRead(fd, ev, size)
#undef ioctl
#define ioctl(fd, request, state) fakeKeys(fd, state)

namespace android {
static int64_t uptimeMillis() { return now; }
static int64_t elapsedRealtime() { return now; }
static bool property_get_bool(const char*, bool def) { return def; }
constexpr int64_t kBackHoldMs = 3000;
namespace devkeys {
struct Map {
    bool sharedBack = false;
    bool isBack(int) const { return false; }   // no other button than KEY_BACK
};
static Map gMap;
static const Map& current() { return gMap; }
}
namespace nanotrig { static void observe(int, const struct input_event&) {} }
namespace nanoabxy { static void forget(int) {} }

struct NanoMenu {
    struct ReplayKey { uint16_t code; int32_t value; bool touch = false; bool held = false; };
    std::vector<int> mInputFds = {3, 7};
    std::set<int> guests = {7};
    std::deque<ReplayKey> mKeyReplay;
    int mCurrentInputFd = -1;
    bool mAnbernicArmed = false, mBackHeld = false, mBackUsed = false, mSetupWizardActive = false;
    int mBackFd = -1;
    int64_t mBackDownMs = 0, mAnbernicHomeDownMs = 0, backPressStartMs = 0;
    bool qrCancelled = false;
    int quickMenus = 0;
    bool fdHotkeys(int fd) { return guests.count(fd) == 0; }
    void quickMenuButtonReleased() { quickMenus++; }
    void touchResync(int, bool) {}
    bool backKey(int32_t value);
    bool backPhysicallyDown();
    void splashFrame();
    void promptPress(int type, int code, int value);
    // A Back event of a device at a time: whether it was held back (else it goes on as a plain key).
    bool back(int fd, int32_t value, int64_t at) {
        now = at;
        mCurrentInputFd = fd;
        return backKey(value);
    }
    void splash(int fd, int32_t value, int64_t at) {
        now = at;
        if (fd >= 0) {
            struct input_event ev = {};
            ev.type = EV_KEY;
            ev.code = KEY_BACK;
            ev.value = value;
            queued[fd].push_back(ev);
            if (value) down.insert(fd);
            else down.erase(fd);
        }
        splashFrame();
    }
};
@BACK@
@DOWN@
void NanoMenu::splashFrame() {
    for (int once = 0; once < 1; once++) {
@SPLASH@
    }
}
void NanoMenu::promptPress(int type, int code, int value) {
@PROMPT@
}
}  // namespace android

using namespace android;
static int fails = 0;
static void check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); fails++; }
}
constexpr int kOne = 3, kTwo = 7;   // player 1's device, and another player's

int main() {
    devkeys::gMap.sharedBack = true;
    {
        NanoMenu m;
        check(m.back(kOne, 1, 0), "player 1's Back is held back");
        check(!m.back(kTwo, 1, 500) && !m.back(kTwo, 0, 600), "player 2's is a plain key");
        m.back(kOne, 0, 1500);
        check(m.quickMenus == 1 && m.mKeyReplay.empty(), "a tap of player 2's leaves player 1's hold");
    }
    {
        NanoMenu m;
        m.back(kOne, 1, 0);
        m.back(kTwo, 1, 500);
        m.back(kOne, 0, 1500);
        check(m.quickMenus == 1 && m.mKeyReplay.empty(), "player 2 still holds Back as player 1 lets go");
        check(!m.back(kTwo, 0, 1600) && m.quickMenus == 1 && m.mKeyReplay.empty(), "and lets go later");
    }
    {
        NanoMenu m;
        m.back(kTwo, 1, 0);
        m.back(kOne, 1, 500);
        m.back(kTwo, 0, 600);
        m.back(kOne, 0, 1700);
        check(m.quickMenus == 1, "player 2 held it first");
        check(!m.back(kTwo, 1, 2000) && !m.back(kTwo, 0, 3500) && m.quickMenus == 1, "player 2 has no hold");
    }
    {
        NanoMenu m;
        m.mAnbernicArmed = true;
        m.back(kTwo, 1, 0);
        check(m.mAnbernicArmed, "player 2's Back is no chord with player 1's function button");
        m.back(kOne, 1, 100);
        m.back(kOne, 0, 200);
        check(!m.mAnbernicArmed && m.mKeyReplay.empty(), "player 1's is");
    }
    {
        NanoMenu m;
        m.guests.clear();
        m.back(kTwo, 1, 0);
        m.guests = {kTwo};   // Merge Controllers switched off meanwhile
        m.back(kTwo, 0, 1500);
        check(m.quickMenus == 1 && !m.mBackHeld, "a release goes by its press");
    }
    devkeys::gMap.sharedBack = false;
    {
        NanoMenu m;
        m.back(kOne, 1, 0);
        m.back(kTwo, 1, 50);
        m.back(kTwo, 0, 80);
        m.back(kOne, 0, 100);
        check(m.mKeyReplay.size() == 2 && m.mKeyReplay[0].code == KEY_BACK && m.mKeyReplay[0].value == 1
                  && m.mKeyReplay[1].value == 0, "a tap of player 1's goes back once");
        check(!m.mKeyReplay[0].held, "and is no hold");
    }
    for (int64_t ms : {2999, 3000, 9999, 10000}) {
        NanoMenu m;
        m.back(kOne, 1, 0);
        m.back(kOne, 0, ms);
        if (ms == 10000) check(m.mKeyReplay.empty(), "the 10 s recovery hold is no Back");
        else check(m.mKeyReplay.size() == 2 && m.mKeyReplay[0].held == (ms >= 3000), "held from 3 s on");
    }

    {
        NanoMenu m;
        m.splash(kTwo, 1, 1000);
        m.splash(-1, 0, 4200);
        check(!m.qrCancelled, "player 2 holding Back does not cancel Quick Resume");
        m.splash(kTwo, 0, 4300);
    }
    {
        NanoMenu m;
        m.splash(kOne, 1, 1000);
        m.splash(kTwo, 1, 2000);
        m.splash(kTwo, 0, 2100);
        m.splash(-1, 0, 3900);
        check(!m.qrCancelled, "not before 3 s");
        m.splash(-1, 0, 4000);
        check(m.qrCancelled, "player 1's 3 s hold does, whatever player 2 taps");
        m.splash(kOne, 0, 4100);
    }
    {
        NanoMenu m;
        m.splash(kOne, 1, 1000);
        m.splash(kTwo, 1, 2000);
        down.erase(kOne);   // let go, and the release was lost
        m.splash(-1, 0, 4000);
        check(!m.qrCancelled && m.backPressStartMs == 0, "player 2's Back does not stand in for a lost release");
    }

    {
        NanoMenu m;
        m.mAnbernicArmed = true;
        m.mCurrentInputFd = kTwo;
        m.promptPress(EV_KEY, BTN_SOUTH, 1);
        m.promptPress(EV_ABS, ABS_HAT0X, 1);
        check(m.mAnbernicArmed, "under a pop-up player 2's buttons leave player 1's function button armed");
        m.mCurrentInputFd = kOne;
        m.promptPress(EV_KEY, BTN_SOUTH, 1);
        check(!m.mAnbernicArmed, "player 1's make a chord");
    }
    std::printf("%d failed\n", fails);
    return fails ? 1 : 0;
}
"""


def between(text, start, end):
    """TEXT from START, which is there once, to the end of the first END after it."""
    assert text.count(start) == 1, (text.count(start), start)
    i = text.index(start)
    return text[i:text.index(end, i) + len(end)]


class PlayerOneHolds(util.TestCase):
    def harness(self):
        menu = (NANO / "NanoMenu.cpp").read_text(encoding="utf-8")
        inp = (NANO / "NanoMenuInput.cpp").read_text(encoding="utf-8")
        prompt = (NANO / "NanoMenuPrompt.cpp").read_text(encoding="utf-8")
        src = HARNESS
        for mark, text in {
            "@BACK@": between(inp, "bool NanoMenu::backKey(int32_t value) {", "\n}\n"),
            "@DOWN@": between(inp, "bool NanoMenu::backPhysicallyDown() {", "\n}\n"),
            "@SPLASH@": between(menu, "                                struct input_event iev;\n",
                                "backPressStartMs = 0;   // let go, and its release was lost\n"
                                "                                }\n"),
            "@PROMPT@": between(prompt, "    if (mAnbernicArmed && ((type == EV_KEY && value == 1) ||\n", "\n    }\n"),
        }.items():
            self.assertEqual(1, src.count(mark), mark)
            src = src.replace(mark, text)
        return src

    def test_the_code_it_runs_is_there(self):
        """The slices are found, here too where nothing is compiled."""
        self.assertIsNone(re.search(r"@[A-Z]+@", self.harness()))

    def test_another_players_buttons_leave_player_ones_holds_alone(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        src = pathlib.Path(self.write("t.cpp", self.harness()))
        exe = src.with_name("t")
        built = subprocess.run([*CXX, "-I", str(NANO), str(src), "-o", str(exe)], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        self.assertEqual((ran.returncode, ran.stdout), (0, "0 failed\n"))


if __name__ == "__main__":
    unittest.main()
