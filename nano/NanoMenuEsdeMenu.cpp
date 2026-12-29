// GammaOS Nano - ES-DE start menu (the options menu opened with the Start/menu button when
// the ES-DE home theme is active). Additive and gated on mEsdeTheme; inert for XMB/DSi/Minima.
//
// Mirrors ES-DE's GuiMenu UI-settings subset in ES-DE's own row order: THEME, THEME VARIANT,
// THEME COLOR SCHEME, THEME FONT SIZE, THEME ASPECT RATIO. Each row shows the current value
// (upper-cased like ES-DE's menu); Left/Right cycle it in
// place, A opens a full-list picker, and choosing a value writes the persist.gammaos.nano.esde.*
// prop and live-reloads the theme through ensureEsdeTheme(). The panel geometry is expressed in
// fractions of the screen so it scales to any panel, matching ES-DE's MenuComponent.
#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoEsdeTheme.h"
#include "NanoEsdeMenuInk.h"   // the text on the selected row
#include "NanoI18n.h"
#include "NanoUtf8Case.h"
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoMenuDrm.h"       // sDrmRotMat
#include "NanoVideo.h"         // NanoVideo::probe for a game's video
#include "NanoJson.h"          // njson: themes.json parsing
#include "NanoLaunch.h"        // isValidRepoName
#include "NanoManual.h"        // nanomanual::kindOf: the manuals the reader opens
#include "NanoPlatform.h"      // Cap::Applications: the APPLICATIONS row (CU-REG-NANO)
#include "NanoEsdeThemeDownload.h"   // nanoesdedl: the theme list and install steps (CU-ESDE-THEMES)
#include "NanoArchive.h"       // nanoarc::extract: a theme zip
#include "NanoOskText.h"   // wipe: the typed text may be a password
#include "platform/seams/FileOps.h"  // the installer's folders (CU-HTTP-SEAM)
#include "platform/seams/Http.h"     // the list and zip downloads (CU-HTTP-SEAM)

#include <cutils/properties.h>
#include <utils/SystemClock.h>
#include <log/log.h>

#include <dirent.h>
#include <linux/input.h>
#include <linux/input.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <GLES2/gl2.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace android {

// The five ES-DE theme-option rows on the root page. Kept in one table so the renderer and the
// input handlers agree on order, labels and the prop each row writes.
struct EsdeMenuRowDef { const char* label; const char* prop; };
// Row order matches ES-DE's UI Settings menu: theme, variant, colour scheme, font size, aspect
// ratio (ES-DE also has Theme Transitions and Theme Language below these, which nano does not
// implement yet).
static const EsdeMenuRowDef kEsdeMenuRows[] = {
    {"THEME",              "persist.gammaos.nano.esde.themeset"},
    {"THEME VARIANT",      "persist.gammaos.nano.esde.variant"},
    {"THEME COLOR SCHEME", "persist.gammaos.nano.esde.colorscheme"},
    {"THEME FONT SIZE",    "persist.gammaos.nano.esde.fontsize"},
    {"THEME ASPECT RATIO", "persist.gammaos.nano.esde.aspectratio"},
};
static const int kEsdeMenuRowCount = (int)(sizeof(kEsdeMenuRows) / sizeof(kEsdeMenuRows[0]));

// Below the theme-option rows the root page carries nano action rows (A only): the focused
// platform's settings, GAME SYSTEMS and BOXART SCRAPER (each opens that settings screen over the
// ES-DE home), APPLICATIONS (an app launcher) and NANO SETTINGS (hands off to the XMB menu stack).
// Row 0 is the theme downloader. Naming the indices keeps the renderer and the input handlers in
// agreement instead of scattering raw +1/+2 offsets (which broke every time a row was inserted).
static const int kEsdeRowPlatform     = kEsdeMenuRowCount + 1;
static const int kEsdeRowSystems      = kEsdeMenuRowCount + 2;
static const int kEsdeRowScraper      = kEsdeMenuRowCount + 3;
// APPLICATIONS shows only where the platform has an applications list (Cap::Applications; E-21,
// CU-REG-NANO: Linux's once APPS lists its ports and apps). Hidden, the rows after it move up one.
static bool esdeAppsRowShown() { return nanoplat::get().has(nanoplat::Cap::Applications); }
static int esdeRowApps() { return esdeAppsRowShown() ? kEsdeMenuRowCount + 4 : -1; }
static int esdeRowNanoSettings() { return kEsdeMenuRowCount + (esdeAppsRowShown() ? 5 : 4); }
static int esdeRootRows() { return kEsdeMenuRowCount + (esdeAppsRowShown() ? 6 : 5); }

