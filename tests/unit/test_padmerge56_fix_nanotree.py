"""padmerge56 round 2, cluster "nanotree": the Settings tree's Gamepad > External Controllers page
(player_slots_plan.md section 10.1) and the one Merge Controllers reader.

NanoMenu itself cannot be built on the host (GLES, bionic, the whole Nano), so the harness below
compiles the REAL source text of the new functions, sliced out of the regenerated patch, against a
small stand-in NanoMenu (its members and the platform calls they make) and the real shared headers
(NanoExtPads.h, NanoPadMerge.h, NanoSlots.h). What runs is therefore the code the patch ships:

* the tree page: the rows made from the shared list (Merge Controllers stays the builder's row,
  the built-in row and the notes are info rows, each controller a kExtPad row), the Player Number
  page (cursor on the controller's own number, the breadcrumb, Back changes nothing), a number
  chosen (extPadRequest asks gammapad once and the list shows the planner's answer), Left/Right
  settling (one assign after the step, none when stepped back), the page closing when its
  controller goes, the made rows dropped when the page is left and made again when the builder
  ran again, Y (Vibrate) acting only where it should (the prompt, the motorless notice, the
  built-in row, Merge) and the row lights;
* item 3: the Merge Controllers reader every row shares (readSettingValue) reads the old
  persist.gammaos.gamepad.merge until the new key is stored, as gammapad's mergeOn does; the
  External Controllers page's own reader is the same function.

Without g++ these skip.
"""
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit.test_padmerge56 import live_patch
from tests.unit.test_padmerge56_fix_nanomenus import section
from tests.unit.test_screen_arrangement import new_file
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
NANO = "frameworks/base/cmds/gammaos-nano"


def live_section(patch, rel):
    sec = section(patch, rel)
    assert sec is not None, rel
    return live_patch(sec)


def function_text(live, signature):
    """One function, from its signature line to the closing brace in column 0."""
    start = live.find("\n" + signature)
    assert start >= 0, signature
    end = live.find("\n}\n", start + 1)
    assert end >= 0, signature
    return live[start + 1:end + 3]


def hunk_text(live, signature):
    """From a function's signature line to the end of its hunk (the next hunk header)."""
    start = live.index("\n" + signature) + 1
    return live[start:live.index("\n@@", start) + 1]


def between(live, first, last, include_last=True):
    start = live.index(first)
    end = live.index(last, start) + (len(last) if include_last else 0)
    return live[start:end]


