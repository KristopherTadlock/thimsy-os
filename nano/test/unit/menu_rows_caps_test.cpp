// Rows show only where their backend is in the image (Linux parity plan item 6; NanoMenuRowRules.h;
// docs/linux/DECISIONS.md CU-ROWS-1 to 3): the row gates with each capability false and with
// all true (the firmware's answers: Android unchanged), Quick Resume's stored switch, and the Home
// Categories rules for a category the platform leaves no row. Plain C++: also built and run on the host.

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "NanoMenuRowRules.h"

using namespace android::menurows;

namespace {

// RowCaps with every capability true but the one named false ("" for all true).
RowCaps capsWithout(const std::string& off) {
    RowCaps c;
    if (off == "QuickResume") c.quickResume = false;
    if (off == "KeepRunning") c.keepRunning = false;
    if (off == "WebBrowser") c.webBrowser = false;
    if (off == "AppOrientation") c.appOrientation = false;
    if (off == "SlideSwitch") c.slideSwitch = false;
    if (off == "MouseMode") c.mouseMode = false;
    if (off == "Wifi") c.wifi = false;
    if (off == "DebugPassword") c.debugPassword = false;
    return c;
}

const char* const kCaps[] = {"QuickResume", "KeepRunning", "WebBrowser", "AppOrientation", "SlideSwitch", "MouseMode",
                             "Wifi", "DebugPassword"};

// The Home Categories order as mCatOrder holds it: id, Shown.
using Order = std::vector<std::pair<std::string, bool>>;

// Whether the entry at i is platform-empty, for a set of ids.
struct EmptyIds {
    const Order& order;
    std::vector<std::string> ids;
    bool operator()(int i) const {
        for (const std::string& id : ids)
            if (order[i].first == id) return true;
        return false;
    }
};

}  // namespace

// ---- The row gates ----

// Every capability: every gated row shows.
TEST(MenuRowsCaps, AllCapsShowEveryRow) {
    const RowCaps all;
    for (const char* row : {"Quick Resume", "Internet Browser", "Internet Search", "Default Browser",
                            "Internet Connection", "Internet Connection Settings"})
        EXPECT_TRUE(featureRowShown(row, all)) << row;
    EXPECT_TRUE(quickResumeSwitchShown(all));
    EXPECT_TRUE(keepRunningOffered(all));
    EXPECT_TRUE(backgroundKept(true, all));
    EXPECT_TRUE(appOrientationRowShown(true, all));
    EXPECT_TRUE(slideBehaviourShown(false, all));
    EXPECT_TRUE(browserActions(all));
    EXPECT_TRUE(quickResumeOn(true, all));
}

// Without Cap::QuickResume: Game Settings' row, Quick Menu > Device's row, R1 and the indicator go.
TEST(MenuRowsCaps, QuickResumeRowsNeedTheCap) {
    const RowCaps c = capsWithout("QuickResume");
    EXPECT_FALSE(featureRowShown("Quick Resume", c));
    EXPECT_FALSE(quickResumeSwitchShown(c));
    // Only its rows: the browser rows stay.
    EXPECT_TRUE(featureRowShown("Internet Browser", c));
}

// Without Cap::QuickResume the stored switch is ignored: on (the default) reads off, so no launch
// primes a resume and the boot resume does not run; the stored value is not rewritten here.
TEST(MenuRowsCaps, QuickResumeStoredSwitchIgnoredWithoutTheCap) {
    EXPECT_FALSE(quickResumeOn(true, capsWithout("QuickResume")));
    EXPECT_FALSE(quickResumeOn(false, capsWithout("QuickResume")));
    EXPECT_TRUE(quickResumeOn(true, RowCaps{}));
    EXPECT_FALSE(quickResumeOn(false, RowCaps{}));   // the user's Off still wins with the Cap
}

// Without Cap::KeepRunning: the option is not offered and a listed app is not kept.
TEST(MenuRowsCaps, KeepRunningNeedsTheCap) {
    const RowCaps c = capsWithout("KeepRunning");
    EXPECT_FALSE(keepRunningOffered(c));
    EXPECT_FALSE(backgroundKept(true, c));   // a stale background_pkgs from an Android card
    EXPECT_FALSE(backgroundKept(false, RowCaps{}));   // not listed: closed, as before
}

// Without Cap::WebBrowser: the three Network rows go and launchUrl / the chooser do nothing.
TEST(MenuRowsCaps, BrowserRowsNeedTheCap) {
    const RowCaps c = capsWithout("WebBrowser");
    for (const char* row : {"Internet Browser", "Internet Search", "Default Browser"})
        EXPECT_FALSE(featureRowShown(row, c)) << row;
    EXPECT_FALSE(browserActions(c));
    EXPECT_TRUE(featureRowShown("Quick Resume", c));
}