// ES-DE menu colors are a GLOBAL scheme (dark/darkred/light in ViewController::setMenuColors),
// NOT theme-driven, so the panel looks the same across every theme. Mirror all three with their
// exact constants, selected by persist.gammaos.nano.esde.menucolorscheme (default dark, matching
// ES-DE's own default). The selected row is a solid bar in the accent of Minima and the Quick Menu
// (ACCENT: NanoMenu::minimaAccent, Theme Settings > Colour), with text that reads on it (barInk). The
// light and darkred schemes keep ES-DE's own selector and never brighten the row.
// A Background Colour (persist.gammaos.nano.minima.bg) replaces the frame, with text dark or light to
// read on it.
struct EsdeMenuCol {
    float frame[3], title, prim, sec, sel[3], sep[3];
    bool accentBar;   // sel is the accent
};
static EsdeMenuCol esdeMenuColors(const float (&accent)[3]) {
    char bg[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.minima.bg", bg, "none");
    unsigned int br = 0, bgg = 0, bb = 0;
    if (strlen(bg) >= 6 && sscanf(bg, "%2x%2x%2x", &br, &bgg, &bb) == 3) {
        const float r = br / 255.0f, g = bgg / 255.0f, b = bb / 255.0f;
        const bool light = 0.299f * r + 0.587f * g + 0.114f * b > 0.55f;
        auto shade = [](float c, float k) { return std::max(0.0f, std::min(1.0f, c * k)); };
        auto lift = [](float c, float d) { return std::max(0.0f, std::min(1.0f, c + d)); };
        if (light)
            return {{r, g, b}, 0.33f, 0.40f, 0.47f, {accent[0], accent[1], accent[2]},
                    {shade(r, 0.88f), shade(g, 0.88f), shade(b, 0.88f)}, true};
        return {{r, g, b}, 0.56f, 0.62f, 0.68f, {accent[0], accent[1], accent[2]},
                {lift(r, 0.09f), lift(g, 0.09f), lift(b, 0.09f)}, true};
    }
    char msch[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.menucolorscheme", msch, "dark");
    auto hx = [](int v) { return v / 255.0f; };
    // ES-DE ViewController::setMenuColors: separators are 0xC6C7C6 (light) / 0x303030 (dark, darkred).
    if (!strcmp(msch, "light"))                   // 0xEFEFEF / 0x555555 / 0x777777 / 0x888888 / 0xFFFFFF
        return {{hx(0xEF), hx(0xEF), hx(0xEF)}, hx(0x55), hx(0x77), hx(0x88), {1.0f, 1.0f, 1.0f}, {hx(0xC6), hx(0xC7), hx(0xC6)}, false};
    if (!strcmp(msch, "darkred"))                 // dark frame/text, 0x461816 selector
        return {{hx(0x19), hx(0x19), hx(0x19)}, hx(0x90), hx(0x80), hx(0x93), {hx(0x46), hx(0x18), hx(0x16)}, {hx(0x30), hx(0x30), hx(0x30)}, false};
    // dark (default): 0x191919 / 0x909090 / 0x808080 / 0x939393, and the accent for ES-DE's 0x000000
    return {{hx(0x19), hx(0x19), hx(0x19)}, hx(0x90), hx(0x80), hx(0x93), {accent[0], accent[1], accent[2]}, {hx(0x30), hx(0x30), hx(0x30)}, true};
}

// ES-DE displays an aspect ratio the same as its key except that a "<ratio>_vertical" key is
// shown as "<ratio> vertical" (see ThemeData::sSupportedAspectRatios). Mirror that so the menu
// reads "5:3 vertical" rather than the raw "5:3_vertical".
static std::string esdeAspectDisplay(const std::string& key) {
    const std::string suf = "_vertical";
    if (key.size() > suf.size() && key.compare(key.size() - suf.size(), suf.size(), suf) == 0) {
        char buf[96];
        snprintf(buf, sizeof(buf), trDyn("%s vertical"), key.substr(0, key.size() - suf.size()).c_str());
        return buf;
    }
    return key;
}

// ES-DE's menu renders every option value in upper case; the theme name additionally shows its
// directory hyphens as spaces ("art-book-next" -> "ART BOOK NEXT"). This formats the DISPLAY string
// only - the raw value (opts.first) is left intact for prop matching.
static std::string esdeMenuDisplay(std::string s, bool themeName) {
    if (themeName)
        for (auto& c : s) if (c == '-') c = ' ';
    return nanoUtf8Upper(s);
}

// ES-DE spells out the two extreme font-size keys in its menus (ThemeData sSupportedFontSizes:
// x-large -> "extra large", x-small -> "extra small"); every other key shows verbatim. Mirror
// that mapping before upper-casing so the row reads "EXTRA LARGE" rather than "X-LARGE".
static std::string esdeFontSizeDisplay(const std::string& key) {
    if (key == "x-large") return trDyn("EXTRA LARGE");
    if (key == "x-small") return trDyn("EXTRA SMALL");
    return esdeMenuDisplay(key, false);
}

// Build the option list (value + display label) and current index for a root row. Values come
// from the parsed capabilities of the active set (variants/colorSchemes/fontSizes) or, for the
// THEME row, the enumerated installed sets. Returns the current selected index (>=0).
int NanoMenu::esdeMenuOptionCtx(int row, std::string& label, std::string& prop,
                                std::vector<std::pair<std::string, std::string>>& opts) {
    opts.clear();
    if (row < 0 || row >= kEsdeMenuRowCount) { label.clear(); prop.clear(); return 0; }
    label = kEsdeMenuRows[row].label;
    prop = kEsdeMenuRows[row].prop;
    const nanoesde::Capabilities& caps = mEsdeDoc.capabilities();
    // OA-37: while the default stands in for a missing chosen set, the option rows are that set's:
    // they are greyed out (no options), so the stand-in's options never overwrite the set's own.
    if (row > 0 && !mEsdeMissingSet.empty()) return 0;

    if (row == 0) {                                   // THEME: installed sets
        // ES-DE labels a set by its <themeName> ("Slate"), not the directory ("slate-es-de").
        for (auto& s : mEsdeInstalled) {
            const std::string& tn = s.caps.themeName;
            opts.push_back({s.name, tn.empty() ? esdeMenuDisplay(s.name, true)
                                               : esdeMenuDisplay(tn, false)});
        }
        // OA-37: a chosen set that is not installed (the default stands in for it) stays the selection.
        bool listed = mEsdeMissingSet.empty();
        for (const auto& o : opts) if (o.first == mEsdeMissingSet) listed = true;
        if (!listed) opts.push_back({mEsdeMissingSet, esdeMenuDisplay(mEsdeMissingSet, true)});
    } else if (row == 1) {                            // VARIANT
        // ES-DE lists only selectable variants; trigger-only override variants (selectable=false)
        // never appear in the menu (ThemeData parseThemeCapabilities / GuiMenu).
        for (auto& v : caps.variants) {
            if (!v.selectable) continue;
            opts.push_back({v.name, esdeMenuDisplay(v.label.empty() ? v.name : v.label, false)});
        }
    } else if (row == 2) {                            // COLOR SCHEME
        for (auto& c : caps.colorSchemes)
            opts.push_back({c.name, esdeMenuDisplay(c.label.empty() ? c.name : c.label, false)});
    } else if (row == 3) {                            // FONT SIZE
        for (auto& f : caps.fontSizes) opts.push_back({f, esdeFontSizeDisplay(f)});
    } else if (row == 4) {                            // ASPECT RATIO ("automatic" + declared)
        opts.push_back({"automatic", trDyn("AUTOMATIC")});
        for (auto& a : caps.aspectRatios) {
            if (a == "automatic") continue;           // de-dupe: a theme may also declare it
            opts.push_back({a, esdeMenuDisplay(esdeAspectDisplay(a), false)});
        }
    }

    // Current value from the prop (THEME uses the loaded set name).
    std::string cur;
    if (row == 0) {
        cur = mEsdeSetName;
    } else {
        char buf[PROPERTY_VALUE_MAX] = {0};
        property_get(prop.c_str(), buf, row == 4 ? "automatic" : "");
        cur = buf;
    }
    for (int i = 0; i < (int)opts.size(); i++)
        if (opts[i].first == cur) return i;
    return 0;
}

// Enumerate installed theme sets (a dir under a theme root with a capabilities.xml). Data root
// wins over the system root. Cheap (one XML per set via parseCapabilities); run on menu open and
// after an install, never per frame.
void NanoMenu::esdeMenuEnumerateInstalled() {
    mEsdeInstalled.clear();
    const std::string roots[] = {nanoesdedl::kThemeRoot, nanoesdedl::kSystemThemeRoot, esdeDataDir() + "/themes"};
    for (const std::string& root : roots) {
        DIR* d = opendir(root.c_str());
        if (!d) continue;
        for (dirent* e = readdir(d); e; e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::string dir = std::string(root) + "/" + e->d_name;
            // Read here, on the menu's thread: a plain file of a sane size only (the sets' own are a few KB).
            struct stat st;
            if (stat((dir + "/capabilities.xml").c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (1 << 20)) continue;
            bool dup = false;
            for (auto& s : mEsdeInstalled) if (s.name == e->d_name) { dup = true; break; }
            if (dup) continue;                        // data root already provided this name
            EsdeInstalledSet s;
            s.dir = dir; s.name = e->d_name;
            s.caps = nanoesde::Theme::parseCapabilities(dir);
            mEsdeInstalled.push_back(std::move(s));
        }
        closedir(d);
    }
    std::sort(mEsdeInstalled.begin(), mEsdeInstalled.end(),
              [](const EsdeInstalledSet& a, const EsdeInstalledSet& b) {
                  std::string la = a.name, lb = b.name;
                  for (auto& c : la) c = tolower((unsigned char)c);
                  for (auto& c : lb) c = tolower((unsigned char)c);
                  return la < lb;
              });
}

void NanoMenu::esdeMenuOpen() {
    cancelPendingLaunch();           // a deferred A press would land on a menu row
    esdeMissingSetRecheck("theme menu opened");   // OA-37: a chosen set that is back loads now
    ensureEsdeTheme();               // make sure caps reflect the current set
    esdeMenuEnumerateInstalled();
    mEsdeMenuActive = true;
    mEsdeMenuClosing = false;
    mEsdeMenuPage = ESDE_PG_ROOT;
    mEsdeMenuSel = 0;
    mEsdeMenuScroll = 0;
    mEsdeMenuAnim = 0.0f;
    mDisplayDirty = true;
}

void NanoMenu::esdeMenuClose() {
    cancelPendingLaunch();           // a deferred menu choice would land on the home
    mEsdeMenuClosing = true;         // render keeps drawing during the fade-out
    mEsdeMenuActive = false;
    mDisplayDirty = true;
}

// Write a chosen value and live-reload. Clearing mEsdeLoaded defeats ensureEsdeTheme's
// themeset-only early-out so a variant/colorScheme/aspect/font change actually reparses.
void NanoMenu::esdeMenuApplyOption(const char* prop, const std::string& value) {
    property_set(prop, value.c_str());
    mEsdeLoaded = false;
    ensureEsdeTheme();
    mEsdeInGamelist = false;         // layout may have changed; return to the system view
    mEsdeCamCursor = -1;             // resnap the carousel to the reloaded set
    mEsdeOtherViewAnim = EsdeViewAnim();
    mDisplayDirty = true;
}

// Number of rows on the current page. The root page is the downloader row (0), the five option
// rows, then the Nano Settings row (last); the downloader page lists the fetched themes; a picker
// lists its options.
int NanoMenu::esdeMenuPageRows() {
    if (mEsdeMenuPage == ESDE_PG_ROOT) return esdeRootRows();
    if (mEsdeMenuPage == ESDE_PG_DOWNLOADER) {
        std::lock_guard<std::mutex> lk(mEsdeDl->mu);
        return (int)mEsdeDl->list.size();
    }
    if (mEsdeMenuPage == ESDE_PG_APPS) {
        if (mEsdeAppOrder.at.size() != mAppEntries.size()) esdeMenuSortApps(std::string());   // the list was read again
        return (int)mEsdeAppOrder.at.size();
    }
    return (int)mEsdeMenuPickOpts.size();
}

void NanoMenu::esdeMenuMove(int dir) {
    mTouch.stopFling();
    int n = esdeMenuPageRows();
    if (n <= 0) return;
    mEsdeMenuSel = ((mEsdeMenuSel + dir) % n + n) % n;
    mDisplayDirty = true;
}

// Left/Right on the root page cycle the focused option's value in place and apply immediately
// (ES-DE OptionListComponent inline < > behavior). The downloader row (0) is not cyclable.
void NanoMenu::esdeMenuCycle(int dir) {
    if (!mEsdeMenuActive) return;                           // fading out: nothing is chosen any more
    if (mEsdeMenuPage != ESDE_PG_ROOT) { esdeMenuMove(dir); return; }
    if (mEsdeMenuSel == 0) return;                          // THEME DOWNLOADER row
    if (mEsdeMenuSel >= kEsdeRowPlatform) return;           // the action rows (A-only)
    int optRow = mEsdeMenuSel - 1;
    std::string label, prop;
    std::vector<std::pair<std::string, std::string>> opts;
    int cur = esdeMenuOptionCtx(optRow, label, prop, opts);
    if (opts.size() < 2) return;
    int next = ((cur + dir) % (int)opts.size() + (int)opts.size()) % (int)opts.size();
    esdeMenuApplyOption(prop.c_str(), opts[next].first);
    if (optRow == 0) esdeMenuEnumerateInstalled();  // THEME change re-enumerates sets
    mDisplayDirty = true;
}

// A: on root, open the downloader or the focused option's full-list picker; on a picker, commit;
// on the downloader, install the selected theme.
void NanoMenu::esdeMenuSelect() {
    if (mEsdeMenuPage == ESDE_PG_ROOT) {
        if (mEsdeMenuSel == 0) {                     // open the theme downloader
            mEsdeMenuPage = ESDE_PG_DOWNLOADER;
            mEsdeMenuSel = 0; mEsdeMenuScroll = 0;
            bool empty;
            { std::lock_guard<std::mutex> lk(mEsdeDl->mu); empty = mEsdeDl->list.empty(); }
            if (empty && !mEsdeDl->fetching.load()) esdeDlStartFetch();
        } else if (mEsdeMenuSel == kEsdeRowPlatform || mEsdeMenuSel == kEsdeRowSystems
                   || mEsdeMenuSel == kEsdeRowScraper) {   // a game-settings screen over the home
            esdeOpenGameSettings(mEsdeMenuSel == kEsdeRowPlatform ? 0 : mEsdeMenuSel == kEsdeRowSystems ? 1 : 2);
            if (!mEsdeMenuActive) { mEsdeMenuReturn = true; mEsdeMenuReturnSel = mEsdeMenuSel; }
            return;
        } else if (mEsdeMenuSel == esdeRowApps()) {   // APPLICATIONS: open the app launcher list
            // With the Minima settings theme it is the Minima Applications grid, lent like the settings
            // screens; Back returns to this row.
            char stv[PROPERTY_VALUE_MAX] = {};
            property_get("persist.gammaos.nano.esde.settingstheme", stv, "xmb");
            if (!strcmp(stv, "minima")) {
                const int row = mEsdeMenuSel;
                openApplicationsView();
                if (applicationsViewOpen()) { mEsdeMenuReturn = true; mEsdeMenuReturnSel = row; }
                return;
            }
            if (mAppEntries.empty()) loadInstalledApps();
            mEsdeMenuPage = ESDE_PG_APPS;
            mEsdeMenuSel = 0; mEsdeMenuScroll = 0;
            esdeMenuSortApps(std::string());   // read here: a pin may have been made over a game, by the overlay
        } else if (mEsdeMenuSel == esdeRowNanoSettings()) {   // NANO SETTINGS: hand off to the XMB menus
            esdeOpenNanoSettings();
            return;
        } else {                                     // open an option picker
            int optRow = mEsdeMenuSel - 1;
            std::string label, prop;
            std::vector<std::pair<std::string, std::string>> opts;
            int cur = esdeMenuOptionCtx(optRow, label, prop, opts);
            if (opts.empty()) { mDisplayDirty = true; return; }
            mEsdeMenuPage = (EsdeMenuPage)(ESDE_PG_THEME + optRow);
            mEsdeMenuPickOpts = opts;
            mEsdeMenuPickProp = prop;
            mEsdeMenuPickTitle = label;
            mEsdeMenuSel = cur;
            mEsdeMenuScroll = 0;
        }
    } else if (mEsdeMenuPage == ESDE_PG_DOWNLOADER) {
        if (mEsdeDl->installing.load() || mEsdeDl->fetching.load()) { mDisplayDirty = true; return; }
        EsdeDlEntry e; bool ok = false, empty;
        {
            std::lock_guard<std::mutex> lk(mEsdeDl->mu);
            empty = mEsdeDl->list.empty();
            if (mEsdeMenuSel >= 0 && mEsdeMenuSel < (int)mEsdeDl->list.size()) {
                e = mEsdeDl->list[mEsdeMenuSel]; ok = true;
            }
        }
        if (empty) esdeDlStartFetch();               // no list (yet, or the last fetch failed): fetch it
        else if (ok && !e.installed) esdeDlStartInstall(e);
    } else if (mEsdeMenuPage == ESDE_PG_APPS) {      // app launcher: start the selected app
        const std::string pkg = esdeMenuAppPkg(mEsdeMenuSel);
        if (!pkg.empty()) {
            // Still booting: keep the menu up so the deferred retry selects this row again.
            if ((!mOverlayMode && !isLaunchReady()) || biosWorkerBusy()) { showLaunchBusyToast(); return; }
            esdeMenuClose();                         // dismiss the overlay before launching
            if (panelLaunch(pkg)) return;            // dual screen: on the Cube's screen
            launchInstalledApp(pkg, false);          // the cold-boot home must hand off, not just start it
        }
        return;
    } else {                                         // picker: commit the choice
        int i = mEsdeMenuSel;
        if (i >= 0 && i < (int)mEsdeMenuPickOpts.size()) {
            bool wasTheme = (mEsdeMenuPage == ESDE_PG_THEME);
            esdeMenuApplyOption(mEsdeMenuPickProp.c_str(), mEsdeMenuPickOpts[i].first);
            if (wasTheme) esdeMenuEnumerateInstalled();
        }
        mEsdeMenuSel = ((int)mEsdeMenuPage - (int)ESDE_PG_THEME) + 1;   // back onto the option row
        mEsdeMenuPage = ESDE_PG_ROOT;
        mEsdeMenuScroll = 0;
    }
    mDisplayDirty = true;
}

// B: from a picker or the downloader return to root; at the root, close the menu (as Start does).
void NanoMenu::esdeMenuBack() {
    if (mEsdeMenuPage == ESDE_PG_DOWNLOADER) {
        mEsdeMenuPage = ESDE_PG_ROOT; mEsdeMenuSel = 0; mEsdeMenuScroll = 0;
        mDisplayDirty = true;
    } else if (mEsdeMenuPage == ESDE_PG_APPS) {
        mEsdeMenuPage = ESDE_PG_ROOT; mEsdeMenuSel = std::max(esdeRowApps(), 0); mEsdeMenuScroll = 0;
        mDisplayDirty = true;
    } else if (mEsdeMenuPage != ESDE_PG_ROOT) {
        mEsdeMenuSel = ((int)mEsdeMenuPage - (int)ESDE_PG_THEME) + 1;
        mEsdeMenuPage = ESDE_PG_ROOT;
        mEsdeMenuScroll = 0;
        mDisplayDirty = true;
    } else {
        esdeMenuClose();
    }
}

// Y in Applications: the XMB's Add to / Remove from Android Games option, which ES-DE's menu has no
// option menu to hold. Only where the XMB has it (Android's apps).
void NanoMenu::esdeMenuToggleAndroidGame() {
    if (!nanoplat::get().has(nanoplat::Cap::SystemSettingsApp)) return;
    const AppEntry* app = mEsdeMenuPage == ESDE_PG_APPS ? esdeMenuApp(mEsdeMenuSel) : nullptr;
    if (!app || app->packageName == "org.thimsy.androidgames") return;
    androidGameToggle(app->packageName, app->label);
    mDisplayDirty = true;
}

// The left button (ES-DE's X) in Applications: Pin or Unpin, the button of the Minima grid's Pin.
void NanoMenu::esdeMenuTogglePin() {
    if (mEsdeMenuPage != ESDE_PG_APPS) return;
    toggleAppPin(esdeMenuAppPkg(mEsdeMenuSel));   // sorts this page again
}

// The app on a row of the menu's Applications page; null when there is none.
const NanoMenu::AppEntry* NanoMenu::esdeMenuApp(int row) const {
    if (row < 0 || row >= (int)mEsdeAppOrder.at.size()) return nullptr;
    const int i = mEsdeAppOrder.at[row];
    return i < (int)mAppEntries.size() ? &mAppEntries[i] : nullptr;
}
std::string NanoMenu::esdeMenuAppPkg(int row) const {
    const AppEntry* app = esdeMenuApp(row);
    return app ? app->packageName : std::string();
}

// The page's rows, pinned apps first. The highlight goes to the app KEEP, or stays on its row.
void NanoMenu::esdeMenuSortApps(const std::string& keep) {
    mEsdeAppOrder = esdeAppOrder();
    mEsdeMenuSel = listmove::highlightedRow(
            mEsdeAppOrder.at, [this](int i) { return mAppEntries[i].packageName; }, keep, mEsdeMenuSel);
    mDisplayDirty = true;
}

// Start, the Anbernic button or Home in the menu or a screen opened from it: back to the game list.
void NanoMenu::esdeMenuExitAll() {
    mAppsReturn = QsReturn(); mAppsSummoned = false;
    mEsdeMenuReturn = false;
    if (mPs3OptActive) closeXmbOpt();
    if (mPs3DlgActive) closePs3Dialog(false);
    mPs3Stack.clear();
    if (mEsdeMenuActive) esdeMenuClose();
    esdeApplySettingsTheme();
    mDisplayDirty = true;
}

// Back out of the last level of a screen opened from the menu: the menu again, on that row.
void NanoMenu::esdeMenuReopen() {
    const int sel = mEsdeMenuReturnSel;
    mEsdeMenuReturn = false;
    esdeApplySettingsTheme();
    esdeMenuOpen();
    if (sel >= 0 && sel < esdeMenuPageRows()) mEsdeMenuSel = sel;
}

// "Nano Settings" row: leave the ES-DE options overlay and hand off to the shared XMB menu stack,
// which the ES-DE home already renders (renderPs3Xmb) and navigates (mPs3Stack) when non-empty -
// the same path the power-hold Quick Menu uses. Push a small chooser with the two menus the built-in
// homes reach from their carousel: the Quick Menu (global actions) and the full Settings tree. Back
// pops the chooser and returns to the ES-DE home automatically (handleBack).
void NanoMenu::esdeOpenNanoSettings() {
    mEsdeMenuActive = false; mEsdeMenuClosing = false; mEsdeMenuAnim = 0.0f;
    if (!mPs3MenuBuilt) initPs3Menu();
    // Clean, top-level XMB state behind the pushed chooser (mirrors openQuickPowerMenu).
    mPs3Stack.clear();
    mPs3DlgActive = false; mPs3OptActive = false; mPs3BrightSlider = false;
    mMenuState = MENU_MAIN;
    int landIdx = (mPs3QuickCatIdx >= 0) ? mPs3QuickCatIdx
                : (mPs3SettingsCatIdx >= 0) ? mPs3SettingsCatIdx : 0;
    if (landIdx >= 0 && landIdx < (int)mPs3Cats.size()) {
        mPs3CatIdx = landIdx;
        mPs3CatItemSel[mPs3CatIdx] = 0;
    }
    mPs3ItemIdx = 0;
    mNdsAtRoot = false;
    Ps3Level lvl; lvl.title = "Nano Settings"; lvl.sel = 0;
    auto add = [&](const char* label, int catIdx, int icon) {
        if (catIdx < 0 || catIdx >= (int)mPs3Cats.size()) return;
        Ps3Item it; it.label = label; it.kind = PS3_CAT_SUBMENU; it.a = catIdx;
        it.iconTex = iconTexForIcon(icon); it.nmapTex = nmapForIcon(icon);
        it.iconR = it.iconG = it.iconB = 1.0f;
        lvl.items.push_back(it);
    };
    add("Quick Menu",    mPs3QuickCatIdx,    54);   // power glyph
    add("Full Settings", mPs3SettingsCatIdx, 44);   // settings glyph
    if (lvl.items.empty()) { mDisplayDirty = true; return; }   // no categories built -> stay on ES-DE
    mPs3Stack.push_back(lvl);
    mEsdeMenuReturn = true; mEsdeMenuReturnSel = mEsdeMenuSel;
    mNdsCamera = (float)ndsFocusSel(); mNdsScrubbing = false; mNdsFlingVel = 0.0f;
    esdeApplySettingsTheme();
    ps3Sfx(PS3_SFX_OK);
    mDisplayDirty = true;
}

// The platform row names the focused system ("N64 SETTINGS"), from its short name like ES-DE's own
// system names.
std::string NanoMenu::esdeMenuPlatformLabel() {
    esdeRebuildSysList();
    std::string name = trDyn("PLATFORM");
    if (mEsdeSysSel >= 0 && mEsdeSysSel < (int)mEsdeSysList.size()) {
        const XmbSystem& sys = mXmbSystems[mEsdeSysList[mEsdeSysSel]];
        name = sys.shortname.empty() ? sys.name : sys.shortname;
    }
    name = nanoUtf8Upper(name);
    char buf[160];
    snprintf(buf, sizeof(buf), trDyn("%s SETTINGS"), name.c_str());
    return buf;
}

// Settings Theme (persist.gammaos.nano.esde.settingstheme): with "minima", the ES-DE home lends its
// settings screens (the mPs3Stack levels) to the Minima theme. Like a live Home Theme switch this
// flips the theme flags in memory only; esdeSettingsThemeTick flips them back once the settings close.
void NanoMenu::esdeApplySettingsTheme() {
    if (!mEsdeTheme && !mEsdeSettingsMinima) return;
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.esde.settingstheme", v, "xmb");
    // The search view is never lent to Minima: it draws the same from the platform list and from Game
    // Options (item searchui52), so the ES-DE home keeps its own theme while the search is open.
    const bool want = !strcmp(v, "minima") && !mPs3Stack.empty() && !mGSearchActive;
    if (want == mEsdeSettingsMinima) return;
    mEsdeSettingsMinima = want;
    mEsdeTheme = !want;
    mMinimaTheme = want;
    if (want) mNdsAtRoot = false;   // Minima draws the pushed level, not its categories root
    mMinimaScroll = 0.0f; mMinimaSelAnim = 0.0f; mMinimaPrevDepth = -1;
    mMinimaSfxDepth = -1; mMinimaSfxSel = -1; mMinimaTransStart = 0;
    mDisplayDirty = true;
}

// Called every frame: back on the ES-DE home once the last settings level has closed.
void NanoMenu::esdeSettingsThemeTick() {
    if (mPs3Stack.empty()) mEsdeMenuReturn = false;   // left the screen some other way
    if (mEsdeSettingsMinima && mPs3Stack.empty() && !ndsInModal()) esdeApplySettingsTheme();
}

// A game or app has exited and Nano is the home again (the overlay raised as the launcher, Close
// Current App / Kill All, the native-game return): on the ES-DE home theme land on the ES-DE home
// itself, with no Nano level (Quick Menu, settings, Applications), dialog, option menu, keyboard or
// ES-DE menu left over from before the launch. The ES-DE system / game position is kept.
void NanoMenu::esdeReturnHome() {
    if (!mEsdeTheme && !mEsdeSettingsMinima) return;
    if (mOskActive) {
        mOskActive = false; mOsk.closing = false; mOsk.anim = 0.0f;
        mOskPasswordMode = false; mOskPlaintext = false;
        mOskPasswordPrompt.clear(); mOskPasswordCallback = nullptr; nanoosk::wipe(mOskQuery);
    }
    cancelFullScreenPickers();
    mPs3DlgActive = mPs3OptActive = mPs3DlgClosing = mPs3OptClosing = false;
    mPs3WizActive = mPs3BrightSlider = false;
    if (mGSearchActive) gsearchClose();
    if (mMenuState == MENU_WIFI) closeWifiScreen();
    else if (mMenuState == MENU_BT) closeBtScreen();
    mMenuState = MENU_MAIN;
    esdeOverlayCloseAll();
    mPs3Stack.clear();
    mQsReturn = QsReturn();
    mAppsReturn = QsReturn(); mAppsSummoned = false;
    mEsdeMenuReturn = false;
    mEsdeMenuActive = false; mEsdeMenuClosing = false; mEsdeMenuAnim = 0.0f;
    esdeApplySettingsTheme();   // back from the Minima settings theme to the ES-DE home
    mDisplayDirty = true;
}

// ------------------------------------------------------------------ render

void NanoMenu::esdeDrawMenuBackdrop(float a) {
    const float W = (float)mWidth, H = (float)mHeight;
    // Background behind the options panel. ES-DE (Window.cpp) snapshots the home on
    // menu-open, runs a 2-pass gaussian when MenuBlurBackground is set (its default) and
    // multiplies the result by a dimming factor: 0.80 for the dark / darkred schemes,
    // 0.60 for light. core.glsl multiplies the sampled colour by `dimming`, so 0.80 means
    // 80% brightness (NOT an 80% dim). Mirror that exactly rather than the old flat scrim.
    // persist.gammaos.nano.esde.menucolorscheme picks the scheme (dark default, as ES-DE);
    // persist.gammaos.nano.esde.menublur mirrors MenuBlurBackground (default on) and lets
    // the blur fall back to a plain dim on any GPU where the framebuffer readback fails.
    char msch[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.menucolorscheme", msch, "dark");
    const float dimBright = (!strcmp(msch, "light")) ? 0.60f : 0.80f;
    char mblurP[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.menublur", mblurP, "1");
    bool bgBlurred = false;
    if (mblurP[0] != '0') {
        // The copy of the screen is what costs, so the blurred picture is kept and taken again only when
        // the home below has changed (NanoMenuBackdrop.h). Without a copy to keep: in every frame.
        menubackdrop::View v;
        v.w = mWidth; v.h = mHeight;
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        std::copy(vp, vp + 4, v.port);
        std::copy(sDrmRotMat, sDrmRotMat + 4, v.turn);
        v.theme = mEsdeDocSerial;
        v.system = mEsdeSysSel; v.game = mEsdeGameSel; v.gamelist = mEsdeInGamelist;
        v.overApp = overAppScrim();
        const int64_t now = (int64_t)uptimeMillis();
        if (!mEsdeBackKeep.due(v, mEsdeUnderMoves, now)) {
            bgBlurred = true;
        } else {
            mEsdeBackKeep.forget();
            bgBlurred = captureGlass(0.0f, 0.0f, W, H);
            if (bgBlurred && copyGlassBlur(&mEsdeBackTex, &mEsdeBackW, &mEsdeBackH))
                mEsdeBackKeep.taken(v, mEsdeUnderMoves, now);
        }
        mEsdeBackDrawn = true;
    }
    if (bgBlurred) {
        // The blurred home is already in display sRGB, so no tonemap (tonemapOverride 0). Draw it
        // opaque, tinted down to dimBright, and fade with the open ease. radius 0 -> plain
        // full-screen quad, no rounded SDF.
        drawFrostedGlass(0.0f, 0.0f, W, H, 0.0f, dimBright, dimBright, dimBright,
                         1.0f, a, /*waveSpace=*/false, /*tonemapOverride=*/0.0f,
                         mEsdeBackKeep.have() ? mEsdeBackTex : 0, mEsdeBackW, mEsdeBackH);
    }
    if (!bgBlurred) {
        // Blur off or readback unavailable: ES-DE still dims, so lay the equivalent black
        // scrim at 1 - dimBright alpha (0.20 for dark, 0.40 for light).
        drawQuad(0, 0, W, H, 0.0f, 0.0f, 0.0f, (1.0f - dimBright) * a);
    }
}

void NanoMenu::esdeBackdropFree() {
    if (mEsdeBackTex) { glDeleteTextures(1, &mEsdeBackTex); mEsdeBackTex = 0; }
    mEsdeBackW = mEsdeBackH = 0;
    mEsdeBackKeep.forget();
}

void NanoMenu::esdeBackdropFrameEnd() {
    if (!mEsdeBackDrawn) esdeBackdropFree();
    mEsdeBackDrawn = false;
}

void NanoMenu::renderEsdeMenu() {
    // Ease the open/close animation (0..1). Closing decays to 0 then stops drawing.
    float step = 1.0f / 8.0f;
    if (mEsdeMenuActive) mEsdeMenuAnim = std::min(1.0f, mEsdeMenuAnim + step);
    else                 mEsdeMenuAnim = std::max(0.0f, mEsdeMenuAnim - step);
    if (mEsdeMenuAnim <= 0.001f && !mEsdeMenuActive) { mEsdeMenuClosing = false; return; }
    if (mEsdeMenuAnim < 1.0f) mDisplayDirty = true;
    float a = mEsdeMenuAnim;

    const float W = (float)mWidth, H = (float)mHeight;
    const bool vertical = H > W;
    const float unit = std::min(W, H);
    esdeDrawMenuBackdrop(a);

    const bool dl = (mEsdeMenuPage == ESDE_PG_DOWNLOADER);
    const bool apps = (mEsdeMenuPage == ESDE_PG_APPS);

    // Panel geometry (ES-DE MenuComponent, in screen fractions so it scales to any panel).
    float menuW = std::min(H * 1.05f, W * (vertical ? 0.94f : 0.90f));
    float titleH = unit * 0.11f;
    float rowH = unit * (dl ? 0.075f : 0.062f);        // downloader rows carry a second info line
    int rows = esdeMenuPageRows();
    float footerH = unit * (dl ? 0.10f : 0.06f);       // downloader footer holds a status/progress line
    float maxH = H * (vertical ? 0.70f : 0.80f);
    float listH = std::min((float)rows * rowH, maxH - titleH - footerH);
    int maxFit = rowH > 0 ? (int)(listH / rowH) : rows;
    if (maxFit < 1) maxFit = 1;
    float bodyRows = dl ? (float)maxFit : std::min((float)rows, (float)maxFit);
    float menuH = titleH + bodyRows * rowH + footerH;
    float menuX = (W - menuW) * 0.5f;
    float menuY = H * 0.13f;
    menuY += (1.0f - a) * unit * 0.03f;                // slide up + fade in

    float accent[3]; minimaAccent(accent[0], accent[1], accent[2]);
    const EsdeMenuCol mc = esdeMenuColors(accent);
    const esdeink::Ink barInk = esdeink::onBar(mc.sel, mc.frame);
    const float* cFrame = mc.frame;
    const float cTitle = mc.title, cPrim = mc.prim, cSec = mc.sec;
    // List rows (downloader, apps, pickers): bright when selected, on a dark or a light frame.
    auto rowShade = [&](bool cur) {
        if (cur && mc.accentBar) return barInk.text;
        return cPrim < 0.45f ? (cur ? 0.10f : cPrim) : (cur ? 0.95f : 0.55f);
    };
    float rad = unit * 0.028f;   // corner radius as a fraction of the screen
    drawRoundedRect(menuX, menuY, menuW, menuH, rad, cFrame[0], cFrame[1], cFrame[2], a);
    drawRoundedRect(menuX, menuY, menuW, titleH, rad, cFrame[0], cFrame[1], cFrame[2], a);

    // Title.
    std::string title = (mEsdeMenuPage == ESDE_PG_ROOT) ? std::string(trDyn("UI SETTINGS"))
                      : dl ? std::string(trDyn("THEME DOWNLOADER"))
                      : apps ? std::string(trDyn("APPLICATIONS")) : std::string(trDyn(mEsdeMenuPickTitle.c_str()));
    float titleSc = (unit * 0.045f) / (float)FONT_CHAR_H;
    float tw = measureText(title.c_str(), titleSc);
    drawText(title.c_str(), menuX + (menuW - tw) * 0.5f,
             menuY + (titleH - unit * 0.045f) * 0.5f, titleSc, cTitle, cTitle, cTitle, a);

    // Keep the selection inside the visible window.
    if (mEsdeMenuSel < mEsdeMenuScroll) mEsdeMenuScroll = mEsdeMenuSel;
    if (mEsdeMenuSel >= mEsdeMenuScroll + maxFit) mEsdeMenuScroll = mEsdeMenuSel - maxFit + 1;
    if (mEsdeMenuScroll > rows - maxFit) mEsdeMenuScroll = std::max(0, rows - maxFit);
    if (mEsdeMenuScroll < 0) mEsdeMenuScroll = 0;

    float listY = menuY + titleH;
    if (mEsdeMenuActive) {
        // Touch: a tap outside the panel closes it (as B does), a row is chosen as A chooses it, and a
        // drag over the rows moves through them.
        mTouch.block({0.0f, 0.0f, W, H}, [this]() { esdeMenuBack(); mDisplayDirty = true; });
        mTouch.block({menuX, menuY, menuW, menuH});
        const TouchRect list{menuX, listY, menuW, rowH * (float)maxFit};
        mTouch.scroll(list, TouchZones::kUpDown, rowH, [this](int dir) {
            const int next = mEsdeMenuSel + dir;
            if (!mEsdeMenuActive || next < 0 || next >= esdeMenuPageRows()) return false;
            mEsdeMenuSel = next;
            mDisplayDirty = true;
            return true;
        });
        for (int r = 0; r < maxFit && mEsdeMenuScroll + r < rows; r++) {
            const int i = mEsdeMenuScroll + r;
            mTouch.tap({menuX, listY + r * rowH, menuW, rowH}, [this, i]() {
                if (!mEsdeMenuActive || i >= esdeMenuPageRows()) return;
                mEsdeMenuSel = i;
                esdeMenuSelect();
                mDisplayDirty = true;
            });
        }
    }
    float rowSc = (unit * 0.033f) / (float)FONT_CHAR_H;
    float subSc = (unit * 0.024f) / (float)FONT_CHAR_H;
    float glyphH = unit * 0.033f;
    float padX = menuW * 0.05f;

    // Snapshot the download list once (worker may mutate it) for a consistent frame.
    std::vector<EsdeDlEntry> dlSnap;
    std::string dlError;
    if (dl) { std::lock_guard<std::mutex> lk(mEsdeDl->mu); dlSnap = mEsdeDl->list; dlError = mEsdeDl->error; }

    for (int r = 0; r < maxFit && mEsdeMenuScroll + r < rows; r++) {
        int i = mEsdeMenuScroll + r;
        float ry = listY + r * rowH;
        bool cur = (i == mEsdeMenuSel);
        // ES-DE ComponentList selector: the selected row is a solid bar behind the row, here in the
        // accent (esdeMenuColors).
        const bool onAccent = cur && mc.accentBar;
        if (cur) drawQuad(menuX, ry, menuW, rowH, mc.sel[0], mc.sel[1], mc.sel[2], a);
        if (onAccent && barInk.edge)
            drawQuad(menuX, ry, unit * 0.008f, rowH, barInk.text, barInk.text, barInk.text, a);
        const float cRow = onAccent ? barInk.text : cPrim, cVal = onAccent ? barInk.text : cSec;

        if (mEsdeMenuPage == ESDE_PG_ROOT) {
            if (i == 0) {                              // THEME DOWNLOADER submenu row
                drawText(trDyn("THEME DOWNLOADER"), menuX + padX, ry + (rowH - glyphH) * 0.5f, rowSc,
                         cRow, cRow, cRow, a);
                drawText(">", menuX + menuW - padX, ry + (rowH - glyphH) * 0.5f, rowSc,
                         cRow, cRow, cRow, a);
                continue;
            }
            if (i >= kEsdeRowPlatform) {               // an action row (opens a submenu or screen)
                std::string lbl = i == kEsdeRowSystems ? trDyn("GAME SYSTEMS")
                                : i == kEsdeRowScraper ? trDyn("BOXART SCRAPER")
                                : i == esdeRowApps()    ? trDyn("APPLICATIONS")
                                : i == esdeRowNanoSettings() ? trDyn("NANO SETTINGS") : esdeMenuPlatformLabel();
                drawText(lbl.c_str(), menuX + padX, ry + (rowH - glyphH) * 0.5f, rowSc,
                         cRow, cRow, cRow, a);
                drawText(">", menuX + menuW - padX, ry + (rowH - glyphH) * 0.5f, rowSc,
                         cRow, cRow, cRow, a);
                continue;
            }
            std::string lbl, prop; std::vector<std::pair<std::string, std::string>> opts;
            int ci = esdeMenuOptionCtx(i - 1, lbl, prop, opts);
            lbl = std::string(trDyn(lbl.c_str()));
            std::string val = (ci >= 0 && ci < (int)opts.size()) ? opts[ci].second : std::string();
            // Disabled rows are dimmed (ES-DE grays these).
            float lc = !opts.empty() ? cRow : onAccent ? barInk.off : cPrim * 0.314f;
            float labelW = measureText(lbl.c_str(), rowSc);
            drawText(lbl.c_str(), menuX + padX, ry + (rowH - glyphH) * 0.5f, rowSc, lc, lc, lc, a);
            if (!val.empty()) {
                std::string shown = "< " + val + " >";
                float valSc = rowSc;
                float vw = measureText(shown.c_str(), valSc);
                // Keep the value clear of the row label: shrink it to the free span between the
                // label's right edge and the right padding if it would otherwise overlap.
                float avail = menuW - 2.0f * padX - labelW - menuW * 0.03f;
                if (avail > 0.0f && vw > avail) { valSc *= avail / vw; vw = avail; }
                float vGlyphH = glyphH * (valSc / rowSc);
                drawText(shown.c_str(), menuX + menuW - padX - vw, ry + (rowH - vGlyphH) * 0.5f,
                         valSc, cVal, cVal, cVal, a);
            }
        } else if (dl) {                               // downloader theme entry
            if (i >= (int)dlSnap.size()) continue;
            const EsdeDlEntry& e = dlSnap[i];
            float lc = rowShade(cur);
            drawText(e.name.c_str(), menuX + padX, ry + rowH * 0.14f, rowSc, lc, lc, lc, a);
            if (e.installed) {
                const char* tag = trDyn("INSTALLED");
                float vw = measureText(tag, subSc);
                const float tr = onAccent ? lc : 0.5f, tg = onAccent ? lc : 0.75f;   // green is lost on most accents
                drawText(tag, menuX + menuW - padX - vw, ry + rowH * 0.18f, subSc, tr, tg, tr, a);
            }
            char sub[160];
            snprintf(sub, sizeof(sub), trDyn("%s   %d variants  %d colours  %d aspects"),
                     e.author.c_str(), e.variants, e.colorSchemes, e.aspectRatios);
            const float sc = onAccent ? barInk.note : 0.45f;
            drawText(sub, menuX + padX, ry + rowH * 0.58f, subSc, sc, sc, sc, a);
        } else if (apps) {                             // app launcher row
            const AppEntry* app = esdeMenuApp(i);
            if (!app) continue;
            const char* lbl = app->label.c_str();
            float lc = rowShade(cur);
            float lblX = menuX + padX;
            if (mAppIconSource.listed) {               // a platform's own list names its icons (Linux; CU-APP-ICONS)
                const float isz = rowH * 0.78f, iy = ry + (rowH - isz) * 0.5f;
                if (const GLuint tex = appIconTex(app->packageName, /*everyFrame=*/true))
                    drawIconTex(tex, lblX, iy, isz, isz, 1.0f, 1.0f, 1.0f, a);
                else
                    drawIconTex(mIconTextures[16], lblX, iy, isz, isz, lc, lc, lc, a);
                lblX += isz + rowH * 0.3f;
            }
            drawText(lbl, lblX, ry + (rowH - glyphH) * 0.5f, rowSc, lc, lc, lc, a);
            if (i < mEsdeAppOrder.pinned && mIconTextures[20])   // the push-pin of a pinned app
                drawIconTex(mIconTextures[20], menuX + menuW - padX - glyphH, ry + (rowH - glyphH) * 0.5f,
                            glyphH, glyphH, lc, lc, lc, a);
        } else {                                       // option picker row
            const char* lbl = mEsdeMenuPickOpts[i].second.c_str();
            float lc = rowShade(cur);
            drawText(lbl, menuX + padX, ry + (rowH - glyphH) * 0.5f, rowSc, lc, lc, lc, a);
        }
    }

    // ES-DE ComponentList draws a thin separator at every row boundary - the top of each entry plus a
    // closing one at the list bottom - in mMenuColorSeparators (0x303030 dark / 0xC6C7C6 light). These
    // are the subtle lines that divide the menu rows; nano omitted them, so its list read as one flat
    // block. Draw them on top of the rows/selector like ES-DE, a single pixel scaled to the panel.
    {
        int nVis = std::min(maxFit, rows - mEsdeMenuScroll);
        if (nVis < 0) nVis = 0;
        float sepH = std::max(1.0f, unit * 0.0014f);   // one pixel at 720 lines, scaled
        for (int r = 0; r <= nVis; r++)
            drawQuad(menuX, listY + (float)r * rowH, menuW, sepH, mc.sep[0], mc.sep[1], mc.sep[2], a);
    }

    // Empty app list (e.g. packages.list not yet readable): say so rather than show a blank panel.
    if (apps && mAppEntries.empty()) {
        const char* msg = trDyn("No apps installed");
        float mw = measureText(msg, rowSc);
        drawText(msg, menuX + (menuW - mw) * 0.5f, listY + rowH * 0.5f, rowSc, cSec, cSec, cSec, a);
    }

    // Scroll indicators.
    if (rows > maxFit) {
        float ix = menuX + menuW - padX * 0.5f;
        auto markShade = [&](int i) { return mc.accentBar && i == mEsdeMenuSel ? barInk.text : 0.7f; };
        if (mEsdeMenuScroll > 0) {
            const float c = markShade(mEsdeMenuScroll);
            drawText("^", ix, listY + rowH * 0.1f, rowSc, c, c, c, a);
        }
        if (mEsdeMenuScroll + maxFit < rows) {
            const float c = markShade(mEsdeMenuScroll + maxFit - 1);
            drawText("v", ix, listY + (maxFit - 1) * rowH + rowH * 0.1f, rowSc, c, c, c, a);
        }
    }

    float footY = menuY + menuH - footerH;
    // Downloader status / progress line above the help.
    if (dl) {
        std::string status;
        char inst[192];
        if (mEsdeDl->installing.load())
            snprintf(inst, sizeof(inst), trDyn("Installing %s..."), mEsdeDlInstalledName.c_str());
        if (mEsdeDl->fetching.load())        status = trDyn("Fetching theme list...");
        else if (mEsdeDl->installing.load()) status = inst;
        else if (!dlError.empty())             status = dlError;
        else if (dlSnap.empty())             status = trDyn("Press A to fetch the theme list");
        if (!status.empty()) {
            float sw = measureText(status.c_str(), subSc);
            bool err = !dlError.empty() && !mEsdeDl->installing.load() && !mEsdeDl->fetching.load();
            drawText(status.c_str(), menuX + (menuW - sw) * 0.5f, footY + footerH * 0.12f, subSc,
                     err ? 0.85f : 0.6f, err ? 0.35f : 0.6f, err ? 0.35f : 0.6f, a);
        }
        if (mEsdeDl->installing.load()) {
            float bx = menuX + padX, bw = menuW - padX * 2, by = footY + footerH * 0.40f, bh = unit * 0.012f;
            drawRoundedRect(bx, by, bw, bh, bh * 0.5f, 0.25f, 0.25f, 0.25f, a);
            float p = mEsdeDl->progress.load() / 100.0f;
            if (p > 0) drawRoundedRect(bx, by, bw * p, bh, bh * 0.5f, 0.4f, 0.7f, 0.9f, a);
        }
    }

    // The menu's help bar is drawn like every ES-DE help bar - button-icon glyphs + labels at the
    // screen bottom, in the theme's helpsystem style - by esdeDrawMenuHelp (with the menu's own
    // prompts, see esdeMenuBuildHelpPrompts), so nothing is drawn inside
    // the panel here (ES-DE shows no separate in-panel legend). The home element pass only cached
    // the view-matched helpsystem element (it draws before the dim/blur above); redraw it here, on
    // top of the panel, so the menu legend is not covered - matching ES-DE's top-GUI HelpComponent.
    esdeDrawMenuHelp();
}

// The disc picker of a multi-disc game in the ES-DE menu's own look (the same panel, title bar, selector
// bar and separators as renderEsdeMenu), over the ES-DE home. Rows are a fingertip tall
// (nanodiscs::pickerRowPitch): a tap picks one, a drag over the list moves the selection (the same
// zones every other theme's picker uses), a tap off the panel is Back. The backdrop is a plain dim, not
// the ES-DE menu's per-frame blur capture: no added cost per frame.
void NanoMenu::renderEsdeDiscList() {
    setUiBlend();
    float dt = mFrameDt; if (dt < 0.0f) dt = 0.0f; if (dt > 0.1f) dt = 0.1f;
    float a;
    if (mPs3DlgActive) {
        mPs3DlgClosing = false;
        mPs3DlgAnim += (1.0f - mPs3DlgAnim) * (1.0f - expf(-14.0f * dt));
        if (mPs3DlgAnim > 0.999f) mPs3DlgAnim = 1.0f;
        a = mPs3DlgAnim;
    } else {
        mPs3DlgCloseAnim -= mPs3DlgCloseAnim * (1.0f - expf(-14.0f * dt));
        if (mPs3DlgCloseAnim < 0.02f) { mPs3DlgCloseAnim = 0.0f; mPs3DlgClosing = false; return; }
        a = mPs3DlgCloseAnim;
    }
    if (a < 0.999f) mDisplayDirty = true;
    const int n = (int)mPs3DlgOptions.size();
    if (n <= 0) return;
    int sel = std::max(0, std::min(mPs3DlgSel, n - 1));

    const float W = (float)mWidth, H = (float)mHeight;
    const bool vertical = H > W;
    const float unit = std::min(W, H);
    drawQuad(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, 0.55f * a);

    // Panel geometry as renderEsdeMenu's, with rows as tall as a fingertip needs.
    const float menuW = std::min(H * 1.05f, W * (vertical ? 0.94f : 0.90f));
    const float titleH = unit * 0.11f;
    const float rowH = std::max(unit * 0.062f, nanodiscs::pickerRowPitch(mWidth, mHeight));
    const float footerH = unit * 0.03f;
    const float maxH = H * (vertical ? 0.70f : 0.80f);
    const int maxFit = nanodiscs::pickerVisibleRows(maxH - titleH - footerH, rowH, 1);
    const int shown = std::min(n, maxFit);
    const float menuH = titleH + (float)shown * rowH + footerH;
    const float menuX = (W - menuW) * 0.5f;
    const float menuY = std::max(0.0f, (H - menuH) * 0.5f) + (1.0f - a) * unit * 0.03f;
    float accent[3]; minimaAccent(accent[0], accent[1], accent[2]);
    const EsdeMenuCol mc = esdeMenuColors(accent);
    const esdeink::Ink barInk = esdeink::onBar(mc.sel, mc.frame);
    const float cPrim = mc.prim;
    const float rad = unit * 0.028f;
    drawRoundedRect(menuX, menuY, menuW, menuH, rad, mc.frame[0], mc.frame[1], mc.frame[2], a);

    // Title: the game.
    const std::string title = mPs3DlgTitle.empty() ? std::string(trDyn("Choose a disc")) : mPs3DlgTitle;
    float titleSc = (unit * 0.045f) / (float)FONT_CHAR_H;
    float tw = measureText(title.c_str(), titleSc);
    const float titleMaxW = menuW * 0.9f;
    if (tw > titleMaxW) { titleSc *= titleMaxW / tw; tw = titleMaxW; }
    drawText(title.c_str(), menuX + (menuW - tw) * 0.5f, menuY + (titleH - unit * 0.045f) * 0.5f, titleSc,
             mc.title, mc.title, mc.title, a);

    const int first = nanodiscs::pickerFirstRow(n, sel, shown);
    const float listY = menuY + titleH;
    const bool touchList = mRenderingPanel == 0 && mPs3DlgActive && !(mLaunchFadeStart > 0 && !mOverlayMode);
    if (touchList) {
        // A tap off the panel is Back; the panel is opaque; a drag moves the selection a row per
        // row's height; a tap on a row picks it.
        mTouch.block({0.0f, 0.0f, W, H}, [this]() { if (mPs3DlgActive) { ps3XmbBack(); mDisplayDirty = true; } });
        mTouch.block({menuX, menuY, menuW, menuH});
        mTouch.scroll({menuX, listY, menuW, rowH * (float)shown}, TouchZones::kUpDown, rowH,
                      [this](int dir) { return xmbDlgTouchStep(0, 1, dir); });
        for (int r = 0; r < shown; r++) xmbDlgTouchRow({menuX, listY + (float)r * rowH, menuW, rowH}, first + r);
    }

    const float rowSc0 = (unit * 0.033f) / (float)FONT_CHAR_H;
    const float glyphH = unit * 0.033f;
    const float padX = menuW * 0.05f;
    for (int r = 0; r < shown; r++) {
        const int i = first + r;
        const float ry = listY + (float)r * rowH;
        const bool cur = (i == sel);
        if (cur) drawQuad(menuX, ry, menuW, rowH, mc.sel[0], mc.sel[1], mc.sel[2], a);   // the menu's selector bar
        if (cur && mc.accentBar && barInk.edge)
            drawQuad(menuX, ry, unit * 0.008f, rowH, barInk.text, barInk.text, barInk.text, a);
        const float lc = cur && mc.accentBar ? barInk.text : cPrim < 0.45f ? (cur ? 0.10f : cPrim) : (cur ? 0.95f : 0.55f);
        const char* lbl = mPs3DlgOptions[i].c_str();
        float rowSc = rowSc0, w = measureText(lbl, rowSc);
        const float room = menuW - 2.0f * padX;
        if (w > room) { rowSc *= room / w; w = room; }   // a long name shrinks to the panel
        drawText(lbl, menuX + padX, ry + (rowH - glyphH * (rowSc / rowSc0)) * 0.5f, rowSc, lc, lc, lc, a);
    }
    // ES-DE's separator at every row boundary.
    const float sepH = std::max(1.0f, unit * 0.0014f);
    for (int r = 0; r <= shown; r++) drawQuad(menuX, listY + (float)r * rowH, menuW, sepH, mc.sep[0], mc.sep[1], mc.sep[2], a);
    if (n > shown) {   // more discs than rows: where the list goes on
        const float ix = menuX + menuW - padX * 0.5f;
        auto markShade = [&](int i) { return mc.accentBar && i == sel ? barInk.text : 0.7f; };
        const float up = markShade(first), down = markShade(first + shown - 1);
        if (first > 0) drawText("^", ix, listY + rowH * 0.1f, rowSc0, up, up, up, a);
        if (first + shown < n) drawText("v", ix, listY + (float)(shown - 1) * rowH + rowH * 0.1f, rowSc0, down, down, down, a);
    }
}

// Build the ES-DE menu help prompts (icon id, label) for the currently-focused row, in the exact
// left-to-right ORDER ES-DE's HelpComponent renders them (it draws getHelpPrompts in vector order,
// with no priority sort - unlike the view/home bar, which nanohelprow::themePrompts reorders to match the
// theme's per-system help; the menu uses the default HelpComponent). The selector rows are inline
// OptionListComponents, so their bar mirrors ES-DE's UI Settings menu exactly:
// ComponentList::getHelpPrompts = [focused component's prompts] + "up/down choose", then the
// GuiSettings container appends the back/close prompt. OptionListComponent contributes
// "left/right change value" then "a select". Hence a selector row reads
// LEFT/RIGHT CHANGE VALUE - A SELECT - UP/DOWN CHOOSE - B CLOSE MENU, and a plain row drops the
// change-value prompt. Sub-pages are their own GuiSettings-style screens (B goes back, not close).
void NanoMenu::esdeMenuBuildHelpPrompts(std::vector<std::pair<std::string, std::string>>& out) const {
    out.clear();
    if (mEsdeMenuPage == ESDE_PG_ROOT) {
        if (mEsdeMenuSel >= 1 && mEsdeMenuSel < kEsdeRowPlatform) // an inline OptionList selector row
            out.push_back({"left/right", "change value"});
        out.push_back({"a", "select"});
        out.push_back({"up/down", "choose"});
        out.push_back({"b", "close menu"});
        out.push_back({"start", "close menu"});
    } else if (mEsdeMenuPage == ESDE_PG_DOWNLOADER) {
        out.push_back({"a", "install"});
        out.push_back({"up/down", "choose"});
        out.push_back({"b", "back"});
    } else if (mEsdeMenuPage == ESDE_PG_APPS) {
        out.push_back({"a", "launch"});
        const AppEntry* app = esdeMenuApp(mEsdeMenuSel);
        if (app && nanoplat::get().has(nanoplat::Cap::SystemSettingsApp) && app->packageName != "org.thimsy.androidgames")
            out.push_back({"y", "android games"});   // adds or removes; the message says which
        if (app) out.push_back({"x", mEsdeMenuSel < mEsdeAppOrder.pinned ? "Unpin" : "Pin"});
        out.push_back({"up/down", "choose"});
        out.push_back({"b", "back"});
    } else {
        out.push_back({"a", "select"});
        out.push_back({"up/down", "choose"});
        out.push_back({"b", "back"});
    }
}

// ------------------------------------------------------------------ downloader

// The theme list and the install run their steps in NanoEsdeThemeDownload.h (the same on every
// build) over the platform seams (catch-up ESDE-THEMES, docs/linux/DECISIONS.md CU-ESDE-THEMES):
// nanoseam::http::download with systemNetwork (Android: gammaos-net download, as the menu ran it
// before the seams; Linux: libcurl), nanoarc::extract (libziparchive, the library Android's unzip
// is built on) and nanoseam::fileops (Android: mkdir -p, rm -rf, mv, chown -R system:system and
// restorecon -R; Linux: system calls). The helpers' output and each failed step go to
// nanoesdedl::kDiagLog.

// One line in the downloader's log (the helpers append theirs there too).
static void esdeDlDiag(const char* what, const std::string& path, const char* detail) {
    FILE* f = fopen(nanoesdedl::kDiagLog, "ae");
    if (!f) return;
    fprintf(f, "esde-dl: %s %s: %s\n", what, path.c_str(), detail);
    fclose(f);
}

// The worker's stop (esdeDlStop: Nano ends), seen by the download and the unpacking.
static nanoarc::Progress sEsdeDlRun;
// A transfer that gets nothing new for this long is given up: the downloader works again without a restart.
static constexpr std::chrono::seconds kEsdeDlStall{120};

// The seams behind the steps. progress may be null (the list).
static nanoesdedl::Ops esdeDlOps(std::atomic<int>* progress) {
    nanoseam::fileops::Options fo;
    fo.diagLog = nanoesdedl::kDiagLog;
    nanoesdedl::Ops o;
    o.download = [](const std::string& url, const std::string& path) {
        nanoseam::http::Request req;
        req.url = url;
        // Android: the framework helper (an app_process with a validated network and the Wi-Fi
        // proxy); Nano itself has no default network. Linux: libcurl with the image's CA bundle.
        req.systemNetwork = true;
        // No limit, as the helper had none: a theme zip can be hundreds of MB on a slow link. Only a
        // transfer that stands still ends (kEsdeDlStall).
        req.timeoutSec = 0;
        req.diagLog = nanoesdedl::kDiagLog;
        int64_t bytes = -1;   // both callbacks run on this thread
        auto moved = std::chrono::steady_clock::now();
        const nanoseam::http::Response r = nanoseam::http::download(
            req, path,
            [&](int64_t done, int64_t) {
                if (done == bytes) return;
                bytes = done;
                moved = std::chrono::steady_clock::now();
            },
            [&] { return sEsdeDlRun.cancel.load() || std::chrono::steady_clock::now() - moved > kEsdeDlStall; });
        if (!r.ok())
            ALOGW("esde-dl: download %s (rc %d, http %d)", nanoseam::http::statusName(r.status),
                  r.transportCode, r.httpCode);
        return r.transportCode;
    };
    o.extract = [](const std::string& zip, const std::string& dir) {
        // A Linux build without NANO_WITH_ARCHIVE has only the generated stand-ins for nanoarc
        // (every image tier selects it, CU-ARCHIVE-6): say so instead of unpacking nothing.
        if (!nanoplat::get().has(nanoplat::Cap::ArchiveBrowsing)) {
            esdeDlDiag("extract", zip, "this build has no zip support (NANO_WITH_ARCHIVE off)");
            return false;
        }
        const nanoarc::ExtractResult res = nanoarc::extract(zip, std::string(), dir, false, sEsdeDlRun);
        if (res.err != nanoarc::Err::None) {
            char detail[160];
            snprintf(detail, sizeof(detail), "archive error %d%s%s", static_cast<int>(res.err),
                     res.detail.empty() ? "" : ", ", res.detail.c_str());
            esdeDlDiag("extract", zip, detail);
            ALOGW("esde-dl: extract failed: %s", detail);
            return false;
        }
        return true;
    };
    o.makeDirs = [fo](const std::string& d) { return nanoseam::fileops::makeDirs(d, fo); };
    o.removeTree = [fo](const std::string& p) { return nanoseam::fileops::removeTree(p, fo); };
    o.moveTo = [fo](const std::string& a, const std::string& b) { return nanoseam::fileops::moveTo(a, b, fo); };
    // The bundled sets' owner and label (system:system, system_data_file on Android), so a
    // downloaded set is read like them whatever the reader's uid. Linux: nothing to change.
    o.fixOwnership = [fo](const std::string& p) {
        return nanoseam::fileops::fixOwnership(p, nanoseam::fileops::Owner::System, true, fo);
    };
    o.removeFile = nanoesdedl::removeFileIfThere;
    o.fileSize = nanoesdedl::fileSizeOf;
    o.readFile = nanoesdedl::readWhole;
    o.findThemeDir = nanoesdedl::findThemeDir;
    if (progress) o.progress = [progress](int p) { progress->store(p); };
    return o;
}

// The roots a set counts as installed in: downloaded, bundled, and the ES-DE store's own themes.
static bool esdeDlInstalled(const std::string& reponame, const std::string& userThemes) {
    return nanoesdedl::installedIn(reponame, {nanoesdedl::kThemeRoot, nanoesdedl::kSystemThemeRoot, userThemes});
}

// The menu ends: a download or an install stops by itself, and nobody waits for it, as the game does
// (CU-FIRST-IMAGE-7). The worker holds mEsdeDl's state, never the menu; an install cut short leaves no
// half theme, since it is moved into place last (NanoEsdeThemeDownload.h).
void NanoMenu::esdeDlStop() {
    sEsdeDlRun.cancel = true;
    if (mEsdeDlThread.joinable()) mEsdeDlThread.detach();
}

void NanoMenu::esdeDlStartFetch() {
    if (mEsdeDl->fetching.exchange(true)) return;
    { std::lock_guard<std::mutex> lk(mEsdeDl->mu); mEsdeDl->error.clear(); }
    if (mEsdeDlThread.joinable()) mEsdeDlThread.join();
    mEsdeDl->done.store(false);   // the last worker's: esdeDlTick would join this one, and wait for it
    sEsdeDlRun.cancel = false;
    mEsdeDlThread = std::thread([dl = mEsdeDl] {
        char urlbuf[PROPERTY_VALUE_MAX] = {0};
        property_get(nanoesdedl::kListUrlProp, urlbuf, nanoesdedl::kDefaultListUrl);
        const nanoesdedl::ListFetch got = nanoesdedl::fetchList(urlbuf, nanoesdedl::kThemeRoot, esdeDlOps(nullptr));
        const std::string userThemes = esdeDataDir() + "/themes";
        std::vector<EsdeDlEntry> list;
        list.reserve(got.themes.size());
        for (const nanoesdedl::ListTheme& t : got.themes) {
            EsdeDlEntry e;
            e.name = t.name; e.reponame = t.reponame; e.url = t.url; e.author = t.author;
            e.variants = t.variants; e.colorSchemes = t.colorSchemes;
            e.aspectRatios = t.aspectRatios; e.fontSizes = t.fontSizes;
            e.installed = esdeDlInstalled(e.reponame, userThemes);
            list.push_back(std::move(e));
        }
        std::string err;
        if (list.empty()) {
            char eb[192];
            snprintf(eb, sizeof(eb), trDyn("theme list fetch failed (net rc %d, %ld bytes) - check Wi-Fi"),
                     got.transportCode, (long)got.bytes);
            err = eb;
        }
        ALOGI("esde-dl: fetch rc=%d bytes=%zu parsed=%zu", got.transportCode, got.bytes, list.size());
        {
            std::lock_guard<std::mutex> lk(dl->mu);
            dl->list.swap(list);
            dl->error = err;
        }
        dl->fetching.store(false);
        dl->done.store(true); FrameFlag::wake();
    });
}

// The install worker's body: "" or an error for the menu.
static std::string esdeDlDoInstall(const std::string& reponame, const std::string& url, std::atomic<int>* progress) {
    switch (nanoesdedl::install(reponame, url, nanoesdedl::kThemeRoot, esdeDlOps(progress))) {
        case nanoesdedl::Failure::None:     return "";
        case nanoesdedl::Failure::BadName:
        case nanoesdedl::Failure::Download: return trDyn("download failed");
        case nanoesdedl::Failure::Extract:  return trDyn("unzip failed");
        case nanoesdedl::Failure::NoTheme:  return trDyn("no theme in archive");
        case nanoesdedl::Failure::Move:     return trDyn("install move failed");
    }
    return trDyn("download failed");
}

void NanoMenu::esdeDlStartInstall(const EsdeDlEntry& e) {
    if (mEsdeDl->installing.exchange(true)) return;
    { std::lock_guard<std::mutex> lk(mEsdeDl->mu); mEsdeDl->error.clear(); }
    mEsdeDlInstalledName = e.name;
    mEsdeDl->progress.store(0);
    if (mEsdeDlThread.joinable()) mEsdeDlThread.join();
    mEsdeDl->done.store(false);   // as esdeDlStartFetch
    sEsdeDlRun.cancel = false;
    mEsdeDlThread = std::thread([dl = mEsdeDl, reponame = e.reponame, url = e.url] {
        const std::string err = esdeDlDoInstall(reponame, url, &dl->progress);
        { std::lock_guard<std::mutex> lk(dl->mu); dl->error = err; }
        dl->installing.store(false);
        dl->done.store(true); FrameFlag::wake();
    });
}

// Per-frame while the menu is open: join a finished worker and refresh installed state. Nothing is
// read unless a worker finished (mEsdeDl->done), so an idle menu costs one atomic exchange.
void NanoMenu::esdeDlTick() {
    if (!mEsdeDl->done.exchange(false)) return;
    if (mEsdeDlThread.joinable()) mEsdeDlThread.join();
    esdeMenuEnumerateInstalled();
    const std::string userThemes = esdeDataDir() + "/themes";
    std::lock_guard<std::mutex> lk(mEsdeDl->mu);
    for (auto& e : mEsdeDl->list) e.installed = esdeDlInstalled(e.reponame, userThemes);
    mDisplayDirty = true;
}

// ------------------------------------------------------------------ media viewer

// X in a game list: the game's information first, then, as ES-DE's media viewer, its images full
// screen, one at a time, in ES-DE's order. Nano's own scraped box art and fan art stand in where
// ES-DE has no cover or fan art of its own.
void NanoMenu::esdeViewerOpen(int sysIdx, int romIdx) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    const XmbSystem& sys = mXmbSystems[sysIdx];
    if (romIdx < 0 || romIdx >= (int)sys.roms.size()) return;
    const std::string& rom = sys.roms[romIdx];
    mEsdeViewerFiles.clear(); mEsdeViewerTypes.clear();
    static const struct { const char* type; const char* label; } kTypes[] = {
        {"screenshot", "screenshot"}, {"titlescreen", "title screen"}, {"cover", "cover"},
        {"backcover", "back cover"},  {"3dbox", "3D box"},             {"physicalmedia", "physical media"},
        {"fanart", "fan art"},        {"miximage", "miximage"},
    };
    const ScrapeEntry* se = scrapeEntryFor(rom);
    if (nanoscraper::appFile(rom)) esdeForgetGameMedia(rom);   // the helper may have cleared an icon found before
    for (const auto& t : kTypes) {
        std::string f = esdeGameMediaPath(rom, t.type);
        if (f.empty() && se && !strcmp(t.type, "cover"))  f = se->box;
        if (f.empty() && se && !strcmp(t.type, "fanart")) f = se->fan;
        if (f.empty() || std::find(mEsdeViewerFiles.begin(), mEsdeViewerFiles.end(), f) != mEsdeViewerFiles.end())
            continue;
        mEsdeViewerFiles.push_back(f);
        mEsdeViewerTypes.push_back(t.label);
    }
    if (mEsdeViewerFiles.empty()) {   // an Android game without any picture: its app icon
        const std::string icon = androidGameIcon(rom, "cover");
        if (!icon.empty()) { mEsdeViewerFiles.push_back(icon); mEsdeViewerTypes.push_back("cover"); }
    }
    mEsdeViewerManual = esdeGameMediaPath(rom, "manual");
    // The reader opens PDFs and comic book archives (OA-42). esdeGameMediaPath prefers a manual it
    // can open, so one whose format the archive reader can't open (a .cbr on Android) is offered
    // only when the game has no other, and says so when opened.
    if (nanomanual::kindOf(mEsdeViewerManual) == nanomanual::Kind::None) mEsdeViewerManual.clear();
    mEsdeViewerVideo = esdeGameMediaPath(rom, "video");
    esdeEnsureGamelistLoaded(sysIdx, kGlWait);
    mEsdeInfoRom = rom;
    mEsdeInfoLoc = esdeRomLocation(rom);
    mEsdeInfoScroll = 0.0f; mEsdeInfoMaxScroll = 0.0f; mEsdeInfoPageBack.clear();
    mEsdeViewerIdx = 0;
    mEsdeViewerTexIdx = -1;
    mEsdeViewerActive = true;
    mDisplayDirty = true;
}

// The game's video in the full-screen video player; leaving it returns to the viewer.
void NanoMenu::esdePlayGameVideo(const std::string& path) {
    esdeBgVideoStop();   // the one hardware decoder
    NanoVideo::Meta m;
    NanoVideo::probe(path, m);
    const ScrapeEntry* se = esdeMetaFor(mEsdeInfoRom);
    if (se && !se->title.empty()) mVidSoloTitle = se->title;
    else {
        size_t sl = mEsdeInfoRom.find_last_of('/'), dot = mEsdeInfoRom.find_last_of('.');
        mVidSoloTitle = mEsdeInfoRom.substr(sl == std::string::npos ? 0 : sl + 1);
        if (dot != std::string::npos && dot > sl + 1) mVidSoloTitle.resize(dot - sl - 1);
    }
    mVidList.clear();
    mVidIdx = 0;
    VidPending p;
    p.file = path;
    p.w = m.width; p.h = m.height;
    p.resumeChoice = 0;
    mVidStepActive = false;
    vidBeginOpen(p);
    ps3Sfx(PS3_SFX_OK);
}

// Up / Down hints for the game's manual and video, when it has them.
void NanoMenu::esdeViewerMediaHelp(std::vector<std::pair<std::string, std::string>>& prompts) const {
    if (!mEsdeViewerManual.empty()) prompts.push_back({"up", "manual"});
    if (!mEsdeViewerVideo.empty()) prompts.push_back({"down", "video"});
}

void NanoMenu::renderEsdeViewer() {
    if (mEsdeViewerActive && !mPdfActive && !mVidActive && mVidEnterT > 0.001f)   // the game's video fading out
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight});
    if (!mEsdeViewerActive || mPdfActive || mVidActive || mVidEnterT > 0.001f) return;
    // Touch: a tap closes it (as B does) but on its help prompts; a swipe across browses, as Left/Right do.
    mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this]() {
        if (mEsdeViewerActive && !mPdfActive && !mVidActive) { esdeOverlayKey(BTN_EAST); mDisplayDirty = true; }
    });
    mTouch.swipe({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this](int axis, int dir) {
        if (axis == TouchZones::kAcross && mEsdeViewerActive && !mPdfActive && !mVidActive)
            esdeOverlayNav(dir < 0 ? NavDir::Right : NavDir::Left);
    });
    if (mEsdeViewerIdx <= 0 || mEsdeViewerFiles.empty()) { drawEsdeInfoPanel(1.0f, true); return; }
    const float W = (float)mWidth, H = (float)mHeight, unit = std::min(W, H);
    drawQuad(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, 1.0f);
    // The image fills the screen above the help bar, keeping its shape.
    const float barH = unit * 0.07f;
    const int i = std::max(0, std::min(mEsdeViewerIdx - 1, (int)mEsdeViewerFiles.size() - 1));
    if (mEsdeViewerTexIdx != i) {
        if (mEsdeViewerTex) { glDeleteTextures(1, &mEsdeViewerTex); mEsdeViewerTex = 0; }
        mEsdeViewerAR = 1.0f;
        mEsdeViewerTex = scraperDecodeTex(mEsdeViewerFiles[i], (int)std::max(W, H), &mEsdeViewerAR);
        if (!mEsdeViewerTex) {   // webp and the other formats stb_image does not read
            int iw = 0, ih = 0;
            mEsdeViewerTex = esdeDecodeImageTex(mEsdeViewerFiles[i], &iw, &ih);
            mEsdeViewerAR = ih > 0 ? (float)iw / (float)ih : 1.0f;
        }
        mEsdeViewerTexIdx = i;
    }
    const float boxW = W, boxH = H - barH;
    if (mEsdeViewerTex && mEsdeViewerAR > 0.0f) {
        float w = boxW, h = boxW / mEsdeViewerAR;
        if (h > boxH) { h = boxH; w = boxH * mEsdeViewerAR; }
        drawIconTex(mEsdeViewerTex, (W - w) * 0.5f, (boxH - h) * 0.5f, w, h, 1.0f, 1.0f, 1.0f, 1.0f);
    } else {
        const char* msg = trDyn("THIS IMAGE CAN'T BE SHOWN");
        const float msc = (unit * 0.033f) / (float)FONT_CHAR_H;
        drawText(msg, (W - measureText(msg, msc)) * 0.5f, (boxH - unit * 0.033f) * 0.5f, msc, 0.6f, 0.6f, 0.6f, 1.0f);
    }
    std::vector<std::pair<std::string, std::string>> prompts;
    prompts.push_back({"left/right", "browse"});
    esdeViewerMediaHelp(prompts);
    prompts.push_back({"b", "close"});
    // Which image this is, at the right of the help bar.
    char pos[96];
    snprintf(pos, sizeof(pos), "%s  %d/%d", trDyn(mEsdeViewerTypes[i].c_str()), i + 1, (int)mEsdeViewerFiles.size());
    const std::string label = nanoUtf8Upper(pos);
    const float fsc = (unit * 0.026f) / (float)FONT_CHAR_H;
    const float lw = measureText(label.c_str(), fsc);
    drawText(label.c_str(), W - unit * 0.02f - lw, H - barH * 0.5f - unit * 0.013f, fsc, 0.6f, 0.6f, 0.6f, 1.0f);
    esdeDrawPlainHelp(prompts, 1.0f, W - unit * 0.02f - lw);
}

