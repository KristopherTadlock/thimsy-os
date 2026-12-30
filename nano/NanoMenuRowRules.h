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

// Rows show only where their backend is in the image (Linux parity plan item 6; docs/linux/DECISIONS.md
// CU-ROWS): the decisions NanoMenuPS3Menu.cpp, NanoMenu.cpp and NanoMenuRender.cpp take from the
// platform's capabilities, and the Home Categories rules for a data category the platform leaves no
// row. Header only, plain C++, no Android headers, no global state, so the unit tests
// (test/unit/menu_rows_caps_test.cpp) hold them on both builds. The callers fill RowCaps from
// nanoplat::get() (NanoPlatform.h), as NanoSettingRows.h's ListCaps; the firmware answers true for
// all of them but debugPassword, a row Android does not have, so Android's rows are unchanged.
#pragma once

#include <string.h>

#include <string>

namespace android {
namespace menurows {

// What the platform has, for the rows these rules gate.
struct RowCaps {
    bool quickResume = true;     // nanoplat::Cap::QuickResume
    bool keepRunning = true;     // nanoplat::Cap::KeepRunning
    bool webBrowser = true;      // nanoplat::Cap::WebBrowser
    bool appOrientation = true;  // nanoplat::Cap::AppOrientation
    bool slideSwitch = true;     // nanoplat::Cap::SlideSwitch
    bool mouseMode = true;       // nanoplat::Cap::MouseMode
    // nanoplat::Cap::Wifi. It changes while Nano runs (a USB stick), so only featureRowShown asks it,
    // with fresh answers; mRowCaps keeps the construction's.
    bool wifi = true;
    bool debugPassword = true;   // nanoplat::Cap::DebugPassword (Linux only)
};

// The platform's answers for these rows, from anything with has(Cap): nanoplat::Platform (the menu's
// platformRowCaps) or a nanoplat::Capabilities (the host's fakes, the firmware's). Cap is
// nanoplat::Cap, a template argument so this header needs no platform header.
template <typename Cap, typename Caps>
inline RowCaps rowCapsFrom(const Caps& caps) {
    RowCaps r;
    r.quickResume = caps.has(Cap::QuickResume);
    r.keepRunning = caps.has(Cap::KeepRunning);
    r.webBrowser = caps.has(Cap::WebBrowser);
    r.appOrientation = caps.has(Cap::AppOrientation);
    r.slideSwitch = caps.has(Cap::SlideSwitch);
    r.mouseMode = caps.has(Cap::MouseMode);
    r.wifi = caps.has(Cap::Wifi);
    r.debugPassword = caps.has(Cap::DebugPassword);
    return r;
}

// ---- The rows ----

// A static settings row whose backend is a capability (ps3FeatureRowAvailable): Quick Resume (Game
// Settings) needs Cap::QuickResume; the Network column's Internet Browser, Internet Search and
// Default Browser need Cap::WebBrowser; Network Settings' Internet Connection (the Wi-Fi switch) and
// Internet Connection Settings (its networks) need Cap::Wifi; Developer Options' Debugging Password
// needs Cap::DebugPassword. The connection's test and status stay: a
// device without Wi-Fi may have a wired network. Every other row: true (its own checks decide).
inline bool featureRowShown(const char* name, const RowCaps& caps) {
    if (!name) return true;
    if (!strcmp(name, "Quick Resume")) return caps.quickResume;
    if (!strcmp(name, "Internet Browser") || !strcmp(name, "Internet Search") ||
        !strcmp(name, "Default Browser"))
        return caps.webBrowser;
    if (!strcmp(name, "Internet Connection") || !strcmp(name, "Internet Connection Settings"))
        return caps.wifi;
    if (!strcmp(name, "Debugging Password")) return caps.debugPassword;
    return true;
}

// Quick Resume as the launch, shutdown and boot paths read it (mQuickResumeEnabled): the stored
// switch (persist.gammaos.nano.quick_resume) and the platform's Cap::QuickResume. Without the Cap
// the stored choice is ignored, not rewritten, so it comes back once the backend is installed.
inline bool quickResumeOn(bool stored, const RowCaps& caps) { return stored && caps.quickResume; }

// Quick Menu > Device's Quick Resume row, the R1 toggle and the legacy home's corner indicator.
inline bool quickResumeSwitchShown(const RowCaps& caps) { return caps.quickResume; }

// An app's options offer Keep Running in Background (addKeepAlive) only with Cap::KeepRunning.
inline bool keepRunningOffered(const RowCaps& caps) { return caps.keepRunning; }

// Whether a closed app is kept running behind the home (backgroundHas): it is in the user's list
// (persist.gammaos.nano.background_pkgs) and the platform can keep one. A list from a card that came
// from Android does not keep a game running on an image that cannot.
inline bool backgroundKept(bool listed, const RowCaps& caps) { return listed && caps.keepRunning; }

// Per-app Screen Orientation: Quick Menu > Display over an app (appBehind) and an app's options for
// a real package (appBehind = the package is not empty), with Cap::AppOrientation.
inline bool appOrientationRowShown(bool appBehind, const RowCaps& caps) {
    return appBehind && caps.appOrientation;
}

// Quick Menu > Controller's Mouse Mode row (CU-ARCD-PAD-MENUS-5): over an app or game, where something
// answers the switch (Cap::MouseMode) and the platform offers it here (nanoseam::mouseModeRowOffered:
// Linux, but not over its browser, which has a cursor of its own).
inline bool mouseModeRowShown(bool appBehind, bool offered, const RowCaps& caps) {
    return appBehind && offered && caps.mouseMode;
}

// Quick Menu > Controller's D-pad Direction row (CU-DPAD-AXIS): on a device that lacks a stick, with the pad
// service at work (offered). Over a game or app where the mode is in force (inForce: not the browser, not in
// Mouse Mode); at the home only where the choice outlives a game's start (Reset D-pad off).
inline bool dpadAxisRowShown(bool offered, bool appBehind, bool inForce, bool resets) {
    return offered && (appBehind ? inForce : !resets);
}

// Settings' Slide Behaviour submenu: the build does not say the device has no slide
// (ro.gammaos.nano.no_slide) and the platform has a slide switch to act on (Cap::SlideSwitch).
inline bool slideBehaviourShown(bool noSlideProp, const RowCaps& caps) {
    return !noSlideProp && caps.slideSwitch;
}

// launchUrl and the search engine chooser act only where the browser rows show.
inline bool browserActions(const RowCaps& caps) { return caps.webBrowser; }

// ---- Home Categories ----

// The id of a row the user hid ("<category>/<submenu>/<row>", in English: hiddenItems in
// nano_categories.json) as the row is named today: an id saved before a row was renamed names the old
// row. A new name for a row goes here too, or the row comes back for everyone who hid it.
inline std::string currentRowId(std::string id) {
    static const char* const kRenamedRows[][2] = {
        {"/GammaOS Toolbox", "/Thimsy Toolbox"},
        {"/Saved Data Utility (GammaOS)", "/Saved Data Utility (Thimsy)"},
        {"/Anbernic Button Opens Quick Menu", "/%s Button Opens Quick Menu"},
        {"/Search for Media Servers", "/Media Folders"},   // in Photo, Music and Video
    };
    for (const auto& row : kRenamedRows) {
        const size_t n = strlen(row[0]);
        const size_t at = id.find(row[0]);
        if (at != std::string::npos && (at + n == id.size() || id[at + n] == '/')) id.replace(at, n, row[1]);
    }
    return id;
}

// Whether the platform leaves the static data category `id` no row at all. `itemCount` is its static
// rows; `rowLeft(i)` answers whether the platform checks (ps3DataRowAvailable, a supported binding, a
// submenu with a row) leave row i. The user's hides and the theme do not count: a category the user
// emptied still shows, empty. A category with no static rows, and the ones buildPs3Cats adds runtime
// rows to (Game's systems, the music, photo and video libraries), are never platform-empty.
template <typename RowLeft>
inline bool catPlatformEmpty(const char* id, int itemCount, RowLeft rowLeft) {
    if (!id || itemCount <= 0) return false;
    if (!strcmp(id, "game") || !strcmp(id, "music") || !strcmp(id, "photo") || !strcmp(id, "video"))
        return false;
    for (int i = 0; i < itemCount; i++)
        if (rowLeft(i)) return false;
    return true;
}

// The columns that show: the categories the user left Shown (`shown(i)`) that the platform does not
// empty (`unlisted(i)`). Home Categories' last-visible rule and buildPs3Cats' anti-lockout count these.
template <typename Shown, typename Unlisted>
inline int visibleColumns(int count, Shown shown, Unlisted unlisted) {
    int n = 0;
    for (int i = 0; i < count; i++)
        if (shown(i) && !unlisted(i)) n++;
    return n;
}

// Home Categories' reorder: the mCatOrder index the category at `idx` swaps with when moved by `dir`
// (-1 up, +1 down), stepping over the categories the editor does not list (`unlisted(j)`: platform-
// empty, kept in mCatOrder for an image that has them); -1 when there is no listed neighbour that way
// (either end) or the arguments are out of range.
template <typename Unlisted>
inline int reorderTarget(int count, int idx, int dir, Unlisted unlisted) {
    if (idx < 0 || idx >= count || (dir != -1 && dir != 1)) return -1;
    for (int j = idx + dir; j >= 0 && j < count; j += dir)
        if (!unlisted(j)) return j;
    return -1;
}

}  // namespace menurows
}  // namespace android