// Without Cap::Wifi: the Wi-Fi switch and its networks go; what a wired network needs too stays.
TEST(MenuRowsCaps, WifiRowsNeedTheCap) {
    const RowCaps c = capsWithout("Wifi");
    for (const char* row : {"Internet Connection", "Internet Connection Settings"})
        EXPECT_FALSE(featureRowShown(row, c)) << row;
    for (const char* row : {"Internet Connection Test", "Settings and Connection Status List",
                            "Network Settings", "Network Shares", "System Update", "Internet Browser"})
        EXPECT_TRUE(featureRowShown(row, c)) << row;
}

// Debugging Password is Linux's (CU-DEBUG-PASSWORD-1): without the cap it goes, its neighbours stay.
TEST(MenuRowsCaps, DebuggingPasswordNeedsTheCap) {
    const RowCaps c = capsWithout("DebugPassword");
    EXPECT_FALSE(featureRowShown("Debugging Password", c));
    for (const char* row : {"USB Debugging", "Wireless Debugging", "Show Touches"})
        EXPECT_TRUE(featureRowShown(row, c)) << row;
}

// Without Cap::AppOrientation: neither Screen Orientation row; with it, only over an app.
TEST(MenuRowsCaps, AppOrientationNeedsTheCapAndAnApp) {
    EXPECT_FALSE(appOrientationRowShown(true, capsWithout("AppOrientation")));
    EXPECT_FALSE(appOrientationRowShown(false, RowCaps{}));
}

// Quick Menu > Controller's Mouse Mode (CU-ARCD-PAD-MENUS-5): over an app or game, where the platform
// offers it (Linux, not over its browser; Android never) and something answers the switch.
TEST(MenuRowsCaps, MouseModeNeedsAnAppThePlatformAndTheCap) {
    EXPECT_TRUE(mouseModeRowShown(true, true, RowCaps{}));
    EXPECT_FALSE(mouseModeRowShown(false, true, RowCaps{}));   // at the home
    EXPECT_FALSE(mouseModeRowShown(true, false, RowCaps{}));   // Android; Linux's browser
    EXPECT_FALSE(mouseModeRowShown(true, true, capsWithout("MouseMode")));   // no thimsy-padd
}

// Quick Menu > Controller's D-pad Direction (CU-DPAD-AXIS).
TEST(MenuRowsCaps, DpadDirectionOverAGameOrKeptAtTheHome) {
    EXPECT_TRUE(dpadAxisRowShown(true, true, true, true));
    EXPECT_TRUE(dpadAxisRowShown(true, true, true, false));
    EXPECT_FALSE(dpadAxisRowShown(false, true, true, true));    // both sticks, or no pad service
    EXPECT_FALSE(dpadAxisRowShown(true, true, false, false));   // the browser, Mouse Mode
    EXPECT_FALSE(dpadAxisRowShown(true, false, true, true));    // at the home a game's start would undo it
    EXPECT_TRUE(dpadAxisRowShown(true, false, true, false));
}

// Slide Behaviour needs both: no_slide unset and Cap::SlideSwitch.
TEST(MenuRowsCaps, SlideBehaviourNeedsNoSlideUnsetAndTheCap) {
    EXPECT_FALSE(slideBehaviourShown(false, capsWithout("SlideSwitch")));
    EXPECT_FALSE(slideBehaviourShown(true, RowCaps{}));
    EXPECT_FALSE(slideBehaviourShown(true, capsWithout("SlideSwitch")));
}

// Each capability false hides only its own rows.
TEST(MenuRowsCaps, EachCapHidesOnlyItsRows) {
    for (const char* off : kCaps) {
        const RowCaps c = capsWithout(off);
        const std::string o = off;
        EXPECT_EQ(featureRowShown("Quick Resume", c), o != "QuickResume") << off;
        EXPECT_EQ(quickResumeSwitchShown(c), o != "QuickResume") << off;
        EXPECT_EQ(featureRowShown("Internet Search", c), o != "WebBrowser") << off;
        EXPECT_EQ(keepRunningOffered(c), o != "KeepRunning") << off;
        EXPECT_EQ(appOrientationRowShown(true, c), o != "AppOrientation") << off;
        EXPECT_EQ(slideBehaviourShown(false, c), o != "SlideSwitch") << off;
        EXPECT_EQ(mouseModeRowShown(true, true, c), o != "MouseMode") << off;
        EXPECT_EQ(featureRowShown("Internet Connection", c), o != "Wifi") << off;
        EXPECT_EQ(featureRowShown("Debugging Password", c), o != "DebugPassword") << off;
        // A row no capability gates always shows.
        EXPECT_TRUE(featureRowShown("System Information", c)) << off;
    }
    EXPECT_TRUE(featureRowShown(nullptr, capsWithout("WebBrowser")));
}

// ---- Home Categories ----

