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

// The Linux nanoplat::Settings (Settings.h).

#define LOG_TAG "ThimsySettings"

#include "Settings.h"

#include <string.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "Capabilities.h"   // globalShadersShipped (W26-shaders)
#include "actions/SystemActions.h"   // radioStartFailed
#include "display/AccelKey.h"
#include "NanoCanvasTurn.h"  // canvasturn::homeTurnFor: the Screen Orientation row (ORIENT W40-D4b)
#include "shade/GlobalShaderModel.h"   // GS_KEY_PREFIX: the global shader settings (W26-shaders)
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace settings {

namespace {

using nanoplat::SettingSource;

// The Screen Orientation row and where Nano shows (display/Display.h's kHomeOrientationKey and
// kShownKey; not included here, so the settings build without the display).
constexpr const char kHomeOrientationKey[] = "persist.gammaos.nano.orientation";
using display::kAccelTurnKey;   // the Accel module's (IIO-ACCEL)
constexpr const char kHomeTurnKey[] = "sys.thimsy.display.home_turn";   // the Display's, shown
constexpr const char kShownKey[] = "sys.thimsy.display.shown";
constexpr const char kShownPanel[] = "panel";

// Nano's own preferences that settings rows or the dispatcher's callers read and write: their only
// reader is Nano itself (docs/linux/audit-2026-11-26/inv_props.md class 1a, checked against each
// key's readers). Sorted by strcmp, for the binary search (settings_test checks it). Left out on
// purpose, though named like Nano's: ctrl_screen (inputflinger), mode_quick_settings (PhoneWindowManager on
// Android; on Linux thimsy-padd's, so it is in kPaddSettings: PADD-CHORDS S-9),
// display.reading, display.cal_r/g/b (LiveDisplay, through the framework bridge) and
// display.saturation (Android's colour matrix), which Linux's display applies where the CRTC has a
// CTM, so they are settings.d/colour.inc's rows, behind Cap::DisplayColour (DISPLAY-2),
// screencal.* (the RK356x display controller,
// baseparameter and the Rockchip composer), emu_sd (moves Android
// emulators' files) and pspclock.freezeapp and pspclock.liveapp (the app under the clock).
// browser_pkg (Default Browser) is settings.d/browser.inc's row, behind Cap::WebBrowser (CU-BROWSER).
// rescue.always (System Settings > CPU Quick Menu) is in: thimsy-rescue, Linux's CPU Quick Menu
// (docs/linux/overlay.md 8.1), reads it from the same store, as Android's nano-rescue does (D13c).
constexpr const char* kNanoPreferences[] = {
    "persist.gammaos.nano.battpct",
    "persist.gammaos.nano.boot_sound",
    "persist.gammaos.nano.boot_to",
    "persist.gammaos.nano.brightness",
    "persist.gammaos.nano.cc.doubletapwake",
    "persist.gammaos.nano.cc.sleeptimeout",
    "persist.gammaos.nano.esde.settingstheme",
    "persist.gammaos.nano.esde.videoaudio",
    "persist.gammaos.nano.face_glyphs",
    "persist.gammaos.nano.face_swap",
    "persist.gammaos.nano.iptv",
    "persist.gammaos.nano.iptv.url",
    "persist.gammaos.nano.kiosk",
    "persist.gammaos.nano.minima.bg",
    "persist.gammaos.nano.minima.namescroll",
    "persist.gammaos.nano.nav_sounds",
    "persist.gammaos.nano.nds.ambiance",
    "persist.gammaos.nano.nds.dark",
    "persist.gammaos.nano.nds.romtitle",
    "persist.gammaos.nano.nds.tileicon",
    "persist.gammaos.nano.ndstheme",
    "persist.gammaos.nano.ndstheme.gap",
    "persist.gammaos.nano.ndstheme.stack",
    "persist.gammaos.nano.ps3xmb.bottomclock",
    "persist.gammaos.nano.ps3xmb.bottomclock.fps",
    "persist.gammaos.nano.ps3xmb.halfres.clock",
    "persist.gammaos.nano.ps3xmb.halfres.wave",
    "persist.gammaos.nano.ps3xmb.wave",
    "persist.gammaos.nano.pspclock",
    "persist.gammaos.nano.pspclock.parallax",
    "persist.gammaos.nano.pspclock.parallax.dir",
    "persist.gammaos.nano.pspclock.parallax.strength",
    "persist.gammaos.nano.quick_resume",
    "persist.gammaos.nano.radio",
    "persist.gammaos.nano.radio.url",
    "persist.gammaos.nano.rescue.always",
    "persist.gammaos.nano.rom.m3u_group",
    "persist.gammaos.nano.rom.recursive",
    "persist.gammaos.nano.rom.show_display_names",
    "persist.gammaos.nano.search_engine",
    "persist.gammaos.nano.system_name",
    "persist.gammaos.nano.touch_input",
    "persist.gammaos.nano.wp.scrim",
    "persist.gammaos.scraper.boxart",
    "persist.gammaos.scraper.engine",
    "persist.gammaos.scraper.fanart",
    "persist.gammaos.scraper.media.3dbox",
    "persist.gammaos.scraper.media.backcover",
    "persist.gammaos.scraper.media.manual",
    "persist.gammaos.scraper.media.marquee",
    "persist.gammaos.scraper.media.miximage",
    "persist.gammaos.scraper.media.physicalmedia",
    "persist.gammaos.scraper.media.screenshot",
    "persist.gammaos.scraper.media.titlescreen",
    "persist.gammaos.scraper.media.video",
    "persist.gammaos.scraper.overwrite",
    "persist.gammaos.scraper.region",
    "persist.gammaos.scraper.sspass",
    "persist.gammaos.scraper.ssuser",
    "persist.gammaos.scraper.tgdbkey",
    // Nano's language: Nano's strings, theme engine and BIOS installer read it (NanoMenuStrings.cpp).
    "persist.sys.locale",
};

// The controls settings thimsy-padd acts on (docs/linux/controls.md): on Android gammapad and
// PhoneWindowManager read them; on Linux thimsy-padd does, for every pad (ABXY Swap, Devices to
// Capture, the hotkey layer: linux/src/thimsy-padd/src/core/Chords.h and io/Control.h). Kept in the
// property store, read and written as is; padd watches them and applies a change at once. The pad
// transforms (invert, sensitivity, d-pad and analog swaps, mouse mode) stay out until padd applies
// them (FEATURE-GAPS C-2, C-6); the packages that make padd apply them add their keys in
// libthimsy's padd_settings.d (CU-REG-BUILD), and they join this table there. The table is
// thimsy/padd_protocol.h's, which padd reads its settings by, so a key padd reads is one Nano can
// write and the other way round. Its order means nothing (isPaddSetting).
constexpr const auto& kPaddSettings = thimsy::padd::kPaddSettings;

// The settings thimsy-session acts on (linux/docs/session.md): on Android system_server reads them.
// Kept in the property store, read and written as is; the session reads each when it next starts
// Nano. External Display > Audio Output picks the sound card the session gives Nano and its games
// (FEATURE-GAPS D-8, docs/linux/DECISIONS.md W38-audio). Sorted by strcmp, for the binary search
// (settings_test checks it).
constexpr const char* kSessionSettings[] = {
    "persist.gammaos.display.audio",
};

// The global shader settings (docs/linux/global-shaders.md 6): every key under the shared model's
// GS_KEY_PREFIX, persist.gammaos.shader.*. On Android SurfaceFlinger reads them; on Linux the shader
// runner inside libthimsy-plane does, so they are supported once the image ships it (the answer
// Cap::GlobalShaders gives, read once when the settings are made). Until then they stay unsupported,
// as every key another Android process acts on (OA-4 R3/R4). Kept in the property store, as is.
// BP Grace Frames (persist.gammaos.shader.bp_grace_frames) is not one of them: it is SurfaceFlinger's
// GPU back-pressure window after the shader is turned off, which has no Linux counterpart
// (global-shaders.md 6.1), so its row stays hidden (Q-15-testoverlay, CU-REG-NANO).
constexpr const char kBpGraceFramesKey[] = "persist.gammaos.shader.bp_grace_frames";
bool isGlobalShaderKey(const std::string& key) {
    return key.compare(0, sizeof(GS_KEY_PREFIX) - 1, GS_KEY_PREFIX) == 0 && key.size() > sizeof(GS_KEY_PREFIX) - 1 &&
           key != kBpGraceFramesKey;
}

// Read-only system state a settings row shows and Linux provides: About Device > Device Name's
// ro.product.model, which thimsy-prop boot writes from the device's description (libthimsy). Read
// through the store; a write is refused. Build Number and Kernel Version read Linux's own build and
// kernel (settings.d/reg-nano.inc, CU-REG-NANO). The other About rows name what Linux does not have
// (ro.build.version.release, ro.lineage.version, gsm.version.baseband: Android's and LineageOS's
// versions and the modem's), so they stay hidden.
constexpr const char* kReadOnly[] = {
    "ro.product.model",
};

// The fragment tables (CU-REG-NANO; docs/linux/IMPLEMENTATION.md "Catch-up registries"): each work
// package adds its settings in a file of its own, settings.d/<package>.inc, one X-macro row per
// setting (settings.d/README.md):
//   THIMSY_SETTING(kind, key, linuxKey, encoding)
//   THIMSY_SETTING_IF(cap, kind, key, linuxKey, encoding)   supported only while Platform::has(cap)
// kind: Prop (a property, read and written), PropReadOnly (read, a write refused), PropPrefix (every
// key under the prefix `key`, kept as is), Global, Secure or System (Android's settings tables).
// linuxKey: the property it is kept in; "" keeps a Prop key under its own name (Global, Secure and
// System rows must name one). encoding: how the stored value reads (fragmentProblems lists a row
// that breaks these rules). The rows of every fragment are sorted once, at first use, so the files'
// order does not matter; a key may have one row in all the tables and fragments together.
enum class RowKind { Prop, PropReadOnly, PropPrefix, Global, Secure, System };
enum class Encoding {
    AsIs,          // the stored value, as is
    // Android's system time_12_24 ("12" or "24") over Nano's persist.gammaos.nano.clock12 ("1" is
    // 12-hour): reads "12" or "24"; takes "12" or "24", and a toggle's "1"/"true" (Use 24-Hour
    // Format on: "24") or "0"/"false" ("12").
    Clock12,
    // About Device > Build Number: the image's version and commit, "<version> (<commit>)" (linuxKey
    // is the version's key; the commit is ro.thimsy.build.commit). Read-only.
    BuildNumber,
};
struct FragmentRow {
    RowKind kind;
    const char* key;        // nullptr: the end of the table
    const char* linuxKey;
    Encoding encoding;
    nanoplat::Cap gate;     // Cap::Count: no capability needed
};
constexpr const char kBuildCommitKey[] = "ro.thimsy.build.commit";

#define THIMSY_SETTING(kind, key, linuxKey, encoding) \
    {RowKind::kind, key, linuxKey, Encoding::encoding, nanoplat::Cap::Count},
#define THIMSY_SETTING_IF(cap, kind, key, linuxKey, encoding) \
    {RowKind::kind, key, linuxKey, Encoding::encoding, nanoplat::Cap::cap},
// The catch-up plan's fragment names. A new fragment is named here too (test_registries.py fails on
// a settings.d file this list does not name).
constexpr FragmentRow kFragmentRows[] = {
#if __has_include("settings.d/reg-nano.inc")
#include "settings.d/reg-nano.inc"
#endif
#if __has_include("settings.d/actions.inc")
#include "settings.d/actions.inc"
#endif
#if __has_include("settings.d/bfi.inc")
#include "settings.d/bfi.inc"
#endif
#if __has_include("settings.d/browser.inc")
#include "settings.d/browser.inc"
#endif
#if __has_include("settings.d/chords.inc")
#include "settings.d/chords.inc"
#endif
#if __has_include("settings.d/colour.inc")
#include "settings.d/colour.inc"
#endif
#if __has_include("settings.d/display.inc")
#include "settings.d/display.inc"
#endif
#if __has_include("settings.d/doze.inc")
#include "settings.d/doze.inc"
#endif
#if __has_include("settings.d/eq.inc")
#include "settings.d/eq.inc"
#endif
#if __has_include("settings.d/idle.inc")
#include "settings.d/idle.inc"
#endif
#if __has_include("settings.d/mouse.inc")
#include "settings.d/mouse.inc"
#endif
#if __has_include("settings.d/multivolume.inc")
#include "settings.d/multivolume.inc"
#endif
#if __has_include("settings.d/orientation.inc")
#include "settings.d/orientation.inc"
#endif
#if __has_include("settings.d/orientation-home.inc")
#include "settings.d/orientation-home.inc"
#endif
#if __has_include("settings.d/overlayhome.inc")
#include "settings.d/overlayhome.inc"
#endif
#if __has_include("settings.d/pspclock.inc")
#include "settings.d/pspclock.inc"
#endif
#if __has_include("settings.d/rescue.inc")
#include "settings.d/rescue.inc"
#endif
#if __has_include("settings.d/rgb.inc")
#include "settings.d/rgb.inc"
#endif
#if __has_include("settings.d/router.inc")
#include "settings.d/router.inc"
#endif
#if __has_include("settings.d/session-sys.inc")
#include "settings.d/session-sys.inc"
#endif
#if __has_include("settings.d/shares.inc")
#include "settings.d/shares.inc"
#endif
#if __has_include("settings.d/sounds.inc")
#include "settings.d/sounds.inc"
#endif
#if __has_include("settings.d/sys.inc")
#include "settings.d/sys.inc"
#endif
#if __has_include("settings.d/touchviz.inc")
#include "settings.d/touchviz.inc"
#endif
#if __has_include("settings.d/usb.inc")
#include "settings.d/usb.inc"
#endif
#if __has_include("settings.d/xform.inc")
#include "settings.d/xform.inc"
#endif
    {RowKind::Prop, nullptr, nullptr, Encoding::AsIs, nanoplat::Cap::Count},   // the end
};
#undef THIMSY_SETTING
#undef THIMSY_SETTING_IF

// The system settings Linux implements itself, each kept as a property Nano reads.
struct NativeSetting {
    SettingSource source;
    const char* key;
    const char* storeKey;
};
constexpr NativeSetting kNative[] = {
    // Font Size: the render loop reads persist.gammaos.nano.fontscale every frame and scales every
    // theme's text (on the firmware, the Font Size hook mirrors Android's font_scale into it).
    {SettingSource::kSystem, "font_scale", "persist.gammaos.nano.fontscale"},
    // Screen Timeout: Nano's own idle sleep reads it through the dispatcher (NanoMenuInput.cpp) and
    // asks the session to sleep (dosleep, which the control keys route).
    {SettingSource::kSystem, "screen_off_timeout", "persist.thimsy.system.screen_off_timeout"},
};

// The radio switches, Android's global wifi_on and bluetooth_on: the Quick Menu's Wi-Fi and
// Bluetooth rows are bound to them. Linux implements both itself (actions/SystemActions.h). Each
// switch is kept in a key of its own, which D30net and D35bluetooth act on at boot; a write is
// SystemActions::setWifiEnabled or setBluetoothEnabled, the action Nano's own Wi-Fi and Bluetooth
// switches take (the key at once, the script on the actions' worker), never Android's table. A read
// is the switch's state in that key ("1" on; "0" off or unset, as both scripts default off), not the
// radio's live state: that needs wpa_supplicant or bluetoothctl and can block, and the menus read
// these on the render thread. Bluetooth only on a device whose description says it has Bluetooth,
// Wi-Fi only where the device has it (Cap::Wifi).
struct RadioSetting {
    const char* key;
    const char* switchKey;
    bool bluetooth;
};
constexpr RadioSetting kRadios[] = {
    {"wifi_on", "persist.thimsy.wifi.enabled", false},
    {"bluetooth_on", "persist.thimsy.bluetooth.enabled", true},
};
// device.json's "bluetooth" (thimsy-prop boot), as Network.cpp's btDaemonsUp reads it.
constexpr const char kDeviceBluetoothKey[] = "ro.thimsy.device.bluetooth";

bool lessCStr(const char* a, const char* b) {
    return strcmp(a, b) < 0;
}

bool propIs(const char* key, const char* want) {
    char buf[PROPERTY_VALUE_MAX] = {};
    property_get(key, buf, "");
    return strcmp(buf, want) == 0;
}

// The radio switch (source, key) names, or nullptr: only Android's global table holds them.
const RadioSetting* radioFor(SettingSource source, const std::string& key) {
    if (source != SettingSource::kGlobal) return nullptr;
    for (const RadioSetting& r : kRadios) {
        if (key == r.key) return &r;
    }
    return nullptr;
}

const char* sourceName(SettingSource source) {
    switch (source) {
    case SettingSource::kNone:
        return "none";
    case SettingSource::kProp:
        return "prop";
    case SettingSource::kGlobal:
        return "global";
    case SettingSource::kSecure:
        return "secure";
    case SettingSource::kSystem:
        return "system";
    }
    return "?";
}

// The base tables' read-only keys (kReadOnly), apart from the fragments'.
bool inReadOnlyTable(const std::string& key) {
    for (const char* k : kReadOnly) {
        if (key == k) return true;
    }
    return false;
}

// The base tables' system settings (kNative), apart from the fragments'.
const char* nativeTableKey(SettingSource source, const std::string& key) {
    for (const NativeSetting& n : kNative) {
        if (n.source == source && key == n.key) return n.storeKey;
    }
    return nullptr;
}

// Whether (source, key) has a row in Settings.cpp's own tables (not the fragments').
bool inBaseTables(SettingSource source, const std::string& key) {
    if (source == SettingSource::kProp)
        return isNanoPreference(key) || isPaddSetting(key) || isSessionSetting(key) || inReadOnlyTable(key);
    return nativeTableKey(source, key) != nullptr || radioFor(source, key) != nullptr;
}

SettingSource rowSource(RowKind kind) {
    switch (kind) {
    case RowKind::Prop:
    case RowKind::PropReadOnly:
    case RowKind::PropPrefix:
        return SettingSource::kProp;
    case RowKind::Global:
        return SettingSource::kGlobal;
    case RowKind::Secure:
        return SettingSource::kSecure;
    case RowKind::System:
        return SettingSource::kSystem;
    }
    return SettingSource::kNone;
}

// Orders fragment rows by (source, key).
int compareRow(const FragmentRow* r, SettingSource source, const char* key) {
    const int a = static_cast<int>(rowSource(r->kind));
    const int b = static_cast<int>(source);
    if (a != b) return a < b ? -1 : 1;
    return strcmp(r->key, key);
}

bool rowLess(const FragmentRow* a, const FragmentRow* b) {
    return compareRow(a, rowSource(b->kind), b->key) < 0;
}

// Why a fragment row breaks the rules (FragmentRow's comment), or "" when it keeps them.
std::string rowProblem(const FragmentRow& r) {
    const std::string where = std::string(sourceName(rowSource(r.kind))) + " " + r.key;
    const bool hasLinuxKey = r.linuxKey != nullptr && *r.linuxKey;
    if (!*r.key) return "a settings.d row with no key";
    if ((r.kind == RowKind::Global || r.kind == RowKind::Secure || r.kind == RowKind::System) && !hasLinuxKey)
        return where + ": an Android settings table's row names no property to keep it in";
    if (r.kind == RowKind::PropPrefix) {
        const size_t n = strlen(r.key);
        if (r.key[n - 1] != '.') return where + ": a prefix row's key must end in '.'";
        if (hasLinuxKey || r.encoding != Encoding::AsIs) return where + ": a prefix row keeps its keys as they are";
    }
    if (r.encoding == Encoding::BuildNumber && r.kind != RowKind::PropReadOnly)
        return where + ": BuildNumber is read-only (PropReadOnly)";
    if (r.kind != RowKind::PropPrefix && inBaseTables(rowSource(r.kind), r.key))
        return where + ": already in Settings.cpp's own tables";
    return "";
}

// The fragment rows, indexed once at first use (CU-REG-NANO): order-independent lookups.
struct FragmentIndex {
    std::vector<const FragmentRow*> exact;      // sorted by (source, key); one row per setting
    std::vector<const FragmentRow*> prefixes;   // PropPrefix rows, the longest prefix first
    std::vector<std::string> problems;          // rows left out, and why
};

FragmentIndex buildIndex() {
    FragmentIndex idx;
    for (const FragmentRow& r : kFragmentRows) {
        if (r.key == nullptr) break;
        const std::string why = rowProblem(r);
        if (!why.empty()) {
            idx.problems.push_back(why);
            continue;
        }
        (r.kind == RowKind::PropPrefix ? idx.prefixes : idx.exact).push_back(&r);
    }
    std::stable_sort(idx.exact.begin(), idx.exact.end(), rowLess);
    std::vector<const FragmentRow*> unique;
    for (const FragmentRow* r : idx.exact) {
        if (!unique.empty() && compareRow(unique.back(), rowSource(r->kind), r->key) == 0) {
            idx.problems.push_back(std::string(sourceName(rowSource(r->kind))) + " " + r->key +
                                   ": more than one settings.d row (the first is kept)");
            continue;
        }
        unique.push_back(r);
    }
    idx.exact.swap(unique);
    std::stable_sort(idx.prefixes.begin(), idx.prefixes.end(),
                     [](const FragmentRow* a, const FragmentRow* b) { return strlen(a->key) > strlen(b->key); });
    for (size_t i = 1; i < idx.prefixes.size(); ++i) {
        if (strcmp(idx.prefixes[i - 1]->key, idx.prefixes[i]->key) == 0)
            idx.problems.push_back(std::string("prop ") + idx.prefixes[i]->key + ": more than one prefix row");
    }
    for (const std::string& p : idx.problems) ALOGW("settings: %s", p.c_str());
    return idx;
}

const FragmentIndex& fragmentIndex() {
    static const FragmentIndex idx = buildIndex();
    return idx;
}

// The fragment row for (source, key), or nullptr. An exact row wins over a prefix row.
const FragmentRow* fragmentFor(SettingSource source, const std::string& key) {
    if (key.empty()) return nullptr;
    const FragmentIndex& idx = fragmentIndex();
    auto it = std::lower_bound(idx.exact.begin(), idx.exact.end(), key,
                               [source](const FragmentRow* r, const std::string& k) {
                                   return compareRow(r, source, k.c_str()) < 0;
                               });
    if (it != idx.exact.end() && compareRow(*it, source, key.c_str()) == 0) return *it;
    if (source != SettingSource::kProp) return nullptr;
    for (const FragmentRow* r : idx.prefixes) {
        const size_t n = strlen(r->key);
        if (key.size() > n && key.compare(0, n, r->key) == 0) return r;
    }
    return nullptr;
}

std::string getProp(const char* key) {
    char buf[PROPERTY_VALUE_MAX] = {};
    property_get(key, buf, "");
    return buf;
}

// The value a row shows for `stored` (what its property holds; "" when unset).
std::string decode(Encoding encoding, const std::string& stored, const std::string& def) {
    switch (encoding) {
    case Encoding::AsIs:
        return stored.empty() ? def : stored;
    case Encoding::Clock12:
        // As every clock Nano draws (clockRefreshMaybe): "1" is 12-hour, anything else (unset
        // included) 24-hour. The row's default is not used, or an unset key would read the
        // opposite of what the clocks show.
        return stored == "1" ? "12" : "24";
    case Encoding::BuildNumber: {
        if (stored.empty()) return def;
        const std::string commit = getProp(kBuildCommitKey);
        return commit.empty() ? stored : stored + " (" + commit + ")";
    }
    }
    return def;
}

// What to store for a row's `value`; false when the encoding does not take it.
bool encode(Encoding encoding, const std::string& value, std::string* out) {
    switch (encoding) {
    case Encoding::AsIs:
        *out = value;
        return true;
    case Encoding::Clock12:
        if (value == "12" || value == "0" || value == "false") {
            *out = "1";
            return true;
        }
        if (value == "24" || value == "1" || value == "true") {
            *out = "0";
            return true;
        }
        return false;
    case Encoding::BuildNumber:
        return false;
    }
    return false;
}

// Where and how (source, key) is kept: `store` is "" when Linux does not support it.
struct Resolved {
    std::string store;
    Encoding encoding = Encoding::AsIs;
    bool readOnly = false;
};

// `shaders`: the image ships the global shaders' runner (W26-shaders). `caps` answers a fragment
// row's gate; nullptr supports no gated row.
Resolved resolve(SettingSource source, const std::string& key, bool shaders, const nanoplat::Capabilities* caps) {
    Resolved r;
    if (key.empty()) return r;
    if (source == SettingSource::kProp) {
        if (inBaseTables(source, key) || (shaders && isGlobalShaderKey(key))) {
            r.store = key;
            r.readOnly = inReadOnlyTable(key);
            return r;
        }
    } else if (const char* native = nativeTableKey(source, key)) {
        r.store = native;
        return r;
    }
    const FragmentRow* f = fragmentFor(source, key);
    if (f == nullptr) return r;
    if (f->gate != nanoplat::Cap::Count && (caps == nullptr || !caps->has(f->gate))) return r;
    r.store = (f->linuxKey != nullptr && *f->linuxKey) ? f->linuxKey : key;
    r.encoding = f->encoding;
    r.readOnly = f->kind == RowKind::PropReadOnly;
    return r;
}

// A published turn property's degrees, or -1 when it holds none of the four.
int publishedTurn(const char* key) {
    const std::string v = getProp(key);
    return v == "0" ? 0 : v == "90" ? 90 : v == "180" ? 180 : v == "270" ? 270 : -1;
}

// The turn a Screen Orientation value gives the home at Nano's next start: a fixed choice's,
// or Auto's from the Accel module's last stable reading (IIO-ACCEL; Landscape until it
// publishes one), as display/Display.cpp applies it.
int homeTurnNext(const std::string& token) {
    if (token != "auto") return android::canvasturn::homeTurnFor(token);
    const int accel = publishedTurn(kAccelTurnKey);
    return accel >= 0 ? accel : 0;
}

// The turn the home actually shows now, for the restart a write owes: the Display's
// published home_turn, not the turn the row stored before the write would give. Under Auto
// the two differ while Accel holds its restart back (its cooldown, a game or monitor
// holding the screen, sleep): the stable turn has moved and the home has not, so picking
// that same turn fixed must still restart, or nothing ever turns the home (the module has
// stopped acting once the row leaves Auto). A fixed row changed behind Nano's back (a
// restored backup) is the same gap. Unpublished (no splash yet) falls back to the old
// row's turn.
int homeTurnShown(const std::string& oldToken) {
    const int shown = publishedTurn(kHomeTurnKey);
    return shown >= 0 ? shown : homeTurnNext(oldToken);
}

// Wireless Debugging while its key is unset: on in a dev image, as D50ssh and thimsy-session's Debug
// module take it (docs/linux/DECISIONS.md W7-SSH-4), so the row never says Off while SSH is on.
// ro.thimsy.build.type is build.props', which thimsy-prop loads at boot.
bool wirelessDebuggingUnsetIsOn(const std::string& store) {
    return store == "persist.thimsy.ssh.enabled" && propIs("ro.thimsy.build.type", "dev");
}

class LinuxSettings : public nanoplat::Settings {
 public:
    LinuxSettings(nanoplat::SystemActions* radios, RestartHome restartHome)
        : radios_(radios), restartHome_(restartHome), shaders_(nanolinux::caps::globalShadersShipped()), caps_(nanolinux::caps::create()) {}

    bool supports(SettingSource source, const std::string& key) const override {
        return radio(source, key) != nullptr || !resolve(source, key, shaders_, caps_.get()).store.empty();
    }

    std::string read(SettingSource source, const std::string& key, const std::string& def) override {
        if (const RadioSetting* r = radio(source, key)) return propIs(r->switchKey, "1") ? "1" : "0";
        const Resolved r = resolve(source, key, shaders_, caps_.get());
        if (r.store.empty()) return def;
        if (r.encoding == Encoding::AsIs) {
            char buf[PROPERTY_VALUE_MAX] = {};
            property_get(r.store.c_str(), buf, wirelessDebuggingUnsetIsOn(r.store) ? "1" : def.c_str());
            return buf;
        }
        return decode(r.encoding, getProp(r.store.c_str()), def);
    }

    bool write(SettingSource source, const std::string& key, const std::string& value) override {
        if (const RadioSetting* r = radio(source, key)) return switchRadio(*r, value);
        const Resolved r = resolve(source, key, shaders_, caps_.get());
        if (r.readOnly || (r.store.empty() && isReadOnlySetting(source, key))) {
            refusedOnce(source, key, "is read-only");
            return false;
        }
        if (r.store.empty()) {
            refusedOnce(source, key, "is not supported on Linux");
            return false;
        }
        const bool homeOrientation = source == SettingSource::kProp && key == kHomeOrientationKey;
        const int turnBefore = homeOrientation ? homeTurnShown(getProp(r.store.c_str())) : 0;
        std::string stored;
        if (!encode(r.encoding, value, &stored)) {
            ALOGW("settings: %s %s: not a value it takes (%zu bytes); the write does nothing", sourceName(source),
                  key.c_str(), value.size());
            return false;
        }
        if (property_set(r.store.c_str(), stored.c_str()) != 0) {
            ALOGW("settings: %s %s: the store refused the value (%zu bytes)", sourceName(source), key.c_str(),
                  value.size());
            return false;
        }
        if (homeOrientation) restartForTurn(turnBefore, homeTurnNext(stored));
        return true;
    }

 private:
    // The radio switch this platform can turn for (source, key), or nullptr: none without the system
    // actions, and each only on a device that has it.
    const RadioSetting* radio(SettingSource source, const std::string& key) const {
        const RadioSetting* r = radioFor(source, key);
        if (r == nullptr || radios_ == nullptr) return nullptr;
        if (r->bluetooth && !propIs(kDeviceBluetoothKey, "true")) return nullptr;
        if (!r->bluetooth && !caps_->has(nanoplat::Cap::Wifi)) return nullptr;
        return r;
    }

    // "1" or "true" turns the radio on, "0" or "false" off; any other value is refused. A switch
    // already in that state is left alone: D30net start is not idempotent (a second wpa_supplicant
    // fails on the control socket and a second udhcpc starts). Not after a start that failed: the switch
    // says on, the radio is off, and On chosen again tries again, as on Android.
    bool switchRadio(const RadioSetting& r, const std::string& value) {
        bool on = false;
        if (value == "1" || value == "true") {
            on = true;
        } else if (value == "0" || value == "false") {
            on = false;
        } else {
            ALOGW("settings: global %s: not an on or off value (%zu bytes); the write does nothing", r.key,
                  value.size());
            return false;
        }
        if (propIs(r.switchKey, "1") == on && !(on && actions::radioStartFailed(r.bluetooth))) return true;
        if (r.bluetooth) {
            radios_->setBluetoothEnabled(on);
        } else {
            radios_->setWifiEnabled(on);
        }
        return true;
    }

    void refusedOnce(SettingSource source, const std::string& key, const char* why) {
        std::lock_guard<std::mutex> lock(mu_);
        if (!refused_.insert(std::string(sourceName(source)) + " " + key).second) return;
        ALOGW("settings: %s %s %s; the write does nothing", sourceName(source), key.c_str(), why);
    }

    // The Screen Orientation row (Settings.h): the home is laid out at Nano's start, so a new turn
    // needs a new Nano. Only while Nano shows on the panel (Display.cpp's sys.thimsy.display.shown):
    // a monitor is never turned, and the next start on the panel reads the row anyway.
    void restartForTurn(int before, int after) {
        if (before == after) return;
        if (!propIs(kShownKey, kShownPanel)) {
            ALOGI("settings: Screen Orientation turns the home %d degrees from Nano's next start on the panel", after);
            return;
        }
        if (restartHome_ == nullptr) return;
        ALOGI("settings: Screen Orientation turns the home %d degrees; starting Nano again", after);
        restartHome_();
    }

    nanoplat::SystemActions* const radios_;
    const RestartHome restartHome_;  // the platform's; may be null (then no radio is supported)
    const bool shaders_;  // the image ships the global shaders' runner: their keys are supported (W26-shaders)
    // Answers the fragment rows' gates (CU-REG-NANO): Linux's own rules, read when made.
    const std::unique_ptr<nanoplat::Capabilities> caps_;
    std::mutex mu_;
    std::set<std::string> refused_;  // guarded by mu_: the settings already logged
};

}  // namespace

bool isNanoPreference(const std::string& key) {
    return std::binary_search(std::begin(kNanoPreferences), std::end(kNanoPreferences), key.c_str(), lessCStr);
}

std::vector<std::string> nanoPreferences() {
    return std::vector<std::string>(std::begin(kNanoPreferences), std::end(kNanoPreferences));
}

// The table is the header's sorted base list followed by the packages' padd_settings.d entries
// (CU-REG-BUILD), so its order means nothing: the header's own lookup, which does not depend on it.
bool isPaddSetting(const std::string& key) {
    return thimsy::padd::isPaddSetting(key);
}

// Sorted (strcmp), whatever order the fragments add their keys in.
std::vector<std::string> paddSettings() {
    std::vector<std::string> keys(std::begin(kPaddSettings), std::end(kPaddSettings));
    std::sort(keys.begin(), keys.end());
    return keys;
}

bool isSessionSetting(const std::string& key) {
    return std::binary_search(std::begin(kSessionSettings), std::end(kSessionSettings), key.c_str(), lessCStr);
}

std::vector<std::string> sessionSettings() {
    return std::vector<std::string>(std::begin(kSessionSettings), std::end(kSessionSettings));
}

bool isReadOnlySetting(nanoplat::SettingSource source, const std::string& key) {
    if (source != nanoplat::SettingSource::kProp) return false;
    if (inReadOnlyTable(key)) return true;
    const FragmentRow* f = fragmentFor(source, key);
    return f != nullptr && f->kind == RowKind::PropReadOnly;
}

std::string nativeStoreKey(nanoplat::SettingSource source, const std::string& key) {
    if (source == nanoplat::SettingSource::kProp || source == nanoplat::SettingSource::kNone) return "";
    if (const char* native = nativeTableKey(source, key)) return native;
    const FragmentRow* f = fragmentFor(source, key);
    return f != nullptr ? f->linuxKey : "";
}

std::vector<std::string> fragmentSettings() {
    std::vector<std::string> out;
    for (const FragmentRow* r : fragmentIndex().exact)
        out.push_back(std::string(sourceName(rowSource(r->kind))) + " " + r->key);
    for (const FragmentRow* r : fragmentIndex().prefixes) out.push_back(std::string("prop ") + r->key + "*");
    return out;
}

std::vector<std::string> fragmentProblems() {
    return fragmentIndex().problems;
}

std::unique_ptr<nanoplat::Settings> create(nanoplat::SystemActions* radios, RestartHome restartHome) {
    return std::unique_ptr<nanoplat::Settings>(new LinuxSettings(radios, restartHome));
}

}  // namespace settings
}  // namespace nanolinux