HARNESS = r'''
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "NanoSlots.h"
#include "NanoExtPads.h"
#include "NanoPadMerge.h"

namespace android {

// ---- the platform, as far as the sliced functions reach it ------------------------------------
static int64_t gNow = 1000;
inline int64_t uptimeMillis() { return gNow; }
static std::map<std::string, std::string> gProps;
#define PROPERTY_VALUE_MAX 92
inline int property_get(const char* key, char* value, const char* def) {
    auto it = gProps.find(key);
    const std::string v = it != gProps.end() && !it->second.empty() ? it->second : std::string(def ? def : "");
    std::snprintf(value, PROPERTY_VALUE_MAX, "%s", v.c_str());
    return (int)v.size();
}
inline const char* trDyn(const char* s) { return s; }

// ---- NanoMenuSettingsTree.h: the real added enumerators and fields ------------------------------
enum class SettingNodeType { kCategory, kToggle, kText, kList, kAction, kScreen, kInfo,
@ADDED_ENUM@
};
enum class SettingSource { kNone, kProp, kGlobal, kSecure, kSystem };
struct SettingNode {
    std::string id;
    std::string label;
    SettingNodeType type;
    SettingSource source;
    std::string key;
    std::string defaultVal;
    std::string options;
    int selfIdx;
    int parentIdx;
    int screenId;
@ADDED_FIELDS@
};

// The platform's settings, as far as readSettingValue reaches them: the property store, only for kProp.
struct FakeSettings {
    std::string read(SettingSource src, const std::string& key, const std::string& def) const {
        if (src != SettingSource::kProp || key.empty()) return def;
        char buf[PROPERTY_VALUE_MAX] = {};
        property_get(key.c_str(), buf, def.c_str());
        return buf;
    }
};
struct FakeSvc {
    std::vector<extpads::Pad> pads;
    bool avail = true;
    std::vector<std::pair<int, int>> assigns;
    std::vector<int> vibrates;
    bool vibrateOk = true;
    int seq = 0;
    static bool needsControllerEnable() { return true; }
    bool read(std::vector<extpads::Pad>* out) const { *out = pads; return avail; }
    bool assign(int id, int player) { assigns.push_back({id, player}); return true; }
    bool vibrate(int id) { if (!vibrateOk) return false; vibrates.push_back(id); ++seq; return true; }
    int lastVibrateSeq() const { return seq; }
};
static FakeSvc gSvc;   // the one service; setup() starts a new one

namespace nanoplat {
struct FakePlatform { FakeSettings* settings; FakeSvc* pads; };
inline FakePlatform get() { static FakeSettings settings; return {&settings, &gSvc}; }
}  // namespace nanoplat
inline SettingSource platformSource(SettingSource src) { return src; }

// readSettingValue as shipped.
@READ_SETTING@

static const char* const kSettingsExtPadsId = "gp_ext_pads";

class NanoMenu {
public:
    enum MenuState { MENU_MAIN = 0, MENU_SETTINGS = 5 };
    int mMenuState = MENU_MAIN;
    bool mDisplayDirty = false;
    // the tree
    std::vector<SettingNode> mSettingsNodes;
    std::vector<int> mSettingsNavStack;
    std::vector<int> mSettingsTreeVisible;
    int mSettingsTreeSelected = 0;
    int mSettingsTreeScrollTop = 0;
    bool mSettingsValuesDirty = false;
    size_t mSettingsBuiltNodes = 0;
    int mSettingsExtPadsListSel = 0;
    std::string mSettingsNotice;
    int64_t mSettingsNoticeUntilMs = 0;
    std::vector<int> toggled;
    int refreshes = 0;
    std::string banner;
    // the screens' shared state
    static FakeSvc& mExtPadsSvc;
    std::vector<extpads::Pad> mExtPads;
    bool mExtPadsAvailable = false;
    int64_t mExtPadsReadMs = 0;
    int mExtPadId = -1;
    std::string mExtPadName;
    extpads::Lights mExtPadLights;
    extpads::Stepper mExtPadStep;
    int mExtPadVibrateSeq = -1;
    int mExtPadVibrateId = -1;
    int64_t mExtPadVibrateUntilMs = 0;

    void settingsTreeGetChildren(int parentIdx, std::vector<int>& out) const {
        out.clear();
        for (int i = 0; i < (int)mSettingsNodes.size(); i++)
            if (mSettingsNodes[i].parentIdx == parentIdx) out.push_back(i);
    }
    void startSettingsValueRefresh() { ++refreshes; }
    void settingsToggleValue(int nodeIdx) { toggled.push_back(nodeIdx); }
    void photoShowBanner(const std::string& text) { banner = text; }

    void openSettingsTree();
    void settingsTreePushCategory(int nodeIdx);
    bool settingsTreePop();
    std::string settingsTreeBreadcrumb() const;
    int settingsExtPadsShown() const;
    void settingsExtPadsBuild();
    void settingsExtPadsRefresh();
    void settingsExtPadsSelect(int id, int fallback);
    void settingsExtPadsDrop();
    void settingsExtPadsTick();
    void settingsExtPadOpen(int nodeIdx);
    void settingsExtPadAssign(int player);
    bool settingsExtPadStep(int dir);
    void settingsExtPadVibrate();
    int settingsExtPadFocusedId() const;
    const char* settingsExtPadYAction() const;
    bool extPadsMergeOn() const;
    bool extPadsEnableOn() const;
    bool extPadsRead();
    bool extPadsDue();
    void extPadOpen(int id);
    bool extPadListed() const;
    void extPadRequest(int id, int player);
    void extPadFlushStep();
    void extPadStepPress(int id, int dir);
    void extPadVibrateId(int id);
    void extPadNotice(const std::string& text);
    float extPadLightAlphaFor(int padId, int b) const;
};

FakeSvc& NanoMenu::mExtPadsSvc = gSvc;

// ---- the shipped functions, verbatim ------------------------------------------------------------
@FUNCS@

}  // namespace android

using namespace android;

// ---- the checks ---------------------------------------------------------------------------------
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

static extpads::Pad P(int id, const char* name, int player, bool builtIn, bool manual, bool rumble, int order) {
    extpads::Pad p;
    p.id = id; p.name = name; p.player = player; p.builtIn = builtIn; p.manual = manual;
    p.canVibrate = rumble; p.order = order;
    return p;
}

// Gamepad (0) > External Controllers (1) > Merge Controllers (2); Hide Source (3) beside it.
static void setup(NanoMenu& m, const std::vector<extpads::Pad>& pads) {
    m = NanoMenu();
    gSvc = FakeSvc();
    gProps.clear();
    gNow = 1000;
    m.mExtPadsSvc.pads = pads;
    auto add = [&](const char* id, const char* label, SettingNodeType t, int parent, const char* key) {
        SettingNode n;
        n.id = id; n.label = label; n.type = t; n.source = SettingSource::kProp; n.key = key;
        n.defaultVal = "1"; n.selfIdx = (int)m.mSettingsNodes.size(); n.parentIdx = parent; n.screenId = -1;
        m.mSettingsNodes.push_back(n);
    };
    add("gos_gamepad", "Gamepad", SettingNodeType::kCategory, -1, "");
    add(kSettingsExtPadsId, "External Controllers", SettingNodeType::kCategory, 0, "");
    add("gp_merge", "Merge Controllers", SettingNodeType::kToggle, 1, padmerge::kMergeKey);
    add("gp_hide_source", "Hide Source Device", SettingNodeType::kToggle, 0, "persist.gammaos.gamepad.hide_source");
    m.mSettingsBuiltNodes = m.mSettingsNodes.size();
    m.openSettingsTree();
    m.settingsTreePushCategory(0);   // visible: External Controllers, Hide Source
    m.mSettingsTreeSelected = 0;
    m.settingsTreePushCategory(1);   // the page: list read, rows made
}

static const SettingNode& rowAt(const NanoMenu& m, int i) { return m.mSettingsNodes[m.mSettingsTreeVisible[i]]; }
static int sel(const NanoMenu& m) { return m.mSettingsTreeSelected; }
static std::string lab(const NanoMenu& m, int i) { return rowAt(m, i).label; }

// Xbox pad is merged into player 1 (rumble), the DualSense is player 2 (rumble), the 8BitDo is
// player 3 by hand (no motor).
static std::vector<extpads::Pad> threePads() {
    return {P(1, "Retro Pad", 1, true, false, false, 0),
            P(2, "Xbox Wireless Controller", 1, false, false, true, 1),
            P(3, "DualSense Wireless Controller", 2, false, false, true, 2),
            P(4, "8BitDo SN30 Pro", 3, false, true, false, 3)};
}

static void test_rows() {
    NanoMenu m; setup(m, threePads());
    CHECK_EQ(m.settingsExtPadsShown(), 1);
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 5);   // Merge, built-in, three controllers
    CHECK_EQ(lab(m, 0), std::string("Merge Controllers"));
    CHECK(rowAt(m, 0).type == SettingNodeType::kToggle);   // the builder's own row, once
    CHECK_EQ(lab(m, 1), std::string("Built-in controls"));
    CHECK(rowAt(m, 1).type == SettingNodeType::kInfo);
    CHECK_EQ(rowAt(m, 1).value, std::string("Player 1"));
    CHECK_EQ(rowAt(m, 1).lightId, 1);                       // the handheld's buttons light it
    CHECK_EQ(rowAt(m, 1).arg, -1);                          // and it opens nothing
    CHECK(rowAt(m, 2).type == SettingNodeType::kExtPad);
    CHECK_EQ(lab(m, 2), std::string("Xbox Wireless Controller"));
    CHECK_EQ(rowAt(m, 2).value, std::string("Player 1"));
    CHECK_EQ(rowAt(m, 2).arg, 2);
    CHECK_EQ(rowAt(m, 3).value, std::string("Player 2"));
    CHECK_EQ(rowAt(m, 4).value, std::string("Player 3 *"));  // by hand
    CHECK_EQ(rowAt(m, 4).lightId, 4);
    // Every made row carries its value; the builder's has none of its own.
    CHECK(!rowAt(m, 0).ownValue);
    for (int i = 1; i < 5; i++) CHECK(rowAt(m, i).ownValue);
    CHECK_EQ(m.settingsExtPadsShown() == 1 && m.mSettingsNodes.size() > m.mSettingsBuiltNodes, true);
    // The page shows no Player Number crumb; the nodes after the builder's are the made rows.
    CHECK_EQ(m.settingsTreeBreadcrumb(), std::string("Gamepad > External Controllers"));
}

static void test_no_controllers_and_enable_off() {
    NanoMenu m; setup(m, {P(1, "Retro Pad", 1, true, false, false, 0)});
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 3);   // Merge, built-in, the note
    CHECK_EQ(lab(m, 2), std::string("No external controllers connected"));
    CHECK(rowAt(m, 2).type == SettingNodeType::kInfo);
    CHECK_EQ(rowAt(m, 2).value, std::string(""));
    CHECK_EQ(rowAt(m, 2).lightId, -1);                 // a note is never lit
    // Controller Enable stored Off: Merge and the "needs Controller Enable" note only.
    NanoMenu o; setup(o, threePads());
    gProps["persist.gammaos.gamepad.enable"] = "0";
    o.settingsExtPadsRefresh();
    CHECK_EQ((int)o.mSettingsTreeVisible.size(), 2);
    CHECK_EQ(lab(o, 1), std::string("Needs Controller Enable (Settings > Gamepad Settings)."));
}

static void test_picker_open_assign_and_back() {
    NanoMenu m; setup(m, threePads());
    m.mSettingsTreeSelected = 3;                       // the DualSense, player 2
    m.settingsExtPadOpen(m.mSettingsTreeVisible[3]);
    CHECK_EQ(m.settingsExtPadsShown(), 2);
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 17);  // Automatic, Player 1..16
    CHECK_EQ(lab(m, 0), std::string("Automatic"));
    CHECK_EQ(lab(m, 2), std::string("Player 2"));
    CHECK_EQ(sel(m), 2);                               // the cursor on its own number
    CHECK_EQ(rowAt(m, 2).value, std::string("This controller"));
    CHECK_EQ(rowAt(m, 1).value, std::string("Xbox Wireless Controller"));   // who has player 1
    CHECK(rowAt(m, 5).type == SettingNodeType::kExtPadSet);
    CHECK_EQ(rowAt(m, 5).arg, 5);
    CHECK_EQ(rowAt(m, 5).lightId, -2);
    CHECK_EQ(m.settingsTreeBreadcrumb(),
             std::string("Gamepad > External Controllers > DualSense Wireless Controller > Player Number"));
    // Back: the list again, nothing asked, the cursor on the controller.
    CHECK(m.settingsTreePop());
    CHECK_EQ(m.settingsExtPadsShown(), 1);
    CHECK(m.mExtPadsSvc.assigns.empty());
    CHECK_EQ(sel(m), 3);
    CHECK_EQ(lab(m, 3), std::string("DualSense Wireless Controller"));
    // Open again and choose Player 5: one request, back on the list, the number shown at once.
    m.settingsExtPadOpen(m.mSettingsTreeVisible[3]);
    m.mSettingsTreeSelected = 5;
    m.settingsExtPadAssign(rowAt(m, 5).arg);
    CHECK_EQ((int)m.mExtPadsSvc.assigns.size(), 1);
    CHECK_EQ(m.mExtPadsSvc.assigns[0].first, 3);
    CHECK_EQ(m.mExtPadsSvc.assigns[0].second, 5);
    CHECK_EQ(m.settingsExtPadsShown(), 1);
    // Players after the change sort by number: the DualSense (5, by hand) is last now, cursor on it.
    CHECK_EQ(lab(m, sel(m)), std::string("DualSense Wireless Controller"));
    CHECK_EQ(rowAt(m, sel(m)).value, std::string("Player 5 *"));
    // The built-in controls cannot be assigned.
    m.mExtPadId = 1;
    m.extPadRequest(1, 4);
    CHECK_EQ((int)m.mExtPadsSvc.assigns.size(), 1);
}

static void test_automatic_row_for_waiting_pad() {
    NanoMenu m; setup(m, {P(1, "Retro Pad", 1, true, false, false, 0), P(2, "Wireless Gamepad", 0, false, false, true, 1)});
    CHECK_EQ(rowAt(m, 2).value, std::string("Waiting"));
    m.mSettingsTreeSelected = 2;
    m.settingsExtPadOpen(m.mSettingsTreeVisible[2]);
    CHECK_EQ(sel(m), 0);                               // Automatic for a waiting controller
    m.settingsExtPadAssign(0);
    CHECK_EQ(m.mExtPadsSvc.assigns.back().second, 0);
}

static void test_step_settles_once() {
    NanoMenu m; setup(m, threePads());
    m.mSettingsTreeSelected = 3;                       // DualSense, player 2
    CHECK(m.settingsExtPadStep(1));
    CHECK(m.settingsExtPadStep(1));
    CHECK_EQ(rowAt(m, 3).value, std::string("Player 4"));   // shown at once, 2 -> 4
    CHECK(m.mExtPadsSvc.assigns.empty());                   // nothing sent before it settles
    gNow += 500;
    CHECK(!m.mExtPadStep.due(gNow));
    gNow += 300;
    CHECK(m.mExtPadStep.due(gNow));
    m.extPadFlushStep();
    CHECK_EQ((int)m.mExtPadsSvc.assigns.size(), 1);
    CHECK_EQ(m.mExtPadsSvc.assigns[0].first, 3);
    CHECK_EQ(m.mExtPadsSvc.assigns[0].second, 4);
    // Stepped back to its own number: nothing is sent.
    NanoMenu k; setup(k, threePads());
    k.mSettingsTreeSelected = 3;
    k.settingsExtPadStep(1);
    k.settingsExtPadStep(-1);
    k.extPadFlushStep();
    CHECK(k.mExtPadsSvc.assigns.empty());
    // Left/Right on Merge Controllers toggles it, on the built-in row and in the picker nothing.
    NanoMenu t; setup(t, threePads());
    t.mSettingsTreeSelected = 0;
    CHECK(t.settingsExtPadStep(1));
    CHECK_EQ((int)t.toggled.size(), 1);
    CHECK_EQ(t.toggled[0], 2);
    t.mSettingsTreeSelected = 1;
    CHECK(t.settingsExtPadStep(1));
    CHECK_EQ((int)t.toggled.size(), 1);
    CHECK(!t.mExtPadStep.active);
    t.mSettingsTreeSelected = 3;
    t.settingsExtPadOpen(t.mSettingsTreeVisible[3]);
    CHECK(t.settingsExtPadStep(-1));
    CHECK(!t.mExtPadStep.active);
    CHECK_EQ((int)t.toggled.size(), 1);
    // Not on the page at all: the press is not this page's.
    NanoMenu off; setup(off, threePads());
    off.settingsTreePop();
    CHECK(!off.settingsExtPadStep(1));
}

static void test_page_closes_when_controller_goes_and_list_follows() {
    NanoMenu m; setup(m, threePads());
    m.mSettingsTreeSelected = 4;                       // the 8BitDo
    m.settingsExtPadOpen(m.mSettingsTreeVisible[4]);
    CHECK_EQ(m.settingsExtPadsShown(), 2);
    // A hot-plug while the page is open: a new controller; the page stays, its rows are remade.
    auto pads = threePads();
    pads.push_back(P(5, "Pro Controller", 4, false, false, true, 4));
    m.mExtPadsSvc.pads = pads;
    CHECK(m.extPadsRead());
    m.settingsExtPadsRefresh();
    CHECK_EQ(m.settingsExtPadsShown(), 2);
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 17);
    // The page's controller disconnects: back on the list, cursor where the page was opened from.
    pads.erase(pads.begin() + 3);
    m.mExtPadsSvc.pads = pads;
    CHECK(m.extPadsRead());
    m.settingsExtPadsRefresh();
    CHECK_EQ(m.settingsExtPadsShown(), 1);
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 5);   // Merge, built-in, Xbox, DualSense, Pro
    CHECK(sel(m) >= 0 && sel(m) < 5);
    // The same id listed with another name is another controller: the page closes too.
    NanoMenu n; setup(n, threePads());
    n.mSettingsTreeSelected = 3;
    n.settingsExtPadOpen(n.mSettingsTreeVisible[3]);
    auto renamed = threePads();
    renamed[2].name = "Some Other Pad";
    n.mExtPadsSvc.pads = renamed;
    n.extPadsRead();
    n.settingsExtPadsRefresh();
    CHECK_EQ(n.settingsExtPadsShown(), 1);
    // The list refresh keeps the cursor on its controller when rows move.
    NanoMenu k; setup(k, threePads());
    k.mSettingsTreeSelected = 4;                       // 8BitDo, player 3
    auto moved = threePads();
    moved[3].player = 2;                               // now sorts before the DualSense? (same player: connection order)
    moved[2].player = 4;
    k.mExtPadsSvc.pads = moved;
    k.extPadsRead();
    k.settingsExtPadsRefresh();
    CHECK_EQ(lab(k, sel(k)), std::string("8BitDo SN30 Pro"));
}

static void test_leaving_drops_rows_and_builder_rerun_remakes_them() {
    NanoMenu m; setup(m, threePads());
    CHECK(m.mSettingsNodes.size() > m.mSettingsBuiltNodes);
    CHECK(m.settingsTreePop());                        // Back to Gamepad
    CHECK_EQ(m.settingsExtPadsShown(), 0);
    CHECK_EQ(m.mSettingsNodes.size(), m.mSettingsBuiltNodes);
    // The tree opened again starts clean, and the page makes its rows when opened again.
    m.openSettingsTree();
    CHECK_EQ(m.mSettingsNodes.size(), m.mSettingsBuiltNodes);
    m.settingsTreePushCategory(0);
    m.mSettingsTreeSelected = 0;
    m.settingsTreePushCategory(1);
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 5);
    // The builder ran again under the open page (its nodes replaced): the tick makes the rows again.
    m.mSettingsNodes.resize(m.mSettingsBuiltNodes);
    m.settingsExtPadsTick();
    CHECK_EQ((int)m.mSettingsTreeVisible.size(), 5);
    CHECK(m.mSettingsNodes.size() > m.mSettingsBuiltNodes);
    // Not on the page: the tick does nothing.
    NanoMenu o; setup(o, threePads());
    o.settingsTreePop();
    const size_t before = o.mSettingsNodes.size();
    o.settingsExtPadsTick();
    CHECK_EQ(o.mSettingsNodes.size(), before);
}

static void test_vibrate_prompt_and_gating() {
    NanoMenu m; setup(m, threePads());
    // Merge row: no prompt, Y does nothing.
    m.mSettingsTreeSelected = 0;
    CHECK(m.settingsExtPadYAction() == nullptr);
    m.settingsExtPadVibrate();
    CHECK(m.mExtPadsSvc.vibrates.empty());
    CHECK(m.mSettingsNotice.empty());
    // Built-in row: no prompt, nothing.
    m.mSettingsTreeSelected = 1;
    CHECK(m.settingsExtPadYAction() == nullptr);
    m.settingsExtPadVibrate();
    CHECK(m.mExtPadsSvc.vibrates.empty());
    // A controller with a motor: the prompt, and Y asks gammapad for that one controller.
    m.mSettingsTreeSelected = 3;
    CHECK(m.settingsExtPadYAction() != nullptr && std::string(m.settingsExtPadYAction()) == "Vibrate");
    m.settingsExtPadVibrate();
    CHECK_EQ((int)m.mExtPadsSvc.vibrates.size(), 1);
    CHECK_EQ(m.mExtPadsSvc.vibrates[0], 3);
    CHECK_EQ(m.mExtPadVibrateId, 3);
    CHECK_EQ(m.mExtPadVibrateSeq, 1);
    CHECK(m.banner.empty());                           // the tree draws no banner
    // A controller without a motor: no prompt, but Y still answers (the notice), asks nothing.
    m.mSettingsTreeSelected = 4;
    CHECK(m.settingsExtPadYAction() == nullptr);
    m.settingsExtPadVibrate();
    CHECK_EQ((int)m.mExtPadsSvc.vibrates.size(), 1);
    CHECK_EQ(m.mSettingsNotice, std::string("No vibration motor"));
    CHECK(m.mSettingsNoticeUntilMs > gNow);
    // The request could not be sent.
    m.mSettingsNotice.clear();
    m.mExtPadsSvc.vibrateOk = false;
    m.mSettingsTreeSelected = 2;
    m.settingsExtPadVibrate();
    CHECK_EQ(m.mSettingsNotice, std::string("This controller didn't vibrate."));
    m.mExtPadsSvc.vibrateOk = true;
    // In the Player Number page Y buzzes the page's controller, whichever number row the cursor is on.
    m.mSettingsTreeSelected = 3;
    m.settingsExtPadOpen(m.mSettingsTreeVisible[3]);
    CHECK(m.settingsExtPadYAction() != nullptr);
    m.mSettingsTreeSelected = 9;
    m.settingsExtPadVibrate();
    CHECK_EQ(m.mExtPadsSvc.vibrates.back(), 3);
    // Outside the page Y is not this page's.
    NanoMenu o; setup(o, threePads());
    o.settingsTreePop();
    o.settingsExtPadVibrate();
    CHECK(o.mExtPadsSvc.vibrates.empty());
    CHECK(o.settingsExtPadYAction() == nullptr);
}

static void test_row_lights() {
    NanoMenu m; setup(m, threePads());
    CHECK(m.extPadLightAlphaFor(rowAt(m, 3).lightId, rowAt(m, 3).arg) == 0.0f);
    m.mExtPadLights.light(3, gNow);                    // a press on the DualSense
    CHECK(m.extPadLightAlphaFor(rowAt(m, 3).lightId, rowAt(m, 3).arg) == 1.0f);
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) == 0.0f);   // only its own row
    CHECK(m.extPadLightAlphaFor(rowAt(m, 0).lightId, rowAt(m, 0).arg) == 0.0f);   // Merge never lit
    m.mExtPadLights.light(1, gNow);                    // the handheld's own buttons
    CHECK(m.extPadLightAlphaFor(rowAt(m, 1).lightId, rowAt(m, 1).arg) == 1.0f);
    // In the picker a press lights the number row that names that controller.
    m.mExtPadLights.until.clear();
    m.mSettingsTreeSelected = 2;
    m.settingsExtPadOpen(m.mSettingsTreeVisible[2]);   // the Xbox pad, player 1
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) == 0.0f);
    m.mExtPadLights.light(3, gNow);                    // the DualSense is player 2
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) == 1.0f);   // "Player 2"
    CHECK(m.extPadLightAlphaFor(rowAt(m, 3).lightId, rowAt(m, 3).arg) == 0.0f);
    // It fades over the last 250 ms and ends at one second.
    gNow += 800;
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) > 0.0f);
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) < 1.0f);
    gNow += 300;
    CHECK(m.extPadLightAlphaFor(rowAt(m, 2).lightId, rowAt(m, 2).arg) == 0.0f);
}

static void test_merge_reader() {
    // The one reader: new key first, the old one while it is unset, "1" when neither is stored.
    gProps.clear();
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1"), std::string("1"));
    gProps[padmerge::kMergeOldKey] = "0";
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1"), std::string("0"));
    gProps[padmerge::kMergeOldKey] = "false";
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1"), std::string("0"));
    gProps[padmerge::kMergeKey] = "1";                 // the new key wins once stored
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1"), std::string("1"));
    gProps[padmerge::kMergeKey] = "0";
    gProps[padmerge::kMergeOldKey] = "1";
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1"), std::string("0"));
    // Other keys read as before; the old key read by name is not special.
    gProps["persist.gammaos.gamepad.hide_source"] = "0";
    CHECK_EQ(readSettingValue(SettingSource::kProp, "persist.gammaos.gamepad.hide_source", "1"), std::string("0"));
    CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeOldKey, "9"), std::string("1"));
    // The External Controllers page asks the same function, so the three readers cannot differ.
    for (const char* n : {"", "0", "1", "true", "false"})
        for (const char* o : {"", "0", "1", "true", "false"}) {
            gProps.clear();
            gProps[padmerge::kMergeKey] = n;
            gProps[padmerge::kMergeOldKey] = o;
            NanoMenu m;
            const bool planner = padmerge::mergeOn([&](const std::string& k) { return gProps[k]; });
            CHECK_EQ(m.extPadsMergeOn(), planner);
            CHECK_EQ(readSettingValue(SettingSource::kProp, padmerge::kMergeKey, "1") == "1", planner);
        }
    // An old stored Off is what the planner uses for a request too: choosing a number with Merge Off
    // never leaves the controller on player 1 by the planner's answer (player 1 is the built-in pad's).
    NanoMenu m; setup(m, {P(1, "Retro Pad", 1, true, false, false, 0), P(2, "Xbox Pad", 2, false, false, true, 1)});
    gProps[padmerge::kMergeKey] = "";
    gProps[padmerge::kMergeOldKey] = "0";
    CHECK(!m.extPadsMergeOn());
}

int main() {
    test_rows();
    test_no_controllers_and_enable_off();
    test_picker_open_assign_and_back();
    test_automatic_row_for_waiting_pad();
    test_step_settles_once();
    test_page_closes_when_controller_goes_and_list_follows();
    test_leaving_drops_rows_and_builder_rerun_remakes_them();
    test_vibrate_prompt_and_gating();
    test_row_lights();
    test_merge_reader();
    std::printf("%d checks, %d failed\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
'''


