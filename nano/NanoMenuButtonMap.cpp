/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The button map in Nano (button_map_overlay_plan.md phases 3 and 4): the chords in the menus, the
// raise over a running app (qs_summon=3), the context from what has focus or what is in front, the
// panel drawn by NanoButtonMapArt into one texture over any theme, and its input. Over an app the
// overlay layer is up with drop_input and the game is paused, as under the Quick Menu (OA-71: the
// raise's one hold, NanoMenuOverlay.cpp overlayShow; opened from the Quick Menu it keeps that pause).

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoAbxy.h"
#include "NanoMenuPS3.h"   // ps3::gFontScale
#include "NanoPlatform.h"  // Cap::BrowserTabs for the browser rows (CU-BROWSER)
#include "NanoOskText.h"   // wipe: the typed text may be a password
#include "platform/seams/LaunchWatch.h"  // the launch that runs in front (Linux)

#include <GLES2/gl2.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <android-base/properties.h>
#include <cutils/properties.h>
#include <log/log.h>
#include <utils/SystemClock.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <thread>

#include "NanoArcadeRemap.h"
#include "NanoButtonLabelEdit.h"
#include "NanoButtonLabels.h"
#include "NanoButtonMap.h"
#include "NanoButtonMapArt.h"
#include "NanoButtonMapNav.h"
#include "NanoButtonMapReaders.h"
#include "NanoCjkFace.h"
#include "NanoDeviceKeys.h"
#include "NanoDolphinWii.h"
#include "NanoFontReader.h"
#include "NanoHotkeys.h"
#include "NanoI18n.h"
#include "NanoMenuStrings.h"
#include "NanoMenuUtils.h"
#include "NanoOwnedFiles.h"
#include "platform/seams/ButtonMapPaths.h"
#include "platform/seams/MenuFeed.h"