// ES-DE's help bar in its default style (bottom left, built-in button icons), for screens that
// have no theme help element of their own to follow. rightEdge: where something else on the bar's line
// starts (0: nothing does); a prompt that does not fit before it is left out whole (NanoHelpRow.h).
void NanoMenu::esdeDrawPlainHelp(const std::vector<std::pair<std::string, std::string>>& prompts, float a,
                                 float rightEdge) {
    const float W = (float)mWidth, H = (float)mHeight, unit = std::min(W, H);
    const float iconH = unit * 0.035f, textH = unit * 0.026f;
    const float sc = textH / (float)FONT_CHAR_H;
    const float y = H - unit * 0.035f - iconH * 0.5f;
    std::vector<nanohelprow::Row> rows(1);
    nanohelprow::Row& row = rows[0];
    row.anchor = W * 0.012f;
    row.top = y; row.height = iconH;
    row.entrySp = W * 0.0125f; row.iconSp = W * 0.00416f;
    row.minScale = nanohelprow::minScale(textH, unit);
    std::vector<EsdeSvg> icons;
    std::vector<std::string> labels;
    const std::vector<int> worth = nanohelprow::worth(prompts);
    for (size_t i = 0; i < prompts.size(); i++) {
        const std::string path = esdeHelpIconPath(prompts[i].first);
        icons.push_back(path.empty() ? EsdeSvg{} : esdeArtTex(path, (int)iconH, (int)iconH));
        labels.push_back(nanoUtf8Upper(trDyn(prompts[i].second.c_str())));
        nanohelprow::Row::Item it;
        it.icon = icons[i].tex ? (float)icons[i].w : 0.0f;
        it.label = measureText(labels[i].c_str(), sc);
        it.worth = worth[i];
        row.items.push_back(it);
    }
    std::vector<nanohelprow::Box> beside;
    if (rightEdge > 0.0f) beside.push_back({rightEdge, y, W - rightEdge, iconH});
    nanohelprow::fit(rows, beside, rightEdge > 0.0f ? rightEdge : W, row.entrySp, [&](int, int item, float scale) {
        return measureText(labels[item].c_str(), sc * scale);
    });
    float x = row.x;
    const float k = row.scale;
    for (int i : row.shown) {
        const std::pair<std::string, std::string>& p = prompts[i];
        const float x0 = x;
        if (icons[i].tex) {
            drawIconTex(icons[i].tex, x, y + (iconH - icons[i].h * k) * 0.5f, icons[i].w * k, icons[i].h * k,
                        0.6f, 0.6f, 0.6f, a);
            x += icons[i].w * k + row.iconGap;
        }
        drawText(labels[i].c_str(), x, y + (iconH - textH * k) * 0.5f, sc * k, 0.6f, 0.6f, 0.6f, a);
        const float lw = k == 1.0f ? row.items[i].label : measureText(labels[i].c_str(), sc * k);
        // Tapping a prompt does what its button does; a two-way prompt is split, a half per way.
        const TouchRect r{x0, y, x + lw - x0, iconH};
        const TouchRect lo{r.x, r.y, r.w * 0.5f, r.h}, hi{r.x + r.w * 0.5f, r.y, r.w * 0.5f, r.h};
        auto nav = [this, unit](const TouchRect& z, NavDir d) {
            mTouch.press(z.grownTo(0.0f, unit * 0.09f), [this, d]() { esdeOverlayNav(d); mDisplayDirty = true; });
        };
        if (p.first == "left/right")   { nav(lo, NavDir::Left); nav(hi, NavDir::Right); }
        else if (p.first == "up/down") { nav(lo, NavDir::Up); nav(hi, NavDir::Down); }
        else if (p.first == "up")      nav(r, NavDir::Up);
        else if (p.first == "down")    nav(r, NavDir::Down);
        else if (p.first == "lr")      { touchButtonZone(BTN_TL, lo); touchButtonZone(BTN_TR, hi); }
        else                           touchHelpPrompt(p.first, r);
        x += lw + row.entryGap;
    }
}

