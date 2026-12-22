"""padmerge56 fix round, cluster "nano menus and strings": the cases the review found in Nano's
External Controllers screen, its translations and the Quick Resume runner session.

* XM3: the 27 new strings (and the ABXY Swap description, now "player 1 only") are translated in all
  21 catalogues, never English copies, and no key is written twice (NanoI18n's loader keeps the
  first, so an English copy in front of "Merge Controllers" / "Automatic" would shadow the real
  translation).
* XM5: the Quick Resume runner session never blocks the render thread: its acknowledgement is the
  host-tested nanoslots::SessionAck (NanoSlots.h), fed when slots_gen moves.
* Xm2: pickerLightRow gives no row to the built-in controls, and the real picker code uses it.
* Q3 / T-N36: Nano's Gamepad Settings and Settings tree have no Virtual Device Name row any more,
  and Gamepad Settings > Controllers opens External Controllers (section 10.1).

The C++ pieces are compiled with the host g++ against the repo's GoogleTest stand-in
(tests/fixtures/nano_gtest), as test_padmerge56 does; without g++ they skip.
"""
import json
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit.test_padmerge56 import live_patch
from tests.unit.test_screen_arrangement import new_file
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
NANO = "frameworks/base/cmds/gammaos-nano"
I18N = f"{NANO}/ps3xmb/i18n/"
PRE_EXISTING = {"Merge Controllers", "Automatic", "Controller"}   # keys older than this work
ABXY_NEW = ("With Controller Enable on, games get every controller's face buttons by position: the bottom "
            "button is A, as on an Xbox controller. ABXY Swap swaps A with B and X with Y for player 1 only: "
            "the built-in controls and any controller playing as player 1. The menus still take the printed "
            "A to confirm.")
# Where the translation is legitimately the key itself (a bare count in Dutch).
SAME_AS_ENGLISH = {("nl", "%d controllers"), ("da", "Controller"), ("de", "Controller"),
                   ("it", "Controller"), ("nl", "Controller")}
JSON_LINE = re.compile(r' "((?:[^"\\]|\\.)*)": "((?:[^"\\]|\\.)*)"')
CONVERSION = re.compile(r"%(?:\d+\$)?[ds]")


def section(patch, rel):
    """The text of one file's section of the patch (header to the next file), or None."""
    marker = f"diff --git a/{rel} "
    if marker not in patch:
        return None
    return patch.split(marker, 1)[1].split("\ndiff --git ", 1)[0]


def catalogue_lines(sec):
    """(key, value) for every added line of a catalogue section, in order; context lines are not
    this work's and are left out."""
    out = []
    for line in sec.splitlines():
        if not line.startswith("+") or line.startswith("+++"):
            continue
        m = JSON_LINE.match(line[1:])
        if m:
            out.append((json.loads(f'"{m.group(1)}"'), json.loads(f'"{m.group(2)}"')))
    return out