namespace android {

namespace {

constexpr const char* kButtonMapProp = "persist.gammaos.hotkeys.buttonmap";

std::string prop(const std::string& k) { return android::base::GetProperty(k, ""); }

std::string firstDir(std::initializer_list<const char*> dirs, const char* probe) {
    for (const char* d : dirs)
        if (access((std::string(d) + "/" + probe).c_str(), R_OK) == 0) return d;
    return *dirs.begin();
}

bmap::GamepadState gamepadState() {
    bmap::GamepadState gp = bmap::gamepadStateFrom(prop);
    gp.axisHotkeys = nanoseam::axisTriggerHotkeys();
    return gp;
}

bmap::DeviceId deviceOfFd(int fd) {
    bmap::DeviceId d;
    struct input_id id {};
    if (fd >= 0 && ioctl(fd, EVIOCGID, &id) == 0) {
        d.vendor = id.vendor;
        d.product = id.product;
    }
    char name[256] = {};
    if (fd >= 0 && ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) d.name = name;
    return d;
}


// The slots file as gammapad (Linux: thimsy-padd) last published it; ok=false when unreadable.
nanoslots::Slots readSlots() {
    return nanoslots::parseSlots(nanoslots::readTextFile(nanoslots::names().slotsFile));
}

// The pads connected now, for the arcade panel's players' note. While
// gammapad runs they are the slots with a member (section 12: a standby or
// idle slot is not a player); otherwise the evdev scan as before.
std::vector<bmap::DeviceId> connectedGamepads() {
    const char* service = nanoslots::names().serviceKey;
    if (!service || prop(service) == "running") {
        const nanoslots::Slots slots = readSlots();
        if (slots.ok) {
            std::vector<bmap::DeviceId> out;
            for (int player : nanoslots::playersWithMember(slots))
                out.push_back(bmap::DeviceId{0x045e, 0x0b13,
                                             "Thimsy Player " + std::to_string(player), ""});
            if (!out.empty()) return out;
        }
    }
    std::vector<bmap::DeviceId> out;
    for (int i = 0; i < 64; i++) {
        const std::string path = "/dev/input/event" + std::to_string(i);
        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        constexpr size_t kBits = 8 * sizeof(unsigned long);
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        auto has = [&](int b) { return ((keys[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && has(BTN_SOUTH) && !has(BTN_TOUCH))
            out.push_back(deviceOfFd(fd));
        close(fd);
    }
    return out;
}

// The virtual pad's real trigger keys (gammapad reads digital_triggers only when it makes the device):
// its BTN_TL2 / BTN_TR2 bits, when the node is found; else what the property says.
void probeVirtualTriggerKeys(bmap::GamepadState* gp) {
    if (!gp->running) return;
    for (int i = 0; i < 64; i++) {
        const std::string path = "/dev/input/event" + std::to_string(i);
        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (nanoabxy::slotOf(fd) > 1) { close(fd); continue; }   // slot 1 stands for the virtual pad: the slots 2..16 are not it
        if (!nanoabxy::isGammapadPad(fd)) { close(fd); continue; }
        constexpr size_t kBits = 8 * sizeof(unsigned long);
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        auto has = [&](int b) { return ((keys[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0) {
            gp->l2Key = has(BTN_TL2);
            gp->r2Key = has(BTN_TR2);
        }
        close(fd);
        return;
    }
}

const std::vector<bmap::PadSpec>& padSpecs() {
    static const std::vector<bmap::PadSpec> specs =
        bmap::loadPadSpecsFrom(firstDir({"/data/system/nano_xmb/buttonmap", "/system/etc/nano_xmb/buttonmap"}, "pads.json"));
    return specs;
}

// The pad on dev, its labels and codes. tag: which of a slot's members sent the event
// (nanoabxy::sourceTag), so slot 1's map is the built-in controls' or the external pad's by which was used.
bmap::PadModel padFor(const bmap::DeviceId& dev, const bmap::GamepadState& gp, int tag = 0) {
    bmap::PadModel m;
    if (bmap::isSlotDevice(dev)) {
        // A slot device's model is its members' (section 12), not always the
        // built-in controls'.
        const int player = bmap::slotFromDeviceName(dev.name);
        const nanoslots::Slots slots = readSlots();
        m = bmap::padModelForSlot(player, slots, padSpecs(), gp, bmap::slotMemberByTag(slots, player, tag));
    } else if (const int player = bmap::paddPlayerOf(dev)) {
        const nanoslots::Slots slots = readSlots();
        m = bmap::padModelForPadd(dev, slots, padSpecs(), gp, bmap::slotMemberByTag(slots, player, tag),
                                  nanoseam::builtInButtonLabel);
    } else {
        m = bmap::padModelFor(dev, padSpecs(), gp);
    }
    // The function button is labelled as the device table names it.
    const auto& f = devkeys::current().function;
    if (m.has(bmap::Phys::Home) && !padSpecs().empty() && m.id == padSpecs().front().id && !f.empty() && !f[0].label.empty())
        m.label[(int)bmap::Phys::Home] = f[0].label;
    // D-pad Acts As is the built-in pad's alone (CU-DPAD-AXIS), and the pad service's: player 1's device, with no
    // external pad in hand.
    const int player = bmap::isSlotDevice(dev) ? bmap::slotFromDeviceName(dev.name) : bmap::paddPlayerOf(dev);
    if (player == 1 && tag != 2) {
        m.sticks = devkeys::current().sticks;
        m.faces = dpadaxis::facesOf(prop("ro.thimsy.device.face_layout"));
        if (dpadaxis::offered(m.sticks)) dpadaxis::parse(prop(dpadaxis::kModeKey), &m.dpadAxis);
    }
    return m;
}

// Whether FD, the pad a map is opened for, is no input node but the menu feed (Linux: player 1's pads while
// Nano holds the game's input), or none, no pad key having come yet. Never on a platform without a feed.
bool onMenuFeed(int fd) {
    return nanoseam::menuFeedPresent() && (fd < 0 || fd == nanoseam::menuFeedFd());
}

// Which of a slot's members the map is for, as a source tag: the last one seen on FD. With a menu feed: the pad
// thimsy-padd names in bmap_dev (the chord), else the last one seen on player 1's feed.
int bmapPadTag(bmap::DeviceId* dev, int fd) {
    if (!nanoseam::menuFeedPresent()) return nanoabxy::sourceTag(fd);
    if (const int named = bmap::takePaddTag(dev)) return named;
    return nanoabxy::sourceTag(onMenuFeed(fd) ? nanoabxy::tapKey(1) : fd);
}

// The code a chord's setting (FACE_SOUTH ...) has on dev, to compare with padModelCode: by the built-in pad's
// model for a slot device, whichever member pressed, because that is how modelCode names the buttons (bottom
// 305, right 304). thimsy-padd's device (Linux) sends codes of its own, bottom 304 and right 305, after Button
// Remap.
int chordCode(const std::string& setting, const bmap::DeviceId& dev, const bmap::GamepadState& gp) {
    const bmap::PadModel m = bmap::padModelFor(dev, padSpecs(), gp);
    if (bmap::paddPlayerOf(dev) == 0) return bmap::buttonMapEvdev(setting, m);
    return nanoabxy::swappedAB(bmap::paddButtonEvdev(setting, m, gp));
}

const char* trUi(const char* s) { return trDyn(s); }

}  // namespace

struct NanoBmapUi {
    bool open = false;
    bool overApp = false;            // raised over an app for the map alone: closing resumes the app
    bool catLoaded = false;
    bmap::Catalog cat;
    std::string arcadeDir;           // the arcade cores' per-game tables (ReaderEnv::arcadeDir)
    bmap::PadModel pad;              // the pad in hand, as the emulator sees it (the labels)
    bmap::MapResult result;
    bmart::Scene scene;
    bmart::Assets assets;
    uint32_t fontNews = 0;   // NanoMenu::mFontNews when it was last laid out
    bmart::Layout layout;
    bool table = false;              // Y: the table instead of the drawing
    // Y goes through the drawing, the result's other views (Dolphin's GameCube pad in a Wii game that
    // has it plugged in), then the table: 0 the drawing, 1..views the views.
    size_t view = 0;
    bmart::Palette pal;
    bmap::Nav nav;
    bmap::NavInput input;
    GLuint tex = 0;
    int texW = 0, texH = 0;
    bool dirty = true;
    float drawnScroll = -1.0f;
    bool drawnMoving = false;
    std::vector<uint8_t> rgba;
    // The pads Nano reads, per fd and source tag: slot 1's two members have codes of their own (labels and
    // codes through gammapad as it runs now).
    bmap::GamepadState gp;
    std::map<std::pair<int, int>, bmap::PadModel> fdPads;
    std::map<std::pair<int, int>, std::pair<int, int>> absRange;
    std::map<int, std::pair<float, float>> sticks;   // each pad's left stick
    int stickFd = -1;                // the pad whose stick moves the map: another takes over past the dead zone
    int holdFd = -1;                 // the pad of the direction held last
    std::set<int> swallowUp;         // keys whose release must not reach the menu after the map closed
    // What the map was built for, to build it again after a label changes (wiibmap53).
    bmap::Context ctx;
    bmap::DeviceId dev;
    int devTag = 0;                  // which of a slot's members opened it (padFor)
    std::string raCfg;
    std::string labelsPath;          // the labels file (NanoButtonLabels.h), "" when it can't be read now
    // Edit mode (wiibmap53): the view being edited (the table of it), the view and table to go back to,
    // the editor, its keyboard, the hint line (a save that failed), and whether leaving it closes the
    // map (opened from Game Options > Button Labels).
    bool editing = false;
    size_t editView = 0, savedView = 0;
    bool savedTable = false;
    bmap::labels::Editor editor;
    bool editOsk = false;
    std::string editControl, editDefault, editHint;
    std::string editDefaultShown;    // Thimsy's label as the table showed it (translated): typed back, it is the default
    bool editGroupLabel = false;     // a user label of the row's group shows over the default (clearing would show it)
    std::vector<std::string> editAliases;
    bool editClosesMap = false;
    std::string gameTitle, romPath;

    // As the map opens, laid out: at its top, nothing held, every pad read again (one number may be
    // another pad's by now). Back and Y come from the pad that sent each key.
    void startInput() {
        fdPads.clear();
        absRange.clear();
        sticks.clear();
        stickFd = holdFd = -1;
        input = bmap::NavInput(bmap::NavConfig());
        nav.touchCancel();
        nav.scrollTo(0);
    }
};

bool NanoMenu::bmapActive() const { return mBmap && mBmap->open; }
bool NanoMenu::bmapOverAppOnly() const { return mBmap && mBmap->open && mBmap->overApp && mOverlayMode && mOverlayShown; }

namespace {

// The palette of the theme the panel opens over (NanoBiosUi's modal colours).
bmart::Palette themePalette(bool dsi, bool minima) {
    if (dsi) return bmart::paletteDsi();
    if (minima) return bmart::paletteMinima();
    return bmart::paletteXmb();
}

}  // namespace

// This platform's places for the readers (nanoseam::buttonMapPaths: nothing on the firmware, so the
// readers keep Android's; Linux's layout, CU-BMAP), and the retroarch.cfg the launches pass: the
// seam's raLaunchConfig where it names one (Linux: Launcher::retroarchFiles' launch config), else
// NanoMenu::retroarchConfigFile as before (it names Android's folders, which Linux does not have).
struct BmapPlaces {
    bmap::ReaderPaths paths;
    std::string raCfg;
};
// raConfigFile: NanoMenu::retroarchConfigFile, called only where the seam names no launch config.
static BmapPlaces bmapPlaces(std::string (*raConfigFile)()) {
    BmapPlaces p;
    nanoseam::buttonMapPaths(&p.paths);
    p.raCfg = p.paths.raLaunchConfig.empty() ? raConfigFile() : p.paths.raLaunchConfig;
    return p;
}

// Builds the map for ctx and opens it. False (nothing shown) for a context with nothing to map.
// Where the labels file is now and whether Nano can change it (wiibmap53): with the library on the card
// (Move ES-DE to microSD) the card's nano/button_labels.json, read and written only while the card is in.
struct BmapLabelStore {
    std::string path;          // "" when it can't be read now
    bool writable = false;
    std::string whyNot;
};
static BmapLabelStore bmapLabelStore(bool storeMode, bool cardIn, const std::string& esdeDir) {
    BmapLabelStore st;
    if (storeMode && !cardIn) {
        st.whyNot = "Put in the microSD card with your games to change labels";
        return st;
    }
    st.path = bmap::labels::labelsPath(storeMode ? esdeDir : std::string());
    st.writable = true;
    return st;
}

static bool bmapBuild(NanoBmapUi* ui, const bmap::Context& ctx, const bmap::DeviceId& dev, int devTag,
                      const std::vector<nanohotkeys::Profile>& profiles, const BmapPlaces& places, int w, int h,
                      const bmart::Palette& pal, const BmapLabelStore& store) {
    if (ctx.kind == bmap::Context::kNone) return false;
    const int64_t t0 = android::uptimeMillis();
    ui->ctx = ctx;
    ui->dev = dev;
    ui->devTag = devTag;
    ui->raCfg = places.raCfg;
    ui->labelsPath = store.path;
    bmap::ReaderEnv env;
    env.stickClicks = devkeys::current().stickClicks;
    // The game's labels (wiibmap53): read once per build (a map open or a label changed), never per frame.
    const std::string path = store.path;
    const std::string rom = ctx.romPath;
    env.labelsFor = [path, rom](const std::string& key) {
        bmap::labels::LabelMap m;
        if (!path.empty()) bmap::labels::readLabels(path, key, &m, rom);
        return m;
    };
    env.labelsWritable = store.writable;
    env.labelsWhyNot = store.whyNot;
    env.wiiDataDir = dolwii::kDataDir;
    env.dev = dev;
    env.prop = [](const std::string& k) { return prop(k); };
    env.raConfig = places.raCfg;
    env.paths = places.paths;
    env.arcadeDir = ui->arcadeDir;
    // Thimsy's own arcade remaps (NanoArcadeRemap.h) by their records in the ownership sidecar, also
    // as RetroArch saved them again on exit.
    env.ownedRemap = [](const std::string& path, const std::string& text, const std::map<std::string, std::string>& settings) {
        return nanoarcade::ownsRemap(nanoowned::kOwnedFile, path, text, settings);
    };
    ui->gp = gamepadState();
    probeVirtualTriggerKeys(&ui->gp);   // the map only: the key paths need no key bits (buttonMapEvdev)
    env.players = bmap::playersFrom(connectedGamepads(), ui->gp);
    ui->pad = padFor(dev, ui->gp, devTag);
    ui->pad.givenByPrint = bmap::givenByPrint(env.paths, ctx, ui->pad);
    ui->result = bmap::build(env, ctx, ui->pad, ui->cat);
    if (ctx.kind == bmap::Context::kBrowser) {
        const bmap::BrowserState bs = bmap::browserState(ui->gp.running, prop("sys.gammaos.bindings.enabled") != "0",
                                                          env.paths.browserPadAlways);
        ui->result.browserGreyed = bs != bmap::BrowserState::kActive;
        ui->result.browserHint = bmap::browserHint(bs);
    } else {
        std::map<std::string, std::string> actions;
        std::string name;
        for (const auto& p : profiles) {
            if (p.id != ctx.emulator) continue;
            actions = bmap::profileActions(njson::serialize(p.json, false));
            name = p.name;
        }
        std::vector<bmap::HotkeyRow> rows = bmap::chordRows(actions, env, ui->pad, devkeys::functionPrompt(), devkeys::current().sharedBack, name);
        rows.insert(rows.end(), ui->result.hotkeys.begin(), ui->result.hotkeys.end());
        ui->result.hotkeys = rows;
    }
    static const char* const kSource[] = {"config", "defaults", "unknown", "not-mapped"};
    // A map not mapped has no labels to give (its rows are the drawing's, not the emulator's).
    if (ui->result.source == bmap::Source::kNotMapped) ui->result.labelsEditable = false;
    ALOGI("buttonmap: ctx=%s/%s/%s core=%s source=%s rows=%zu pad=%s game=%s", ctx.kind == bmap::Context::kBrowser ? "browser" : "game",
          ctx.emulator.c_str(), ctx.systemId.c_str(), ctx.core.c_str(), kSource[(int)ui->result.source & 3],
          ui->result.rows.size(), ui->pad.id.c_str(), ui->result.gameKey.c_str());
    // For the device check of no added cost (wiibmap53): the same log before and after the labels.
    ALOGI("buttonmap: ready in %lld ms", (long long)(android::uptimeMillis() - t0));
    ui->scene = bmart::sceneFor(ui->result, ui->pad);
    ui->scene.pal = pal;
    ui->pal = pal;
    // Not mapped: a drawing of "Name: —" chips says only what the hint says, at a third of the size
    // (owner, test 54: "unreadable"). Open on the table (the last view); Y goes to the drawing.
    ui->table = ui->result.source == bmap::Source::kNotMapped && !ui->result.drawing.empty();
    ui->view = ui->table ? ui->result.views.size() + 1 : 0;
    (void)w; (void)h;
    return true;
}

// The result as the view shown now: the main drawing (and the table), or another view's drawing and
// rows (MapResult.views).
static bmap::MapResult bmapViewResult(const NanoBmapUi* ui) {
    bmap::MapResult r = ui->result;
    if (ui->view >= 1 && ui->view <= r.views.size()) {
        const bmap::MapView& v = r.views[ui->view - 1];
        r.drawing = v.drawing;
        r.rows = v.rows;
        r.headerNotes = v.headerNotes;
    }
    return r;
}

// Y: the next view (the drawing, the other views, the table).
static void bmapNextView(NanoBmapUi* ui) {
    const size_t total = ui->result.views.size() + 2;
    ui->view = (ui->view + 1) % total;
    ui->table = ui->view == total - 1;
    ui->scene = bmart::sceneFor(bmapViewResult(ui), ui->pad);
    ui->scene.pal = ui->pal;
}

// The scene as shown now: the view (drawing or table) and the user's language.
static void bmapPrepareScene(NanoBmapUi* ui) {
    bmart::Scene& s = ui->scene;
    s.fontScale = ps3::gFontScale > 0.0f ? ps3::gFontScale : 1.0f;   // the user's Font Size
    if (ui->editing) {   // edit mode: always the table (bmapEditScene)
        s.table = true;
        return;
    }
    const bool hasDrawing = !ui->result.drawing.empty();
    s.table = ui->table || !hasDrawing;
    // sceneFor names the view Y switches to: the next of the drawing, the other views and the table.
    const size_t total = ui->result.views.size() + 2;
    const size_t next = (ui->view + 1) % total;
    const std::string nextName = next == 0 ? "Drawing" : next < total - 1 ? ui->result.views[next - 1].title : "Table";
    const bmap::NavConfig nc = bmap::navConfigFor(ui->pad);
    if (nc.toggle == bmap::Phys::kCount) return;
    const std::string lab = ui->pad.labelOf(nc.toggle) + " ";
    for (auto& f : s.footer)
        if (f.compare(0, lab.size(), lab) == 0 && f.compare(lab.size(), std::string::npos, "Close") != 0) f = lab + nextName;
}

static bmart::Scene bmapTranslated(const bmart::Scene& s) {
    bmart::Scene t = s;
    bmart::translateScene(&t, trUi);
    const char* code = nanoGetLocaleInfo(nanoGetLocale()).code;
    t.rtl = code && (!strcmp(code, "ar") || !strcmp(code, "he"));
    return t;
}

static bool bmapLayout(NanoBmapUi* ui, int w, int h) {
    bmapPrepareScene(ui);
    const bmart::Scene shown = bmapTranslated(ui->scene);
    ui->assets.cjkFace = nanocjk::menuFaceFor(nanoLocaleCode());
    ui->assets.nowMs = android::uptimeMillis();
    if (!bmart::layout(shown, ui->assets, w, h, &ui->layout)) return false;
    bmap::NavModel m = ui->layout.nav();
    const float unit = (float)std::min(w, h);
    m.slop = std::max(10.0f, unit / 60.0f);
    m.swipeMin = unit * 0.08f;
    ui->nav.setModel(m);
    ui->nav.setTouchSpace((float)w, (float)h, (float)w, (float)h);
    ui->dirty = true;
    return true;
}

static void bmapLoadAssets(NanoBmapUi* ui) {
    if (ui->catLoaded) return;
    const std::string art = firstDir({"/data/system/nano_xmb/controllers", "/system/etc/nano_xmb/controllers"}, "controllers.json");
    const std::string data = firstDir({"/data/system/nano_xmb/buttonmap", "/system/etc/nano_xmb/buttonmap"}, "retropad.json");
    if (!bmap::loadCatalogFrom(art, data, &ui->cat)) ALOGW("buttonmap: no controller catalogue in %s", art.c_str());
    ui->arcadeDir = firstDir({"/data/system/nano_xmb/buttonmap/arcade", "/system/etc/nano_xmb/buttonmap/arcade"}, "mame.tsv");
    ui->assets.artDir = art;
    ui->assets.catalog = &ui->cat;
    // Nano's own face chain (openFontFaces): the theme font, PS3 Rodin, then the script fallbacks.
    const std::string themeFont = prop("persist.gammaos.nano.font");
    for (const char* f : {themeFont.c_str(), "/data/system/nano_xmb/fonts/ps3-rodin-regular.ttf",
                          "/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf", "/system/fonts/Roboto-Regular.ttf"}) {
        if (f[0] && access(f, R_OK) == 0) { ui->assets.fontPath = f; break; }
    }
    for (const char* f : {"/system/fonts/Roboto-Regular.ttf", "/system/fonts/DroidSans.ttf", "/system/fonts/NotoSansCJK-Regular.ttc",
                          "/system/fonts/NotoNaskhArabic-Regular.ttf", "/system/fonts/NotoSansThai-Regular.ttf",
                          "/system/fonts/NotoSansHebrew-Regular.ttf"}) {
        if (ui->assets.fontPath == f || access(f, R_OK) != 0) continue;
        std::vector<std::string>& more = ui->assets.fallbackFonts;
        if (more.empty() || !nanofont::sameFile(more[0], f)) more.push_back(f);   // DroidSans is a link to Roboto
    }
    ui->catLoaded = true;
}

namespace {

std::vector<bmap::ProfileRef> profileRefs(const std::vector<nanohotkeys::Profile>& profiles) {
    std::vector<bmap::ProfileRef> refs;
    for (const auto& p : profiles) refs.push_back({p.id, p.packages});
    return refs;
}

}  // namespace

// RetroArch's history where the config the launches pass keeps it (on the card with its folder; on
// Linux beside the config, its "~/" paths through the game's HOME).
static std::string raHistoryPath(const BmapPlaces& places) {
    bmap::ReaderEnv env;
    env.stickClicks = devkeys::current().stickClicks;
    env.paths = places.paths;
    const std::string def = places.paths.raHistory.empty() ? std::string(bmap::kContentHistoryPath) : places.paths.raHistory;
    auto raw = [&](const std::string& p) { return places.paths.raRaw && !p.empty() ? places.paths.raRaw(p) : p; };
    std::string text;
    if (places.raCfg.empty() || !bmap::readAppFile(env, places.raCfg, &text)) return def;
    std::string h = raw(bmap::cfgValue(text, "content_history_path"));
    if (h.empty() || h == "default") {
        const std::string pl = raw(bmap::cfgValue(text, "playlist_directory"));
        if (pl.empty() || pl == "default") return def;
        h = pl + "/builtin/content_history.lpl";
    }
    return h;
}

// The hint of the browser controls' first use on a device that lacks a stick, with its own buttons' names.
std::string NanoMenu::browserHint(const std::string& layout) {
    browserpad::Layout l;
    if (!browserpad::parseHint(layout, &l)) return "";
    bmap::ReaderEnv env;
    env.prop = [](const std::string& k) { return prop(k); };
    env.paths = bmapPlaces(&NanoMenu::retroarchConfigFile).paths;
    bmap::Context ctx;
    ctx.kind = bmap::Context::kBrowser;
    bmap::PadModel pad = padFor(env.paths.browserPadAlways ? bmap::paddPlayerOne() : bmap::DeviceId(), gamepadState(), 1);
    pad.givenByPrint = bmap::givenByPrint(env.paths, ctx, pad);
    return bmap::browserHintText(trUi(browserpad::hint(l)), env, pad);
}

// The browser rows' platform part (CU-BROWSER). A platform that lists its browsers itself (Linux:
// the runnable browser definitions, Cog among them) gives the default browser packages and their
// names, and those browsers have no bookmarks; the firmware lists none, so gammapad's default
// (Brave, Fulguris) and their bookmark rows stay. Tabs follow Cap::BrowserTabs (the firmware: on).
static void browserInputs(bmap::ContextInputs* in) {
    nanoplat::Platform& platform = nanoplat::get();
    if (const auto browsers = platform.emulators->browsers()) {
        for (const nanoplat::BrowserApp& b : *browsers) {
            if (!in->defaultBrowserPkgs.empty()) in->defaultBrowserPkgs += ',';
            in->defaultBrowserPkgs += b.package;
            in->browserLabels[b.package] = b.label;
        }
        in->browserNoBookmarks = true;
    }
    in->browserTabs = platform.has(nanoplat::Cap::BrowserTabs);
}

// The map for what is in front of the overlay: the foreground app (button_map_overlay_plan.md §2.2).
// raw: a /storage path to the folder root reads it at (Android); plain paths are read as named.
static bmap::ContextInputs overAppInputs(const std::string& fgPkg, const BmapPlaces& places,
                                         std::string (*raw)(const std::string&)) {
    bmap::OverAppState s;
    s.fgPkg = fgPkg;
    bmap::launchStateFrom(prop, &s, readPathFile(kLaunchGameFile));
    // Linux's launcher clears launch_app at the hand-off: the launch that runs is the app Nano launched, so
    // the map shows its console and game.
    if (s.launchApp.empty()) s.launchApp = nanoseam::launchwatch::runningPackage();
    if (fgPkg == "com.retroarch.aarch64") {
        const std::string history = raHistoryPath(places);
        bmap::ReaderEnv env;
        env.stickClicks = devkeys::current().stickClicks;
        env.paths = places.paths;
        bmap::readAppFile(env, history, &s.historyJson, 8u << 20);
        struct stat st {};
        const std::string at = places.paths.plainPaths ? history : raw(history);
        // A time still to come (written before the clock was set right) says nothing of what ran last: it
        // would beat every launch from Nano, and the map and its labels would be another game's.
        if (!s.historyJson.empty() && stat(at.c_str(), &st) == 0 && st.st_mtime <= time(nullptr)) s.historyMtime = st.st_mtime;
    }
    bmap::ContextInputs in = bmap::overAppContextInputs(s);
    in.portsSystem = places.paths.portsSystem;
    return in;
}

// rowDev: the pad that pressed the Quick Menu's Button Map row (bmapOpenFromQuickMenu); nullptr for the
// chord over the game, whose pad PhoneWindowManager names in sys.gammaos.nano.bmap_dev.
void NanoMenu::bmapOpenOverApp(const bmap::DeviceId* rowDev) {
    // Font Size, which render() reads for every other text: a raise for the map alone lays it out before the
    // overlay's first frame, and the parked overlay draws none.
    refreshUserFontScale();
    if (!mBmap) mBmap = std::make_shared<NanoBmapUi>();
    NanoBmapUi* ui = mBmap.get();
    bmapLoadAssets(ui);
    ui->assets.fonts = mFonts;
    ui->assets.held = mFontFiles;
    const auto profiles = nanohotkeys::loadProfiles();
    const BmapPlaces places = bmapPlaces(&NanoMenu::retroarchConfigFile);
    bmap::ContextInputs in = overAppInputs(mOverlayPausedPkg, places, &NanoMenu::rawStoragePath);
    in.browserPkgs = prop("persist.gammaos.gamepad.browser_pkgs");
    browserInputs(&in);
    in.profiles = profileRefs(profiles);
    const bmap::Context ctx = bmap::resolveContext(in, ui->cat);
    bmap::DeviceId dev;
    if (rowDev) dev = *rowDev;
    else if (!bmap::parseDeviceId(prop("sys.gammaos.nano.bmap_dev"), &dev)) dev = bmap::DeviceId();
    // Which of the slot's members pressed: the tag last seen on its device (for the chord over the game the
    // raise read it off the queued events it dropped). On Linux the overlay opens none of padd's pads (bmapPadTag).
    int tag = 0;
    if (const int player = bmap::isSlotDevice(dev) ? bmap::slotFromDeviceName(dev.name) : bmap::paddPlayerOf(dev)) {
        int from = -1;
        for (int fd : mInputFds) {
            if (fdPlayer(fd) != player) continue;
            from = fd;
            break;
        }
        tag = bmapPadTag(&dev, from);
    }
    ui->editing = false;
    if (!bmapBuild(ui, ctx, dev, tag, profiles, places, mWidth, mHeight, themePalette(mNdsTheme, mMinimaTheme),
                   bmapLabelStore(esdeStoreMode(), esdeStoreMode() && esdeStoreReady(), esdeDataDir()))
        || !bmapLayout(ui, mWidth, mHeight)) {
        ALOGI("buttonmap: nothing to map over %s", mOverlayPausedPkg.c_str());
        ui->open = false;
        return;
    }
    ui->open = true;
    ui->overApp = true;
    ui->editClosesMap = false;
    ui->romPath = ctx.romPath;
    ui->gameTitle.clear();
    ui->startInput();
    mDisplayDirty = true;
}

// What has focus in the menus, in any theme (§2.1).
bmap::MenuFocus NanoMenu::bmapMenuFocus() {
    bmap::MenuFocus f;
    f.modal = mPs3DlgActive || mPs3OptActive || mOskActive || mBiosDlgActive || mGSearchActive || mPs3WizActive
              || mPs3TzActive || mPs3LangActive || mMpActive || mPvActive || mVidActive || mPdfActive || mEsdeInfoActive
              || mEsdeViewerActive || mEsdeMenuActive || mSetupWizardActive || mScrapeProgActive || mGpTestActive
              || mGpCalibActive || mGpCaptureActive || mCpActive || mPs3BrightSlider || mPhotoMultiActive
              || mWifiManageActive || mPspClockOn || mMenuState == MENU_WIFI || mMenuState == MENU_BT
              || mMenuState == MENU_SETTINGS
              // Add to Playlist, over a column of songs, photos or videos with no player open.
              || mMpPlChooserActive || mPvPlChooserActive || mVidPlChooserActive;
    if (f.modal || !mPs3Xmb) return f;
    auto fromSystem = [&](int sysIdx, bmap::MenuFocus::Item item) {
        if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return false;
        const XmbSystem& s = mXmbSystems[sysIdx];
        f.item = item;
        f.systemId = s.romDir;
        f.coreSo = s.coreSo;
        f.launchPkg = s.launchPkg;
        return true;
    };
    auto gameEmu = [&](int sysIdx, const std::string& rom) {
        if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size() || rom.empty()) return;
        XmbSystem s = mXmbSystems[sysIdx];
        if (!applyGameEmulator(rom, s)) return;
        f.gameEmu = true;
        f.gameCoreSo = s.isStandalone() ? std::string() : s.coreSo;
        f.gamePkg = s.launchPkg;
    };
    // The ES-DE home draws its own system and game views while no Nano level is pushed.
    if (mEsdeTheme && mPs3Stack.empty()) {
        const int id = esdeFocused();
        if (id < 0) return f;
        // Applications and Recently Played themselves have no emulator to map: no item.
        if (!mEsdeInGamelist) { fromSystem(id, bmap::MenuFocus::kSystem); return f; }
        int s = -1, g = -1;
        if (!esdeRowGame(mEsdeGameSel, &s, &g) || !fromSystem(s, bmap::MenuFocus::kGame)) return f;
        f.romPath = mXmbSystems[s].roms[g];
        gameEmu(s, f.romPath);
        return f;
    }
    if ((mNdsTheme || mMinimaTheme) && mNdsAtRoot && mPs3Stack.empty()) { f.atCategories = true; return f; }
    std::vector<Ps3Item>& items = ps3CurItems();
    const int sel = ps3CurSel();
    if (sel < 0 || sel >= (int)items.size()) return f;
    const Ps3Item& it = items[sel];
    switch (it.kind) {
        case PS3_SYSTEM:
            fromSystem(it.a, bmap::MenuFocus::kSystem);
            break;
        case PS3_ROM:
            if (fromSystem(it.a, bmap::MenuFocus::kGame) && it.b >= 0 && it.b < (int)mXmbSystems[it.a].roms.size()) {
                f.romPath = mXmbSystems[it.a].roms[it.b];
                gameEmu(it.a, f.romPath);
            }
            break;
        case PS3_RECENT:
            if (it.a >= 0 && it.a < (int)mXmbRecent.size()) {
                XmbRecentEntry re = mXmbRecent[it.a];
                recentTakeEmulator(re);   // the one it starts with now
                const int sysIdx = recentSystemIndex(re);
                f.item = bmap::MenuFocus::kRecent;
                f.systemId = sysIdx >= 0 ? mXmbSystems[sysIdx].romDir : re.romDir;
                f.coreSo = re.standalone ? std::string() : re.coreSo;
                f.launchPkg = re.standalone ? re.launchPkg : std::string();
                f.romPath = re.romPath;
            }
            break;
        case PS3_APP:
        case PS3_LAUNCH_PKG:
            f.item = bmap::MenuFocus::kApp;
            f.appPkg = it.payloadStr;
            break;
        default:
            f.item = bmap::MenuFocus::kOther;
            break;
    }
    return f;
}

// A face button from fd as the pad model names its position (nanoabxy::modelCode). Replayed keys are
// Nano's own codes already.
int NanoMenu::padModelCode(int fd, int code) const {
    return mKeyReplaying ? code : nanoabxy::modelCode(fd, code);
}

// The Switch Screen Button (persist.gammaos.hotkeys.screen) by position, as the pad sends it.
bool NanoMenu::screenChordKey(int fd, int code) {
    if (!mDualPanel) return false;
    const std::string setting = android::base::GetProperty("persist.gammaos.hotkeys.screen", "FACE_NORTH");
    if (setting == "NONE") return false;
    const int want = chordCode(setting, deviceOfFd(fd), gamepadState());
    return want > 0 && padModelCode(fd, code) == want;
}

bool NanoMenu::bmapChordKey(int fd, int code, int value) {
    if (value != 1) return false;
    const std::string setting = android::base::GetProperty(kButtonMapProp, "FACE_SOUTH");
    if (setting == "NONE") return false;
    const bmap::DeviceId dev = deviceOfFd(fd);
    const int want = chordCode(setting, dev, gamepadState());
    if (want <= 0 || padModelCode(fd, code) != want) return false;
    const bool overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;
    const bool notAnbernic = !(mAnbernicHeld && anbernicPhysicallyDown());   // a pair's chord, not Anbernic's
    if (!bmapActive() && notAnbernic && overGame) return false;   // the hotkey combo + bottom is the game's over a game
    mBmapChordPair = notAnbernic;
    mChordWaits.add({code, fd, hkcombo::kButtonMap, -1});   // it acts when the button is let go (bmapChordRun)
    return true;
}

void NanoMenu::bmapChordRun(int fd) {
    if (bmapActive()) bmapClose(true, "the chord again");
    else bmapOpenForChord(fd, 0, deviceOfFd(fd), mBmapChordPair);
}

void NanoMenu::bmapOpenForChord(int fd, int code, const bmap::DeviceId& dev, bool notAnbernic) {
    const bool overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;
    if (!mBmap) mBmap = std::make_shared<NanoBmapUi>();
    // The chord is taken whether or not there is a map: the button never also goes back or confirms.
    if (code) mBmap->swallowUp.insert(code);
    bmapOpenHere(fd, dev, notAnbernic, overGame);
}

// The map for what is in front: the game under the layer (overGame), else what has focus in the menus.
// fd: the device of the pad that asked, for which of its slot's members did (dev is its id). The chord's
// body (wiibmap53), and the Quick Menu's Button Map row where no game is behind it. false: nothing to map
// here.
bool NanoMenu::bmapOpenHere(int fd, const bmap::DeviceId& dev, bool notAnbernic, bool overGame) {
    if (!mBmap) mBmap = std::make_shared<NanoBmapUi>();
    NanoBmapUi* ui = mBmap.get();
    // One overlay at a time over a game (single53, owner decision 2026-12-16): with the Quick Menu,
    // Applications, the keyboard or a pop-up up, the map does not open over it. The chord took the press
    // (its release too, bmapChordKey); the user closes that overlay first.
    if (overGame && overlayGate(nanogate::Chord::ButtonMap) != nanogate::Verdict::Open) return true;
    bmapLoadAssets(ui);
    ui->assets.fonts = mFonts;
    ui->assets.held = mFontFiles;
    const auto profiles = nanohotkeys::loadProfiles();
    const BmapPlaces places = bmapPlaces(&NanoMenu::retroarchConfigFile);
    bmap::ContextInputs in;
    if (overGame) {
        // The layer up over a game with nothing on it (the PSP clock): the game's map, as the chord over
        // the game gives.
        in = overAppInputs(mOverlayPausedPkg, places, &NanoMenu::rawStoragePath);
    } else {
        in = bmap::menuContextInputs(bmapMenuFocus(),
                                     notAnbernic ? bmap::Trigger::kComboSouth : bmap::Trigger::kFunctionSouth);
        in.portsSystem = places.paths.portsSystem;
    }
    in.browserPkgs = prop("persist.gammaos.gamepad.browser_pkgs");
    browserInputs(&in);
    in.profiles = profileRefs(profiles);
    const bmap::Context ctx = bmap::resolveContext(in, ui->cat);
    ui->editing = false;
    ui->editClosesMap = false;
    bmap::DeviceId pad = dev;
    const int tag = bmapPadTag(&pad, fd);
    if (!bmapBuild(ui, ctx, pad, tag, profiles, places, mWidth, mHeight, themePalette(mNdsTheme, mMinimaTheme),
                   bmapLabelStore(esdeStoreMode(), esdeStoreMode() && esdeStoreReady(), esdeDataDir()))
        || !bmapLayout(ui, mWidth, mHeight)) {
        ALOGI("buttonmap: nothing to map here");
        return false;
    }
    ui->open = true;
    ui->overApp = false;
    ui->romPath = ctx.romPath;
    ui->gameTitle.clear();
    ui->startInput();
    navRelease(NavDir::None);
    mDisplayDirty = true;
    return true;
}

// Whether the Quick Menu shows its Button Map row (wiibmap53): over a game, an emulator or a browser
// the map covers (bmap::quickMenuMapRow), where Close shows. Read when the Quick Menu's rows are built.
bool NanoMenu::bmapQuickRowShown() {
    if (!quickCloseRowShown()) return false;
    bmap::ContextInputs in;
    browserInputs(&in);   // the platform's own browsers (Linux's Cog)
    return bmap::quickMenuMapRow(mRaiseFocus.game(), mRaiseFocus.pkg, profileRefs(nanohotkeys::loadProfiles()),
                                 prop("persist.gammaos.gamepad.browser_pkgs"), in.defaultBrowserPkgs);
}

// The pad that pressed a menu row that opens the map (Nano's OK on the Quick Menu or Game Options row):
// the device of the last key pressed, else the built-in pad. Not sys.gammaos.nano.bmap_dev, which
// PhoneWindowManager sets only for the chord over a game and so can name another pad, even one gone
// (wiibmap53 review): the footer and the "Your controller" column are that pad's labels. Linux: over a game
// the row's key comes on the menu feed, which is no input device to ask; it is player 1's (bmapPadTag says
// which of their pads), and so is the map with no key pressed yet.
static bmap::DeviceId bmapRowDevice(int lastKeyFd) {
    if (onMenuFeed(lastKeyFd)) return bmap::paddPlayerOne();
    return lastKeyFd >= 0 ? deviceOfFd(lastKeyFd) : bmap::DeviceId();
}

// Quick Menu > Button Map (wiibmap53), for the pad that pressed the row. One overlay at a time over a
// game (single53, owner: "If in a quick menu, you have to exit the quick menu to load the button map"):
// the row leaves the Quick Menu and the map opens over the game alone, as the chord over the game opens
// it (qs_summon=3 on the raised layer: bmapOpenOverApp, then the map's raise treatment). Closing the map
// returns to the game, not to the Quick Menu; the Anbernic button opens the Quick Menu again from there.
// The map is built before the Quick Menu goes: with nothing to map the Quick Menu stays and says so.
void NanoMenu::bmapOpenFromQuickMenu() {
    const bmap::DeviceId dev = bmapRowDevice(mLastKeyDownFd);
    const bool overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;
    if (!overGame) {   // no game behind the layer (the row shows only over one): the map in place
        if (!bmapOpenHere(mLastKeyDownFd, dev, false, false)) showXmbMessage(trDyn("Button Map"), trDyn("Nothing to map here"), 200);
        return;
    }
    if (bmapActive()) return;
    bmapOpenOverApp(&dev);
    if (!bmapActive()) {
        showXmbMessage(trDyn("Button Map"), trDyn("Nothing to map here"), 200);
        return;
    }
    // A direction held on the Quick Menu stops repeating there (its release goes to the map), as the other
    // menu rows that open the map do.
    navRelease(NavDir::None);
    // The Quick Menu is gone: the map is drawn alone over the game (bmapOverAppOnly), the Anbernic
    // button's return point is dropped, and the map's raise decides the pad and the suspend as a raise
    // for it does (in Dual Screen the touch-only Quick Menu's game gives the pad to the map, unpaused).
    mQsReturn = QsReturn();
    mAppsSummoned = false;
    mPspClockRaisedOverlay = false;
    ALOGI("buttonmap: opened from the Quick Menu's row: the Quick Menu closed, the map alone over the game");
    overlayMenuRaised(overlaypause::RaiseKind::ButtonMap);
}

// Game Options > Button Labels (wiibmap53): the map of that game, straight in edit mode; leaving edit
// mode closes it, back to Game Options.
void NanoMenu::bmapOpenGameLabels(int sysIdx, const std::string& romPath) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size() || romPath.empty()) return;
    if (!mBmap) mBmap = std::make_shared<NanoBmapUi>();
    NanoBmapUi* ui = mBmap.get();
    bmapLoadAssets(ui);
    ui->assets.fonts = mFonts;
    ui->assets.held = mFontFiles;
    bmap::MenuFocus f;
    const XmbSystem& sys = mXmbSystems[sysIdx];
    f.item = bmap::MenuFocus::kGame;
    f.systemId = sys.romDir;
    f.coreSo = sys.coreSo;
    f.launchPkg = sys.launchPkg;
    f.romPath = romPath;
    XmbSystem s = sys;
    if (applyGameEmulator(romPath, s)) {
        f.gameEmu = true;
        f.gameCoreSo = s.isStandalone() ? std::string() : s.coreSo;
        f.gamePkg = s.launchPkg;
    }
    const auto profiles = nanohotkeys::loadProfiles();
    const BmapPlaces places = bmapPlaces(&NanoMenu::retroarchConfigFile);
    bmap::ContextInputs in = bmap::menuContextInputs(f, bmap::Trigger::kFunctionSouth);
    in.portsSystem = places.paths.portsSystem;
    in.browserPkgs = prop("persist.gammaos.gamepad.browser_pkgs");
    browserInputs(&in);
    in.profiles = profileRefs(profiles);
    const bmap::Context ctx = bmap::resolveContext(in, ui->cat);
    bmap::DeviceId dev = bmapRowDevice(mLastKeyDownFd);   // the pad that pressed Game Options' row
    const int tag = bmapPadTag(&dev, mLastKeyDownFd);
    ui->editing = false;
    if (!bmapBuild(ui, ctx, dev, tag, profiles, places, mWidth, mHeight, themePalette(mNdsTheme, mMinimaTheme),
                   bmapLabelStore(esdeStoreMode(), esdeStoreMode() && esdeStoreReady(), esdeDataDir()))
        || !bmapLayout(ui, mWidth, mHeight)) {
        showXmbMessage(trDyn("Button Labels"), trDyn("Nothing to map here"), 200);
        return;
    }
    ui->open = true;
    ui->overApp = false;
    ui->romPath = romPath;
    ui->gameTitle = bmapGameTitle(romPath);
    ui->startInput();
    navRelease(NavDir::None);
    if (!ui->result.labelsEditable) {   // not known, or the card is out: the map says why
        ui->scene.hint = ui->result.labelsWhyNot;
        bmapLayout(ui, mWidth, mHeight);
        mDisplayDirty = true;
        return;
    }
    bmapEditBegin();
    ui->editClosesMap = true;
    mDisplayDirty = true;
}

void NanoMenu::bmapClose(bool resumeApp, const char* why) {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    // Which key closed it, and whether it was over the game alone (diagnostics: the game's sound after the
    // map, build 52 PPSSPP). Once per close.
    ALOGI("buttonmap: closed by %s (last key %s %d, %lld ms ago)%s", why ? why : "?",
          overlaypause::closeKeyName(mLastKeyDownCode), mLastKeyDownCode,
          (long long)(android::uptimeMillis() - mLastKeyDownMs), ui->overApp ? ", over the game alone" : "");
    // Edit mode ends with the map (wiibmap53); its keyboard closes without saving what was typed (Back
    // held 3 s and the overlay hiding come here too: nothing traps). At once, not by closeOsk's fade:
    // with the overlay hidden (or the map closed over the game alone) nothing renders to finish a fade,
    // and closeOsk with the accent popup open only closes the popup (overlayCancelAppOsk's teardown).
    if (ui->editOsk && mOskActive) bmapEditKeyboardDrop();
    ui->editOsk = false;
    ui->editing = false;
    ui->editor.close();
    ui->editHint.clear();
    ui->open = false;
    ui->nav.touchCancel();
    if (ui->tex) { glDeleteTextures(1, &ui->tex); ui->tex = 0; }
    ui->rgba.clear();
    ui->rgba.shrink_to_fit();
    if (mAnbernicHeld) ui->swallowUp.insert(KEY_F10);
    mDisplayDirty = true;
    // Over an app the map was all the overlay showed: the app takes its input back.
    if (resumeApp && ui->overApp && mOverlayMode && mOverlayShown && !mOverlayWallpaper) {
        ui->overApp = false;
        overlayResume();
    }
    ui->overApp = false;
}

// ---- edit mode (wiibmap53): the labels of the view shown, in its table ----

namespace {

std::string fileTitle(const std::string& romPath) {
    std::string b = romPath.substr(romPath.find_last_of('/') == std::string::npos ? 0 : romPath.find_last_of('/') + 1);
    const size_t dot = b.find_last_of('.');
    if (dot != std::string::npos && dot > 0) b.resize(dot);
    return b;
}

}  // namespace

// The edit mode's scene: the view's table with the "In game" column, the selected row and the box.
static void bmapEditScene(NanoBmapUi* ui) {
    bmart::Scene s = bmart::sceneFor(bmapViewResult(ui), ui->pad);
    s.pal = ui->pal;
    s.table = true;
    s.editing = true;
    s.title = "Button labels";
    s.subtitle = bmart::chipLabel(ui->gameTitle, 120);   // a list's name can be of any length
    s.badge = "For this game only";
    // The view's notes stay (wiibmap53 review): "In-game actions are for Thimsy's layout for this game"
    // explains a column of no defaults exactly here.
    s.hint = ui->editHint;
    s.hotkeys.clear();   // only the controls have labels
    s.footer.clear();
    const bmap::NavConfig nc = bmap::navNamesFor(ui->pad);
    if (nc.ok != bmap::Phys::kCount) s.footer.push_back(ui->pad.labelOf(nc.ok) + " Edit");
    if (nc.edit != bmap::Phys::kCount) s.footer.push_back(ui->pad.labelOf(nc.edit) + " Reset");
    if (ui->pad.has(bmap::Phys::Select)) s.footer.push_back(ui->pad.labelOf(bmap::Phys::Select) + " Reset all");
    if (nc.back != bmap::Phys::kCount) s.footer.push_back(ui->pad.labelOf(nc.back) + " Done");
    s.selRow = ui->editor.row();
    s.confirm = ui->editor.confirmOpen();
    s.confirmYes = ui->editor.confirmOnYes();
    ui->scene = s;
}

static std::vector<std::string> bmapEditControls(const NanoBmapUi* ui) {
    std::vector<std::string> c;
    for (const auto& r : ui->scene.rows) c.push_back(r.control);
    return c;
}

// The selected row in view, after the layout (a row's item at the body's top or bottom edge).
static void bmapEditShow(NanoBmapUi* ui, int w, int h) {
    ui->scene.selRow = ui->editor.row();
    ui->scene.confirm = ui->editor.confirmOpen();
    ui->scene.confirmYes = ui->editor.confirmOnYes();
    ui->scene.hint = ui->editHint;
    bmapLayout(ui, w, h);
    const int sel = ui->editor.row();
    if (sel < 0 || sel >= (int)ui->layout.rowItem.size()) return;
    const int item = ui->layout.rowItem[sel];
    if (item < 0 || item >= (int)ui->layout.items.size()) return;
    const bmart::Item& it = ui->layout.items[item];
    const float top = ui->nav.scroll(), viewH = (float)ui->layout.body.h;
    // The header row stays in view with the first row.
    if (item <= 1) ui->nav.scrollTo(0);
    else if (it.y < top) ui->nav.scrollTo((float)it.y);
    else if (it.y + it.h > top + viewH) ui->nav.scrollTo((float)(it.y + it.h) - viewH);
    ui->editor.setPageRows(std::max(1, ui->layout.body.h / std::max(1, ui->layout.rowH)));
    ui->dirty = true;
}

bool NanoMenu::bmapEditKeyboardOpen() const {
    return mBmap && mBmap->open && mBmap->editOsk && mOskActive;
}

// The edit mode's keyboard gone now, nothing submitted: no fade left to run, no popup, no callback, no
// text left for the next keyboard (overlayCancelAppOsk's teardown, without its app reply).
void NanoMenu::bmapEditKeyboardDrop() {
    if (mOsk.im) { mOsk.im->reset(); mOsk.candidates.clear(); }
    mOsk.miniOpen = false;
    mOskActive = false; mOsk.closing = false; mOsk.anim = 0.0f;
    mOskPasswordMode = false; mOskPlaintext = false;
    mOskPasswordPrompt.clear(); mOskPasswordCallback = nullptr;
    nanoosk::wipe(mOskQuery); mOsk.caret = 0;
    if (mBmap) mBmap->editOsk = false;
}

// The game's title as Nano's lists show it (wiibmap53 review): the user's name for it, else the list's
// display name (scraped or ES-DE's), else the file's name. For the edit mode's subtitle and the labels
// file's "title" (for people only). Once per edit-mode entry, never per frame.
std::string NanoMenu::bmapGameTitle(const std::string& romPath) {
    if (romPath.empty()) return std::string();
    if (const std::string* t = romNameOverrideFor(romPath)) return *t;
    for (const auto& sys : mXmbSystems)
        for (size_t i = 0; i < sys.roms.size() && i < sys.displayNames.size(); i++)
            if (sys.roms[i] == romPath && !sys.displayNames[i].empty()) return sys.displayNames[i];
    return fileTitle(romPath);
}

// North in the map: edit mode for the view shown, or (the game not known, the card out) why not.
void NanoMenu::bmapEditBegin() {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    if (!ui->result.labelsEditable) {
        if (!ui->result.labelsWhyNot.empty()) {
            ui->scene.hint = ui->result.labelsWhyNot;
            bmapLayout(ui, mWidth, mHeight);
        }
        return;
    }
    if (ui->gameTitle.empty()) {
        const std::string& rom = !ui->romPath.empty() ? ui->romPath : ui->ctx.romPath;
        ui->gameTitle = !rom.empty() ? bmapGameTitle(rom) : ui->result.consoleName;
    }
    ui->savedView = ui->view;
    ui->savedTable = ui->table;
    ui->editView = ui->view < ui->result.views.size() + 1 ? ui->view : 0;   // the table of the main view
    ui->view = ui->editView;
    ui->editing = true;
    ui->editHint.clear();
    // A labels file that won't read (or is a newer Thimsy's) is said at once, not after typing a label
    // (wiibmap53 review); an empty one is no file and is fine.
    {
        bmap::labels::LabelMap m;
        const bmap::labels::Status st = ui->labelsPath.empty() ? bmap::labels::Status::kOk
                                                               : bmap::labels::readLabels(ui->labelsPath, ui->result.gameKey, &m);
        if (st == bmap::labels::Status::kDamaged || st == bmap::labels::Status::kNewer)
            ui->editHint = bmap::labels::statusText(st);
    }
    bmapEditScene(ui);
    ui->editor.open(bmapEditControls(ui));
    ui->nav.scrollTo(0);
    bmapEditShow(ui, mWidth, mHeight);
    mDisplayDirty = true;
}

// Back in edit mode: the map as it was (with the new labels), or, opened from Game Options, closed.
void NanoMenu::bmapEditEnd(bool closeMap) {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    if (closeMap || ui->editClosesMap) {
        bmapClose(true, "Done in the labels");
        return;
    }
    ui->editing = false;
    ui->editor.close();
    ui->editHint.clear();
    ui->view = ui->savedView;
    ui->table = ui->savedTable;
    ui->scene = bmart::sceneFor(bmapViewResult(ui), ui->pad);
    ui->scene.pal = ui->pal;
    bmapLayout(ui, mWidth, mHeight);
    ui->nav.scrollTo(0);
    mDisplayDirty = true;
}

// The map built again after a change, the same view in edit mode, the selection on the same control.
void NanoMenu::bmapEditRebuild() {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    const size_t view = ui->editView, savedView = ui->savedView;
    const bool savedTable = ui->savedTable, closes = ui->editClosesMap;
    const bool overApp = ui->overApp;
    const float scroll = ui->nav.scroll();
    const auto profiles = nanohotkeys::loadProfiles();
    if (!bmapBuild(ui, ui->ctx, ui->dev, ui->devTag, profiles, bmapPlaces(&NanoMenu::retroarchConfigFile), mWidth, mHeight, ui->pal,
                   bmapLabelStore(esdeStoreMode(), esdeStoreMode() && esdeStoreReady(), esdeDataDir())))
        return;
    ui->overApp = overApp;
    ui->editClosesMap = closes;
    ui->savedView = savedView < ui->result.views.size() + 2 ? savedView : 0;   // the table is the last
    ui->savedTable = savedTable;
    ui->view = ui->editView = view <= ui->result.views.size() ? view : 0;
    ui->editing = true;
    bmapEditScene(ui);
    ui->editor.rebuild(bmapEditControls(ui));
    ui->nav.scrollTo(scroll);
    bmapEditShow(ui, mWidth, mHeight);
    mDisplayDirty = true;
}

// Whether a label may be saved now, to the file the map was built from: the card can have gone, or another
// one's library come in, since edit mode opened. Not so: why, and that library's own labels are shown.
bool NanoMenu::bmapEditStoreReady() {
    NanoBmapUi* ui = mBmap.get();
    const BmapLabelStore now = bmapLabelStore(esdeStoreMode(), esdeStoreMode() && esdeStoreReady(), esdeDataDir());
    if (now.writable && now.path == ui->labelsPath) return true;
    ALOGW("buttonmap: labels not saved: %s", now.writable ? "another library is in" : "the card is out");
    ui->editHint = now.writable ? bmap::labels::statusText(bmap::labels::Status::kIoError) : now.whyNot;
    if (now.writable) bmapEditRebuild();
    else bmapEditShow(ui, mWidth, mHeight);
    mDisplayDirty = true;
    return false;
}

// A labels::Editor command.
void NanoMenu::bmapEditCommand(int c) {
    using Cmd = bmap::labels::Editor::Cmd;
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    const Cmd cmd = (Cmd)c;
    // The Reset all box coming or going, or the keyboard: a direction held for the rows ends here, or its
    // repeat would move the box to Yes, or the rows behind the keyboard.
    if (cmd == Cmd::kEdit || ui->editor.confirmOpen() != ui->scene.confirm) ui->input.drop();
    const int sel = ui->editor.row();
    const bool haveRow = sel >= 0 && sel < (int)ui->scene.rows.size();
    auto save = [&](const bmap::labels::Edit& e) {
        if (!bmapEditStoreReady()) return;
        const bmap::labels::Status st = ui->labelsPath.empty() ? bmap::labels::Status::kIoError
                                                               : bmap::labels::writeEdit(ui->labelsPath, e);
        if (st != bmap::labels::Status::kOk) {
            ui->editHint = bmap::labels::statusText(st);
            ALOGW("buttonmap: labels not saved (%s): %s", e.game.c_str(), ui->editHint.c_str());
            bmapEditShow(ui, mWidth, mHeight);
            return;
        }
        ui->editHint.clear();
        if (esdeStoreMode()) esdeNoteWrite(ui->labelsPath);
        bmapEditRebuild();
    };
    auto edit = [&]() {
        bmap::labels::Edit e;
        e.game = ui->result.gameKey;
        e.title = ui->gameTitle;
        e.rom = ui->ctx.romPath;
        e.now = (int64_t)time(nullptr);
        return e;
    };
    // The user's labels now (read at the key press, never per frame): what a row's edit must clear.
    auto userLabels = [&]() {
        bmap::labels::LabelMap m;
        if (!ui->labelsPath.empty()) bmap::labels::readLabels(ui->labelsPath, ui->result.gameKey, &m, ui->ctx.romPath);
        return m;
    };
    switch (cmd) {
        case Cmd::kNone: return;
        case Cmd::kMoved: bmapEditShow(ui, mWidth, mHeight); break;
        case Cmd::kLeave: bmapEditEnd(false); break;
        case Cmd::kResetOne: {
            if (!haveRow || ui->scene.rows[sel].control.empty()) return;
            const bmart::SceneRow& r = ui->scene.rows[sel];
            bmap::labels::Edit e = edit();
            e.control = r.control;
            // Also what would still show over Thimsy's label: a folded row's directions, the group the
            // label came from (a "Swing" label on the split "Swing forward" row), the aliases.
            e.alsoRemove = bmap::labels::clearFor(userLabels(), r.control, r.aliases, true);
            save(e);
            break;
        }
        case Cmd::kResetAll: {
            bmap::labels::Edit e = edit();
            e.resetGame = true;
            save(e);
            break;
        }
        case Cmd::kEdit: {
            if (!haveRow || ui->scene.rows[sel].control.empty()) return;
            const bmart::SceneRow& r = ui->scene.rows[sel];
            ui->editControl = r.control;
            ui->editAliases = r.aliases;
            // Both as a typed label is kept (spaces, length): the submit compares the text with them.
            ui->editDefault = bmap::labels::cleanLabel(r.labelDefault);
            // Thimsy's label as the table shows it (an arcade name in the user's language): the keyboard
            // starts with what is shown, and that text typed back is still the default.
            ui->editDefaultShown = r.labelTranslatable ? bmap::labels::cleanLabel(bmap::translate(r.labelDefault, trUi)) : ui->editDefault;
            ui->editGroupLabel = bmap::labels::userLabelFromGroup(userLabels(), r.control, r.aliases);
            const std::string what = bmap::translate(r.console, trUi) + " (" + bmap::translate(r.keys, trUi) + ")";
            std::string prompt = trDyn("Label for %s");
            const size_t at = prompt.find("%s");
            if (at != std::string::npos) prompt.replace(at, 2, what);
            else prompt += " " + what;
            const std::string cur = !r.labelUser && r.labelTranslatable ? ui->editDefaultShown : r.label;
            openOskForPassword(prompt, [this](const std::string& typed) { bmapEditSubmit(typed); });
            mOskPasswordMode = false; mOskPlaintext = true;   // plain text, not masked
            mOskQuery = cur; mOsk.caret = (int)mOskQuery.size();   // prefill AFTER open (which clears it)
            ui->editOsk = true;
            break;
        }
    }
    mDisplayDirty = true;
}

// The keyboard's text for the row: Thimsy's label or nothing removes the user's.
void NanoMenu::bmapEditSubmit(const std::string& typed) {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    ui->editOsk = false;
    navRelease(NavDir::None);   // a direction held on the keyboard: its release is the map's now
    if (!ui->editing || ui->editControl.empty()) return;
    if (!bmapEditStoreReady()) return;
    std::string text = bmap::labels::cleanLabel(typed);
    // Thimsy's own text (as stored or as shown) is the default: no user label, unless a user label of
    // the row's group would then show instead of it (the typed text is kept as the row's own).
    if (!ui->editGroupLabel && (text == ui->editDefault || text == ui->editDefaultShown)) text.clear();
    bmap::labels::LabelMap user;
    if (!ui->labelsPath.empty()) bmap::labels::readLabels(ui->labelsPath, ui->result.gameKey, &user, ui->ctx.romPath);
    bmap::labels::Edit e;
    e.game = ui->result.gameKey;
    e.control = ui->editControl;
    e.text = text;
    // A folded row's text is the whole group's: its directions' own labels go (else they still show).
    e.alsoRemove = bmap::labels::clearFor(user, ui->editControl, ui->editAliases, text.empty());
    e.title = ui->gameTitle;
    e.rom = ui->ctx.romPath;
    e.now = (int64_t)time(nullptr);
    const bmap::labels::Status st = ui->labelsPath.empty() ? bmap::labels::Status::kIoError
                                                           : bmap::labels::writeEdit(ui->labelsPath, e);
    if (st != bmap::labels::Status::kOk) {
        ui->editHint = bmap::labels::statusText(st);
        ALOGW("buttonmap: label not saved (%s %s): %s", e.game.c_str(), e.control.c_str(), ui->editHint.c_str());
        bmapEditShow(ui, mWidth, mHeight);
        mDisplayDirty = true;
        return;
    }
    ui->editHint.clear();
    if (esdeStoreMode()) esdeNoteWrite(ui->labelsPath);
    bmapEditRebuild();
}

// The pad's moves in edit mode (NavInput's, with its repeat): up, down, a page, left and right in the box.
void NanoMenu::bmapEditNav(int a) {
    using K = bmap::labels::Editor::Key;
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    K k = K::Up;
    switch ((bmap::NavAction)a) {
        case bmap::NavAction::kLineUp: k = K::Up; break;
        case bmap::NavAction::kLineDown: k = K::Down; break;
        case bmap::NavAction::kPageUp: k = K::PageUp; break;
        case bmap::NavAction::kPageDown: k = K::PageDown; break;
        case bmap::NavAction::kPrevSection: k = K::Left; break;
        case bmap::NavAction::kNextSection: k = K::Right; break;
        default: return;
    }
    bmapEditCommand((int)ui->editor.key(k));
}

namespace {

bool isTouchCode(int type, int code) {
    return (type == EV_KEY && (code == BTN_TOUCH || code == BTN_TOOL_FINGER || code == BTN_TOOL_DOUBLETAP))
           || (type == EV_ABS && code >= ABS_MT_SLOT && code <= ABS_MT_TOOL_Y) || type == EV_SYN;
}

// A device whose ABS_X / ABS_Y is a stick: a touchscreen or touchpad also sends them, as the
// finger's position on its own scale, which read as a stick would scroll on and on. So do a pad's motion
// sensors: gravity on a pad held on its side.
bool isStickDevice(int fd) {
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && ((keys[BTN_TOUCH / kBits] >> (BTN_TOUCH % kBits)) & 1UL))
        return false;
    unsigned long props[(INPUT_PROP_CNT + kBits - 1) / kBits] = {};
    if (ioctl(fd, EVIOCGPROP(sizeof(props)), props) >= 0) {
        auto has = [&](int b) { return ((props[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        if (has(INPUT_PROP_DIRECT) || has(INPUT_PROP_POINTER) || has(INPUT_PROP_ACCELEROMETER)) return false;
    }
    return true;
}

}  // namespace

// Events from a pad lost (inputEventsLost: it went, or the kernel dropped some): the release of what it
// held may be among them, and the next device may get its number.
void NanoMenu::bmapInputLost(int fd) {
    if (!mBmap) return;
    NanoBmapUi* ui = mBmap.get();
    for (auto it = ui->fdPads.begin(); it != ui->fdPads.end();) it = it->first.first == fd ? ui->fdPads.erase(it) : std::next(it);
    ui->absRange.erase(std::make_pair(fd, (int)ABS_X));
    ui->absRange.erase(std::make_pair(fd, (int)ABS_Y));
    ui->sticks.erase(fd);
    if (ui->holdFd != fd) return;
    ui->input.drop();
    ui->holdFd = -1;
}

bool NanoMenu::bmapKey(int fd, int type, int code, int value) {
    if (!mBmap) return false;
    NanoBmapUi* ui = mBmap.get();
    if (!ui->open) {
        if (type == EV_KEY && value == 1) ui->swallowUp.erase(code);   // pressed again: the release waited for was lost
        if (type == EV_KEY && value == 0 && ui->swallowUp.erase(code)) return true;
        if (type == EV_KEY && value == 2 && ui->swallowUp.count(code)) return true;
        return false;
    }
    if (isTouchCode(type, code)) return false;
    // A touch-only menu over a game in Dual Screen (the map opened from Nano's menus there, as Game
    // Options > Button Labels): the pad is the game's, so the map and its editor leave it to the pad gate
    // after this, as a pop-up does; touch drives them. The map raised over the game alone keeps the pad,
    // and a press with the Anbernic button held is still a chord (player 1's: fdHotkeys).
    if (mDualTouchOnly && !ui->overApp && !mKeyReplayTouch && overlaypause::isPadEvent(type, code)
        && !(mAnbernicHeld && fdHotkeys(fd))) {
        // A direction taken with the Anbernic button held, which was let go first, ends here: its release
        // is the game's, so nothing else would stop it repeating (review54).
        ui->input = bmap::NavInput(bmap::NavConfig());
        ui->sticks.clear();
        return false;
    }
    // The editor's keyboard is up (wiibmap53): its keys are the keyboard's (Back its backspace), but not
    // the release of the button that opened it.
    if (ui->editOsk && mOskActive) {
        if (type == EV_KEY && value == 0 && ui->swallowUp.erase(code)) return true;
        // The function button stays the map's (wiibmap53 review): its release must not raise the Quick
        // Menu under the map and the keyboard. Its chords too (Anbernic + Start / Select / the Button Map
        // Button): the chord closes the keyboard and the map, as it closes the map; the rest do nothing.
        if (type == EV_KEY && (code == KEY_F10 || code == BTN_MODE)) return true;
        if (type == EV_KEY && value != 0 && mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown()) {
            if (value != 1) return true;
            const std::string setting = android::base::GetProperty(kButtonMapProp, "FACE_SOUTH");
            if (setting != "NONE" && padModelCode(fd, code) == chordCode(setting, deviceOfFd(fd), ui->gp))
                mChordWaits.add({code, fd, hkcombo::kButtonMap, -1});   // closed as it is let go (bmapChordRun)
            else
                ui->swallowUp.insert(code);
            return true;
        }
        return false;
    }
    if (type == EV_KEY && value == 0) {
        ui->swallowUp.erase(code);   // released while open: nothing left to drop
        // Start + Select or the hotkey combo + the bottom button opened it, or Back was held for a
        // chord: their releases end here, so the held state they set must not outlive the map.
        if (hkcombo::indexOfLinux(code) >= 0) mPairHeld[hkcombo::indexOfLinux(code)] = false;
        else if (code == KEY_BACK) mBackHeld = false;
    }
    if (type == EV_KEY && (code == KEY_POWER || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN)) return false;
    if (type == EV_KEY && (code == BTN_LEFT || code == BTN_MIDDLE)) return false;   // the mouse: a tap at the cursor
    if (type == EV_REL) {
        if (code == REL_WHEEL && value != 0) {
            if (value > 0 ? ui->nav.lineUp() : ui->nav.lineDown()) ui->dirty = true;
            mDisplayDirty = true;
            return true;
        }
        return false;   // the pointer moves as usual
    }
    const int64_t now = android::uptimeMillis();
    auto act = [&](bmap::NavAction a) {
        if (a == bmap::NavAction::kNone) return;
        ui->holdFd = fd;
        mDisplayDirty = true;
        mLastInputMs = now;
        if (ui->editing) {   // edit mode: the moves go to the editor (bmapEditNav)
            bmapEditNav((int)a);
            return;
        }
        if (a == bmap::NavAction::kClose) {
            bmapClose(true, "a pad button");
            return;
        }
        if (a == bmap::NavAction::kToggleView) {
            if (!ui->result.drawing.empty()) {
                bmapNextView(ui);
                bmapLayout(ui, mWidth, mHeight);
                ui->nav.scrollTo(0);
            }
            return;
        }
        if (ui->nav.apply(a)) ui->dirty = true;
    };
    const std::pair<int, int> from(fd, nanoabxy::sourceTag(fd, type == EV_KEY ? code : 0));
    auto it = ui->fdPads.find(from);
    if (it == ui->fdPads.end()) it = ui->fdPads.emplace(from, padFor(deviceOfFd(fd), ui->gp, from.second)).first;
    const bmap::PadModel& pad = it->second;
    if (type == EV_KEY) {
        mDisplayDirty = true;
        mLastInputMs = now;
        if (value == 2) return true;
        const bool down = value != 0;
        if (code == KEY_F10 || code == BTN_MODE) return true;
        if (down && (code == KEY_BACK || code == KEY_ESC || code == BTN_RIGHT)) {
            ui->swallowUp.insert(code);
            if (ui->editing) {   // one level a press: the box, edit mode, then the map
                bmapEditCommand((int)ui->editor.key(bmap::labels::Editor::Key::Back));
                return true;
            }
            bmapClose(true, code == KEY_BACK ? "Back (down)" : code == KEY_ESC ? "Esc (down)" : "mouse right");
            return true;
        }
        if (code == KEY_PAGEUP || code == KEY_PAGEDOWN) {
            if (down) act(code == KEY_PAGEUP ? bmap::NavAction::kPageUp : bmap::NavAction::kPageDown);
            return true;
        }
        bmap::Phys p = bmap::Phys::kCount;
        switch (code) {
            case KEY_UP: case BTN_DPAD_UP: p = bmap::Phys::DUp; break;
            case KEY_DOWN: case BTN_DPAD_DOWN: p = bmap::Phys::DDown; break;
            case KEY_LEFT: case BTN_DPAD_LEFT: p = bmap::Phys::DLeft; break;
            case KEY_RIGHT: case BTN_DPAD_RIGHT: p = bmap::Phys::DRight; break;
            default: {
                // Nano's code, not the position: Close and Table follow Nano's Back and Y (navConfigFor).
                const std::vector<bmap::Phys> ps = pad.physFor(bmap::Input::evKey(code));
                if (!ps.empty()) p = ps[0];
            }
        }
        // The chord again closes, as B and Start do, when its button is let go (bmapChordRun).
        if (down && mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown()) {
            const std::string setting = android::base::GetProperty(kButtonMapProp, "FACE_SOUTH");
            if (padModelCode(fd, code) == chordCode(setting, deviceOfFd(fd), ui->gp)) {
                mChordWaits.add({code, fd, hkcombo::kButtonMap, -1});
                return true;
            }
        }
        if (p == bmap::Phys::kCount) return true;
        const bmap::NavConfig nc = bmap::navConfigFor(pad);
        // Edit mode (wiibmap53), by position through the pad that sent the key: OK edits the row, North
        // resets it, Select resets all (asks first), Back leaves; the moves below go to the editor.
        if (ui->editing) {
            using K = bmap::labels::Editor::Key;
            K k = K::Up;
            bool have = true;
            if (p == nc.back) k = K::Back;
            else if (p == nc.ok) k = K::Ok;
            else if (p == nc.edit) k = K::North;
            else if (p == bmap::Phys::Select) k = K::Select;
            else have = false;
            if (have) {
                if (down) {
                    ui->swallowUp.insert(code);   // its release must not reach the keyboard or the menu
                    bmapEditCommand((int)ui->editor.key(k));
                }
                return true;
            }
            if (p == bmap::Phys::Start || p == nc.toggle) return true;
            act(ui->input.button(p, down, now));
            return true;
        }
        // North: edit the labels (wiibmap53); with the function button held it is a chord, not this.
        if (down && p == nc.edit && !(mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown())) {
            bmapEditBegin();
            return true;
        }
        // Back and Start are the pad's own (navConfigFor reads them off the pad that sent this).
        bmap::NavInput probe(nc);
        const bmap::NavAction a = down ? probe.button(p, true, now) : bmap::NavAction::kNone;
        if (a == bmap::NavAction::kClose || a == bmap::NavAction::kToggleView) {
            act(a);
            if (a == bmap::NavAction::kClose) ui->swallowUp.insert(code);
            return true;
        }
        act(ui->input.button(p, down, now));
        return true;
    }
    if (type == EV_ABS) {
        if (code == ABS_HAT0X || code == ABS_HAT0Y) {
            const bool x = code == ABS_HAT0X;
            const bmap::Phys neg = x ? bmap::Phys::DLeft : bmap::Phys::DUp, pos = x ? bmap::Phys::DRight : bmap::Phys::DDown;
            if (value == 0) {
                ui->input.button(neg, false, now);
                ui->input.button(pos, false, now);
            } else {
                act(ui->input.button(value < 0 ? neg : pos, true, now));
            }
            return true;
        }
        if (code == ABS_X || code == ABS_Y) {
            auto key = std::make_pair(fd, code);
            auto r = ui->absRange.find(key);
            if (r == ui->absRange.end()) {
                struct input_absinfo a {};
                std::pair<int, int> range(-32768, 32767);
                if (!isStickDevice(fd)) range = {0, 0};
                else if (ioctl(fd, EVIOCGABS(code), &a) == 0 && a.maximum > a.minimum) range = {a.minimum, a.maximum};
                r = ui->absRange.emplace(key, range).first;
            }
            if (r->second.second <= r->second.first) return true;   // a touchscreen's or touchpad's pointer
            const float lo = (float)r->second.first, hi = (float)r->second.second;
            const float v = std::max(-1.0f, std::min(1.0f, ((float)value - lo) / (hi - lo) * 2.0f - 1.0f));
            std::pair<float, float>& at = ui->sticks[fd];
            (code == ABS_X ? at.first : at.second) = v;
            if (ui->stickFd != fd) {
                // Another pad's stick at rest does not end this one's hold.
                if (std::max(fabsf(at.first), fabsf(at.second)) < bmap::NavConfig().deadzone) return true;
                ui->input.stick(0, 0, now);
                ui->stickFd = fd;
            }
            act(ui->input.stick(at.first, at.second, now));
            return true;
        }
        return true;
    }
    return true;
}

void NanoMenu::bmapTouchFrame() {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    if (mTouchMulti) { ui->nav.touchCancel(); mTouchWasDown = mTouchDown; return; }
    float px, py;
    if (!touchMapRaw(mTouchRawX, mTouchRawY, px, py)) { mTouchWasDown = mTouchDown; return; }
    const bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;
    mTouchWasDown = mTouchDown;
    const int64_t now = android::uptimeMillis();
    ui->nav.pointers(1);
    if (downEdge) {
        ui->nav.touchDown(px, py, now);
    } else if (down) {
        ui->nav.touchMove(px, py, now);
        ui->dirty = true;
    } else if (upEdge) {
        ui->nav.touchMove(px, py, now);
        const bmap::NavAction a = ui->nav.touchUp(now);
        float tx = 0, ty = 0;
        if (ui->editing) {   // edit mode (wiibmap53): a tap selects a row, a tap on the selected row edits it
            using K = bmap::labels::Editor::Key;
            const bool tapped = ui->nav.tapped(&tx, &ty);
            // A tap on the footer (its keys' row, "Done" among them) or outside the map leaves edit mode, as
            // Back does: on a touch-only screen over a game the pad is the game's, and touch must always find
            // the way out (review54; the panel fills a square screen but for a thin edge).
            if (a == bmap::NavAction::kClose && !ui->editor.confirmOpen()) {
                bmapEditCommand((int)ui->editor.key(K::Back));
            } else if (tapped) {
                const bmart::Layout& L = ui->layout;
                auto in = [&](const bmart::Rect& r) { return tx >= r.x && ty >= r.y && tx < r.r() && ty < r.b(); };
                if (ui->editor.confirmOpen()) {
                    if (in(L.yesBox)) {
                        if (!ui->editor.confirmOnYes()) ui->editor.key(K::Right);
                        bmapEditCommand((int)ui->editor.key(K::Ok));
                    } else if (in(L.noBox) || !in(L.confirmBox)) {
                        bmapEditCommand((int)ui->editor.key(K::Back));
                    }
                } else if (in(L.footer)) {
                    bmapEditCommand((int)ui->editor.key(K::Back));
                } else if (in(L.body)) {
                    const float cy = ty - L.body.y + ui->nav.scroll();
                    int row = -1;
                    for (size_t i = 0; i < L.rowItem.size() && row < 0; i++) {
                        const int item = L.rowItem[i];
                        if (item >= 0 && item < (int)L.items.size() && cy >= L.items[item].y &&
                            cy < L.items[item].y + L.items[item].h)
                            row = (int)i;
                    }
                    bmapEditCommand((int)ui->editor.tap(row));
                }
            }
            ui->dirty = true;
            mLastInputMs = now;
            mDisplayDirty = true;
            return;
        }
        if (a == bmap::NavAction::kClose) {
            bmapClose(true, "touch");
            return;
        }
        ui->dirty = true;
    } else {
        return;
    }
    mLastInputMs = now;
    mDisplayDirty = true;
}

void NanoMenu::bmapTick() {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    const int64_t now = android::uptimeMillis();
    if (ui->editOsk && !mOskActive) {   // the keyboard was cancelled: nothing submitted
        ui->editOsk = false;
        navRelease(NavDir::None);
    }
    const bmap::NavAction a = ui->input.tick(now);
    if (a != bmap::NavAction::kNone && ui->editing) bmapEditNav((int)a);   // a held direction repeats in edit mode
    else if (a != bmap::NavAction::kNone && ui->nav.apply(a)) ui->dirty = true;
    // A second finger, a pop-up or the keyboard took the touch: its lift never comes here (bmapTouchFrame).
    if (ui->nav.touching() && (mTouchMulti || !mTouchDown)) ui->nav.touchCancel();
    if (ui->nav.tick(now)) ui->dirty = true;
    // A held direction repeats and a fling coasts with no input: keep the frames coming, and one more as
    // the motion ends. An open map that does not move asks for none.
    const bool moving = ui->nav.moving();
    if (ui->input.holding() || moving || moving != ui->drawnMoving || ui->dirty) mDisplayDirty = true;
    if (moving || a != bmap::NavAction::kNone) mLastInputMs = now;
}

void NanoMenu::renderButtonMap() {
    if (!bmapActive()) return;
    NanoBmapUi* ui = mBmap.get();
    bmapTick();
    if (!ui->open) return;
    const bool letters = ui->fontNews != mFontNews;   // the panel's texts may have waited for them
    ui->fontNews = mFontNews;
    if (letters || ui->layout.w != mWidth || ui->layout.h != mHeight) {   // rotated, resized
        if (ui->editing) bmapEditShow(ui, mWidth, mHeight);    // the selected row stays in view
        else bmapLayout(ui, mWidth, mHeight);
    }
    const bool moving = ui->nav.moving();
    const float scroll = ui->nav.scroll();
    if (ui->dirty || !ui->tex || fabsf(scroll - ui->drawnScroll) > 0.25f || moving != ui->drawnMoving) {
        const bmart::Scene shown = bmapTranslated(ui->scene);
        ui->assets.nowMs = android::uptimeMillis();
        if (bmart::render(shown, ui->assets, ui->layout, scroll, &ui->rgba, moving)) {
            if (!ui->tex) {
                glGenTextures(1, &ui->tex);
                glBindTexture(GL_TEXTURE_2D, ui->tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                ui->texW = ui->texH = 0;
            }
            glBindTexture(GL_TEXTURE_2D, ui->tex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            if (ui->texW != ui->layout.w || ui->texH != ui->layout.h) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ui->layout.w, ui->layout.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, ui->rgba.data());
                ui->texW = ui->layout.w;
                ui->texH = ui->layout.h;
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ui->layout.w, ui->layout.h, GL_RGBA, GL_UNSIGNED_BYTE, ui->rgba.data());
            }
        }
        ui->dirty = false;
        ui->drawnScroll = scroll;
        ui->drawnMoving = moving;
    }
    if (ui->tex) drawIconTex(ui->tex, 0.0f, 0.0f, (float)mWidth, (float)mHeight, 1.0f, 1.0f, 1.0f, 1.0f);
}

// Button Map Button may not sit on a universal hotkey's button (§1.2): a hotkey already on it keeps
// it, and the map takes the first free face button. A persist write waits for init: not here.
void NanoMenu::bmapMigrateSetting() {
    const std::string cur = android::base::GetProperty(kButtonMapProp, "FACE_SOUTH");
    std::vector<std::string> hotkeys;
    static const std::pair<const char*, const char*> kHot[] = {
        {"save", "BUTTON_R1"}, {"load", "BUTTON_L1"}, {"fastforward", "BUTTON_R2"}, {"rewind", "BUTTON_L2"}, {"quit", "NONE"}};
    for (const auto& h : kHot) hotkeys.push_back(android::base::GetProperty(std::string("persist.gammaos.hotkeys.") + h.first, h.second));
    const bmap::PadModel pad = padFor(bmap::DeviceId(), gamepadState());
    std::string log;
    const std::string next = bmap::migrateButtonMap(cur, hotkeys, pad, &log);
    if (next != cur) {
        ALOGI("NanoMenu: %s", log.c_str());
        std::thread([next] { property_set(kButtonMapProp, next.c_str()); }).detach();
    }
    // The Switch Screen Button the same way, off the hotkeys' and the Button Map Button's.
    static const char* const kScreenProp = "persist.gammaos.hotkeys.screen";
    // A platform without the row (Linux) has none to keep a button from the Disc Swap Button.
    const std::string screen = settingSupported(SettingSource::kProp, kScreenProp)
            ? android::base::GetProperty(kScreenProp, "FACE_NORTH") : std::string("NONE");
    hotkeys.push_back(next);
    const std::string screenNext = bmap::migrateButtonMap(screen, hotkeys, pad, &log);
    if (screenNext != screen) {
        ALOGI("NanoMenu: Switch Screen Button: %s", log.c_str());
        std::thread([screenNext] { property_set(kScreenProp, screenNext.c_str()); }).detach();
    }
    // The Disc Swap Button, the newest row, last: off every other row's button, so the rows a player
    // already set keep theirs.
    static const char* const kDiscProp = "persist.gammaos.hotkeys.disc";
    const std::string disc = android::base::GetProperty(kDiscProp, "FACE_WEST");
    hotkeys.push_back(screenNext);
    const std::string discNext = bmap::migrateButtonMap(disc, hotkeys, pad, &log);
    if (discNext == disc) return;
    ALOGI("NanoMenu: Disc Swap Button: %s", log.c_str());
    std::thread([discNext] { property_set(kDiscProp, discNext.c_str()); }).detach();
}

// The Button Map row among the hotkey rows, for hotkeyTakeButton: the built-in pad as it is now.
std::vector<std::pair<int, std::string>> nanoBmapTakeButton(const std::vector<bmap::ButtonRow>& rows, int row,
                                                            const std::string& value);
std::vector<std::pair<int, std::string>> nanoBmapTakeButton(const std::vector<bmap::ButtonRow>& rows, int row,
                                                            const std::string& value) {
    return bmap::takeButton(rows, row, value, padFor(bmap::DeviceId(), gamepadState()));
}

}  // namespace android