// ------------------------------------------------------------------ game information

// Game Options > Information in the ES-DE theme: the gamelist's metadata in an ES-DE menu panel
// (the look of ES-DE's metadata editor) instead of the XMB's information page.
// Where a game's file is, as ES-DE's metadata editor shows it: the path in its system folder and
// the system, "subfolder/Game.zip [SNES]". A game outside every system folder shows its full path.
std::string NanoMenu::esdeRomLocation(const std::string& rom) {
    std::string rel, folder;
    if (!esdeRomRef(rom, nullptr, &rel, &folder)) return rom;
    folder = nanoUtf8Upper(folder);
    return rel + " [" + folder + "]";
}

void NanoMenu::esdeInfoOpen(int sysIdx, int romIdx) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    if (romIdx < 0 || romIdx >= (int)mXmbSystems[sysIdx].roms.size()) return;
    esdeEnsureGamelistLoaded(sysIdx, kGlWait);
    mEsdeInfoRom = mXmbSystems[sysIdx].roms[romIdx];
    mEsdeInfoLoc = esdeRomLocation(mEsdeInfoRom);
    mEsdeInfoScroll = 0.0f; mEsdeInfoMaxScroll = 0.0f; mEsdeInfoAnim = 0.0f; mEsdeInfoPageBack.clear();
    mEsdeInfoActive = true;
    ps3Sfx(PS3_SFX_OK);
    mDisplayDirty = true;
}