@slow_tier
class SettingsTreeExtPads(unittest.TestCase):
    """The shipped functions of the Settings tree page, run against a stand-in NanoMenu."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-nt-"))
        cls.tree = live_section(cls.patch, f"{NANO}/NanoMenuSettingsTree.cpp")
        cls.header = live_section(cls.patch, f"{NANO}/NanoMenuSettingsTree.h")
        cls.ps3 = live_section(cls.patch, f"{NANO}/NanoMenuPS3Menu.cpp")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def harness_source(self):
        funcs = []
        # The page's own code: its static helpers and every member, one slice.
        last = "const char* NanoMenu::settingsExtPadYAction() const {"
        first = self.tree.index("static extpads::Tr settingsExtTr() {")
        funcs.append(self.tree[first:self.tree.index("\n}\n", self.tree.index(last)) + 3])
        # The four tree functions this work edits sit in hunks that stop short of their ends (and the
        # breadcrumb's start): the changed part is the shipped text, the rest is the unchanged BASE
        # code around it, spelled out here.
        tail = "    mSettingsValuesDirty = true;\n    mDisplayDirty = true;\n    startSettingsValueRefresh();\n"
        funcs.append(hunk_text(self.tree, "void NanoMenu::openSettingsTree() {") +
                     "    mSettingsTreeScrollTop = 0;\n" + tail + "}\n")
        funcs.append(hunk_text(self.tree, "void NanoMenu::settingsTreePushCategory(int nodeIdx) {") +
                     tail + "}\n")
        funcs.append(hunk_text(self.tree, "bool NanoMenu::settingsTreePop() {") +
                     "    startSettingsValueRefresh();\n    return true;\n}\n")
        crumb_tail = self.tree[self.tree.index("            trail += trDyn(mSettingsNodes[idx].label.c_str());"):]
        crumb_tail = crumb_tail[:crumb_tail.index("\n}\n") + 3]
        funcs.append("std::string NanoMenu::settingsTreeBreadcrumb() const {\n    std::string trail;\n"
                     "    for (size_t i = 1; i < mSettingsNavStack.size(); i++) {\n"
                     "        int idx = mSettingsNavStack[i];\n"
                     "        if (idx >= 0 && idx < (int)mSettingsNodes.size()) {\n"
                     "            if (!trail.empty()) trail += \" > \";\n" + crumb_tail)
        for sig in ("bool NanoMenu::extPadsMergeOn() const {",
                    "bool NanoMenu::extPadsEnableOn() const {",
                    "bool NanoMenu::extPadsRead() {",
                    "bool NanoMenu::extPadsDue() {",
                    "void NanoMenu::extPadOpen(int id) {",
                    "bool NanoMenu::extPadListed() const {",
                    "void NanoMenu::extPadRequest(int id, int player) {",
                    "void NanoMenu::extPadFlushStep() {",
                    "void NanoMenu::extPadStepPress(int id, int dir) {",
                    "void NanoMenu::extPadVibrateId(int id) {",
                    "void NanoMenu::extPadNotice(const std::string& text) {",
                    "float NanoMenu::extPadLightAlphaFor(int padId, int b) const {"):
            funcs.append(function_text(self.ps3, sig))
        enum = between(self.header, "    kExtPad,", "kExtPadSet,", True)
        enum = enum[:enum.index("kExtPadSet,") + len("kExtPadSet,")]
        fields = between(self.header, "    bool ownValue = false;", "int lightId = -1;")
        read = function_text(self.tree, "std::string readSettingValue(SettingSource src, const std::string& key,\n")
        text = HARNESS.replace("@ADDED_ENUM@", enum).replace("@ADDED_FIELDS@", fields)
        text = text.replace("@READ_SETTING@", read).replace("@FUNCS@", "\n".join(funcs))
        return text

    def test_sliced_pieces_are_the_shipped_ones(self):
        src = self.harness_source()
        for needle in ("kExtPadSet", "int lightId = -1;", "padmerge::mergeSetting",
                       "void NanoMenu::settingsExtPadsBuild()",
                       "bool NanoMenu::settingsExtPadStep(int dir)", "void NanoMenu::extPadVibrateId(int id)"):
            self.assertIn(needle, src, needle)

    def test_page_behaviour(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        for rel in (f"{NANO}/NanoSlots.h", f"{NANO}/NanoExtPads.h", f"{NANO}/NanoPadMerge.h"):
            text = new_file(self.patch, rel)
            self.assertIsNotNone(text, rel)
            (self.work / pathlib.Path(rel).name).write_text(text)
        (self.work / "harness.cpp").write_text(self.harness_source())
        exe = self.work / "harness"
        built = subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(self.work),
                                str(self.work / "harness.cpp"), "-o", str(exe)],
                               capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertRegex(ran.stdout, r"\d+ checks, 0 failed")


class Wiring(unittest.TestCase):
    """What the harness cannot reach: the glue in the real Nano files (the hunks are checked as
    shipped, on the postimage, not on removed lines)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.live = {rel: live_section(cls.patch, f"{NANO}/{rel}") for rel in
                    ("NanoMenuSettingsTree.cpp", "NanoMenuSettingsRender.cpp", "NanoMenuInput.cpp",
                     "NanoMenuRender.cpp", "NanoMenuPS3Menu.cpp", "NanoMenu.h")}

    def test_tree_dispatches_to_the_page(self):
        t = self.live["NanoMenuSettingsTree.cpp"]
        self.assertIn("case SettingNodeType::kExtPad:\n        settingsExtPadOpen(nodeIdx);", t)
        self.assertIn("const int player = node.arg;   // read now: the rows are made again by the call\n"
                      "        settingsExtPadAssign(player);", t)
        self.assertIn("void NanoMenu::handleSettingsTreeLeft() {\n    if (settingsExtPadStep(-1)) return;", t)
        self.assertIn("void NanoMenu::handleSettingsTreeRight() {\n    if (settingsExtPadStep(1)) return;", t)
        # Merge Controllers is the page's one builder row, on the one key, inside External Controllers.
        build = t
        self.assertRegex(build, r'b\.beginCategory\(kSettingsExtPadsId, "External Controllers"\);\s+'
                                r'b\.toggle\("gp_merge", "Merge Controllers",\s+'
                                r'SettingSource::kProp, padmerge::kMergeKey, "1"\);\s+b\.endCategory\(\);')
        self.assertEqual(build.count('"gp_merge"'), 1)
        self.assertIn("mSettingsBuiltNodes = mSettingsNodes.size();", build)

    def test_tick_runs_whether_or_not_the_page_draws(self):
        r = self.live["NanoMenuRender.cpp"]
        at = r.index("} else if (mXmbMode) {\n        renderXmb();")
        self.assertIn("extPadsTick();", r[at:at + 900])     # identify goes off when the tree closes
        s = self.live["NanoMenuSettingsRender.cpp"]
        self.assertIn("settingsExtPadsTick();", s)
        for needle in ("case SettingNodeType::kExtPad: {", "case SettingNodeType::kExtPadSet: {",
                       "settingsExtPadYAction()", "extPadLightAlphaFor(node.lightId, node.arg)"):
            self.assertIn(needle, s)

    def test_y_is_vibrate_from_the_filtered_input_path(self):
        i = self.live["NanoMenuInput.cpp"]
        self.assertIn("if (mMenuState == MENU_SETTINGS) { settingsExtPadVibrate(); break; }", i)
        # The only way a gamepad event reaches that handler is past pollInput's player-1 filter.
        self.assertLess(i.index("if (menuFd < 0) menuFd = fdMenuAllowed(fd) ? 1 : 0;"),
                        i.index("if (mMenuState == MENU_SETTINGS) { settingsExtPadVibrate(); break; }"))

    def test_one_merge_reader(self):
        p = self.live["NanoMenuPS3Menu.cpp"]
        on = function_text(p, "bool NanoMenu::extPadsMergeOn() const {")
        self.assertIn("readSettingValue(SettingSource::kProp, padmerge::kMergeKey", on)
        self.assertNotIn("padmerge::mergeOn(", on)
        t = self.live["NanoMenuSettingsTree.cpp"]
        self.assertIn("padmerge::mergeSetting(", t)
        # The External Controllers page's own toggle drops the Gamepad Settings row's cached read.
        toggle = function_text(p, "void NanoMenu::extPadMergeToggle() {")
        self.assertIn('mPs3BindCache.erase("Merge Controllers");', toggle)


if __name__ == "__main__":
    unittest.main()