// Network is platform-empty only when every row is gone; one row left keeps it.
TEST(MenuRowsCaps, NetworkEmptyOnlyWhenEveryRowIsGone) {
    EXPECT_TRUE(catPlatformEmpty("network", 3, [](int) { return false; }));
    EXPECT_FALSE(catPlatformEmpty("network", 3, [](int i) { return i == 2; }));
    EXPECT_FALSE(catPlatformEmpty("network", 3, [](int i) { return i == 0; }));
    // A category with no static rows is never platform-empty.
    EXPECT_FALSE(catPlatformEmpty("network", 0, [](int) { return false; }));
    EXPECT_FALSE(catPlatformEmpty(nullptr, 3, [](int) { return false; }));
}

// Game, music, photo and video get runtime rows: never platform-empty, even with no static row left.
TEST(MenuRowsCaps, RuntimeRowCategoriesNeverEmpty) {
    for (const char* id : {"game", "music", "photo", "video"})
        EXPECT_FALSE(catPlatformEmpty(id, 4, [](int) { return false; })) << id;
    EXPECT_TRUE(catPlatformEmpty("settings", 4, [](int) { return false; }));
}

// An unlisted (platform-empty) category does not count as a visible column, Shown or not.
TEST(MenuRowsCaps, UnlistedCategoryIsNotAVisibleColumn) {
    const Order order = {{"game", false}, {"network", true}, {"settings", true}};
    const auto shown = [&](int i) { return order[i].second; };
    EXPECT_EQ(visibleColumns((int)order.size(), shown, EmptyIds{order, {}}), 2);
    EXPECT_EQ(visibleColumns((int)order.size(), shown, EmptyIds{order, {"network"}}), 1);
    // Only Network Shown and it unlisted: no column (buildPs3Cats' anti-lockout forces Game).
    const Order lone = {{"game", false}, {"network", true}};
    EXPECT_EQ(visibleColumns((int)lone.size(), [&](int i) { return lone[i].second; },
                             EmptyIds{lone, {"network"}}), 0);
}

// Reorder steps over an unlisted category both ways and stops at either end.
TEST(MenuRowsCaps, ReorderStepsOverAnUnlistedCategory) {
    const Order order = {{"game", true}, {"network", true}, {"settings", true}, {"video", true}};
    const EmptyIds net{order, {"network"}};
    const int n = (int)order.size();
    EXPECT_EQ(reorderTarget(n, 0, +1, net), 2);    // Game down: past Network to Settings
    EXPECT_EQ(reorderTarget(n, 2, -1, net), 0);    // Settings up: past Network to Game
    EXPECT_EQ(reorderTarget(n, 2, +1, net), 3);    // a listed neighbour: the next index
    EXPECT_EQ(reorderTarget(n, 0, -1, net), -1);   // the top: no move
    EXPECT_EQ(reorderTarget(n, 3, +1, net), -1);   // the bottom: no move
    // Nothing unlisted: the neighbour, as before.
    const EmptyIds none{order, {}};
    EXPECT_EQ(reorderTarget(n, 0, +1, none), 1);
    EXPECT_EQ(reorderTarget(n, 2, -1, none), 1);
    // Only unlisted entries beyond: no move.
    const Order tail = {{"game", true}, {"network", true}};
    EXPECT_EQ(reorderTarget((int)tail.size(), 0, +1, EmptyIds{tail, {"network"}}), -1);
    // Out of range and a zero step: no move.
    EXPECT_EQ(reorderTarget(n, -1, +1, none), -1);
    EXPECT_EQ(reorderTarget(n, n, -1, none), -1);
    EXPECT_EQ(reorderTarget(n, 1, 0, none), -1);
}

// ---- Rows the user hid, saved under an old name (hiddenItems in nano_categories.json) ----

// "Search for Media Servers" is "Media Folders": it stays hidden in each category it was hidden in.
TEST(MenuRowsCaps, HiddenMediaServersRowIsMediaFolders) {
    EXPECT_EQ(currentRowId("photo/Search for Media Servers"), "photo/Media Folders");
    EXPECT_EQ(currentRowId("music/Search for Media Servers"), "music/Media Folders");
    EXPECT_EQ(currentRowId("video/Search for Media Servers"), "video/Media Folders");
}

// The rows renamed before it, one of them a submenu with a hidden row of its own.
TEST(MenuRowsCaps, RowsRenamedEarlierStayHidden) {
    EXPECT_EQ(currentRowId("settings/GammaOS Toolbox"), "settings/Thimsy Toolbox");
    EXPECT_EQ(currentRowId("settings/GammaOS Toolbox/Anbernic Button Opens Quick Menu"),
              "settings/Thimsy Toolbox/%s Button Opens Quick Menu");
    EXPECT_EQ(currentRowId("game/Saved Data Utility (GammaOS)"), "game/Saved Data Utility (Thimsy)");
}

// Today's ids, and one that only begins like an old name, stay as they are.
TEST(MenuRowsCaps, OtherHiddenRowsKeepTheirIds) {
    for (const char* id : {"photo/Media Folders", "video/Playlists", "settings/Theme Settings",
                           "photo/Search for Media Servers Nearby", ""})
        EXPECT_EQ(currentRowId(id), id);
}