// A rating as stars out of five when it is a score (ES-DE's 0-1, ScreenScraper's n/20), else
// as written (TheGamesDB gives an age rating).
static bool esdeRatingStars(const std::string& r, int& stars) {
    if (r.empty()) return false;
    char* end = nullptr;
    double v = strtod(r.c_str(), &end);
    if (end == r.c_str()) return false;
    double frac;
    if (*end == '/') {
        double d = strtod(end + 1, nullptr);
        if (d <= 0.0) return false;
        frac = v / d;
    } else if (*end == '\0' && v >= 0.0 && v <= 1.0) {
        frac = v;
    } else {
        return false;
    }
    stars = std::max(0, std::min(5, (int)lround(frac * 5.0)));
    return true;
}

void NanoMenu::renderEsdeInfo() {
    if (mEsdeInfoActive && !mVidActive && mVidEnterT > 0.001f)   // the game's video fading out
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight});
    if (!mEsdeInfoActive || mVidActive || mVidEnterT > 0.001f) return;
    // Touch: a tap outside the panel closes it (as B does); a drag over the text scrolls it.
    mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this]() {
        if (mEsdeInfoActive && !mPdfActive && !mVidActive) { esdeOverlayKey(BTN_EAST); mDisplayDirty = true; }
    });
    mEsdeInfoAnim = std::min(1.0f, mEsdeInfoAnim + 1.0f / 8.0f);
    if (mEsdeInfoAnim < 1.0f) mDisplayDirty = true;
    drawEsdeInfoPanel(mEsdeInfoAnim, false);
}