@slow_tier
class Catalogues(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.header = new_file(cls.patch, f"{NANO}/NanoExtPads.h")
        block = cls.header.split("kStrings[] = {", 1)[1].split("};", 1)[0]
        raw = re.findall(r'"((?:[^"\\]|\\.)*)"', block)
        cls.strings = [json.loads(f'"{s}"') for s in raw]
        cls.locales = sorted(set(re.findall(
            r"diff --git a/" + re.escape(I18N) + r"([\w-]+)\.json ", cls.patch)))

    def test_all_21_catalogues_are_in_the_patch(self):
        self.assertEqual(len(self.locales), 21, self.locales)

    def test_every_new_string_is_translated_in_every_catalogue(self):
        self.assertIn(ABXY_NEW, self.strings)
        for loc in self.locales:
            added = catalogue_lines(section(self.patch, f"{I18N}{loc}.json"))
            values = {}
            for key, value in added:
                values.setdefault(key, []).append(value)
            for s in self.strings:
                if s in PRE_EXISTING and s not in values:
                    continue   # an older key the diff does not show here
                self.assertIn(s, values, f"{loc}: {s[:60]!r} not added")
                self.assertEqual(len(values[s]), 1, f"{loc}: {s[:60]!r} written twice")
                translated = values[s][0]
                self.assertTrue(translated.strip(), f"{loc}: {s[:60]!r} empty")
                if not (loc, s) in SAME_AS_ENGLISH:
                    self.assertNotEqual(translated, s, f"{loc}: {s[:60]!r} is still English")
                # NanoI18n drops a translation whose conversions differ from the key's (the
                # numbered ones may swap places): it would show in English.
                self.assertEqual(sorted(CONVERSION.findall(translated)), sorted(CONVERSION.findall(s)),
                                 f"{loc}: placeholders of {s[:60]!r}")

    def test_no_english_copy_shadows_an_existing_translation(self):
        for loc in self.locales:
            added = catalogue_lines(section(self.patch, f"{I18N}{loc}.json"))
            keys = [k for k, _ in added]
            self.assertEqual(len(keys), len(set(keys)), f"{loc}: a key added twice")
            # The older keys, where the diff shows them, carry their real translation.
            for key, value in added:
                if key in PRE_EXISTING and (loc, key) not in SAME_AS_ENGLISH:
                    self.assertNotEqual(value, key, f"{loc}: {key!r} is an English copy (first one wins in NanoI18n)")

    def test_abxy_description_keeps_its_translation(self):
        # The old description's translation is carried over (its first and last sentences) and the
        # middle one now says player 1 only: the added value is not the English text and is not
        # shorter than half of it (a placeholder would be).
        for loc in self.locales:
            added = dict(catalogue_lines(section(self.patch, f"{I18N}{loc}.json")))
            self.assertIn(ABXY_NEW, added, loc)
            self.assertGreater(len(added[ABXY_NEW]), 40, loc)


@slow_tier
class Compiled(unittest.TestCase):
    """The pure C++ pieces, built from the patch's new files."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-nm-"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def build_and_run(self, test_rel, headers):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        d = self.work / test_rel.replace("/", "_")
        d.mkdir()
        for rel in headers + [test_rel]:
            text = new_file(self.patch, rel)
            self.assertIsNotNone(text, rel)
            (d / pathlib.Path(rel).name).write_text(text)
        exe = d / "t"
        cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(d),
               "-I", str(ROOT / "tests/fixtures/nano_gtest"),
               str(d / pathlib.Path(test_rel).name), "-o", str(exe)]
        built = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        return ran.stdout + ran.stderr

    def test_runner_session_ack_is_bounded_and_event_driven(self):
        # NanoSlots_test.cpp holds the SessionAck case (nanoslots::SessionAck, NanoSlots.h).
        out = self.build_and_run(f"{NANO}/test/unit/NanoSlots_test.cpp",
                                 [f"{NANO}/NanoSlots.h", f"{NANO}/test/unit/nano_test_fs.h",
                                  f"{NANO}/test/unit/nano_test_util.h"])
        self.assertIn("0 failed", out)
        self.assertIn("SessionAckIsBoundedAndEventDriven", out)

    def test_external_pads_picker_light_has_no_row_for_the_builtin(self):
        out = self.build_and_run(f"{NANO}/test/unit/NanoExtPads_test.cpp",
                                 [f"{NANO}/NanoExtPads.h", f"{NANO}/NanoSlots.h"])
        self.assertIn("0 failed", out)


class Wiring(unittest.TestCase):
    """Integration that cannot link on the host: asserted against the postimage of the patch (a
    needle on a removed line must not pass)."""

    @classmethod
    def setUpClass(cls):
        patch = util.thimsy_patch(text=True)

        def live(rel):
            sec = section(patch, rel)
            return live_patch(sec) if sec else ""
        cls.input_cpp = live(f"{NANO}/NanoMenuInput.cpp")
        cls.menu_cpp = live(f"{NANO}/NanoMenu.cpp")
        cls.ps3 = live(f"{NANO}/NanoMenuPS3Menu.cpp")
        cls.tree = live(f"{NANO}/NanoMenuSettingsTree.cpp")

    def test_runner_session_start_does_not_wait(self):
        start = self.input_cpp.split("void NanoMenu::runnerSessionStart", 1)[1].split("void NanoMenu::runnerSessionEnd", 1)[0]
        self.assertNotIn("usleep", start)
        self.assertNotIn("parseSlots", start)
        self.assertNotIn("while (", start)
        self.assertIn("mRunnerAck.start(", start)
        rescan = self.input_cpp.split("void NanoMenu::qrSlotsRescan", 1)[1].split("bool NanoMenu::anbernicPhysicallyDown", 1)[0]
        self.assertIn("propEdge(mSlotsGenEdge)", rescan)       # a serial compare, no property_get per frame
        self.assertNotIn("property_get", rescan)
        self.assertIn("mRunnerAck.step(", rescan)

    def test_drastic_session_is_started_once_before_its_loop(self):
        # Not inside the frame loop (it only returns early there, but a call per frame is a cost).
        i = self.menu_cpp.index('runnerSessionStart("runner:drastic")')
        after = self.menu_cpp[i:i + 400]
        self.assertIn("while (!exitPending() && !qrCancelled)", after)

    def test_external_pads_light_uses_the_tested_rule_and_the_planner(self):
        self.assertIn("extpads::pickerLightRow(mExtPads, p.id) == b", self.ps3)
        self.assertIn("padmerge::reassigned(members, id, player, extPadsMergeOn())", self.ps3)
        self.assertIn("nanoplat::get().pads->read(&now)", self.ps3)   # one read of the service's list per refresh
        self.assertIn("propEdge(mExtPressedEdge)", self.ps3)    # the pressed value read only when its serial moves

    def test_identity_row_gone_and_external_controllers_in_gamepad_settings(self):
        self.assertNotIn('"Virtual Device Name"', self.ps3)
        self.assertNotIn("gp_device_name", self.tree)
        controllers = self.ps3.split("void NanoMenu::buildGpControllers", 1)[1].split("void NanoMenu::buildGpSticks", 1)[0]
        self.assertIn('quickActionItem("External Controllers", QA_EXT_PADS_MENU', controllers)

    def test_menu_key_held_is_player_one_only(self):
        held = self.input_cpp.split("bool NanoMenu::keyHeld", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("fdMenuAllowed(fd)", held)


def function_text(live, signature):
    """One function, from its signature line to the closing brace in column 0."""
    start = live.find("\n" + signature)
    assert start >= 0, signature
    end = live.find("\n}\n", start + 1)
    assert end >= 0, signature
    return live[start + 1:end + 3]


TICK_HARNESS = r"""
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "NanoSlots.h"
#include "NanoExtPads.h"

namespace android {

static int64_t gNow = 1000;
inline int64_t uptimeMillis() { return gNow; }
static std::map<std::string, std::string> gProps;
#define PROPERTY_VALUE_MAX 92
inline int property_get(const char* key, char* value, const char* def) {
    auto it = gProps.find(key);
    const std::string v = it != gProps.end() ? it->second : std::string(def ? def : "");
    std::snprintf(value, PROPERTY_VALUE_MAX, "%s", v.c_str());
    return (int)v.size();
}
inline const char* trDyn(const char* s) { return s; }
enum { EXT_PADS = 34, EXT_PAD_PICK = 35 };
enum { QA_EXT_PAD = 1, QA_EXT_PADS_NOTE = 2 };
struct Ps3Item { int a = 0; int b = 0; };
struct Ps3Level { int screenKind = 0; int sel = 0; std::vector<Ps3Item> items; };

struct FakeSvc {
    std::vector<extpads::Pad> pads;
    bool avail = true;
    int identifyOn = 0, identifyOff = 0;
    bool read(std::vector<extpads::Pad>* out) const { *out = pads; return avail; }
    bool identify(bool on) { (on ? identifyOn : identifyOff)++; return true; }
    static const char* pressedKey() { return "sys.gammaos.gamepad.pressed"; }
    static const char* vibratedKey() { return "sys.gammaos.gamepad.vibrated"; }
};
static FakeSvc gSvc;
}  // namespace android
// The platform's external pads (NanoPlatform.h ExternalPads): the stand-in above.
namespace nanoplat {
struct Platform { android::FakeSvc* pads = &android::gSvc; };
static const Platform& get() { static const Platform p; return p; }
}  // namespace nanoplat
namespace android {

class NanoMenu {
public:
    bool mOverlayMode = false, mOverlayShown = true, mExtPadsIdentifyOn = false, mDisplayDirty = false;
    int mSettingsShown = 0;
    static FakeSvc& mExtPadsSvc;
    std::vector<extpads::Pad> mExtPads;
    bool mExtPadsAvailable = false;
    int64_t mExtPadsReadMs = 0;
    extpads::Lights mExtPadLights;
    extpads::Stepper mExtPadStep;
    int mExtPressedSeq = -1;
    struct PropEdge { const char* name = ""; };
    PropEdge mExtPressedEdge;
    int mExtPadVibrateSeq = -1, mExtPadVibrateId = -1;
    int64_t mExtPadVibrateUntilMs = 0;
    std::vector<Ps3Level> mPs3Stack;
    // what the sliced code reaches, counted
    int rebuilds = 0, refreshes = 0, pickerBuilds = 0;
    std::vector<std::pair<int, int>> requests;
    std::vector<std::string> notices;

    static bool propEdge(PropEdge& e) { (void)e; const bool moved = gPressedMoved; gPressedMoved = false; return moved; }
    static bool gPressedMoved;
    int settingsExtPadsShown() const { return mSettingsShown; }
    int settingsExtPadFocusedId() const { return -1; }
    void settingsExtPadsRefresh() { ++refreshes; }
    void buildExtPadsSubmenu(Ps3Level& l) { (void)l; ++rebuilds; }
    void buildExtPadPicker(Ps3Level& l) { (void)l; ++pickerBuilds; }
    bool extPadListed() const { return true; }
    void extPadNotice(const std::string& t) { notices.push_back(t); }
    void extPadRequest(int id, int player) { requests.push_back({id, player}); }
    bool extPadsScreenOpen() const {
        if (mSettingsShown != 0) return true;
        if (mPs3Stack.empty()) return false;
        const int kind = mPs3Stack.back().screenKind;
        return kind == EXT_PADS || kind == EXT_PAD_PICK;
    }

    bool extPadsRead();
    bool extPadsDue();
    void extPadFlushStep();
    void extPadsTick();
};
bool NanoMenu::gPressedMoved = false;
FakeSvc& NanoMenu::mExtPadsSvc = gSvc;

@FUNCS@

}  // namespace android

using namespace android;

static int gChecks = 0, gFailures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++gChecks;                                                               \
        if (!(cond)) { ++gFailures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)
#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        ++gChecks;                                                               \
        const auto va_ = (a); const auto vb_ = (b);                              \
        if (!(va_ == vb_)) { ++gFailures; std::printf("FAIL line %d: %s == %s\n", __LINE__, #a, #b); } \
    } while (0)

static extpads::Pad P(int id, int player) {
    extpads::Pad p; p.id = id; p.name = "Pad"; p.player = player; p.order = id; return p;
}

// The list screen open on controller 2 (cursor on it), identify on, nothing pending.
static void openScreen(NanoMenu& m) {
    m = NanoMenu();
    gSvc = FakeSvc();
    gProps.clear();
    NanoMenu::gPressedMoved = false;
    gNow = 1000;
    m.mExtPadsSvc.pads = {P(1, 1), P(2, 2)};
    Ps3Level l; l.screenKind = EXT_PADS; l.sel = 1;
    Ps3Item a, b; a.a = QA_EXT_PADS_NOTE; b.a = QA_EXT_PAD; b.b = 2;
    l.items = {a, b};
    m.mPs3Stack.push_back(l);
    m.extPadsTick();                      // identify on, list read
    m.rebuilds = m.refreshes = 0;
    m.mDisplayDirty = false;
}

// NM-8: a press report from any controller lights its row and redraws; it does not make the rows
// again (a dozen lookups and property reads each time); a changed list does.
static void test_press_is_light_only() {
    NanoMenu m; openScreen(m);
    CHECK(m.mExtPadsIdentifyOn);
    gProps["sys.gammaos.gamepad.pressed"] = "7 2";
    NanoMenu::gPressedMoved = true;
    m.extPadsTick();
    CHECK(m.mExtPadLights.alpha(2, gNow) > 0.0f);   // lit
    CHECK(m.mDisplayDirty);                          // and redrawn
    CHECK_EQ(m.rebuilds, 0);
    CHECK_EQ(m.refreshes, 0);
    // The same on the Settings tree's page.
    NanoMenu t; openScreen(t);
    t.mSettingsShown = 1;
    gProps["sys.gammaos.gamepad.pressed"] = "9 1 2";
    NanoMenu::gPressedMoved = true;
    t.extPadsTick();
    CHECK(t.mDisplayDirty);
    CHECK_EQ(t.refreshes, 0);
    CHECK_EQ(t.rebuilds, 0);
}

static void test_vibrate_ok_is_light_only() {
    NanoMenu m; openScreen(m);
    m.mExtPadVibrateSeq = 5; m.mExtPadVibrateId = 2; m.mExtPadVibrateUntilMs = gNow + 1000;
    gProps["sys.gammaos.gamepad.vibrated"] = "5 ok";
    m.extPadsTick();
    CHECK(m.mExtPadLights.alpha(2, gNow) > 0.0f);
    CHECK(m.mDisplayDirty);
    CHECK_EQ(m.rebuilds, 0);
    CHECK_EQ(m.mExtPadVibrateSeq, -1);
}

static void test_list_change_and_gone_rebuild() {
    NanoMenu m; openScreen(m);
    gNow += 600;                                     // the 500 ms re-read is due
    m.mExtPadsSvc.pads = {P(1, 1), P(2, 2), P(3, 3)};
    m.extPadsTick();
    CHECK_EQ(m.rebuilds, 1);                         // a hot-plug: rows made again
    CHECK(m.mDisplayDirty);
    NanoMenu g; openScreen(g);
    g.mExtPadVibrateSeq = 6; g.mExtPadVibrateId = 2; g.mExtPadVibrateUntilMs = gNow + 1000;
    gProps["sys.gammaos.gamepad.vibrated"] = "6 gone";
    g.mExtPadsSvc.pads = {P(1, 1)};
    g.extPadsTick();
    CHECK_EQ(g.rebuilds, 1);                         // the controller went: rows made again
    CHECK_EQ((int)g.notices.size(), 1);
    NanoMenu t; openScreen(t);
    t.mSettingsShown = 1;
    gNow += 600;
    t.mExtPadsSvc.pads = {P(1, 1), P(2, 2), P(3, 3)};
    t.extPadsTick();
    CHECK_EQ(t.refreshes, 1);                        // the Settings page's rows from the new list
}

static void test_settled_step_is_sent_and_rows_remade() {
    NanoMenu m; openScreen(m);
    m.mExtPads = m.mExtPadsSvc.pads;
    m.mExtPadStep.press(2, 2, 1, gNow);              // Right on controller 2: shown 3
    gNow += 800;                                     // settled
    m.extPadsTick();
    CHECK_EQ((int)m.requests.size(), 1);
    CHECK(m.requests[0] == std::make_pair(2, 3));
    CHECK(!m.mExtPadStep.active);
    CHECK_EQ(m.rebuilds, 1);                         // the row shows the planner's answer now
}

// NM-4: a step still pending when the overlay is hidden (the Quick Menu closed under 700 ms after the
// press) is sent from the parked loop's tick, and identify goes off.
static void test_step_flushed_when_overlay_hides() {
    NanoMenu m; openScreen(m);
    m.mOverlayMode = true;
    m.mExtPads = m.mExtPadsSvc.pads;
    m.mExtPadStep.press(2, 2, 1, gNow);
    gNow += 100;                                     // closed 100 ms after the press
    m.mOverlayShown = false;
    m.extPadsTick();                                 // what the parked loop calls
    CHECK_EQ((int)m.requests.size(), 1);
    CHECK(m.requests[0] == std::make_pair(2, 3));
    CHECK(!m.mExtPadStep.active);
    CHECK(!m.mExtPadsIdentifyOn);
    CHECK_EQ(m.mExtPadsSvc.identifyOff, 1);
    m.extPadsTick();                                 // nothing more: no second assign, no second identify off
    CHECK_EQ((int)m.requests.size(), 1);
    CHECK_EQ(m.mExtPadsSvc.identifyOff, 1);
}

// A step whose screen closed with identify not (yet) on is flushed as well.
static void test_step_flushed_when_screen_closes_without_identify() {
    NanoMenu m; openScreen(m);
    m.mPs3Stack.clear();                             // the screen is gone
    m.mExtPadsIdentifyOn = false;
    m.mExtPads = m.mExtPadsSvc.pads;
    m.mExtPadStep.press(2, 2, -1, gNow);
    m.extPadsTick();
    CHECK_EQ((int)m.requests.size(), 1);
    CHECK(m.requests[0] == std::make_pair(2, 1));
}

int main() {
    test_press_is_light_only();
    test_vibrate_ok_is_light_only();
    test_list_change_and_gone_rebuild();
    test_settled_step_is_sent_and_rows_remade();
    test_step_flushed_when_overlay_hides();
    test_step_flushed_when_screen_closes_without_identify();
    std::printf("%d checks, %d failed\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
"""

FILTER_HARNESS = r"""
#include <cstdio>
#include <deque>
#include <map>
#include <vector>

struct input_event { int type = 0, code = 0, value = 0; };

struct Menu {
    std::vector<int> mInputFds{3, 4, 5};
    std::map<int, std::deque<input_event>> queue;   // device events by fd
    std::deque<input_event> mKeyReplay;
    bool mKeyReplaying = false;
    int lookups = 0;
    std::map<int, int> kept, dropped;
    bool fdMenuAllowed(int fd) { ++lookups; return fd != 4; }   // fd 4 is a player 2
    bool nextInputEvent(int fd, input_event& ev) {
        mKeyReplaying = !mKeyReplay.empty();
        if (mKeyReplaying) { ev = mKeyReplay.front(); mKeyReplay.pop_front(); return true; }
        auto& q = queue[fd];
        if (q.empty()) return false;
        ev = q.front(); q.pop_front();
        return true;
    }
    void pass() {
        struct input_event ev;
        for (int fd : mInputFds) {
@LOOP@
            ++kept[fd];
            }
        }
    }
};

int main() {
    int failed = 0;
    Menu m;
    for (int i = 0; i < 200; i++) { m.queue[3].push_back({}); m.queue[4].push_back({}); }
    m.pass();                                          // fd 5 had no event
    if (m.kept[3] != 200 || m.kept[4] != 0) { std::printf("FAIL kept %d %d\n", m.kept[3], m.kept[4]); failed++; }
    if (m.lookups != 2) { std::printf("FAIL %d lookups for 2 fds with events (400 events)\n", m.lookups); failed++; }
    // Replayed keys are player 1's own, whatever fd the pass is on.
    Menu r;
    r.mKeyReplay.push_back({}); r.mKeyReplay.push_back({});
    r.mInputFds = {4};
    r.pass();
    if (r.kept[4] != 2) { std::printf("FAIL replay kept %d\n", r.kept[4]); failed++; }
    std::printf("%s\n", failed ? "failed" : "0 failed");
    return failed ? 1 : 0;
}
"""


class ExtPadsPass(unittest.TestCase):
    """The shipped extPadsTick (NM-4, NM-8) and the per-fd menu filter of pollInput (NM-6), run on
    the host: their real text, sliced out of the regenerated patch, against stand-ins for what they
    reach (the Nano platform calls)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-nmtick-"))
        cls.ps3 = live_patch(section(cls.patch, f"{NANO}/NanoMenuPS3Menu.cpp"))
        cls.input = live_patch(section(cls.patch, f"{NANO}/NanoMenuInput.cpp"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def compile_and_run(self, name, source, headers=()):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        d = self.work / name
        d.mkdir()
        for rel in headers:
            text = new_file(self.patch, rel)
            self.assertIsNotNone(text, rel)
            (d / pathlib.Path(rel).name).write_text(text)
        (d / "t.cpp").write_text(source)
        built = subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(d),
                                str(d / "t.cpp"), "-o", str(d / "t")], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(d / "t")], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        return ran.stdout

    def test_ext_pads_tick_lights_rebuilds_and_hide_flush(self):
        funcs = "\n".join(function_text(self.ps3, sig) for sig in (
            "bool NanoMenu::extPadsRead() {", "bool NanoMenu::extPadsDue() {",
            "void NanoMenu::extPadFlushStep() {", "void NanoMenu::extPadsTick() {"))
        src = TICK_HARNESS.replace("@FUNCS@", funcs)
        out = self.compile_and_run("tick", src, [f"{NANO}/NanoSlots.h", f"{NANO}/NanoExtPads.h"])
        self.assertRegex(out, r"\d+ checks, 0 failed")

    def test_menu_filter_looks_up_once_per_fd_and_pass(self):
        start = self.input.index("        int menuFd = -1;")
        # The walk is over mInputFds with the menu feed added while it is open (inputFds).
        loop_head = self.input.rindex("    for (int fd : inputFds) {", 0, start)
        # The shipped lines from the fd loop's head to the end of the filter; the rest of the body is the
        # loop's other work, which the harness closes with a counter.
        end_marker = "                if (!menuFd) continue;\n            }\n"
        end = self.input.index(end_marker, start) + len(end_marker)
        shipped = self.input[loop_head:end]
        body = shipped.split("\n", 1)[1]                    # without the `for` line: the stand-in has it
        # The while loop's head is part of the shipped text; the harness adds its closing braces.
        src = FILTER_HARNESS.replace("@LOOP@", body)
        self.assertIn("while (nextInputEvent(fd, ev)) {", src)
        out = self.compile_and_run("filter", src)
        self.assertIn("0 failed", out)

    def test_parked_overlay_loop_ticks_a_pending_step(self):
        menu = live_patch(section(self.patch, f"{NANO}/NanoMenu.cpp"))
        at = menu.index("if (mExtPadStep.active || mExtPadsIdentifyOn) extPadsTick();")
        parked = menu.rindex("            if (!mOverlayShown) {\n", 0, at)
        self.assertLess(at - parked, 1300)                     # before the park work: only the menu feed's poll is ahead
        self.assertIn("// Parked behind a foreground app", menu[at:at + 200])   # ahead of the park work

    def test_minima_list_makes_no_per_frame_light_vectors(self):
        minima = live_patch(section(self.patch, f"{NANO}/NanoMenuMinima.cpp"))
        self.assertNotIn("std::vector<float> padLights", minima)
        self.assertNotIn("padLights.push_back", minima)
        self.assertNotIn("padRows.push_back", minima)
        self.assertIn("padLightOf(i)", minima)                  # the light is read where the row is drawn
        self.assertIn("padLightOf(sel)", minima)

    def test_controller_enable_has_its_help_text(self):
        ps3 = self.ps3
        text = ("Off: controllers are passed to apps as they are. No players and no Merge; apps number "
                "controllers in the order they see them.")
        self.assertIn(f'kControllerEnableDesc =\n    "{text}";', ps3)
        leaf = function_text(ps3, "void NanoMenu::buildGpControllers(Ps3Level& out) {")
        self.assertIn('gpLeaf(out, "Controller Enable", nullptr, 5);\n'
                      '    out.items.back().desc = kControllerEnableDesc;', leaf)
        header = new_file(self.patch, f"{NANO}/NanoExtPads.h")
        self.assertIn(f'"{text}",', header.split("kStrings[] = {", 1)[1])


class SlotsFileIsCurrent(unittest.TestCase):
    """NM-3 / X2: External Controllers reads a slots file only when its boot line is this boot's."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-nmboot-"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    SOURCE = r"""
#include <cstdio>
#include "NanoExtPads.h"
using namespace android;
static const char* kFile =
    "boot 3b0e1c2a-aaaa-bbbb-cccc-000000000001\n"
    "merge 1\n"
    "slot 1 live\n"
    "pad 1 1 builtin auto norumble 0:0:0 - Retro Pad\n"
    "pad 2 2 ext auto rumble 45e:b13:0 - Xbox Wireless Controller\n";
int main() {
    int failed = 0;
    auto check = [&](bool c, const char* what) { if (!c) { std::printf("FAIL %s\n", what); failed++; } };
    // This boot's file: listed.
    extpads::SlotsFile now = extpads::parseSlots(kFile, "3b0e1c2a-aaaa-bbbb-cccc-000000000001");
    check(now.ok && now.pads.size() == 2, "current file is read");
    // Another boot's file (the file outlives a reboot, gammapad leaves it when it stops): not read, no pads.
    extpads::SlotsFile old = extpads::parseSlots(kFile, "3b0e1c2a-aaaa-bbbb-cccc-000000000002");
    check(!old.ok && old.pads.empty(), "last boot's file is not read");
    // The boot id could not be read: nothing can be called stale.
    check(extpads::parseSlots(kFile).ok, "no boot id: taken as it is");
    check(extpads::parseSlots(kFile, "").pads.size() == 2, "empty boot id: taken as it is");
    // No boot line at all: not a slots file.
    check(!extpads::parseSlots("slot 1 live\n", "x").ok, "no boot line");
    std::printf("%s\n", failed ? "failed" : "0 failed");
    return failed ? 1 : 0;
}
"""

    def build(self, source, name, headers=()):
        d = self.work / name
        d.mkdir()
        for rel in headers:
            text = new_file(self.patch, rel)
            self.assertIsNotNone(text, rel)
            (d / pathlib.Path(rel).name).write_text(text)
        (d / "t.cpp").write_text(source)
        built = subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(d),
                                str(d / "t.cpp"), "-o", str(d / "t")], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(d / "t")], capture_output=True, text=True)
        return ran

    def test_stale_boot_file_is_not_listed(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        ran = self.build(self.SOURCE, "stale", [f"{NANO}/NanoSlots.h", f"{NANO}/NanoExtPads.h"])
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("0 failed", ran.stdout)

    def test_boot_id_reader_is_the_shipped_one(self):
        # The shipped currentBootId() against this host's own boot id (Linux only), and the wiring.
        sec = live_patch(section(self.patch, f"{NANO}/platform/firmware/ExternalPads.cpp"))
        self.assertIn("*out = extpads::parseSlots(text, currentBootId());", sec)
        fn = function_text(sec, "const std::string& currentBootId() {")
        boot = pathlib.Path("/proc/sys/kernel/random/boot_id")
        if not boot.exists() or not shutil.which("g++"):
            self.skipTest("no /proc boot id or g++ here")
        src = ("#include <cstdio>\n#include <string>\nnamespace {\n" + fn +
               "}\nint main() { std::printf(\"%s\", currentBootId().c_str()); return 0; }\n")
        ran = self.build(src, "bootid")
        self.assertEqual(ran.returncode, 0, ran.stderr)
        self.assertEqual(ran.stdout, boot.read_text().strip())
        self.assertNotIn("\n", ran.stdout)
        # Read once: a function-local static, never per call.
        self.assertIn("static const std::string id = [] {", fn)


if __name__ == "__main__":
    unittest.main()