void NanoMenu::drawEsdeInfoPanel(float a, bool inViewer) {
    const float W = (float)mWidth, H = (float)mHeight, unit = std::min(W, H);
    const bool vertical = H > W;
    esdeDrawMenuBackdrop(a);
    float accent[3]; minimaAccent(accent[0], accent[1], accent[2]);
    const EsdeMenuCol mc = esdeMenuColors(accent);

    const ScrapeEntry* se = esdeMetaFor(mEsdeInfoRom);
    std::string title;
    if (se && !se->title.empty()) title = se->title;
    else {
        size_t sl = mEsdeInfoRom.find_last_of('/');
        title = sl == std::string::npos ? mEsdeInfoRom : mEsdeInfoRom.substr(sl + 1);
        size_t dot = title.find_last_of('.');
        if (dot != std::string::npos && dot > 0) title = title.substr(0, dot);
    }
    title = nanoUtf8Upper(title);

    // The detail rows ES-DE's metadata editor shows, those the game has.
    std::vector<std::pair<std::string, std::string>> rows;
    int stars = -1;
    if (se) {
        if (esdeRatingStars(se->rating, stars)) rows.push_back({"RATING", std::string()});
        else if (!se->rating.empty())           rows.push_back({"RATING", se->rating});
        if (!se->releaseDate.empty()) rows.push_back({"RELEASE DATE", se->releaseDate});
        if (!se->developer.empty())   rows.push_back({"DEVELOPER", se->developer});
        if (!se->publisher.empty())   rows.push_back({"PUBLISHER", se->publisher});
        if (!se->genre.empty())       rows.push_back({"GENRE", se->genre});
        if (!se->players.empty())     rows.push_back({"PLAYERS", se->players});
        if (se->lastPlayed.size() >= 8 && se->lastPlayed.compare(0, 8, "19700101") != 0)   // ES-DE's "never"
            rows.push_back({"LAST PLAYED", se->lastPlayed.substr(0, 4) + "-" + se->lastPlayed.substr(4, 2) + "-" + se->lastPlayed.substr(6, 2)});
        if (!se->playCount.empty() && se->playCount != "0") rows.push_back({"TIMES PLAYED", se->playCount});
    }
    const std::string desc = se ? se->synopsis : std::string();

    // Panel geometry, as the options menu's.
    const float menuW = std::min(H * 1.05f, W * (vertical ? 0.94f : 0.90f));
    const float locH = mEsdeInfoLoc.empty() ? 0.0f : unit * 0.04f;
    const float titleH = unit * 0.11f + locH, rowH = unit * 0.062f, footerH = unit * 0.04f;
    const float padX = menuW * 0.05f;
    const float rowSc = (unit * 0.033f) / (float)FONT_CHAR_H, glyphH = unit * 0.033f;
    const float descSc = (unit * 0.030f) / (float)FONT_CHAR_H, descLineH = unit * 0.042f;
    std::vector<std::string> lines;
    if (!desc.empty()) lines = wrapTextToWidth(desc, descSc, menuW - 2.0f * padX);
    const float descH = lines.empty() ? 0.0f : unit * 0.02f + lines.size() * descLineH + unit * 0.02f;
    const float contentH = rows.size() * rowH + descH;
    const float maxBodyH = H * (vertical ? 0.70f : 0.80f) - titleH - footerH;
    const float bodyH = std::max(rowH, std::min(contentH, maxBodyH));
    mEsdeInfoMaxScroll = std::max(0.0f, contentH - bodyH);
    mEsdeInfoScroll = std::max(0.0f, std::min(mEsdeInfoScroll, mEsdeInfoMaxScroll));
    mEsdeInfoViewH = bodyH;
    if (bodyH != mEsdeInfoLayoutH || contentH != mEsdeInfoLayoutContent) {   // rotated, re-wrapped
        mEsdeInfoLayoutH = bodyH; mEsdeInfoLayoutContent = contentH;
        mEsdeInfoPageBack.clear();
    }
    mEsdeInfoLines.clear();
    for (size_t i = 0; i < rows.size(); i++) {
        const float t = i * rowH + (rowH - glyphH) * 0.5f;
        mEsdeInfoLines.push_back({t, t + glyphH});
    }
    for (size_t i = 0; i < lines.size(); i++) {
        const float t = rows.size() * rowH + unit * 0.02f + i * descLineH;
        mEsdeInfoLines.push_back({t, t + unit * 0.030f});
    }
    const float menuH = titleH + bodyH + footerH;
    const float menuX = (W - menuW) * 0.5f;
    const float menuY = H * 0.13f + (1.0f - a) * unit * 0.03f;
    const float rad = unit * 0.028f;   // corner radius as a fraction of the screen
    drawRoundedRect(menuX, menuY, menuW, menuH, rad, mc.frame[0], mc.frame[1], mc.frame[2], a);
    if (!inViewer) mTouch.block({menuX, menuY, menuW, menuH});

    const float titleSc = (unit * 0.045f) / (float)FONT_CHAR_H;
    float tsc = titleSc, tw = measureText(title.c_str(), tsc);
    if (tw > menuW - 2.0f * padX) { tsc *= (menuW - 2.0f * padX) / tw; tw = menuW - 2.0f * padX; }
    drawText(title.c_str(), menuX + (menuW - tw) * 0.5f, menuY + (titleH - locH - unit * 0.045f * (tsc / titleSc)) * 0.5f,
             tsc, mc.title, mc.title, mc.title, a);
    if (locH > 0.0f) {
        // Shrunk to fit, down to two thirds; a longer one keeps its end (the file name).
        const float locSc = (unit * 0.028f) / (float)FONT_CHAR_H, maxW = menuW - 2.0f * padX;
        std::string loc = mEsdeInfoLoc;
        float lsc = locSc, lw = measureText(loc.c_str(), lsc);
        if (lw > maxW) {
            lsc = std::max(locSc * 0.67f, locSc * maxW / lw);
            lw = measureText(loc.c_str(), lsc);
            size_t cut = 0;
            while (lw > maxW && cut + 1 < loc.size()) {
                do { cut++; } while (cut < loc.size() && (loc[cut] & 0xC0) == 0x80);   // whole UTF-8 characters
                lw = measureText(("..." + loc.substr(cut)).c_str(), lsc);
            }
            if (cut > 0) loc = "..." + loc.substr(cut);
        }
        // A path, so left to right in every language.
        drawText(nanoBidiLtr(loc).c_str(), menuX + (menuW - lw) * 0.5f, menuY + titleH - locH - unit * 0.005f,
                 lsc, mc.prim, mc.prim, mc.prim, a);
    }

    const float bodyY = menuY + titleH;
    if (mEsdeInfoMaxScroll > 0.0f) {   // a drag over the text scrolls it
        const float pitch = unit * 0.02f;
        mTouch.scroll({menuX, bodyY, menuW, bodyH}, TouchZones::kUpDown, pitch, [this, pitch](int dir) {
            if (!mEsdeInfoActive && !mEsdeViewerActive) return false;
            const float sc = std::max(0.0f, std::min(mEsdeInfoMaxScroll, mEsdeInfoScroll + dir * pitch));
            if (sc == mEsdeInfoScroll) return false;
            mEsdeInfoScroll = sc;
            mEsdeInfoPageBack.clear();
            mDisplayDirty = true;
            return true;
        });
    }
    scissorLogicalRect(menuX, bodyY, menuW, bodyH);
    float y = bodyY - mEsdeInfoScroll;
    const float sepH = std::max(1.0f, unit * 0.0014f);   // one pixel at 720 lines, scaled
    if (rows.empty() && lines.empty()) {
        const char* msg = trDyn("NO INFORMATION FOR THIS GAME");
        float mw = measureText(msg, rowSc);
        drawText(msg, menuX + (menuW - mw) * 0.5f, y + (rowH - glyphH) * 0.5f, rowSc, mc.sec, mc.sec, mc.sec, a);
    }
    for (const auto& r : rows) {
        drawQuad(menuX, y, menuW, sepH, mc.sep[0], mc.sep[1], mc.sep[2], a);
        const float ty = y + (rowH - glyphH) * 0.5f;
        const char* rowLabel = trDyn(r.first.c_str());
        drawText(rowLabel, menuX + padX, ty, rowSc, mc.prim, mc.prim, mc.prim, a);
        const float labelW = measureText(rowLabel, rowSc);
        if (r.first == "RATING" && r.second.empty() && stars >= 0) {
            const char* five = "\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85";   // five stars
            const float sw = measureText(five, rowSc);
            const float sx = menuX + menuW - padX - sw;
            drawText(five, sx, ty, rowSc, mc.sep[0], mc.sep[1], mc.sep[2], a);
            std::string lit;
            for (int k = 0; k < stars; k++) lit += "\xE2\x98\x85";
            if (!lit.empty()) drawText(lit.c_str(), sx, ty, rowSc, mc.sec, mc.sec, mc.sec, a);
        } else {
            float vsc = rowSc, vw = measureText(r.second.c_str(), vsc);
            const float avail = menuW - 2.0f * padX - labelW - menuW * 0.04f;
            if (avail > 0.0f && vw > avail) { vsc *= avail / vw; vw = avail; }
            drawText(r.second.c_str(), menuX + menuW - padX - vw, y + (rowH - glyphH * (vsc / rowSc)) * 0.5f,
                     vsc, mc.sec, mc.sec, mc.sec, a);
        }
        y += rowH;
    }
    if (!lines.empty()) {
        drawQuad(menuX, y, menuW, sepH, mc.sep[0], mc.sep[1], mc.sep[2], a);
        y += unit * 0.02f;
        for (const auto& l : lines) {
            if (y + descLineH >= bodyY && y <= bodyY + bodyH)
                drawText(l.c_str(), menuX + padX, y, descSc, mc.prim, mc.prim, mc.prim, a);
            y += descLineH;
        }
    }
    glDisable(GL_SCISSOR_TEST);
    // More below / above.
    if (mEsdeInfoMaxScroll > 0.0f) {
        const float ix = menuX + menuW - padX * 0.5f;
        if (mEsdeInfoScroll > 0.5f) drawText("^", ix, bodyY + unit * 0.005f, rowSc, 0.7f, 0.7f, 0.7f, a);
        if (mEsdeInfoScroll < mEsdeInfoMaxScroll - 0.5f)
            drawText("v", ix, bodyY + bodyH - glyphH - unit * 0.005f, rowSc, 0.7f, 0.7f, 0.7f, a);
    }

    std::vector<std::pair<std::string, std::string>> prompts;
    if (inViewer && !mEsdeViewerFiles.empty()) prompts.push_back({"left/right", "media"});
    const bool upDownMedia = inViewer && (!mEsdeViewerManual.empty() || !mEsdeViewerVideo.empty());
    if (inViewer) esdeViewerMediaHelp(prompts);
    if (mEsdeInfoMaxScroll > 0.0f) prompts.push_back({upDownMedia ? "lr" : "up/down", "scroll"});
    prompts.push_back({"b", inViewer ? "close" : "back"});
    esdeDrawPlainHelp(prompts, a);
}

// ------------------------------------------------------------------ viewer / information input

void NanoMenu::esdeOverlayCloseAll() {
    pdfClose();
    if (!mEsdeViewerActive && !mEsdeInfoActive) return;
    mEsdeViewerActive = false; mEsdeInfoActive = false;
    mEsdeViewerFiles.clear(); mEsdeViewerTypes.clear();
    if (mEsdeViewerTex) { glDeleteTextures(1, &mEsdeViewerTex); mEsdeViewerTex = 0; }
    mEsdeViewerTexIdx = -1;
    mDisplayDirty = true;
}

bool NanoMenu::esdeOverlayNav(NavDir dir) {
    if (mPdfActive) return pdfNav(dir);
    if (!mEsdeViewerActive && !mEsdeInfoActive) return false;
    if (mVidActive) return false;                 // the game's video player takes the keys
    if (mVidEnterT > 0.001f) return true;         // and nothing reaches the game list while it fades out
    if (mEsdeViewerActive) {
        // A held key does not go on repeating into the manual or the video it opened.
        if (dir == NavDir::Up && !mEsdeViewerManual.empty())  { pdfOpen(mEsdeViewerManual); mNavRepeatHold = true; return true; }
        if (dir == NavDir::Down && !mEsdeViewerVideo.empty()) { esdePlayGameVideo(mEsdeViewerVideo); mNavRepeatHold = true; return true; }
        const int n = (int)mEsdeViewerFiles.size() + 1;   // the information page, then each image
        if (n > 1 && (dir == NavDir::Left || dir == NavDir::Right)) {
            mEsdeViewerIdx = (mEsdeViewerIdx + (dir == NavDir::Right ? 1 : n - 1)) % n;
            esdeSfx(4);
            mDisplayDirty = true;
            return true;
        }
        if (mEsdeViewerIdx != 0) { mDisplayDirty = true; return true; }
        // on the information page up/down scroll it, below
    }
    if (mEsdeInfoActive || mEsdeViewerActive) {
        const float step = std::min((float)mWidth, (float)mHeight) * 0.084f;
        if (dir == NavDir::Up || dir == NavDir::Down) mEsdeInfoPageBack.clear();
        if (dir == NavDir::Up)   mEsdeInfoScroll = std::max(0.0f, mEsdeInfoScroll - step);
        if (dir == NavDir::Down) mEsdeInfoScroll = std::min(mEsdeInfoMaxScroll, mEsdeInfoScroll + step);
        mDisplayDirty = true;
        return true;
    }
    return false;
}

// A page of the information panel: the last line on screen (whole, or cut by the bottom edge) moves
// to the top, a small gap above it so no glyph is clipped. Back returns to where the page turned
// from; past that (after scrolling with Up/Down), the first line moves to the bottom.
float NanoMenu::esdeInfoPageScroll(int dir) {
    const float s = mEsdeInfoScroll, view = mEsdeInfoViewH;
    if (dir < 0 && !mEsdeInfoPageBack.empty()) {
        const float back = mEsdeInfoPageBack.back();
        mEsdeInfoPageBack.pop_back();
        if (back < s) return back;
        mEsdeInfoPageBack.clear();
    }
    const float gap = std::min((float)mWidth, (float)mHeight) * 0.006f;
    float t = s + dir * view;
    if (dir > 0) {
        for (auto it = mEsdeInfoLines.rbegin(); it != mEsdeInfoLines.rend(); ++it)
            if (it->first < s + view - 0.5f) { t = it->first - gap; break; }
        if (t <= s + 0.5f) t = s + view - gap;           // a line taller than the window
        t = std::max(0.0f, std::min(mEsdeInfoMaxScroll, t));
        if (t > s) mEsdeInfoPageBack.push_back(s);
        return t;
    }
    for (const auto& l : mEsdeInfoLines)
        if (l.second > s + 0.5f) { t = l.second + gap - view; break; }
    if (t >= s - 0.5f) t = s - view + gap;
    // Above the first line's bottom there is nothing left to show but the top.
    if (!mEsdeInfoLines.empty() && t < mEsdeInfoLines.front().second) t = 0.0f;
    return std::max(0.0f, std::min(mEsdeInfoMaxScroll, t));
}

bool NanoMenu::esdeOverlayKey(int code) {
    if (mPdfActive) return pdfKey(code);
    if (!mEsdeViewerActive && !mEsdeInfoActive) return false;
    if (mVidActive) return false;                 // the game's video player takes the keys
    if (mVidEnterT > 0.001f) {                    // fading out: Home still leaves, nothing else gets through
        if (code != KEY_F10 && code != BTN_MODE && code != KEY_HOMEPAGE) return true;
        esdeOverlayCloseAll();
        return false;
    }
    switch (code) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
        return false;                                   // navPress -> esdeOverlayNav
    case BTN_TL: case BTN_TR:                           // scroll the information a page
        if (mEsdeInfoActive || mEsdeViewerIdx == 0) mEsdeInfoScroll = esdeInfoPageScroll(code == BTN_TL ? -1 : 1);
        break;
    case BTN_TL2: case BTN_TR2:                         // first / last image, top / bottom
        if (mEsdeViewerActive) mEsdeViewerIdx = code == BTN_TL2 ? 0 : (int)mEsdeViewerFiles.size();
        if (mEsdeInfoActive) { mEsdeInfoScroll = code == BTN_TL2 ? 0.0f : mEsdeInfoMaxScroll; mEsdeInfoPageBack.clear(); }
        break;
    case BTN_EAST: case KEY_BACK: case KEY_ESC: case BTN_SOUTH: case KEY_ENTER:
    case BTN_NORTH: case BTN_WEST: case BTN_START: case BTN_SELECT:
        esdeOverlayCloseAll();
        if (code == BTN_SELECT) mSelectSearchArmed = false;   // its release must not open Game Options
        ps3Sfx(PS3_SFX_BACK);
        break;
    case KEY_F10: case BTN_MODE: case KEY_HOMEPAGE:   // leave, and let the key do its own job
        esdeOverlayCloseAll();
        return false;
    default:
        break;
    }
    mDisplayDirty = true;
    return true;
}

}  // namespace android
