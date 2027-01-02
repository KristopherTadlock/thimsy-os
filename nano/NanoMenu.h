/*
 * Copyright (C) 2026 GammaOS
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

#ifndef GAMMAOS_NANO_MENU_H
#define GAMMAOS_NANO_MENU_H

#include <math.h>
#include <stdint.h>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>
#include <set>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <deque>
#include <condition_variable>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "NanoFolderLister.h"
#include "NanoBrowserPad.h" // mBrowserHintEdge
#include <optional>

#include "NanoDpadAxis.h"
#include "NanoDpadDefaults.h"   // mDpadAxisEdge
#include "NanoFrameFlag.h"
#include "NanoLibraryFile.h"   // nano_music.json, nano_video.json and nano_photo.json, written on a thread
#include "NanoLibraryRead.h"
#include "NanoRomFolders.h"
#include "NanoStartupWork.h"
#include "NanoListMove.h"   // listmove::DeletedFiles
#include "NanoPosterCache.h"   // the video rows' posters
#include "NanoRelaxed.h"     // what a worker reads or writes beside the render thread (CU-NANO-HEAP)
#include "NanoHudPark.h"   // the volume/brightness bar over a game (parity-08)

#include "NanoThreadPriority.h"   // nanoThreadNormalPriority
#include "NanoWorkerExit.h"
#include "NanoStreamList.h"   // the lists of Internet Radio and IPTV

#include "NanoMenuSettingsTree.h"
#include "NanoOsk.h"
#include "NanoKeyboardText.h"   // what a physical keyboard's keys type
#include "NanoTouch.h"
#include "NanoTouchViz.h"   // Show Touches / Pointer Location model (parity-13)
#include "NanoTouchMount.h"   // the touchscreen's mounting for the DRM-direct home (W40-C10)
#include "NanoDisplayTarget.h"   // touchRoute, where the touchscreen's touches go
#include "NanoAudio.h"
#include "NanoMenuSounds.h"   // the DSi home's music: when its stream opens and closes
#include "NanoTsDemux.h"
#include "NanoAviDemux.h"
#include "NanoScraper.h"
#include "NanoScrapeQueue.h"
#include "NanoScrapePlan.h"  // a game's "not found" note (ScrapeEntry::notFound)
#include "NanoJson.h"
#include "NanoEsdeTheme.h"
#include "NanoEsdeArt.h"      // which of the theme engine's pictures stay in graphics memory
#include "NanoMenuBackdrop.h" // when the blurred home behind the ES-DE menu is taken again
#include "NanoSystemsHeal.h"
#include "NanoSyncthing.h"  // Syncthing REST client + model (Settings > Syncthing)
#include "NanoSyncthingWorker.h"  // the thread that talks to it
#include "NanoNdsBanner.h"   // DS ROM banner icon + title (DSi theme)   // ES-DE theme engine model (fourth home theme)
#include "NanoArchive.h"     // File Explorer archive browse / extract / compress
#include "NanoManual.h"      // a game's manual: what its viewer keeps of the pages
#include "NanoBackToGames.h"  // Back at a home theme's top level (CU-BACK-GAMES)
#include "NanoBiosWorker.h"  // BIOS installer worker state
#include "NanoFileJob.h"     // copy engine (folder copies, microSD moves)
#include "NanoMoveGate.h"    // what waits while emulator files move
#include "NanoWifiResult.h"  // how a Wi-Fi connect attempt ended (wrong password, not found, timeout)
#include "NanoMonitorMode.h" // a monitor's output modes (External Display > Output Resolution)
#include "NanoOverlayPause.h" // the game's pause under the overlays (OA-69 Q4, OA-71)
#include "NanoMenuMemory.h"
#include "NanoOverlayRaise.h" // the menu built ahead behind a running app or the home (overlayraise::Ahead)
#include "NanoIconLater.h"   // icon textures whose pixels a worker makes
#include "NanoConfirm.h"     // the No / Yes behind Close Game / Close App
#include "NanoAppIcons.h"    // which file an app's icon is (CU-APP-ICONS)
#include "NanoAppOrder.h"    // pinned apps first in the ES-DE home's Applications
#include "NanoPlatformArt.h" // the pictures PortMaster's ports bring with them
#include "NanoHelpRow.h"     // which prompts a row of button hints shows, and how it fits (CU-HELP-ROW)
#include "NanoDebugGate.h"   // USB / Wireless Debugging's credential gate and copy notice (parity-14)
#include "NanoFocus.h"       // who has focus when the overlay is raised
#include "NanoCloseLabel.h"  // nanoclose::LiveFacts, closeLiveFacts's answer
#include "NanoRescueShm.h"   // the heartbeat nano-rescue watches
#include "NanoOverlayGate.h" // one overlay at a time over a game (single53)
#include "NanoScreenChoice.h" // the main screen swap: holds and the settle wait
#include "NanoScreenRoles.h"  // the built-in screen as the main screen: where the menus and apps go
#include "NanoPrompt.h"      // Nano mode's pop-ups: the request, the press rule, the layout
#include "NanoHotkeyCombo.h" // the hotkey combo (Off by default)
#include "NanoUsbGuard.h"    // the USB link to a computer kept steady under a file transfer
#include "NanoWriteBuffer.h" // the kernel's write buffer sized for the storage being written
#include "NanoM3u.h"         // a music playlist that is the player's .m3u file: changes to it
#include "NanoDiscs.h"       // multi-disc games: an .m3u's discs and the disc a launch starts on
#include "NanoLaunchGuard.h" // what a launch does about the app that runs, and a launch that never drew
#include "NanoReturnPlace.h" // find a launched ROM again in the lists, so the menu returns to its game
#include "NanoEsdePage.h"      // a page of a game list of the ES-DE home
#include "NanoEsdePlatforms.h" // Applications and Recently Played in the ES-DE platforms list
#include "NanoFirstPad.h"   // whose hotkeys Nano takes with Controller Enable off
#include "NanoExtPads.h"  // External Controllers: the rows, the picker, the lights (player_slots_plan.md 10)
#include "NanoSlots.h"   // padmerge56: Controller Enable/Merge readers (sections 13, 14)
#include "NanoWaveRules.h"   // which look has the wave, and the still picture of the others' background
#include "NanoSearchHome.h"  // the search view's home: the five recent games (+ See more...), then the favorites
#include "NanoMenuRowRules.h" // rows shown only where their backend is in the image (CU-ROWS)

namespace nanoplat {
struct PadActionApp;   // NanoPlatform.h: a Per-App Actions app (NanoMenu::perAppActionApps)
}  // namespace nanoplat
namespace nanolaunch {
enum class LaunchRefusal : int;   // NanoLaunch.h: why a game's launch intent could not be made
}  // namespace nanolaunch
namespace nanoseam { namespace setupinstall { enum class Result : int; } }   // platform/seams/SetupInstall.h
namespace setuprules { enum class Page : int; }   // NanoSetupRules.h

#include <ft2build.h>
#include FT_FREETYPE_H

#include <sys/system_properties.h>   // prop_info (PropEdge)
#include <utils/Thread.h>
#include <binder/IBinder.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android/sensor.h>   // ASensor NDK (PSP clock gyro/accel parallax)
#include <android/looper.h>   // ALooper for the sensor event queue

class NanoVideo;   // global; HW video decoder (NanoVideo.h). Forward-declared to keep gui/ headers out of NanoMenu.h.
class NanoDvbSub;  // global; DVB bitmap subtitle decoder (NanoDvbSub.h).
class LibretroRunner;  // global; Quick Resume's preview (LibretroRunner.h).
typedef struct AMediaFormat AMediaFormat;   // NDK media format (kept opaque here; pointer member only).
struct input_event;   // <linux/input.h>

namespace android {

namespace nanofont { class FontSet; }   // NanoFontSet.h
class Surface;
class SurfaceComposerClient;
class SurfaceControl;
class GraphicBuffer;
struct NanoBmapUi;   // NanoMenuButtonMap.cpp
namespace bmap { struct MenuFocus; struct DeviceId; }
namespace typec { struct View; }   // NanoTypec.h
namespace orienttoken { struct Inputs; }   // NanoOrientToken.h
namespace fexp { struct ShareDelete; }   // NanoFileExplorerRules.h

// FrameFlag (the "something to draw" flag that wakes the render loop) is in NanoFrameFlag.h.

// Release/restore the Bluetooth bluesleep LPM wakelock around the framework-owned
// (overlay / SurfaceFlinger) screen-off path so a held bluesleep does not block
// suspend-to-RAM while an app is foreground. Defined in NanoMenuInput.cpp; mirrors
// the enterDrmSleep fix for nano's own DRM-home sleep. `disabled` is the caller's latch.
void nanoBtLpmSuspendGate(bool screenOff, bool& disabled);

// nanoPkgListRead (the indexed sysprop package lists, which loadInstalledApps reads for
// persist.gammaos.nano.extra_apps) is NanoPkgList.h's.

// Adapter that lets the shared NanoSliderHud spec draw through NanoMenu's
// private GL primitives (drawQuad/drawText/measureText). Defined in
// NanoMenuSystem.cpp; friended so the volume/brightness HUD looks
// the same in every theme.
struct NanoMenuSliderBackend;

// The render thread's page faults (NanoMenuOverlay.cpp): `major` had to bring the page back, from the
// disk or from zram, `minor` found it in memory.
struct OverlayFaults { long major = 0, minor = 0; };
OverlayFaults overlayThreadFaults();

// The home's page lock is through, or there is none (NanoMenuOverlay.cpp; set where it is made).
extern std::atomic<bool> gHomePagesLocked;

static const int MAX_PARTICLES = 150;
static const int NUM_EFFECTS = 22; // total effect IDs (some disabled)

struct Particle {
    float x, y, vx, vy, size;
    float r, g, b, a;
    float life, phase;
};

struct GlyphInfo {
    float u0, v0, u1, v1;  // UV coords in atlas
    int bmpW, bmpH;        // raw bitmap size in atlas
    int bearingX, bearingY; // offset from baseline
    int advance;            // horizontal advance in pixels
    bool color;             // true for color emoji (BGRA)
    float scaleW, scaleH;  // display scale (for emoji normalization)
    // A letter whose font is not (all) read yet, with the width it will have and no picture (bmpW 0): its key
    // in mGlyphCache. 0: the letter is here.
    uint64_t awaited = 0;
    bool asked = false;     // its font has been asked for it (NanoFontSet.h); a text only measured asks for nothing
    bool guessed = false;   // its width is not known yet either
};

// Static, table-driven 1:1 copy of the web index.html DATA[] tree. One entry
// per menu item; children point into the same static array space. The tree is
// generated straight from the web source in NanoMenuPS3Data.h. Namespace scope
// so the static const tables in NanoMenuPS3Menu.cpp can reference them.
struct Ps3DataItem {
    const char* name;
    int icon;               // xmb_icon index (NNN); -1 = special (PS Store)
    const char* desc;       // may be null
    const char* value;      // may be null
    int action;             // 0 none, 1 dialog, 2 landing
    const Ps3DataItem* children;
    int childCount;
};
struct Ps3DataCat {
    const char* id;
    const char* name;
    int icon;               // category xmb_icon index
    const Ps3DataItem* items;
    int itemCount;
};

// Authentic PS3 XMB nav effect ids (firmware system_plugin). At namespace scope so both the file-static
// player array in NanoMenuPS3Boot.cpp and the nav call sites in NanoMenuPS3Menu.cpp can name them.
enum Ps3SfxId { PS3_SFX_CURSOR = 0, PS3_SFX_OK, PS3_SFX_BACK, PS3_SFX_CATEGORY, PS3_SFX_OPTION,
                PS3_SFX_ERROR, PS3_SFX_COUNT };

// DSi interactive SFX ids (nav_blip / app_launch / settings_nav / settings_back / settings_enter).
// At namespace scope so the file-static player array in NanoMenuPS3Boot.cpp and the call sites in
// other TUs (e.g. the Wi-Fi manage dialog in NanoMenuSettings.cpp) can name them.
enum NdsSfxId { NDS_SFX_NAV = 0, NDS_SFX_LAUNCH, NDS_SFX_SET_NAV, NDS_SFX_SET_BACK, NDS_SFX_SET_ENTER,
                NDS_SFX_COUNT };

// Minima (NextUI-inspired) interactive SFX ids: soft/premium nav/select/back/drill/error blips,
// composed for the minimal list theme. At namespace scope for the same reason as the sets above.
enum MinimaSfxId { MIN_SFX_CURSOR = 0, MIN_SFX_OK, MIN_SFX_BACK, MIN_SFX_DRILL, MIN_SFX_ERROR,
                   MIN_SFX_COUNT };

// What an overlay launch over a running app writes of its own game (or that it has none), kept with the
// launch and written as it goes ahead, not at the pick (NanoMenu::overlayLaunchCommand): a launch that waits,
// is refused, or ends with the old game leaves the old game's record and Quick Resume prime, still true.
struct OverlayLaunchKeys {
    // The record of what runs, for the button map over it (setLaunchGame): None leaves what is there.
    enum class Record { None, App, Game } record = Record::None;
    std::string system, rom, core;   // a game's ROM folder, launched file and core path ("" standalone)
    // Quick Resume: Set primes this game (rom, core and its name), Clear drops an older prime (a standalone,
    // an app), Leave writes nothing.
    enum class Prime { Leave, Clear, Set } prime = Prime::Leave;
    std::string qrName;
    // D-pad defaults (NanoDpadDefaults.h): a game's key in the library, for the worker to resolve (the disc
    // read can block on a share); an app's published value, resolved already.
    std::string dpadKey, dpadApp;
};

class NanoMenu : public Thread, public IBinder::DeathRecipient {
public:
    NanoMenu();
    virtual ~NanoMenu();

    // The platform's answers for NanoMenuRowRules.h's rows (nanoplat::get(); CU-ROWS). The firmware
    // answers true for all of them; Linux from its backend packages' markers, read once when the
    // capabilities object is made, so the menu caches them in mRowCaps at construction.
    static menurows::RowCaps platformRowCaps();

    // Shared volume/brightness HUD adapter (see NanoSliderHud.h).
    friend struct NanoMenuSliderBackend;
    // Recolouring adapter: draws the shared procedural HUD icons in a chosen ink colour
    // (for the DSi light-panel themed slider, where the white default would be invisible).
    friend struct IconInkBackend;

    sp<SurfaceComposerClient> session() const;

    // Overlay XMB: run as the power-hold in-game overlay (a translucent,
    // background-blurred SurfaceFlinger layer over the running app) instead of
    // the normal full-screen home. Set from main() before run() when invoked
    // with --overlay. See NanoMenuOverlay.cpp.
    void setOverlayMode(bool on) { mOverlayMode = on; }

    struct MenuItem {
        std::string label;
    };

    struct RecentEntry {
        std::string label;
        std::string romPath;
        std::string corePath;
        std::string coreName;
        std::string dbName;  // system/platform name from playlist
    };

    struct AppEntry {
        std::string packageName;
        std::string label;
    };

    // A user-chosen ROM scan location for a system. type 0 = raw filesystem
    // path, type 1 = SAF document-tree URI (resolved to rawHint for native
    // readdir, see the folder picker). Built-in systems with an empty
    // scanSources list fall back to the legacy default candidate paths.
    struct ScanSource {
        int type = 0;            // 0 = rawpath, 1 = safuri
        std::string value;       // raw absolute path, or content:// tree URI
        std::string rawHint;     // resolved raw mount for a safuri (optional)
        // 0 this folder only; 1, or -1 (added before the choice existed), with its subfolders.
        int subfolders = -1;
        // OA-56, the view's only (never stored): one of the default folders of this device's own system
        // in a card's system's deviceSources, scanned as deep as default folders are (Scan ROM
        // Subfolders), not as an added folder.
        bool deviceDefault = false;
    };

    // Launch routing discriminator (persisted as launchType in the config).
    enum XmbLaunchType {
        XLT_LIBRETRO_CORE = 0,   // RetroArch native-core / QR cache route (today's RA path)
        XLT_RETROARCH_INTENT = 1,// RetroArch via an am intent (content URI / extras)
        XLT_CUSTOM_PACKAGE = 2,  // arbitrary package via am intent (Daijisho-style)
    };

    struct XmbSystem {
        std::string id;            // stable unique key; for built-ins == original romDir
        bool builtin = true;       // seeded from kXmbSystemDefs (enables "reset to default")
        bool enabled = true;       // disabled systems are hidden from Game and never scanned
        // OA-55 Q15: no emulator is set for it on this device (no pick here and no image default), so it
        // is disabled here (enabled false) with no launch fields, until one is chosen
        // (gsEmulatorChosen). libraryEnabled keeps the library's own choice, which the card keeps.
        bool noEmuHere = false;
        bool libraryEnabled = true;
        // OA-56: made while no card was in use (systemMadeHere), so this device's own: shown beside the
        // card's systems, never written into the card's list (esdeSystemsJson), and never changed by a
        // card (NanoMenu::systemsView computes the view; nothing a card brings is stored into it).
        // Move ES-DE to microSD clears it when the card has no list yet (systemsToMovedCard, OA-60).
        bool deviceOnly = false;
        // OA-56, the view's only (systemsView): a system of this device's own shown under another id or
        // name than nano_systems.json keeps, because a different card system has its id, or a system the
        // view shows before it has its name (OA-60: "New System 2"). storedId and storedName are its own,
        // which every save writes (systemToJson); viewName is the name the view gave it, so a name the
        // user gives it is saved as theirs. All empty for any other system.
        std::string storedId;
        std::string storedName;
        std::string viewName;
        int order = 0;             // explicit sort key within the Game category
        std::string name;
        std::string shortname;
        std::string romDir;        // Directory name under ROMs/ (also default scan-path key)
        std::string coreSo;        // RetroArch core .so filename (empty for standalone)
        std::string launchPkg;     // Package name for standalone emulators
        std::string launchIntent;  // Intent template ({file.uri} placeholder)
        int launchType = XLT_LIBRETRO_CORE;
        std::string packageName;   // custom-package target (mirrors launchPkg)
        std::string launchArgs;    // extra am tokens appended to the intent (custom-package)
        std::string iconRef;       // builtin:N | retroarch:name | core:name | file:/abs | ""
        std::vector<ScanSource> scanSources; // user-chosen scan locations (empty = legacy default)
        // OA-56, the view's only (systemsView; never stored, never written to the card): on a card's
        // system that shows this device's own system (one system: the same platform, OA-60), that
        // system's folders the card's has not. Scanned beside its folders (they never replace its
        // default folders), so none of this device's games leaves the view.
        std::vector<ScanSource> deviceSources;
        // OA-60, the view's only: on a system in mXmbHeld, the id of the card's system whose entry shows it.
        std::string shownBy;
        // Default folder-name aliases the user has removed from this system's scan (lowercased,
        // e.g. "sfc"). Only consulted when scanSources is empty (default-scan mode); a removed alias
        // is skipped in buildScanCandidates so its ROMs/<alias> folders are no longer scanned.
        std::vector<std::string> disabledDefaultFolders;
        float iconR = 1.0f, iconG = 1.0f, iconB = 1.0f; // Icon color (tint)
        std::string acceptExts;    // Comma-separated accepted extensions
        std::string activePath;    // Primary path (largest collection) — for backward compat
        std::vector<std::string> activePaths; // ALL directories with ROMs for this system
        std::vector<std::string> roms;         // Sorted FULL PATHS (e.g., /storage/UUID/nes/game.nes)
        std::vector<std::string> displayNames; // Pre-stripped display names (parallel to roms)
        bool scanned = false;
        bool pathExists = false;
        uint32_t scanInputsGen = 0; // bumped when its folders or extensions change
        // Boxart/cover scraper per-system overrides (empty = inherit the global
        // Settings). scraperOverride: ""=default, "screenscraper", "thegamesdb",
        // "off". scrapeUser/scrapePass override the ScreenScraper account; scrapeKey
        // overrides the TheGamesDB key; scrapePlatform forces a ScreenScraper
        // systemeid when the auto romDir->platform map is wrong.
        std::string scraperOverride;
        std::string scrapeUser;
        std::string scrapePass;
        std::string scrapeKey;
        std::string scrapePlatform;
        bool isStandalone() const { return !launchPkg.empty(); }
    };

    struct SearchResult {
        int sysIdx;
        int gameIdx;
    };

    struct XmbRecentEntry {
        std::string romPath;       // Full ROM path for launch
        std::string coreSo;        // Core .so or empty for standalone
        std::string launchPkg;     // Package for standalone
        std::string launchIntent;  // Intent template for standalone
        std::string displayName;   // Game display name
        std::string systemName;    // System shortname (e.g. "NES")
        std::string romDir;        // ROM directory name
        bool standalone;
    };

    // A user Collection: a named group of games that can span systems (e.g. "TAC" holding
    // FF Tactics + Fire Emblem). Stored as ROM paths; resolved to the live system/rom at
    // display time so a collection game reuses the normal PS3_ROM launch/boxart/option menu.
    struct XmbCollection {
        std::string name;
        std::vector<std::string> roms;   // full ROM paths
        std::vector<std::string> esdeUnresolved;   // ES-DE collection lines naming no game here (kept as they are)
        std::vector<std::string> esdeRead;         // roms as read from its ES-DE file
        std::unordered_map<std::string, std::string> esdeLines;   // rom -> its line there
    };

    enum MenuState {
        MENU_MAIN = 0,
        MENU_RECENT = 1,
        MENU_APPS = 2,
        MENU_WIFI = 3,
        MENU_BT = 4,
        MENU_SETTINGS = 5,
        MENU_SETUP_WIZARD = 6,
    };

    enum SetupWizardStep {
        SETUP_WELCOME = 0,
        SETUP_LANGUAGE,
        SETUP_WIFI,
        SETUP_DATETIME,     // online: the date, time and formats found from the internet, to confirm
        SETUP_TIMEZONE,
        SETUP_INSTALLING,
        SETUP_SDCARD,       // a microSD card is in: keep ES-DE / emulator files on it (On/Off)
        SETUP_SDMOVE,       // the moves chosen there, without questions
        SETUP_BIOS,         // the BIOS dialog: install the files the emulators need from a folder
        SETUP_FINISH,
        SETUP_STEP_COUNT,
    };

    struct TimezoneEntry {
        std::string id;
        std::string display;
        int offsetMinutes;
        float lon = 0.0f;   // city longitude (deg) for the 3D globe selector
        float lat = 0.0f;   // city latitude (deg)
    };

    struct SettingsItem {
        std::string label;
        int action; // 0 = Wi-Fi screen, 1 = Bluetooth screen
    };

    struct WifiNetEntry {
        std::string ssid;
        std::string bssid;
        int rssi;            // dBm (e.g. -55)
        int security;        // 0=none, 1=wep, 2=wpa/wpa2, 3=wpa3, 4=owe
        int savedNetId;      // -1 if not saved
        bool connected;
    };

    struct BtDevEntry {
        std::string name;
        std::string address;
        bool bonded;
        bool connected;
        int  cod = 0;   // Bluetooth class-of-device (for the "Type" column)
    };

private:
    // Hold-to-repeat navigation direction. Declared here (before use in
    // member function signatures) so navPress/navRelease can reference it.
    enum class NavDir : int { None = 0, Up, Down, Left, Right };

    virtual bool        threadLoop();
    virtual status_t    readyToRun();
    status_t readyToRunSetup();   // readyToRun's work; a failure there ends the process
    virtual void        onFirstRef();
    virtual void        binderDied(const wp<IBinder>& who);

    // Input handling
    void openInputDevices();
    void checkInputHotplug();
    void pollInput();
    bool keyHeld(int code);
    // DRM-direct sleep: blank panels + backlights, drive PowerManager
    // suspend, block until a wake (power press or lid open), then
    // re-commit the modeset and restore. Shared by the power short-press
    // and the lid-close handlers. Returns false if the legacy
    // pre-boot_completed timeout initiated a shutdown (caller returns).
    // alreadyAsleep: the platform sleeps already (nanoplat::Power::heldDark), so nothing is asked of
    // it, and what is queued on the inputs is the press that asked for the sleep: not a wake.
    bool enterDrmSleep(bool alreadyAsleep = false);
    // CPU clock/governor while the screen is off: drop to powersave on screen-off and
    // re-apply the user's persisted performance mode on wake (NanoMenu.cpp).
    void nanoApplyPerfClock(const char* mode);   // apply a performance profile through platform/seams/PerfMode.h (firmware: setclock_<mode>.sh; Linux: perf:<mode>), CU-MENU-A-1
    void nanoRestorePerfClock();                 // re-apply persist.gammaos.performance_mode
    void olderImageStateClear();                 // one-time clearing of what only an older image leaves
    void nanoScreenOffClock();                   // screen off: powersave, the user's mode while MTP is in use
    void handleUp();
    void handleDown();
    void handleLeft();
    void handleRight();
    // Hold-to-repeat helpers. navPress() fires the matching handle* once
    // and arms the repeat tick; navRelease() clears it (pass NavDir::None
    // to clear unconditionally, e.g. on HAT/stick return to center when
    // we don't know which specific axis direction was held).
    // tickNavRepeat() is invoked once per frame from pollInput() and
    // fires handle* at an accelerating cadence while a direction is held.
    void navPress(NavDir dir);
    void navRelease(NavDir dir);
    void tickNavRepeat();
    void handleSelect();
    void handleBack();
    void loadRecentPlaylist();
    void loadInstalledApps();

    // Installed web browsers for the "Default Browser" picker. Unlike mAppEntries
    // (which filters out com.android.* / com.gammaos.* / system apps), this list is
    // curated by the framework (SystemServer.writeNanoBrowserCache -> ACTION_VIEW https
    // handlers) and written to /data/system/nano_browsers.txt as "pkg|Label|component".
    // component is the flattened ACTION_VIEW activity (pkg/Activity) so launchUrl can
    // hand ANY browser a resolvable ACTION_VIEW intent.
    struct BrowserEntry {
        std::string packageName;
        std::string label;
        std::string component;   // flattened pkg/Activity for the ACTION_VIEW handler
    };
    std::vector<BrowserEntry> mBrowserEntries;
    bool mBrowsersLoaded = false;
    int  mBrowsersGen = -1;                 // last sys.gammaos.nano.browsers_generation seen
    void loadInstalledBrowsers();           // parse /data/system/nano_browsers.txt
    void ensureBrowserList();               // reload on browsers_generation change; seed if absent
    std::string browserLabelForPkg(const std::string& pkg);  // human label for the value column

    // Launchable activities for the gamepad "Launch Activity" remap-action picker.
    // Written by SystemServer.writeNanoActivityCache (ACTION_MAIN + LAUNCHER) to
    // /data/system/nano_activities.txt as "pkg|Label|pkg/Activity" lines.
    struct ActivityEntry {
        std::string packageName;
        std::string label;
        std::string component;   // flattened pkg/Activity for the daemon's -n launch
    };
    std::vector<ActivityEntry> mActivityEntries;
    bool mActivitiesLoaded = false;
    int  mActivitiesGen = -1;
    void loadInstalledActivities();   // parse /data/system/nano_activities.txt
    void ensureActivityList();        // reload on activities_generation change

    // Every activity of every launchable app (nano_pkg_activities.txt), grouped by package - feeds
    // the slide "Launch Target" app -> activity picker (all activities, not just launchers).
    std::vector<ActivityEntry> mPkgActivityEntries;
    bool mPkgActivitiesLoaded = false;
    int  mPkgActivitiesGen = -1;
    void loadPackageActivities();     // parse /data/system/nano_pkg_activities.txt
    void ensurePackageActivities();   // reload on activities_generation change
    std::string mLaunchPickPkg;       // the package whose activity list the launch-target picker shows
    std::string launchTargetLabel(const std::string& value);              // human summary for the bound row
    // buildLaunchTargetAppSubmenu / buildLaunchTargetActivitySubmenu are declared with the other
    // Ps3Level builders further down (Ps3Level is not defined yet here).

    // XMB mode
    void initXmbSystems();
    // Dynamic systems config (/data/system/nano_systems.json, DE storage).
    // loadSystemsConfig parses the JSON into mXmbSystems; seedSystemsConfig
    // builds the default config from kXmbSystemDefs (+ legacy props) and
    // writes it; saveSystemsConfig serializes mXmbSystems back atomically.
    bool loadSystemsConfig();
    void seedSystemsConfig();
    bool mSystemsSeeded = false;   // seeded at this start: a first run, with no shipped build's picks (OA-55 Q5)
    void seedEmuDefaults();   // OA-38: the image's default emulators into the device's store, once
    void platformSystemsAdd();     // W40-D10: the platform's own systems (Linux's PortMaster), once each
    // The platform systems' folders added once, kept in nano_systems.json ("platformAdded").
    std::set<std::string> mPlatformSystemsAdded;
    // W40-D10: each platform system's own gamelist.xml (PlatformSystem::gamelist), by its folder name
    // in lower case, read before ES-DE's, whose entries win, for the system of that folder
    // (esdeEnsureGamelistLoaded), and the picture of its games that have none (PlatformSystem::icon).
    // Empty on Android: the firmware has no platform systems.
    struct PlatformGames { std::string gamelist, icon; };
    std::unordered_map<std::string, PlatformGames> mPlatformGames;
    PlatformGames platformGamesFor(int sysIdx) const;   // empty for any other system
    std::string platformGamelistFor(int sysIdx) const { return platformGamesFor(sysIdx).gamelist; }
    // The pictures the platform's games bring with them, in their own folders (PortMaster's ports), by the
    // game's path: found by the ROM scan, on its thread, and taken over with its results. scrapeEntryFor
    // hands the cover out where Nano has none of its own. Nano reads these files and never writes, moves or
    // deletes one: they are in no entry of mScrapeIndex. Empty on Android.
    struct PlatformArt {
        platformart::Art own;
        std::string icon;   // shown for a game without a picture
        bool operator==(const PlatformArt& o) const { return own == o.own && icon == o.icon; }
    };
    using PlatformArtMap = std::unordered_map<std::string, PlatformArt>;
    PlatformArtMap mPlatformArt;
    static PlatformArtMap platformArtFind(const PlatformGames& from, const std::vector<std::string>& roms);   // the scan's thread
    void platformArtAdopt(int sysIdx, PlatformArtMap found);
    const PlatformArt* platformArtOf(const std::string& romPath) const;   // null for a game of any other system
    void systemsWithoutEmuOff();   // OA-55 Q15: seeded systems with no image default here, disabled here
    void seededSystemsTakeImageDefaults();   // parity-02: seeded systems take the image defaults' launch fields
    bool saveSystemsConfig(bool quiet = false);   // false: not saved; quiet: without saying so
    // Cross-process config coherence: nanosecond mtime stamp of
    // nano_systems.json (-1 when absent) and the stamp of this process's last
    // load/save. The threadLoop polls the file and reloads when an external
    // nano (overlay vs DRM home) rewrote it.
    int64_t systemsConfigStamp() const;
    int64_t mSystemsCfgStamp = -1;
    // Render thread (NanoMenuHakux.cpp): hakuX's games folders kept to the Xbox system's ROM folders
    // (nanohakux::sync), after a systems save and when the home starts, as the RetroArch heal is.
    void hakuxFoldersFollow();
    // Render thread (NanoMenuRomSeed.cpp): each emulator's own ROM folder setting seeded with the folders of
    // the systems it plays (nanoromseed::sync), when ES-DE's ROM folder changes, a ROMs folder or the ES-DE
    // card's systems are imported, the home starts or a game closes. Adds only; see NanoRomSeed.h.
    void romSeedFollow();
    // Render thread: gives systems saved with Nano's own table the build's cores, and catalog-made
    // systems whose player cannot run one that can, once RetroArch's cores can be read
    // (nanosys::staleCoreRepairs, nanosys::playerRepair). Once per config: a healed one says so
    // ("healed" in nano_systems.json, mSystemsHealDone), so a player the user picks later is kept.
    void systemsHealTick();
    bool mSystemsHealChecked = false;
    bool mSystemsHealDone = false;
    int64_t mSystemsHealNextMs = 0;
    // Render thread, from systemsHealTick: a system for each split-off folder holding games that no
    // system scans (nanosys::splitFolderAdds), once per config ("healVersion" 2, mSplitHealDone). The
    // folders are found on a worker (mSplitHealScan 1, then 2 with mSplitHealFound).
    void splitFoldersHealTick();
    bool mSplitHealDone = false;
    int64_t mSplitHealNextMs = 0;
    std::atomic<int> mSplitHealScan{0};
    std::mutex mSplitHealLock;
    std::vector<nanosys::FoundFolder> mSplitHealFound;   // guarded by mSplitHealLock
    std::vector<std::string> mSplitHealIds;              // the catalog platforms the worker matched
    // Home category order + visibility (/data/system/nano_categories.json, DE
    // storage). Each entry is a stable kPs3DataCats id ("settings","photo",...)
    // paired with its shown/hidden flag. buildPs3Cats iterates this instead of
    // the source order so the user can hide + reorder the six data categories
    // (Quick Menu stays pinned first; Settings can never be hidden). Loaded once
    // in initPs3Menu and re-polled cross-process like nano_systems.json.
    std::vector<std::pair<std::string,bool>> mCatOrder;
    int64_t mCatOrderCfgStamp = -1;
    bool mCatOrderStale = false;
    std::string catOrderPath() const { return "/data/system/nano_categories.json"; }
    int64_t catOrderConfigStamp() const;
    void loadCatOrder();
    void saveCatOrder();
    bool catAlwaysShown(const std::string& id) const;   // Settings; Game on the ES-DE home
    void catOrderToggle(int idx);               // X: flip shown/hidden (anti-lockout guarded)
    void catOrderReorder(int idx, int dir);     // L1/R1: move a category up (-1) / down (+1)
    void catOrderRebuildCats();                 // rebuild home cats, keep focus on the same column by name
    // Per-item show/hide for STATIC submenu rows (Theme Settings > Home Categories > drill a
    // category). Stored in the SAME nano_categories.json (a "hiddenItems" string array), so it
    // shares the atomic write + cross-process stamp reload. The compound id is
    // "<catId>/<parentPath>/<itemName>" using the static Ps3DataItem.name of every ancestor,
    // which is stable (a renamed row: menurows::currentRowId) and unique within its sibling list. Applied at the two
    // choke points buildPs3Cats (first-level rows) + buildDataSubmenu (nested rows), so a hide
    // covers all three home themes (XMB / DSi / Minima) with no per-theme render change.
    std::unordered_set<std::string> mHiddenItems;
    bool isItemHidden(const std::string& id) const;   // true if this compound id is in the hidden set
    void itemHideToggle(const std::string& id);       // flip hidden/shown for a submenu item (anti-lockout guarded)
    // Max directory depth for recursive ROM subfolder scanning when the
    // "Scan ROM Subfolders" toggle (persist.gammaos.nano.rom.recursive) is on.
    // 0 = top level only (toggle off = the legacy one-level behavior).
    // (kRomScanMaxDepth is a file-static const in NanoMenuXmb.cpp - only the scanners need it.)
    // Consolidated ROM scan candidate-path builder (replaces the duplicated
    // logic in the scan thread, bgScanThreadFunc). Honors
    // scanSources when present, else reproduces the legacy default candidates.
    // withExternal false: only the folders it was given and its default folders on internal storage,
    // none found on the volumes mounted now (systemsView: an answer that does not hang on a mount).
    std::vector<std::string> buildScanCandidates(const XmbSystem& sys, bool withExternal = true,
                                                 RomFolders* folders = nullptr);
    static std::string scanPathOverride(const XmbSystem& sys);   // persist.gammaos.nano.xmb.<id>.path, "" when unset
    // buildScanCandidates plus <romsRoot>/<each folder name of the system> that exists there (ES-DE's
    // ROM folder; a system whose scan sources the user chose is left to them): what the emulators'
    // own ROM folders are seeded from (NanoMenuRomSeed.cpp).
    std::vector<std::string> romSeedCandidates(const XmbSystem& sys, const std::string& romsRoot);
    // DE cache path for a system's ROM list, keyed on the stable id.
    std::string xmbCachePath(const XmbSystem& sys) const {
        return "/data/system/nano_xmb_cache/" + sys.id + ".list";
    }
    void forceRescanAllSystems();
    // Drop the ROM caches + scanned flags and kick a fresh library rescan. Called
    // when the Scan ROM Subfolders / Group Multi-Disc (.m3u) toggles change so the
    // grouping baked into the cache is re-derived with the new setting.
    void romRescanFromSettings();
    void renderXmb();
    void launchXmbGame();
    void launchInstalledApp(const std::string& pkg, bool returnToApps);
    std::string appShortcutPackage(const std::string& romPath);
    bool launchSelectedAppShortcut();
    // The Android Games file naming pkg (a shown one before a hidden one), or "". hidden (may be
    // null) tells whether the returned file is hidden.
    std::string androidGameFile(const std::string& pkg, bool* hidden);
    void androidGameToggle(const std::string& pkg, const std::string& label);   // Applications options
    // The PNG is a game's icon the Android Games helper saved as its art (it marks what it writes).
    static bool androidGamesIcon(const std::string& path);
    // The game's app icon the helper keeps in its own folder, where a theme element asking for imageTypes
    // shows it: when the game has no picture of its own. "" = none.
    std::string androidGameIcon(const std::string& romPath, const std::string& imageTypes);
    void loadXmbRecent();
    void saveXmbRecent();
    void addXmbRecent(int sysIdx, int gameIdx);
    // True when the ROM is really there (content:// URIs are left to the framework's SAF layer).
    // Every launch path checks this so a deleted game reports itself instead of dying as a
    // "crashed" app launch.
    bool romFileExists(const std::string& romPath);
    // Launch-time existence check. Unlike romFileExists (which assumes a network share is present so
    // the render-thread pruner never blocks on a sleeping NAS), this DOES stat a share path - it runs
    // once, for the single game being launched, where a game deleted server-side must be caught before
    // the emulator black-screens on it (see the Recently Played launch guards).
    bool romLaunchExists(const std::string& romPath);
    bool romParentDirReachable(const std::string& romPath);  // true if the file's folder is stat-able
    void recentRemoveAt(int idx);     // drop one Recently Played row (a live stat proved it is gone)
    void showRomMissingMsg(const std::string& displayName);
    void showUnlaunchableMsg(const std::string& displayName, nanolaunch::LaunchRefusal why);   // buildLaunchIntent refused
    // {file.content} for a launch: the ID in the game file when the template uses it ("" when it
    // does not). False, with a message shown, when it is used and the file holds no valid ID.
    bool launchFileIdFor(const std::string& tmpl, const std::string& args, const std::string& romPath,
                         const std::string& displayName, std::string& id);
    // Pre-launch emulator guard (ES-DE style, checked lazily at launch). coreSoExists and
    // packageInstalled ask the platform (NanoPlatform.h's Emulators): the firmware stats the
    // RetroArch core .so and scans /data/system/packages.list, failing OPEN when it cannot check;
    // Linux fails closed. showEmuMissingMsg surfaces a theme-agnostic toast and we do not launch.
    bool coreSoExists(const std::string& coreSo);
    bool packageInstalled(const std::string& pkg);
    void showEmuMissingMsg(const std::string& displayName, bool standalone);
    // The program is on the games drive and cannot start from it now (Linux; platform/seams/Programs.h): says
    // why, and true. Asked before the two above; coreSo "" for an app and for a standalone emulator.
    bool programRefused(const std::string& coreSo, const std::string& pkg, bool game);
    void pruneStaleRecentEntries();   // drop Recently Played rows whose ROM is gone
    void gamesRefresh();              // Settings > Game Settings > Rescan Games
    // Centred message on the home menu, reusing the launch toast's panel (which the main render
    // path draws, so it is visible here - the photo viewer's message helper is not).
    void showXmbMessage(const std::string& line1, const std::string& line2 = std::string(),
                        int frames = 180);
    std::string mBusyLine1, mBusyLine2;   // empty = the default "Booting up..." launch wording
    bool mRecentPrunePending = false; // prune the recents once a rescan's results land

    // On-screen keyboard. Native reimplementation of the Leanback IME keyboard
    // extended into a multi-script input method. Runtime state is mOsk
    // (NanoOskState); layout data is kOskKb[] / kOskPopups[].
    // Implementation lives in NanoOsk.cpp.
    void closeOsk();                // dismiss (popup-aware)
    void oskType(char c);           // legacy thin ASCII insert, kept for callers
    void oskBackspace();            // delete one codepoint before the caret
    void oskConfirm();              // hand the typed text to the field's callback
    void renderOsk();
    // New OSK runtime (NanoOsk.cpp):
    void oskApplyLocale();          // choose layout from the active UI language
    void oskSetLanguage(const char* code, const char* region); // layout + IME
    void oskMoveCursor(NavDir dir); // geometric nearest-in-direction focus move
    void oskActivateKey(const OskKey& key); // dispatch a grid key (A on key)
    void oskTouchFrame();                   // SYN_REPORT: normalize + dispatch the live touch (secondary-panel OSK)
    void oskTouchAt(float px, float py, bool tap); // hit-test a logical point against the keys
    bool mOskOnSecondary = false;           // the OSK draws on the secondary panel (render's oskOnSecondary)
    // XMB touch (NanoMenuPS3Menu.cpp, through mTouch): the home column and category bar, the
    // option panel, the dialogs and the pickers register their inputs as they draw.
    void  xmbCancelTouchScroll();             // a D-pad press takes over: stop a fling, drop a resting finger
    bool  mXmbTouchStepping = false;          // a touch drag or fling is stepping the menu itself
    bool  xmbHomeTouch() const;               // the home column / category bar take touch (no modal over them)
    bool  xmbTouchItemStep(int depth, int dir);
    bool  xmbTouchCatStep(int dir);
    void  xmbTouchCat(int cat);
    void  xmbTouchRow(int depth, int cat, int row, bool hold);
    void  xmbOptTouchPanel(float panelLeft, float pitch);
    bool  xmbOptTouchStep(int dir);
    void  xmbOptTouchRow(int row);
    void  xmbOptTouchSubRow(int parent, int row);
    bool  xmbDlgIs(int kind, int type) const;
    void  xmbDlgTouchBase();
    void  xmbDlgTouchSide(float panelLeft);
    bool  xmbDlgTouchStep(int kind, int type, int dir);
    void  xmbDlgTouchRow(const TouchRect& r, int idx, bool button = false);   // button: acts as the finger lands
    void  xmbDlgTouchList(const TouchRect& area, float left, float width, float top, float pitch, int first, int last);
    void  xmbDlgTouchScroll(const TouchRect& area, float pitch, int maxScroll);
    void  xmbDlgTouchSlider(const TouchRect& panel, const TouchRect& row, float trackL, float trackW, float knobX);
    void  pickerTouchList(bool tz, const TouchRect& area, float left, float width, float top, float pitch, int first, int last);
    bool  pickerTouchStep(bool tz, int dir);
    void  pickerTouchPick(bool tz, int idx);
    // A one-line text legend of button hints at (x, y): each part presses its code, in order.
    void  touchHintText(const std::string& text, float x, float y, float scale, std::initializer_list<uint16_t> codes);
    void  brightSliderTouch(const TouchRect& panel, const TouchRect& bar);   // Quick Menu brightness slider modal
    void  wizTouchList(const TouchRect& area, const std::vector<TouchRect>& rows, int first, int n);
    void  wizTouchRow(const TouchRect& r, int idx);   // the XMB network wizard: tap picks and confirms
    // The media players register their controls as touch zones while they draw (touchZonesFrame);
    // only the photo viewer's pinch / pan / follow-the-finger swipe stay in a handler of their own.
    bool  touchLogicalPx(float& px, float& py);   // shared raw digitizer -> logical pixel (swap/flip; DRM+SF)
    bool  pvTouchGesture();                        // photo viewer pinch, pan and drag; true = it took the touch
    // A seek bar drawn at bar: a tap or a drag along it calls seek with the fraction under the finger.
    void  touchSeekBarZone(const TouchRect& bar, std::function<void(float)> seek);
    // A modal's two button hints drawn as one line at r: the left half presses a, the right half b.
    void  touchHintPairZone(const TouchRect& r, uint16_t a, uint16_t b);
    void  photoGridScrollTo(int topRow);           // clamp + set the grid's top visible row
    void  photoGridOpenAt(int idx);                // select + open a thumbnail into the viewer
    void  photoGridBack();                         // close the thumbnail grid (touch back button)
    bool  photoGridTouchStep(int dir, float px, float maxScroll);   // a drag scrolls the grid px at a time
    void  photoGridTouchCell(const TouchRect& r, int idx);          // tap opens, hold opens its options
    void oskAPress();               // A pressed while OSK active
    void oskARelease();             // A released while OSK active
    void oskTick();                 // per-frame: long-press popup + animation clock
    void oskToggleShift();          // off <-> on (from locked -> off)
    void oskToggleCaps();           // caps lock toggle
    void oskToggleSym();            // ABC <-> SYM page
    void oskOpenPopup(const OskKey& key);  // open accent/shift mini popup
    void oskClosePopup();
    void oskCommitPopupCell();      // commit the focused popup cell
    void oskCycleLanguage(int dir); // in-keyboard language switch
    void oskInsertCp(uint32_t cp);  // insert a codepoint at the caret (UTF-8)
    void oskInsertString(const std::string& s); // insert a UTF-8 string at the caret (paste)
    bool oskMasked() const;         // the typed text is a password drawn as asterisks
    void oskMaskedPlain();          // a masked field never gets an engine that shows its candidates
    void oskCommitComposing();      // what is being composed goes into the text
    void oskSetCandidates();        // the engine's candidates after a key
    void oskChooseCandidate(int index);
    void oskPageCandidates(int first);   // the candidate bar starts at this one, focused
    void oskEndSession();           // confirmed or cancelled: forget the text, start the fade
    void oskPaste();                // Y: request the system clipboard, insert it on reply
    void oskCaretLeft();
    void oskCaretRight();
    OskBox oskLayoutBox();          // compute the aspect-aware keyboard box
    const char* oskToggleRect(const OskBox& b, float& x, float& y, float& w, float& h);
    void oskSetTouch(bool touch);
    float oskTouchKeyScale() const;
    bool oskButtonLeavesTouch();
    bool mLastInputTouch = false;   // the last input was a touch (a finger or a mouse click), not a button
    const OskKeyboard* oskCurrentKb() const; // current page's keyboard table

    // Settings column (WiFi + Bluetooth). The Settings entry lives as an
    // extra pseudo-system at index == mXmbSystems.size() in the XMB column
    // bar. Selecting it shows a vertical list of {"Wi-Fi", "Bluetooth"}.
    // Selecting an item from that list opens a full-screen sub-menu.
    void initSettingsItems();
    void renderSettingsList(float selIconX, float iconBarY, float iconSpacingV,
                            float iconSize, float sf,
                            float textScale, float selTextScale);
    bool isOnSettingsColumn() const;

    // Wi-Fi screen state + helpers
    void openWifiScreen();
    void closeWifiScreen();
    bool refreshWifiList();              // blocking: list-networks + scan + list-scan-results; true: the radio is on
    void publishWifiList(bool radioOn, std::vector<WifiNetEntry> body);   // the on/off row and the networks
    void startWifiScanAsync();           // kick a background scan thread
    void wifiScanThreadFunc(int run);
    // count of real (non-toggle) Wi-Fi entries in the live list; inRange: not the saved ones out of range
    int  wifiRealApCount(bool inRange = false);
    void renderWifiScreen();
    void handleWifiScreenSelect();
    void handleWifiScreenUp();
    void handleWifiScreenDown();
    void handleWifiScreenX();            // manual rescan
    void handleWifiScreenY();            // forget / remove the selected saved network
    void connectToSavedWifi(int savedNetId, bool wizard = false);
    // WIZARD: the attempt belongs to the Internet Connection wizard's Save page, which shows the
    // outcome itself (the Wi-Fi list's message and password prompt are left alone).
    void addAndConnectWifi(const std::string& ssid, int security,
                           const std::string& password, bool force = false, bool wizard = false);
    void connectWithWizardSettings();   // applies the wizard's static IP/DNS/MTU/proxy
    // ---- the outcome of a Wi-Fi connect attempt (NanoWifiResult.h) ----
    // An attempt is begun on the input thread (wifiAttemptBegin) and ended by its worker thread
    // (wifiAttemptPublish): connected, or failed with a reason. Only the attempt that is still the
    // latest may publish, so a slow older worker never overwrites a newer attempt. The Wi-Fi list
    // takes the outcome on the input thread (wifiAttemptApply, once a frame: one atomic read when
    // nothing is new); the wizard's Save page reads it while it draws.
    enum WifiAttemptState { WAS_IDLE = 0, WAS_PENDING, WAS_CONNECTED, WAS_FAILED };
    int  wifiAttemptBegin(const std::string& ssid, int security, bool wizard);
    bool wifiConnectReady(int gen);     // on a connect's worker: waits for a radio still coming on; false: a newer attempt took over
    void wifiAttemptPublish(int gen, bool connected, nanowifi::Fail fail, bool forgotten);
    void wifiAttemptCancel(const std::string& ssid);   // radio off, or the network forgotten
    void wifiAttemptApply();
    // Look at the attempt until it connects, fails or runs out of time, then publish it. Runs on the
    // calling worker thread. CONNECTCMDFAILED: the platform refused to start the connect
    // (Network::joinWifi). RETRY: run once more after 12 s of silence (null or empty: never).
    // FINALLOOK: look once and give a verdict whatever it finds (a helper already waited).
    void wifiAwaitOutcome(int gen, const std::string& ssid, int security, bool connectCmdFailed,
                          const std::function<void()>* retry, bool finalLook, bool keepProfile = false);
    // The Save page's view of the attempt (state, and for a failure its reason and words).
    int  wifiAttemptView(nanowifi::Fail* fail, bool* forgotten, std::string* ssid);
    bool wifiConnectedNow();   // joined to a Wi-Fi network (the cached state, then a live look)
    // Wireless Debugging: true (and the notice is shown) when the switch may not turn on because no
    // Wi-Fi network is joined. KEY is the setting's key, VAL the value about to be written.
    bool adbWifiRefused(const char* key, const std::string& val);
    // USB / Wireless Debugging's credential rule (parity-14; NanoDebugGate.h): turning either on
    // with no password or key of the user's own opens the keyboard to set one, and APPLY (the
    // switch's write) runs on the menu thread only once a worker has set it (debugGateTick). True
    // when the gate took the toggle (nothing is written now). When it lets the write go, it first
    // says that a copy in progress stops if USB Debugging changes during one (OLDVAL to VAL).
    bool debugCredentialGate(const char* key, const std::string& oldVal, const std::string& val,
                             std::function<void()> apply);
    // Developer Options > Debugging Password (Linux, CU-DEBUG-PASSWORD-1), from either settings menu:
    // the keyboard for a new root SSH password. Cancelled or empty, nothing changes.
    void debugPasswordAsk();
    // The keyboard's text to a worker that sets it (mDebugGate.submit). False: nothing was started.
    bool debugPasswordSubmit(const std::string& password);
    // Each frame (one atomic load while no password is being set): the held write, or the notice
    // that the password was set, or why it was not.
    void debugGateTick();
    // The notice that USB Debugging's change stops a copy in progress (nanodebug::stopsTransfer).
    void debugTransferNotice(const std::string& key, const std::string& oldVal, const std::string& newVal);
    nanodebug::Gate mDebugGate;
    void forgetWifiNetwork(int savedNetId);
    // Manage dialog for an already-saved network: Connect / Change Password /
    // Forget (Disconnect when connected). Opened from handleWifiScreenSelect
    // when a saved row is activated, so a wrong saved password can be corrected
    // in place instead of the framework silently retrying the old key.
    void openWifiManage(const WifiNetEntry& e);
    void wifiManageMove(int dir);        // -1 up / +1 down through the option rows
    void wifiManageActivate();           // run the selected option
    void wifiManageClose();
    bool wifiTouchStep(int dir);        // a drag along the Wi-Fi list moves the selection
    void renderWifiManage();            // themed overlay (XMB dark panel / DSi glossy card)
    void toggleWifiRadio(bool on, bool scan = true);   // scan: look for networks once it is on
    // The state to show while the radio follows its switch (NanoWifiRadio.h), from the one just read.
    // With mNetStateMutex held, so that a switch made meanwhile is not undone by an older look.
    bool wifiRadioShown(bool reported);
    bool wifiRadioAwaited();             // switched on, and not on yet
    bool wifiRadioEnabled();   // live Wi-Fi radio state (for the Internet Connection toggle)
    // Network Settings dialogs backed by the live system state:
    std::string buildNetStatusBody();    // real SSID/IP/gateway/DNS/MAC for the status list
    std::string buildSysInfoBody();      // real build/model/serial/MAC/IP/storage for System Information
    std::string buildStorageBody();      // each storage place's free and total space, for Storage
    void startNetTest();                 // async connectivity test (IP / internet / DNS)
    void stopNetTest();                  // the test's thread ends by itself

    // Bluetooth screen state + helpers
    void openBtScreen();
    void closeBtScreen();
    void refreshBtList();                // blocking: list bonded + list scanned
    void discoverBtDevices();            // blocking: ~8 s discovery run
    void startBtScanAsync();
    void startBtDiscoveryAsync();
    void btScanThreadFunc(int run);
    void btDiscoveryThreadFunc(int run);
    void renderBtScreen();
    void handleBtScreenSelect();
    void handleBtScreenUp();
    void handleBtScreenDown();
    void handleBtScreenX();              // rescan
    void handleBtScreenY();              // unpair selected bonded device
    void pairBtDevice(const std::string& mac);
    void unpairBtDevice(const std::string& mac);
    void connectBtDevice(const std::string& mac);
    void toggleBtRadio(bool on);

    // OSK password extension: same visual OSK, but types into a password
    // field rendered with masked chars, and on Enter invokes a callback.
    void openOskForPassword(const std::string& prompt,
                            std::function<void(const std::string&)> onSubmit);
    std::string maskPassword(const std::string& s);

    // Hierarchical settings tree browser (MENU_SETTINGS)
    void buildSettingsTree();
    void openSettingsTree();
    void settingsTreePushCategory(int nodeIdx);
    bool settingsTreePop();
    void settingsTreeGetChildren(int parentIdx, std::vector<int>& out) const;
    std::string settingsTreeBreadcrumb() const;
    void renderSettingsTree();
    void renderSettingsConfirm(float sf);           // its question (mSettingsConfirm), over the page
    void settingsConfirmKey(nanoconfirm::Key k);    // a key while that question is open
    void handleSettingsTreeSelect();
    void handleSettingsTreeBack();
    void handleSettingsTreeUp();
    void handleSettingsTreeDown();
    void handleSettingsTreeLeft();
    void handleSettingsTreeRight();
    void startSettingsValueRefresh();
    std::string getSettingsCachedValue(int nodeIdx) const;
    bool settingsValueKnown(int nodeIdx) const;   // false until a stored value's first read ends
    void settingsCacheSaved(int nodeIdx, const std::string& val);   // a value just saved, as the row shows it
    // Saves a setting for a menu. False: the store refused it (a value too long, a write that failed)
    // and the user was told, so the caller keeps showing the stored value. Menu thread.
    bool saveSetting(SettingSource source, const std::string& key, const std::string& val);
    // That message, for a write made another way. LIMIT: the longest value the setting takes.
    void settingNotSaved(const std::string& val, size_t limit = streamlist::kPropertyBytes);
    void settingsToggleValue(int nodeIdx);
    void darkThemeApply(const std::string& mode);   // the running apps too, after ui_night_mode is stored
    void airplaneModeApply(bool on);   // the radios, latest toggle wins (NanoSettingRows.h)
    void settingsCycleListValue(int nodeIdx, int direction);
    void settingsSetTextValue(int nodeIdx, const std::string& val);
    // Gamepad > External Controllers (player_slots_plan.md section 10.1): the PS3 screens' External
    // Controllers in this tree's own form. Merge Controllers is a builder row; the controllers' rows
    // and a controller's Player Number page are made from the shared list (extpads::buildRows,
    // extpads::buildPicker) after the builder's nodes while the page is shown, and the screens' one
    // set of helpers does the rest (extPadsRead/Due/Tick, extPadRequest, extPadStepPress,
    // extPadVibrateId, extPadLightAlphaFor), so nothing here has a rule of its own.
    int settingsExtPadsShown() const;          // 0 not shown, 1 External Controllers, 2 Player Number
    void settingsExtPadsBuild();               // the rows again from the list as last read (no reading)
    void settingsExtPadsRefresh();             // ... with the cursor kept; a page whose controller went closes
    void settingsExtPadsSelect(int id, int fallback);   // the cursor on a controller's row, else on row fallback
    void settingsExtPadsDrop();                // the made rows go (the page was left)
    void settingsExtPadsTick();                // per frame: the rows again if the builder ran again
    void settingsExtPadOpen(int nodeIdx);      // a controller's row: its Player Number page
    void settingsExtPadAssign(int player);     // a Player Number row: ask, back to the list
    bool settingsExtPadStep(int dir);          // Left/Right: true when this page took it
    void settingsExtPadVibrate();              // Y (Vibrate), the focused controller or the page's own
    int settingsExtPadFocusedId() const;       // the focused controller's id on the list, else -1
    const char* settingsExtPadYAction() const; // "Vibrate" where Y acts, else null (the footer's prompt)

    // Setup wizard (NanoMenuSetupWizard.cpp)
    void startSetupWizard();
    void finishSetupWizard();
    void renderSetupWizard();
    // Overlay a "Start: Skip" hint (top-right) on the Wireless / Bluetooth steps
    // so the user knows Start skips them. Drawn on top of the net/BT wizard.
    void drawSetupSkipHint();
    // DSi theme: draw the DSi home background field (or the panel wallpaper) plus a
    // dim + blue tint (matching the XMB dialog backdrop) behind the whole setup wizard,
    // so the forced-XMB wizard chrome stays readable and reads as the DSi theme.
    void renderSetupNdsBackdrop();
    void renderSetupWelcome();
    void renderSetupWifiStep();
    void renderSetupTimezone();
    void renderSetupDateTime();
    void renderSetupInstalling();
    void renderSetupFinish();
    void renderSetupProgressDots();
    void handleSetupSelect();
    void handleSetupBack();
    void handleSetupUp();
    void handleSetupDown();
    void handleSetupStart();
    void advanceSetupStep();
    void goBackSetupStep();
    void setupGoTo(SetupWizardStep step, bool back = false);
    bool setupOnline();
    bool setupWifiOn();
    void setupDateTimeTick();
    void setupDateTimeCycle(int dir);
    void updateSetupTransition();
    void buildTimezoneList();
    void startSetupScript();
    void stopSetupLogThread();
    void setupLogTailThreadFunc();
    setuprules::Page setupInstallPage() const;   // what the installing page shows and takes
    void setupInstallContinue();
    bool setupMayScan() const;            // the games' scan under the wizard's pages (SetupScan)
    std::string setupScanPlaces();        // what it reads from: the mounted drives, ES-DE's ROM folder
    void setupScanDrop();                 // what it found, or is still finding, is not used
    static void setupProvisionAsync();    // the platform's provisioning marks, off the render thread
    static void setupProvisionResume();   // again at a start, when a finished setup did not get to them
    void renderSetupLanguage();
    void handleSetupLanguageSelect();

    // 12/24-hour clock: nano (bootanim domain) cannot read Settings, so it follows the
    // persist.gammaos.nano.clock12 prop mirror (SystemServer ContentObserver + nano's own
    // Time Format toggle write it). property_get is a cheap shmem read, refreshed per frame.
    std::atomic<bool> mClock12h{false};
    void clockRefreshMaybe();                                     // re-read persist.gammaos.nano.clock12
    void formatClockHM(char* buf, size_t n, const struct tm& t);  // "3:22 PM" (12h) or "15:22" (24h) per the setting

    // Quick Resume
    void prepareShutdown(const char* action);
    void sayPowerGoes(bool restart);         // "Shutting down...", once, on the home or over the game
    bool mPowerGoesSaid = false;
    bool isRetroArchRunning();

    // Brightness control
    void adjustBrightness(int direction);
    bool setBrightnessViaHal(int brightness);
    void applyBrightness();
    void syncBrightnessToAndroid();
    int readAndroidBrightness();
    void renderBrightnessBar();
    // DSi / Minima themed volume+brightness HUD (the XMB / in-app path keeps the shared
    // flat system slider from NanoSliderHud.h). isVolume picks the icon; slot stacks the panels.
    void renderThemedSliderHud(bool isVolume, int pct, int slot);

    // Volume control
    void adjustVolume(int direction);
    void renderVolumeBar();
    int readSysfsInt(const char* path, int fallback);
    void writeSysfsInt(const char* path, int value);

    // GammaOS Nano: launch-readiness gate. Returns true once the system
    // is far enough through boot for the home-launch path in
    // RootWindowContainer.startHomeOnTaskDisplayArea() to actually
    // accept a launch. Without this gate, pressing A on a game in the
    // few seconds between NanoMenu paint and user 0 unlock leaves the
    // screen blank: NanoMenu exits, bootanim exits, but RWC's nano
    // launch branch returns false (user not unlocking yet) so no app
    // ever takes over the display.
    bool isLaunchReady() const;
    // Arm the centred "Booting up" overlay AND mark the press as a
    // queued launch -- the main loop re-fires handleSelect() as soon
    // as isLaunchReady() flips to true, so the user does not have to
    // press A a second time after boot finishes.
    void showLaunchBusyToast();
    // Drop the queued launch (called from navigation handlers and
    // handleBack so navigating away cancels the pending launch).
    void cancelPendingLaunch();
    std::string launchFocus();   // the row a waiting launch presses A on, by what it starts
    bool launchBehindModal();    // a dialog or menu opened over the home since the launch was asked for
    std::string mLaunchFocus;    // launchFocus() when it was
    bool mLaunchFromModal = false;   // it was asked for from one that is still up (the ES-DE menu's apps)
    void renderLaunchBusyToast();

    // Battery HUD
    void pollBattery();
    void pollVolume();   // refresh mVolume from the PWM-published prop when not mid-burst
    // DSi top-screen status indicators (replace the username): wifi / bluetooth / audio.
    // Throttled poll so the status bar reflects the real radio/audio state.
    void pollNdsStatus();
    int  mNdsStatusPollTicks = 0;   // frames until next radio/audio state read
    int  mNdsWifiState = 0;         // 0 off, 1 on-not-associated, 2 connected
    bool mNdsBtOn = false;          // bluetooth radio unblocked
    bool mNdsAudioActive = false;   // real audio coming out of the speaker (ALSA pcm RUNNING)
    // Returns the right-edge X (in surface pixels) of the whole battery
    // indicator (icon + text). Network HUD chains its own icons from this
    // x so the layout scales cleanly with resolution / orientation.
    float renderBatteryIndicator();

    // Network HUD (WiFi + BT). Real polling happens on a background thread
    // because the underlying 'cmd wifi status' / dumpsys calls are slow
    // enough (100-400ms on a cold first call, 10-50ms steady state) that
    // running them on the render thread would spike the frame budget.
    // Render thread only reads the cached state behind mNetStateMutex.
    enum WifiLevel {
        kWifiLevel_Unknown = 0,
        kWifiLevel_Off,
        kWifiLevel_Disconnected,  // radio on, no network
        kWifiLevel_Connected,     // add mWifiBars for signal strength 0..4
    };
    enum BtLevel {
        kBtLevel_Unknown = 0,
        kBtLevel_Off,
        kBtLevel_On,
        kBtLevel_Connected,       // at least one device connected
    };
    void startNetPollThread();
    void stopNetPollThread();
    void netPollThreadFunc();
    // Draws WiFi then BT icons + short label starting at startX. Returns
    // the x position right after the last-drawn element so callers can
    // chain more HUDs to the right.
    float renderNetworkIndicators(float startX, float rowY, float rowH,
                                  float sf, float textScale);
    void drawWifiIcon(float x, float y, float sf, int bars,
                      float r, float g, float b, float a);
    void drawBtIcon(float x, float y, float sf,
                    float r, float g, float b, float a);

    // Rendering
    void initShaders();
    // The programs a home may not need: drawn with only after needProgram(), which makes each once.
    enum LateProgram : size_t { kEsdeFxProgram, kRoundProgram, kGlassProgram, kGlassDownProgram,
                                kGlassGaussProgram, kParticleProgram, kFxProgram, kXmbProgram, kLatePrograms };
    startupwork::FirstUse mLatePrograms;
    void needProgram(LateProgram which) { mLatePrograms.need(which); }
    void makeLateProgram(size_t which);
    void lateStartTick();
    int mLateStartTurns = 0;
    void initFonts();
    // Startup file work (font faces, icon PNG decode, systems/ROM-cache reads) run on a worker
    // while the render thread brings EGL up; initFonts/initIconTextures take its results.
    struct StartupPreload;
    std::shared_ptr<StartupPreload> mStartupPreload;
    void startupPreloadStart();
    void startupPreloadSize();   // the screen's size is known: the worker shrinks the icons for it
    StartupPreload* startupPreloadJoin();
    // Rasterize (if needed) and return the glyph cached at rasterPx device px.
    // Mono glyphs are rendered at that exact size (crisp, evenly hinted, no
    // fractional bitmap scaling); color emoji use their fixed strike normalized
    // to mFontSize regardless of rasterPx. Returns nullptr if unavailable.
    // fracEm > 0 (ES-DE render only) rasterises at the FRACTIONAL em via FT_Set_Char_Size to match
    // real ES-DE (es-core Font FT_Set_Char_Size(size*64)); 0 keeps the integer FT_Set_Pixel_Sizes path
    // used by XMB/DSi/Minima. For integer em the two are identical, so those modes are byte-unchanged.
    // measuring: only the width is wanted, so nothing is read from the storage for it.
    const GlyphInfo* ensureGlyph(uint32_t codepoint, int rasterPx, int preferFace = -1, float fracEm = 0.0f,
                                 bool measuring = false);
    // What a text does about a letter that has no picture yet (GlyphInfo::awaited).
    enum class Awaited { Here, LeaveOut, Gap };
    Awaited awaitedGlyph(const GlyphInfo& gi, uint32_t codepoint, int rasterPx, int preferFace, float fracEm);
    void fontsTick();   // once a frame, before its texts: what the background reader has brought
    void foreseeText(uint32_t scripts);   // a list or a keyboard with these (nanofont::scriptsIn) opens: read ahead
    // Toggle anti-aliased (mipmapped) minification on the glyph atlas. Scoped to
    // the home-XMB menu content only (see renderPs3Xmb); off for dialogs, OSK,
    // setup wizard and legacy menus. Filter is texture-object state, so one call
    // per region covers every drawText within it.
    void setGlyphAtlasAA(bool on);
    void ccHeader(const char* english, float x, float y, float sc, float gap);   // NanoControlCenter.cpp
    void drawText(const char* str, float px, float py, float scale,
                  float r, float g, float b, float a, int preferFace = -1);
    float measureText(const char* str, float scale, int preferFace = -1);
    // Logical->visual bidi/shaping front-end for the glyph pipeline (see
    // nanoBidiVisual in NanoOsk.h). Returns str itself on the fast path.
    const char* textForDisplay(const char* str);
    // Enable a scissor covering the LOGICAL rect (x,y,w,h), correct for any
    // panel rotation AND flip (transforms the rect through sDrmRotMat, the
    // same composed matrix the vertex shaders apply). See the definition for
    // why the old per-site rotation switches were wrong on flipped panels.
    void scissorLogicalRect(float x, float y, float w, float h);
    void render();
    void drawQuad(float x, float y, float w, float h,
                  float r, float g, float b, float a);
    // Selected-label glow: lay the glyphs out ONCE and emit all 15 offset copies
    // (8 outer ring + 6 inner ring + 1 centre) in a single draw, instead of 15
    // separate drawText calls that each re-decode and re-lay-out the same string.
    // Bit-identical: each copy re-runs drawText's exact advance accumulation from
    // its own (px+dx, py+dy), only the glyph cache lookups are shared.
    void drawTextGlow(const char* str, float px, float py, float scale,
                      float oR, float iR, float outerA, float innerA, float mainA);
    // Flat-colour batch: while active, drawQuad/drawTriangle accumulate their NDC
    // vertices + per-vertex colour into one buffer instead of issuing a draw each;
    // flushSolidBatch() submits them in one glDrawArrays through mParticleProgram
    // (same uRotation as mShaderProgram, set per frame). Same vertices, submission
    // order and blend as the immediate path, so the composite is identical. Used
    // to collapse the clock chrome's ~230 tiny draws into one.
    void beginSolidBatch();
    void flushSolidBatch();
    void endSolidBatch();
    // GammaOS: Create EGL surfaces on every non-primary physical display so the
    // post-HWC render loop can drive wallpaper-only rendering on those panels.
    // Idempotent — first call wires the surfaces, subsequent calls are no-ops.
    void setupSecondaryEglSurfaces();

    // ---- Overlay XMB (NanoMenuOverlay.cpp) ----------------------------------
    // The power-hold in-game overlay: the same PS3 XMB renderer presented on a
    // translucent, SF-background-blurred layer over the running app (the app
    // keeps running, SurfaceFlinger composites the blur). Gated by
    // persist.gammaos.nano.overlay; the layer is created hidden and toggled by
    // sys.gammaos.nano.show_overlay (set by PhoneWindowManager on power-hold).
    bool mOverlayMode = false;        // this process is the overlay instance
    bool mOverlayShown = false;       // overlay layer is currently visible + grabbing input
    bool mOverlayPagesLocked = true;  // persist.gammaos.nano.lock_all: the startup mlockall's pin, released by
                                      // munlockall once parked behind an app, then left reclaimable
                                      // (demand-faults from zram on raise; NOT re-locked - see overlayShow)
    bool mOverlayGpuKept = false;     // the park kept the GPU working set (a roomy device): the raise rebuilds nothing
    bool mOverlayGpuParked = false;   // XMB GPU assets dropped while parked behind an app (overlayGpuPark);
                                      // rebuilt by overlayGpuUnpark on the next raise
    GLuint mParkedCatTex[7] = {};     // category icon handles at park time, so overlayGpuUnpark can point
                                      // the open levels that copied them at the reloaded icons
    // OSK-over-app: an app (e.g. WebView web fields) requests nano's lightweight OSK
    // because the framework leanback IME (~130MB) gets OOM-killed on this 1GB device
    // under a heavy WebView. We raise the overlay in an OSK-only mode and hand the
    // typed text back via a file + the sys.gammaos.nano.osk_done prop.
    bool mOskOverApp = false;         // overlay is up purely to host an app's OSK request
    std::string mOskAppReqId;         // request id echoed back in osk_done
    std::string mOskAppDir;           // requesting app's files dir (in/out text files)
    uint32_t mOskAppGen = 0;          // live-typing generation counter for the app OSK
    std::string mOskAppLastBuf;       // last buffer streamed to the app (per-frame change gate)
    void oskPublishLive();            // stream the current OSK buffer to the app for live typing
    bool mOverlayInited = false;      // one-time blur/hide transaction applied
    int  mOverlayInitTries = 0;       // init retries while SF surface control is still null
    int  mOverlayBlurPx = 0;          // background blur radius (px), 0 if unsupported
    bool mOverlayOpaque = false;      // persist.gammaos.nano.overlay.opaque: opaque layer
                                      // (HWC direct scanout -> 60fps) vs translucent+SF blur
    // Universal performance hints (so the vendor power/DVFS stack can run nano's
    // UI in a higher mode without device-specific frequency writes). mHintSession
    // is an APerformanceHintSession* (void to keep the NDK header out of this
    // header). See perfHintInit/perfHintReport in NanoMenu.cpp. Each hint is
    // independently prop-gated for A/B testing:
    //   persist.gammaos.nano.perf.framerate  - setFrameRate(60) on the overlay layer
    //   persist.gammaos.nano.perf.adpf        - ADPF render-thread hint session
    //   persist.gammaos.nano.perf.fixedperf   - IPower FIXED_PERFORMANCE while shown
    void*  mHintSession = nullptr;
    bool   mHintTried = false;
    void   perfHintInit(int tid);     // create the ADPF session for the render thread
    void   perfHintReport();          // report this frame's work duration to ADPF
    bool mOverlayWallpaper = false;   // overlay is showing the FULL PS3 wallpaper (no app behind,
                                      // or a submenu is open) vs the scrim-over-live-app top level
    bool mOverlayPendingShow = false; // defer the SF t.show() to after the first faded-out frame is
                                      // composited, so the entrance animates in (no stale-buffer flash)
    // Enable blend for UI chrome. In overlay (translucent SF) mode use a SEPARATE
    // alpha term (GL_ONE, GL_ONE_MINUS_SRC_ALPHA) so the framebuffer alpha
    // accumulates toward 1 for opaque chrome - otherwise GL_SRC_ALPHA
    // UNDER-accumulates alpha and SurfaceFlinger bleeds the live app through
    // "white" text/icons. The home DRM path keeps the plain straight blend.
    void panelTextBlend();
    void setUiBlend();
    void overlayInitLayer();          // create the translucent layer + initial hide (once)
    void overlayPoll();               // watch show_overlay; drive show/hide each frame
    void overlayOskPoll();
    // Nano's keyboard (ShaderControl's NanoImeService, a client of overlayOskPoll's bridge) as the
    // system keyboard, unless persist.gammaos.nano.ime is 0.
    static void selectNanoIme();            // watch osk_req; host an app's OSK over the live app
    static void selectDefaultIme();         // the keyboard a finished setup leaves selected
    void overlayShow();               // raise layer + drop_input=1 + reset to XMB top
    void overlayHide();               // hide layer + drop_input=0
    bool mupenDirectIntent(const std::string& pkg, const std::string& romPath,
                           const std::string& contentUri, bool tabbed, std::string& out);
    static bool overlayRoomy();       // 3 GB or more: the park keeps the XMB GPU working set
    void overlayGpuPark();            // drop the XMB GPU working set while an app is in front
    void overlayGpuDrop();            // its drop, also when RAM runs short behind a kept set
    void overlayGpuFree(bool keepSmall);
    void overlayGpuDropRest();        // the same, but for the small set (Ahead)
    void menuIconsFree(bool keepSmall = false);   // the menu's icon caches, but for what an open level shows
    // The menu built behind the running app, ahead of its first raise, where the platform asks for it
    // (NanoOverlayRaise.h's Ahead; OverlayLayer.h's appBehind). Render thread, the parked loop only.
    void overlayAheadTick();
    bool overlayAheadPart();          // the next part; false once all is built
    bool aheadSlice();                // parts for one slice, timed; false once all is built
    int64_t overlayAheadWaitMs(int64_t idleMs) const;
    void overlayRestTick();           // the open menu's loop: what is left of it while it stands still
    void aheadLogBuilt(const char* where) const;
    overlayraise::Ahead mAhead;
    int mAheadPhase = 0;              // which kind of part is next (overlayAheadPart); -1: all built
    static constexpr int kAheadRehearse = 5;   // the Quick Menu's first picture, drawn unseen
    static constexpr int kAheadIcons = 6;      // with the small set: the icons it left out
    static constexpr int kAheadText = 7;       // the text pre-warm, which no raise waits for
    bool mSmallSet = false;           // persist.gammaos.nano.raise.small_set, as the last park found it
    bool mRestGone = false;           // what is not of the small set was given back: the rows hold freed names
    bool aheadSmall() const { return mSmallSet && mAheadPhase >= 0 && mAheadPhase <= kAheadRehearse; }
    bool aheadEarly() const;          // what is next may be built while the app loads
    bool mRestBehind = false;         // persist.gammaos.nano.raise.rest_behind, as the last park found it
    bool mRestOpen = false;           // the open menu builds what is left (overlayRestTick)
    bool aheadLeft() const {
        return overlayraise::aheadLeft(mAheadPhase, kAheadIcons, mOverlayMode && mOverlayGpuParked, mRestBehind);
    }
    int mAheadThen = kAheadIcons;     // what follows the unseen picture: the icons, or what it was drawn again in the middle of
    // What the Quick Menu draws from, kept in RAM (NanoMenuMemory.h's Keeper), and read in at the press (Press).
    void overlayMemoryTick(bool up);  // each pass of the parked loop: a few compares
    void overlayPressWatch();         // once: the thread that waits for the function button
    static int overlayLockCapMb();    // persist.gammaos.nano.raise.lock_mb, in MB; 0: no lock
    struct OverlayKeep;
    std::shared_ptr<OverlayKeep> mKeep;
    menumemory::KeepSteps mKeepSteps;
    int mLockCapMb = 0;
    bool overlayNoWave() const;       // the look draws the Quick Menu over an app without the wave
    int mAheadAt = 0;                 // and which one of them
    int mAheadParts = 0;              // for the log line at the end: parts run, their time, the GPU's
    int64_t mAheadCpuMs = 0, mAheadGpuMs = 0, mAheadLongestMs = 0, mAheadStartMs = 0;
    long mAheadFreeMb = 0;            // free RAM at its first part
    int mAheadHold = -2;              // a host scenario: a slice ends before this kind of part
    // The same at an ES-DE home, which draws none of that menu until the Quick Menu is asked for.
    void homeAheadTick();             // each pass of the home's loop; a few compares once it is done
    void homeAheadBegin();
    bool homeAheadMay(int64_t nowMs); // the home stands still and has nothing else to do
    bool homeAheadLeft() const;       // something is still to be built
    int64_t homeAheadReadyMs() const; // when it has stood still for long enough
    int64_t homeAheadWaitMs(int64_t idleMs) const;
    bool homeMenuWave() const;        // the Quick Menu opened there shows the wave
    void homeAheadDrop();             // RAM runs short
    void homeAheadLetGo();            // a game starts
    void homeAheadParked();           // each pass behind an app
    void homeAheadLog(const char* what) const;
    bool mHomeAheadBegun = false, mHomeAheadDone = false;
    bool mHomeWasParked = false;
    bool mHomeMenuUnseen = false;     // built ahead, and not opened since
    int64_t mHomeUpMs = 0;            // the home's first frame
    // A press for the Quick Menu at the home, from its release to the first frame with it (homePressLog).
    struct HomePress {
        int64_t pressMs = 0;          // the key's own stamp; 0: none
        int64_t readMs = 0;           // when this thread got to it
        const char* what = "";
        int64_t setupMs = 0;          // the menu's set-up on the press
        int icons = 0;                // mIconsNow then
        const char* found = "";       // what the press found
    } mHomePress;
    void homePressNote(int64_t pressMs, const char* what);
    void homePressLog();
    int64_t mLastEventStampMs = 0;    // of the input event read last (its device's clock)
    int64_t lastEventMs() const;
    // This raise's parts, for its one log line (after its first frame).
    int64_t mRaiseReadMs = 0, mRaiseMenuMs = 0, mRaiseWaveMs = 0, mRaiseRowsMs = 0;
    OverlayFaults mRaiseFaults;       // before it, to tell a raise slowed by pages that went
    const char* mRaiseFound = "";     // what the raise found: built ahead, kept, partly built, nothing
    // What decides what a raise still waits for, noted as it goes: a log line after the first frame, and one
    // once nothing of the raise is left to do.
    struct RaiseNotes {
        std::string parts;            // the lists read before the picture, each with its time
        int frames = 0;               // frames of this raise that are out
        int64_t drawFromNs = 0;       // this frame's start
        int64_t longestNs = 0;        // the longest frame after the first
        int cpu = -1, mhz = 0;        // this thread's, and its clock, as the raise began
        int looks = 0;                // mFolderLooks and mFolderLookNs then
        int64_t lookNs = 0;
        bool drawnBefore = false;     // its first picture is one drawn before (mLookSeen)
        int lateSteps = 0;            // the lists read after the picture
        int64_t lateNs = 0, lateLongestNs = 0;
        const char* lateLongest = "";
        bool over = true;
    } mRaiseNotes;
    int mFolderLooks = 0;             // times esdeSystemRoots looked for a system's folders on the drives
    int64_t mFolderLookNs = 0;
    void overlayBeforeFrame();        // around each frame of the raised overlay
    void overlayAfterFrame();
    static void overlayMemoryNote(const char* when, bool always = false);   // what this process holds; else on a development image
    bool mHeapDue = false;            // parked: freed heap goes back once the build rests (overlayMemoryTick)
    bool mRestNoted = false;          // and what is held then was logged once
    // The lists of games, read after the picture of a raise over an app (NanoOverlayRaise.h's LateLists).
    overlayraise::LateLists mLateLists;
    int mLateAt = 0;                  // the system whose folders are looked for next
    bool overlayListsPart(bool all);  // the step mLateLists is at; true: it has another part
    void overlayListsStep(bool all);  // it, timed and noted
    void overlayListsNow(const char* why);   // what is left of them, at once
    // The Quick Menu drawn once behind the app before it is asked for (NanoOverlayRaise.h's Rehearsal).
    overlayraise::Rehearsal mRehearsal;
    int64_t mLookCheckMs = 0;         // when it is next compared behind the app
    std::string mLookSeen;            // the look it was drawn in in full, here or by a raise (overlayLook)
    std::string overlayLook() const;
    bool overlayRehearse(int part);   // part of it; true: something is left
    bool overlayMayRehearse() const;
    void overlayGpuUnpark();          // rebuild it (lazily where possible) before the overlay draws
    // A raise for the button map alone (qs_summon=3) leaves the XMB unread and unbuilt: on the T820
    // that work took most of a second before the map's first frame. overlayPrepareXmb catches up
    // the moment anything but the map is to be drawn.
    bool mOverlayXmbDeferred = false;
    void overlayPrepareXmb(int summon);
    void overlayReloadFlags();        // favourites and hidden games the home changed (put off while gamelists are written)
    void overlayPageOutSelf();        // push this process's anonymous pages to zram (parked overlay)
    static void nanoDropReclaimableCaches();   // free the kernel dentry/inode caches (app launch hand-off)
    // Apply the mode-dependent presentation state (layer opaque flag + EGL swap
    // interval) for the CURRENT mOverlayWallpaper. Must run on the render thread
    // (eglSwapInterval needs the context current). Called from overlayShow and
    // from every path that flips wallpaper/scrim without a hide+show cycle
    // (overlayQuitToHome's quit-to-launcher switch).
    void overlayApplyPresentMode();
    // Resolve the current foreground (resumed) package via ActivityManager, with
    // a "real 3rd-party app" validation. Empty if none. Populated on every
    // overlayShow() so quit/launch always have a target, and the pause one. pauseActivity, when
    // given, is set when it is empty because ShaderControl's pause activity is in front.
    std::string overlayResolveForegroundPkg(bool* pauseActivity = nullptr);
    // GammaOS Nano orientation control. orientationTick() runs on the ~0.5s
    // cadence in both the home and overlay processes; it computes a single
    // foreground-aware orientation token (nano's own setting when the menu or
    // overlay is foreground, a per-app override or "none" when an app is) and
    // publishes it to sys.gammaos.nano.force_orientation, which WindowManager
    // reads in mapOrientationRequest. appOrientGet returns the stored override
    // for a package (empty = none). See NanoMenuOrientation.cpp.
    void orientationTick();
    // What the token is resolved from, as the properties have it now (nanoInFront left false).
    static orienttoken::Inputs orientInputsNow();
    // SF overlay only: keep the overlay's render surface sized to the display's
    // current logical size, so when nano forces a portrait orientation the XMB
    // reflows to a real portrait layout instead of a rotated/truncated landscape
    // one. Queries the display's layerStackSpaceRect each shown frame and resizes
    // the SurfaceControl buffers + mWidth/mHeight when it changes.
    void overlayUpdateSurfaceSize();
    std::string appOrientGet(const std::string& pkg);
    void appOrientSet(const std::string& pkg, const std::string& value);
    void appOrientLoad();
    void appOrientSave();

    // Dual-Stack per-app allowlist (persist.gammaos.dualstack.pkgs [+ .pkgs_1, .pkgs_2 ...],
    // comma-separated, split across props to beat the ~91-char sysprop value cap; the framework
    // DualStackController reads them via DualStackPropertyUtils). Offered as a per-app context-menu
    // toggle on dual-screen devices (see openXmbOpt), mirroring the per-app Screen Orientation.
    bool dualstackHas(const std::string& pkg);
    void dualstackSet(const std::string& pkg, bool enable);
    bool primaryScreenHas(const std::string& pkg);   // per-app "Run on primary screen" allowlist
    void primaryScreenSet(const std::string& pkg, bool enable);
    // Per-app "keep running in the background" allowlist. When a package is on this list nano does NOT
    // force-stop it when the user exits it back to the nano menu (back-hold or quick-menu Close App);
    // the app stays alive so re-launching it resumes warm. Stored in the same ~91-char-safe indexed
    // sysprop list (persist.gammaos.nano.background_pkgs) and read by the framework exit path
    // (PhoneWindowManager) via DualStackPropertyUtils.isPackageInList. Explicit "Kill All / Kill
    // Background" actions still stop it.
    bool backgroundHas(const std::string& pkg);
    void backgroundSet(const std::string& pkg, bool enable);
    // Whether an emulator is open behind the home, maybe with a game that is not saved: a BIOS install
    // leaves it alone (nanobios::Env::keptOpen). A process Android only keeps in memory after its app was
    // closed does not count. Any thread but the render thread (a process list, on Android dumpsys).
    static bool appLeftOpen(const std::string& pkg);
    // Pinned apps: a Game-home shortcut list of user-chosen apps. Package-keyed, stored in the
    // same ~91-char-safe indexed sysprop list infra as primary_pkgs (persist.gammaos.nano.pinned_pkgs).
    bool isAppPinned(const std::string& pkg);         // package is in persist.gammaos.nano.pinned_pkgs
    void toggleAppPin(const std::string& pkg);        // add/remove the package, then rebuild the lists that show it
    void toggleAppPinFocused();                       // Y shortcut: pin/unpin the focused PS3_APP row (all themes)
    bool onEsdeHome() const { return mEsdeTheme || mEsdeSettingsMinima; }   // its settings screens may be Minima's
    // The ES-DE home has no Pinned Apps list: its Applications lists show the pinned apps first.
    apporder::Order esdeAppOrder() const;             // of mAppEntries; reads the pinned list, so never per frame
    // Dual-SCREEN detect prompt: system_server publishes sys.gammaos.nano.dualscreen_detected when
    // an app is seen spanning both physical panels. On the home we offer to enable "Run on primary
    // screen" for it; "Don't ask again" adds it to persist.gammaos.nano.dualscreen_dismissed.
    void openDualScreenPrompt(const std::string& pkg);
    void pollDualScreenDetect();
    // NanoDisplayTarget.h: Nano draws on the display showing layer stack 0, a monitor while one is
    // plugged in. followDisplay0 moves the layer and resizes the surface when that display changes;
    // mTargetMonitor is true while it is a monitor (the touchscreen is off unless the UI is on the
    // panel beside it, below).
    void followDisplay0();
    bool resizeFlingerSurface(int w, int h);
    int64_t mDisplayFollowMs = 0;
    bool mTargetMonitor = false;
    bool mDisplayShown = true;         // followDisplay0's last look found the screens on
    // The parked loop's last look: SurfaceFlinger's displays and the display mode (empty: none yet
    // since the overlay was last shown).
    std::vector<uint64_t> mParkIds;
    std::string mParkMode;
    // Dual screen (persist.gammaos.display.mode=dual, NanoDisplayTarget.h): the panel stays on beside
    // the monitor target as Nano's second screen. Nano's UI moves onto it while a menu is open at the
    // home, and whenever the overlay is up over a game (uiToPanel swaps mSurface and its size with the
    // panel's); otherwise the panel shows the theme's second screen.
    bool mDualPanel = false;
    uint64_t mDualPanelId = 0;     // its physical display id
    bool mMonitorSecond = false;   // dual screen with the panel as main screen: the monitor is the second (followDisplay0)
    // A platform that lights a two-panel device's bottom panel through the second screen seam (Linux's
    // overlay on its lease, CU-DUAL-PANEL-7): the Control Center's surface there, as SurfaceFlinger's
    // bottom display gives it on the RG DS. Not Dual Screen: mDualPanel stays off.
    bool mBuiltInPanelSecond = false;
    uint64_t mBuiltInPanelId = 0;
    bool mCcPanelLit = false;   // the Control Center drew a frame there since it was last hidden
    bool mMonitorGoneLogged = false;   // followDisplay0 last found an unplugged monitor still listed (nanodock)
    // Dual screen with the built-in screen as the main screen (swaproles49): the monitor is the second
    // screen and takes its surfaces (mDualPanel is on, mTargetMonitor off). The roles are the usual ones
    // (NanoScreenRoles.h), but a monitor has no touchscreen: only a mouse operates it.
    bool secondIsMonitor() const { return mDualPanel && !mTargetMonitor; }
    bool pointerPresent() const;                 // a mouse is connected (looked at once a second at most)
    mutable int64_t mPointerCheckMs = -100000;
    mutable bool mPointerPresent = false;
    nanoroles::MenuPlace monitorMenuPlace() const { return nanoroles::menuPlaceOnMonitor(pointerPresent()); }
    bool secondOperableNow() const { return nanoroles::secondOperable(secondIsMonitor(), pointerPresent()); }
    int secondDisplayId() const;                 // the second screen's display id (-1: not known yet)
    bool secondPadMenu() const;                  // a menu over a game on the monitor with the controller (unreachable now: owner chose MainSingle)
    bool mSecondPadRaise = false;                // the raise up now is one (the game is not paused)
    bool mUiOnPanel = false;
    // The panel's own pass registered touch zones in its last frame (the ES-DE game list beside the
    // monitor's system view): its touches are Nano's, mapped to the panel's size (touchRouteNow).
    // Cleared whenever the panel stops drawing them or its surfaces go.
    bool mPanelZonesLive = false;
    bool mTouchRouted = true;      // false while touch is ignored: a contact is read afresh when it is taken again
    int64_t mTouchIgnoreLogMs = 0; // the "touch ignored" line is logged once a second at most
    nanodisplay::TouchRoute touchRouteNow() const;
    bool touchSpaceSize(float& w, float& h) const;   // the size touches map to: the panel's or the main pass's
    bool panelsOff() const { return mTargetMonitor && !mDualPanel; }   // the panels are off for a monitor
    // The overlay is drawn over a running app, which shows through (not on the panel beside it).
    bool overAppScrim() const { return mOverlayMode && !mOverlayWallpaper && !mUiOnPanel; }
    void setDualPanel(bool on, uint64_t id);
    bool panelUiWanted() const;
    bool panelUiRaw(bool* overGame) const;
    void uiToPanel(bool on);
    void secondScreenTick();   // the second screen seam's poll, for dualPanelTick and the parked overlay
    void setBuiltInPanelSecond(bool on, uint64_t id);
    void dualPanelTick();
    void releaseSecondarySurfaces();
    void resizeMainSurface(int w, int h);
    void swapUiSurface(bool on);
    int uiSwapInterval() const;
    void dualPanelReveal();
    std::pair<int, int> mMonitorUiSize{0, 0};   // the monitor surface's size while the UI is on the panel
    int mUiInterval = -1;                       // swap interval set on the UI's surface
    bool mMonitorFresh = true;                  // the monitor's surface holds a frame of the home
    bool mMonitorLayerShown = false;            // the overlay's monitor layer is shown
    bool mPanelLayerHidden = false;             // the home's panel layer is hidden for the panel's app
    bool mPanelRevealPending = false;           // show it after this frame's draws
    int64_t mPanelStackCheckMs = 0;
    // The second screen's surface made again at its display's size (nanodisplay::secondSurfaceStale);
    // mSecondarySeenSize is the size the last look found (dualPanelTick, twice a second).
    void rebuildSecondarySurfaces(int w, int h);
    std::pair<int, int> mSecondarySeenSize{0, 0};
    void renderPanelBackdrop();
    bool lookIsXmb() const { return !mNdsTheme && !mMinimaTheme && !mEsdeTheme; }
    void lookWaveUpdate();            // whether this look has the wave at all; else ps3bg never loads it
    void lookBgColor(float* r, float* g, float* b) const;   // a look's own background without a wallpaper
    void drawLookBackground(int panel);                     // that, or its wallpaper, where the wave would be
    void lookStillScene();            // the same as the small picture the glass and the blurs take
    bool mLookWave = true;
    waverules::StillKey mStillKey;    // what that picture was made from; {}: make it again
    // An app on the panel in dual screen mode (Applications, Android Settings), beside the home or a
    // game on the monitor. It is for touch: the controller always stays on the main screen
    // (dual_screen_43_plan.md 4.1).
    std::string mPanelApp;
    int64_t mPanelAppWatchMs = 0;
    std::atomic<uint32_t> mPanelAppGoneGen{~0u};   // the launch (mPanelAppGen) whose app has gone
    std::atomic<int> mPanelAppGoneStreak{0};
    std::atomic<uint32_t> mPanelAppGen{0};
    std::atomic<bool> mPanelPollBusy{false};
    // always: on the built-in screen whatever the app's screen and the defaults say.
    bool panelLaunch(const std::string& pkg, bool settings = false, bool always = false);
    void panelAppClose();
    void panelAppBack();                 // Second Screen App > Back
    void panelAppTick();
    // The screen chosen for each app and moving apps between the screens.
    bool panelOpenWanted(const std::string& pkg);
    bool gameOnMonitor() const;
    void panelAppToMonitor();
    bool monitorAppToPanel();
    void openAppOnScreen(const std::string& pkg, bool panel);
    void screenSwap();                   // the Switch Screen hotkey
    void panelAppForget();
    // Move to Other Screen / Move to Main Screen as system_server's task move (NanoMoveApp.h): the
    // app keeps running. The restart paths are the fallback (the boot home, a home task).
    bool moveAppRequest(bool toMain, bool swap);
    void moveAppTick();                  // the answer, taken from panelAppTick
    void panelAppAdopt(const std::string& pkg);
    // The app panelLaunch is making ready. Who takes `held` starts it: its worker, or the home as it leaves
    // for a game (firePanelStart). Shared, since the worker can outlive the menu.
    struct PanelStart {
        std::atomic<bool> held{true};
        std::string pkg;
        int display = -1;
        uint32_t gen = 0;                // its launch (mPanelAppGen)
    };
    std::shared_ptr<PanelStart> mPanelStart;   // the last one; the render thread's
    bool panelStartWanted(uint32_t gen) const;   // not closed nor replaced since
    void firePanelStart();
    bool mainScreenGame();
    bool panelAppToMonitorRestart();
    bool monitorAppToPanelRestart();
    std::mutex mMoveMutex;
    bool mMoveActive = false, mMoveToMain = false, mMoveDone = false, mMoveOk = false;
    std::string mMovePkg, mMoveOut;
    std::string mMovePartner, mMoveMainApp, mMoveSecondApp;   // asked for, and Nano's records then
    void screenSwapPoll();               // ... sent by PhoneWindowManager
    void panelTouchSync();               // sys.gammaos.nano.touch_display
    // A property another process sets each time something happens (a new value each time).
    struct PropEdge { const char* name; const prop_info* pi = nullptr; uint32_t serial = 0; bool inited = false; };
    static bool propEdge(PropEdge& e);   // true once per change after the first read
    PropEdge mScreenSwapEdge{"sys.gammaos.nano.screen_swap"};
    bool screenPanelHas(const std::string& pkg);
    bool screenMonitorHas(const std::string& pkg);
    void screenChoiceSet(const std::string& pkg, int which);   // 0 default, 1 built-in screen, 2 monitor
    int mPanelTouchDisp = -2;            // last value written to sys.gammaos.nano.touch_display
    int mPanelTouchHold = -2;            // last value written to sys.gammaos.nano.touch_hold
    int mPanelMouseHold = -1;            // last value written to sys.gammaos.nano.mouse_hold
    int mTouchOnlyProp = -1;             // last value written to sys.gammaos.nano.touch_only
    uint32_t mFocusNoticeCount = 0;
    // True on a physical dual-screen device (e.g. RG DS): physical display count > 1, cached.
    bool hasSecondaryDisplay() const;
    std::string mLastOrientToken;                 // last force_orientation we wrote
    std::map<std::string,std::string> mAppOrient; // package -> orientation override
    bool mAppOrientLoaded = false;
    int64_t mAppOrientStamp = -1;                 // nano_app_orient.json mtime (cross-process reload)
    // The game's pause under the overlays (OA-69 Q4, OA-71, OA-72; NanoOverlayPause.h; W34-1: on
    // Android the firmware's `appctl` driver is nano-144's freeze through thimsy_app_control). Render
    // thread. overlayGameHold adds (on) or removes the reasons (overlaypause::kReason*, a mask) and
    // tells the platform (nanoplat::GamePause) the set when the first arrives or it changes, and to
    // resume when the last leaves. The menu's reason pauses this raise's focus; the clock's
    // pauses mOverlayPausedPkg. overlayGameRelease: the game
    // is leaving the overlay (quit, kill, a launch over it, a power-off); every reason is dropped
    // without a resume, and it returns true when Nano held the game, so the caller then asks the
    // platform to abandon the pause (Close Game: not resumed first) or, for an app kept running, to
    // resume it.
    void overlayGameHold(unsigned reasons, bool on);
    bool overlayGameRelease();
    // Carries out overlaypause::releaseCall's answer on the platform (nanoplat::GamePause): the one
    // place every exit lets the game go. Blocks unless the answer is kNone or kResume
    // (overlaypause::releaseBlocks). Any thread. held: the game the hold paused, read on the render
    // thread when the exit decided (overlayHoldTarget); a kResume lets only that game go
    // (GamePause::resumeTarget, so a swap's waiting resume for another game stands), and with none
    // it resumes what the platform holds.
    static void overlayPauseRelease(overlaypause::Release r,
                                    const overlaypause::Target& held = overlaypause::Target());
    overlaypause::Target overlayHoldTarget() const;   // render thread: the game the hold pauses
    // Called with the same answer just before the exit stops the game (its force-stop, the stage's
    // `close` on Linux, or Close Game's close, `close now` on Linux): GamePause::stopping when
    // overlaypause::releaseStopsFirst, so a gated game can read the ladder's QUIT or SIGTERM. Returns
    // at once. Any thread.
    static void overlayPauseStopping(overlaypause::Release r);
    // Before an action the game must run for while the menu holds it (overlaypause::needFor's LetRun:
    // its Esc save and quit, a Quick Resume save, a power-off, an orientation, a screen move, Kill
    // All's force-stop): GamePause::letRun, once per hold. Blocks at most timeoutMs (the firmware thaws
    // an appctl freeze and waits for its answer; nano-144's overlayEnsureAppRunning). Render thread.
    bool overlayLetGameRun(int timeoutMs);
    // After overlayLetGameRun, for an action that did not happen (a refused move): the menu's hold
    // is taken again, so the game is paused again while the menu stays (nano-144's re-freeze).
    void overlayGameHoldAgain();
    overlaypause::Hold mGameHold;     // render thread
    // The app's input while a close waits for the game's save (NanoOverlayPause.h). Any thread.
    static void writeDropInput(bool drop);
    overlaypause::EscGate mEscGate{writeDropInput};
    std::string mGameHoldPkg;         // render thread: who the hold pauses (set when it starts)
    bool mGameLetRun = false;         // render thread: letRun was asked during this hold
    // Whether the game Nano holds is RetroArch: written by the render thread with mGameHold, read by
    // the microSD move's worker when it stops RetroArch, so it sees a hold that began after the job.
    std::atomic<bool> mGameHeldRetroArch{false};
    // Who has focus for this raise (NanoFocus.h); launcherRaise: the overlay rises as the home.
    nanofocus::Focus overlayResolveFocus(bool launcherRaise);
    bool romLaunchActive() const;
    bool overlayAppToReturnTo() const;
    // Ends this raise's focus when its app is no longer there (NanoFocus.h fgGone), twice a second.
    void overlayFocusTick();
    int64_t mRaiseFocusCheckMs = 0;
    void overlayStayAsLauncher(const char* why);
    // The overlay has just become Nano's home: no focus, no Close dialog, no Close row (closerow52).
    void overlayBecameHome();
    // Dual Screen over a game on the main screen (dualfocus48, D1/R2): the Quick Menu, the Applications
    // view and the power-hold menu are touch-only on the second screen. The game keeps running, keeps
    // the controller (no drop_input) and Nano ignores the pad for them (NanoOverlayPause.h raiseTreatment).
    // overlayTouchOnlyReconcile gives the pad back (and holds the game as a single screen does) the moment the
    // second screen cannot show the menu, or the menu is the home with no game behind it, so the Quick
    // Menu is never left out of reach (R1).
    bool dualGameOnMain() const;
    bool dualGameBehind() const;   // the part of it that does not depend on the second screen's input
    bool touchscreenPresent() const;              // the handheld has a touchscreen (InputPolicy::hasTouchscreen)
    mutable int mTouchscreenPresent = -1;         // its answer; -1 = not asked yet
    void overlayMenuRaised(overlaypause::RaiseKind kind);   // a menu the user summoned is up on a layer already up
    void overlayTouchOnlyReconcile();
    void imeAwayTick();   // gives the Nano keyboard back after the second screen's keyboard
    void imeFallbackTick();   // switches to the other keyboard as root when the service could not
    int mImeFallbackTries = 0;
    bool mDualTouchOnly = false;      // the overlay is up touch-only (no pad, no drop_input, no freeze)
    // Dual Screen: the pop-up up now goes to the second screen for touch (not the main screen's app's
    // own request; NanoOverlayPause.h raiseTreatment's promptFromMainApp). promptToSecond decides it.
    bool mPromptToSecond = false;
    bool promptToSecond(const nanoprompt::Request& req) const;
    int64_t mTouchOnlySinceMs = 0;
    // When a touch-only menu first found the second screen missing while the screens swapped (0: not now);
    // it waits for the new one until nanoscreen::touchOnlyWaitsForSecond says no (review52b).
    int64_t mSecondWaitSinceMs = 0;
    // A touch-only menu that belongs on the second screen is off it while the screens swap (review52b): its
    // main layer stays hidden, the holds on touch and the mouse stay, Nano ignores the mouse and the game's
    // hold does not end into it (render thread).
    bool touchOnlySecondPending() const;
    bool mainCallSwaps() const { return mMainCall == MSC_TRY || mMainCall == MSC_REVERT; }
    overlaypause::RaiseKind mRaiseKind = overlaypause::RaiseKind::PowerHold;   // this raise's kind
    int64_t mImeAwayCheckMs = 0;
    // Back held 3 s (PhoneWindowManager's go_home request): Nano's menu on top with nothing open on it.
    void overlayReadGoHome();         // reads the request (go_home) by its serial
    void overlayGoHomeStep();         // the request seen: close everything now, or once the layer is up
    void overlayGoToLauncher();       // every pop-up, keyboard, dialog and menu closed, the app thawed
    void overlayCancelAppOsk();       // answers an app's keyboard request with a cancel
    nanofocus::Focus mRaiseFocus;     // this raise's focus (the Close row, the pause, Close)
    int mRaiseFocusPid = 0;           // the focused app's process, from fg_live while fg_pkg names it (0: not known)
    // The last pid fg_live gave while fg_pkg named the focused app: mRaiseFocusPid takes a pid only when two
    // reads in a row give it, as fg_live and fg_pkg are two properties (between their writes a reader can
    // see the old package with the new package's pid).
    int mRaiseFocusPidSeen = 0;
    bool mRaiseSuspended = false;     // this raise suspended mRaiseFocus
    bool mPspLifecyclePaused = false; // the PSP clock's NanoPauseActivity pause was sent
    // Close Game / Close App (PLAN.md section 2): the row (overlayCloseChosen), the confirmation (No
    // first) where the platform asks first (GamePause::closeAsksFirst), its answer, and the close.
    static constexpr int kDlgCloseApp = 73;   // its dialog theme key
    nanoconfirm::Confirm mCloseConfirm;
    void overlayCloseChosen();
    void overlayOpenCloseConfirm();
    void overlayCloseConfirmAnswered(int sel);
    void overlayCloseFocusedApp();
    std::string overlayLaunchedRomPath() const;
    std::string overlayGameListName(const std::string& rom) const;
    // The shared heartbeat (NanoRescueShm.h) and the raise's timing (PLAN.md sections 3.2, 4.2).
    nanorescue::OverlayHeartbeat* mHb = nullptr;
    int64_t mRaiseStartMs = 0;
    bool mRaiseFirstFrameLogged = false;
    void overlaySetUclampMin(int value);
    void overlayInjectGpuStall();
    void overlayHeartbeatInit();
    // A display change under way (NanoRescueShm.h markDisplayChange): until this (uptimeMillis) the loop
    // marks it in the heartbeat before each frame, so nano-rescue takes a frame that waits on the
    // display for a pause, not a stall. displaySettle raises it from any thread (the dock look's);
    // displayMoved, on the render thread, also marks at once (a move or surface rebuild).
    std::atomic<int64_t> mDisplaySettleUntilMs{0};
    void displaySettle(int64_t forMs);
    void displayMoved();
    void displaySettleTick();
    void displaySettleMark();
    // Freeze App Under Clock: holds the over-app game for overlaypause::kReasonClock (freeze=true)
    // while the slide clock is open, and lets it go (freeze=false). Async. Stands aside while the
    // overlay suspend has the app frozen (nano-144): a frozen app cannot run onPause.
    void pspClockFreezeApp(bool freeze);
    std::string mOverlayPausedPkg;    // the app under the overlay: the target of quit, launch and the pause
    // Overlay XMB actions (NanoMenuOverlay.cpp), invoked from the PS3 input
    // handlers when mOverlayMode. Resume = dismiss + thaw the running app; quit =
    // force-stop it and fall back to the home XMB; launch = force-stop the
    // current app and start a new package (the running one is replaced).
    void overlayResume();
    void overlayQuitToHome(bool keepApp = false);   // keepApp: it moved to the panel, still running
    bool overlayLaunchPackage(const std::string& pkg);
    // In-game URL launch: start the chosen browser on the URL via ACTION_VIEW.
    bool overlayLaunchUrl(const std::string& pkg, const std::string& comp,
                          const std::string& url);
    // Shared overlay launch primitive: cleanly exit whatever is running (ESC +
    // save-state wait for RetroArch, force-stop for other apps), then run
    // the prebuilt `am start ...` command for the new target. Tracks launch_app +
    // app_launched=1 so the framework (RootWindowContainer / PhoneWindowManager)
    // detects the new app's exit and raises the overlay launcher again. Runs the
    // exit+launch on a detached thread so the overlay keeps animating; overlayPoll
    // dismisses onto the new app once it resumes.
    // game: a game, which waits for any move of emulator files (overlayLaunchWaits).
    // arcadeCore, arcadeRom: a RetroArch game's core (.so) and ROM, for Thimsy's arcade remap
    // (nanohotkeys::arcadeRemap), which the worker runs once the app under the overlay is closed and
    // before the am start: never while RetroArch still runs, or a switch from one RetroArch game to
    // an arcade game would always find it running and skip.
    // discIndex: a multi-disc game's RetroArch disc index file (discLaunchFile), written again there
    // too: RetroArch saves its own when it closes, over the one written for this launch.
    using DiscIndexWrite = nanodiscs::LdciWrite;
    // keys: this launch's record and Quick Resume prime (OverlayLaunchKeys).
    using LaunchKeys = OverlayLaunchKeys;
    void overlayLaunchCommand(const std::string& pkg, const std::string& amCmd, bool game = false,
                              const std::string& arcadeCore = std::string(),
                              const std::string& arcadeRom = std::string(),
                              const DiscIndexWrite& discIndex = DiscIndexWrite(),
                              const LaunchKeys& keys = LaunchKeys());
    void overlayPrimeResume(const LaunchKeys& keys);   // writes keys.prime (the launch's worker)
    // The app under the overlay before another launch takes the screen (NanoLaunchGuard decides: resume,
    // ESC + wait then force-stop, force-stop at once, or leave it running). FROM_PROPS: OLD is the app the
    // framework says is running, not the overlay's own record (it may be gone: nothing is waited for).
    // HELD: overlayGameRelease() said Nano had paused `old`; its pause is abandoned around the exit, or,
    // for an app kept running (Keep Running in Background, a foreground service), resumed and waited for
    // (GamePause::resumeKept) before the next app starts.
    void overlayCloseRunningApp(const std::string& old, const std::string& next = "", bool fromProps = false,
                                bool held = false);
    void overlayLaunchFailed(const std::string& pkg);   // a launch that drew no window: stopped, said, menu back
    // Parity item 4: a switch the platform refused before anything was closed (Linux: the stage took
    // no `close keep`). The worker posts it; overlayPoll says so, makes `old` the app under the overlay
    // again (Close Game's and the pause's target) and takes the menu's hold again when the launch had
    // let it go (held), so the menu's close resumes the game still under it.
    void overlaySwitchRefused(bool game, bool held, const std::string& old, const std::string& why = std::string());
    // Launch the currently selected XMB game/ROM from the overlay (resolves the
    // emulator package for the selected system/recent entry, then reuses
    // overlayLaunchPackage). Routed from ps3XmbSelect's PS3_ROM/PS3_RECENT cases
    // when mOverlayMode (the home-mode launchXmbGame() must not run in the overlay).
    void overlayLaunchGame();
    // True while mOverlayMode and at the XMB top level with no dialog/submenu, so
    // Back resumes the game rather than doing nothing.
    bool overlayAtTopLevel() const;
    // Capture the current screen (the just-frozen app) with screencap and load
    // it into mOverlayBgTex, used as the static, blurred+tinted opaque overlay
    // background (the task-switcher snapshot model). Implemented in
    // NanoMenuRender.cpp (next to the PNG loader).
    void overlayCaptureBackground();
    // Fast in-process display capture via SurfaceComposerClient (no screencap
    // spawn). Returns a new GL texture of the current screen (or 0 on failure,
    // caller falls back to the screencap binary). Outputs the captured size.
    GLuint overlayCaptureInProcess(int* outW, int* outH);
    GLuint mOverlayBgTex = 0;         // captured app snapshot (colour), 0 = none
    int64_t mOverlayShowMs = 0;       // uptimeMillis() when the overlay was raised;
                                      // power events within a grace window after
                                      // this are ignored so the summoning hold's
                                      // own release does not instantly dismiss it
    // Deferred dismiss after launching another app from the overlay: keep the
    // overlay layer up (occluding the dying old app / blank) until the new app is
    // resumed, so the user never sees the old frame or black between the two.
    bool mOverlayLaunchPending = false;
    // launchhang: the launch in progress is a cold start of an app (a warm one has drawn already), so it
    // is given up if no window is drawn kStartWatchMs after its start command (overlayLaunchFailed).
    std::atomic<bool> mOverlayLaunchWatch{false};
    std::atomic<int64_t> mOverlayLaunchStartedMs{0};   // uptimeMillis() of that start command
    std::atomic<bool> mSwitchRefused{false};
    std::atomic<bool> mSwitchRefusedGame{false};
    std::atomic<bool> mSwitchRefusedHeld{false};   // the launch had let go of the menu's hold
    std::string mSwitchRefusedOld;   // the app under the overlay; written before mSwitchRefused, read after
    std::string mSwitchRefusedWhy;   // the same: a sentence of its own, else ""
    bool mOverlayCloseKilling = false;   // Close set sys.gammaos.nano.killing (overlayCloseFocusedApp)
    bool mGoHomePending = false;         // a go_home request is not answered yet
    bool mGoHomeAckDue = false;          // done, and answered at the next poll (overlayGoHomeStep)
    bool mRaiseGoingHome = false;        // this raise is the way home: no Quick Menu on it (CU-ARCD-17)
    std::string mGoHomeSeq;              // its number, which home_ack answers
    std::atomic<uint32_t> mLaunchGen{0};     // review50: overlayLaunchCommand's launches; only the newest one's worker clears shared signals
    std::atomic<uint32_t> mGoHomeCount{0};   // go_home requests seen (review50: a launch worker started before one starts nothing)
    int64_t mGoHomeStartMs = 0;          // when it was seen (it is dropped after 5 s)
    std::string mOverlayLaunchTarget;
    int64_t mOverlayLaunchStartMs = 0;
    int64_t mOverlayLaunchLastCheckMs = 0;
    float mOverlayEnterStart = -1.0f; // entrance state: -2 = pending (raised, awaiting
                                      // first render), >=0 = actively animating,
                                      // -1 = done/settled. Drives the cold-boot-style
                                      // fade/float-in of the XMB chrome (<0 = settled)
    float mOverlayFadeSec = 0.0f;     // this entrance's length (overlayraise::fadeMs)
    float mOverlayEnterElapsed = 0.0f;// accumulated CLAMPED seconds into the entrance,
                                      // so a slow first frame (lazy load) cannot skip
                                      // the animation (it advances per rendered frame)

    // Menu
    void buildMenu();
    void rebuildDisplayItems();

    // Effects
    void initEffects();
    void resetParticle(int i);
    void updateEffect();
    void renderEffect();

    sp<SurfaceComposerClient> mSession;
    int         mWidth;
    int         mHeight;
    EGLDisplay  mDisplay;
    EGLContext  mContext;
    EGLSurface  mSurface;
    sp<IBinder> mDisplayToken;
    // Live SF display rotation as ui::Rotation cast to int (0/1/2/3 = ROTATION_0/
    // 90/180/270). Cached by overlayUpdateSurfaceSize; read by touchMapRaw so the
    // touch axis follows a forced-portrait rotation over a landscape-native panel.
    int mOverlayRotation = 0;
    uint32_t mAppliedLayerStack; // GammaOS: last layer stack applied to the nano surface
    std::vector<sp<IBinder>> mSecondaryDisplayTokens; // GammaOS: secondary display tokens
    mutable int mDualScreenCache = -1;                         // -1 unknown, 0 single, 1 dual (physical display count > 1)
    std::vector<sp<SurfaceControl>> mSecondaryWallpaperControls; // GammaOS: wallpaper on secondaries
    std::vector<EGLSurface> mSecondaryEglSurfaces; // GammaOS: EGL surfaces for secondary wallpaper
    std::vector<sp<Surface>> mSecondarySurfaces; // GammaOS: keep refs alive
    std::vector<uint32_t> mSecondaryAppliedLayerStacks; // GammaOS: last layer stack applied to each secondary wallpaper SC
    std::vector<std::pair<int,int>> mSecondaryCreatedSize; // GammaOS: each secondary wallpaper SC's buffer size (physical mode res)
    std::vector<int> mSecondaryAppliedLssH;  // GammaOS: last logical-canvas height each secondary was stretched to (-1 = unset); see the Dual-Stack coverage stretch
    bool mNdsSecondaryShown = true; // GammaOS DSi overlay: is the secondary panel SC currently shown (hidden during a translucent in-game overlay so the app's bottom screen is not covered)
    sp<SurfaceControl> mFlingerSurfaceControl;
    sp<Surface> mFlingerSurface;

    // GL shader program
    GLuint mShaderProgram;
    GLint  mLocPosition;
    GLint  mLocColor;
    GLint  mLocRotation = -1; // DRM orientation rotation

    // Batched particle shader (per-vertex color)
    GLuint mParticleProgram;
    GLint  mParticleLocPosition;
    GLint  mParticleLocColor;
    GLint  mParticleLocRotation = -1;

    // Fullscreen effect shader
    GLuint mFxProgram;
    GLint  mFxLocPosition;
    GLint  mFxLocTime;
    GLint  mFxLocResolution;
    GLint  mFxLocEffect;
    GLint  mFxLocRotation = -1;
    GLint  mFxLocCoordSwap = -1;
    GLint  mFxLocYFlip;
    GLint  mFxLocXFlip;

    // XMB background shader (PS3-style volumetric ribbons, 60fps)
    GLuint mXmbProgram = 0;
    GLint  mXmbLocPosition = -1;
    GLint  mXmbLocTime = -1;
    GLint  mXmbLocResolution = -1;
    GLint  mXmbLocRotation = -1;
    GLint  mXmbLocCoordSwap = -1;
    GLint  mXmbLocYFlip;
    GLint  mXmbLocXFlip;

    // Menu state
    std::vector<MenuItem> mMenuItems;
    int mSelectedIndex;

    // Pre-computed display strings (rebuilt on state change, not every frame)
    std::vector<std::string> mDisplayItems;
    std::string mTitle;
    std::string mSubtitle;
    std::string mFooter;
    FrameFlag mDisplayDirty;   // true when display items need rebuild; setting it asks for a frame
    void requestFrame() { FrameFlag::wake(); }   // any thread: a result to show (wakes the idle wait)
    bool mClockSecondsShown = false;   // this frame drew a clock that changes each second (render sets it)
    // On-demand drawing (the run loop): what the last frame showed, the wait between frames, and the
    // frame-rate log (persist.thimsy.nano.fpslog).
    uint32_t mDrawnSeq = 0;
    int64_t mDrawnClockKey = -1, mDrawnStatusSig = -1, mDrawnGeomSig = -1;
    int64_t mLoopIter = 0, mLastDecisionIter = -2;
    int64_t mSettledMs = 0;                 // when the screen last settled (the 10 s redraw window)
    std::map<int, bool> mPollSkipFd;        // input fd -> left out of idleWait (error, hang-up, motion sensor)
    int   mIdleWaitReason = 0;              // 1 input, 2 requestFrame, 3 timeout; 4 a change, 5 motion; 6 nudge
    int   idleWait(int ms, uint32_t seenSeq);   // waits on the input fds, inotify and the frame eventfd
    void  paceWait(int ms);                 // the rest of a slowed frame: ends early only for input or a request
    void  fpsLogTick(bool drew);
    bool  frameTicksPending();

    // Input device fds
    std::vector<int> mInputFds;
    // padmerge56 (player_slots_plan.md section 8.2): which player each input fd is, read once
    // at open (nanoabxy::playerOfFd): 1..16 a slot device, -1 a raw gamepad node, 0 anything
    // else. Menus take player 1 and 0, and -1 only while no slot device is open (Controller Enable
    // off, Q18); Thimsy's hotkeys are player 1's then too (fdHotkeys). Lazily filled by fdPlayer(),
    // dropped on close.
    std::map<int, int> mFdPlayer;
    int mAnySlotCache = -1;        // anySlotFd() cached: -1 unknown, else 0/1 (one lookup per event)
    int fdPlayer(int fd);          // mFdPlayer[fd], classifying on first sight
    // NR-5: each fd's stick axis ranges, read once, and whether its left stick is pushed in the menus (dropped
    // with mFdPlayer).
    std::map<int, nanoslots::StickRanges> mFdStick;
    nanoslots::StickRanges& stickRangesOf(int fd);
    // Moves when a device was opened (fdPlayer's first sight) or its events were lost, a close included
    // (inputEventsLost): the Quick Resume preview then reads the controls from the devices.
    uint32_t mInputGen = 0;
    void quickResumeReadInput(LibretroRunner& runner, bool* backWasDown, int64_t* backPressStartMs);
    bool anySlotFd();              // a slot device (player 1..16) is open now
    bool fdMenuAllowed(int fd);    // nanoabxy::menuEventAllowed(fdPlayer(fd), anySlotFd())
    // Whether fd's buttons are hotkeys: player 1's, with Controller Enable off too (NanoFirstPad.h). Asked for a
    // key only where one is taken, never per frame; the devices are read again only once one came or went.
    bool fdHotkeys(int fd);
    nanofirstpad::FirstPad mFirstPad;
    uint32_t mFirstPadGen = 0;     // the mInputGen it was read at
    int mFirstPadMerge = -1;       // with this Merge Controllers; -1: not read yet
    // padmerge56 phase 6 (sections 7.8, 15.2): the runner session property
    // and the Quick Resume rescan. runnerSessionStart writes
    // "<seq>;runner:libretro" once; runnerSessionEnd
    // writes "<seq>;" when the runner is done (the main loop's first pass).
    bool mRunnerSessionActive = false;
    PropEdge mSlotsGenEdge{nanoslots::names().slotsGen};   // the QR loop's rescan trigger
    int mSlotsGenRetry = 0;                     // find retries while that property does not exist yet
    nanoslots::SessionAck mRunnerAck;           // gammapad's answer to the session write, bounded 300 ms
    // NR-1: a write gammapad ignored (it started after it: it treats a value already set as an earlier
    // run's) is written again, with the next seq, once its answer window is over and the slots file
    // shows gammapad running behind it; at most 3 times.
    nanoslots::SessionRetry mRunnerRetry;
    std::string mRunnerTarget;                  // "runner:libretro": what a rewrite names
    void runnerSessionStart(const char* runner);
    void runnerSessionWrite();                  // the write itself (start and rewrite)
    void runnerSessionCheck(bool slotsMoved);   // the rewrite decision (qrSlotsRescan)
    // END: the runner is done. HANDOFFPKG: the app it hands the game to (Quick Resume's RetroArch):
    // its package session replaces the runner's, so the app's idle slots are kept as for any launch.
    void runnerSessionEnd(const std::string& handoffPkg = std::string());
    void qrSlotsRescan();   // checkInputHotplug when slots_gen moved (slot fds come and go)
    // review X1 (sections 7.8, 7.9): Nano's own app launches write "<seq>;<package>" before the app is
    // started, and the home ends it ("<seq>;") when no app is left. Nothing here blocks the render or
    // input thread: the wait for gammapad's answer (300 ms at most) is a worker's, which then starts the
    // app; the exit path starts it itself if the worker has not (fireHeldLaunchTrigger).
    int  appSessionWrite(const std::string& pkg);       // the seq written, 0 when none
    void appSessionAckThenFire(int seq);                // arms the trigger after gammapad's answer
    static bool appSessionAnswered();                   // a gammapad runs that will answer (else no wait)
    // Waits (sleeping, so on a worker only) until gammapad's slots file says it applied SEQ: true when it
    // did, false after 300 ms, or when *WHILETRUE (if given) went false meanwhile.
    static bool appSessionWait(int seq, const std::atomic<bool>* whileTrue);
    void fireHeldLaunchTrigger();                       // service.bootanim.nano_retroarch=1, once
    void appSessionEndIfNoApp();                        // the home or the overlay launcher with no app left
    void appSessionForgetLeft(const std::string& pkg);  // being closed: no longer left running ("" any)
    std::atomic<bool> mLaunchTriggerHeld{false};
    std::set<std::string> mOpenedDevices;
    std::map<int, std::string> mInputFdNames;  // fd -> EVIOCGNAME (Control Center bottom-touch routing)
    int mCurrentInputFd = -1;                  // fd of the event currently being dispatched
    // fds in mInputFds that are the POWER key node (axp2202-pek / KEY_POWER). The
    // overlay must NEVER EVIOCGRAB these: grabbing the power node blocks Android
    // EventHub from seeing the summon's power UP, which strands PhoneWindowManager's
    // single-key power gesture (mDownKeyCode stuck) so power only toggles every
    // OTHER press. Power is left ungrabbed so PWM owns the show/hide toggle.
    std::set<int> mPowerFds;
    int mInotifyFd;

    // Exit flag
    bool mExitRequested;
    bool mWaitForRelease; // wait for select key release before exiting
    // Home (non-overlay) launch transition: stamped (uptimeMillis) when the select
    // that triggered a launch is RELEASED; render() fades the XMB to black over
    // kLaunchFadeMs and the exit (hand-off to the app) is held until the fade
    // completes, so launching a game/app fades out instead of hard-cutting. 0 = idle.
    int64_t mLaunchFadeStart = 0;
    bool mDrmBootPath; // headless EGL + DRM direct (SF deferred until app launch)

    // Submenu state
    NanoRelaxed<MenuState> mMenuState;   // the network poll reads it too
    std::vector<RecentEntry> mRecentEntries;
    int mRecentSelectedIndex;
    bool mRecentLoaded;  // true if playlist file was readable
    bool mStorageReady;  // true once /data/media/0 is accessible (CE unlocked)

    // Applications submenu
    std::vector<AppEntry> mAppEntries;
    int mAppSelectedIndex;
    bool mAppsLoaded;

    // Scrolling text state for long game names in Recently Played / Applications
    float mScrollOffset;
    int   mScrollDir;       // 1 = scrolling left, -1 = scrolling right
    int   mScrollPause;     // frames to pause at each end before reversing
    int   mLastScrolledIdx; // which item index was scrolling (reset on change)

    // Vertical menu scroll for submenus with more items than fit on screen
    int mMenuScrollTop;     // first visible item index

    // Gamepad Test / Calibration screens (Settings > Gamepad > Calibrate & Test).
    // While active, pollInput mirrors every raw button/axis into these maps so the
    // screens can visualise the live controller state.
    bool mGpTestActive = false;    // live Test Controller screen up
    bool mGpCalibActive = false;   // analog calibration wizard up
    long mGpScreenOpenMs = 0;      // when the screen opened (ignore the opening press)
    long mGpSelectDownMs = 0;      // Select held-since, for hold-to-exit
    std::map<int,int> mGpBtn;                       // evdev button code -> value (0/1)
    std::map<int,int> mGpAxis;                      // ABS code -> latest raw value
    std::map<int,std::pair<int,int>> mGpAxisRange;  // ABS code -> (min,max) from EVIOCGABS

    // ---- Full-screen d-pad HSV colour picker (LED / Left / Right Colour, all themes) ----
    // A theme-independent modal (shares the gamepad-test dialog chrome) opened from the
    // "Custom..." row of the @rgbcolor swatch chooser. D-pad drives Hue (X) + Brightness (Y),
    // L1/R1 adjust Saturation, A confirms, B cancels. Reuses mGpBtn/mGpAxis (via gpCaptureEvent)
    // for held-direction reads and mGpSelectDownMs for the hold-SELECT exit.
    bool  mCpActive = false;       // colour picker modal up
    long  mCpOpenMs = 0;           // open time (debounce the opening confirm press)
    float mCpHue = 210.0f;         // 0..360
    float mCpSat = 1.0f;           // 0..1
    float mCpVal = 1.0f;           // 0..1
    const Ps3SettingBinding* mCpBinding = nullptr;  // colour prop to write on confirm (mode 0)
    std::string mCpTitle;          // header label (the colour row name)
    int   mCpApplyMode = 0;        // 0 = write an RGB LED colour (applyRgbSolidColor), 1 = a theme accent (applyThemeAccentColor), 2 = the Background Colour
    // Calibration wizard (port of LineageParts GamepadCalibrationDialogFragment).
    // Steps: 0 centre, 1 left-stick range, 2 right-stick range, 3 triggers,
    // 4 deadzone, 5 sensitivity, 6 done.
    int mGpCalStep = 0;
    int mGpCalCen[4] = {0,0,0,0};                   // centre of X,Y,RX,RY
    int mGpCalMin[4], mGpCalMax[4];                 // captured min/max of X,Y,RX,RY
    int mGpCalTrigMax[2] = {0,0};                   // captured max of L2,R2
    int mGpCalDead = 0;                             // deadzone percent 0..40 (from 0: NanoPadAxes.h)
    int mGpCalSens = 100;                           // sensitivity percent 50..200
    int mGpCalRsx = 2, mGpCalRsy = 5;               // right-stick axis codes on the virtual pad (NanoPadAxes.h)
    long mGpCalStepMs = 0;                          // when the current step began (A debounce)
    int mGpCalNavLatch = 0;                         // edge latch for HAT/stick slider adjust

    // Hold-to-repeat navigation. Set when a dpad key / HAT axis / stick
    // axis enters its held state; cleared on release. pollInput() ticks
    // this each frame and calls handleUp/Down/Left/Right at an
    // accelerating cadence while a direction is held, so users don't
    // have to tap repeatedly to scroll long lists.
    NavDir  mNavHeldDir      = NavDir::None;
    int     mNavFd           = -1;   // the input device the held direction came from
    int64_t mNavHeldStartMs  = 0; // when the current direction was pressed
    int64_t mNavLastRepeatMs = 0; // when we last fired a repeat (or initial fire)
    int     mNavRepeatCount  = 0; // repeat fires so far, used for acceleration

    // uptimeMillis() of the last user input (any button event, a dpad/stick
    // direction press, or a scripted nav injection). The PS3 XMB idle frame-
    // rate drop in threadLoop only engages a full minute after this stamp.
    NanoRelaxed<int64_t> mLastInputMs{0};   // the network poll reads it too
    int64_t mLastPressMs = 0;     // a button, D-pad or touch press (not a release or focus change)
    int mLastKeyDownFd = -1;      // the device of the last pad key pressed (not touch): the pad a menu row that
                                  // opens the Button Map was pressed with (wiibmap53)
    int mLastKeyDownCode = -1;    // the last key pressed and when: logged when an overlay closes
    int64_t mLastKeyDownMs = 0;

    // Brightness / power
    bool mSelectSearchArmed = false;  // XMB SELECT tap pending: open the search OSK on release
    bool mStartHeld = false;   // for the START+SELECT PS3 boot-intro re-trigger
    int64_t mPowerPressTime;
    int64_t mPowerHoldMs = 0;   // a power hold that opened the Power menu (grabbing home)
    void powerHoldTick();
    bool anbernicPhysicallyDown(int* fdOut = nullptr);
    bool backPhysicallyDown();
    int mBrightness;
    int mMaxBrightness;
    bool mShowBrightnessBar;
    int mBrightnessBarTimer;
    bool mPs3BrightSlider = false;   // Quick Menu brightness slider modal: Left/Right adjust, any other key exits
    int mVolume;
    int mMaxVolume;
    bool mShowVolumeBar;
    int mVolumeBarTimer;

    // GammaOS Nano: launch-busy state. mShowLaunchBusy drives the
    // centred toast for a few seconds after a too-early press, while
    // mLaunchPending persists until either isLaunchReady() flips true
    // (auto re-fire of handleSelect) or the user navigates / backs out.
    bool mShowLaunchBusy;
    int mLaunchBusyTimer;
    bool mLaunchPending;

    // Battery state (cached, refreshed ~1/s from pollBattery())
    int mBatteryPercent;      // -1 if unknown / no battery
    bool mBatteryCharging;    // true when charging or full
    int mBatteryPollTicks;    // frames until next sysfs read
    int mVolumePollTicks = 0;  // frames until next volume-prop resync (DSi status-bar icon)

    // Network state (cached, refreshed from netPollThreadFunc every 2 to 8 s).
    // All fields are guarded by mNetStateMutex; copy into locals before use. The two a theme's status
    // icons read at each frame (mWifiRadioOn, mBtLevel) may be read without it.
    std::mutex mNetStateMutex;
    WifiLevel mWifiLevel;
    NanoRelaxed<bool> mWifiRadioOn{true};   // cached radio on/off for the Internet Connection row (no per-frame query)
    // Wi-Fi just switched on (1) or off (0): shown at once, and kept until the radio reports it or
    // mWifiWantUntilMs (steady clock ms) passes, as Bluetooth below.
    std::atomic<int> mWifiWant{-1};
    std::atomic<int64_t> mWifiWantUntilMs{0};
    int mWifiBars;                 // 0..4 signal strength, meaningful only if Connected
    std::string mWifiSsid;         // connected SSID, empty otherwise
    NanoRelaxed<BtLevel> mBtLevel;
    int mBtConnectedCount;         // bonded AND currently connected devices
    // Bluetooth just turned on (1) or off (0) from the chooser: shown at once, and kept until the
    // radio reports it or mBtWantUntilMs (uptime ms) passes.
    std::atomic<int> mBtWant{-1};
    std::atomic<int64_t> mBtWantUntilMs{0};
    bool mNetPollInitialised;      // first poll landed, safe to draw
    // Worker thread handles for the net poller. Started from the ctor
    // after mSession is wired up; joined from the dtor.
    std::thread mNetPollThread;
    bool mNetPollThreadRunning;
    std::atomic<bool> mNetPollExitRequested;   // set at the start of ~NanoMenu

    // Frame timing
    int64_t mLastFrameNs;  // monotonic clock from previous frame
    float mFrameDt;        // seconds elapsed since last frame (clamped)

    // Effects
    int mCurrentEffect; // 0 = none, 1..21 = effect
    float mEffectTime;
    Particle mParticles[MAX_PARTICLES];

    // Quick Resume: the stored switch where the platform has it (menurows::quickResumeOn, CU-ROWS-2)
    bool mQuickResumeEnabled;
    // The platform's row capabilities, cached at construction (platformRowCaps), so a drawn frame
    // (the legacy home's Quick Resume indicator) makes no capability call.
    menurows::RowCaps mRowCaps;

    // XMB mode
    bool mXmbMode;
    // drawText() outline/shadow control:
    //   0 = default (single drop shadow in XMB mode, else 4-offset outline) at 0.8a
    //   1 = even 4-offset outline at mTextOutlineRatio*a (PS3 XMB: symmetric, subtle,
    //       brightness-scaled, and ONE draw call so it stays cheap on every label)
    //   2 = none (used around glow/halo white copies so they get no dark outline)
    int   mTextOutlineMode = 0;
    float mTextOutlineRatio = 0.8f;
    // Multiplies drawText's outline offset (stroke thickness). 1.0 normally;
    // raised briefly around the item subtitle so its dark stroke is heavier and
    // the small grey description reads clearly on small panels.
    float mTextOutlineWidthMul = 1.0f;
    // Small-panel readability boost for the fullscreen dialog/wizard body text
    // (System Update, Network Connection Settings). 1.0 on >=720p panels,
    // ramping up on small handheld screens where the 1:1 web sizes are too small.
    float ps3DlgFontBoost() const;
    std::vector<XmbRecentEntry> mXmbRecent; // Recently played from XMB
    int mXmbRecentMax;                       // Max entries to keep
    // User Collections (cross-system game groups). Persisted line-delimited to
    // /data/system/nano_collections.txt. A collection's game-list level carries its index in
    // Ps3Level.collectionIdx so a game's option menu there can offer Remove from Collection.
    std::vector<XmbCollection> mXmbCollections;
    void loadCollections();
    void saveCollections();
    // buildCollectionsSubmenu / buildCollectionSubmenu take Ps3Level& and MUST be declared after the
    // Ps3Level struct (see the note by buildRecentSubmenu) - they are, below.
    bool collectionResolveRom(const std::string& romPath, int* sysIdx, int* romIdx);
    std::vector<nanoreturnplace::Place> collectionResolveRoms(const std::vector<std::string>& romPaths);   // each, in one pass
    // Item searchret: a game launched from the global search returns to its own system's game list with
    // that game selected, in every home theme. gsearchActivate notes the ROM; the launch's commit point
    // (noteLaunchPlace) turns it into a pending place; returnPlaceApply moves the menu there when the
    // hand-off starts (so there is no jump during the fade) and, in the home that restarts after the
    // game, hands the place on in a one-shot property (XMB and Minima; ES-DE and DSi keep their own).
    std::string mLaunchSearchRom;      // the ROM path the search just activated ("" = not from the search)
    std::string mReturnPlaceSys;       // pending: the launched game's system id ("" = any, a Recently Played hit)
    std::string mReturnPlaceRom;       // pending: its ROM path ("" = nothing to do)
    std::string mReturnWant;           // restored at start: "<system id>|<cacheKey>" (XMB, Minima), "" = none
    int64_t     mReturnWantMs = 0;     // uptime ms it was read
    int64_t     mReturnWantNextMs = 0; // when it is looked for again
    bool        mReturnWantSysDone = false;   // the system list is shown while the game is still loading
    void noteLaunchPlace(int sysIdx, const std::string& romPath);
    void searchLaunchNoteSettle();
    void returnPlaceApply(bool persist);
    bool placeMenuOnGame(int sysIdx, int gameIdx);
    void returnPlaceReadProp();
    void returnPlaceTick();
    int  collectionCreate(const std::string& name);     // create empty, returns index (or existing match)
    void collectionAddRom(int colIdx, const std::string& romPath);
    void collectionRemoveRom(int colIdx, const std::string& romPath);
    void openAddToCollectionDialog(const std::string& romPath);   // chooser: New + each collection
    std::string mPendingCollectionRom;   // rom awaiting an Add-to-Collection choice / new-collection name
    // Favourites: a single global, cross-system "starred games" list with a one-button toggle on any
    // game (NextUI-style). A flat list of full ROM paths, persisted one-per-line to
    // /data/system/nano_favorites.txt. Shown as its own "Favorites" entry under Game when non-empty.
    std::vector<std::string> mXmbFavorites;
    std::unordered_set<std::string> mXmbFavoriteKeys;   // hiddenKey of each, for isFavorite
    void loadFavorites();
    void saveFavorites();
    bool isFavorite(const std::string& romPath) const;
    void toggleFavorite(const std::string& romPath);   // add if absent, remove if present; persists
    // Games whose imported ES-DE <favorite> the user has switched off in the ES-DE theme.
    std::vector<std::string> mEsdeUnfavorites;
    // buildFavoritesSubmenu takes Ps3Level& so it is declared with the other builders below.
    // Hidden games: games taken out of every game list without deleting the file. Keyed by
    // hiddenKey (the same game reached through /data/media/0, /storage/emulated/0 or /sdcard is
    // one entry) and mapped to the path it was hidden by, persisted one per line to
    // /data/system/nano_hidden_games.txt. applyRomNameOverrides drops them wherever a system's
    // list is (re)built, so every theme, count, search, favourite and collection follows; they
    // are dropped from Recently Played too. Settings > Game Settings > Hidden Games unhides.
    std::map<std::string, std::string> mHiddenGames;
    bool loadHiddenGames();                            // true when the set changed
    void saveHiddenGames();
    static std::string hiddenKey(const std::string& romPath);
    static bool sameFile(const std::string& a, const std::string& b);
    bool isHiddenGame(const std::string& romPath) const;
    void hideGame(const std::string& romPath);         // persists, drops it from every open list
    // Delete Game: the confirmation (theme key 66: Cancel / Delete Game / Delete Game and Media),
    // then the game's files, its records everywhere and, when asked, its media.
    void gameDeleteOffer(int sysIdx, const std::string& romPath, const std::string& name);
    void gameDelete(bool withMedia);
    std::string mGameDeletePath;
    int mGameDeleteSys = -1;
    static constexpr int kDlgDelCollection = 81;       // Delete Collection's question (theme key)
    std::string mCollectionDel;                        // the collection it asks about
    // Multi-disc games (NanoDiscs.h): launching an .m3u of two or more discs asks which disc to start
    // (theme key kDlgDiscChoice), the last one played chosen first; the answer runs the launch again.
    static constexpr int kDlgDiscChoice = 80;
    static constexpr int kDlgProgram = 82, kDlgProgramRemove = 83;   // Settings > Programs: a row's, and Remove
    // The disc chooser is up (or closing): the one generic dialog every theme draws as a touch list
    // (rows a fingertip tall, nanodiscs::pickerRowPitch; a drag scrolls, a tap picks).
    bool dlgIsDiscList() const { return (mPs3DlgActive || mPs3DlgClosing) && mPs3DlgKind == 0 && mPs3DlgThemeKey == kDlgDiscChoice; }
    void renderEsdeDiscList();   // ES-DE: the chooser in the ES-DE menu's own look, over the home
    struct DiscLaunch {
        std::string rom;               // the playlist the chooser is for ("" = none)
        int sys = -2, game = -1;       // the selection it launches (mXmbSystemIndex, mXmbGameIndex)
        bool search = false;           // mSearchActive
        int searchSel = -1;            // mSearchSelectedIndex
        int count = 0;                 // its discs
        int chosen = -1;               // the answer, once given
    };
    DiscLaunch mDiscLaunch;
    bool mNdsButtonSelect = false;     // DSi: a select from a button, which never launches
    bool discGate(const std::string& m3u, const std::string& name, const std::string& coreSo, bool raM3u,
                  int* disc);          // true: the chooser is up (or a DSi button press), the caller returns
    void discChosen(int sel);
    bool raCoreTakesM3u(const std::string& coreSo, int sysIdx, bool ownEmulator, const std::string& m3u);
    std::string discLdciPath(const std::string& m3u, const std::string& coreSo, nanodiscs::SaveDir* how = nullptr);
    bool discLaunchFile(const std::string& m3u, int disc, bool raM3u, const std::string& coreSo,
                        std::string* file,    // false (said on screen) when the disc's file is missing
                        DiscIndexWrite* again = nullptr);   // the disc index file to write after the app closes
    // How long it waits for the RetroArch config lock: on the render thread (a launch), and on the
    // overlay's launch worker, which writes it again once the game under it is closed.
    static constexpr int kDiscLockWaitMs = 1500, kDiscLockWaitWorkerMs = 10000;
    static int discWriteIndex(const DiscIndexWrite& w, int lockWaitMs = kDiscLockWaitMs);   // 0, or the errno
    std::string discStatePath(const std::string& m3u, const std::string& coreSo,
                              nanodiscs::SaveDir* how);   // the playlist's auto save state
    // The disc index file and the resume point for a picker launch (afterClose: the overlay's, once
    // the game under it is closed); 0, or the errno of the disc index file.
    int discSettle(const DiscIndexWrite& w, bool afterClose);
    void unhideGame(const std::string& key);           // persists, rescans so it returns
    bool dropHiddenRecents();                          // true when Recently Played lost an entry
    void refreshListsAfterHide();                      // re-filter systems + rebuild open levels
    std::vector<XmbSystem> mXmbSystems;
    // OA-56: this device's own systems that a card's entry shows (one system: the same platform,
    // OA-60; systemsView; shownBy names that entry), held as nano_systems.json has them and written
    // back unchanged with every save.
    std::vector<XmbSystem> mXmbHeld;
    // OA-56's one view, from nano_systems.json's systems as stored (loadSystemsConfig): it holds this
    // device's own systems the card's entries show (mXmbHeld) and gives the others it shows under
    // another id their view id and name. Nothing in it is stored.
    void systemsView(std::vector<XmbSystem>* list);
    // Whether own, one of this device's own systems, and card, a card's system, are one system (the
    // same platform, nanosys::deviceOnlyIsCards); *ownFolders, when given, gets own's folders card has not.
    bool sameSystemAsCards(const XmbSystem& own, const XmbSystem& card, std::vector<ScanSource>* ownFolders);
    std::vector<std::string> mCatalogPlatformIds;   // the emulator catalog's platform ids, lowercased
    bool samePlatform(const std::string& romDirA, const std::string& romDirB);
    // The iconRefs of every system but mXmbSystems[exceptIdx], those mXmbHeld holds among them.
    std::vector<std::string> otherIconRefs(int exceptIdx) const;
    int mXmbSystemIndex;       // Currently selected system
    int mXmbGameIndex;         // Currently selected game in current system
    float mXmbAnimX;           // Animated horizontal position (lerps to mXmbSystemIndex)
    float mXmbAnimY;           // Animated vertical position (lerps to mXmbGameIndex)
    int mXmbGameScrollTop;     // First visible game in list
    bool mXmbRomScanDone;      // ROM paths have been scanned
    bool mXmbBootCompleted;    // true after sys.boot_completed=1

    // ===================================================================
    // PS3 XMB layout (NanoMenuPS3Menu.cpp). A faithful PS3 XrossMediaBar:
    // a horizontal category bar (Settings/Game/...) with a vertical item
    // list dropping out of the active category, submenu push/pop, the
    // authentic firmware geometry and the captured wave behind it. Gated
    // by persist.gammaos.nano.ps3xmb during build-up; the categories are
    // populated from the SAME nano content the carousel uses (emulator
    // systems + ROMs, recently played, applications, settings).
    // ===================================================================
    enum Ps3ItemKind {
        PS3_SYSTEM = 0,   // an emulator system -> ROM submenu (a = sysIdx)
        PS3_ROM,          // a ROM -> launch (a = sysIdx, b = romIdx)
        PS3_RECENT_LIST,  // "Recently Played" -> recent submenu
        PS3_RECENT,       // a recent entry -> launch (a = recent idx)
        PS3_APP_LIST,     // "Applications" -> app submenu
        PS3_APP,          // an installed app -> launch (a = app idx)
        PS3_COLLECTIONS_LIST, // "Collections" entry under Game -> the collections list
        PS3_COLLECTION,   // a user collection -> its games submenu (a = collection idx)
        PS3_COLLECTION_NEW,   // "New Collection..." row -> OSK name -> create an empty collection
        PS3_FAVORITES_LIST,   // "Favorites" entry under Game -> the global favourites list
        PS3_SETTING,      // a settings entry (a = action: 0 Wi-Fi, 1 Bluetooth, 2 settings tree)
        PS3_LAUNCH_PKG,   // launch a package (payloadStr = package name)
        PS3_DATA_SUBMENU, // a static DATA item with children -> submenu (data*)
        PS3_DATA_LEAF,    // a static DATA leaf (dialog / value / info, no action)
        PS3_QUICK,        // Quick Menu action; a = action code (QA_* in NanoMenuPS3Menu.cpp)
        PS3_GS_ROOT,      // "Game Systems" entry -> open the systems-list editor screen
        PS3_CATORDER_ROOT,// "Home Categories" entry -> open the category order/visibility editor
        PS3_CATORDER_ROW, // a category row in the Home Categories editor (a = mCatOrder index)
        PS3_GS_SYSTEM_ROW,// a system row in the Game Systems list (a = mXmbSystems index)
        PS3_GS_ESDE_ROW,  // Applications or Recently Played in that list (a = its id, NanoEsdePlatforms.h)
        PS3_GS_FIELD,     // a field row in the per-system editor (a = field id)
        PS3_GS_ADD,       // "Add New System" row in the Game Systems list
        PS3_GS_AUTOADD,   // "Auto-add Systems from Folder..." row (ES-DE style bulk import)
        PS3_GS_EMUROW,    // an emulator/core row in the emulator picker (a = catalog index)
        PS3_GS_EMU_CUSTOM,// "Custom..." row in the emulator picker (type a core/package by hand)
        PS3_GS_EMU_PLATFORM, // a platform row in the add-system emulator picker (payloadStr = uniqueId)
        PS3_GS_EMU_SEARCH,   // "Search All Emulators..." row in the emulator picker
        PS3_GS_SCANSRC,   // a configured scan-folder row (a = scanSources index; Y removes it)
        PS3_GS_DEFFOLDER,     // an active default scan folder (Y removes it; payloadStr = alias)
        PS3_GS_DEFFOLDER_OFF, // a removed default scan folder (Y restores it; payloadStr = alias)
        PS3_GS_ADDFOLDER, // "Add Folder..." row in the scan-folders screen
        PS3_GS_DIR,       // a directory row in the folder browser (payloadStr = path)
        PS3_GS_SELFOLDER, // "Select This Folder" row in the folder browser (payloadStr = path)
        PS3_GS_PICKFILE,  // a selectable image file row in the icon-import file browser (payloadStr = full path)
        // ---- Music player (PS3 XMB music port) ----
        PS3_MUSIC_ALBUM,    // an album folder in the Music column -> track submenu (a = album idx)
        PS3_MUSIC_TRACK,    // a track -> open the Now-Playing player (a = track idx in the view list)
        PS3_MUSIC_PLAYLIST, // a playlist -> its track submenu (a = playlist idx)
        PS3_MUSIC_PL_NEW,   // "Create New Playlist" row (OSK name)
        PS3_MUSIC_FOLDER_ROW,// a configured music scan-folder row (a = mMusicFolders idx; Y removes)
        PS3_MUSIC_REFRESH,  // "Refresh" row in the music folders screen -> rescan the library
        // ---- Photo viewer (PS3 XMB photo port) ----
        PS3_PHOTO_ALBUM,    // a photo group-folder in the Photo column -> thumbnail grid (a = group idx)
        PS3_PHOTO,          // an individual photo row (a = photo idx) -> open the viewer
        PS3_PHOTO_PLAYLIST, // a photo playlist -> its thumbnail grid (a = playlist idx)
        PS3_PHOTO_PL_NEW,   // "Create New Playlist" row in the photo playlists screen (OSK name)
        PS3_PHOTO_FOLDER_ROW,// a configured photo scan-folder row (a = mPhotoFolders idx; Y removes)
        PS3_PHOTO_REFRESH,  // "Refresh" row in the photo folders screen -> rescan the library
        // ---- Video player (PS3 XMB video port) ----
        PS3_VIDEO_FILE,     // a video file row (a = video idx in mVideos) -> open the player
        PS3_VIDEO_FOLDER,   // folder-view group in the Video column (payloadStr = dir) -> its files
        PS3_VIDEO_FOLDER_ROW,// a configured video scan-folder row (a = mVideoFolders idx; Y removes)
        PS3_VIDEO_REFRESH,  // "Refresh" row in the video folders screen -> rescan the library
        PS3_VIDEO_PLAYLIST, // a video playlist -> its file submenu (a = playlist idx)
        PS3_VIDEO_PL_NEW,   // "Create New Playlist" row in the video playlists screen (OSK name)
        // ---- IPTV (live channels from iptv-org index.m3u; nano addition) ----
        PS3_IPTV_GROUP,     // a category -> country submenu or channels (its title is the label)
        PS3_IPTV_COUNTRY,   // a country within a category -> channel submenu (b = its place; payloadStr = "category\ncountry")
        PS3_IPTV_CHANNEL,   // a channel -> open the live stream player (a = mIptvChannels idx; payloadStr = stream URL)
        // ---- Internet Radio (live audio stations m3u; nano addition, Music category) ----
        PS3_RADIO_GROUP,    // a station group -> bucket submenu or stations (its title is the label)
        PS3_RADIO_BUCKET,   // an alpha bucket within a group -> station submenu (b = its place; payloadStr = "group\nbucket")
        PS3_RADIO_STATION,  // a station -> open the audio stream in the music player (a = mRadioStations idx; payloadStr = URL)
        // ---- File Explorer (Settings > File Explorer; nano addition) ----
        PS3_FE_DIR,         // a directory row in the file explorer (payloadStr = full path) -> navigate into it
        PS3_FE_FILE,        // a file row in the file explorer (payloadStr = full path) -> X/Triangle for options
        // ---- Network Shares (Settings > Network Shares; nano addition) ----
        PS3_NS_SHARE,       // a configured share row in the shares list (a = slot 1..kMaxShares)
        PS3_NS_ADD,         // "Add Share" row in the shares list
        PS3_NS_FIELD,       // a field row in the per-share editor (a = NsField)
        PS3_ST_ROW,         // a Syncthing screen row (a = StRow, b = index, payloadStr = id)
        PS3_PROG_ROW,       // a Settings > Programs row (payloadStr = the program group, "*" Get All Back)
        // ---- Home menu item show/hide (Theme Settings > Home Categories > <cat>) ----
        PS3_ITEMHIDE_ROW,   // a static submenu-item row in the item-visibility editor (payloadStr = compound id, value Shown/Hidden)
        // ---- Pinned Apps (a Game-home shortcut list of user-chosen apps) ----
        PS3_PINNED_APPS_LIST, // "Pinned Apps" entry under Game -> the pinned-apps submenu
        // ---- Hidden games (Settings > Game Settings > Hidden Games) ----
        PS3_HIDDEN_GAME,    // a hidden game; select shows it again (payloadStr = hiddenKey)
    };
    // Game Systems editor screen kinds (Ps3Level.screenKind). Used to route the
    // X / L1 / R1 / Y buttons contextually while a GS screen is on the nav stack.
    // MUSIC_FOLDER = the music library's folder-list screen (Media Folders).
    enum GsScreenKind { GS_NONE = 0, GS_LIST = 1, GS_EDITOR = 2, GS_FOLDER = 3,
                        GS_ICONGRID = 4, GS_EMUPICK = 5, GS_FOLDERBROWSE = 6,
                        MUSIC_FOLDER = 7, PHOTO_FOLDER = 8, PHOTO_GRID = 9,
                        VIDEO_FOLDER = 10, IPTV_GROUPS = 11, RADIO_STATIONS = 12,
                        FE_BROWSE = 13, APP_INFO = 14, APP_STORAGE = 15, APP_PERMS = 16,
                        SHADER_BROWSE = 17, NS_LIST = 18, NS_EDITOR = 19,
                        CAT_ORDER = 20, ITEM_HIDE = 21,
                        ST_ROOT = 22, ST_FOLDERS = 23, ST_FOLDER = 24, ST_DEVICES = 25, ST_DEVICE = 26,
                        ST_PENDING = 27, ST_OPTIONS = 28, ST_LOG = 29, ST_SHARE = 30, ST_IGNORES = 31,
                        ST_LAST = ST_IGNORES, BOXART_SRC = 32, EXT_DISPLAY = 33,
                        EXT_PADS = 34, EXT_PAD_PICK = 35,  // External Controllers list / Player Number picker (player_slots_plan.md 10.4)
                        PROGRAMS = 36 };                   // Settings > Programs (NanoMenuPrograms.cpp)
    struct Ps3Item {
        std::string label;
        std::string desc;
        std::string value;
        std::string payloadStr;
        GLuint iconTex = 0;     // flat fallback texture (mono-white), 0 = none
        GLuint nmapTex = 0;     // normal map for the glass shader, 0 = flat fallback
        float iconR = 1.0f, iconG = 1.0f, iconB = 1.0f;  // _ChangingColor tint
        // On the flat (DSi/Minima) themes an icon that carries a normal map normally draws as a
        // theme-tinted dark/light glyph. Set this so the flat draw keeps the item's OWN iconR/G/B
        // colour instead (used by the Favourites loveheart: glass on XMB, flat RED elsewhere).
        bool  flatOwnTint = false;
        int kind = 0;
        int a = 0, b = 0;
        bool pinned = false;    // a pinned app in the ES-DE home's Applications: its row has a push-pin
        // Multi-select / toggle rows (Slide Up/Down actions, Passthrough Blacklist,
        // Devices to Capture, App permissions) draw a real checkbox glyph at the left
        // of the row instead of a "[Selected]"/"[Blocked]" text suffix or a right-side
        // On/Off value. -1 = not a checkbox row (render exactly as a normal row, no
        // layout change); 0 = unchecked box; 1 = checked box. Set at item build time by
        // the toggle builders and refreshed whenever the level is rebuilt in place.
        int checkState = -1;
        const Ps3DataItem* data = nullptr;  // static DATA node (children + meta)
        int action = 0;                     // 0 none, 1 dialog, 2 landing
        // Settings binding resolved ONCE at item build (makeDataItem) from the
        // item's label against the static kPs3Bindings table, instead of re-scanning
        // that table by string-compare for every visible item every frame in
        // resolvePs3ItemValue. The label is fixed for the item's lifetime (items are
        // never relabeled in place) and kPs3Bindings is static const, so the pointer
        // stays valid. nullptr for any item whose label is not a bound setting
        // (ROM / app / recent / Game-Systems-editor rows never match).
        const Ps3SettingBinding* binding = nullptr;
        int padId = -1;             // External Controllers: the member id this row lights for (-2 = a picker number row, -1 = never lit)
        bool padRow = false;        // External Controllers row: reserve the light-dot column before the label
        bool padValue = false;      // draw value inline in the DSi/Minima lists (player number / Waiting)
    };
    struct Ps3Cat {
        std::string name;
        GLuint iconTex;
        GLuint nmapTex;     // category icon normal map (glass)
        std::vector<Ps3Item> items;
    };
    struct Ps3Level {       // a submenu level on the navigation stack
        std::string title;
        std::vector<Ps3Item> items;
        int sel = 0;
        int screenKind = 0;   // 0 = normal submenu; GS_* for the Game Systems editor screens
        int sysIdx = -1;      // >=0 only for a ROM list level (set by buildRomSubmenu); lets a
                              // rescan rebuild the open ROM column in place. -1 for every other level.
        int collectionIdx = -1;  // >=0 only for a collection's game list (set by buildCollectionSubmenu);
                                 // lets a game's option menu there offer Remove from Collection.
        int playlistIdx = -1;    // >=0 only for a music/video playlist's contents (set by buildMusic/VideoPlaylistSubmenu);
                                 // lets a track/file's option menu there offer Remove from Playlist + Reorder.
        std::string itemHideCatId;  // the category id an ITEM_HIDE editor level is editing (set by
                                    // buildCatItemVisibilityList); lets itemHideToggle rebuild it in place.
        std::string emuPlatform;    // an emulator picker level showing one catalog platform's emulators
    };
    bool mPs3Xmb = false;         // persist.gammaos.nano.ps3xmb
    bool mNdsTheme = false;       // persist.gammaos.nano.ndstheme (DSi System Menu theme, takes priority)
    bool mNdsDark = false;        // persist.gammaos.nano.nds.dark: DSi theme dark variant (dark field + light ink/glyphs)
    // DSi/NDS theme palette. Light = the original DSi Menu look (light field, dark ink); dark = the
    // dark variant (dark field, light ink, lightened teal accents + light flat icon glyphs for
    // contrast). Every DSi renderer pulls its greys/inks from here instead of hardcoded literals so
    // the two variants stay in lockstep. Returned by ndsPal(); the teal accent frame is untouched.
    struct NdsPal {
        float field, dither, edge;                 // main surface, dither line, end-cap bracket grey
        float edgeShadow;                          // recessed screen-edge column (web #db, a hair DARKER than field)
        float bevel0, bevel1, bevel2, bevel3, bevel4;  // name-box bevel ramp (outer->interior)
        float ink, subInk;                         // primary text / inactive-secondary ink (status bar)
        float watermark;                           // "GammaOS" watermark grey
        float topBg;                               // top-screen background
        float mintBevel, mintInset, mintR, mintG, mintB;   // top/info mint photo panel
        float headR, headG, headB, subR, subG, subB, valR, valG, valB;  // teal head/sub/value text
        float glyphR, glyphG, glyphB;              // flat icon glyph tint
        float dlgBg, dlgInk;                       // message-box body + text
        float tile;                                // carousel tile "jewel case" pillow tint (1=white, dark=dim)
    };
    NdsPal ndsPal() const {
        if (mNdsDark) return NdsPal{
            0.114f, 0.153f, 0.290f,
            0.075f,   // edgeShadow: a hair DARKER than the dark field so the screen-edge columns recede
                      // (a subtle inset shadow) instead of reading as light lines (HandyMarco report)
            0.541f, 0.400f, 0.290f, 0.220f, 0.157f,
            0.878f, 0.451f,
            0.235f,
            0.106f,
            0.290f, 0.180f, 0.145f, 0.325f, 0.298f,
            0.42f, 0.78f, 0.72f, 0.55f, 0.85f, 0.80f, 0.68f, 0.90f, 0.86f,
            0.82f, 0.85f, 0.90f,
            0.118f, 0.898f,
            0.235f };   // dark tile pillow (light glyph reads on it)
        return NdsPal{
            0.953f, 0.922f, 0.859f,
            0.859f,   // edgeShadow == edge in the light theme (web #db columns, already blend on #f3)
            0.318f, 0.635f, 0.765f, 0.859f, 0.984f,
            0.255f, 0.741f,
            0.827f,
            0.965f,
            0.812f, 1.0f, 0.678f, 0.839f, 0.808f,
            0.235f, 0.463f, 0.427f, 0.349f, 0.635f, 0.604f, 0.145f, 0.325f, 0.298f,
            0.28f, 0.30f, 0.36f,
            0.97f, 0.255f,
            1.0f };   // white tile pillow (identity tint)
    }
    bool mMinimaTheme = false;    // persist.gammaos.nano.minima (Minima list theme, NextUI-inspired; rides the XMB
                                  // infrastructure like the DSi theme and swaps the home render/nav/sfx/boot)
    // ES-DE theme engine: the fourth home theme (persist.gammaos.nano.ndstheme=3). Parses
    // real ES-DE theme sets and renders the system/gamelist views over the shared game
    // model. Additive + gated; the built-ins are unaffected. See docs/THEME_ENGINE.md,
    // NanoThemeEngine.cpp and NanoEsdeTheme.{h,cpp}.
    bool mEsdeTheme = false;
    // Set by any renderEsde animation site (carousel slide, marquee, description scroll, media
    // decode, GIF) that needs the next frame drawn soon; reset each frame before renderEsde. When
    // it stays false and there has been no recent input, the frame governor paces the (static but
    // expensive) ES-DE home down to an idle rate instead of re-rendering the identical frame at
    // 60fps - the ES-DE render is text/element heavy (~0.7 core) where the XMB wave is ~0.08 core.
    bool mEsdeWantsFastFrame = false;
    nanoesde::Theme mEsdeDoc;                     // parsed theme for the selected set
    bool mEsdeLoaded = false;                     // latched after the first load attempt
    std::string mEsdeSetName;                     // active theme-set directory name
    // OA-37: the chosen set, while it is not installed and the default stands in for it (else empty),
    // and when it was last looked for (esdeMissingSetRecheck, NanoThemeEngine.cpp).
    std::string mEsdeMissingSet;
    int64_t mEsdeMissingCheckMs = 0;
    // OA-37 at boot: whether the first load waits for storage (0 not decided, 1 waiting, 2 not or no
    // longer), when the wait started, and when the boot screen's startup sound was ready during it.
    int mEsdeStorageWait = 0;
    int64_t mEsdeStorageWaitMs = 0, mEsdeStorageSoundMs = 0;
    // Theme parses run on worker threads (EsdeThemeBuilder, NanoThemeEngine.cpp): each builds a
    // separate nanoesde::Theme from an EsdeBuildKey (every input of Theme::load) and the render
    // thread swaps the finished one into mEsdeDoc. At startup the keys the last boot used
    // (kEsdePrebuildFile) are built before EGL is up; a key that no longer matches is never adopted.
    struct EsdeBuildKey {
        std::string set, dir, selVariant, variant, colorScheme, aspectRatio, fontSize, locale, sysTheme, sysName;
        float aspect = 0.0f;
        bool operator==(const EsdeBuildKey& o) const {
            return dir == o.dir && variant == o.variant && colorScheme == o.colorScheme &&
                   aspectRatio == o.aspectRatio && fontSize == o.fontSize && locale == o.locale &&
                   sysTheme == o.sysTheme && sysName == o.sysName && aspect == o.aspect;
        }
        bool operator!=(const EsdeBuildKey& o) const { return !(*this == o); }
    };
    struct EsdeThemeBuilder;
    std::shared_ptr<EsdeThemeBuilder> mEsdeBuilder;
    EsdeBuildKey mEsdeDocKey;                     // inputs of the adopted mEsdeDoc (dir empty: none)
    // The theme for the other aspect ratio drawn lately (a monitor and the panel beside it each draw
    // with their own): esdeDocForAspect swaps it in when the surface's aspect changes.
    nanoesde::Theme mEsdeAltDoc;
    EsdeBuildKey mEsdeAltDocKey;
    void esdeDocForAspect();
    EsdeBuildKey mEsdeAspectFailKey;              // an aspect's theme build that failed, not retried before
    int64_t mEsdeAspectFailUntilMs = 0;
    bool mEsdeDualPanelPass = false;              // dual screen: the panel's game list pass (it plays the video)
    bool mEsdeDualHomePass = false;               // dual screen: the monitor's system view pass
    bool esdeSplit() const;                       // dual screen: system view on the monitor, game list on the panel
    // The carousel camera and grid state of the view not under the controller (the system view on the
    // monitor in dual screen mode), swapped in around its pass so the two views don't animate each other.
    struct EsdeViewAnim {
        float camOffset = 0.0f, camStart = 0.0f, camTarget = 0.0f, camAnimDur = 0.0f;
        int64_t camAnimStart = 0;
        int camCursor = -1;
        float gridScroll = 0.0f, gridScrollStart = 0.0f, gridScrollTarget = 0.0f, gridAnimDur = 0.0f;
        int64_t gridAnimStart = 0;
        int gridCursor = -1, gridLastCursor = -1, gridColumns = 1;
        float gridTransFactor = 1.0f;
        std::string marqueeLbl, hScrollRom;
        int64_t marqueeStart = 0;
        std::map<std::string, int64_t> hScrollStart;
    };
    EsdeViewAnim mEsdeOtherViewAnim;
    void esdeSwapViewAnim();
    bool mEsdePrebuildOpen = false;               // startup builds may still be adopted
    bool mEsdeEverLoaded = false;                 // ensureEsdeTheme has loaded once
    unsigned mEsdeDocSerial = 0;                  // counts the themes parsed into mEsdeDoc
    int  mEsdeMediaSig = -1;                      // storage/ES-DE folder state the variants were chosen with
    std::vector<std::pair<std::string, EsdeBuildKey>> mEsdePredict;   // kEsdePrebuildFile records
    void esdePrebuildStart();
    bool esdeBuildTheme(const EsdeBuildKey& k, const char* why);   // build k, swap into mEsdeDoc
    std::string esdeVariantFor(const std::string& selVariant, int sysIdx, const std::string& sysTheme);
    void esdePredictRecord(const char* tag, const EsdeBuildKey* k);
    // User theme folder watcher: users drop a theme under kEsdeSdcardDir (/sdcard/ES-DE/themes/<name>)
    // and the picker picks it up live. esdeSdcardThemesTick() polls the folder mtime/size (and, when
    // the active set lives there, its theme.xml/capabilities.xml) every ~1.5s and, on a change,
    // re-enumerates the installed list and forces a reparse of the active set. Cheap stat-only poll.
    int64_t mEsdeSdcardPollMs = 0;                // last time the sdcard theme folder was polled
    uint64_t mEsdeSdcardSig = 0;                  // dir-listing signature (add/remove -> re-enumerate; 0 = unseeded)
    uint64_t mEsdeSdcardActiveSig = 0;            // active-set file signature (in-place edit -> reload that set)
    std::string mEsdeRepSysTheme;                 // representative system.theme folder used at load
                                                  // (swapped per carousel item for per-system logos)
    int  mEsdeLoadedSysIdx = -1;                  // system the per-system theme data is resolved for
    int  mEsdeDecodeBudget = 0;                   // theme-art texture uploads left this frame
    // Resolve a game's media for an ES-DE imageType (screenshot/marquee/cover/...) from the shared
    // ES-DE downloaded_media tree, falling back to nano's own scraped cover. Returns tex (0 until
    // ready / none) and sets *outAR to the native aspect ratio.
    GLuint esdeGameMediaTex(const std::string& romPath, const std::string& imageType, float* outAR);
    std::string esdeGameMediaPath(const std::string& romPath, const std::string& imageType);  // resolved file ("" = none)
    void esdeForgetGameMedia(const std::string& romPath);   // re-resolve the game's media on next use
    // Every medium of the game (gone: its other files, also deleted); the number of files deleted.
    int esdeDeleteGameMedia(const std::string& romPath, int sysIdx, const std::vector<std::string>& gone);
    bool esdeMediaLayout(const std::string& romPath, int sysIdx, std::vector<std::string>* sysDirs,
                         std::vector<std::string>* names, std::string* canon);
    bool esdeMediaStems(const std::string& romPath, int sysIdx, std::string* writeDir,
                        std::vector<std::string>* names, std::vector<std::string>* haveDirs);
    std::string esdeDefaultStarPath(bool filled);   // materialise ES-DE's built-in rating star svg, return its path
    std::unordered_map<std::string, std::string> mEsdeMediaPath;  // "rom\x1ftype" -> resolved file ("" = none)
    // The game a gameselector picked for a system and media type, with the list size it was picked from.
    struct EsdeGsPick { size_t idx = 0, count = 0; std::string rom; };
    std::unordered_map<std::string, EsdeGsPick> mEsdeGsPick;   // forgotten with the media paths
    int64_t mEsdeMediaMissFlushMs = 0;            // when esdeGameMediaPath last checked the media folders
    uint32_t mEsdeMediaRootsPresent = 0;          // which media folders were readable then (bit per root)
    int64_t mEsdeAppIconsCheckMs = 0;             // when renderEsde last checked the Android Games icons' folder
    int64_t mEsdeAppIconsStamp = 0;               // and when that folder had last changed (0 = not there)
    void esdeForgetMediaMisses();
    bool mEsdeNewMedia = false;                   // a scrape brought media since the variants were chosen
    void esdeReloadForSystem(int sysIdx);         // re-parse per-system data (systeminfo/colours) on
                                                  // a settled system change (XML only, no GL reload)
    int  mEsdeSysSel = 0;                         // selected system (system view)
    int  mEsdeGameSel = 0;                        // selected game (gamelist view)
    bool mEsdeInGamelist = false;                 // system view vs gamelist view
    // ES-DE view transition (system <-> gamelist), see docs/theme-engine/VIEW_TRANSITIONS.md.
    // mEsdeXsActive gates it; mEsdeXsSlide picks slide vs the black-overlay fade; mEsdeXsToGamelist
    // is the direction; mEsdeXsStart is the uptimeMillis start; mEsdeXsSwapped tracks the mid-fade
    // view swap. mEsdeForceView (0 auto / 1 system / 2 gamelist) lets renderEsde draw either view
    // from the stored selection so both can be composited during a slide.
    bool mEsdeXsActive = false, mEsdeXsSlide = false, mEsdeXsToGamelist = false, mEsdeXsSwapped = false;
    bool mEsdeXsSnapped = false;                   // slide: both views captured to FBOs once
    bool mEsdeGotoDone = false;                    // debug: gotosys jump applied once per process
    int64_t mEsdeXsStart = 0;
    int  mEsdeForceView = 0;
    unsigned mEsdeXsFboA = 0, mEsdeXsTexA = 0, mEsdeXsFboB = 0, mEsdeXsTexB = 0;
    // Scratch FBO for a rotated <text> element: nano lays out glyphs axis-aligned, so a rotated text
    // is rendered here upright then blitted rotated through drawIconTex (see esdeDrawRotatedText).
    unsigned mEsdeTextRotFbo = 0, mEsdeTextRotTex = 0; int mEsdeTextRotW = 0, mEsdeTextRotH = 0;
    void esdeDrawRotatedText(const std::string& s, float pivotX, float pivotY, float sc, int face,
                             const float col[4], float rotDeg);
    void esdeBeginTransition(bool toGamelist);    // start a transition per the resolved animation
    void esdeApplyViewSwap(bool toGamelist);      // do the system<->gamelist state change
    void renderEsdeHome();                        // renderEsde() wrapped with the active transition
    // Carousel camera-offset slide animation (mirrors CarouselComponent::onCursorChanged):
    // eases from mEsdeCamStart to mEsdeCamTarget over mEsdeCamAnimDur ms with an ease-out
    // curve, choosing the shortest wrapped path so the strip loops seamlessly.
    float   mEsdeCamOffset = 0.0f;                // current animated cursor position (wrapped)
    float   mEsdeCamStart = 0.0f, mEsdeCamTarget = 0.0f;
    int64_t mEsdeCamAnimStart = 0;                // uptimeMillis at animation start
    float   mEsdeCamAnimDur = 0.0f;               // 0 when settled
    int     mEsdeCamCursor = -1;                  // cursor the current slide targets (-1 = snap)

    // ES-DE gamelist GRID (GridComponent): vertical row scroll + the focus scale/opacity ease.
    // All scalars (no per-frame allocation); rows are windowed so only visible covers are bound.
    float   mEsdeGridScroll = 0.0f;               // animated top-of-window row (float)
    float   mEsdeGridScrollStart = 0.0f, mEsdeGridScrollTarget = 0.0f;
    int64_t mEsdeGridAnimStart = 0;
    float   mEsdeGridAnimDur = 0.0f;              // 0 = settled
    int     mEsdeGridCursor = -1;                 // cursor the current scroll targets (-1 = snap)
    float   mEsdeGridTransFactor = 1.0f;          // 0..1 focus scale/opacity ease (mTransitionFactor)
    int     mEsdeGridLastCursor = -1;             // previous selection, for its inverse ease
    int     mEsdeGridColumns = 1;                 // computed each grid frame; nav reads it for up/down
    bool    esdeThemeSortsByRelease() const;       // the Colorfully themes'
    bool    mEsdeSysGridScrolls = false;          // the platforms grid has more rows than it shows
    float   mEsdeListFrac = 0.0f;                 // a text list dragged part of a row past its selection,
    int     mEsdeListFracSel = -1;                // which this is; another selection drops it
    nanoesdepage::Shown mEsdeShown;               // what the game list shows at once, noted as it is drawn: a page
    int     mEsdeGamelistGrid = -1;               // cache: gamelist primary is a grid (-1 unknown/0/1)
    bool    esdeGamelistIsGrid();                 // true if the loaded gamelist view's primary is a grid
    bool    esdeGamelistIsHorizontal();           // true if it is a horizontal carousel (L/R scroll games)
    // The single primary navigation element ES-DE would keep for a view: the textlist/carousel/grid
    // with the alphabetically-smallest name (ES-DE instantiates the first, skips the rest). Used so
    // the renderer and the nav model agree on one primary when a variant layers several.
    const nanoesde::Element* esdeChosenPrimary(const nanoesde::View* v);
    // Play a theme navigation sound (ES-DE <sound name=...>): 0=systembrowse 1=select
    // 2=back 3=scroll 4=favorite 5=launch. Lazily loads the theme's wav into a shared
    // low-latency player (like the XMB/DSi/Minima SFX), no-op when the theme omits that sound.
    void esdeSfx(int which);
    // Absolute wav paths for the 6 ES-DE sounds, cached when the theme loads (ensureEsdeTheme) so
    // esdeSfx does not race the per-system doc reload on the render thread. Empty = sound absent.
    std::string mEsdeSoundPath[6];
    void esdeCacheSounds();   // populate mEsdeSoundPath from the loaded theme

    // Auto-scroll state for the gamelist description container (ES-DE ScrollableContainer):
    // pause 4.5s at the top, scroll up, pause 7s at the bottom, then reset. Keyed by the game
    // so it restarts when the selection changes.
    std::string mEsdeDescKey;                     // rom the current scroll state belongs to
    int64_t     mEsdeDescStart = 0;               // ms the current text became active (delay origin)
    int64_t     mEsdeDescEndStart = 0;            // ms the scroll reached the bottom
    bool        mEsdeDescAtEnd = false;

    // --- ES-DE start menu (opened with Start; inert unless mEsdeTheme). Mirrors ES-DE's
    // GuiMenu UI-settings subset; see NanoMenuEsdeMenu.cpp. ---
    // ESDE_PG_THEME..ESDE_PG_FONT MUST stay contiguous from ESDE_PG_THEME: a root option row opens
    // page (ESDE_PG_THEME + optRow) and Back maps it back via (page - ESDE_PG_THEME). The two
    // trailing pages (downloader, apps) are handled by name, so they can live at the end.
    enum EsdeMenuPage { ESDE_PG_ROOT, ESDE_PG_THEME, ESDE_PG_VARIANT, ESDE_PG_COLOR,
                        ESDE_PG_ASPECT, ESDE_PG_FONT, ESDE_PG_DOWNLOADER };
    struct EsdeInstalledSet { std::string dir, name; nanoesde::Capabilities caps; };
    struct EsdeDlEntry {
        std::string name, reponame, url, author;
        int variants = 0, colorSchemes = 0, aspectRatios = 0, fontSizes = 0;
        bool installed = false;
    };
    bool         mEsdeMenuActive = false;         // menu open
    // A settings screen opened from the menu: Back from its last level reopens the menu on row
    // mEsdeMenuReturnSel. Start, the Anbernic button and Home leave for the game list instead.
    bool         mEsdeMenuReturn = false;
    int          mEsdeMenuReturnSel = 0;
    bool esdeMenuInContext() const { return mEsdeMenuActive || (mEsdeMenuReturn && !mPs3Stack.empty()); }
    void esdeMenuExitAll();
    void esdeMenuReopen();
    void esdeDrawMenuBackdrop(float a);   // the menu's blurred, dimmed copy of the screen behind it
    // That copy, kept while the menu or the information panel is up: 1/8 of the screen each way.
    void esdeBackdropFrameEnd();          // gives it back in the first frame without them
    void esdeBackdropFree();
    menubackdrop::Keep mEsdeBackKeep;
    GLuint mEsdeBackTex = 0;
    int  mEsdeBackW = 0, mEsdeBackH = 0;
    bool mEsdeBackDrawn = false;          // in this frame
    bool mEsdeUnderMoves = true;          // what this frame drew below them is not at rest
    // X in an ES-DE game list: the media viewer, ES-DE's full-screen browser of a game's images.
    bool mEsdeViewerActive = false;
    std::vector<std::string> mEsdeViewerFiles;   // the game's images, in viewing order
    std::vector<std::string> mEsdeViewerTypes;   // each image's media type, for the help bar
    int  mEsdeViewerIdx = 0;                     // 0 = the game's information, then each image
    // The shown image, decoded at screen size into its own texture (freed on browse and close).
    GLuint mEsdeViewerTex = 0;
    int   mEsdeViewerTexIdx = -1;
    float mEsdeViewerAR = 1.0f;
    // The game's manual (Up opens the PDF reader) and video (Down plays it in the video player).
    std::string mEsdeViewerManual, mEsdeViewerVideo;
    void esdeViewerOpen(int sysIdx, int romIdx);
    void esdePlayGameVideo(const std::string& path);
    void esdeOverlayCloseAll();           // close the media viewer and the game information panel
    GLuint esdeDecodeImageTex(const std::string& path, int* w, int* h);   // AImageDecoder (webp, heif...)
    void renderEsdeViewer();
    // Game Options > Information in the ES-DE theme: the game's details in an ES-DE menu panel.
    bool  mEsdeInfoActive = false;
    std::string mEsdeInfoRom;
    std::string mEsdeInfoLoc;   // as ES-DE's metadata editor subtitle: "subfolder/file.zip [SNES]"
    std::string esdeRomLocation(const std::string& rom);
    float mEsdeInfoScroll = 0.0f, mEsdeInfoMaxScroll = 0.0f, mEsdeInfoAnim = 0.0f;
    // The information panel's text lines (top, bottom of the glyphs, from the top of the content)
    // and the height of its window, for L1/R1 paging.
    std::vector<std::pair<float, float>> mEsdeInfoLines;
    float mEsdeInfoViewH = 0.0f;
    std::vector<float> mEsdeInfoPageBack;   // where each R1 started, for L1 to return to
    float mEsdeInfoLayoutH = 0.0f, mEsdeInfoLayoutContent = 0.0f;   // the layout those were taken in
    float esdeInfoPageScroll(int dir);
    // Paged text where each page starts with the previous page's last line.
    static int overlapPageCount(int total, int perPage) {
        if (total <= perPage) return 1;
        const int step = perPage > 1 ? perPage - 1 : 1;
        return 1 + (total - perPage + step - 1) / step;
    }
    static int overlapPageFirst(int page, int perPage) { return page * (perPage > 1 ? perPage - 1 : 1); }
    void esdeInfoOpen(int sysIdx, int romIdx);
    void renderEsdeInfo();
    void drawEsdeInfoPanel(float a, bool inViewer);   // mEsdeInfoRom's details (the viewer's first page too)
    bool esdeOverlayKey(int code);        // a key while the viewer or info panel is up; true = consumed
    bool esdeOverlayNav(NavDir dir);      // a direction while one is up; true = consumed
    void esdeDrawPlainHelp(const std::vector<std::pair<std::string, std::string>>& prompts, float a,
                           float rightEdge = 0.0f);
    void esdeViewerMediaHelp(std::vector<std::pair<std::string, std::string>>& prompts) const;
    // PDF reader (NanoMenuPdf.cpp) for game manuals, over the media viewer.
    struct PdfShared;
    struct PdfTex { nanomanual::PageView view; GLuint tex = 0; int w = 0, h = 0; uint64_t used = 0; bool lowMemory = false; };
    bool mPdfActive = false;
    std::shared_ptr<PdfShared> mPdf;      // shared with the page worker, which keeps its own reference
    int mPdfPage = 0, mPdfZoom = 0;       // zoom: 0 fit page, 1 fit width, 2 twice the width
    float mPdfPanX = 0.0f, mPdfPanY = 0.0f, mPdfShownW = 0.0f, mPdfShownH = 0.0f;
    std::vector<PdfTex> mPdfTex;
    uint64_t mPdfClock = 0;
    bool mPdfTouchDrag = false;
    float mPdfTouchX0 = 0.0f, mPdfTouchY0 = 0.0f, mPdfTouchX = 0.0f, mPdfTouchY = 0.0f;
    void pdfOpen(const std::string& path);
    void pdfClose();
    void renderPdf();
    void pdfViewBox(float* w, float* h) const;
    nanomanual::PageView pdfView() const;  // the page, zoom and box on screen
    int pdfPageCount() const;
    void pdfTurn(int dir, bool toBottom);
    bool pdfNav(NavDir dir);
    bool pdfKey(int code);
    void pdfTouchPan();                   // a drag pans the page; taps go to the zones renderPdf registers
    bool mNavRepeatHold = false;          // the held direction opened something: no repeats until released
    bool mAnbernicArmed = false;   // the Anbernic button is down with no other button pressed yet
    bool mAnbernicHeld = false;    // the Anbernic button is down (Anbernic + Volume is brightness)
    int mAnbernicFd = -1;          // the input device it was pressed on
    // The armed press is Android's HOME key (devkeys::isHomeFunction): when it went down, else 0.
    // Held 3 s it goes Home (functionHomeTick); let go sooner it opens the Quick Menu.
    int64_t mAnbernicHomeDownMs = 0;
    void functionHomeTick();
    void functionHomeHeld();
    void homeCloseScreens();
    // Start and Select, and the hotkey combo's buttons, act when they are let go, so a pair pressed
    // together can open the Quick Menu: Start + Select always, and the hotkey combo too when it is
    // another pair (hotkey_combo_plan.md 6.3). Buttons by hkcombo::kButtons index.
    bool mPairHeld[hkcombo::kButtonCount] = {};      // down, with the press held back
    int mPairFd[hkcombo::kButtonCount] = {-1, -1, -1, -1};   // the input device each was pressed on
    std::set<int> mInputResync;         // devices whose queue overflowed: skipping to the next SYN_REPORT
    struct ButtonPair {
        int a = -1, b = -1;             // its buttons; -1: no such pair now
        bool chord = false;             // both were down together
        bool used = false;              // another key went down while one was held: neither acts
        bool has(int i) const { return a >= 0 && (a == i || b == i); }
        int partner(int i) const { return a == i ? b : a; }
    };
    ButtonPair mPairs[2];               // Start + Select, and the hotkey combo when it is another pair
    void pairsRefresh();
    bool pairLive(int i) const { return mPairs[0].has(i) || mPairs[1].has(i); }
    bool pairAnyHeld() const;
    void pairMarkUsed(int except);      // another key went down: every pair with a held button (but one with button `except`)
    void pairHeldReset() { for (bool& h : mPairHeld) h = false; mChordWaits.clear(); }
    // A chord with the Anbernic button (or a pair, for the button map) acts when its button is let go, in
    // the menus as over a game (hkcombo::Waits; the owner, 2026-12-27: "hotkeys are always on key
    // release"). dev: the input device. Forgotten wherever a release can be missed (pairHeldReset,
    // inputEventsLost), and by the same button pressed again.
    hkcombo::Waits mChordWaits;
    bool mBmapChordPair = false;        // the button map's waiting chord is a pair's, not Anbernic's
    void menuChordRun(int hotkey, int fd);   // the waiting chord's button was let go
    // Back acts when it is let go, so a Back that becomes a chord or a hold never also goes back.
    bool mBackHeld = false;             // down, with the press held back
    bool mBackUsed = false;             // another key went down while it was held
    int mBackFd = -1;                   // the input device it was pressed on
    int64_t mBackDownMs = 0;
    // Touch zones (NanoTouch.h): what the last frame drew that takes touch. Screens that register
    // their inputs get touch through touchZonesFrame instead of a hit-tester of their own.
    TouchZones mTouch;
    // The panel's own game list zones (beside a monitor), kept apart: a mouse click on the monitor still
    // hits mTouch's zones, the touchscreen hits these. The panel pass swaps them in while it draws.
    TouchZones mTouchPanel;
    TouchZones& touchZonesForInput() {
        return (!mTouchFromPointer && touchRouteNow() == nanodisplay::TouchRoute::kPanel) ? mTouchPanel : mTouch;
    }
    void touchZonesFrame();
    void touchPressButton(uint16_t code);   // as if the button was pressed and let go
    // A help prompt (an ES-DE help id: "a", "b", "x", "y", "start", "back", "l", "r", "lt", "rt",
    // "thumbstickclick") drawn at r: tapping it presses that button.
    void touchHelpPrompt(const std::string& id, const TouchRect& r);
    void touchButtonZone(uint16_t code, const TouchRect& r, bool onRelease = false);   // any on-screen button hint (BTN_* code); onRelease: a tap
    // touch: a tapped prompt; held: Back, let go after as long as the way home takes (backhold::kHoldMs)
    struct ReplayKey { uint16_t code; int32_t value; bool touch = false; bool held = false; };
    std::deque<ReplayKey> mKeyReplay;   // held-back key events to handle now
    bool mKeyReplaying = false;
    bool mKeyReplayTouch = false;   // the event being handled is a tapped prompt's button
    bool mKeyReplayHeld = false;    // the event being handled is a Back held that long: no Back at the home's top level
    bool pairButtonKey(uint16_t code, int32_t value);
    bool backKey(int32_t value);
    void ssReleaseTaken(const ::input_event& ev);
    void inputEventsLost(int fd);
    void inputDrained();           // every device's queue was thrown away: nothing counts as held
    bool nextInputEvent(int fd, ::input_event& ev);
    // The platform's menu feed (platform/seams/MenuFeed.h, CU-W40-D3-1): where the menu's input comes
    // from while the game's pad is silenced (Linux: padd's tap). menuFeedPoll keeps the silence in
    // step with sys.gammaos.nano.drop_input, every site that writes it included, and reads the feed's
    // events into mMenuFeed; pollInput reads them as one more device, mMenuFeedFd, after the device
    // nodes. -1 where the platform has none (Android reads the nodes under drop_input). The parked
    // overlay's loop, which never reaches pollInput, calls it with parked set: the pad is let go
    // whatever drop_input says, and nothing is read for the menu.
    void menuFeedPoll(bool parked = false);
    // A summon on the feed (nanoseam::kMenuSummonEvent, NanoOverlayRaise.h's kSummon*): padd's
    // hotkey layer keeps the function button from the menu and sends its chords instead; each is
    // handled as nano-144's evdev path handles the button (CU-W40-D3-2).
    void menuSummon(int which, int seq);
    bool mGamePadSilenced = false;
    int mRaiseSummonSeq = 0;   // the summon that raised the overlay (menuFeedSummonSeq), until its record came
    int mMenuFeedFd = -1;
    std::deque<::input_event> mMenuFeed;
    // Beside each event of mMenuFeed, the code a Custom Button Actions capture stores for it
    // (readMenuFeed's ruleCodes, round 2's I1); nextInputEvent puts the current event's in
    // mMenuFeedRuleCode, -1 for an event that did not come from the feed.
    std::deque<int> mMenuFeedRuleCodes;
    int mMenuFeedRuleCode = -1;
    void quickMenuButtonReleased();
    // One overlay at a time over a game (single53, NanoOverlayGate.h): what is up now, and whether the
    // chord may open its overlay. A swallowed chord is logged.
    nanogate::State overlayGateState() const;
    nanogate::Verdict overlayGate(nanogate::Chord chord) const;
    // nano-144's overlayPauseApp/overlayEnsureAppRunning, through the GamePause hold (CU-SYNC54):
    // pause asks for the menu's hold (again only when it did not take), resume lets it go once any
    // main-screen-change hold has ended (swapResumeLater).
    void overlayPauseApp(bool pause);
    overlaypause::Target overlaySuspendTarget() const;
    void overlayForgetSuspend();
    bool overlayEnsureAppRunning(int timeoutMs);
    bool overlaySwapSuspended(const overlaypause::Target& t);   // mSwapResumeMutex held or not: t is held now
    // Anbernic + Start: the Applications view (buildAppSubmenu) as the only level, and closing it
    // returns to where it was opened from (mAppsReturn).
    void openApplicationsView();
    void closeApplicationsView();
    bool applicationsViewOpen() const {
        return !mPs3Stack.empty() && isApplicationsLevel(mPs3Stack.back());
    }
    // By its rows too: a playlist, an album folder or a game system may be named "Applications".
    static bool isApplicationsLevel(const Ps3Level& l) {
        return l.title == "Applications" && (l.items.empty() || l.items.front().kind == PS3_APP);
    }
    // Kiosk Mode (Quick Menu, persist.gammaos.nano.kiosk): on the ES-DE home Start opens
    // Applications instead of the ES-DE menu, and Select (Game Options) does nothing in a game list.
    // Off while the Anbernic button doesn't open the Quick Menu (devkeys::kioskInEffect).
    static bool kioskMode();
    static bool functionOpensQuickMenu();   // Toolbox's switch, or the button is HOME
    bool kioskAppsOpen() const {   // Applications opened by Start in Kiosk Mode is the only level open
        return mPs3Stack.size() == 1 && applicationsViewOpen();
    }
    // The ES-DE home's settings screens are open: they are in the Minima theme (esdeApplySettingsTheme).
    bool         mEsdeSettingsMinima = false;
    void         esdeApplySettingsTheme();
    void         esdeSettingsThemeTick();
    void         esdeReturnHome();                // an app exited: the plain ES-DE home, no Nano menu left open
    // The ES-DE home shows Minima's root menu (its categories, or a level under them): Minima is lent with no
    // level pushed too. Set for the whole visit (CU-ESDE-ROOT).
    bool         mEsdeRootMenu = false;
    void         esdeOpenRootMenu(int sfx);       // Back at the platforms list; not in Kiosk Mode
    void         esdeOpenSettings();              // THIMSY SETTINGS: that menu, in its Settings
    void         esdeCloseRootMenu(bool back = false);  // its Game entry, and Back at its top: the ES-DE platforms list
    bool         mEsdeMenuClosing = false;        // fade-out in progress
    float        mEsdeMenuAnim = 0.0f;            // 0..1 open ease
    EsdeMenuPage mEsdeMenuPage = ESDE_PG_ROOT;
    int          mEsdeMenuSel = 0;                // cursor within the current page
    int          mEsdeMenuScroll = 0;             // first visible row for long picker lists
    std::vector<EsdeInstalledSet> mEsdeInstalled; // rebuilt on menu open, not per frame
    std::vector<std::pair<std::string, std::string>> mEsdeMenuPickOpts;  // active picker options
    std::string  mEsdeMenuPickProp, mEsdeMenuPickTitle;                  // active picker target
    void esdeMenuOpen();
    void esdeMenuClose();
    void esdeMenuEnumerateInstalled();
    int  esdeMenuOptionCtx(int row, std::string& label, std::string& prop,
                           std::vector<std::pair<std::string, std::string>>& opts);
    int  esdeMenuPageRows();
    void esdeMenuMove(int dir);
    void esdeMenuCycle(int dir);
    void esdeMenuSelect();
    void esdeMenuBack();
    void esdeMenuApplyOption(const char* prop, const std::string& value);
    void renderEsdeMenu();
    // ES-DE menu help prompts (icon id, label) for the focused row - rendered as glyphs by
    // esdeDrawMenuHelp at the bottom help bar when the menu is open, matching the control's help bar.
    void esdeMenuBuildHelpPrompts(std::vector<std::pair<std::string, std::string>>& out) const;
    // Theme downloader: fetch a themes list, install a chosen theme (zip archive of the repo)
    // under the data theme root, on a worker polled per frame. See NanoMenuEsdeMenu.cpp.
    // The worker holds what it uses and never this object: ~NanoMenu lets go of one still at work, and
    // it writes here for as long as the process lives (CU-FIRST-IMAGE-7).
    struct EsdeDlShared {
        std::mutex mu;                        // guards list and error
        std::vector<EsdeDlEntry> list;
        std::string error;
        std::atomic<bool> fetching{false};
        std::atomic<bool> installing{false};
        std::atomic<bool> done{false};        // a worker finished; join + refresh on the UI thread
        std::atomic<int>  progress{0};        // 0..100 for the active install
    };
    const std::shared_ptr<EsdeDlShared> mEsdeDl = std::make_shared<EsdeDlShared>();
    std::thread              mEsdeDlThread;
    std::string              mEsdeDlInstalledName;
    int                      mEsdeDlSel = 0, mEsdeDlScroll = 0;
    void esdeDlStartFetch();
    void esdeDlStop();                                   // ~NanoMenu: the worker told to end, not waited for
    void esdeDlStartInstall(const EsdeDlEntry& e);
    void esdeDlTick();
    // The ES-DE home's platforms: places in mXmbSystems, enabled and with games, then the two of its own
    // (NanoEsdePlatforms.h, CU-ESDE-PLATFORMS). Only through esdeSys and esdeRowGame: an entry need not be
    // a place in mXmbSystems.
    std::vector<int> mEsdeSysList;
    static XmbSystem esdeExtraSystem(const char* id, const char* themeName, const char* name) {
        XmbSystem s;
        s.id = id; s.romDir = themeName; s.name = name;
        return s;
    }
    XmbSystem mEsdeExtra[2] = {esdeExtraSystem("*apps", "androidapps", "Applications"),
                               esdeExtraSystem("*recent", "auto-lastplayed", "Recently Played")};
    nanoesdeplatforms::RecentGames mEsdeRecent;   // where the games of Recently Played are in mXmbSystems
    bool esdeHasSys(int id) const {
        return nanoesdeplatforms::isExtra(id) || (id >= 0 && id < (int)mXmbSystems.size());
    }
    const XmbSystem& esdeSys(int id) const {
        return nanoesdeplatforms::isExtra(id) ? mEsdeExtra[id - nanoesdeplatforms::kApps] : mXmbSystems[id];
    }
    // The focused platform's id, -1 with none.
    int esdeFocused() const {
        return mEsdeSysSel >= 0 && mEsdeSysSel < (int)mEsdeSysList.size() ? mEsdeSysList[mEsdeSysSel] : -1;
    }
    static const char* esdePlatformSwitch(int id);   // the property of its switch
    bool esdePlatformShown(int id) const;
    void esdeRefreshRecent(bool open);
    // The game of row ROW of the focused platform: its place in mXmbSystems. False when the row has none.
    bool esdeRowGame(int row, int* sysIdx, int* gameIdx) const;
    // The library system in focus: the selected game's in Recently Played, -1 for Applications.
    int esdeFocusedLibrarySystem() const;
    // Another platform while a game list is open, on its first game.
    void esdeStepSystem(int dir);
    void esdeStopFlings();                      // a button press: neither touch set's list runs on
    std::map<std::string, GLuint> mEsdeTexCache;  // theme image path -> GL texture
    // ES-DE SVG logo rasterization (nanosvg): rasterized textures keyed by "path@WxH",
    // aspect-fit into the requested box. Freed with mEsdeTexCache on theme-set reload.
    // pending: no texture yet because a worker is still decoding it (not cached; ask again next
    // frame). A caller with a fallback (defaultImage, text label) should draw nothing meanwhile.
    struct EsdeSvg { GLuint tex = 0; int w = 0, h = 0; bool pending = false; };
    std::map<std::string, EsdeSvg> mEsdeSvgCache;
    EsdeSvg esdeRasterSvg(const std::string& path, int boxW, int boxH, int texW, int texH);
    // Resolve ${system.theme}/${system.name}/${system.fullName} in a raw theme path to a
    // given system's values (the parser leaves ${system.*} raw so art/logos resolve per
    // system: slate uses the folder, Art Book Next the filename stem).
    std::string esdeResolveSystemPath(const std::string& raw, int sysIdx);
    // Load a theme art path (SVG or PNG/JPG) and return the texture + its contain-fit size
    // within boxW x boxH. SVG goes through esdeRasterSvg; raster art uses mEsdeTexCache +
    // native dims (mEsdePngDims, one stbi_info per file). No double-free: raster textures
    // are owned by mEsdeTexCache, mEsdePngDims holds only sizes (cleared on reload).
    // texW x texH: the box to make the picture for when it is drawn at a passing size, as the focused
    // item of a carousel growing (esdeart::restingScale); 0 = the box it is drawn in. trim: the
    // picture is trimmed of its transparent padding when decoded (esdeart::trimTransparent) and
    // cached apart from the whole picture, so the content itself is fitted into the box.
    EsdeSvg esdeArtTex(const std::string& path, int boxW, int boxH, int texW = 0, int texH = 0,
                       bool trim = false);
    std::map<std::string, std::pair<int, int>> mEsdePngDims;
    // Theme-art decode workers (NanoThemeEngine.cpp). esdeArtTex queues raster decodes and SVG
    // rasters to a small pool that decodes into RGBA buffers; the render thread only
    // uploads finished buffers, within mEsdeDecodeBudget per frame. A result is applied only if
    // its ticket still matches mEsdeArtPending, so a cache clear (esdeArtCancelAll) or a replaced
    // file (esdeArtForget) can never receive a stale picture.
    struct EsdeArtPool;
    struct EsdeArtResult;
    struct EsdeArtPending { uint64_t ticket = 0; bool upgrade = false; };
    std::shared_ptr<EsdeArtPool> mEsdeArtPool;
    std::unordered_map<std::string, EsdeArtPending> mEsdeArtPending;   // cache key -> request in flight
    std::map<std::string, std::pair<int, int>> mEsdeTexDecDims;        // raster path -> decoded texture size
    uint64_t mEsdeArtTicket = 0;
    int mEsdeArtPendingFrame = 0;   // art asked for in this ES-DE frame that is still decoding
    void esdeArtSubmit(const std::string& key, const std::string& path, bool svg, int boxW, int boxH, bool upgrade,
                       bool trim = false);
    void esdeArtApply(EsdeArtResult& r);
    bool esdeArtTakeNow(const std::string& key);
    void esdeArtPump();
    void esdeArtCancelAll();
    void esdeArtForget(const std::string& path);
    void esdeArtStats(int* decodes, int64_t* decodeMs) const;
    // ES-DE animation element (animated GIF). Every frame is decoded once via AImageDecoder's
    // frame API into its own texture, downscaled to bound memory on A133-class parts, with each
    // frame's on-screen duration; the render branch advances by wall clock. Lottie (.json) is not
    // supported. Frame textures are freed with the other caches on theme-set reload.
    struct EsdeAnim { std::vector<GLuint> frames; std::vector<int> delaysMs;
                      int nw = 0, nh = 0; int totalMs = 0; };
    std::map<std::string, EsdeAnim> mEsdeAnimCache;
    const EsdeAnim* esdeAnimGet(const std::string& path);
    // ES-DE TextListComponent marquee: the selected entry scrolls horizontally when its text
    // overflows the element width. The scroll clock resets whenever the selected label changes.
    std::string mEsdeMarqueeLbl;
    int64_t     mEsdeMarqueeStart = 0;
    // ES-DE horizontal text container (containerType=horizontal): each overflowing single-line value
    // (e.g. linear's Developer/Publisher) marquee-scrolls independently. Keyed by rom+element so the
    // scroll clock restarts on a new game; the map is scoped to the current game (cleared on change).
    std::map<std::string, int64_t> mEsdeHScrollStart;
    std::string mEsdeHScrollRom;
    void renderEsde();
    void renderEsdeSecondary();
    void ensureEsdeTheme();
    void esdeLanguageChanged();                   // the theme's own texts in the new system language
    void esdeSdcardThemesTick();                  // watch /sdcard/ES-DE/themes for user-dropped themes
    void esdeMissingSetRecheck(const char* why);  // OA-37: load the chosen set once it is back
    void esdeRebuildSysList();
    // The ES-DE system and game in focus at a launch, for the fresh home after it: the overlay home
    // starts at the first launch with no state of its own. esdeApplyReturn restores it once the
    // library has that system.
    void esdeSaveReturnPath();
    bool esdeApplyReturn();
    std::string mEsdeReturn;          // "systemId|inGamelist|cacheKey(rom path)", pending restore
    bool mEsdeHadReturn = false;      // there was a place to go back to: it is not replaced by the default one
    int64_t mEsdeReturnReadMs = 0;    // uptime ms it was read, 0 = not yet
    // ES-DE variant triggers (ViewController per-system scan): a system with no matching game
    // media renders with the selected variant's <override useVariant> instead of the variant
    // itself. nano keeps one scraped image per game (the box, reused for the video element), so
    // every image/video mediaType maps onto "has a scraped box". esdeSystemHasMedia scans a
    // system's roms for that; esdeEffectiveVariant resolves the per-system variant name.
    bool esdeSystemHasMedia(int sysIdx, const std::vector<std::string>& mediaTypes);
    std::map<std::pair<int, std::vector<std::string>>, size_t> mEsdeMediaAt;   // the game it found some at last
    std::string esdeEffectiveVariant(const std::string& selectedVariant, int sysIdx);
    // Shared ES-DE chrome: rounded background plate, help-icon path lookup, and the
    // helpsystem / systemstatus element renderers (see NanoThemeEngine.cpp).
    void esdeDrawPlate(const nanoesde::Element* e, float cx, float cy, float cw, float ch);
    std::string esdeHelpIconPath(const std::string& id);
    // The home element pass. When the options menu is open the menu's help bar must draw ON TOP of
    // the dim/blur, so that pass only caches the matching helpsystem element + view context
    // (mEsdeHelp*) and renderEsdeMenu draws the menu legend over the panel with esdeDrawMenuHelp.
    // A theme may split its prompts over several elements: the first one drawn lays them all out, so
    // that none shows a prompt twice or runs into another (NanoHelpRow.h).
    void esdeDrawHelp(const nanoesde::Element* e, bool gamelist,
                      const nanoesde::Element* primary, const nanoesde::View* view);
    void esdeDrawMenuHelp();
    void esdeViewPrompts(bool gamelist, const nanoesde::Element* primary, nanohelprow::Prompts& prompts);
    void esdeHelpLayout(const std::vector<const nanoesde::Element*>& elems, bool gamelist,
                        const nanoesde::Element* primary, const nanoesde::View* view, bool menu);
    void esdeDrawHelpBar(size_t i, bool zones);
    struct EsdeHelpBar {   // one element's row; its places are in mEsdeHelpRows
        struct Entry { std::string id, label; GLuint tex = 0; float iw = 0.0f, ih = 0.0f; };
        const nanoesde::Element* e = nullptr;
        std::vector<Entry> entries;
        bool echo = false;     // repeats an earlier element's row (a glow or a shadow)
        int face = -1;
        float sc = 0.0f, glyphH = 0.0f, iconBox = 0.0f, posY = 0.0f, originY = 0.0f;
        float iconC[4] = {}, textC[4] = {};
    };
    std::vector<EsdeHelpBar> mEsdeHelpBars;       // the view being drawn; cleared by each renderEsde
    std::vector<nanohelprow::Row> mEsdeHelpRows;
    const nanoesde::Element* mEsdeHelpElem = nullptr;     // helpsystem matching the current view
    const nanoesde::Element* mEsdeHelpPrimary = nullptr;  // its view primary (icon selection)
    bool mEsdeHelpGamelist = false;                       // cached view flag for the deferred draw
    // measure: say where it would be drawn, and draw nothing.
    void esdeDrawSystemStatus(const nanoesde::Element* e, TouchRect* measure = nullptr);
    void esdeDrawClock(const nanoesde::Element* e, TouchRect* measure = nullptr);
    // The theme's clock and status icons over Nano's own menus, as ES-DE draws them over its menus.
    void esdeDrawStatusBar();
    void esdeNav(int dx, int dy);
    // ES-DE home touch, through mTouch: a swipe changes system (across), opens the system's games
    // (up) or goes back (down); a tap opens a system or picks a game (a second tap launches it); a
    // drag scrolls the primary along its own axis, with fling.
    void esdeTouchListZone(const TouchRect& area, bool games, int axis, float pitch);
    // A drag and flick that move by pixels: move(part of a row) is false when it can go no further.
    void esdeTouchSmoothZone(const TouchRect& area, bool games, float rowPitch, std::function<bool(float)> move);
    void esdeTouchEntryZone(const TouchRect& area, const TouchRect& r, bool games, int idx);
    void esdeTouchEntry(bool games, int idx);
    bool esdeTouchStep(bool games, int axis, int dir);
    void esdeTouchSwipe(int axis, int dir);
    bool esdeHomeTouchLive() const;
    bool mEsdeTouchStepping = false;               // esdeNav from a drag or fling, not a button
    bool esdeSelect();
    bool esdeBack();
    bool esdeGamelistFront();
    bool esdeFocusedGame(int& sysIdx, int& gameIdx);
    void esdeToggleFavorite();
    void esdeOpenGameInfo();
    void esdePage(int dir);
    void esdeJumpToEdge(int dir);
    void esdeRandomGame();
    bool mPs3BottomClock = false; // persist.gammaos.nano.ps3xmb.bottomclock (PSP clock on the bottom panel, dual-screen XMB)
    // Half Resolution (XMB theme only, three INDEPENDENT Theme Settings toggles). Each renders only its
    // subsystem at half resolution and sharp-linear upscales it; the rest stays full-res. Perf for weak
    // SoCs (A133P class). Read once at startup, applied live from closePs3Dialog.
    bool mPs3HalfResWave  = false;  // persist.gammaos.nano.ps3xmb.halfres.wave  (the moving wave wallpaper)
    bool mPs3HalfResIcons = false;  // persist.gammaos.nano.ps3xmb.halfres.icons (the glass home icons)
    bool mPs3HalfResClock = false;  // persist.gammaos.nano.ps3xmb.halfres.clock (the PSP-style clock)
    // Transient per-frame gates: set once at the top of render() (the shared XMB-home scope AND the matching
    // member), read by the wave push / drawGlassIcon / drawPspClock so they need no re-check.
    bool mWaveHalfActive  = false;
    bool mIconsHalfActive = false;
    bool mClockHalfActive = false;
    // Bottom-panel PSP clock reveal (own scalar, independent of the F12 summon mPspClockReveal).
    // 1 while the bottom clock is enabled (set once per frame in render()), 0 when it is turned off;
    // consumed by renderPspClockSecondary.
    float mPspBottomReveal   = 0.0f;
    // Bottom clock's OWN second-hand comet trail (persistent, accumulates across frames). The F12
    // summon's mPspTrail is save/restored inside renderPspClockSecondary and must never accumulate
    // the bottom clock's history, so the bottom clock keeps its own; advanced every frame (even the
    // 30fps-cap skip frames) so it stays smooth and correctly timed.
    float mPspBottomTrail[120] = {0};
    int   mPspBottomFrameCtr = 0;    // per-frame counter for the 30fps render cap
    // 30fps cap cache: the full composited secondary (wave + clock, panel-native) snapshotted on a
    // render frame and re-presented on the next skip frame, so the heavy clock passes run at 30fps.
    unsigned int mPspBottomCacheTex = 0;
    int   mPspBottomCacheW = 0, mPspBottomCacheH = 0;
    bool  mPspBottomCacheValid = false;
    // ---- DSi System Menu theme (NanoMenuNds; 1:1 port of /work/nds launcher) ----
    // Aspect-adaptive: the 256x192 DSi design letterboxes into any panel. On the dual-screen
    // RG DS the carousel goes to the bottom panel and the DSi top screen to the top; single
    // panels get the carousel scaled to fit.
    void renderNds();             // DSi launcher home, aspect-adaptive; orchestrates the panel layout
    void ensureNdsAssets();       // one-shot: load the DSi sprites + read the stack prop

    // ---- Minima theme (NextUI-inspired minimal list launcher; NanoMenuMinima.cpp) ----
    void renderMinima();                                             // orchestrator: pick single/dual-panel layout
    void renderMinimaList(float rx, float ry, float rw, float rh);   // the vertical list into a device-px rect
    void renderMinimaSecondary(float rx, float ry, float rw, float rh); // RG DS bottom panel: category + boxart
    void renderMinimaSidePanel(float rx, float ry, float rw, float rh); // option menu / list+slider choosers, Minima style
    void renderMinimaDialog(float rx, float ry, float rw, float rh);    // confirm / message dialog, Minima style
    void renderMinimaInfoPage(float rx, float ry, float rw, float rh);  // game/app Information page (cover+metadata+paged synopsis)
    bool  minimaBackdrop(float rx, float ry, float rw, float rh);       // home backdrop; true = in-game scrim left as is
    float minimaStatusPill(float rx, float ry, float rw, float rh, bool draw);   // top-right status pill; returns its left x
    // Minima Applications grid: the Applications level as a 5-column launcher grid with a search bar.
    // The level's sel stays the focused app, so launch / options / pin work on it unchanged.
    bool minimaAppGridActive() const;                    // Minima draws the stack and its top is Applications
    bool minimaAppGridOnTile() const;                    // the focus is a shown app tile (not the search bar)
    int  minimaAppGridPos() const;                       // sel's index in mAppGridIdx, -1 when filtered out
    void renderMinimaAppGrid(float rx, float ry, float rw, float rh);
    void minimaAppGridSync();                            // refilter when the query or the app list changed
    void minimaAppGridReveal();                          // scroll the selected row on screen
    void minimaAppGridMove(int dx, int dy);              // d-pad / stick: a column or a row (up from row 0 = search bar)
    void minimaAppGridPage(int dir);                     // L1/R1: a screenful of rows, keeping the column
    void minimaAppGridOpenSearch();                      // the keyboard for the search bar (filters live)
    void minimaAppGridClear();                           // empty the search
    void minimaAppGridReset();                           // a fresh Applications view: unfiltered, at the top
    std::vector<int>         mAppGridIdx;                // shown items (level indices) for the query
    std::vector<std::string> mAppGridKeys;               // lower-cased labels the filter matches
    std::vector<std::string> mAppGridLbl;                // fitted tile labels (line 1, line 2 per item)
    std::vector<uint8_t>     mAppGridLblOk;              // mAppGridLbl entry is fitted for the current layout
    std::string mAppGridQuery;                           // search text
    std::string mAppGridFiltered;                        // the query mAppGridIdx was built for
    bool   mAppGridSnap = true;                          // snap the scroll + highlight on the next frame
    bool   mAppGridOnSearch = false;                     // the search bar has the focus
    bool   mAppGridOskOpen = false;                      // the keyboard is open for the search bar
    bool   mAppGridDirty = true;                         // the level was rebuilt: refilter
    size_t mAppGridItemN = 0;                            // item count the filter was built for
    float  mAppGridLblKey = 0.0f;                        // layout the fitted labels were made for
    int    mAppGridTop = 0;                              // first visible row
    int    mAppGridCols = 5, mAppGridRows = 1;           // columns, fully visible rows (last layout)
    float  mAppGridScroll = 0.0f;                        // eased first visible row
    float  mAppGridHlX = 0.0f, mAppGridHlY = 0.0f;       // eased highlight cell (column, row)
    int  minimaListLevel(int** sel);                     // home list level: row count + live selection
    size_t minimaRowKey(int i) const;                    // which row of that level this is (0 = none)
    bool minimaOptSubOpen() const;                       // the option panel lists its open submenu
    bool minimaPanelStep(bool optSrc, bool subOpen, int dir);   // side-panel list drag: one row
    bool minimaSliderStep(int steps);                    // side-panel slider: move by steps
    void minimaAccent(float& r, float& g, float& b) const;          // accent RGB from the shared Colour setting
    void gpAccent(float* on, float* tint = nullptr) const;          // the controller screens' highlight: the look's accent, in the XMB as given
    NdsPal ndsTopPal() const;                                       // ndsPal() with the mint canvas + teal text recoloured to a non-Original accent
    bool   ndsEffectActive() const { return mNdsTheme && mCurrentEffect != 0; }   // a Background Effect replaces the DSi wallpaper/field
    void   drawNdsEffectBackdrop();                                 // render the effect (via its FBO) full-panel once per frame per panel
    bool   ndsFxOverlayReady() const;                               // this panel's effect texture was rendered this frame
    void   ndsFxOverlay(float x, float y, float w, float h, float alpha);   // re-blit the effect over a chrome band (= chrome at 1-alpha)
    void   drawRoundedRing(float x, float y, float w, float h, float radius, float thick,
                           float r, float g, float b, float a);
    uint64_t mNdsFxDrawnHb = ~0ULL;                                 // heartbeat of the last effect draw (per-frame guard)
    int      mNdsFxDrawnPanel = -1;                                 // panel that draw was for
    GLuint   mNdsFxTex[2] = {0, 0}, mNdsFxFbo[2] = {0, 0};          // per-panel offscreen effect render (window orientation)
    int      mNdsFxW[2] = {0, 0}, mNdsFxH[2] = {0, 0};
    void ndsAccentRGB(float& r, float& g, float& b) const;          // DSi accent RGB (reference azure at "Original")
    bool ndsAccentIsDefault() const;                                // true = Colour "Original" (keep the baked blue sprites)
    void ndsRecolor(float& r, float& g, float& b) const;            // hue-rotate a DSi blue shade toward the accent
    GLuint ndsFrameTexAccented();                                   // selection-frame sprite hue-rotated toward the accent (cached)
    bool minimaSolidBg(float* r, float* g, float* b) const;               // Theme > Background Colour: solid backdrop (else black)
    float minimaInk() const;                                              // 0 black / 1 white text+selection on that backdrop
    void minimaSfx(int which);                                      // trigger a Minima SFX (MIN_SFX_* id, NanoMenuPS3Boot.cpp)
    void minimaSfxTick();                                           // per-frame: fire nav/drill/back/launch by state diff
    // Minima render/animation state (NextUI feel: pill glides between rows, list windows to keep sel visible).
    bool    mMinimaWantsFrame = false; // set by the Minima renderer while anything still animates (scroll ease,
                                       // level transition, marquee); cleared by the loop before each render
    float   mMinimaSelAnim   = 0.0f;   // eased selected-row index (pill glide, ~3-frame linear)
    float   mMinimaScroll    = 0.0f;   // eased list scroll top (in rows)

    bool    mListWrapSnap    = false;  // set by ndsNavHoriz on a wrap-around jump; the Minima list +
                                       // DSi submenu snap their scroll to the new end (no glide-through)
    float   mMinimaMarquee   = 0.0f;   // marquee offset (px) for a long selected label
    size_t  mMinimaMarqueeKey = 0;     // which row the marquee offset belongs to (minimaRowKey; reset on change)
    int64_t mMinimaMarqueeStart = 0;   // uptimeMillis when the current long label settled (start-pause)
    int     mMinimaPrevDepth = -1;     // last nav depth (root/category/submenu) for the slide+fade transition
    int     mMinimaTransDir  = 0;      // +1 drill / -1 back, for the horizontal slide direction
    int64_t mMinimaTransStart= 0;      // uptimeMillis() when the level changed (drives the enter/back transition)
    int     mMinimaSfxDepth  = -1;     // ndsNavDepth snapshot for minimaSfxTick state-diff
    int     mMinimaSfxSel    = -1;     // ndsFocusSel snapshot for minimaSfxTick state-diff
    void renderNdsCarousel(float rx, float ry, float rw, float rh, bool singleFull = false);  // DSi bottom screen into a device rect (singleFull: lone panel -> status bar top, navbar bottom)
    void ndsCarouselRect(float& rx, float& ry, float& rw, float& rh);  // device rect the DSi carousel/list/panel renders into: bottom band when stacked, whole panel otherwise (single source of truth for render + touch)
    bool ndsMapTouchDs(float& dsX, float& dsY);                      // map the current raw touch into DS 256x192 coords using ndsCarouselRect; returns whether touchMapRaw resolved
    void renderNdsTop(float rx, float ry, float rw, float rh);       // DSi top screen (status bar + content)
    void drawNdsStatusBar(float cx, float offY, float scale);        // DSi status bar (radios + date/time + battery) at DS y2..17, shared by the top screen and the single-screen carousel top strip
    void drawNdsArrowBtn(float x0, float y0, float wpx, float hpx, int dir,
                         float outerDS = 3.0f, float innerDS = 1.5f);  // scrollbar L/R favColor pill; per-side corner radii (DS px)
    void drawNdsPillGrad(float x0, float y0, float wpx, float hpx,
                         float radLeftDS = 3.0f, float radRightDS = 3.0f,
                         bool flat = false, float fr = 0.0f, float fg = 0.0f, float fb = 0.0f);  // 21-stop favColor pill; per-side corner radii (DS px); flat=grey-rim mode
    void ndsTouchFrame();         // DSi carousel touch: tap a tile / L-R button, drag to scroll (bottom panel)
    void ndsSubmenuTouch();       // DSi submenu list touch: tap a row to enter, tap Back to pop
    void ndsPickerTouch();        // DSi picker list touch (Time Zone / System Language): tap a row to pick
    // The handlers above (and ndsSidePanelTouch, ndsDialogTouch, ndsWizTouch, gsearchTouch) serve the
    // RG DS bottom panel, a secondary display. On the primary panel the DSi screens register zones.
    bool ndsZonesLive() const;                           // this render pass's DSi zones take touch
    bool ndsTouchStep(int depth, int dir, bool fast);    // the carousel drawn at depth, one card on
    bool ndsListTouchLevel(std::vector<Ps3Item>*& items, int*& sel);   // the settings list level shown
    bool ndsListTouchScroll(int depth, int dir, int fitRows);   // the settings list one row on (false at an end)
    void ndsListTouchJump(int depth, int scrollRow, int fitRows);   // the settings list scrolled to a row
    void ndsListTouchTap(int depth, int row);            // a settings list row tapped: pick and enter it
    void ndsSliderTouchSet(float v);                     // the DSi slider chooser set to v (snapped)
    static constexpr float kNdsDlg3BtnX[3] = {22.0f, 94.0f, 166.0f}, kNdsDlg3BtnW = 68.0f;   // three dialog buttons (DS px)
    // DSi single/dual screen handling. mNdsStackMode is the persist.gammaos.nano.ndstheme.stack
    // request: 0=auto (stack on a single-screen device, dual on a two-panel device), 1=force
    // stacked, 2=force off (carousel-only on a single screen). mNdsStack is the EFFECTIVE value
    // computed per frame from the mode + whether a live secondary panel exists, so a single-screen
    // device shows BOTH DSi screens stacked instead of dropping the top screen.
    int  mNdsStackMode = 0;
    bool mNdsStack = false;       // effective: stack both DSi screens on one panel this frame
    bool mNdsBackdropDone = false;   // renderNds drew the backdrop of both stacked halves
    bool mNdsHadSecondary = false;// latched: a secondary panel has been seen (never flips back,
                                  // so a transient glFbo=0 during the boot handoff can't briefly
                                  // toggle a dual device into single-screen stacked mode)
    // Stacked-carousel navigation (user redesign): the root carousel is the XMB CATEGORIES;
    // selecting one drills a level down (the parent carousel slides up + dims out of focus,
    // the child comes into focus below). Back walks up. Submenu levels are carousels too, not
    // the settings list. mNdsAtRoot = showing the categories; else showing a category/submenu.
    bool  mNdsAtRoot = true;               // true = the categories carousel is the focused level
    std::vector<Ps3Item> mNdsCatCards;     // the categories rendered as carousel cards (built once)
    bool  mNdsCatCardsBuilt = false;
    void  ndsBuildCatCards();              // populate mNdsCatCards from mPs3Cats
    void  ndsNavHoriz(int dir);            // cycle the focused carousel's selection
    void  ndsSettleGlide();                // a button press: a glide of the bottom panel's hit-testers ends where it is
    void  ndsNavSelect(bool allowLaunch = true);  // enter/drill the focused card; allowLaunch=false (D-pad/buttons) navigates the hierarchy but never launches a leaf (launch is touch-only)
    // Walk up one level: pop a submenu, leave a category; at the root of the home Back opens Game (backToGames).
    // key: false for the DSi's D-pad Up, which walks up too but opens nothing at the root.
    void  ndsNavBack(bool key = true);
    bool  ndsCurLevelIsList() const;       // current drill level is a settings screen -> DSi vertical list, not the carousel
    void  ndsBumperSkip(int dir);          // L1/R1 page-skip through a drilled DSi/Minima list (bumper scrolling)
    int   ndsNavDepth() const;             // 0 = root categories, 1 = a category, 2+ = submenu levels
    bool  ndsInModal() const;              // a chooser/dialog/OSK/player owns nav -> delegate to XMB handlers
    int   ndsFocusSel() const;             // current selection index of the focused carousel
    int   ndsFocusCount() const;           // number of cards in the focused carousel
    bool  minimaXmbModal(bool oskOnSecondary) const;
    bool  renderMinimaModals();            // the option panel or dialog that is up, in Minima's style; false: none
    bool  ndsPlayerActive() const;         // a media player is up -> show the XMB player, not the carousel
    bool  ndsDlgIsSidePanel() const;       // the active dialog is a chooser/slider (list) vs a confirm (buttons)
    void  ndsSaveReturnPath();             // persist the nav path (cat + stack sels) before a launch-exit
    // How long the home holds the exit after a launch is armed (mLaunchFadeStart): none, a
    // launch hands off at once in every theme.
    int   launchFadeHoldMs() const { return 0; }
    // Origin of the DSi launch effect (tile lift / ring / white wash): always 0, launches have no
    // effect, as in the other themes.
    int64_t ndsLaunchOriginMs() const { return 0; }
    // Fire service.bootanim.nano_retroarch=1 (init turns it into do_launch, which starts the
    // app). On the DRM-direct home the app cannot be seen until nano exits, so it fires at
    // select time to give the cold start a head start. On the SurfaceFlinger-composited home
    // the app's window covers nano's layer the moment it draws, which cut the launch effect
    // short, so there it is deferred to the moment the effect completes (pollInput's exit gate).
    void  armAppLaunchTrigger(const std::string& syncPkg = std::string());   // syncPkg: else launch_app
    bool  mLaunchTriggerDeferred = false;
    // A browser launch whose default browser a worker is asking Android for: the render thread
    // writes the hand-off and arms it (urlLaunchTick) once mUrlLaunchComp is set; the exit waits.
    bool  mUrlLaunchPending = false;
    std::string mUrlLaunchUrl;
    std::atomic<bool> mUrlLaunchResolved{false};
    std::mutex mUrlLaunchMutex;
    std::string mUrlLaunchComp;             // under mUrlLaunchMutex
    void  urlLaunchTick();
    void  ndsSfxPreload(int which);        // decode a DSi clip ahead of its first trigger (idle)
    void  ndsRestoreReturnPath();          // on the fresh return process, drill back to the launched card
    float mNdsCamera = 3.0f;      // carousel scroll position (slot units, fractional while sliding)
    float mNdsSettleT = -1.0f;    // select-landing squash: frames (0..3) since the frame settled (-1 = idle)
    bool  mNdsCamMoving = false;   // was the carousel camera moving last frame (to detect a fresh landing)
    // DSi carousel touch gesture state (bottom panel; reuses touchMapRaw). The web
    // drives the camera 1:1 from the finger (launcher.scrub: camera = downCam - dx/65),
    // then a 0.85/frame momentum fling on release, then snaps (main.js menuTouch*).
    bool  mNdsTouchMoved = false;
    float mNdsTouchDownX = 0.0f, mNdsTouchDownY = 0.0f;  // DS-space touch-down point
    int   mNdsDragMode = 0;       // 0 none, 1 carousel drag, 2 thumb, 3/4 L/R arrow, 5 track jump, 6 swipe, 7 back; list: 8/9 arrow, 10 groove jump
    float mNdsDragDownCam = 0.0f; // camera at drag start (carousel finger-follow anchor)
    float mNdsDragLastCam = 0.0f; // camera last move (for release velocity)
    float mNdsFlingVel = 0.0f;    // active momentum fling velocity (slot units/frame), 0 = idle
    bool  mNdsScrubbing = false;  // finger (or fling) owns the camera -> skip the nav lerp
    // Carousel scrollbar pitch (DS px per card). The DSi rail is 5 px per card, which
    // saturates the pill travel (x19..208) after 38 cards; longer lists compress the
    // pitch so the pill reaches the right end exactly on the last card.
    static float ndsPillStep(int nItems) {
        if (nItems <= 1) return 5.0f;
        const float fit = 189.0f / (float)(nItems - 1);
        return fit < 5.0f ? fit : 5.0f;
    }
    // Ticks stay at least 5 px apart: on a compressed rail only every k-th card gets one.
    static int ndsTickEvery(float step) {
        if (step >= 5.0f) return 1;
        return (int)ceilf(5.0f / step);
    }
    bool  mNdsThumbHeld = false;  // scrollbar pill grabbed -> pressed light-blue window, frame hidden
    bool  mNdsFastScroll = false; // scrollbar blank-track press -> fast ease-out glide (launcher.scrollTo)
    // DSi boot->carousel entrance cascade (launcher._introFall): icons spring-fall in,
    // staggered from the centre outward, replayed each time the DSi home appears.
    int64_t mNdsIntroStart = 0;   // uptimeMillis the entrance began (0 = done/not started)
    // DSi "4x" redrawn vector fonts (DSVec letters / DSVecNum digits): loaded as extra
    // FT faces; ensureGlyph prefers them only while mNdsFontPref is set (NDS text only).
    int  mNdsFontIdx = -1;        // mFtFaces index of dsvec.ttf (letters), -1 = not loaded
    int  mNdsNumIdx  = -1;        // mFtFaces index of dsvecnum.ttf (digits), -1 = not loaded
    int  mEsdeDefaultFace = -1;  // mFtFaces index of Akrobat (ES-DE default for no-fontPath text), -1 = UI font
    bool mNdsFontPref = false;    // when true, ensureGlyph tries the DSVec faces first
    // ES-DE theme fonts: a text element carries a fontPath (e.g. Art Book Next's Mulish); the
    // ES-DE renderer resolves it to an mFtFaces index via esdeFontFace() and passes that as the
    // preferFace to drawText/measureText so the glyph is rasterised from the theme's own typeface
    // rather than the default UI font. Loaded on demand and cached by absolute path.
    std::map<std::string, int> mEsdeFontFaces;   // absolute .ttf path -> mFtFaces index (or -1)
    int esdeFontFace(const std::string& path);   // load-on-demand, returns the face index or -1
    void esdeFreeFonts();                        // a theme is (re)loaded: the last one's faces go
    // A theme's font file, read by the thread that built the theme. false: it did not know of it. *bytes nullptr:
    // it could not read it (NanoThemeFonts.h).
    bool esdeTakeFont(const std::string& path, std::shared_ptr<const std::vector<uint8_t>>* bytes);
    void esdeForgetFonts();                      // the files may be others by the next theme
    // DSi "4x" SVG-rasterised sprites (the real firmware assets, redrawn as vectors):
    // cell_00 selection frame (transparent centre) + the white pillow tile. Loaded lazily.
    GLuint ndsLoadTex(const char* name);   // decode /data|/system nano_xmb/nds/<name>.png -> RGBA tex
    GLuint ndsLoadTexMem(const unsigned char* data, int len);   // decode an embedded PNG -> RGBA tex
    void   ensureNdsRing();                // lazy-load the 36 launch sparkle-ring frames
    // DSi boot->carousel entrance: vertical offset (DS px, from settled) of the tile at
    // screen offset `off` from centre at intro frame `f`; returns -1000 = not yet visible.
    float  ndsIntroFall(int off, float f);
    void   ndsCommitSelect(int slot);      // commit a scrub/fling landing as the selection
    // DSi System Settings submenu list (settings.js): a dark scanline screen with glossy
    // grey/blue button rows. Used for the nano XMB submenu levels (mPs3Stack non-empty).
    void   renderNdsSubmenu(float rx, float ry, float rw, float rh);
    // DSi-styled modal overlays for the stacked-carousel nav (user redesign): the option
    // menu + list/slider choosers render as the DSi System Settings glossy list (side panel),
    // and confirm dialogs (System Update, exit settings) render as the DSi message box.
    void   renderNdsSidePanel(float rx, float ry, float rw, float rh);  // choosers / option menu -> settings list
    void   renderNdsDialog(float rx, float ry, float rw, float rh);     // Yes/No confirm -> DSi message box
    // DSi-styled full-screen picker list (System Language / Time Zone): the dense scrollable
    // glossy-button list from the web Country/Language screens, replacing the XMB language list
    // and 3D globe when the DSi theme is active so those selectors match the rest of the menu.
    void   renderNdsPickerList(float rx, float ry, float rw, float rh, const char* title,
                               const std::vector<std::string>& labels, int sel);
    void   ndsSidePanelTouch();            // tap/scroll the DSi side-panel list
    void   ndsDialogTouch();               // tap the DSi dialog buttons
    void   drawNdsGlossyBtn(float x, float y, float w, float h, float r, bool sel);
    // Look up a colour-chooser swatch's RGB by index (the kPs3ColorOpts table is file-local to
    // NanoMenuPS3Menu.cpp; this lets the DSi/Minima renderers draw real colour swatches too).
    bool   ps3SwatchColor(int ci, float& r, float& g, float& b) const;
    // DSi scrolling-list scrollbar (settings.js _drawCountryBottom / _scrollArrowVec): a recessed
    // groove with a glossy favColor-blue up/down arrow button at each end and a glossy blue thumb
    // with a white grip. cx/offY/scale reconstruct the caller's DS->device mapping; trackTopDS..
    // trackBotDS is the full bar span in DS-y; thumbFrac = visible fraction, scrollFrac = 0..1 pos.
    // With step (one scroll row, false at an end) and jumpTo (a scroll row of 0..positions-1), its
    // arrows, thumb and groove take touch.
    void   drawNdsListScrollbar(float cx, float offY, float scale,
                               float trackTopDS, float trackBotDS, float thumbFrac, float scrollFrac,
                               int positions = 0, std::function<bool(int)> step = nullptr,
                               std::function<void(int)> jumpTo = nullptr);
    float  mNdsSubScroll = 0.0f;  // submenu list scroll offset (rows), smoothed toward the selection
    // DSi enter/back screen transition (settings.js press/fadeOut/hold/fadeIn): the new screen
    // fades in from black on every submenu enter or Back, masking the instant stack switch.
    int    mNdsPrevStackDepth = -1;
    int64_t mNdsSubTransStart = 0; // uptimeMillis the current enter/back transition began (0 = none)
    int    mNdsTransDir = 0;       // +1 = drilled down (cards fall in from top), -1 = backed up (rise from bottom)
    int    mNdsSubDownSel = 0;     // submenu selection at touch-down (vertical drag-scroll anchor)
    // DSi list momentum scroll + draggable scrollbar (web launcher.js scrub/fling model, 1:1): the
    // finger scrubs mNdsSubScroll directly, release flings it with a 0.85/frame decay, the scrollbar
    // thumb tracks the finger 1:1, and the selection is the row at the vertical centre of the band.
    float  mNdsListScrubDown = 0.0f; // mNdsSubScroll at touch-down (pixel-scroll drag anchor)
    float  mNdsListFlingVel = 0.0f;  // fling velocity (rows/frame), decays at 0.85 per frame; 0 = idle
    bool   mNdsListScrub = false;    // finger owns mNdsSubScroll (active content drag)
    bool   mNdsListThumb = false;    // scrollbar thumb grabbed (1:1 follow, no fling)
    GLuint mNdsFrameTex = 0;      // cell_00_blue frame sprite (blue border + START platform)
    // Accent-following copy of the selection frame: the blue sprite hue-rotated (value-preserving)
    // toward the Colour accent so it keeps its gloss/shadows instead of the old flat multiply that
    // crushed the shadows to black. Base pixels kept in memory for cheap re-tint on accent change.
    std::vector<uint8_t> mNdsFrameBasePx;   // decoded RGBA of nds_frame (original blue), cached once
    int    mNdsFrameBaseW = 0, mNdsFrameBaseH = 0;
    GLuint mNdsFrameTexAccent = 0;          // uploaded hue-rotated frame; 0 = not built
    int    mNdsFrameAccentIdx = -999;       // Colour idx mNdsFrameTexAccent was built for (-999 = none)
    float  mNdsFrameBaseHue = -1.0f;        // measured dominant hue of the base frame sprite (deg; -1 = unknown)
    GLuint mNdsTileTex  = 0;      // tile_white pillow sprite
    GLuint mNdsPhotoTex = 0;      // photo_U panel (grey/white bevel frame + mint field), top screen
    GLuint mNdsBattTex  = 0;      // spr_batt_full sprite (unknown-level fallback; the live battery is procedural + proportional)
    // Status-bar glyph textures: crisp framework SystemUI vector icons (rasterised to mono-white
    // PNGs) tinted per state, replacing the old hand-drawn procedural speaker/wifi/bt/note.
    GLuint mNdsSbSpeaker = 0, mNdsSbSpeakerMute = 0, mNdsSbWifi = 0, mNdsSbBt = 0, mNdsSbNote = 0;
    bool   mNdsSbIconsLoaded = false;
    // DSi top-screen game preview (#66): the focused ROM's scraped fanart, decoded async
    // into its own slot (SA_NDS_FAN) so it can cross-fade with the boxart in the mint panel.
    GLuint mNdsFanTex = 0; int mNdsFanW = 0, mNdsFanH = 0;
    std::string mNdsFanPath;      // fanart path currently loaded into mNdsFanTex ("" = none)
    std::string mNdsPreviewRom;   // ROM path the preview art is currently focused on
    float mNdsPreviewT0 = -1.0f;  // mEffectTime the current preview began (drives the box<->fan cross-fade)
    std::string mNdsPrevPreviewRom;  // outgoing game held for the game-to-game preview dissolve
    float mNdsGameXfadeStart = -1.0f; // mEffectTime the game->game preview transition began (-1 = settled)
    // web _displaySelected(): the name box (bottom) and the top-screen mint panel HARD-SWAP
    // the shown selection - the outgoing title stays crisp until the incoming card is 42/58
    // (~72%) of the way centred, then flips. Item->item never cross-fades (launcher.js only
    // dissolves populated<->empty). mNdsSlideFrom is the slot the current slide left;
    // mNdsDispSel is the slot currently shown, published by renderNdsCarousel and read by
    // renderNdsTop so both screens agree.
    int mNdsSlideFrom = -1;
    int mNdsDispSel = 0;
    GLuint mNdsRingTex[36] = {0}; // launcher_d cell_53..88 sparkle-ring frames (launch effect)
    bool   mNdsRingLoaded = false;// one-shot lazy load guard for the 36 ring frames
    bool   mNdsTexLoaded = false; // one-shot load guard
    bool mPs3MenuBuilt = false;
    float mPs3UiScale = 1.0f;     // persist.gammaos.nano.ps3xmb.uiscale (menu zoom)
    float mUserFontScale = 1.0f;  // user Font Size (persist.gammaos.nano.fontscale mirror of System font_scale)
    void  refreshUserFontScale(); // cheap per-frame prop read -> ps3::gFontScale (all themes)
    // ES-DE home on a cold boot: the first frames are drawn black so the theme art still
    // decoding (esdeArtTex's per-frame budget) is never seen, then the home shows at once.
    // Boot screen (NanoBootScreen.cpp): the logo and what the device is doing, until the home can draw.
    bool    mBootScreenActive = false;
    int     mBootScreenFrames = 0, mBootScreenReadyFrames = 0;
    int64_t mBootScreenStartMs = 0;
    GLuint  mBootScreenBaseTex = 0, mBootScreenStatusTex = 0;
    int     mBootScreenStatusRect[4] = {0, 0, 0, 0};
    std::string mBootScreenStatus;
    struct BootLender;
    bool    mBootScreenUnfinished = false;   // a letter of the status is not here yet
    uint32_t mBootScreenFontNews = 0;      // mFontNews when it was last drawn
    bool    mBootScreenHolding = false;   // this frame it only waits for the startup sound: no home under it
    void bootScreenArm();
    void bootScreenFrameStart();
    bool bootScreenDefersHome() const;
    std::string bootScreenStatus() const;
    void bootScreenClose();
    void renderBootScreen();
    void bootSoundStart();        // NanoMenuPS3Boot.cpp: the ES-DE startup sound, made ready during boot
    int  bootSoundState() const;  // 0 getting ready, 1 ready, 2 none
    void bootSoundPlay();
    void bootSoundDrop();         // not played: the stream, if open, is closed
    // XMB chrome reveal multipliers (1 = fully shown): the in-game overlay entrance, the
    // standalone slide clock and the music player cross-fade scale these.
    float  mPs3ChromeLabelReveal = 1.0f; // category-label fade-in
    float  mPs3ChromeIconReveal = 1.0f;  // category-icon / item / clock pop-in
    // ---- PS3 Settings dialogs + Theme Settings (NanoMenuPS3Menu.cpp) ----
    // action='dialog' DATA leaves open either a side-panel chooser (Theme
    // Settings: Theme/Colour/Background/Font/Day-Night) or a fullscreen message
    // dialog (System Update, System Information, Format Utility, ...).
    NanoRelaxed<bool> mPs3DlgActive{false};   // with mPs3DlgBtRows: the network poll reads them too
    bool   mPs3DlgKeepOpen = false; // set by an accept handler that reconfigured the dialog in place (uninstall progress); closePs3Dialog then leaves it up
    int    mPs3DlgKind = 0;        // 0 = fullscreen message/chooser, 1 = side-panel theme chooser
    int    mPs3DlgThemeKey = 0;    // 0 none, 1 theme, 2 colour, 3 background, 4 font, 5 day/night
    std::string mPs3DlgTitle;
    std::string mPs3DlgBody;
    std::vector<std::string> mPs3DlgOptions;
    std::vector<int> mPs3DlgSwatch;   // COLOR_OPTIONS index per option for the Colour chooser, else -1
    int    mPs3DlgSel = 0;
    int    mPs3DlgOrigSel = 0;     // value at open, for revert on cancel
    float  mPs3DlgAnim = 0.0f;     // open slide/fade 0->1
    bool   mPs3DlgClosing = false; // side-panel dismiss fade-out in flight (kind 1)
    float  mPs3DlgCloseAnim = 0.0f;// close fade alpha 1->0 (reverse of mPs3DlgAnim)
    bool   mPs3DlgBlurValid = false;
    const Ps3SettingBinding* mPs3DlgBinding = nullptr;  // active settings-bound chooser (else null)
    std::unordered_map<std::string, std::string> mPs3BindCache;  // cached bound values by leaf label
    // Side-panel numeric slider (mPs3DlgKind==1, mPs3DlgThemeKey==0). For bound
    // settings whose options string is "slider:min:max:step[:scale]" (too many
    // values for a list - LED brightness, dB gains, float macro params). Left/Right
    // adjust by step; X commits the formatted value via writeSettingValue, O cancels.
    bool   mPs3DlgSlider = false;
    float  mPs3DlgSldMin  = 0.0f;
    float  mPs3DlgSldMax  = 1.0f;
    float  mPs3DlgSldStep = 1.0f;
    float  mPs3DlgSldVal  = 0.0f;
    int    mPs3DlgSldScale = 0;    // decimal places (0 = integer)

    // ---- GammaOS "System Update" (OTA) flow (NanoMenuOta.cpp) -----------------
    // nano owns the online check + download, drawn through the existing themed dialog
    // chrome (renderPs3Dialog for XMB, renderNdsDialog for DSi) via a dynamic dialog +
    // in-place reconfigure, then hands off to the gammaos-ota native flasher which draws
    // the themed flashing screens (it reads sys.gammaos.ota.theme). Because gammaos-ota
    // stops the framework and writes partitions, nano must release the DRM display first;
    // the handoff sets the OTA props + sys.gammaos.nano.start_ota=1 then _exit(0) (process
    // teardown releases DRM master; an init rule starts gammaos-ota once nano is stopped).
    bool        mOtaFlowActive = false;
    int         mOtaStage = 0;              // OtaStage constants (defined in NanoMenuOta.cpp)
    std::mutex  mOtaMutex;                  // guards the result fields + mOtaGen below
    uint32_t    mOtaGen = 0;                // worker generation, bumped on every spawn/cancel so a
                                            // stale worker (cancel + re-enter) publishes nothing
    bool        mOtaWorkerDone = false;     // guarded by mOtaMutex
    bool        mOtaWorkerOk = false;       // guarded by mOtaMutex
    bool        mOtaAvail = false;          // guarded by mOtaMutex
    std::string mOtaVersion, mOtaUrl, mOtaFilename, mOtaCurrentVer, mOtaError;  // guarded by mOtaMutex
    uint64_t    mOtaSize = 0;               // guarded by mOtaMutex
    std::atomic<int>  mOtaProgress{0};      // advisory 0..100 download progress (lock-free UI read)
    // In-nano storage-media browser: nano scans + lists + confirms the OTA package ITSELF
    // (owning the DRM panel), handing off to the flasher ONLY at Install. The *.zip list
    // reuses the chooser dialog chrome (mPs3Dlg*); mOtaBrowseFiles[mPs3DlgSel] = the current
    // selection. mOtaBrowseFiles is published by the scan worker under mOtaMutex.
    struct OtaFileEntry { std::string path; std::string label; uint64_t size; };
    std::vector<OtaFileEntry> mOtaBrowseFiles;   // discovered *.zip (guarded by mOtaMutex on publish)
    std::string mOtaSelectedZip;                 // chosen package path, handed off at Install
    std::string mOtaPeekVersion, mOtaPeekParts;  // manifest peek result (guarded by mOtaMutex)
    void startOtaFlow(bool internet);       // entry from the "System Update" method chooser accept
    void otaFlowTick();                     // per-frame: consume worker results + live download %
    bool otaDialogAccept();                 // from ps3XmbSelect when mOtaFlowActive; true = handled
    void otaEndFlow();                      // dismiss + invalidate any in-flight worker
    void otaSetDialog(const char* title, const std::string& body,
                      const std::vector<std::string>& opts, int type, int defSel);
    void otaStartFlash(const char* pkg, bool withoutWayBack = false);    // start the flasher pre-staging + show "Preparing" in nano
    bool otaInBrowse() const;               // true while the OTA package browser (list) is up (DSi list-style)
    bool otaInProgress() const;             // true on a non-interactive OTA progress screen (checking/downloading/reading/preparing) - suppress confirm buttons + footer hints
    bool otaInBrowseConfirm() const;        // true on the storage-media "Install this package?" confirm
    bool otaCopying() const;                // copying a storage-media package to the private folder
    void otaCancelCopy();                   // stop that copy (ends the flow); no-op otherwise
    void otaSleepGuardTick();
    void otaResultNoticeTick();             // per-frame: after a restart into an update, say once how it went
    int64_t     mOtaResultPollMs = 0;       // render thread only: the last look at the update's result
    int         mOtaResultPolls = 0;        // looks that found none (it stops looking after kOtaResultPolls)
    bool        mOtaResultDone = false;     // shown, or stopped looking
    void boardStopTick();                   // per-frame: a card on the wrong device says so, then powers off
    std::string mBoardStopModel;            // the device the card is for when this one must not run it ("" runs)
    int64_t     mBoardStopOffAtMs = 0;      // render thread only: when the power-off starts (0: not shown yet)
    void otaScreenOffTick();                // screen off during an update: wake it again               // per-frame: hold the nano_ota wakelock while otaInProgress()
    bool        mOtaWakeLockHeld = false;   // render thread only
    void otaBrowseInit();                   // scan storage + show the themed *.zip chooser dialog
    void otaBrowseShowList();               // (re)show the cached file list as a chooser dialog
    void otaBrowseSelect();                 // A on a file: peek its manifest off-thread
    void otaBrowseConfirm();                // show the themed Install/Cancel confirm dialog
    void scanOtaZips(std::vector<OtaFileEntry>& out) const;   // worker-thread safe (touches only out)
    bool peekOtaManifest(const std::string& zip, std::string& ver,
                         std::string& parts) const;           // worker-thread safe

    // ---- Home XMB option menu (Triangle / X) ----------------------------------
    // The web optMenu context "sidebar": pressing Triangle on a focused item opens
    // a small list of real per-item actions (Start, Play, Information). A separate
    // modal from the theme chooser so an action like Information can open a dialog
    // without colliding with its own state.
    bool   mPs3OptActive = false;
    bool   mPs3OptClosing = false;
    float  mPs3OptAnim = 0.0f;
    float  mPs3OptCloseAnim = 0.0f;
    bool   mPs3OptBlurValid = false;
    float  mPs3OptBlurT = 0.0f;
    std::vector<std::string> mPs3OptLabels;   // row labels
    std::vector<std::string> mPs3OptActs;     // parallel action ids
    std::vector<char>        mPs3OptStart;    // parallel: 1 = draw a START pill
    int    mPs3OptSel = 0;
    // Option side-panel marquee: the focused row's label horizontally scrolls (loop with a gap)
    // when it is too long for the panel's text column, instead of truncating at the screen edge.
    float   mPs3OptMarquee = 0.0f;       // current scroll offset (device px)
    int     mPs3OptMarqueeSel = -1;      // the row the offset belongs to (reset on selection change)
    int64_t mPs3OptMarqueeStart = 0;     // uptimeMillis when the current row got focus (read pause)
    // Snapshot of the item the menu was opened on. The lists may change under it: xmbOptFollow, at each
    // action, finds a media item's place (CtxA) again by its path or name.
    int    mPs3OptCtxKind = 0;
    int    mPs3OptCtxA = 0, mPs3OptCtxB = 0;
    std::string mPs3OptCtxLabel, mPs3OptCtxPayload, mPs3OptCtxDesc;
    std::vector<Ps3Item> mPs3OptCtxList;
    int    mPs3OptCtxSel = 0;
    int    mPs3OptCtxPlaylist = -1;   // >=0 when the option menu opened over a playlist's contents (music/video/photo)
    // Nested side-panel submenu (web optMenu.subOpen/subRows): a parent row can
    // carry a list of sub-rows. Opening it slides the main column left and shows the
    // submenu in the right slot, the selected sub-row aligned to the parent. Single
    // level only. The vectors are populated only while the menu is open (no idle cost).
    struct Ps3OptSub {
        std::string label;
        int kind = 0;      // 0 = sort, 1 = group content, 2 = slideshow style, 3 = per-app orientation, 4 = dual-stack, 5 = run-on-primary-screen, 6 = keep-alive-in-background
        int field = 0;     // sort: 0 = film date, 1 = import date, 2 = name
        int dir = 1;       // sort: 0 = desc, 1 = asc
        int groupIdx = 0;  // group-content mode index
        int sstyle = 0;    // slideshow style 0..4
        std::string orient; // per-app orientation value ("" = default/none, else landscape/portrait/rev_*)
        bool dsEnable = false; // dual-stack toggle: true = add the package to the whitelist, false = remove
        bool psEnable = false; // run-on-primary-screen toggle: true = add to persist.gammaos.nano.primary_pkgs
        bool bgEnable = false; // keep-alive-in-background toggle: true = add to persist.gammaos.nano.background_pkgs
    };
    std::vector<char> mPs3OptSep;                       // parallel: 1 = separator row (skipped in nav)
    std::vector<char> mPs3OptHasSub;                    // parallel: 1 = row opens a submenu
    std::vector<int>  mPs3OptSubDef;                    // parallel: default sub-selection
    std::vector<std::vector<Ps3OptSub>> mPs3OptSubRows; // parallel: each row's submenu rows
    bool   mPs3OptSubOpen = false;
    int    mPs3OptSubSel = 0;
    void   openXmbOpt();          // build context rows + open (no-op if nothing useful)
    void   closeXmbOpt();
    int    xmbOptDefaultSel();    // first per-item action after the list-group separator
    void   xmbOptMove(int dir);
    void   xmbOptEnter();         // activate the highlighted row
    void   xmbOptOpenSub();       // open the focused row's submenu (Right / Cross)
    void   xmbOptCloseSub();      // close the open submenu back to the parent list (Left / Circle)
    void   xmbOptApplySub(const Ps3OptSub& sr);   // apply a chosen submenu row
    void   xmbOptAction(const std::string& act);
    void   xmbOptFollow();       // the menu's song, photo, video, album or folder: where it is in its list now
    void   mediaRowsFollow(int kind);   // songs or videos left the library: the open lists and menu follow
    void   renderXmbOpt();
    // GammaEQ audio preview: a looping PCM clip played through a nanoplat::Audio stream (AAudio on
    // the firmware; CU-MENU-A-7) so the equalizer
    // is audible while adjusting it (the FastMixer EQs the speaker mix). mEqPrevPcm
    // is interleaved int16 at mEqPrevRate/mEqPrevChans; the callback owns mEqPrevPos.
    // mEqPreviewWanted is the user's intent; mEqPreviewOn is the actual play state.
    // The stream is opened on a detached worker so a not-yet-ready audio HAL never
    // blocks the UI/boot; eqPreviewTick() retries until the HAL is available.
    std::atomic<bool> mEqPreviewOn{false};
    std::atomic<bool> mEqPreviewWanted{false};
    std::atomic<bool> mEqPrevOpening{false};
    std::atomic<bool> mEqPrevPcmReady{false};    // the clip is loaded into mEqPrevPcm
    std::atomic<bool> mEqPrevLoadStarted{false}; // a background PCM load is in flight/done
    std::mutex mEqPrevMutex;           // guards mEqPrevStream commit / teardown
    float  mEqPrevRetryT = 0.0f;       // mEffectTime of the last open attempt
    void*  mEqPrevStream = nullptr;    // nanoplat::AudioStream* (owned; stopEqPreview deletes it)
    std::vector<int16_t> mEqPrevPcm;
    volatile size_t mEqPrevPos = 0;
    int    mEqPrevRate  = 48000;
    int    mEqPrevChans = 2;
    int    mEqGammaEqDepth = -1;   // mPs3Stack depth of the GammaEQ submenu (-1 = not in it)
    void   startEqPreview();       // user toggled on (non-blocking)
    void   stopEqPreview();        // user toggled off / left the page / teardown
    void   tryStartEqPreviewAsync();
    void   eqPreviewOpenWorker();
    void   eqPreviewTick();        // per-frame retry while wanted but not playing
    void   ensureEqPcmAsync();     // background-load the clip (once)
    void   warmEqPreview();        // preload the clip when entering GammaEQ (no playback)
    void   freeEqPcm();            // release the 25MB clip when leaving GammaEQ
public:
    static const char* esdeDefaultFontPath();   // Akrobat: ES-DE's texts without a <fontPath>
    int32_t eqFillAudio(void* audioData, int32_t numFrames);   // the preview stream's Fill (the audio thread)
private:
    // Render-thread watchdog: render() bumps mRenderHeartbeat every frame; a
    // background thread aborts (-> debuggerd tombstone with every thread's stack,
    // then init restarts us) if it stops advancing for ~8s. Turns a silent hang
    // into a diagnosable stack + an auto-recovery instead of a frozen device.
    std::atomic<uint64_t> mRenderHeartbeat{0};
    bool   mWatchdogStarted = false;
    // True while enterDrmSleep() intentionally parks the render thread (screen off /
    // system suspend). The render loop stops bumping the heartbeat then, so the
    // watchdog must skip its stall check or it would abort the whole process (which
    // also kills background music) on every power-button sleep.
    std::atomic<bool> mInDrmSleep{false};
    // The Android Screen Timeout (Settings.System screen_off_timeout) on the menu
    // (NanoIdlePolicy.h). PowerManagerService runs it for the resident overlay, with the
    // framework's dim; Nano only tells it when it is busy (sys.gammaos.nano.screen_hold /
    // .overlay.screen_hold). Nano times it itself, with the same dim, for a home, through
    // SurfaceFlinger or DRM (sys.gammaos.nano.own_timeout: PowerManagerService pins the panel
    // there, since it sees none of the home's d-pad, stick or touch motion), the boot intro and
    // its disclaimer included. Cached value in ms, -1 = Never, -2 = not read yet.
    std::atomic<int64_t> mIdleSleepTimeoutMs{-2};
    // Developer Options (parity-13): Stay Awake While Charging, refreshed by idleSleepTick's 15 s
    // worker where the home owns the timer; Show Touches and Pointer Location, read where Nano
    // draws them (touchVizSettingsTick, once a second, parked too). A row's write sets them at once
    // (noteDeveloperOptionWrite). Outside power is cached for a second (a sysfs read).
    std::atomic<bool>    mStayAwakeSetting{false};
    std::atomic<bool>    mShowTouches{false};
    std::atomic<bool>    mPointerLocation{false};
    bool                 mExternalPowerCached = false;
    int64_t              mExternalPowerReadMs = 0;
    void noteDeveloperOptionWrite(const std::string& key, const std::string& val);
    std::atomic<bool>    mIdleSleepReading{false};
    int64_t              mIdleSleepReadMs = 0;      // uptime of the last cache refresh
    bool                 mIdleDimmed = false;       // Nano's own timer dimmed the backlight
    int8_t               mScreenHoldPublished = -1; // screen_hold as last set (-1: not yet)
    int8_t               mOwnTimeoutPublished = -1; // own_timeout as last set (-1: not yet; the home only)
    void idleSleepTick();                           // NanoMenuInput.cpp; render thread, after pollInput()
    void idleDim();                                 // the dim before Nano's own sleep
    void idleUndim();                               // the user's level again (no-op if not dimmed)
    void publishScreenHold(bool hold);              // this instance's screen_hold, on a change
    void publishOwnTimeout(bool own);               // the home's own_timeout, on a change
    // Async video open (no UI freeze on warmup). The blocking open work (extractor build,
    // codec create/configure/start, NanoHls network) runs on mVidOpenThread OFF the render
    // thread; the render thread shows a cancelable spinner and adopts the decoder once the
    // worker signals done (acquire/release handoff). The render thread is watchdog-protected
    // throughout an open (it spins the spinner); only a blocking TEARDOWN join of a wedged
    // worker (sleep/occlusion) is watchdog-exempt, via mVidTeardownExempt below.
    std::atomic<bool> mVidOpenInProgress{false};  // an open worker is live, decoder not yet adopted
    std::atomic<bool> mVidOpenDone{false};        // worker sets LAST (release); render reads (acquire)
    std::atomic<bool> mVidOpenOk{false};          // worker result (stored before mVidOpenDone)
    std::atomic<bool> mVidTeardownExempt{false};  // scoped watchdog exemption around a blocking teardown join
    std::thread mVidOpenThread;                    // per-open worker (never move-assigned while joinable)
    float  mVidOpenStartT = 0.0f;                  // mEffectTime at open begin (spinner delay)
    float  mVidOpenLimitT = 0.0f;                 // the 30s deadline counts from here
    std::atomic<bool> mVidOpenReading{false};     // the worker reads an .avi's chunks: no deadline meanwhile
    std::atomic<bool> mVidOpenCancelReq{false};   // Back/sleep/occlusion/deadline asked to cancel
    bool   mVidStepActive = false;                // a next/prev/auto-advance step-retry chain is running
    int    mVidStepDir = 0;                        // its direction
    int    mVidStepTries = 0;                      // candidates left to try
    struct VidPending { bool isStream = false; std::string file; std::string url; int w = 0, h = 0;
                        int resumeChoice = -1; double resumeSec = 0.0; int vidIdx = 0; };
    VidPending mVidPending;                         // params captured at vidBeginOpen, applied on adopt
    std::string mVidSoloTitle;                      // title of a single file played outside the library (a game's video)
    void   vidBeginOpen(const VidPending& p);       // render: GL alloc + spawn the open worker
    bool   vidOpenTitleRun();                       // worker: blocking title open (reads mVidPending)
    bool   vidOpenStreamRun();                      // worker: blocking IPTV stream open
    void   vidAdoptOpen();                          // render: adopt a finished+joined successful open
    void   vidAbortOpen(const char* banner);        // render: tear down a failed/canceled open (then fade to XMB)
    void   vidStepRetryNext();                      // render: advance to the next step candidate (after prior joined)
    void   startRenderWatchdog();
    // Fullscreen dialog page (mPs3DlgKind==0). Mirrors web DIALOG_TEMPLATES +
    // drawDialog: a body type, an optional vector illustration, a notice line and
    // the source item's header icon.
    int    mPs3DlgType = 0;        // 0 info, 1 chooser, 2 chooser_illust, 3 confirm
    // Rich ROM Information page (a type-0 dialog variant): scraped cover + faint
    // fanart + metadata rows, with file path/size/core fallback when not scraped.
    bool   mPs3DlgRomInfo = false;
    std::string mPs3RomInfoSyn, mPs3RomInfoGenre, mPs3RomInfoPlayers, mPs3RomInfoRating;
    std::string mPs3RomInfoDate, mPs3RomInfoDev, mPs3RomInfoPub;     // scraped metadata
    std::string mPs3RomInfoFileName, mPs3RomInfoDir, mPs3RomInfoSize, mPs3RomInfoCore, mPs3RomInfoSystem;
    bool   mPs3RomInfoCoreIsApp = false;   // true = standalone app (label "App"), false = libretro core ("Core")
    int    mPs3RomInfoScroll = 0;  // first visible wrapped description line (Up/Down scroll)
    // DSi theme: a game Information page (scraped OR unscraped file-facts) is open. Routed to the
    // top-screen mint canvas on a dual-screen device (like the PS3 XMB) with L/R pagination.
    bool   mPs3DlgGameInfo = false;
    // The User Guide (Settings > User Guide): reuses the game-info page plumbing so DSi/Minima get
    // their paged full-screen renderers, but it is NOT a game - it has no cover/fanart/metadata and
    // wants a plain, full-width, readable text layout that SPANS BOTH DS screens (top = the first
    // half of a "spread", bottom = the continuation), instead of an empty mint canvas up top and a
    // cramped narrow body below. renderNdsInfoPage / renderMinimaInfoPage branch on this.
    bool   mPs3DlgHelp = false;
    int    mNdsInfoPage = 0;               // current description page (L/R paginate)
    int    mNdsInfoPageCount = 1;          // total pages (computed each render; 1 -> hide L/R)
    void   renderNdsInfoPage(float rx, float ry, float rw, float rh, int part);  // 0=full(single) 1=top(cover+meta) 2=bottom(description)
    void   ndsInfoPage(int dir);           // L/R: turn the info page (clamped)
    bool   ndsGameInfoActive() const { return mPs3DlgGameInfo && (mPs3DlgActive || mPs3DlgClosing); }
    // A kind-0 info dialog (single OK, no Yes/No, not a side-panel chooser) whose body overflows
    // one panel and therefore paginates with L/R (System Information, music tags, ...).
    bool   ndsDlgInfoPaged() const { return (mPs3DlgActive || mPs3DlgClosing) && !mPs3DlgGameInfo
                                          && !ndsDlgIsSidePanel() && (int)mPs3DlgOptions.size() <= 1
                                          && mNdsInfoPageCount > 1; }
    // L/R turn the pages of the dialog that is up. The ES-DE search still shows its own in the XMB's style.
    bool   dlgTurnsPages() const { return mPs3Xmb && !lookIsXmb() && !(mEsdeTheme && mGSearchActive)
                                       && (ndsGameInfoActive() || ndsDlgInfoPaged()); }
    // App Information page (kind-0 dialog, filled asynchronously): "info" on an app sets
    // sys.gammaos.nano.appinfo_req=<pkg>#<n>, the framework writes the details file and
    // bumps sys.gammaos.nano.appinfo_gen, and we swap the "Loading..." body for it.
    bool        mPs3DlgAppInfo        = false;
    bool        mPs3DlgAppInfoPending = false;
    // Dual-SCREEN detect prompt (kind-0 confirm dialog): true while the "run on primary screen?"
    // offer is up; the target package is kept so closePs3Dialog can act on the chosen option.
    bool        mPs3DlgDualScreen     = false;
    std::string mPs3DlgDualScreenPkg;      // package the dual-screen prompt acts on
    std::string mDualScreenPromptedPkg;    // last pkg we opened the prompt for this session (de-dupe)
    std::string mPs3AppInfoNonce;         // "<pkg>#<n>" we asked for; must match the file's req| line
    int         mPs3AppInfoScroll     = 0;
    int         mPs3AppInfoWaitFrames = 0;
    std::string mPs3AppInfoPkg;            // package the open App Information level acts on
    // Parsed App Information (filled by parseAppInfo from the framework's tagged file); the
    // Information page and the Storage / Permissions submenus all build from these.
    struct AppPerm { std::string perm, label; bool granted; };
    bool                     mAppInfoLoaded = false;
    std::vector<std::string> mAppInfoFacts;              // "Label    value" display rows
    std::string              mAppInfoCacheSz, mAppInfoDataSz;
    std::vector<AppPerm>     mAppInfoPerms;
    bool readNanoAppInfo(const std::string& nonce, std::string& bodyOut);
    void parseAppInfo(const std::string& body);          // tagged file -> the members above
    void buildAppInfoLevel(Ps3Level& out);               // facts + Storage + Permissions rows
    void buildAppStorageLevel(Ps3Level& out);            // Clear Cache / Clear Data
    void buildAppPermsLevel(Ps3Level& out);              // per-permission grant/deny toggles
    void appInfoTick();                    // per-frame: async-refresh the App Information levels
    // Auto-scroll: glide the Applications cursor to a freshly installed app "as if the nav
    // button were held", reusing the accelerating nav cadence + the item ease.
    int     mPs3AutoScrollTarget = -1;     // >=0: step the cursor toward this row
    int64_t mPs3AutoScrollLastMs = 0;
    int     mPs3AutoScrollCount  = 0;
    void tickAutoScroll();
    // Set while an L1/R1 page-skip steps the cursor many rows at once: ps3NavSound()
    // no-ops so the burst does not fire (and additively stack) a cursor cue per step;
    // one cue is emitted for the whole jump. See ps3XmbBumperSkip.
    bool    mSuppressNavSfx = false;
    GLuint mPs3DlgFanTex = 0;       // fanart texture for the info page (freed on dialog close)
    int    mPs3DlgFanW = 0, mPs3DlgFanH = 0;
    GLuint mPs3DlgBoxTex = 0;       // cover texture for the info page (freed on dialog close)
    int    mPs3DlgBoxW = 0, mPs3DlgBoxH = 0;
    std::string mPs3DlgPendingFan, mPs3DlgPendingBox;  // async-decode target paths (drain routes results here)
    int    mPs3DlgIllust = 0;      // 0 none,1 hdmi_cable,2 av_multi,3 hdd_warning,4 globe,5 controller,6 bd_remote
    std::string mPs3DlgNotice;     // chooser_illust bottom notice line
    unsigned int mPs3DlgIconTex = 0;   // header item icon (flat fallback)
    unsigned int mPs3DlgIconNmap = 0;  // header item icon (glass normal map)
    float  mPs3DlgIconR = 1.0f, mPs3DlgIconG = 1.0f, mPs3DlgIconB = 1.0f;
    // Live Theme Settings selection indices (mirror the web themeIdx/colorIdx/
    // bgIdx/fontIdx/daynightIdx). They reflect the CURRENT applied-or-previewing
    // value so the menu rows show the selection inline (resolvePs3ItemValue),
    // exactly like the web resolveItemValue. Loaded from props at init.
    int    mPs3ThemeIdx = 0;
    int    mPs3ColorIdx = 0;   // 0..kPs3ColorCount-1 = preset; kPs3ColorCount = the "Custom..." accent (mPs3ColorCustomHex)
    std::string mPs3ColorCustomHex;   // "#RRGGBB" of the custom theme accent (persist.gammaos.nano.ps3xmb.color_custom)
    int    mPs3BgIdx = 0;
    int    mPs3FontIdx = 0;
    int    mPs3DayNightIdx = 5;   // default: Night (kPs3DayNightOpts index 5)
    // --- Custom wallpapers (user image/video behind the XMB + DSi menus) -----------------------------
    // A user-chosen still or video fills the home background per screen; the XMB wave defaults off when a
    // wallpaper is set. Textures are decoded once on load (photoDecodeTex) and drawn cover-fit by
    // drawWallpaperFill(); wallpaperActive(panel) gates the draw. Per-screen: 0 = primary/top, 1 = bottom
    // secondary (RG DS). All members declared up front so later stages need no NanoMenu.h recompile.
    GLuint mWpTexTop = 0, mWpTexBottom = 0;      // decoded still-image textures (0 = none)
    int    mWpTopW = 0, mWpTopH = 0, mWpBottomW = 0, mWpBottomH = 0;   // source px (for cover-fit)
    std::string mWpPathTop, mWpPathBottom;       // XMB wallpaper file paths (empty = use the wave)
    std::string mWpPathDsiTop, mWpPathDsiBottom; // DSi wallpaper file paths (empty = the two-tone field)
    bool   mXmbWave = true;                       // XMB wave visible (default derived: off when a wallpaper is set)
    bool   mXmbWaveExplicit = false;              // the user set the wave toggle explicitly (honour it verbatim)
    int    mRenderingPanel = 0;                   // which panel the current render pass targets (0 top, 1 bottom)
    std::string mWpVideoRefused;   // video wallpaper path refused this session (too large, or its decoder failed): never re-opened
    NanoVideo* mWpVideoTop = nullptr;             // the single video-wallpaper decoder (top/primary panel, v1)
    NanoVideo* mWpVideoBottom = nullptr;          // reserved (single HW decoder -> only the top plays video in v1)
    bool   mWpTopIsVideo = false;                 // the top wallpaper path is a video (play it instead of a still)
    std::string mWpVideoPath;                     // the video file currently loaded as the wallpaper
    std::thread mWpVideoThread;                   // async open worker (openAsyncRun off the render thread)
    std::atomic<bool> mWpVideoOpenDone{false};    // worker finished (release); render thread reads (acquire)
    std::atomic<bool> mWpVideoOpenOk{false};      // worker result (stored before mWpVideoOpenDone)
    bool   mWpVideoAdopted = false;               // open succeeded + play() started
    bool   wpIsVideoPath(const std::string& p) const;  // true if the path looks like a video file (by extension)
    bool   mWpVideoChosen = false;                // chosen or loaded and not opened yet: wpVideoTick opens it in any theme
    int64_t mWpVideoWaitMs = 0;                   // since when it waits for the decoder (uptimeMillis), 0: it does not
    void   wpVideoWant(const std::string& path);  // make this video the top wallpaper as soon as the decoder is free
    void   wpVideoStart(const std::string& path); // begin an async open of a video wallpaper (render thread)
    void   wpVideoStop();                          // tear the video wallpaper down (join worker, free decoder)
    bool   wpVideoClose();                         // wpVideoStop without a wait: false while its open still runs
    void   wpVideoTick();                          // per-frame: open when its turn comes, adopt a finished open, loop on end
    bool   drawTopVideoWallpaper();                // draw the current video frame cover-fit; true if it drew
    // ES-DE theme background video: a <video> element with a fixed file path (Adroit's Animated
    // backgroundvideo -> background.mp4). A DEDICATED decoder so it does not entangle the user's video
    // wallpaper; while it plays it borrows the SoC's single HW decoder (the wallpaper is stopped and
    // its re-open is gated on mEsdeBgVideo being null). Same async-open + adopt + loop model as wpVideo.
    NanoVideo* mEsdeBgVideo = nullptr;
    std::string mEsdeBgVideoPath;                  // video file currently loaded as the ES-DE background
    std::thread mEsdeBgVideoThread;
    std::atomic<bool> mEsdeBgVideoOpenDone{false};
    std::atomic<bool> mEsdeBgVideoOpenOk{false};
    bool   mEsdeBgVideoAdopted = false;
    void   esdeBgVideoTick(const std::string& wantPath, bool audio = false);  // start on path change, adopt, loop; "" stops
    bool   esdeBgVideoDraw(float x, float y, float w, float h, int fit = 1, float alpha = 1.0f);  // current frame into the rect
    float  esdeBgVideoAspect() const;      // width / height of the loaded video (0 = none yet)
    void   esdeBgVideoStop();
    // The decoder is shared by a theme's background video and the focused game's video: video
    // elements ask for a file while the home is drawn (esdeVideoWant; a game's video outranks a
    // background) and esdeVideoResolve plays the winner at the start of the next pass. A game's
    // video plays its sound through mEsdeBgAudio.
    std::string mEsdeVidWantPath;
    int     mEsdeVidWantPrio = -1;
    bool    mEsdeVidWantAudio = false;
    int64_t mEsdeVidLastWantMs = 0, mEsdeVidResolvedMs = 0;
    std::string mEsdeGameVidRom;           // the game whose video delay is running
    int64_t mEsdeGameVidSinceMs = 0;
    struct EsdeVidAudio;                   // the sound, opened on its own thread once the picture plays
    std::shared_ptr<EsdeVidAudio> mEsdeBgAudio;
    bool    mEsdeBgVideoWithAudio = false;
    int     mEsdeBgVideoPrio = -1;         // rank of the loaded video (1 = a game's)
    void    esdeVideoWant(const std::string& path, int prio, bool audio);
    void    esdeVideoResolve();
    void    esdeVideoIdleCheck();          // stop a theme video once the home is no longer drawn
    bool    esdeGameVideoAllowed() const;
    // Live hover preview in the Video Wallpaper picker: decode the currently-focused video and draw it
    // into its grid cell. Only ONE decoder runs at a time (the single HW decoder), so the tick stops the
    // video wallpaper while previewing and lets wpVideoTick re-adopt it on leaving the picker. Mirrors
    // the wpVideo* members/flow. A short focus-settle debounce avoids thrashing the decoder while scrolling.
    NanoVideo* mVidPreviewDec = nullptr;          // the picker hover-preview decoder (separate from wallpaper/player)
    std::string mVidPreviewPath;                  // the video currently loaded in the preview
    std::string mVidPreviewWant;                  // the focused cell's video path (target); changes reset the settle timer
    std::thread mVidPreviewThread;                // async open worker
    std::atomic<bool> mVidPreviewOpenDone{false};
    std::atomic<bool> mVidPreviewOpenOk{false};
    bool   mVidPreviewAdopted = false;
    double mVidPreviewSettleT = 0.0;              // mEffectTime when mVidPreviewWant last changed (debounce)
    int64_t mVidPreviewWaitMs = 0;                // since when it waits for the decoder (uptimeMillis), 0: it does not
    void   vidClockTick();                        // per-frame: moves the video stamps back when mEffectTime wraps
    float  mVidClockPrev = 0.0f;                  // mEffectTime at the last vidClockTick
    void   vidPreviewStart(const std::string& path);
    void   vidPreviewStop();
    bool   vidPreviewClose();                     // vidPreviewStop without a wait: false while its open still runs
    void   vidPreviewTick();                       // per-frame (render thread): manage the focused-cell preview
    bool   drawVidPreviewInto(float x, float y, float w, float h);  // draw the live preview frame into a cell
    float  wallpaperScrimAlpha() const;           // adjustable wallpaper dimming (Theme Settings "Wallpaper Dimming")
    void   loadWallpaperTextures();               // (re)decode the wallpaper stills from the props (frees old)
    void   wallpaperRetryIfNeeded();              // retry the wallpaper load until it succeeds (cold-boot storage race)
    int64_t mWpRetryLastMs = 0;                   // throttle stamp for wallpaperRetryIfNeeded
    int    mWpRetries = 0;                        // tries in a row that left a wallpaper missing
    struct WpBad { std::string path; int64_t mtime = 0, size = 0; int tries = 0; };
    WpBad  mWpBad[2];                             // the local picture that did not decode, top and bottom
    void   drawWallpaperFill(int panel);          // cover-fit blit of the panel's wallpaper over the full panel
    void   compositeWallpaperIntoWorkTex(int panel);  // paint the panel's wallpaper into ps3bg's work texture so
                                                  // the frost backdrops, glass icons + PSP clock sample it, not the gradient
    void   fillWorkTexSolid(float r, float g, float b);  // clear ps3bg's work texture to a flat colour (theme clock backdrop)
    void   drawPspClockThemeBackdrop();           // DSi/Minima home slide clock: paint the theme backdrop to screen + workTex
    bool   wallpaperActive(int panel) const;      // true if this panel has a still (or video) wallpaper set
    int    mWpPickTarget = -1;                    // wallpaper picker in progress: -1 none, 0 top, 1 bottom
    void   openVideoWallpaperPicker();            // Theme Settings -> the video library as a wallpaper picker (top only)
    bool   mWpVideoPick = false;                  // the wallpaper grid is picking a VIDEO (film-badge cells; select short-circuits)
    std::vector<int> mWpPickVidList;              // when mWpVideoPick: mVideos indices, parallel to mPhotoGridList
    void   openWallpaperPicker(int target);       // Theme Settings -> the Photos album grid in wallpaper-pick mode
    bool   wallpaperApplyPick(const std::string& file);  // write the chosen file to the target prop + reload + live; false: nothing changed
    void   clearWallpaper();                      // clear the active theme's wallpaper (both screens) + wave back on
    // Custom box art: a focused game's Triangle menu can pick any image and store it as that
    // game's cover in the scrape cache, so every theme (XMB / DSi / Minima / ES-DE) shows it.
    std::string mBoxartPickRom;                   // ROM path the boxart picker is targeting ("" = none)
    std::string mBoxartPickName;                  // its display name (seeds the manifest title if empty)
    void   openBoxartPicker();                    // Set Boxart: where the picture comes from (BOXART_SRC level)
    void   buildBoxartSources(Ps3Level& out);
    void   boxartApplyPick(const std::string& srcFile);  // copy the picked image into the cover cache + refresh
    void   resetBoxart(const std::string& romPath);      // remove a game's custom cover from the cache + manifest
    void scraperUnlinkArt(const std::string& path) const;   // deletes a picture of the index, inside the art folders only
    void scraperUnlinkUnused(std::set<std::string> files) const;   // the same for those no entry names any more
    // Date and Time settings (functional). Date Format / Time Format are nano-
    // local display choices the clock honours; Daylight Saving reflects the real
    // current DST state (tm_isdst, refreshed each frame in drawPs3Clock) and the
    // toggle switches the timezone between the Olson zone (auto DST) and a fixed
    // standard-offset Etc/GMT zone (no DST). Set Manually's two OSK fields are
    // staged in mPs3DtDate / mPs3DtTime.
    int    mPs3DateFormatIdx = 2;   // 0=YYYY/MM/DD 1=MM/DD/YYYY 2=DD/MM/YYYY (web order)
    int    mPs3TimeFormatIdx = 1;   // 0=12-Hour 1=24-Hour (web order)
    bool   mPs3DstNow = false;      // Daylight Saving currently active (live from tm_isdst)
    // Clock digital-string cache: the formatted "D/M H:MM" string only changes on
    // a minute (or format) boundary, so rebuild the snprintf set only when the key
    // changes. measureText stays live (cheap, keeps the right-anchor correct under
    // resize/orientation with no extra invalidation).
    char   mPs3ClockStr[112] = {0};
    int    mPs3ClockKMin = -1, mPs3ClockKHour = -1, mPs3ClockKMday = -1,
           mPs3ClockKMon = -1, mPs3ClockKDateFmt = -1, mPs3ClockKTimeFmt = -1, mPs3ClockKLocale = -1;
    // Last-drawn XMB clock/status bar rect (device px), captured by drawPs3Clock so the confirmation
    // toast (drawPhotoBanner) can render as a matching open-right bar directly below it. mPs3ClockBarT
    // is mEffectTime of the capture (staleness guard; the toast only mirrors a fresh clock bar).
    float  mPs3ClockBarL = 0, mPs3ClockBarR = 0, mPs3ClockBarTop = 0, mPs3ClockBarBot = 0;
    float  mPs3ClockBarCorner = 0, mPs3ClockBarStamp = -1.0f, mPs3ClockBarBaseY = 0;
    // One-shot analog-hand spin on a menu context change (submenu enter/leave or a
    // dialog open/close), mirroring the web drawClock. mPs3ClockSpinSig is the last
    // seen context signature; a change restarts the spin at mPs3ClockSpinStart.
    int    mPs3ClockSpinSig = -1;
    float  mPs3ClockSpinStart = -1.0e9f;
    // Flat-colour batch state (see beginSolidBatch). When true, drawQuad/
    // drawTriangle accumulate instead of drawing.
    bool   mSolidBatchActive = false;
    // Glass-icon frame-invariant uniforms (lights, ambient/spec/refraction, the
    // rotation matrix, sampler unit indices) are constants; upload them once per
    // frame on the first glass icon instead of ~14 glUniform calls per icon.
    // Reset to false at the top of renderPs3Xmb each frame.
    bool   mGlassUniformsSet = false;
    std::string mPs3DtDate;         // "YYYY/MM/DD" staged in the Set Manually wizard
    std::string mPs3DtTime;         // "HH:MM"
    // Dynamic text drop shadow, scaled by the wallpaper brightness each frame:
    // strength 0 (dark wallpaper, minimal shadow) .. 1 (light wallpaper, strong).
    float  mPs3ShadowStrength = 0.5f;
    float  mPs3ShadowAlpha = 0.4f;
    // Clock drop-shadow device-y sign, derived from the panel orientation
    // (sDrmRotMat[3]); -1 on the 180 panel. The menu text/icons instead use an
    // even 8-direction outline (drawTextStroke), which needs no direction.
    float  mPs3ShadowDir = -1.0f;
    void   openPs3Dialog(const Ps3Item& it);
    void   closePs3Dialog(bool apply);
    void   renderPs3Dialog();
    // Fullscreen dialog page helpers (1:1 with web drawDialog/drawDialogOption/
    // drawIllustration). Coordinates are device px; ap = open-anim alpha.
    void   ps3DlgNav(int dir, bool horizontal);   // chooser scroll / confirm Yes-No toggle
    void   ps3DlgText(const char* s, float cxDev, float baselineDev, float fs,
                      float r, float g, float b, float a, int align);  // align 0 left,1 centre,2 right
    void   ps3DlgOption(const char* label, float cxDev, float baselineDev,
                        bool sel, bool leftAlign, float ap, float baseScale,
                        bool translate = true,    // translate=false keeps native
                                                  // names verbatim (language list)
                        float maxWDev = 0.0f);    // > 0: a longer label is shrunk to this width
    TouchRect ps3DlgHint(float slotCxDev, bool cross, const char* label,   // returns where it drew
                         float yDev, float baseScale, float ap);
    // Like ps3DlgHint but selects the button glyph: 0 = cross (X)/Confirm,
    // 1 = ring (O)/Cancel, 2 = Start (pill + play arrow), 3 = Triangle (X). ps3DlgHint forwards to
    // this. The Confirm/Cancel glyphs follow the user's Button Prompts theme.
    TouchRect ps3DlgHintG(float slotCxDev, int glyph, const char* label,
                          float yDev, float baseScale, float ap);
    // A footer's hints on their slots, moved apart (then smaller) when long labels would run into each
    // other on a narrow screen. frameCx: the dialog's middle. r: where each was drawn.
    struct FooterHint { float cx; int glyph; const char* label; TouchRect r; };
    void ps3DlgHintRow(FooterHint* h, int n, float frameCx, float yDev, float baseScale, float ap);
    // Draw one themed face-button badge centred on (gcx,yDev): a letter (A/B/X/Y)
    // in the default theme, or a PlayStation glyph (cross/ring/square/triangle)
    // in the PlayStation theme. role: 0 = Confirm, 1 = Cancel, 2 = Square,
    // 3 = Triangle. The OK/Cancel relabel swap flips the Confirm/Cancel display.
    // r/g/b tint the glyph (ring + letter, or the vector shape). Defaults to white so
    // existing callers are unchanged; the Minima accent-pill legends pass the pill's
    // contrast colour so the glyph stays legible on a light accent (matches its label).
    void   drawFaceGlyph(int role, float gcx, float yDev, float glyphR, float lw, float ap,
                         float r = 1.0f, float g = 1.0f, float b = 1.0f);
    // Re-read persist.gammaos.nano.face_glyphs / face_swap (cheap shared-mem read).
    void   refreshFaceButtonPrefs();
    // Theme an on-screen legend that uses the canonical PlayStation face-button
    // words (Cross/Circle/Square/Triangle) into the user's Button Prompts theme:
    // letters map Cross->A, Circle->B, Square->Y, Triangle->X (the OK/Cancel swap
    // flips Cross/Circle); the PlayStation theme keeps the names. Applied after
    // trDyn so the translated action words are preserved.
    std::string themeButtonText(const char* in);
    bool   mFaceLetters = true;   // Button Prompts: letters (default) vs PlayStation
    bool   mFaceSwapOk  = false;  // OK Button: false = A/Cross, true = B/Circle
    void   ps3DlgIllustration(int kind, float cx, float cy, float sz, float ap);
    void   ps3FillCircle(float cx, float cy, float rad, float r, float g, float b, float a);
    void   ps3StrokeRing(float cx, float cy, float radX, float radY, float lw,
                         float r, float g, float b, float a);
    void   ps3ThickLine(float x0, float y0, float x1, float y1, float w,
                        float r, float g, float b, float a);
    void   ps3VGradRect(float x, float y, float w, float h,
                        float r0, float g0, float b0, float r1, float g1, float b1, float a);
    void   previewThemeSetting(int themeKey, int sel);   // apply live (no persist)
    void   applyThemeSetting(int themeKey, int sel);     // persist + apply
    void   loadPs3ThemeSettings();
    std::string resolvePs3ItemValue(const Ps3Item& it);  // live theme value for a row, else it.value
    // Re-resolve the frozen it.value snapshot for every bound row in the open levels after a
    // settings change committed in place. The XMB carousel re-resolves live each frame, but the
    // DSi/Minima list draws the snapshot, so without this a changed value keeps showing the old
    // (default) value until you leave and re-enter the submenu.
    void refreshBoundValuesInStack();
    void openBoundChooser(const Ps3SettingBinding* b);   // side chooser for a settings-bound leaf
    std::string ps3BoundValue(const Ps3SettingBinding* b);  // cached current value for a binding
    // Dark STROKE behind text/icons instead of a single drop shadow: a left/right
    // pair plus one panel-DOWN copy, all in panel space (offsets rotated through
    // the orientation), so it reads the same on any panel rotation and is subtle.
    // Early-returns when a is tiny, so dark wallpapers (low mPs3ShadowAlpha) skip it.
    void   drawTextStroke(const char* s, float x, float y, float scale, float a);
    void   drawIconStroke(unsigned int tex, float x, float y, float w, float h, float a);
    std::vector<Ps3Cat> mPs3Cats;
    std::vector<Ps3Level> mPs3Stack;   // empty = at category top level
    int mPs3CatIdx = -1;
    int mPs3QuickCatIdx = -1;     // runtime index of the Quick Menu category (-1 if absent)
    int mPs3SettingsCatIdx = -1;  // runtime index of the Settings category (-1 if absent); used by the
                                  // "Manage Game System" shortcut to jump into Game Settings from Game
    std::string mPs3PerfModeLabel = "Normal";  // cached persist.gammaos.performance_mode label (Quick Menu row value)
    std::string mPs3SystemName;                // cached System Name (persist.gammaos.nano.system_name, else ro.product.model)
    int mPs3ItemIdx = 0;          // selection in the top-level item list (per-category)
    std::vector<int> mPs3CatItemSel;   // remembered item selection per category
    // Timed animation state mirroring the web's catAnim / itemAnim model so the
    // motion language matches: a category slide rail with a fade-crossfade, and
    // easeOutBack item navigation. Progress (0 = just started, 1 = settled) is
    // driven by mFrameDt; the input handlers START an animation, render()
    // interpolates it.
    bool  mPs3CatAnimActive = false;
    float mPs3CatT = 1.0f;           // category slide progress
    float mPs3CatFromOffset = 0.0f;  // virtual-px bar offset at t=0 (eases to 0)
    int   mPs3CatOldIdx = 0;         // category slid away from (for the fade-out rail)
    int   mPs3CatOldSel = 0;
    // Item scroll matches the web: each d-pad step restarts a 200ms easeOutCubic
    // from the CURRENT animated position to the new index (mPs3ItemAnimFrom +
    // start time), so holding (with the accelerating auto-repeat) reads as a
    // smooth, snappy, continuously-accelerating scroll. Snapped on category /
    // submenu changes (mPs3ItemAnimStart < 0) so it does not animate across lists.
    float mPs3AnimItem = 0.0f;
    float mPs3ItemAnimFrom = 0.0f;     // animated position when the step started
    float mPs3ItemAnimStart = -1.0f;   // mEffectTime at the step start (<0 = snap)
    int   mPs3DescLinesTarget = 3;     // active item's wrapped subtitle line count (textwrap::descLineCap), set by drawDesc; drives the dynamic active pad
    float mPs3ActivePad = 118.0f;      // eased active-item pad (virtual px) -> ps3::gActivePad, grows to fit the subtitle's actual line count
    float mPs3SubAnim = 0.0f;        // 0 = top level, 1 = in submenu (collapse factor)
    int   mPs3SubDir = 0;            // +1 entering, -1 exiting
    // Timed submenu collapse animation (mirrors the web submenuAnim: 250ms
    // easeOutCubic). On enter/exit we snapshot the parent list + the entered
    // index + the child list so drawParentLayer / the child slide can run
    // continuously through the animation even while the live stack is changing.
    float mPs3SubAnimStart = -1.0f;            // mEffectTime at anim start (<0 = settled)
    std::vector<Ps3Item> mPs3SubParentItems;   // parent (breadcrumb) list snapshot
    int   mPs3SubParentIdx = 0;                // entered index in the parent list
    std::vector<Ps3Item> mPs3SubChildItems;    // child list snapshot (for the exit slide-out)
    GLuint mPs3CatTex[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // PS3 category icons (flat)
    GLuint mPs3CatNmap[8] = {0, 0, 0, 0, 0, 0, 0, 0}; // PS3 category icons (glass nmap)

    // --- PSP Go slide clock (NanoMenuPS3Clock.cpp) -----------------------------
    // Full-screen procedural analog clock, a 1:1 port of the web xmb PSP clock
    // (/work/ps3/xmb-app psp_clock.js + index.html sections 5.x). Gated by
    // persist.gammaos.nano.pspclock; shown while KEY_F12 (the swivel) is DOWN,
    // exited on UP. Everything is a pure function of mPspClockReveal (0..1).
    bool  mPspClockEnabled = false;   // cached persist.gammaos.nano.pspclock
    bool  mPspClockOn = false;        // F12 down = true (open), up = false (close)
    // Standalone summon: the clock was invoked over a running app with the overlay DOWN
    // (the framework raised the overlay + set sys.gammaos.nano.pspclock_summon). There is
    // no XMB behind it, so the icon blow-away is suppressed and nano self-lowers the
    // overlay when the clock finishes retracting. mPspClockRaisedOverlay = we raised it.
    bool  mPspClockStandalone = false;
    bool  mPspClockRaisedOverlay = false;
    // Freeze App Under Clock (persist.gammaos.nano.pspclock.freezeapp): once a game frame is captured
    // for the over-app slide clock, SIGSTOP the game IN PLACE (it stays the foreground task - we do
    // NOT go HOME, so the launcher is never brought up, which is wasteful on constrained devices and
    // flashes on resume) and hold its last frame as the backdrop. SIGCONT it the moment the clock
    // starts closing so it is rendering again by the time the overlay is fully gone; the still is held
    // right up to that point, so no launcher or stale frame ever shows.
    bool  mPspAppFrozen = false;      // the game is currently SIGSTOP'd by us (drives the still-hold)
    bool  mPspAppResumeSent = false;  // SIGCONT already sent this summon (at close-start)
    // The freeze must only fire after a FRESH game frame is captured THIS summon: a clock opened again
    // before it had closed still holds the still of before, and freezing on that would stop the capture
    // before it could refresh. mPspClockAppFrameSeq bumps on every new capture upload; snapshot it at
    // each open edge and require it to advance first.
    uint32_t mPspClockAppFrameSeq = 0;
    uint32_t mPspAppFreezeBaseSeq = 0;
    bool  mPspClockPrevOn = false;    // mPspClockOn from last drawPspClock, to detect the open edge
    // PSP slide clock in a DSi/Minima HOME (no app): the surround + glass disc show the THEME home
    // backdrop (Minima black/solid/wallpaper, DSi field/wallpaper), not the XMB wave. Set for the frame
    // by drawPspClockThemeBackdrop(); tells pspClockLens/pspClockSampleGlow the work texture is display
    // sRGB (skip the wave's LINEAR tonemap), matching the captured-app path.
    bool  mPspClockThemeBackdrop = false;
    bool  mPspClockThemeBackdropLight = false;  // theme home backdrop fed to the disc is bright -> dim the disc so the additive-white clock face/date read
    // Swipe-to-dismiss: while the clock is up a touch swipe drags the WHOLE clock up with the
    // finger and, past a threshold, flings it off the top + dismisses - all WITHOUT touching the
    // rotation, so the user can exit the clock but keep the device rotated. Released short, it
    // springs back. Tracks the touch-down point + peak travel, the live drag, and the smoothed
    // spring/fling follower that is added to mPspLensCy so the clock moves as one rigid body.
    float mPspSwipeDownY = 0.0f;
    float mPspSwipeRawPx = 0.0f;      // live finger drag in device px (negative = up); 0 when not dragging
    float mPspSwipeUpPx = 0.0f;       // the last drag's upward travel, kept past the release for the swipe zone
    float mPspSwipeOffset = 0.0f;     // smoothed follower actually added to the clock Y (spring/fling)
    float mPspSwipeVel = 0.0f;        // px/frame velocity for the spring + fling
    bool  mPspSwipeDragging = false;  // finger down and driving the drag
    float mPspClockReveal = 0.0f;     // 0..1 transition progress (open 5000ms / close 2700ms)
    float mPspDescent = -1.0f;        // smoothed vertical fraction (-1 off-top, 0 rest)
    float mPspDetailFade = 0.0f;      // trail/ticks/ambient-glyph gate (in once settled)
    float mPspTextFadeSmooth = 1.0f;  // smoothed XMB text alpha multiplier
    float mPspFloatT = 0.0f;          // idle-float phase accumulator (ms)
    float mPspGlow[3] = {150.0f, 232.0f, 255.0f};  // dominant-bg glow colour (fallback cyan)
    bool  mPspGlowValid = false;
    uint32_t mPspIconSeed = 0;        // per-open entrance-icon layout seed
    int   mPspPresentBoosted = -1;    // force-SF swap interval while the clock is open: -1 unset, 0 boosted (interval 0), 1 restored
    float mPspGlyphBurst = 0.0f;      // ambient glyph speed/brightness kick
    float mPspTrail[120] = {0};       // second-hand comet-trail alphas
    GLuint mPspLensProgram = 0;       // radial-refraction glass shader (built lazily)
    GLint  mPspLensLocPos = -1, mPspLensLocLocal = -1, mPspLensLocTex = -1,
           mPspLensLocRot = -1, mPspLensLocHalf = -1, mPspLensLocCenter = -1,
           mPspLensLocTexture = -1, mPspLensLocTonemap = -1, mPspLensLocZoom = -1,
           mPspLensLocAlpha = -1, mPspLensLocTilt = -1, mPspLensLocAppSrc = -1;
    float  mPspLensCx = 0, mPspLensCy = 0, mPspLensR = 0;  // disc lens in device px
    bool   mPspLensValid = false;
    // Gyro/accel parallax: tilting the device shifts the background sampled through the
    // glass disc (peek behind). Smoothed device tilt in UV units (mPspTilt*), driven by
    // the accelerometer via the ASensor NDK (libandroid), lazily opened while the clock
    // is up. persist.gammaos.nano.pspclock.tilt="x,y" overrides the sensor for testing.
    float  mPspTiltX = 0.0f, mPspTiltY = 0.0f;   // smoothed, already scaled to UV offset
    ASensorManager*    mPspSensorMgr = nullptr;
    ASensorEventQueue* mPspSensorQueue = nullptr;
    const ASensor*     mPspAccelSensor = nullptr;
    bool   mPspSensorEnabled = false;
    GLuint mPspGlyphTex[4] = {0, 0, 0, 0};   // baked numeral alpha textures (12,3,6,9) - SHARP core
    float  mPspGlyphHXu[4] = {0}, mPspGlyphHYu[4] = {0};  // half-extents in glyph units (incl pad)
    bool   mPspGlyphBaked = false;
    GLuint mPspGlowFbo = 0, mPspGlowTex = 0;   // 8x8 downsample of the wallpaper for the glow colour
    // Clock-chrome glow: the numerals/ticks/hands/hub shapes are rendered white into
    // this full-viewport FBO, then a real separable Gaussian (blurGlassChain) turns
    // them into a soft halo composited additively in the glow colour - the faithful
    // GLES2 equivalent of the web's canvas shadowBlur (was discrete expanding copies
    // that read as a hard stroke). Sized to the current viewport (panel-native).
    GLuint mPspChromeGlowFbo = 0, mPspChromeGlowTex = 0;
    int    mPspChromeGlowW = 0, mPspChromeGlowH = 0;
    // Static glow cache (perf): the NUMERAL glow coverage is frame-invariant (the 12/3/6/9
    // glyph textures at fixed disc-relative positions and size - only the whole clock's Y
    // BOBS via mPspLensCy). So bake its blurred halo ONCE and, on later frames, skip the
    // shape-render + Gaussian pyramid entirely and re-composite the cached texture shifted
    // by the live bob delta (mPspLensCy - baked). The glow COLOUR + pulse alpha are applied
    // fresh at composite each frame, so day/night + breathing stay live. Invalidated when the
    // disc size (mPspLensR) or the glow buffer resolution changes (resize/rotate/glowres). Slot
    // 0 = numerals; slot 1 reserved. See pspClockChromeGlowPass / pspClockSnapshotGlow.
    GLuint mPspGlowCacheTex[2] = {0, 0};
    GLuint mPspGlowCacheFbo[2] = {0, 0};
    int    mPspGlowCacheW[2] = {0, 0}, mPspGlowCacheH[2] = {0, 0};
    float  mPspGlowCacheR[2] = {0.0f, 0.0f};    // baked mPspLensR (disc size at bake time)
    float  mPspGlowCacheCx[2] = {0.0f, 0.0f};   // baked disc centre X (constant; guards resize)
    float  mPspGlowCacheCy[2] = {0.0f, 0.0f};   // baked disc centre Y (the bob anchor)
    float  mPspGlowCacheRot[2][4] = {};         // sDrmRotMat the halo was drawn with
    bool   mPspGlowCacheValid[2] = {false, false};
    // Reduced-resolution glass-lens target (perf): the disc refraction magnifies an already
    // low-frequency, frosted background, so rendering the heavy lens shader into a fraction-res
    // FBO and upscaling it over the disc is imperceptible while cutting that fill by ~1/scale^2.
    // The FBO holds the disc's logical refraction axis-aligned; the composite carries the live
    // sDrmRotMat on the disc bbox exactly like the direct draw, so it is correct under every panel
    // rotation and the PRIME scanout flip. persist.gammaos.nano.pspclock.lensres = percent
    // (default 100 = direct draw; 50..99 = reduced-res FBO path).
    GLuint mPspLensRedFbo = 0, mPspLensRedTex = 0;
    int    mPspLensRedW = 0, mPspLensRedH = 0;
    // 2x-supersampled clock-FACE target: the crisp cores + trail (raw drawTriangle geometry)
    // render into this 2x offscreen texture and composite down through GL_LINEAR, box-filtering
    // their hard polygon edges into clean anti-aliased ones. The soft Gaussian glow stays at 1x
    // (needs no AA, and reuses blurGlassChain which must not thrash resolution between passes).
    GLuint mPspFaceFbo = 0, mPspFaceTex = 0;
    int    mPspFaceW = 0, mPspFaceH = 0;
    // --- PSP clock live-app capture (#5). GL-side, render-thread-only state. ---
    // The lens can sample the LIVE app behind the overlay scrim instead of the XMB
    // wave. A detached background worker (see NanoMenuPS3Clock.cpp) does all the
    // binder/capture/SW-lock work on file-static state; the render thread only
    // uploads the latest CPU frame into this texture. Gated OFF by default via
    // persist.gammaos.nano.pspclock.liveapp (strict no-op when unset).
    GLuint mPspClockAppTex   = 0;     // RGBA tex holding the latest captured app frame
    int    mPspClockAppTexW  = 0;     // dims currently allocated in mPspClockAppTex
    int    mPspClockAppTexH  = 0;
    bool   mPspClockAppTexValid = false;    // holds a frame of this summon (pspClockPark drops it)
    bool   mPspClockCaptureRunning = false; // worker started this open-cycle (render-thread bool)
    // Dynamic darkening of the live-app disc + surround by the app's mean brightness, so a
    // bright game does not wash out the clock face. Sampled ~7Hz (pspClockSampleAppDim), smoothed.
    float  mPspAppDim = 0.72f;              // disc dim factor (smaller when the game is brighter)
    GLuint mPspAppLumFbo = 0, mPspAppLumTex = 0;   // 8x8 downsample FBO for the app mean brightness
    // Glass-icon resources (FS_ICON_GLASS). Normal maps are cached by xmb_icon
    // index (PS3 icons -> nmap_NNN.png) and by flat-icon texture id (console /
    // RetroArch icons -> a bevel normal generated from the alpha silhouette).
    std::map<int, GLuint>    mPs3NmapByIcon;     // xmb_icon index -> nmap tex
    std::map<int, GLuint>    mPs3IconTexByIndex; // xmb_icon index -> colour icon tex (DSi flat cards)
    std::map<int, GLuint>    mPs3BevelByIconIdx; // console icon idx (0..17) -> bevel nmap
    std::map<int, GLuint>    mGpGlassNmaps;      // gamepad-tester button shapes -> bevel nmap (by round<<20|aspect)
    // iconRef string -> (colour silhouette tex, glass bevel nmap) for retroarch:/core:/file: refs.
    std::map<std::string, std::pair<GLuint, GLuint>> mPs3IconRefCache;
    std::map<std::string, int64_t> mPs3IconFileTime;   // a file: ref -> its file's time when it was read
    std::vector<GLuint> mPs3IconTexOld;                // textures of replaced pictures, until nothing shows them
    void iconRefsRecheck();                            // forget the file: refs whose file is another now
    void iconTexFreeOld();
    // Real per-app icons: package name -> full-colour GL texture, decoded from the
    // DE cache /data/system/nano_app_icons/<pkg>.png written by SystemServer. Loaded
    // lazily when the Applications submenu is built; only successes are cached so a
    // not-yet-populated cache is retried on the next open.
    std::map<std::string, GLuint> mPs3AppIcons;
    // Where those files are (loadInstalledApps sets it from the platform's list, else Android's folder
    // above), and the ones that did not load, for the views drawn every frame.
    nanoappicons::Source mAppIconSource;
    nanoappicons::Misses mAppIconMisses;
    // Icon-glass shader (distinct from the frosted-glass blur chain's mGlass*).
    GLuint mIconGlassProgram = 0;
    GLint  mIconGlassLocPos = -1, mIconGlassLocIconUV = -1, mIconGlassLocBgUV = -1, mIconGlassLocRot = -1;
    GLint  mIconGlassLocNormal = -1, mIconGlassLocAmb = -1, mIconGlassLocEnv = -1, mIconGlassLocBg = -1;
    GLint  mIconGlassLocLight1 = -1, mIconGlassLocLight2 = -1, mIconGlassLocAmbient = -1;
    GLint  mIconGlassLocSpec = -1, mIconGlassLocRefr = -1, mIconGlassLocRefrScl = -1;
    GLint  mIconGlassLocAttn = -1, mIconGlassLocChanging = -1, mIconGlassLocBgExp = -1;
    GLint  mIconGlassLocBgRad = -1;
    GLint  mIconGlassLocWpLift = -1;   // uWallpaperLift: opacity/lightness boost for glass icons in wallpaper mode
    GLuint mIconGlassAmbTex = 0;     // icon_amb.png 16x12 ambient ramp
    GLuint mIconGlassEnvTex = 0;     // texenv.png 64x64 silver matcap
    bool   mIconGlassReady = false;
    bool   mIconGlassTried = false;

    void ps3MenuNow();                       // initPs3Menu for a press: on an ES-DE home only what it shows
    void initPs3Menu(bool warmText = true);   // warmText false: the glyphs come as drawn, or by ps3MenuWarmText
    bool ps3MenuWarmText(int part);           // one part of that pre-warm; false: there is no such part
    bool ps3MenuIconAhead(int at, bool rowsOnly = false);   // one icon of the menu's columns, for overlayAheadPart; false: past the last
    void ps3SmallSetTextures(std::set<GLuint>* out) const;
    void buildPs3Cats();
    // Rebuild the cats after a background rescan changed ROM lists, re-finding
    // each category's selected item by label (no selection yank). Driven by
    // mPs3CatsStale from the threadLoop scan pickup, applied at the XMB root.
    void rebuildPs3CatsPreserveSel();
    bool mPs3CatsStale = false;
    bool mQuickWifiShown = true;   // Cap::Wifi as the Quick Menu's rows were built (a USB stick changes it)
    // Runtime item from a static DATA node. hidePrefix (when non-empty) is the compound-id path of
    // this item's PARENT ("<catId>/.../"), so the item's own compound id ("<hidePrefix><name>") can
    // be stored in payloadStr for the show/hide feature; empty leaves payloadStr untouched.
    Ps3Item makeDataItem(const Ps3DataItem* d, const std::string& hidePrefix = std::string());
    void buildDataSubmenu(const Ps3DataItem* node, Ps3Level& out, const std::string& hidePrefix = std::string());
    bool themeSettingRowVisible(const char* name) const;   // hide theme-irrelevant appearance rows per active theme
    void buildRomSubmenu(int sysIdx, Ps3Level& out);
    // A system's games changed or changed places (before: its list until now). Everything that points at one
    // of them by its place follows it: the open lists and those kept for the Quick Menu's and Applications'
    // way back, the option menu, the search results, the ES-DE gamelist. keepRom: the game the system's own
    // list goes to (empty: the one it is on); keepTop: a gamelist at its top stays there.
    void gamesMoved(int sysIdx, const std::vector<std::string>& before, const std::string& keepRom = std::string(),
                    bool keepTop = false);
    // applyRomNameOverrides for a system whose lists may be open: names, order and hidden games again, then
    // gamesMoved. False when nothing changed.
    bool resortGames(int sysIdx, const std::string& keepRom = std::string(), bool keepTop = false);
    bool rebuildGamesLevel(Ps3Level& lvl);   // a collection's, the Favourites or Recently Played; false: another
    std::string rowRom(const Ps3Item& it) const;   // the game a row starts, "" for none
    // Quick Menu (nano legacy global actions): the Power submenu builder, the
    // performance-mode side-panel chooser, and the kill-apps backend.
    void buildQuickPowerSubmenu(Ps3Level& out);
    void buildSecondScreenSubmenu(Ps3Level& out);   // Quick Menu > Second Screen App
    void buildQuickMenuItems(std::vector<Ps3Item>& out);
    void buildQuickDisplaySubmenu(Ps3Level& out);
    void buildQuickDeviceSubmenu(Ps3Level& out);
    void buildQuickControllerSubmenu(Ps3Level& out);
    // External Controllers (player_slots_plan.md section 10, NanoExtPads.h,
    // over the platform's controller service, NanoPlatform.h's ExternalPads):
    // the list, its Player Number picker, Vibrate (Y, player 1), row lights
    // from every controller, Left/Right settling, identify mode.
    void buildExtPadsSubmenu(Ps3Level& out);
    void buildExtPadPicker(Ps3Level& out);
    void extPadsTick();
    bool extPadsRead();
    bool extPadsDue();
    void extPadOpen(int id);
    bool extPadListed() const;
    void extPadRequest(int id, int player);
    void extPadAssign(int player);
    void extPadMergeToggle();
    bool extPadStepNav(int dir);   // Left/Right on the list; true when this screen took it
    void extPadFlushStep();
    void extPadVibrate();          // Y: buzz the focused / picker controller
    void extPadVibrateId(int id);  // the buzz once the controller is known (PS3 screens and the Settings tree)
    void extPadStepPress(int id, int dir);   // one Left/Right press on a controller (both views)
    void extPadNotice(const std::string& text);   // the one-line answer: banner, or the tree's notice line
    float extPadLightAlphaFor(int padId, int b) const;   // a row's light (padId -2: a picker number row)
    bool extPadsScreenOpen() const;
    float extPadLightAlpha(const Ps3Item& it) const;
    bool extPadsMergeOn() const;
    bool extPadsEnableOn() const;
    std::vector<extpads::Pad> mExtPads;
    bool mExtPadsAvailable = false;
    int64_t mExtPadsReadMs = 0;
    int mExtPadId = -1;            // the picker's controller
    std::string mExtPadName;
    extpads::Lights mExtPadLights;
    extpads::Stepper mExtPadStep;
    bool mExtPadsIdentifyOn = false;
    int mExtPadVibrateSeq = -1;
    int mExtPadVibrateId = -1;
    int64_t mExtPadVibrateUntilMs = 0;
    int mExtPressedSeq = -1;
    // The service's press reports (nanoplat::ExternalPads::pressedKey, set when the screen opens): the
    // value is read only when this moves.
    PropEdge mExtPressedEdge{nullptr};
    Ps3Item quickActionItem(const char* label, int action, int icon);
    void quickLeafItem(std::vector<Ps3Item>& out, const char* label, const char* bindLabel, int icon,
                       const char* spec, const char* desc = nullptr);
    bool quickAppBehind() const;
    bool quickCloseRowShown() const;   // Close Game / Close App shows (PLAN.md section 2.1)
    nanoclose::LiveFacts closeLiveFacts() const;   // the seam's facts for the row (LaunchWatch)
    int quickMenuLandingRow() const;   // the row a Quick Menu raise lands on (D11)
    void quickMenuRefresh();   // Kiosk Mode moved its row
    void quickMenuRebuildKeepCursor();   // quickMenuRefresh, each cursor kept on its row (closerow52)
    void openQuickPowerMenu();   // power-hold (menu visible) -> Quick Menu Power submenu, all themes
    void toggleQuickMenu();   // the Anbernic button -> Quick Menu, all themes
    bool quickMenuBackResumes() const;
    void quickMenuLand(int quickIdx);
    bool quickMenuOpen() const;   // the Quick Menu, or a screen opened from it, is showing
    // Where the Anbernic button opened the Quick Menu from, restored when it closes it again.
    struct QsReturn {
        bool valid = false;
        bool byPower = false;      // the Quick Menu a power hold opened: it has no such place
        std::vector<Ps3Level> stack;
        int cat = 0, item = 0;
        int itemKind = 0;          // the row at item, to find it again if the category changed
        std::string itemLabel;
        int appCat = -1, appCatSel = 0;   // the category Applications was opened from, and its row
        bool atRoot = true;
        float camera = 0.0f;
    };
    QsReturn mQsReturn;
    QsReturn mAppsReturn;        // where openApplicationsView was called from
    // Every stack that may hold a list of games: the open one, and the two put back later.
    std::array<std::vector<Ps3Level>*, 3> gameStacks() { return {{&mPs3Stack, &mQsReturn.stack, &mAppsReturn.stack}}; }
    bool mAppsSummoned = false;  // Anbernic + Start raised the overlay on it over an app: closing resumes the app
    void launchAndroidSettings(); // Quick Menu -> launch the device's own Settings app (runtime-resolved)
    // Overlay-only per-app Orientation submenu for the foreground app.
    void buildAppOrientSubmenu(Ps3Level& out);
    // USB device-mode submenu (Charging/MTP/PTP/RNDIS) for a connected PC.
    void buildUsbSubmenu(Ps3Level& out);
    void startWifiScanWizard();   // the network wizard's scan list, to pick a Wi-Fi network
    // The Wi-Fi chooser's connected-network row (its first row while connected, else -1) and its
    // signal bars; ps3DlgRowIcon gives that row its signal icon in every theme's chooser.
    int mPs3DlgWifiRow = -1, mPs3DlgWifiBars = 0;
    GLuint ps3DlgRowIcon(int row);
    // Bluetooth chooser: Off / On, then the paired devices, connected first (mPs3DlgBtDevs, from mPs3DlgBtBase),
    // then "Pair Device" (both only while the radio is on). ps3DlgBtSync rebuilds the device rows
    // when the bonded list refreshes.
    NanoRelaxed<bool> mPs3DlgBtRows{false};
    int mPs3DlgBtBase = 0, mPs3DlgBtGen = -1;
    std::vector<BtDevEntry> mPs3DlgBtDevs;
    void ps3DlgBtAppendRows();
    void ps3DlgBtSync();
    void btQuickOpen(int dev);
    // A device or Pair Device opened from the Quick Menu Bluetooth chooser: leaving it goes back to
    // the chooser (focused on that device, or Pair Device when the address is empty).
    bool mBtQuickReturn = false;
    std::string mBtQuickReturnAddr;
    void btQuickReturnTick();
    // Pairing (gammaos-net bt pair --ask) asked for a PIN (variant 0 or 7), the pass key the device
    // shows (1) or a code comparison (2, mBtWizAskKey): the prompt is up until it is answered (-1 = none).
    std::atomic<bool> mBtWizPairRunning{false};
    int mBtWizAskVariant = -1;
    std::string mBtWizAskKey;
    int mBtWizAskSeq = 0;             // the request on screen (gammaos-net numbers them)
    bool mBtWizResuming = false;      // entering Registering from a prompt: do not start a pairing
    void btWizCloseOsk();
    void btWizPairReply(const std::string& reply);
    void buildGamepadSubmenu(Ps3Level& out);         // top-level Gamepad Settings section list
    // Gamepad Settings sub-sections (grouped for readability) + shared row helpers.
    bool gpLeaf(Ps3Level& out, const char* label, const char* bindLabel, int icon);   // false: not added
    void gpAct (Ps3Level& out, const char* label, int qa, int icon, const char* val);
    void buildGpControllers(Ps3Level& out);
    void buildGpSticks(Ps3Level& out);
    void buildGpButtons(Ps3Level& out);
    void buildGpCalTest(Ps3Level& out);
    void buildGpRumble(Ps3Level& out);
    void buildGpMapping(Ps3Level& out);
    void buildGpTouch(Ps3Level& out);
    void buildGpHotkeys(Ps3Level& out);
    void buildGpHotkeySupport(Ps3Level& out);
    void hotkeyTakeButton(const Ps3SettingBinding* b, const std::string& v);
    // The button map (NanoMenuButtonMap.cpp, button_map_overlay_plan.md): Anbernic + the bottom button,
    // and Start + Select + the bottom button in the menus, show how the pad maps onto the console.
    std::shared_ptr<NanoBmapUi> mBmap;
    bool bmapActive() const;
    bmap::MenuFocus bmapMenuFocus();                 // what has focus, in any theme
    bool bmapOverAppOnly() const;                    // the overlay is up for the map alone (qs_summon=3)
    void bmapOpenOverApp(const bmap::DeviceId* rowDev = nullptr);   // rowDev: the Quick Menu row's pad
    // Over an app the map alone was up: resume it. why: what closed it (logged).
    void bmapClose(bool resumeApp = true, const char* why = "the overlay");
    bool bmapChordKey(int fd, int code, int value);  // the chords in the menus; true = taken (it acts on release)
    void bmapChordRun(int fd);                       // that chord's button let go: the map opens, or closes
    // bmapChordKey's open, once its button matched: fd is the device it came from (-1: a chord the
    // compositor saw), for which of its slot's members pressed; code a button whose release is still to be
    // swallowed (0: none), dev the device's id, notAnbernic a pair's chord.
    void bmapOpenForChord(int fd, int code, const bmap::DeviceId& dev, bool notAnbernic);
    bool screenChordKey(int fd, int code);           // the Switch Screen Button on this pad
    bool bmapKey(int fd, int type, int code, int value);   // while open: every key; true = taken
    void bmapInputLost(int fd);                      // inputEventsLost's part: what that pad held in the map
    int padModelCode(int fd, int code) const;
    void bmapTouchFrame();
    // Per-game labels (wiibmap53, NanoButtonLabels.h): the map opened from the Quick Menu's Button Map
    // row (the Quick Menu closes and the map opens over the game alone, single53), opened for one game in
    // Game Options > Button Labels straight in edit mode, and the edit mode itself (North in the map).
    bool bmapOpenHere(int fd, const bmap::DeviceId& dev, bool notAnbernic, bool overGame);
    void bmapOpenFromQuickMenu();
    void bmapOpenGameLabels(int sysIdx, const std::string& romPath);
    void bmapEditBegin();
    void bmapEditEnd(bool closeMap);
    void bmapEditCommand(int cmd);                   // a labels::Editor::Cmd
    void bmapEditNav(int navAction);                 // a bmap::NavAction in edit mode
    void bmapEditRebuild();
    void bmapEditSubmit(const std::string& typed);
    bool bmapEditStoreReady();                       // a label can be saved now, where the map was read from
    bool bmapEditKeyboardOpen() const;               // the editor's keyboard is up: its keys and touch are the keyboard's
    void bmapEditKeyboardDrop();                     // that keyboard gone at once, nothing submitted (bmapClose)
    std::string bmapGameTitle(const std::string& romPath);   // the title Nano's lists show for a game
    bool bmapQuickRowShown();                        // the Quick Menu's Button Map row shows (over a game, emulator or browser)
    // The Quick Menu's "<Emulator> Menu" row (parity item 21, NanoQuickEmuMenu.h): shown over an emulator whose
    // hotkey profile says menu_row (*name: the profile's name); chosen, the Quick Menu closes and the
    // platform runs the profile's menu action (nanoseam::runGameMenuAction).
    bool emuMenuRowShown(std::string* name);
    void emuMenuOpenFromQuickMenu();
    // Nano mode's pop-ups (NanoMenuPrompt.cpp, nano_systemui_plan.md 5.2): system_server asks for a
    // debugging confirmation, Nano shows it over whatever is in front and replies which button was
    // pressed. One at a time; every key but power and volume goes to it while it is up.
    nanoprompt::Dialog mPromptDlg;
    nanoprompt::Dialog mPromptLast;          // the last one answered: its answer again for a new seq
    nanoprompt::Layout mPromptLayout;        // as last drawn on the main panel, for touch
    bool mPromptLayoutValid = false;
    bool mPromptUp = false;
    bool mPromptRaise = false;               // overlayShow raises the layer for the pop-up alone
    bool mPromptStandalone = false;          // the layer is up for the pop-up alone (no XMB behind)
    bool mPromptOwner = false;               // this Nano is the one sys.gammaos.prompt.ready names
    bool mPromptHandedOff = false;           // the home handed pop-ups to the overlay (it is exiting)
    int mPromptFrames = 0;                   // frames drawn with the pop-up on a visible layer
    bool mPromptOtherScreen = false;         // the other panel shows the card: touch doesn't answer
    uint32_t mPromptReqSerial = 0xffffffffu;
    int64_t mPromptReadyCheckMs = 0;
    int64_t mPromptBusyId = 0;
    int64_t mPromptBusyMs = 0;               // when a request was last answered busy; 0: none waits
    std::set<int> mPromptSwallowUp;          // keys it took the press of: their release is dropped
    void promptPoll();
    void promptShow(int64_t id, int64_t seq);
    void promptOpen(const nanoprompt::Request& req, int64_t seq);
    void promptClose();
    void promptFinish();
    void promptReply(const std::string& v);
    const char* promptBusyReason();
    const char* promptCoveredReason();       // what hides a pop-up, one that is up too
    void promptBusy(int64_t id, int64_t seq);       // the reply "busy": looked at again soon
    void promptSetAside(const char* why);    // takes an up pop-up down unanswered (busy)
    void promptOnOverlayHidden();
    void promptHandoff();
    void promptPark();
    bool promptKey(int type, int code, int value);   // true = taken
    void promptTouchFrame();
    void renderPrompt();
    void renderPromptOtherScreen();
    void promptYield(const char* why);       // the Quick Menu opened over a pop-up: it waits (busy)
    // Passive banners (app toasts and notices, NanoMenuPrompt.cpp): never take the controller.
    nanoprompt::BannerSlot mBanner;
    uint32_t mBannerSerial = 0xffffffffu;
    int64_t mBannerCheckMs = 0;
    bool mBannerLayerShown = false;          // the parked layer is shown for a banner alone
    int64_t mBannerDrawnGen = 0;             // the banner that parked layer holds
    void bannerPoll(int64_t now);
    // "All 16 players are taken" (plan section 10.3, X3/NM-2): the translated notice for a controller that
    // starts waiting, from the slots file when slots_gen moves (NanoMenuPrompt.cpp). gammapad sends none.
    void waitingPadsPoll(int64_t now);
    // D-pad Acts As as gammapad says it (dpadaxis::kSaidKey); on Linux the session tells it (Launch.cpp).
    void dpadAxisPoll(int64_t now);
    PropEdge mDpadAxisEdge{dpadaxis::kSaidKey};
    int64_t mDpadAxisCheckMs = 0;
    // The browser controls' hint of the first time (CU-BROWSER-PADS), said the same way.
    PropEdge mBrowserHintEdge{browserpad::kHintSaidKey};
    static std::string browserHint(const std::string& layout);   // "" for no layout with a hint (NanoMenuButtonMap.cpp)
    extpads::WaitingAnnouncer mWaitingAnnouncer;
    PropEdge mWaitingEdge{nanoslots::names().slotsGen};
    int64_t mWaitingCheckMs = 0;
    int64_t mWaitingBannerGen = 0;           // each notice has its own (negative) generation: never a toast's
    std::string bannerText(const nanoprompt::Banner& b);
    void renderBanner();                     // over Nano's screens (not over the Quick Menu)
    nanoprompt::Rect drawBanner();           // returns the box drawn
    void bannerParkedTick();                 // the overlay parked behind an app
    // Show Touches / Pointer Location (parity-13, NanoTouchViz.h): drawn by Nano only where
    // the seam says so (Linux; Android's framework draws them). touchVizFrame is last in a
    // home/menu frame; touchVizParkedTick draws over a running game on the parked layer,
    // sharing its frame with the banner, from a read-only, ungrabbed touchscreen fd.
    nanotouchviz::Model mTouchViz;
    // Home/menu: each touchscreen's events (pollInput) gathered a report at a time, by fd.
    std::unordered_map<int, nanotouchviz::EvdevBatch> mTouchVizBatches;
    nanotouchviz::EvdevBatch mTouchVizParkedBatch;   // the parked reader's
    int      mTouchVizFd = -1;               // parked: the touchscreen, read-only, no grab
    nanotouch::TouchRange mTouchVizRange;    // its coordinates
    int64_t  mTouchVizScanMs = 0;            // the last failed search for it (retried every 5 s)
    bool     mTouchVizScanLogged = false;
    bool     mTouchVizLayerShown = false;    // touchVizParkedTick shows the parked layer
    bool     mTouchVizPending = false;       // a parked change not drawn yet (the 30/s cap)
    bool     mTouchVizBlocked = false;       // the parked layer can't be drawn now (the ring, no display)
    int64_t  mTouchVizBannerGen = 0;         // the banner in the last parked frame (0: none)
    int64_t  mTouchVizDrawMs = 0;            // parked draws capped at 30/s
    int64_t  mTouchVizSettingsMs = 0;        // the last read of the two settings
    bool     mTouchVizActive = false;        // either setting was on at the last check
    static constexpr int64_t kTouchVizFrameMs = 33;
    void touchVizSettingsTick();             // the two settings, once a second, where Nano draws
    void touchVizEvent(int fd, int type, int code, int value);   // pollInput: a touchscreen event
    void touchVizFeed(int fd);               // home/menu: the report's contacts (SYN_REPORT)
    void touchVizDropped(int fd);            // pollInput: SYN_DROPPED on fd
    void touchVizResync(int fd);             // pollInput: the drop on fd read to its end
    void touchVizGone(int fd);               // a removed device: its contacts are let go
    void touchVizSetupBatch(int fd, nanotouchviz::EvdevBatch& b);   // the panel's ranges and slots
    bool touchVizReadDevice(int fd, const nanotouch::TouchRange& range, nanotouchviz::EvdevBatch& b);   // the device's state into b (the parked fd only)
    bool touchVizReadSlots(int fd, const nanotouch::TouchRange& range, nanotouchviz::EvdevBatch& b, int slot, bool btn);   // the menu's fd: its own slot and BTN_TOUCH
    bool touchVizMap(const nanotouch::TouchRange& range, int rawX, int rawY, float& x, float& y);   // touchMapRaw, never the mouse's cursor
    void touchVizFrame();                    // draw over the current frame
    void drawTouchViz();                     // the discs / crosshairs / trails / bar
    void touchVizParkedTick();               // over a game, next to bannerParkedTick
    int  touchVizParkedFd();                 // the fd the parked wait also waits on, or -1
    void touchVizParkedClose();              // the parked reader goes (raise, settings off)
    int  touchVizWaitMs(bool& withTouch);    // the parked wait's timeout, and whether touch wakes it
    void renderParkedBanner();               // NanoMenuRender.cpp: one frame on the parked layer, noted only if it went out
    // The volume/brightness bar over a game (parity-08, platform/seams/Hud.h): the parked overlay
    // draws Nano's flat slider on the layer, as the banner does, for 1.5 s after the last step the
    // session took. mHudPark decides when it draws and goes (NanoHudPark.h, unit-tested).
    android::hudpark::Park mHudPark;
    android::hudpark::Retry mParkedRetry;    // a parked frame (banner, bar or dots) that did not go out
    bool mHudParkedDraw = false;             // drawing the parked frame: the flat slider, every theme
    void hudParkedTick();                    // NanoMenuRender.cpp, right after bannerParkedTick()
    bool renderParkedHud();                  // one parked frame: the banner (if up), then the bars; false: it did not go out
    void drawParkedHudBars();                // the bars in it, or in touchVizParkedTick's frame
    void hudShownTick();                     // the shown overlay: a session step sets the bar (90 frames)
    void hudApplyStep(int kind, int value);  // 0 volume (0-100), 1 brightness (1-255): the bar's state
    void hudBarsOff();                       // the parked bar's time is over: its flags cleared
    void bannerLayerRelease(bool hide);      // the parked layer is no longer the banner's
    bool quickMenuShowing() const;           // the Quick Menu is on screen (not a parked category)
    void bmapTick();
    void renderButtonMap();
    void bmapMigrateSetting();                       // Button Map, Switch Screen and Disc Swap Buttons off a hotkey's button, at start
    void gamepadTestOpen();                          // enter the live controller test screen
    void gamepadCalibOpen();                         // enter the analog calibration wizard
    void gpCaptureEvent(int fd, int type, int code, int value); // mirror a raw event -> maps
    bool gpScreenHandleKey(int code, int value);     // Test/Calib key handling (exit, wizard step)
    void renderGamepadTest();                        // draw the live controller test screen
    void renderGamepadCalib();                       // draw the calibration wizard
    void gpDialogBackdrop(float ap);                 // frosted-wave + dim, System-Update dialog chrome
    void gpDialogHeader(const char* title, int iconIdx, float ap); // icon + title + top/bottom dividers
    float gpAxisNorm(int absCode);                   // latest axis value normalised to [-1,1]
    // Full-screen HSV colour picker (all themes) - see the mCp* state block above.
    void colorPickerOpen(const Ps3SettingBinding* b, const std::string& curHex, int applyMode = 0); // enter the picker (mode 0 = RGB LED, 1 = theme accent, 2 = Background Colour)
    void renderColorPicker();                        // draw the Hue/Brightness field + preview + hints
    bool colorPickerHandleKey(int code, int value);  // confirm / cancel / saturation / hold-exit (press edges)
    void colorPickerTick();                          // per-frame cursor move from held d-pad / stick / hat
    void colorPickerApply();                         // write the chosen colour (RGB LED or theme accent)
    void applyRgbSolidColor(const std::string& hex, const Ps3SettingBinding* b); // shared vivid solid-colour apply
    void applyThemeAccentColor(const std::string& hex); // commit a "Custom..." theme accent (all themes) + persist + live-apply
    bool customAccentRGB(float& r, float& g, float& b) const; // parse mPs3ColorCustomHex -> 0..1 RGB; false if unset/bad
    std::string customAccentHex() const;             // the stored custom hex (or a sensible default) to seed the picker
    void gpCalibTick();                              // per-frame min/max capture for range steps
    void gpCalibNext(int dir);                       // advance/adjust the wizard (A / left / right)
    void gpCalibSave();                              // write cal_axis props + bump config_version
    void buildLaunchTargetAppSubmenu(Ps3Level& out);                              // Slide Launch Target step 1: pick an app
    void buildLaunchTargetActivitySubmenu(Ps3Level& out, const std::string& pkg); // Slide Launch Target step 2: pick an activity
    void buildMouseSubmenu(Ps3Level& out);           // Mouse Mode cursor-speed settings
    void buildRemapSrcSubmenu(Ps3Level& out, bool axis);  // button/axis remap source list
    void buildRemapTargetSubmenu(Ps3Level& out);          // target chooser for mRemapSrc
    void buildDevicesSubmenu(Ps3Level& out);              // capture-device multi-select
    void buildFfDeviceSubmenu(Ps3Level& out);             // vibration-device single-select
    void screenCalSliderPreview();                        // Screen Calibration: live slider preview
    void buildSlideDeviceSubmenu(Ps3Level& out);          // Slide Behaviour: trigger-device single-select
    void buildSlideEventSubmenu(Ps3Level& out);           // Slide Behaviour: trigger event/code single-select
    void buildDefaultBrowserSubmenu(Ps3Level& out);       // "Default Browser" single-select picker
    void buildBootToSubmenu(Ps3Level& out);               // "Startup Menu" picker: Default / a category / a game system
    void ps3HomeLanding();                                // a fresh home's place: the startup target, else Game's first row
    bool applyBootToTarget();                             // navigate to the saved startup target on a fresh build; true if it did
    void buildBlacklistSubmenu(Ps3Level& out);            // passthrough-blacklist button multi-select
    void buildSlideActionSubmenu(Ps3Level& out, bool up); // Slide Behaviour: multi-select of slide-down/up actions
    void buildComboSubmenu(Ps3Level& out);                // combo_map list editor (add-flow state machine)
    void buildAxisBtnSubmenu(Ps3Level& out);              // axis_btn list editor
    int mComboStage = 0; int mComboB1 = 0; int mComboB2 = 0;   // combo add-flow state
    int mAxbStage = 0;   int mAxbAxis = 0; int mAxbBtn = 0;    // axis_btn add-flow state
    std::string mRemapKey;        // remap prop being edited (remap_btn / remap_axis)
    bool mRemapAxis = false;      // axis (vs button) name table for the active remap picker
    int  mRemapSrc = 0;           // source code chosen, awaiting a target pick

    // --- Custom button-action editor (short/long press -> key/app/activity/prop/shell) ---
    // A polished capture-based flow: press the button to map, then bind its short
    // and long press to an action. Writes act_count/actN_* (global) or paN_act*
    // (per-app) which the gammapad daemon consumes.
    void buildActionMenu(Ps3Level& out);          // rule list for the active scope + Add
    void buildActionEdit(Ps3Level& out);          // short/long/hold/remove for mActionEditCode
    void buildActionTypeMenu(Ps3Level& out);      // action-type chooser for the active slot
    void buildActionKeyList(Ps3Level& out);       // pick a key/button target from the catalog
    void buildActionAppList(Ps3Level& out);       // pick an app to launch
    void buildActionActivityList(Ps3Level& out);  // pick an activity to launch
    void buildActionPerAppMenu(Ps3Level& out);    // pick an app for per-app scope
    // Per-App Actions' apps: the platform's (Linux: the emulator definitions, CU-W40-D5-6), else the
    // installed apps (loadInstalledApps), each with its picker label.
    std::vector<nanoplat::PadActionApp> perAppActionApps();
    void padOpenTick();   // Launch App on Linux: the home starts what padd asked for (CU-W40-D5-9)
    int64_t mPadOpenPolledMs = 0;
    void actionCaptureOpen(int purpose);          // full-screen live "press a button" capture
    void renderGamepadCapture();                  // draw the capture prompt screen
    void renderGamepadCaptureNds(float rx, float ry, float rw, float rh);  // DSi-themed capture chrome
    bool gpCaptureHandleKey(int code, int value); // latch the first press during capture
    void popToActionEdit();                       // pop pickers back to the edit level + rebuild
    std::string actScopePrefix();                 // prop prefix for the active scope
    bool actScopeForWrite();                      // makes the app's profile before its first rule; false (told) at the limit
    int  actProfileIndexForPkg(const std::string& pkg, bool create);
    void actReadRule(int code, int& hold, std::string& s, std::string& l);
    void actSetSlot(int code, int slot, const std::string& spec);  // slot 0=short 1=long
    void actSetHold(int code, int hold);
    void actRemove(int code);
    std::string actionSummary(const std::string& spec);   // human label for a "type=arg"
    std::string actButtonName(int code);                  // human name for a source/target code
    std::string actionAppLabel(const std::string& pkg);   // app label from mAppEntries (or perAppActionApps)
    int  mActionScopePa = -1;        // per-app profile index, -1 = global scope
    std::string mActionScopePkg;     // package for per-app scope ("" = global)
    int  mActionEditCode = 0;        // source code being edited
    int  mActionEditSlot = 0;        // 0 = short, 1 = long
    bool mGpCaptureActive = false;   // full-screen press-to-capture up
    int  mGpCapturePurpose = 0;      // 0 = source button, 1 = key target
    long mGpCaptureOpenMs = 0;
    std::string mActionListFilter;   // live text filter for the target pickers
    int  mActionListKind = 0;        // active picker: 0=key, 1=app, 2=activity
    bool actionFilterMatch(const std::string& label);  // case-insensitive substring
    void rebuildActionPicker();      // rebuild the active picker in place with the filter
    void actAddSearchRow(Ps3Level& out, GLuint ic, GLuint nm);  // Search/Clear rows for a picker
    void buildNotificationsSubmenu(Ps3Level& out);   // re-reads the live list, then builds
    void buildNotificationsLevel(Ps3Level& out);     // builds rows from the current mNotifs (no read)
    // One active notification, parsed from `dumpsys notification --noredact` only
    // while the Notifications submenu is open (mNotifs is cleared on close).
    struct NanoNotif { std::string key, pkg, title, text; };
    std::vector<NanoNotif> mNotifs;
    void readNotifications(std::vector<NanoNotif>& out);
    // Secondary (external) display on/off, in-memory like the QS tile (default on,
    // not persisted; the real state lives in DisplayManagerService).
    bool mSecondaryDisplayOn = true;
    void openPerformanceChooser();
    // Generic On/Off side chooser (mirrors openPerformanceChooser) so an in-place toggle (Quick
    // Resume, External Display) instead presents the same DSi list dialog with the current state
    // highlighted; applyThemeSetting(themeKey, sel) commits it (sel 0 = On, 1 = Off).
    void openOnOffChooser(const char* title, int iconIdx, bool currentOn, int themeKey);
    void openDpadAxisChooser();   // Quick Menu > Controller > D-pad Acts As (CU-DPAD-AXIS)
    // D-pad defaults (NanoDpadDefaults.h; CU-DPAD-AXIS-10 on). The rows show on a device with no left stick.
    bool dpadDefaultsRowShown() const;
    std::string dpadKeyOf(const std::string& romDir, const std::string& shortname, const std::string& entry) const;
    // Publishes a game's default with its launch (after its .romPath and .game) and notes it as the running one.
    static void dpadLaunchGame(const std::string& key, const std::string& disc, const std::string& romDir,
                               const std::string& package);
    std::string dpadAppValue(const std::string& package);   // an emulator opened with no game
    bool overlayKeptRunning(const std::string& package);    // kept behind the home, with a process
    std::string quickAppPackage() const;                    // the app behind the Quick Menu (quickAppBehind)
    bool dpadRunningGame(dpaddefault::Running* out) const;  // the running game's record, when it is that app's
    void dpadQuickResume(const std::string& qrRom, int sysIdx);   // Quick Resume's game, published again
    void openDpadDefaultChooser(bool game, const std::string& key, std::optional<dpadaxis::Mode> shipped);
    void applyDpadDefault(int sel);
    std::string dpadPlatformValue(const XmbSystem& sys) const;
    std::string dpadGameValue(const std::string& key, const std::string& disc, const std::string& romDir,
                              const std::string& package) const;
    bool mDpadDefaultGame = false;       // the chooser's target: a game's key, or a platform
    std::string mDpadDefaultKey;
    // ---- GammaShader (display post-process shader control) ----------------------
    // Mirrors the ShaderControl app, driving the persist.gammaos.shader.* props and,
    // for custom presets, the /data/media/0/GammaShader/.shader_param_meta (native ->
    // us) + .shader_params (us -> native) file contract. Everything is chooser/slider
    // driven - the user never types text.
    struct ShaderParam {
        std::string id;      // custom: param id (in .shader_params); builtin: prop suffix after persist.gammaos.shader.
        std::string label;   // display label
        float mn = 0, mx = 1, step = 0.01f, cur = 0, def = 0;
        int   dec = 2;       // decimals for display
        bool  isFile = false;// true = custom param written to .shader_params; false = a persist.gammaos.shader.<id> prop
    };
    std::vector<ShaderParam> mShaderParams;   // active shader's parameters (rebuilt on open / shader change)
    int    mShaderParamEdit = -1;             // mShaderParams index of the slider currently open, else -1
    float  mShaderParamOrig = 0.0f;           // value at open, for revert on cancel
    std::string mShaderParamsPreset;          // custom preset path the loaded meta belongs to
    long   mShaderMetaDeadlineMs = 0;         // poll .shader_param_meta until this uptime (after a preset/type change)
    std::string mShaderOptKey;                // discrete-option chooser: the prop key being edited
    std::vector<std::pair<std::string,std::string>> mShaderOptVals;  // (value,label) for the open opt chooser
    int    mShaderPendingTypeSel = -1;        // gs_menu_type index awaiting the custom-shader disclaimer accept
    bool   mShaderDisclaimerArm = false;      // open the custom-shader disclaimer dialog on the next frame
    void   openShaderDisclaimer();            // confirm dialog shown before switching to a custom shader
    void shaderApplyParamLive(int idx);       // write mShaderParams[idx] live (prop or .shader_params)
    void shaderResetActive();                 // reset the active shader's params to defaults
    void buildShaderSubmenu(Ps3Level& out);          // top-level GammaShader submenu (dynamic by type)
    void buildExternalDisplaySubmenu(Ps3Level& out); // Docked / Dual Screen / Mirror (the active one starred), the monitor's rows
    void externalDisplayTick();                      // per-frame: rebuild the open External Display list after an outside change
    std::string externalDisplayMode();               // docked / dual / mirror
    long mExtDisplayCheckMs = 0;
    std::string mExtDisplaySig;                      // what the open External Display list was built from
    // External Display > Output Resolution and Forget Monitor Resolutions (NanoMenuMonitorMode.cpp).
    // One `cmd display gammaos-monitor-mode` call at a time runs on a thread of its own;
    // monitorModeTick takes its result on the render thread. Theme keys: 68 the Output Resolution
    // chooser, 70 the Keep This Resolution? dialog.
    enum MonModeCall { MMC_NONE, MMC_LIST, MMC_TRY, MMC_KEEP, MMC_REVERT, MMC_AUTO, MMC_FORGET };
    void monitorModeRows(Ps3Level& out, int qa, bool forget);   // forget: Forget Monitor Resolutions, else Output Resolution (a monitor listed)
    std::string monitorModeSig();                    // what those rows show: the held mode, and whether a game runs
    bool monitorModeLocked() const;                  // a game runs: the mode is not changed under it
    void monitorModeOpen(int row);                   // a row chosen: 0 Output Resolution, 1 Forget
    bool monitorModeCall(int call, const std::string& args);   // false while another call runs
    void monitorModeTick();                          // per-frame: a call's result, the dialog's countdown
    void monitorOutputTick();                        // per-frame: the platform's held mode (Linux: its timers, a re-splash)
    void drmTakeSize();                              // mWidth/mHeight from the lit DRM display (readyToRun, a re-splash)
    void monitorModeResult(int call, bool ok, const std::string& out, long doneMs);
    void monitorModeChooser(const monmode::List& list);   // the side panel (theme key 68)
    void monitorModeChosen(int themeKey, int sel);   // a chooser's pick: Auto, or a mode to try
    void monitorModeAsk(const monmode::Trial& trial, long endMs);   // Keep This Resolution? (theme key 70), until endMs
    void monitorModeAnswer(bool keep);               // its answer; B, a close and the timeout revert
    void monitorModeRevert();
    void monitorModeBody(long nowMs);                // its text, with the seconds left
    bool monitorModeDlgGuard();                      // its first moments: input ignored, the cursor on Revert
    // A new resolution is being asked for, on trial or taken back (reading the list changes nothing).
    bool monitorModeChanging() const {
        return (mMonModeCall != MMC_NONE && mMonModeCall != MMC_LIST) || mMonTrialOpen || mMonModeRevertDue;
    }
    void screenDialogClear();                        // before this file's dialogs: nothing left of an earlier one
    std::mutex mMonModeMutex;
    int mMonModeCall = MMC_NONE;                     // the call running (render thread only)
    bool mMonModeDone = false;                       // its result is in (under mMonModeMutex)
    bool mMonModeOk = false;                         // it exited 0 (under mMonModeMutex)
    std::string mMonModeOut;                         // what it printed (under mMonModeMutex)
    long mMonModeDoneMs = 0;                         // when it returned, uptime (under mMonModeMutex)
    bool mMonModeRevertDue = false;                  // a revert asked for while another call ran
    std::vector<monmode::Mode> mMonModeChoices;      // the open chooser's modes, after its Auto row
    monmode::Mode mMonModeTried;                     // the mode the running try asks for
    bool mMonTrialOpen = false;                      // the Keep This Resolution? dialog is up
    long mMonTrialShownMs = 0, mMonTrialEndMs = 0;
    std::string mMonTrialNow, mMonTrialBack;         // its two modes, as the dialog says them
    // External Display > Main Screen, shown in Dual Screen with a monitor
    // (NanoMenuMonitorMode.cpp). One `cmd display gammaos-main` call at a time, on a thread of its
    // own; system_server holds the trial of the built-in screen as main screen. Theme keys: 71 the
    // Main Screen chooser, 72 Keep This Main Screen?.
    enum MainScreenCall { MSC_NONE, MSC_TRY, MSC_KEEP, MSC_REVERT };
    bool mainScreenRowsShown();                      // Dual Screen with a monitor in (nanoscreen::dualScreenRowsShown)
    void mainScreenRows(Ps3Level& out, int qa);      // Main Screen (action qa)
    std::string mainScreenSig();                     // what those rows depend on: the second screen and the main one
    std::string mainScreenNow();                     // sys.gammaos.display.main_now: monitor, panel or ""
    void mainScreenOpen();                           // the Main Screen row: its chooser (theme key 71)
    void mainScreenChosen(int sel);                  // 0 Monitor, 1 Built-in Screen (a trial)
    bool mainScreenCall(int call, const std::string& args);   // false while another call runs
    void mainScreenTick();                           // per-frame: a call's result, the dialog's countdown, the plug-in notice
    void mainScreenResult(int call, bool ok, const std::string& out, long doneMs);
    void mainScreenAsk(long endMs);                  // Keep This Main Screen? (theme key 72), until endMs
    void mainScreenBody(long nowMs);
    void mainScreenAnswer(bool keep);                // its answer; B, a close and the timeout revert
    int mMainTrialReasks = 0;                        // times the dialog went without an answer and was asked again
    const char* mMainAnswerWhy = nullptr;            // who answers, for the log: "timeout" from the countdown
    void mainScreenRevert();
    bool mainScreenDlgGuard();                       // its first moments: input ignored, the cursor on Keep
    // The main screen is being changed, on trial or changed back.
    bool mainScreenChanging() const { return mMainCall != MSC_NONE || mMainTrialOpen || mMainRevertDue; }
    std::mutex mMainMutex;
    int mMainCall = MSC_NONE;                        // the call running (render thread only)
    bool mMainDone = false;                          // its result is in (under mMainMutex)
    bool mMainOk = false;                            // it exited 0 (under mMainMutex)
    std::string mMainOut;                            // what it printed (under mMainMutex)
    long mMainDoneMs = 0;                            // when it returned, uptime (under mMainMutex)
    long mScreensSwapDoneMs = 0;                     // when a swap or a revert was last answered ok (render thread only)
    bool mScreensSwapWasRevert = false;              // that answer was a revert's (nanoscreen::swapScreensChangeMs)
    bool mMainRevertDue = false;                     // a revert asked for while another call ran
    bool mMainTrialOpen = false;                     // the Keep This Main Screen? dialog is up
    long mMainTrialShownMs = 0, mMainTrialEndMs = 0, mMainCheckMs = 0;
    std::string mMainNowSeen;                        // main_now at the last check (the plug-in notice)
    // A running game is held still while the main screen changes under it (dualcrash52, hold52,
    // nanoscreen::swapHoldAtTryResult). Nano suspends it as the swap is asked for (swapFreezeGame), and
    // its resume waits for the end of the hold: overlayPauseApp(false) leaves it to swapResumeLater
    // (a worker that waits out mSwapHoldUntilMs), and mainScreenTick when the Quick Menu is still up.
    // The hold ends at the swap's settling: the game runs through the Keep This Main Screen? countdown and is
    // held still again (swapRefreeze) before anything swaps the screens back under it: Nano's own revert
    // (mainScreenRevert) and the trial's end in system_server (swapArmRefreeze: a timer set where the swap's
    // answer arrives, so it fires with the overlay down too). A refreeze is the same state as the first
    // freeze: mSwapFroze under a menu that already paused the game, else a suspend with a waiting resume.
    // mSwapHoldUntilMs is in uptime ms, written by the render thread and read by that worker.
    void swapFreezeGame();                           // before the swap is asked for
    bool swapRefreeze(long holdUntilMs, const char* why);   // any thread: hold the game still again (or longer) until holdUntilMs
    void swapArmRefreeze(long atMs);                 // refreeze at atMs (0: never) with mSwapRevertHoldMs as the hold
    void swapDisarmRefreeze() { mSwapRefreezeAtMs.store(0); }
    void swapRefused();                              // the swap was not made: the game runs again at once
    void swapForgetTarget();                         // the held game is gone: no refreeze, no hold
    bool swapTargetGone(const overlaypause::Target& t);   // system_server says t ended and another app is in front
    void swapResumeLater(const overlaypause::Target& t);
    uint32_t swapResumeArmLocked(const overlaypause::Target& t);   // mSwapResumeMutex held: t's resume waits (wakes another's)
    void swapResumeWait(const overlaypause::Target& t, uint32_t gen);   // the worker for an armed resume
    bool swapResumeCancelLocked(const overlaypause::Target* keep);      // mSwapResumeMutex held: swapResumeCancel's work
    bool swapResumeCancel(const overlaypause::Target* keep);   // keep: the game suspended or resumed now; true: its own resume was cancelled
    bool swapHoldInForce();                          // the game is held: suspended for the swap, or its resume waits out the hold
    void swapLogSettleTiming(const std::string& pkg, bool runs);   // the settle-limit test's timing (TODO.md check 17)
    std::mutex mSwapResumeMutex;                    // guards the four below
    overlaypause::Target mSwapResumeTarget;           // the game a waiting resume is for
    bool mSwapResumePending = false;
    overlaypause::Target mSwapTarget;                 // the game held for this swap (empty: none), to hold again before the swap back
    std::atomic<bool> mSwapFroze{false};             // the game is suspended for a main screen change
    std::atomic<long> mSwapTryDoneMs{0};             // when system_server answered the swap
    // How long the game waits for the screens to settle after the answer: persist.gammaos.nano.swap_settle_ms
    // (nanoscreen::swapSettleMs), read once when the swap is asked for. Every hold takes this, not the constant.
    std::atomic<long> mSwapSettleMs{nanoscreen::kSwapAfterTryMs};
    std::atomic<long> mSwapAskedMs{0};               // when this swap was asked for (timing log only)
    std::atomic<long> mDisplaySizeChangedMs{0};      // when display 0's logical size last changed (timing log only)
    std::atomic<int64_t> mSwapHoldUntilMs{0};
    std::atomic<int64_t> mSwapRefreezeAtMs{0};       // when the timer holds the game still again (0: not armed)
    std::atomic<int64_t> mSwapRevertHoldMs{0};       // until when that refreeze holds it (the swap back and kSwapAfterRevertMs)
    std::atomic<uint32_t> mSwapResumeGen{0};         // a new suspend or resume cancels a waiting resume
    void buildShaderParamsSubmenu(Ps3Level& out);    // the active shader's parameter rows
    void buildShaderBrowser(const std::string& path, Ps3Level& out);  // custom-preset file browser
    void shaderOpenBrowserDefault();                  // open the browser at the RetroArch subfolder for the active type (still traversable up)
    void shaderSelectPreset(const std::string& path);                 // point the shader loader at a custom preset (SF reads it in place) + arm meta poll
    void shaderChooseType(int sel);                  // pick a shader type (custom ones ask first)
    void openShaderOptChooser(const std::string& spec); // discrete-option chooser (key|opts|title)
    std::string shaderOptCurrentLabel(const std::string& spec); // display label of a shader-opt row's current value
    void openShaderParamSlider(int idx);             // live slider for mShaderParams[idx]
    void shaderApplyType(int sel);                   // commit a shader-type selection (enable+type) + rebuild
    void shaderLoadParams();                          // populate mShaderParams for the active shader
    void loadShaderParamMeta();                       // read .shader_param_meta (+ overlay .shader_params) into mShaderParams
    void writeShaderParams();                         // rewrite .shader_params from mShaderParams (custom)
    void shaderSaveOverrides();                       // save the preset's differing values in its .params/*.ovr (9.6)
    std::string shaderCurType();                      // active shader type ("" when disabled)
    bool isCustomShaderType(const std::string& t);    // true for custom/custom-vk/custom-gl
    std::string shaderTypeLabel();                    // friendly label of the active shader for the menu row
    void shaderRebuildOpenLevel();                    // rebuild the open GammaShader/Params level in place (keep cursor)
    void shaderMetaTick();                            // per-frame: pick up custom .shader_param_meta once SF publishes it
    void shaderCompileStart();                        // the custom-preset compile driver, where Nano launches it (W40-D6c)
    void shaderPresetWatch();                         // no driver (Android): a preset changed by another route takes its saved values (9.6)
    void quickKillApps(bool includeForeground, overlaypause::Release release = overlaypause::Release::kNone);   // release: the game's pause, let go after the sweep
    void overlayKillAll();   // Quick Menu Kill All Apps (overlay): hard-stop every app incl the game, no relaunch
    void buildRecentSubmenu(Ps3Level& out);
    void buildAppSubmenu(Ps3Level& out);
    void buildPinnedAppsSubmenu(Ps3Level& out);            // the pinned-apps list (resolved PS3_APP rows)
    void buildCollectionsSubmenu(Ps3Level& out);            // the list of collections + New Collection...
    void buildCollectionSubmenu(int colIdx, Ps3Level& out); // one collection's games (resolved PS3_ROM rows)
    void buildFavoritesSubmenu(Ps3Level& out);              // the global favourites list (resolved PS3_ROM rows)
    void buildHiddenGamesSubmenu(Ps3Level& out);            // Game Settings > Hidden Games (PS3_HIDDEN_GAME rows)
    // Game Systems editor (dynamic systems config). The list screen shows every
    // configured system (enabled + disabled) with enable/disable + reorder; later
    // phases add the per-system editor, folder picker, and icon grid.
    void buildCatOrderList(Ps3Level& out);      // the "Home Categories" editor screen (declared here where Ps3Level is defined)
    void buildCatItemVisibilityList(const std::string& catId, Ps3Level& out);   // one category's static submenu rows, each Shown/Hidden (ITEM_HIDE screen)
    void buildGameSystemsList(Ps3Level& out);
    void gsToggleSystem(int sysIdx);            // flip enabled, persist, rebuild
    void gsToggleEsdePlatform(int id);          // the switch of Applications or Recently Played
    void gsReorderSystem(int sysIdx, int dir);  // move a system up (-1) / down (+1)
    void loadRomCacheForSystem(XmbSystem& sys); // reload a system's cached ROM list (DE)
    // Per-system editor: name/exts/tint/launch type+core+package+args.
    void buildGameSystemEditor(int sysIdx, Ps3Level& out);
    void gsEditField(int field);                // A on an editor field row -> open OSK / chooser
    void gsRefreshStackLevels();                // rebuild any GS list/editor levels on the stack after an edit
    // The systems read again from nano_systems.json, and the Game Systems screens and game lists open
    // now or kept to return to (Quick Menu, Applications) following their system to its new place.
    void gsReloadSystems();
    void gsFollowSystems(std::vector<Ps3Level>* stack, const std::vector<std::string>& oldIds);
    // The card's systems are about to replace the list: says so, and has them loaded at once
    // (mGsReloadAsked) also with the Game Systems screens open. A change made now would be lost.
    bool gsSystemsLoading(bool quiet = false);
    bool mGsReloadAsked = false;
    void gsOpenLaunchTypeChooser();             // side-panel chooser (theme key 20)
    void gsOpenTintChooser();                   // colour-swatch chooser (theme key 21)
    void gsOpenResetConfirm();                  // Cancel / Reset-to-default chooser (theme key 22)
    void gsOpenScraperChooser();                // per-system scraper override (theme key 24)
    void gsEditScraperCred(bool masked);        // per-system scraper credential override via OSK
    bool resetSystemToBuiltinDefaults(int sysIdx);  // restore a built-in's config from kXmbSystemDefs
    int mGsEditIdx = -1;   // mXmbSystems index currently open in the editor (for chooser/OSK writeback)
    int mGsRemoveSrcIdx = -1;  // scan-source index awaiting a remove-confirm (dialog theme key 45)
    std::string mGsAddFolderPath;   // folder awaiting This Folder Only / Include Subfolders (key 61)
    void gsFolderAdd(const std::string& path, bool subfolders);
    float mGsTintOrigR = 1.0f, mGsTintOrigG = 1.0f, mGsTintOrigB = 1.0f;  // exact tint at chooser open (cancel restore)
    int  ps3TopScreenKind() const { return mPs3Stack.empty() ? 0 : mPs3Stack.back().screenKind; }

    // ---- Icon grid picker: the RetroArch 849-icon chooser ----
    std::vector<std::string> mIconGridNames;   // all icon names (no .png), loaded once
    std::vector<int>         mIconGridFiltered;// indices into mIconGridNames matching the filter
    std::string              mIconGridFilter;  // current OSK substring filter (lowercased)
    int    mIconGridCursor = 0;                // index into mIconGridFiltered
    int    mIconGridTop = 0;                   // first visible row (scroll)
    float  mIconGridAnim = 0.0f;               // open fade-in 0->1
    std::map<int, GLuint> mIconGridThumb;      // nameIdx -> glass bevel nmap (downscaled 64x64)
    std::vector<int>      mIconGridLru;        // LRU order of cached nameIdx (evict past the cap)
    void   loadIconGridNames();                // enumerate the bundled 849-icon set once
    void   applyIconGridFilter();              // rebuild mIconGridFiltered from mIconGridFilter
    void   openIconGridPicker();               // push the grid screen for mGsEditIdx
    void   closeIconGridPicker();              // free thumbnails + grid nav state
    GLuint iconGridThumb(int nameIdx);         // get/generate the cached glass bevel for a name
    void   renderIconGridPicker();             // draw the grid (called from renderPs3Xmb)
    void   iconGridNav(int dx, int dy);        // 2D cursor movement
    void   iconGridSelect();                   // assign the highlighted icon to the system
    void   iconGridResetCache();               // drop all thumbnail textures
    void   glassScratchFree();                 // release the half-res glass icon scratch FBO (parked overlay)
    void   gsOpenIconFilePicker();             // open the file browser to import a PNG or JPEG icon (folder-picker target 9)
    void   gsIconFileSelect(const std::string& path); // save the chosen image in nano_user_icons and set a file: iconRef

    // ---- Emulator catalog (Daijishou platform configs, NanoMenuPS3EmuCatalog.cpp) ----
    using EmuCatEntry = nanosys::CatalogEntry;
    std::vector<EmuCatEntry> mEmuCatalog;      // all players across all bundled platforms (loaded once)
    std::string mEmuPickFilter;                // current emulator-picker substring filter
    void loadEmuCatalog();                     // parse the bundled Daijishou JSONs once
    static std::vector<std::string> emuCatalogFiles();   // their paths: the user's, else the image's
    struct EmuCatalogWork;                     // the parse, which the startup worker begins (BOOT-1500)
    std::shared_ptr<EmuCatalogWork> mEmuCatalogWork;
    std::function<void()> emuCatalogAhead();   // the worker's part of it, to be called there
    void buildEmulatorPicker(Ps3Level& out);   // build the filtered emulator list screen
    void gsOpenEmulatorPicker();               // open the emulator chooser for mGsEditIdx
    std::string emuPlatformFor(const XmbSystem& sys);   // the catalog platform a system plays ("" = none)
    std::vector<int> emuPlatformChoices(const std::string& uid, bool& noneReady);   // its runnable emulators
    int emuAutoAddPick(const std::string& uid, const std::vector<int>& ready, int fallback);  // the image default's entry when ready, else ready[0], else fallback
    std::vector<nanosys::Player> emuPlatformPlayers(const std::string& uid, std::vector<int>* catIdx);
    std::map<std::string, std::string> emuPlatformExts() const;   // each catalog platform's file types, by its id
    bool emuEntryUsable(const XmbSystem& launch, const std::set<std::string>& installed);
    std::string emuEntryLabel(int catIdx) const;   // a catalog emulator's picker name
    void emuPickerSearch();                    // the picker's search OSK
    void emuPickerOpenPlatform(const std::string& uid);   // add-system picker: a platform's emulators
    void applyEmulatorChoice(int catIdx);      // apply a catalog entry (edit, or add a new system)
    void gsEmulatorChosen(XmbSystem& s);       // OA-55 Q15: an emulator chosen enables s on this device
    void applyEmuEntryToSystem(XmbSystem& s, const EmuCatEntry& e);  // set launch fields from a catalog entry
    std::string gsIconRefForPlatform(const std::string& platformId, const std::string& platformDisplay);
    bool mGsAddMode = false;                    // emulator picker opened to create a NEW system
    // Game Options > Emulator: games that open with another emulator than their system's, keyed by
    // the game's path (NanoMenuPS3EmuCatalog.cpp). label is the picker row, amArgs the catalog entry.
    struct GameEmulator { std::string label; std::string amArgs; };
    static std::string gameEmuKey(const std::string& romPath);   // a game's key in mGameEmus
    std::map<std::string, GameEmulator> mGameEmus;
    bool mGameEmusLoaded = false, mGameEmusLoadErr = false;
    // Both Nano processes write the file: each load-change-save holds its lock (nanosys::FileLock on
    // gameEmusLockPath()), and reads the file again under it (readGameEmulators) before the change.
    static std::string gameEmusLockPath();
    void loadGameEmulators();   // readGameEmulators under the lock
    void readGameEmulators();   // the caller holds the lock
    bool saveGameEmulators();   // the caller holds the lock; false: not saved
    int64_t mGameEmusStamp = -1;   // the file's, at this process's last load or save
    // OA-55 Q5: a shipped build's store-mode game picks (ES-DE's labels) imported once, then never read.
    bool mGameEmusImportPending = false;          // the import waits for the store's card
    // Keys picked on this device while it waits, kept in the file too, so both Nano processes keep them.
    std::set<std::string> mGameEmusChosenHere;
    // Its passes: after the first, the gamelists left to read (one could not be), kept in the file too.
    nanosys::LabelImport mGameEmusImportPass;
    bool mGameEmusImportWaits = false;            // put off while the store's systems or games are read
    void gameEmusImportDecide(bool done);
    void gameEmusImportLabels();
    bool gameEmusImportBusy() const;              // the store's systems or games are being read
    const GameEmulator* gameEmulatorFor(const std::string& romPath);
    bool setGameEmulator(const std::string& romPath, const GameEmulator* emu);   // nullptr = the system's; false: not saved
    bool setGameEmulators(const std::vector<std::string>& romPaths, const GameEmulator* emu);   // one save for all
    bool applyGameEmulator(const std::string& romPath, XmbSystem& s);   // give s the game's emulator, if set
    // OA-38: a launch whose emulator cannot run here starts with this platform's image default for
    // its system instead, for that launch only; the pick is kept. The defaults are the device's store
    // (nano_emu_defaults.json, keyed by the system's ROM folder or id), read once.
    using EmuDefault = nanosys::ImageDefault;   // {coreSo, package, intent}; looked up by nanosys::findImageDefault
    std::map<std::string, EmuDefault> mEmuDefaults;
    bool mEmuDefaultsLoaded = false;
    void loadEmuDefaults();
    // The image's default emulators, from the image itself: the platform's definitions (Linux's
    // "defaults" lists, Emulators::imageDefaults), else the build's systems (nano_systems.json,
    // Android's), else Nano's built-in table; *from says which. It seeds the store above, and a system
    // Nano adds by itself takes its emulator from it (autoAddDefaults, PARITY.md PA-313), not from the
    // store, which an older image may have written.
    static std::map<std::string, EmuDefault> imageEmuDefaults(const char** from);
    std::map<std::string, EmuDefault> mAutoAddDefaults;
    bool mAutoAddDefaultsRead = false;
    const std::map<std::string, EmuDefault>& autoAddDefaults();   // imageEmuDefaults, read once, at the first add
    bool emuCanRun(const XmbSystem& s);       // the launch guard's test: its core, or its app
    // The stored image default's launch fields for s's system into *d; the key it is stored by, "" = none.
    std::string emuDefaultFields(const XmbSystem& s, XmbSystem* d);
    bool emuApplyDefault(XmbSystem& s);       // s's launch fields become its default, when that can run
    // ... or, for sys made by the emulator catalog, its platform's first catalog emulator that can run.
    bool emuApplyCatalogFirst(XmbSystem& s, const XmbSystem& sys);
    // The launch sites' fallback, asked only when s's emulator cannot run here (emuCanRun false): this
    // launch takes its default, else (gameEmu: s carries the game's own pick) the system's emulator
    // when that can run, else (a custom system) its catalog's first that can. sys: s's system, if known.
    enum class EmuFallback { None, ImageDefault, SystemOwn, CatalogFirst };
    EmuFallback emuLaunchFallback(XmbSystem& s, const XmbSystem* sys, bool gameEmu);
    bool emuDefaultsStored();                 // the store exists (seeded), readable or not
    bool emuDefaultsSave(const std::map<std::string, EmuDefault>& defaults);
    int recentSystemIndex(const XmbRecentEntry& re) const;   // the system a recent entry belongs to, -1 if none
    // Gives re the emulator it starts with now (nanosys::recentLaunch). True when it is the game's own pick.
    bool recentTakeEmulator(XmbRecentEntry& re);
    void openGameEmulatorPicker(int sysIdx, const std::string& romPath);
    std::string mGameEmuRom;                    // the game the emulator picker is open for
    // Game Options (the ES-DE gamelist's Select): one game's settings as a menu level.
    void openGameOptions(int sysIdx, int romIdx);
    void buildGameOptions(Ps3Level& out);
    int mGameOptSys = -1, mGameOptRom = -1;     // the game Game Options is open for
    std::string mGameOptPath;                   // its path, which finds it again after a rename re-sorts its list
    bool gameOptResolve();                      // re-point mGameOptRom at mGameOptPath; false once it is gone
    static bool isGameOptionsLevel(const Ps3Level& lvl);
    void gsearchLeaveGameOptions();
    void esdeToggleFavoriteRom(const std::string& rom, int sysIdx = -1);
    std::unordered_set<int> mEsdeGamelistParsed;   // systems whose ES-DE gamelist has been read once
    bool esdeOpenGameOptions();                 // the focused gamelist game's Game Options
    void esdeOpenGameSettings(int page);        // ES-DE start menu: 0 = focused platform, 1 = game systems, 2 = scraper
    std::string esdeMenuPlatformLabel();

    // ---- Add / remove custom systems ----
    void gsAddSystem();                        // "Add New System" -> emulator picker in add mode
    void gsAddBlankSystem();                   // create a blank custom system + open its editor
    void systemMadeHere(XmbSystem& s);         // OA-56: a new system; this device's own unless a card is in use
    // ES-DE-style bulk import: scan the chosen ROMs root's immediate subfolders, match each name to
    // an emulator-catalog platform (via the folder-alias table), and add every match that actually
    // holds a ROM as a system + scan source in one pass. Shows an "Added N systems" summary.
    // The blocking folder probe runs on a detached worker (a slow NAS/FTP root must never freeze the
    // render thread and trip the watchdog); the render thread applies the results in gsAutoAddTick().
    // quiet: after an ES-DE move, no messages unless a system is added, existing systems' folders kept.
    void gsAutoAddFromRoot(const std::string& root, bool quiet = false);
    void gsAutoAddTick();                       // render thread: apply the worker's matched folders
    struct BulkAddCand { std::string folder; int catIdx = -1; };
    std::mutex               mBulkAddLock;
    std::vector<BulkAddCand> mBulkAddResults;   // worker output (guarded by mBulkAddLock)
    std::atomic<bool>        mBulkAddScanning{false};  // a scan is in flight (blocks re-entry, shows UI)
    std::atomic<bool>        mBulkAddDone{false};      // worker finished; results ready to apply
    bool                     mBulkAddQuiet = false;    // this scan is gsAutoAddFromRoot's quiet one
    std::string              mBulkAddNextRoot;         // a folder the user picked during a quiet scan, run after it
    std::string              mBulkAddNextQuietRoot;    // a quiet card scan asked for during the user's scan, run after it
    void gsRemoveSystem(int sysIdx);           // remove a custom system + its caches
    void gsOpenRemoveConfirm(int sysIdx);      // Cancel / Remove confirm chooser

    // ---- Native raw-path folder picker for scan sources ----
    std::string mGsFolderPath;                 // current folder-browser path ("" = storage roots)
    void buildScanFoldersScreen(Ps3Level& out);// the system's scan-source list (+ Add Folder)
    void gsOpenScanFolders();                  // open the scan-folders screen for mGsEditIdx
    void buildFolderBrowser(const std::string& path, Ps3Level& out);  // raw-path browser
    std::string folderShownPath(const std::string& path);   // a folder as the user knows it: its storage's name, then the rest
    // Names of the live /mnt/shares/<n> mounts. const because it only reads the kernel mount table,
    // which lets the const media-root scanners call it to filter shares out of the /storage listing:
    // shares are bind-mounted there so apps can open them by path, so they would otherwise be
    // enumerated a second time and shown as memory cards.
    std::vector<std::string> mountedShareNames() const;
    void gsFolderSelect(const std::string& path); // add a folder as a rawpath scan source
    void esdeMediaFolderSelect(const std::string& path);   // persist.gammaos.nano.esde.mediadir (folder-picker target 10)
    void esdeMediaFolderApply(const std::string& p);       // switch the media folder now
    std::string mPendingEsdeMediaDir;                      // picked folder awaiting the copy question ("@default" = default)
    // RetroArch's config and every folder of the user's own setup in one folder
    // (persist.gammaos.retroarch.dir, "" = RetroArch's defaults), set by Move Emulator Files.
    void retroarchFolderFinish();
    bool retroarchFolderRewrite();                         // worker: point RetroArch's configs at mFileJobTo
    static std::string retroarchConfigFile();              // the retroarch.cfg launches pass to RetroArch (NanoRaConfig.h)
    static void retroarchConfigWatchStart();               // publishes it for RootWindowContainer
    // Points RetroArch's configs at its folder on the card again where a session that could not
    // read them saved its internal defaults (worker thread): once a boot (tried again at the next
    // home start or mount until it could be done), after a move until a RetroArch session left them
    // right, and (force) whenever asked.
    static void retroarchHealStart(bool force);
    static bool esdeStoragePath(const std::string& p);   // user storage (/storage, /mnt/media_rw, ...), no ".."
    static std::string rawStoragePath(const std::string& p);   // /storage path -> its backing path (/data/media/0, /mnt/media_rw)
    static std::string retroarchDirRaw();                  // the RetroArch Folder's backing path ("" = default)
    // A folder copy (files already at the destination are kept) on a worker behind the scraper's
    // progress modal; fileJobTick finishes it on the render thread. Kind 1 = ES-DE media folder,
    // 2 = RetroArch folder. The engine is NanoFileJob.cpp (its Pair says what each field does).
    using FileCopyPair = nanofilejob::Pair;
    using FileConflict = nanofilejob::Conflict;
    std::vector<FileConflict> mFileJobConflicts;           // the last move's (render thread once it ended)
    std::string mFileJobBackupRoot;                        // where they are
    std::vector<int> mFileJobFailedGroups;                 // groups kept as they were (relocation failed, or a problem)
    std::vector<nanofilejob::GroupProblem> mFileJobProblems;   // why, for a move of emulator files (groupsApart)
    bool mFileJobAllOut = false;                           // and every one of them was left as it was
    std::vector<std::string> mFileJobStopPkgs;             // closed before the job's files are copied
    bool mFileJobCommitted = false;                        // a move past its copy: no cancelling it now (under mScrapeMutex)
    bool mFileJobIncomplete = false;   // a move whose backup or deletion stopped part way (under mScrapeMutex)
    bool mFileJobEarlierCut = false;   // the card had the marker of a move that was cut short (under mScrapeMutex)
    size_t mFileJobKeptCut = 0;        // copies of such a move that went to the backup (under mScrapeMutex)
    int64_t mFileJobBeatMs = 0;        // when the job last got on (elapsed ms, under mScrapeMutex)
    bool fileJobRelocate(int group);                       // worker: point a group's program at the copy
    bool fileJobRewrites(int group, const std::string& dst) const;   // worker: a settings file that changes with it
    // Move ES-DE / Emulator Settings to microSD (NanoSdMove.cpp).
    static std::string sdCardRoot();
    void esdeMoveOffer();
    void esdeMoveStart();
    void esdeAddCardSystems();                 // systems for the ES-DE ROM folder's system folders Nano has none for
    void emuMoveOffer();
    void emuMoveStart();
    void sdMoveFinish(int kind, bool cancelled, int failed);
    void sdMoveConflictDialog(int kind, const std::string& problem);   // the clashes of a move, and what to do with them
    void sdMoveConflictChoice(int sel);
    void openConfirmDialog(int key, const char* title, const std::string& body, const char* yes);
    void retroarchMovePairs(const std::string& to, const std::string& backup, int group, std::vector<FileCopyPair>* pairs);
    std::string mSdMoveRoot, mSdMoveCard, mSdMoveOldScrapeDir;
    std::vector<std::string> mSdMoveUnmapped;              // data of games in no system folder
    std::map<std::string, std::string> mSdMoveEmuDirs;     // emulator -> its new folder
    std::vector<int> mSdMoveLeftOnCard;                    // emulators whose folder is on the card already (left there)
    int mSdMoveConflictKind = 0;
    bool mSdMoveOverwriteEsde = false, mSdMoveOverwriteRa = false, mSdMoveRaIncluded = false;
    int  mFileJobKind = 0;
    std::string mFileJobFrom, mFileJobTo;                  // the folder setting's old and new value
    bool fileCopyStart(int kind, const char* title, std::vector<FileCopyPair> pairs);
    void fileCopyThreadFunc(std::vector<FileCopyPair> pairs);
    void fileJobTick();
    // BIOS installer (NanoBiosInstall.cpp): the files the emulators use (NanoBiosCatalog.cpp), found
    // by content in a chosen folder and copied where each emulator reads them, never over a file.
    // Strings in the rows are English keys (trDyn them); report lines come translated.
    struct BiosDialogFile { std::string name, sha1, desc; };            // one version of a file
    struct BiosDialogRow {                                                // one line of the dialog
        bool required = false; std::string qualifier;                     // "" or e.g. "Famicom Disk System games"
        std::string system, emulators;                                    // "Saturn", "Beetle Saturn"
        std::vector<BiosDialogFile> recommended;                          // shown in the row (1..n files)
        std::vector<BiosDialogFile> alternates;                           // the Alternates dialog (empty = no link)
        std::string note;                                                 // e.g. "Free download from Sony, ..."
        std::string id;                                                   // the catalogue row ("ps2")
        int section = 0;                                                  // 0 required, 1 for some games, 2 optional
    };
    std::vector<BiosDialogRow> biosDialogRows() const;                    // listed rows: required, then optional
    std::string biosNeedNothingLine() const;                              // "PSP, Xbox, ... need no BIOS."
    // All Supported Files: the whole catalogue by system, as in BIOS.md. These come translated.
    struct BiosAllFile { std::string name, size, check, how; };          // check: SHA-1 or the matching rule
    struct BiosAllGroup { std::string system, emulators; std::vector<BiosAllFile> files; std::string note; };
    std::vector<BiosAllGroup> biosAllFiles() const;                       // the complete catalogue, same order as BIOS.md
    std::string biosAllFilesIntro() const;                                // the top paragraph
    bool biosInstallStart(const std::string& folder);                     // async; false if one is running
    using BiosInstallProgress = nanobios::InstallProgress;
    BiosInstallProgress biosInstallProgress();                            // thread-safe snapshot
    void biosReinstallFromManifest();                                     // async; after an emulator-files move
    std::string biosDefaultFolder() const;                                // the card's "bios" folder if it exists, else ""
    void biosInstallCancel();                                             // stops a running install (Vita3K finishes its own)
    using BiosShared = nanobios::InstallShared;   // the worker's state, shared with its thread (NanoBiosWorker.h)
    std::shared_ptr<BiosShared> mBios = std::make_shared<BiosShared>();
    std::mutex& mBiosMutex = mBios->mu;                                   // guards mBiosBusy
    bool& mBiosBusy = mBios->busy;
    bool mBiosStartupChecked = false;
    // No `this`: raConfig is retroarchConfigFile() when the run was asked for.
    static void biosWorker(std::shared_ptr<BiosShared> sh, std::string folder, bool fromManifest, std::string raConfig);
    void biosStartupTick();                                               // render thread: a reinstall left pending by an exit
    void mouseModeHomeGuard();                 // gammapad mouse mode off whenever the home is the foreground
    int64_t mMouseGuardMs = 0;                 // its once-a-second throttle (uptime)
    void gsRemoveScanSource(int srcIdx);       // drop a scan source from the edited system
    void gsDisableDefaultFolder(const std::string& alias);  // remove a default scan folder (alias) from the edited system
    void gsEnableDefaultFolder(const std::string& alias);   // restore a previously-removed default scan folder
    void invalidateSystemScan(XmbSystem& sys);              // drop its cache and any scan from before
    void gsAfterScanFolderChange(XmbSystem& sys);           // re-scan + persist + rebuild after a scan-folder edit
    void gsOpenRemoveScanSourceConfirm(int srcIdx);  // Cancel / Remove Folder confirm for a scan source
    const char* menuYAction() const;   // the Y button's action on the focused settings row, for its prompt
    // A folder row (Scan Folders, music / photo / video folders): its value ("Default, 12",
    // "Removed", "Subfolders") shows in the DSi and Minima lists. So does a Programs row's (its size or state).
    static bool ps3FolderRowKind(int kind) {
        return kind == PS3_GS_SCANSRC || kind == PS3_GS_DEFFOLDER || kind == PS3_GS_DEFFOLDER_OFF ||
               kind == PS3_MUSIC_FOLDER_ROW || kind == PS3_PHOTO_FOLDER_ROW || kind == PS3_VIDEO_FOLDER_ROW ||
               kind == PS3_PROG_ROW;
    }
    void drawXmbYPrompt();             // the XMB theme's prompt for it

    // ======================= File Explorer (Settings > File Explorer) =======================
    // A controller-first file manager that reuses the folder-picker navigation (opendir/readdir,
    // storage roots, ".." up) but lists files AND folders, and exposes Copy/Move/Delete/Rename/
    // Information through the shared XMB X/Triangle side menu (openXmbOpt). Implementation in
    // NanoMenuFileExplorer.cpp. Long-running copy/move/delete run on a detached worker (feOpWorker)
    // so the render thread never blocks (see nano_render_thread_blocking).
    std::string mFeBrowsePath;                  // current explorer directory ("" = storage roots)
    std::string mFeClipPath;                    // pending Copy/Move source (empty = clipboard clear)
    bool        mFeClipMove = false;            // true = Move (cut), false = Copy
    std::string mFeDeleteTarget;                // path awaiting the delete confirm (dialog themeKey 30)
    std::string mNanoUninstallPkg;              // pkg awaiting the uninstall confirm (dialog themeKey 31)
    std::string mNanoUninstallPending;          // pkg being uninstalled: the "Uninstalling..." dialog stays up until it is gone
    // Media option-menu real delete: files to unlink once the Cancel/Delete confirm (dialog themeKey 43)
    // is accepted, plus which library to rescan afterwards. lib: 0=video, 1=photo, 2=music.
    std::vector<std::string> mMediaDelPaths;
    int mMediaDelLib = -1;
    int mMusicDelPlIdx = -1;   // playlist index pending Delete-Playlist confirm (dialog themeKey 46)
    int mVideoDelPlIdx = -1;   // pending Delete-Playlist confirm for a video playlist (themeKey 47)
    int mPhotoDelPlIdx = -1;   // pending Delete-Playlist confirm for a photo playlist (themeKey 48)
    // Async copy/move/delete: the worker holds its OWN shared_ptr to this result block and touches
    // ONLY the block + value-captured paths (never `this`), so a teardown mid-op cannot use-after-free.
    // feTick polls done and reaps. One op at a time (mFeOp non-null = busy).
    struct FeOp {
        std::atomic<bool> done{false}; std::atomic<bool> ok{false}; int kind = 0; std::string name;
        std::string src, dst;   // what it reads and where it writes ("" = nowhere else), set before the worker starts
        nanoarc::Progress prog;   // progress + Cancel shared with the worker (not for a rename)
        std::string result;       // the text to show, written before done; copy, move, delete and rename: only why they were refused
        bool cancelled = false;   // copy, move, delete: ended by Cancel; written before done
        std::atomic<bool> kept{false};       // copy, move: CopyIo::kept
        std::atomic<int64_t> aliveMs{0};     // copy, move, delete: when it last got on
        // feTick's own, never the worker's:
        int64_t startedMs = 0, shownMs = 0;   // copy, move, delete; when feTick opened the dialog
        bool onShare = false;          // reads or writes a network share, whose server may not answer
        int64_t cancelMs = 0;          // when the player chose Cancel; 0: not
    };
    std::shared_ptr<FeOp> mFeOp;
    void feShowProgress(const char* title);   // mFeOp's progress dialog
    // The Information page's facts, read by a worker; shown: the body it was opened with.
    struct FeInfo { std::atomic<bool> done{false}; std::string shown, body; };
    std::shared_ptr<FeInfo> mFeInfo;
    void feInfoTick();
    // mediaRemove's deletes on a network share: one worker at a time (non-null = busy, as mFeOp), the rest
    // waits in mFeRemoteDel.
    std::shared_ptr<fexp::ShareDelete> mFeRemoteJob;
    std::vector<std::string> mFeRemoteDel;
    std::set<std::string> mMpShareDel;   // of these, the music player's own: mpDeletedFile once one is gone
    bool mFeRemoteScan = false;          // others were among them: photos and videos are scanned after the last
    void feRemoteDelStart();
    void feRemoteDelTick();
    bool feRemoteDeletes(const std::function<bool(const std::string&)>& on) const;   // one for which on is true
    // Archive browsing: inside an archive mFeBrowsePath is "<archive path>/<dir inside it>" and the
    // rows come from mFeArcIndex, which a worker reads (FeArcLoad) as fbRequestListing does for folders.
    struct FeArcLoad { std::atomic<bool> done{false}; std::string path; nanoarc::Index index; };
    // Ps3Item.a on an archive row (a PS3_FE_DIR: A opens it), and on ".." (the way up, never copied or deleted)
    enum { FE_ROW_ARCHIVE = 1, FE_ROW_RAR = 2, FE_ROW_UP = 3 };
    std::string mFeArcPath;                     // archive being browsed ("" = the real filesystem)
    std::shared_ptr<const nanoarc::Index> mFeArcIndex;
    std::shared_ptr<FeArcLoad> mFeArcLoad;
    std::string mFeExtractArc, mFeExtractInner; // Extract To... source while the folder picker is up
    bool        mFeProgDlg = false;             // feShowProgress's dialog is up
    std::string mFeProgBody;                    // its last body (tells it apart from a dialog that replaced it)
    bool feInArchive() const { return !mFeArcPath.empty(); }
    static bool feCanCompress(const std::string& path);   // false for storage-root / share rows (RAM-backed parent)
    void feEnterArchive(const std::string& path);
    void feBuildArchiveListing(const std::string& cur, Ps3Level& out);
    void feArcLoadTick();                       // per-frame: adopt a finished archive index
    void feStartArchiveOp(int kind, const std::string& src, const std::string& inner, const std::string& dest,
                          bool newFolder);
    void feExtractToSelect(const std::string& dir);   // folder picker result (mFolderPickTarget 13)
    void feOpen();                              // open the explorer at storage roots (from the Settings leaf)
    void buildFileBrowser(const std::string& path, Ps3Level& out);  // list dirs + files at path
    void feRefresh();                           // rebuild the current top level in place after an op
    void feNavigate(const std::string& path);   // enter a directory (rebuild top level in place)
    bool feBack();                              // Circle: up one dir if not at root; true = handled, false = pop
    void feAction(const std::string& act);      // dispatch a side-menu action (fecopy/femove/...)
    void feStartOp(int kind, const std::string& src, const std::string& dst);  // spawn the async worker
    bool nanoRemovePath(const std::string& p);  // real recursive delete; true: it is gone
    listmove::DeletedFiles mMediaGone;          // songs, photos and videos deleted while a media scan runs or waits
    void mediaFileGone(const std::string& p);   // one was deleted: such a scan's result does not bring it back
    void mediaRemove(const std::vector<std::string>& paths);  // the same for the media menus; on a share by a worker
    void mediaDeleteConfirm(const std::string& title, const std::string& body);  // Cancel/Delete confirm (dialog themeKey 43)
    void mediaCopyToClipboard(const std::string& name);  // stash to the FE clipboard, open the File Explorer, tell the user
    void feTick();                              // per-frame: reap a finished worker, refresh, result dialog
    void feScansAgain();                        // an op begins: the media scans it overlaps are made once more
    void feShowInfo(const std::string& path, bool isDir);   // open the Information page for a file/folder
    void feInfoDialog(const std::string& title, const std::string& body);  // generic XMB info dialog (kind 0)

    // ======================= Network Shares (Settings > Network Shares) =======================
    // Add/edit SMB, NFS, WebDAV and FTP shares. The share itself is served by the gammaos-sharefs
    // FUSE daemon at /mnt/shares/<name>; this is only the editor for the persist.gammaos.share.<n>.*
    // properties it reads, via the shared share_config.cpp so a share added here is identical to
    // one added in Settings or TvSettings. Implementation in NanoMenuShares.cpp.
    //
    // Field ids for the editor rows (Ps3Item.a on a PS3_NS_FIELD).
    enum NsField {
        NSF_ENABLED = 0, NSF_NAME, NSF_TYPE, NSF_HOST, NSF_PORT, NSF_PATH,
        NSF_USER, NSF_PASS, NSF_DOMAIN, NSF_TLS, NSF_READONLY, NSF_STATUS, NSF_DELETE,
        NSF_SELFSIGNED,
    };
    int  mNsEditSlot = 0;                       // slot being edited (1..kMaxShares), 0 = none
    bool mNsEditIsNew = false;                  // editing a share that is not saved yet
    // Mount-state follower. A share connects asynchronously (init starts the daemon, which then has
    // to reach the server), so without this the row the user just switched on would sit on
    // "Connecting..." until they left the screen and came back.
    float       mNsNextPoll = 0.0f;             // mEffectTime at which to re-read the mount table
    std::string mNsMountSig;                    // which shares were mounted at the last read
    void nsTick();                              // per-frame: rebuild only when the mount set changed
    void nsOpenList();                          // Settings leaf -> the shares list
    void buildSharesList(Ps3Level& out);        // configured shares + "Add Share"
    void nsOpenEditor(int slot, bool isNew);    // drill into one share
    void buildShareEditor(Ps3Level& out);       // the field rows for mNsEditSlot
    void nsEditField(int field);                // OSK / chooser / toggle for one field
    bool nsRefusedInUse(const std::string& name);  // an edit would break a copy or a game on it: say so, true
    void nsSetType(int typeIdx);                // apply the type chooser result
    void nsToggleEnabled();                     // enable/disable the mount (validates first)
    void nsAddShare();                          // create a share in the first free slot
    void nsOpenRemoveConfirm();                 // confirm before clearing a slot
    void nsRemoveShare();                       // clear mNsEditSlot and pop back to the list
    void nsDiscardIfUnconfigured();             // Back out of a never-filled-in new share = drop it
    void nsRefreshStackLevels();                // rebuild any shares screen still on the nav stack

    // ======================= Syncthing (Settings > Syncthing) =======================
    // The nano client for the Syncthing daemon (external/gammaos-syncthing). Screens are plain
    // Ps3Level submenus so all four themes render them; the REST client is NanoSyncthing.h and
    // the screens live in NanoMenuSyncthing.cpp. Row ids (Ps3Item.a on a PS3_ST_ROW):
    enum StRow {
        STR_INFO = 0,
        STR_ENABLED, STR_THISDEVICE, STR_FOLDERS, STR_DEVICES, STR_PENDING, STR_OPTIONS, STR_WEBGUI, STR_RESTART, STR_LOG,
        STR_FOLDER_ROW, STR_FOLDER_ADD, STR_FOLDER_SAVE, STR_FOLDER_LABEL, STR_FOLDER_ID, STR_FOLDER_PATH, STR_FOLDER_TYPE,
        STR_FOLDER_SHARE, STR_FOLDER_VERSIONING, STR_FOLDER_VERSIONING_PARAM, STR_FOLDER_RESCAN, STR_FOLDER_WATCH,
        STR_FOLDER_IGNPERMS, STR_FOLDER_PAUSED, STR_FOLDER_RESCAN_NOW, STR_FOLDER_OVERRIDE, STR_FOLDER_REVERT,
        STR_FOLDER_IGNORES, STR_FOLDER_REMOVE,
        STR_DEVICE_ROW, STR_DEVICE_ADD, STR_DEVICE_SAVE, STR_DEVICE_NAME, STR_DEVICE_ADDR, STR_DEVICE_COMPRESSION,
        STR_DEVICE_INTRODUCER, STR_DEVICE_AUTOACCEPT, STR_DEVICE_SHARE, STR_DEVICE_PAUSED, STR_DEVICE_REMOVE,
        STR_SHARE_TOGGLE, STR_PENDING_DEVICE, STR_PENDING_FOLDER,
        STR_OPT_NAME, STR_OPT_LISTEN, STR_OPT_GLOBAL, STR_OPT_LOCAL, STR_OPT_RELAYS, STR_OPT_NAT, STR_OPT_RECV, STR_OPT_SEND,
        STR_OPT_LANLIMIT, STR_OPT_CONCURRENCY, STR_OPT_MINFREE, STR_OPT_UR,
        STR_IGNORE_ROW, STR_IGNORE_ADD,
    };
    std::unique_ptr<nanost::Worker<nanost::Snapshot>> mStWork;   // while a Syncthing screen is open or a change is under way
    std::shared_ptr<std::atomic<bool>> mStWantLog;   // the Logs screen is open: the worker reads the log too
    nanost::Snapshot  mStShown;                 // what the open screens were built from
    nanost::FolderCfg mStFolderDraft;           // folder editor subject
    nanost::DeviceCfg mStDeviceDraft;           // device editor subject
    std::string mStRefusedId;                   // a mistyped device ID, for Add Device to open with once
    bool mStFolderIsNew = false, mStDeviceIsNew = false;
    bool mStSaving = false;                     // a new folder or device is being saved
    bool mStShareFolderMode = true;             // ST_SHARE: devices for a folder (true) / folders for a device
    bool mStPendingIsDevice = true;             // the pending request a chooser is open for (a copy)
    nanost::PendingDevice mStPendingDevice;
    nanost::PendingFolder mStPendingFolder;
    std::string mStIgnoresOf;                   // ST_IGNORES: the folder, its patterns as the daemon last gave them
    std::vector<std::string> mStIgnores;
    bool mStIgnoresRead = false;
    int  mStIgnoreIdx = -1;                     // the pattern a chooser is open for
    std::string mStIgnoreText;
    int  mStConfirmRow = 0;                     // the row a confirm is open for
    bool stInstalled() const;                   // the daemon binary is in this image
    bool stEnabled() const;                     // persist.gammaos.syncthing.enabled
    bool stScreenOpen() const;                  // a Syncthing screen is on top of the nav stack
    void stWorkerStart();
    void stWorkerStop(int waitMs = 0);          // never waits longer than that for the daemon
    void stTick();                              // per frame: run/stop the worker, rebuild on new data
    // Makes a change on the worker. A failure is told in a dialog, after FAILTEXT; THEN runs here.
    void stPost(std::function<bool(nanost::Client&, std::string&)> change, const char* failText,
                std::function<void(bool ok)> then = nullptr);
    void stRefreshSoon();
    void stRefreshStackLevels();
    void stPush(Ps3Level& lvl);
    static Ps3Item stRow(const std::string& label, int row, const std::string& value,
                         const std::string& desc = std::string(), int aux = 0, const std::string& payload = std::string());
    static Ps3Item stInfoRow(const std::string& label, const std::string& value, const std::string& desc = std::string());
    static Ps3Item stToggleRow(const std::string& label, int row, bool on, const std::string& desc = std::string(), int aux = 0);
    std::string stDeviceIp() const;
    void stOpenRoot();                          // Settings leaf -> the root screen
    void buildStRoot(Ps3Level& out);
    void buildStFolders(Ps3Level& out);
    void buildStFolder(Ps3Level& out);
    void buildStDevices(Ps3Level& out);
    void buildStDevice(Ps3Level& out);
    void buildStPending(Ps3Level& out);
    void buildStOptions(Ps3Level& out);
    void buildStLog(Ps3Level& out);
    void buildStShare(Ps3Level& out);
    void buildStIgnores(Ps3Level& out);
    void stOpenFolder(const std::string& id);
    void stAddFolder(const std::string& presetId, const std::string& presetLabel, const std::string& sharedWith);
    void stCommitFolder(const njson::Value& change);
    void stSetVersioning(const std::string& type, const std::string& param);
    void stFolderPathSelect(const std::string& path);   // folder browser result (mFolderPickTarget 6)
    void stOpenDevice(const std::string& id);
    void stAddDevice(const std::string& presetId, const std::string& presetName, const std::string& presetAddress);
    void stCommitDevice(const njson::Value& change);
    void stShareToggle(const std::string& id);
    void stOpenShare(bool folderMode, const std::string& id);
    void stCommitOption(const nanost::Options& changed, const char* key, const njson::Value& value);
    void stOpenIgnores();
    void stEditIgnores(int at, const std::string& was, const std::string& now);
    void stOpenChooser(int key, const std::string& title, const std::vector<std::string>& opts, int sel);
    void stOpenConfirm(int key, const std::string& title, const std::string& body, const char* action);
    void stOpenText(const std::string& prompt, const std::string& prefill, std::function<void(const std::string&)> onSubmit);
    bool stDialogResult(int key, int sel);      // applyThemeSetting hands keys 50..59 here
    void stSelectRow(const Ps3Item& it);        // ps3XmbSelect on a PS3_ST_ROW

    // ======================= Programs (Settings > Programs) =======================
    // Linux with its programs on the games drive (platform/seams/Programs.h; CU-PROGRAMS): one row per program,
    // to remove it or get it back. NanoMenuPrograms.cpp; the dialogs are kDlgProgram and kDlgProgramRemove.
    void programsOpen();
    void buildPrograms(Ps3Level& out);
    void programsSelectRow(const Ps3Item& it);
    void programsChosen(int sel);               // the row's dialog
    void programsRemoveConfirm();
    void programsStart(bool remove);            // on a thread of its own; programsTick has the end of it
    void programsTick();                        // each frame: the open screen, results, the notice of an empty drive
    struct ProgramsWork {                       // the thread's, which may outlive this object
        std::atomic<bool> busy{false}, done{false};
        std::string group, error;               // written before done, read after it
        bool remove = false;
    };
    std::shared_ptr<ProgramsWork> mProgWork = std::make_shared<ProgramsWork>();
    std::string mProgGroup, mProgName;          // the row the dialogs are about
    std::vector<int> mProgActions;              // the row's dialog: what each option does (ProgAction)
    unsigned mProgSeen = 0, mProgInstallsSeen = 0;
    bool mProgAskRemove = false;                // Remove was chosen in the row's dialog: ask first
    unsigned mProgEmptySeen = ~0u;              // changes() at the last look for the notice below
    bool mProgEmptyDone = false;                // the notice of a drive without programs was shown

    // ======================= Music player (PS3 XMB port) =======================
    // Library model (nano_music.json), folder import (reuses the folder picker via
    // mFolderPickTarget), the scanner, and the Music-column content. The Now-Playing
    // screen + control panel + playlists are in NanoMenuMusic.cpp.
    struct MusicTrack {
        std::string file;        // absolute path
        std::string title;       // tag title (fallback: filename)
        std::string artist;
        std::string album;       // album group key (fallback: parent folder name)
        std::string codec;       // badge text (MP3/AAC/FLAC/...)
        double durationSec = 0.0;
        int trackNo = 0;
        int64_t mtime = 0;       // for incremental rescan
        bool albumHidden = false; // track of an .m3u in its own folder: shown via the playlist,
                                  // not as a duplicate folder-fallback album
    };
    struct MusicPlaylist {
        std::string name;
        std::vector<std::string> files;   // references MusicTrack.file
        std::string m3uPath;              // non-empty: derived from this .m3u (regenerated on scan);
                                          // empty: made in Nano and only on this device
        std::vector<nanom3u::Edit> unsaved;   // changes made here that are not in the .m3u yet, or could
                                              // not be written: a scan lays them over the file's list
        uint64_t editSeq = 0;             // the last change's number (mMusicEditSeq), 0 = none since the load
        bool saveFailed = false;          // the .m3u did not take them at the last try
        bool saveTold = false;            // the player has been shown that (kept in nano_music.json)
        bool deleting = false;            // in mMusicDeleting
    };
    struct MusicLibrary {                 // what nano_music.json holds
        std::vector<std::string> folders;
        std::vector<MusicTrack> tracks;
        std::vector<MusicPlaylist> playlists;
    };
    int mFolderPickTarget = 0;             // 0 = Game Systems scan source, 1 = Music library, 2 = Photo library, 3 = Video library, 4 = ES-DE bulk auto-add root, 6 = Syncthing folder path, 7 = boxart folder, 9 = system icon file (lists images), 10 = ES-DE media folder, 11 = RetroArch folder, 13 = File Explorer Extract To...
    std::vector<std::string> mMusicFolders;
    std::vector<MusicTrack>  mMusicTracks;
    std::vector<MusicPlaylist> mMusicPlaylists;
    std::shared_ptr<libraryfile::LibraryFile<MusicLibrary>> mMusicFile =
        std::make_shared<libraryfile::LibraryFile<MusicLibrary>>("/data/system/nano_music.json");
    // Metadata-parser schema version. Bumped whenever the way we read tags changes
    // so an existing library (mtime-cached) re-probes instead of keeping stale data.
    // v2: read real container tags (title/artist/album) via the fixed getFileFormat.
    // v3: parse .m3u/.m3u8 into playlists + hide the folder-fallback album for m3u dirs.
    static const int kMusicMetaVersion = 3;
    int mMusicCfgVersion = 0;              // version found in nano_music.json (0 = none)
    bool mMusicLoaded = false;             // library parsed once (lazy, first Music entry)
    bool mMusicCatsStale = false;          // a scan finished -> rebuild the Music column at root
    // scan worker
    std::mutex mMusicScanMutex;
    std::vector<MusicTrack> mMusicScanResults;
    std::vector<MusicPlaylist> mMusicScanPlaylists;   // m3u-derived playlists from the last scan
    std::string mMusicScanCard;            // the playlists' folder on the card when the last scan began
    uint64_t mMusicEditSeq = 0;            // counts the changes to .m3u playlists
    uint64_t mMusicScanEditSeq = 0;        // its value when the scan began whose results wait above
    uint64_t mMusicScanGone = 0;           // the same of mMediaGone.count()
    std::map<std::string, uint64_t> mMusicDeleted;   // .m3u playlists deleted since: a scan may have read them
    std::vector<MusicPlaylist> mMusicDeleting;       // whose file is being deleted: out of the menu, but in
                                                     // nano_music.json until the file is gone
    std::set<std::string> mMusicDeleteUnsure;        // .m3u paths Nano ended on before it knew that
    // The music, video and photo libraries are written on one thread, the .m3u playlists on another: a share
    // that has stopped answering holds up the playlists only. What waits is replaced by a newer state, so
    // many quick changes make few writes. Each is made at its first write.
    struct MusicWrites {
        std::mutex mu;
        std::map<std::string, std::vector<nanom3u::Edit>> m3u;   // by the file's path
        std::map<std::string, nanom3u::Written> written;         // what each file has of the changes
    };
    std::shared_ptr<MusicWrites> mMusicWrites = std::make_shared<MusicWrites>();
    std::unique_ptr<nanost::Worker<int>> mLibraryWriter;    // nano_music.json, nano_video.json, nano_photo.json
    std::unique_ptr<nanost::Worker<int>> mMusicM3uWriter;   // the playlists' files, their deleting too
    int mMusicM3uWrites = 0;               // asked for and not answered yet
    bool mMusicTellUnsaved = false;        // a playlist may have saveFailed and not saveTold
    bool mMusicListStale = false;          // a playlist is back whose file could not be deleted
    static void mediaWorkerPost(std::unique_ptr<nanost::Worker<int>>& worker, nanost::Worker<int>::Change work,
                                nanost::Worker<int>::Then then);
    void musicWriterTick();                // tells the outcomes; every frame, in every theme
    void musicTellUnsaved();
    bool libraryWriterIdle() const { return !mLibraryWriter || mLibraryWriter->idle(); }
    bool musicWriterIdle() const { return libraryWriterIdle() && (!mMusicM3uWriter || mMusicM3uWriter->idle()); }
    static bool libraryPut(libraryfile::Put did, const std::string& path);   // logs it; false: not in the file
    void libraryWriterFlush();             // waits for the library files (up to 3 s)
    void musicWriterFinish();              // ~NanoMenu: what waits is written first
    std::atomic<bool> mMusicScanReady{false};
    std::atomic<bool> mMusicScanRunning{false};
    std::atomic<bool> mMusicScanPending{false};   // scan again: storage was not mounted yet, or folders changed during one
    std::atomic<int64_t> mMusicScanRetryAt{0};    // as mPhotoScanRetryAt
    bool musicStorageReady() const;        // true when the imported folders are reachable
    void musicRefresh();                   // user-triggered rescan of the imported folders
    // Default media directories: nano always scans the standard media folders that
    // exist across every storage medium (internal + each mounted external volume),
    // in addition to any folders the user imported. kind: 0 = photo, 1 = video,
    // 2 = music. nanoDefaultMediaDirs returns the existing standard dirs; the *ScanDirs
    // helper merges them with the user folders (deduped). Both skip paths that do not
    // exist, so an unmounted card or missing folder is handled gracefully.
    std::vector<std::string> nanoDefaultMediaDirs(int kind) const;
    std::vector<std::string> nanoMediaScanDirs(int kind, const std::vector<std::string>& userFolders) const;

    // ---- Boxart / cover scraper (NanoMenuScraper.cpp) ---------------------
    // Manifest of scraped art keyed by ROM path -> on-disk cover/fanart files.
    // Tiny metadata; loaded lazily, kept resident. The GL textures it points to
    // are loaded/freed on demand (Phase 3/4), not here.
    struct ScrapeEntry {
        std::string box;     // cover file path ("" = none)
        std::string fan;     // fanart file path ("" = none)
        std::string title;   // matched game title
        std::string scraper; // "screenscraper" | "thegamesdb"
        long long when = 0;  // epoch seconds when scraped
        // Metadata for the Information screen (empty = no data).
        std::string synopsis, genre, players, rating, releaseDate, developer, publisher;
        // ES-DE gamelist play stats (raw gamelist.xml values): lastPlayed is ISO basic
        // YYYYMMDDThhmmss, playTime is a whole-second count, playCount a launch tally. Empty/unset
        // renders never / unknown / 0.
        std::string lastPlayed, playTime, playCount;
        // ES-DE badge metadata (gamelist.xml): the bool flags render the matching badge slot; the
        // controller string is a controller shortName whose icon overlays the controller badge; the
        // altemulator string enables the altemulator badge when non-empty.
        bool favorite = false, completed = false, kidgame = false, broken = false;
        std::string controller, altemulator;
        // Extra media (kExtraMedia bits) the service did not have when last asked, and when.
        int extrasMissing = 0;
        long long extrasCheckedAt = 0;
        // When the service said it does not know the game, and how it was asked (at 0 = not so): it
        // waits 24 hours unless asked another way (notFoundWaits).
        nanoscraper::NotFoundNote notFound;
        std::string search;  // the name the lookup that wrote this was asked under ("" = the file name; searchName)
        // Scrape results only, not saved: the job fetched only extra media, and the extras it asked for.
        int artKept = 0;     // 1 cover, 2 fan art: a picture the ES-DE folder had, used and never deleted by Nano
        int artLater = 0;    // 1 cover, 2 fan art: the service has it, but it did not arrive (artStillToGet)
        bool extrasOnly = false;
        bool artOnly = false;     // no lookup, or "not found": only the kept art, or notFound (Result::artOnly)
        bool matched = false;     // the service knew the game (Result::matched)
        bool metaForce = false;   // a scrape result replacing the ES-DE folder's metadata
        int extrasTried = 0;
        std::vector<std::string> extrasWritten;   // files saved, so stale cached textures of them go
    };
    std::unordered_map<std::string, ScrapeEntry> mScrapeIndex;
    bool mScrapeIndexLoaded = false;
    std::string mScrapeReloadToken;        // last sys.gammaos.nano.scrape_reload token handled
    void scraperEnsureLoaded();            // lazy-load index.json
    void scraperPollReload();              // per-frame: live-reload index/names on an external token bump
    void loadScrapeIndex(bool again = false);   // again: once more, the other process set it aside
    std::string scrapeIndexText(const std::unordered_map<std::string, ScrapeEntry>& index);
    bool saveScrapeIndex();       // false: not on the disk (or refused)
    bool saveScrapeIndexSoon();   // the same off the render thread; false = the last one is still being written
    bool scrapeIndexSaved();      // nothing of it waits to be written or is being written
    const ScrapeEntry* scrapeEntryFor(const std::string& romPath);
    const ScrapeEntry* scrapeIndexLookup(const std::string& romPath);   // the manifest entry alone (no cart art)
    // PICO-8 carts (*.p8.png) are their own cover: the cartridge image is the artwork. scrapeEntryFor
    // hands out a copy of the manifest entry with the cart as the cover unless the user picked one. A
    // platform's game (mPlatformArt) has its own picture the same way, while the manifest has no cover.
    static bool isPico8Cart(const std::string& path);
    // The cart's own label is its cover (shown even with Boxart off, like the DS banner icon),
    // unless the user picked a cover by hand.
    bool romUsesCartArt(const std::string& romPath);
    // Reset Boxart has a cover to take away: one scraped or picked in Nano, not the game's own picture.
    bool romBoxartResettable(const std::string& romPath);
    static constexpr int kCartLabelPx = 128;     // a cart's label is 128x128 PICO-8 pixels
    // Side of a cart label drawn to stand in for something `target` device px wide, kept to an
    // integer multiple (or an integer fraction) of the label and no larger than maxSide.
    static float cartPixelSize(float target, float maxSide);
    bool romBoxartIsPixel(const std::string& romPath);   // its cached cover is a cart label (draw integer-scaled)
    struct CartArt { ScrapeEntry entry; const ScrapeEntry* src = nullptr; long long srcWhen = 0; std::string srcBox, srcScraper; bool valid = false; };
    std::unordered_map<std::string, CartArt> mCartArt;
    // ES-DE per-game metadata read straight from ES-DE's own gamelist.xml files (the same source
    // real ES-DE displays), so the ES-DE theme engine shows the identical description / rating /
    // release date / developer / publisher / genre / players as the control, instead of nano's own
    // scrape store which can differ (e.g. a timezone-shifted release date). Loaded lazily per system
    // and merged with the scrape store's cover paths; absent gamelist.xml -> falls back to the store.
    std::unordered_map<std::string, ScrapeEntry> mEsdeGamelistMeta;  // full romPath -> gamelist metadata
    // Each gamelist.xml as last parsed (by path), re-checked every few seconds so an edited
    // gamelist, or games added to the system, show without a restart.
    struct EsdeGamelistStamp { long long mtime = -2, size = -2; size_t roms = 0; int64_t checkedMs = 0; };
    std::unordered_map<std::string, EsdeGamelistStamp> mEsdeGamelistStamp;
    // The system folder a rom was scanned in and its path below it ("Game/EBOOT.PBP"); false for
    // a rom outside every scanned folder. sysIdx < 0 searches every system.
    bool esdeRomSubPath(const std::string& romPath, int sysIdx, int* outSys, std::string* outDir, std::string* outRel);
    // The pictures in mEsdeTexCache, mEsdeSvgCache and mEsdeAnimCache: the least recently drawn go over a
    // limit (NanoEsdeArt.h).
    esdeart::Use mEsdeArtUse;
    void esdeArtTrim();
    void esdeArtDelete(const std::vector<std::string>& keys);   // what mEsdeArtUse let go
    // Read gamelists/<system>/gamelist.xml on the gamelist worker (NanoThemeEngine.cpp).
    enum { kGlPrefetch = 0, kGlNow = 1, kGlWait = 2 };
    void esdeEnsureGamelistLoaded(int sysIdx, int mode = kGlNow);
    struct EsdeGamelistInput;
    struct EsdeGamelistPool;
    struct EsdeGlPending { uint64_t id = 0; bool first = false; };
    std::shared_ptr<EsdeGamelistPool> mEsdeGlPool;
    // XmbSystem::id -> its gamelist read in flight (by id: the systems can be re-ordered meanwhile)
    std::unordered_map<std::string, EsdeGlPending> mEsdeGlReading;
    uint64_t mEsdeGlNextId = 0;
    bool mEsdeGlPrefetched = false;
    EsdeGamelistInput esdeGamelistInput(int sysIdx, const std::string& path);
    void esdeGamelistAdopt();
    void esdeGamelistApply(int sysIdx, bool first, std::vector<std::pair<std::string, ScrapeEntry>> meta);
    void esdeGamelistPrefetch();
    // The ES-DE folder as Nano's store (NanoEsdeStore.cpp), once it was moved to the card.
    static std::string esdeDataDir();          // persist.gammaos.nano.esde.dir, else /storage/emulated/0/ES-DE
    static bool esdeStoreMode();               // the ES-DE folder on the card is Nano's store
    bool esdeStoreReady();                     // ... and the card is in
    std::string romNamesPath();
    std::string esdeSystemFolder(int sysIdx);  // the system's folder under gamelists/ and downloaded_media/
    const std::vector<std::string>& esdeSystemRoots(int sysIdx);
    bool esdeRomRef(const std::string& rom, std::string* gamelist, std::string* rel, std::string* folder);
    std::string esdeRootFolder(const std::string& root, int sysIdx);   // a system folder's ES-DE name
    bool esdeArtDest(const std::string& rom, int sysIdx, nanoscraper::ArtDest* d);
    void esdeGamelistSet(const std::string& rom, const char* field, const std::string& value);   // "" removes it
    void esdeGamelistTick();                   // per frame: write the edits that are due
    bool esdeGamelistFlush(bool evenDuringMtp = false);   // hands them to the gamelist writer, never waits
    void esdeStoreLoadFlags(std::vector<std::string>* favs, std::map<std::string, std::string>* hidden);
    void esdeStoreSaveFlag(const char* field, const std::map<std::string, std::string>& now,
                           std::map<std::string, std::string>& synced);
    std::vector<std::string> esdeRomPathCandidates();
    void esdeStoreLoadCollections();
    void esdeStoreSaveCollections();
    static std::string esdeSettingsGetIn(const std::string& file, const std::string& key);
    // type: the tag of a setting the file does not have yet (one it has keeps its own).
    static bool esdeSettingsSetIn(const std::string& file, const std::string& key, const std::string& value,
                                  const char* type = "string");
    std::string esdeSettingsGet(const std::string& key);
    bool esdeSettingsSet(const std::string& key, const std::string& value, const char* type = "string");
    std::string esdeRomDirectory();            // ES-DE's ROM folder (es_settings.xml ROMDirectory), "" = none
    std::string esdeRomDirectoryNow();
    std::string mEsdeRomDir, mEsdeRomDirFor;
    int64_t mEsdeRomDirMs = 0;
    static std::string esdeAppPathOf(const std::string& p);   // the path ES-DE (an app) sees
    static std::string esdeCollectionLine(const std::string& rom, const std::string& romDir, const std::string& esdeDir);
    void esdeGamelistPlayed(const std::string& rom);
    void esdeGamelistRemove(const std::string& rom);   // the game's <game> entry goes (store mode)
    static std::string esdeGamelistRating(const std::string& r);
    static std::string esdeGamelistDate(const std::string& d);
    void esdeGamelistPushScrape(const std::string& rom, const ScrapeEntry& e);
    void esdeStoreSaveNames();
    void esdeStoreTick();
    struct PackInsRun;                     // the pack-in games' worker (NanoEsdeStore.cpp)
    void packInsTick();
    std::shared_ptr<PackInsRun> mPackInsRun;
    std::string mPackInsDir;               // the ES-DE folder it was started for
    int64_t mPackInsLookMs = 0;
    bool mPackInsRescan = false;           // a run cut short by a computer's copy had brought games
    bool mPackInsRowsGiven = false;        // its rows went to scraperDrainResults
    void esdeStorePlayedTick();
    int64_t mEsdePlayedCheckMs = 0;
    void esdeStoreReload(bool rescan);
    bool esdeStoreFollowCard();                // the configured card is out: the same ES-DE folder on the one in
    std::string esdeStoreIdentity();           // which card and folder the store is (a swap changes it)
    // What a gamelist holds for Nano, by <path> (relative to its system folders): read again when it changes.
    struct EsdeFlags {
        bool parsed = false; long long mtime = -1, size = -1;
        std::vector<std::string> favs, hidden;                        // resolved to the system folder holding them
        std::vector<std::pair<std::string, std::string>> names;      // rel, <name>
        std::vector<std::pair<std::string, std::string>> played;     // rel, <lastplayed>
        bool resolved = false; size_t resolvedSig = 0;                // favs and hidden found, for that scan
        std::vector<std::string> favPaths, hiddenPaths;
    };
    std::unordered_map<std::string, EsdeFlags> mEsdeFlagsCache;   // per gamelist (and system folders)
    // Every gamelist's names and play times, gathered by esdeStoreLoadFlags.
    std::unordered_map<std::string, std::string> mEsdeGlNames;    // esdeKey(game) -> <name>
    struct EsdePlayed { std::string when; std::vector<std::string> paths; };   // a game in each folder it can be in
    std::vector<EsdePlayed> mEsdeGlPlayed;
    static std::string esdeKey(const std::string& path);          // hiddenKey, lowercase
    std::string esdeCanonRom(const std::string& path);            // the scanned spelling of a game (the card ignores case)
    void esdeRomCaseRefresh();
    std::string esdeFindGame(const std::string& root, const std::string& rel);
    std::unordered_map<std::string, std::string> mEsdeRomCase;    // lowercase hiddenKey -> scanned path
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> mEsdeDirCase;   // per load: folder listings
    bool mEsdePlayedRetry = true;      // the games that were in no system folder: tried again
    int64_t mEsdeCardGoneMs = 0;       // when esdeStoreFollowCard first saw the card out
    bool mEsdeFollowPending = false;   // esdeStoreFollowCard switched cards: reload before anything is saved
    bool mEsdeApplyAfterLoad = false;  // the card's systems were loaded: read their gamelists again
    size_t mEsdeRomCaseSig = 0;
    // The ES-DE folder's files, looked at every few seconds (esdeStoreSweep): a change made to them
    // elsewhere (ES-DE, a computer, another card) is read again.
    enum { kSwGamelist = 1, kSwCollections = 2, kSwSettings = 4, kSwSystems = 8, kSwRoms = 16, kSwNames = 32,
           kSwLabels = 64 };   // kSwLabels: the Button Map's labels file, read at each map open: nothing to reload
    struct EsdeSweepItem { std::string path; int kind = 0; long long stamp = -1; std::string exts; long long games = 0; };
    std::vector<EsdeSweepItem> mEsdeSweep;
    int64_t mEsdeSweepMs = 0;
    std::string mEsdeSweepRoots, mEsdeStoreId;
    void esdeStoreSweep();
    void esdeStoreSweepBuild();
    void esdeNoteWrite(const std::string& path, const long long* stamp = nullptr);   // a file Nano wrote: not a change made elsewhere
    void esdeStoreRefresh(int kinds);
    struct EsdePlaces {
        struct Stack {
            std::vector<std::string> level;                        // each level's focused entry (esdePlaceKey)
            std::vector<std::string> levelColl;                    // each level's collection, if it is one
        };
        Stack stacks[3];                                           // of gameStacks()
        std::map<std::string, std::vector<std::string>> roms;     // each system's list (by id), before
        std::string ctxSys, ctx, esdeSys, esde;                    // the option menu's game, the ES-DE list's
        std::string ctxColl, ctxRecent;                            // the option menu's collection, recent game
    };
    std::string esdePlaceKey(const Ps3Item& it) const;
    EsdePlaces esdePlacesTake();
    void esdePlacesRestore(const EsdePlaces& p);
    bool mPlacesHeld = false;   // between the two: esdePlacesRestore moves what points at the games, once
    // Emulators as ES-DE labels them (a game's <altemulator>, a system's <alternativeEmulator>), read
    // only by the one-time import (OA-55 Q5); a shipped build kept a game's choice ES-DE has no label
    // for in nano/emulators.json.
    int esdeCatalogForLabel(int sysIdx, const std::string& esdeSys, const std::string& label,
                            const std::set<std::string>& installed);   // mEmuCatalog index, -1 = none that runs here
    std::set<std::string> emuInstalledPackages();
    std::string esdeCommandSystem(const std::string& folder, int sysIdx);   // whose ES-DE commands they are
    // The gamelists pass reads (nanosys::labelImportReads); the folders of those it cannot read, in *unreadable.
    void esdeStoreReadGameEmus(std::map<std::string, GameEmulator>* out, const nanosys::LabelImport& pass,
                               std::vector<std::string>* unreadable);
    void esdeStoreRebuildRecents();
    XmbRecentEntry recentEntryFor(int sysIdx, int gameIdx);
    // Nano's systems (nano/systems.json, custom_systems/es_systems.xml) and settings (es_settings.xml).
    void esdeStoreSaveSystems();
    bool esdeStoreAdoptSystems();
    // OA-60: after Move ES-DE to microSD, with cardList (the card's nano/systems.json) not there, the
    // systems the view shows of this device's own become the card's, as the move always carried them.
    void systemsToMovedCard(const std::string& cardList);
    void esdeStoreWriteCustomSystems();
    void esdeStoreApplySettings();
    void esdeStoreSettingChanged(const std::string& prop);
    static std::vector<std::pair<std::string, std::pair<std::string, const char*>>> esdeSettingsFromProps();
    std::string esdeSystemsJson(const std::string& card);   // card: its nano/systems.json as read, "" = none
    // nano_systems.json, nothing else: list (each as stored: systemToJson), then held as they are.
    bool writeSystemsConfig(const std::vector<XmbSystem>& list, const std::vector<XmbSystem>& held);
    bool mEsdeSystemsAdopted = false;   // nano_systems.json holds the card's systems, not loaded yet
    njson::Value mEsdeKeptSystems;      // the card's systems Nano does not use, written back as they were
    std::string mEsdeKeptFor;           // ... for that ES-DE folder
    bool mEsdeKeptLoaded = false;
    bool esdeKeptSystemsSave();   // false: not on disk
    bool mEsdeAdoptLater = false;       // a save found the card's systems changed elsewhere: read them
    std::string mEsdeStagingRomDir;     // a move to the card is staging: ES-DE's ROM folder there
    struct EsdeRoots { int64_t first = 0; std::string sig; std::vector<std::string> second; };
    std::unordered_map<std::string, EsdeRoots> mEsdeRootsCache;   // by system id
    std::unique_ptr<RomFolders> mEsdeRootsLook;   // shared by the systems asked for one after another
    int64_t mEsdeRootsLookMs = 0;
    std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> mEsdeGlPending;
    int64_t mEsdeGlDueMs = 0;
    // The gamelist writer (NanoEsdeStore.cpp): a thread of its own writes each flush's edits, one batch
    // at a time in order, so a card a computer is copying to never holds the render thread.
    struct EsdeGlWriter;
    std::shared_ptr<EsdeGlWriter> mEsdeGlWriter;
    // A claim of the play journal (nano_esde_played.txt.<pid>.<n>): its files, its lines by the gamelist
    // they are written to, and the lines of games in no folder yet. The files go once the gamelists have them.
    struct EsdePlayedClaim {
        std::vector<std::string> files;
        std::map<std::string, std::string> lines;
        std::string waiting;
    };
    struct EsdeGlFlight { uint64_t seq = 0; std::vector<EsdePlayedClaim> claims; };
    std::vector<EsdePlayedClaim> mEsdeGlClaims;   // the claims whose edits wait in mEsdeGlPending
    std::vector<EsdeGlFlight> mEsdeGlFlights;     // the batches handed to the writer, not taken back yet
    uint64_t mEsdeGlSeq = 0;
    bool mEsdeGlHeldLogged = false;               // the edits wait for a computer's copy (logged once)
    int64_t mEsdeGlHeldSinceMs = 0;               // since when edits wait for it (0: none wait)
    int64_t mEsdePlayedHeldSinceMs = 0;           // since when the plays wait for it in the journal (0: they don't)
    // How long edits and plays wait for a computer's copy at most. mtp_writing says a computer writes to
    // any storage, not only the ES-DE folder's, and stays up while a stopped file is watched: it can
    // last for hours. The writer is off the render thread, so writing anyway costs only time on the card.
    static constexpr int64_t kEsdeMtpHoldMaxMs = 60000;
    bool esdeMtpHold(int64_t* sinceMs) const;     // wait for the copy now? (*sinceMs: when the wait began)
    int mEsdeRefreshDeferred = 0;                 // esdeStoreRefresh kinds put off while the writer was busy
    int mEsdeReloadDeferred = 0;                  // esdeStoreReload put off then: 1, 2 with a rescan
    bool mEsdeFlagsReloadDeferred = false;        // the overlay's favourites and hidden games re-read, put off
    bool mEsdePlayedOrphansDue = true;            // claims a Nano that died left: looked for (start, overlay raise)
    uint64_t mEsdePlayedClaimN = 0;
    static constexpr int kEsdeDrainMs = 5000;     // a move waits this long for the writer at most
    bool esdeGamelistBusy() const;                // edits waiting or being written: the gamelists are not read
    void esdeGamelistAdoptWrites();
    bool esdeGamelistDrain(int maxMs);            // everything written now, waited for up to maxMs
    void esdeGamelistDropPending();
    void esdePlayedFinish(EsdePlayedClaim& c, const std::set<std::string>* failed);
    void esdePlayedAdoptOrphans();
    std::map<std::string, std::string> mEsdeStoreFavs, mEsdeStoreHidden;   // what the gamelists hold (hiddenKey -> path)
    std::unordered_map<std::string, std::string> mEsdeStoreNames;          // the titles they hold
    std::set<std::string> mEsdeCollectionFiles;                            // the collection files read
    struct EsdeCollCache { bool parsed = false; long long mtime = -1, size = -1; std::string roots; XmbCollection c; };
    std::map<std::string, EsdeCollCache> mEsdeCollCache;                   // each file, read again when it changes
    static std::string esdeCollectionFileName(const std::string& name);
    int64_t mEsdeStoreCheckedMs = 0;
    bool mEsdeStoreOk = false, mEsdeStoreWasOk = false, mEsdeStoreSeen = false, mEsdeFlagsLoadedReady = false;
    bool mEsdeNamesNeedLoad = false;
    bool mEsdeReloadAfterScan = false;   // systems were added: read the ES-DE folder again once they are scanned
    const ScrapeEntry* esdeMetaFor(const std::string& romPath);      // gamelist entry, else scrapeEntryFor
    bool esdeIsFavorite(const std::string& romPath, const ScrapeEntry* meta) const;
    void favoritesFirst(std::vector<std::string>& roms, std::vector<std::string>& displayNames);
    void favoritesResort(const std::string& romPath);
    void favoritesResort(int sysIdx, std::string keepRom, bool keepTop = false);
    // Systems whose ES-DE favourites changed: re-order them next frame (first: the gamelist's
    // first load, so its cursor stays at the top).
    std::vector<std::pair<int, bool>> mFavResortSys;
    bool mRomInfoEsdeMeta = false;   // the next "rominfo" page reads esdeMetaFor (ES-DE's X)
    // Per-game title override (Rename / Edit Title). A user-typed name that overrides
    // the basename-minus-extension display name everywhere (columns / recents / search /
    // Info) AND becomes the scraper search query so a corrected title can match. Stored
    // in a sidecar (names.json) next to the scrape manifest, keyed by ROM path.
    std::unordered_map<std::string, std::string> mRomNameOverride;
    bool mRomNameOverrideLoaded = false;
    void loadRomNameOverrides();
    void saveRomNameOverrides();
    const std::string* romNameOverrideFor(const std::string& romPath);   // lazy-load; alias-normalized
    void setRomNameOverride(const std::string& romPath, const std::string& name);
    void clearRomNameOverride(const std::string& romPath);
    void applyRomNameOverrides(std::vector<std::string>& roms,
                               std::vector<std::string>& displayNames);
    void applyRomNameOverrides(XmbSystem& sys);            // patch sys.displayNames from the map
    void applyRomNameOverridesToRecents();                 // patch mXmbRecent[].displayName from the map
    // Re-scrape one ROM (force overwrite). queryOverride, when non-empty, is used as the search
    // query for this scrape ONLY - a one-off "search with a different name" that does NOT persist
    // any rename (unlike the saved title override). Empty falls back to the saved override / filename.
    void scrapeOneRom(int sysIdx, int romIdx, const std::string& queryOverride = std::string());
    std::string focusedRomPath();                  // focused home item's ROM path (PS3_ROM / PS3_RECENT) or ""
    const ScrapeEntry* focusedScrapeEntry();       // scrape entry for the focused ROM if it has art, else null
    bool openInfoForFocusedItem();                 // Y shortcut: open Information for a focused scraped-art item
    bool scraperBoxartEnabled();           // persist.gammaos.scraper.boxart
    // ---- DSi theme: DS ROM banner icon + title (NanoMenuNdsBanner.cpp) ----
    // The banner every DS cartridge carries (32x32 icon + title) stands in for the
    // generic cartridge glyph and the file name on the DSi carousel when nothing scraped
    // exists. Parsed once per ROM (disk cache keyed by path/size/mtime) by a worker; the list is
    // sorted again when its titles land, icons are uploaded lazily on first draw.
    struct NdsBannerTexEntry { GLuint tex = 0; uint64_t used = 0; };     // tex 0: no usable banner
    std::unordered_map<std::string, NdsBannerTexEntry> mNdsBannerTex;    // render thread only
    uint64_t mNdsBannerDraws = 0;                                        // counts draws, for `used`
    std::mutex mNdsBannerMu;                                             // guards the book
    NdsBannerBook mNdsBannerBook;                                        // titles, icons to upload, the worker's queue
    std::condition_variable mNdsBannerCv;
    bool mNdsBannerWorkerUp = false;
    std::atomic<bool> mNdsBannerLanded{false};                           // a title changed: names are to be derived again
    std::atomic<bool> mNdsBannerStale{false};                            // an uploaded icon is an old one
    void ndsBannerStartWorkerLocked();                                   // mNdsBannerMu held
    void ndsBannerTick();                                                // render thread, per frame
    bool ndsTitlesShown();                                               // the DSi theme with Titles From ROM
    bool ndsRomTitleEnabled();                                           // persist.gammaos.nano.nds.romtitle (default on)
    bool ndsIsDsRomItem(const Ps3Item& it, std::string* romPath);        // DS system ROM or DS recent entry
    void ndsBannerPrefetch(const std::vector<std::string>& roms);        // queues them for the worker
    std::string ndsBannerTitleFor(const std::string& romPath);           // "" if unknown or none
    GLuint ndsBannerTex(const std::string& romPath);                     // render thread; 0 until ready
    bool scraperFanartEnabled();           // persist.gammaos.scraper.fanart
    nanoscraper::Credentials scraperCredsFor(int sysIdx);   // global + per-system override
    nanoscraper::Engine scraperEngineFor(int sysIdx, const nanoscraper::Credentials& cred);
    void scrapeAllSystems();               // Settings action: scrape every enabled system
    void openHelpPage();                    // Settings > User Guide: scrollable, themed help page
    void scrapeOneSystem(int sysIdx);      // Game Systems editor action
    // One ROM of work, fully snapshotted so the worker never touches mXmbSystems.
    using ScrapeJob = nanoscraper::QueueJob;
    std::vector<int> scrapeEnabledExtras() const;   // kExtraMedia indexes turned on in Content Settings
    void scrapeJobAddExtras(int sysIdx, ScrapeJob& j, const std::vector<int>& types, bool overwrite, bool recheck);
    void scrapeSystemsAsync(const std::vector<int>& sysIdxs);
    // Scrapes run in the gammaos-nano-scrape service (NanoScrapeQueue.h), so they go on while a
    // game runs and either home shows the same one. The modal's counters mirror its progress.
    void scraperStartBackground(std::vector<ScrapeJob> jobs, bool wantBox, bool wantFan);
    void scraperBgPoll(bool now);          // follow the service's progress (a few times a second)
    void scraperApplyResults();            // the games it finished since the last call -> mScrapePending
    void scraperReloadFromDisk();          // index + title overrides from disk, textures dropped
    void scraperJournalAtEnd();            // a manifest with no results record holds them all
    bool scraperRefuseWhileBusy();         // a scrape or copy runs: show it (or say so) and return true
    bool scraperCopyBusy();                // a copy or move runs: say so and return true
    void scraperOpenProgress(int total);   // the modal, counters at zero
    bool scraperOfferQueue(std::vector<ScrapeJob>& jobs, bool wantBox, bool wantFan, const std::string& emptyMsg);
    void scraperQueueAdd(std::vector<ScrapeJob> jobs, bool wantBox, bool wantFan);
    enum class QueueAdd { Done, Ended, Newer };   // added (or refused, said in a banner); the run ended; a newer one runs
    QueueAdd scraperQueueAddLocked(std::vector<ScrapeJob>& jobs, bool wantBox, bool wantFan);
    std::string scrapeStatusLabel();       // "Scraping 34/120" for the status bars while one runs, else ""
    void scraperDrainResults();            // render thread: merge finished art + progress
    void scraperCancel();
    void renderScrapeProgress();           // the progress / result modal
    // USB Settings (NanoMenuMtp.cpp): the chosen USB mode, kept up while a computer is connected.
    std::string usbMode() const;           // persist.gammaos.nano.usb_mode: mtp (default), ptp, rndis or none
    void setUsbMode(const std::string& mode);
    void usbModeTick();
    void typecStart();   // the USB-C port's power role for a monitor (NanoTypec.cpp), on its own thread, from readyToRun
    void typecTick();
    // The power-role swap for a dock with its own charger (NanoTypec.cpp swapStep), only with the dock
    // device tree's stage 1c (use-pdhub-c2c on the PD controller, build.sh PR_SWAP=1).
    void swapTick(const typec::View& v, const std::string& typecState, int64_t now);
    bool mSwapOn = false;           // the device tree turns the swap on (looked for with the port)
    int64_t mSwapContractMs = 0;    // since when the Cube has powered the partner under a PD contract (0 not)
    // The dock notices (NanoTypec.cpp noticeStep): a dock that needs its own charger, or a replug.
    void noticeTick(const typec::View& v, const std::string& typecState, int64_t now);
    // The notice on screen (build 44): kept until it is closed or no longer true, on the Cube's own
    // screen (render thread; typec::kNoticeUpProp, nanodisplay::kPanelNoticeProp).
    void dockNoticeTick();
    bool dockNoticeHome() const;       // Nano's home is in front: the notice can show
    void renderDockNotice();
    bool dockNoticeKey(int type, int code, int value);   // it takes the keys while it is up
    void dockNoticeTouchFrame();       // and the touch: a tap closes it
    void closeDockNotice();
    // Up at the home: it takes the keys and the touch, drawn yet or not. Before its first frame, and
    // with the screen off (its frame is then seen again only after the wake), nothing closes it: the
    // press that wakes the Cube would close it unseen (review44 round 1).
    bool dockNoticeShowing() const { return mDockNoticeUp != 0 && mDockNoticeAtHome; }
    bool dockNoticeArmed();            // drawn, the screen on, at least kDockNoticeArmMs ago: a press closes it
    // A launch waits while system_server arranges the screens again (NanoMenuMtp.cpp).
    bool dockArrangeWaiting() const;
    mutable int64_t mArrangeWaitSinceMs = 0;   // since when that wait (0 none, -1 given up until they agree)
    int mDockNoticeUp = 0;             // the notice on screen (typec::kNoticeCharger, kNoticeReplug), 0 none
    bool mDockNoticeAtHome = false;    // dockNoticeHome at the last tick
    int64_t mDockNoticeShownMs = 0;    // its first frame drawn at the home since it came up or the screen came on (0 not yet)
    bool mDockNoticeTapArmed = false;  // the touch went down after it was shown long enough
    std::set<int> mDockNoticeSwallowUp;   // keys it took the press of: their release is dropped
    int64_t mNoticeDpMs = 0;           // since when DisplayPort is configured with no hot-plug, the Cube the source (0 not)
    int64_t mNoticeContractMs = 0;     // since when the Cube powers the partner without a PD contract (0 not)
    int64_t mTypecBootMs = 0;       // when Nano saw the boot complete
    int mTypecLockFd = -1;
    int64_t mTypecLockTryMs = 0, mTypecUnpluggedMs = 0, mTypecPortMs = 0, mTypecPartnerMs = 0;
    bool mTypecBootDone = false, mTypecDp = false, mTypecDpAtFlip = false, mTypecThreadStarted = false;
    bool mTypecLockTold = false;             // that the lock file cannot be opened, once
    std::string mTypecPort;                  // the port that negotiates (port1 on the RG Cube), "" not found yet
    std::vector<std::string> mTypecOthers;   // every port: any with a partner means something is plugged in
    void usbApplyAsync(const std::string& mode);
    std::atomic<bool> mUsbApplying{false};    // apply worker running
    std::atomic<bool> mUsbOnline{false};      // cable present (power_supply usb online)
    std::atomic<int>  mMtpMediaPid{0};        // the pinned MTP host's pid (0 = none)
    std::atomic<int>  mMtpMediaAdj{-700};     // its oom_score_adj before the pin, given back when it stops being the host
    void mtpPinHost(int pid);                 // pin the MTP host (0 none), hand the one before back
    std::atomic<int64_t> mUsbLastApplyMs{0};  // last apply attempt, 0 = apply at the next tick
    std::atomic<int>  mUsbApplyFails{0};      // applies that failed in a row (usbguard::applyRetryMs)
    std::atomic<int>  mUsbPlugGen{0};         // bumps on every plug change
    bool mUsbSeen = false;                 // the first tick has read the cable state
    bool mUsbBootDone = false;             // the USB service is up (or boot completed): the USB helper can run
    int64_t mUsbLastPollMs = 0, mUsbLastWatchMs = 0;   // wall-clock pacing of usbModeTick
    usbguard::Cable mUsbCable;             // the cable flag, debounced
    usbguard::Watchdog mUsbWatch;          // the MTP watchdog's checks in a row
    int mUsbWatchPid = 0;                  // the MTP host it knows (0 none), its name, how it was found, when
    std::string mUsbWatchName;
    bool mUsbWatchByEndpoints = false;
    int64_t mUsbSearchMs = 0;
    void mtpActivityTick();                // MTP in use: wakelock, screen timeout, clocks (on the USB-C thread)
    usbguard::MtpCount mMtpCount;          // MTP's own threads' bytes (not the other work's in the same process)
    usbguard::MtpCount mResponderCount{usbguard::isResponderThread};   // the platform's responder's (Linux's umtprd)
    void mtpResponderLook(int64_t now);    // the transfer watch on the platform's responder (OA-81)
    void mtpShowUse(bool inUse, bool writing);   // mtp_active and mtp_writing, from either watch
    usbguard::Activity mMtpActivity;
    int64_t mMtpLookMs = 0;                // pacing of mtpActivityTick
    usbguard::HostSearch mMtpHostSearch;   // when it looks for the MTP host in /proc
    int mMtpLookPid = 0;                   // the MTP host it measures (0 none)
    std::string mMtpLookName;              // that host's process name when it was found
    bool mMtpLookByEndpoints = false;      // that host has the MTP function's endpoints open
    int64_t mMtpLookUpMs = 0;              // the last look that saw File Transfer up (0 never)
    int mMtpActiveShown = -1;              // what sys.gammaos.nano.mtp_active says (-1 not set by this process)
    usbguard::Stall mMtpStall;             // a transfer to the Cube that stopped for good: the functions set up again
    usbguard::Writing mMtpWriting;         // a computer writing to storage: card scans wait
    int mMtpWritingShown = -1;             // what sys.gammaos.nano.mtp_writing says (-1 not set by this process)
    bool mtpWritingNow() const;            // sys.gammaos.nano.mtp_writing: any Nano process's card scans wait
    // The kernel's write buffer sized for the storage being written (NanoWriteBuffer.h), on a thread of
    // its own (nano-wbuf) that the process holding the USB-C lock starts: only it writes the sysctls.
    void writeBufferStart();
    void writeBufferLoop();
    bool mWbufStarted = false;             // the USB-C thread only
    // The busy looks the stall watch reads are not a member: nano-wbuf outlives this object at exit (wbufShared, NanoMenuMtp.cpp).
    // The storage a copy goes to is busy (the devices of the files the host received in the last 15 s,
    // else any storage device): usbguard::storagePending.
    bool mtpStorageBusy(const std::vector<usbguard::OpenFile>& files, int64_t nowMs);
    usbguard::DeviceRole mUsbRole;         // the gadget only on a steady USB device port (never docked)
    std::atomic<bool> mUsbRoleOk{false};   // what it said last (the apply worker stops when it turns false)
    bool mUsbNoGadget = false;             // the port is the USB host or has no gadget (logged once)
    void adbUsbTick();                     // adbd's USB side waits while the port has no gadget (on the USB-C thread)
    usbguard::AdbUsbPause mAdbUsbPause;
    int mAdbUsbShown = -1;                 // what sys.gammaos.nano.adb_usb_pause says (-1 not set by this process)
    // Docks (NanoMenuMtp.cpp): a monitor or dock plugged in while asleep wakes the Cube, and asleep on
    // a dock the nano_dock wakelock lets a controller wake it.
    bool dockedNow(bool* dpLink = nullptr, bool* dpAltMode = nullptr) const;
    bool externalPowerNow() const;         // a charger or a dock powers the Cube
    void dockTick();                       // on the USB-C thread
    usbguard::DockWake mDockWake;
    usbguard::DockSettle mDockSettle;      // a monitor or dock connecting or leaving: the display changes
    usbguard::DpAltFlag mDpAlt;            // sys.gammaos.dock.dpalt: the partner has DisplayPort (dockghost52)
    int64_t mDockLookMs = 0;
    bool mDockHeld = false, mDockSeen = false;
    int mDockPadWake = -1;                 // what sys.gammaos.nano.dockwake says (-1 not set by this process)
    // scrape worker state
    std::mutex mScrapeMutex;
    bool mScrapeRunning = false;           // worker alive
    bool mScrapeCancel = false;            // cancel requested
    bool mScrapeProgActive = false;        // modal shown
    bool mScrapeDoneFlag = false;          // worker finished -> show summary
    int  mScrapeDone = 0, mScrapeTotal = 0, mScrapeHits = 0, mScrapeFail = 0;
    uint64_t mScrapeBytesDone = 0, mScrapeBytesTotal = 0;   // a folder copy's or move's bytes (under mutex)
    std::string mScrapeStatus;             // "System / Game" current line (under mutex)
    std::string mScrapeWhat;               // the art downloading now ("Manual"), "" between files
    double mScrapeBps = 0.0;               // download speed of all worker threads, bytes per second
    bool mScrapeIndexDirty = false;        // results merged since index.json was last written
    int64_t mScrapeIndexSavedMs = 0;       // when it was (uptime)
    int64_t mScrapeIndexRetryMs = 0;       // a save failed: not before this (uptime)
    std::string mScrapeError;              // terminal message (creds missing / network)
    std::vector<std::pair<std::string, ScrapeEntry>> mScrapePending;  // finished -> merge on drain
    std::string mBgScrapeRun;              // the service run this home follows ("" = none)
    std::string mBgScrapeEnded;            // the last run it saw end (not followed again)
    bool mBgScrapeOwn = false;             // this home started it (its manifest is current)
    bool mBgScrapeKick = false;            // its start waits for the last service to exit
    bool mScrapeWasCancelled = false;      // the last run was cancelled (summary wording)
    int64_t mBgScrapeStartMs = 0, mBgScrapePollMs = 0;
    std::string mBgScrapeLostRun;          // a waiting run whose start was lost, started again
    int64_t mBgScrapeLostMs = 0;
    bool mScrapeBusyNote = false;          // the modal was opened by clearing art refused for this one
    std::vector<ScrapeJob> mScrapeQueuedJobs;   // a scrape the queue dialog (theme key 62) asks about
    bool mScrapeQueuedBox = true, mScrapeQueuedFan = true;
    // How much of the service's results file the manifest holds (saved with it in index.json).
    std::string mScrapeJournalRun;
    long long mScrapeJournalOffset = 0;
    bool mScrapeJournalRead = false;       // the index loaded said so itself (not scraperJournalAtEnd)
    // Where scraped covers/fanart + index.json live. Default is internal storage; the Boxart
    // Folder setting (persist.gammaos.scraper.dir) moves it to any browsable folder, typically the
    // SD card. names.json (title overrides) always stays in the default internal dir.
    static constexpr const char* kScrapeDefaultDir = "/data/system/nano_scrape";
    std::string mScrapeCacheDir = kScrapeDefaultDir;
    std::string scrapeIndexPath() const { return mScrapeCacheDir + "/index.json"; }
    bool mScrapeDirAvail = true;           // the configured folder is reachable (external storage mounted)
    int64_t mScrapeDirPollMs = 0;          // availability probe throttle (once a second, uptime)
    void mediaStorageTick();               // a card, drive or share came: the media libraries are scanned for it
    std::set<std::string> mMediaRoots;     // what was mounted at its last look (nanosys::storageRoots)
    int64_t mMediaRootsLookMs = 0;
    std::string mScrapeMoveSrc, mScrapeMoveDst;   // relocation in flight: old/new folder ("" = none)
    bool mScrapeMoveNoRoom = false;   // the relocation found too little space and moved nothing (under mScrapeMutex)
    bool mScrapeMoveMode = false;          // the progress modal fronts a relocation (wording), until the next scrape
    bool mScrapeCopyMode = false;          // ... a folder copy (mScrapeJobTitle; mScrapeSkip = files already there)
    std::string mScrapeJobTitle;
    int  mScrapeSkip = 0;
    void scraperRefreshDir();              // read persist.gammaos.scraper.dir into mScrapeCacheDir
    bool scraperDirAvailable() const;      // configured folder exists (default dir always counts)
    void scraperStorageTick();             // per-frame: load when the SD mounts at boot/hotplug, drop on unplug
    void boxartFolderSelect(const std::string& path);   // folder-picker target 7: relocate the cache
    std::string scraperMissingCredsMsg(bool needSsDev, bool needTgdb);
    void scrapeMoveThreadFunc(std::vector<std::pair<std::string, ScrapeEntry>> entries,
                              std::string src, std::string dst);
    bool scraperAdoptMove(std::vector<std::pair<std::string, ScrapeEntry>>& moved);   // the new folder becomes the folder
    void scraperMoveStop();                // the menu ends: a folder move stops and is recorded
    void gsOpenClearArtConfirm();          // Game Systems editor: Clear Boxart confirm (theme key 49)
    void gsClearSystemArt(int sysIdx);     // delete the edited system's covers/fanart + manifest entries
    // Boxart icon textures: lazy per-ROM cover GL textures that replace the generic
    // cartridge icon, freed when leaving the Game category and on sleep/occlusion.
    // ar = width/height. pixel = a PICO-8 cart label: 128x128 pixel art uploaded NEAREST, drawn at an
    // integer multiple of its size (cartPixelSize) so every cart pixel stays square.
    struct BoxTex { GLuint tex = 0; float ar = 1.0f; bool pixel = false; uint64_t used = 0; size_t bytes = 0; };
    std::unordered_map<std::string, BoxTex> mRomBoxartCache;
    uint64_t mBoxartUseClock = 0;        // stamps BoxTex::used, for evicting the least recently drawn
    uint64_t mBoxartFrameClock = 0;      // mBoxartUseClock at the start of this frame
    uint64_t mBoxartPrevFrameClock = 0;  // ... and of the previous one (newer = drawn in the last two frames)
    bool mScrapeBoxartOn = false;        // per-frame cache of scraperBoxartEnabled()
    bool mNdsTileIcon = false;           // per-frame cache of persist.gammaos.nano.nds.tileicon (DS Icons On Tiles)
    // Data-loss guards: a loader sets its flag true when the on-disk file EXISTS but could not be
    // fully read (too big / IO error) or parsed. The matching saver then REFUSES to write, so a
    // failed load never overwrites (destroys) the user's real data. Absent file / clean load = false.
    // index.json and names.json: one read whole that is damaged is set aside instead (NanoSdAdopt.h).
    bool mScrapeIndexLoadErr = false;    // index.json (scraped covers/fanart/metadata)
    bool mRomNamesLoadErr    = false;    // names.json (per-game title overrides)
    bool mMusicCfgLoadErr    = false;    // nano_music.json (music library + playlists)
    bool mVideoCfgLoadErr    = false;    // nano_video.json (video library + playlists)
    bool mPhotoCfgLoadErr    = false;    // nano_photo.json (photo library + playlists)
    GLuint romBoxartTex(const std::string& romPath, float* outAR);
    void scraperFreeBoxart();            // delete all cached cover textures
    void scraperArtTick();               // per-frame: toggle cache + free-on-leave-Game + saDrainArt (both themes)
    // Decode scraped art to a GL texture via stb_image (AImageDecoder silently
    // fails on the scrape PNGs on this device; stb_image works, same as the cinfo
    // bg). maxDim>0 downscales (nearest) to bound VRAM. Render thread only.
    GLuint scraperDecodeTex(const std::string& path, int maxDim, float* outAR);
    // ---- async scraper-art decode (mirrors the photo-viewer worker) ----------
    // ONE worker for ALL scraper art (boxart icons + hover fanart + Information
    // page art): decode RGBA off the render thread, upload GL in saDrainArt() on
    // the render thread, so opening a Game system or Information never hitches.
    // Lazy-started on the first request; fully stopped+joined (zero threads/CPU at
    // idle) by scraperFreeBoxart on leaving Game / occlusion / the 96-cache backstop.
    enum ScrapeArtTarget { SA_BOX = 0, SA_CINFO_FAN, SA_DLG_FAN, SA_DLG_BOX, SA_NDS_FAN, SA_CART_BOX };
    struct SaDecReq { std::string path; int maxDim = 0; int target = 0; std::string key; uint64_t gen = 0; };
    struct SaDecRes { std::string path; int target = 0; std::string key; int w = 0, h = 0; float ar = 1.0f;
                      uint64_t gen = 0; std::vector<uint8_t> px; };
    std::thread mSaDecThread;
    std::mutex mSaDecMutex;
    std::condition_variable mSaDecCv;
    std::deque<SaDecReq> mSaDecQueue;
    std::vector<SaDecRes> mSaDecDone;
    std::set<std::string> mSaDecInFlight;        // dedup key = target-tagged path
    std::map<std::string, int64_t> mSaDecFailed; // the same key: when that file last did not decode (uptime ms)
    std::atomic<bool> mSaDecStop{false};
    std::atomic<bool> mSaDecStarted{false};
    std::atomic<uint64_t> mSaDecGen{0};          // bumped on teardown to drop stale results
    bool scraperDecodeRGBACpu(const std::string& path, int maxDim, int* outW, int* outH,
                              float* outAR, std::vector<uint8_t>& out);   // GL-free
    void saStartArtWorker();
    void saStopArtWorker();
    void saArtThreadFunc();
    void saRequestArt(const std::string& path, int maxDim, int target, const std::string& key);
    bool saArtPending(int target, const std::string& path);   // asked for and not uploaded yet
    void saDrainArt();                           // render thread: upload + route results
    // persistence + lazy load
    bool loadMusicConfig();
    static std::string musicLibraryText(const MusicLibrary& lib);
    void saveMusicConfig();                // asks the writer thread; a failure is told later
    void musicEnsureLoaded();              // parse JSON + NanoAudio init + kick a stale scan (guarded)
    void musicOnCatFocus();                // lazy-load the library when the Music category is focused
    // scan
    void musicScanAsync();                 // detached worker over mMusicFolders
    using MusicM3uEdits = std::map<std::string, std::vector<nanom3u::Edit>>;   // by the .m3u's path
    void musicScanThreadFunc(const std::vector<std::string>& folders, const std::vector<MusicTrack>& cacheVec,
                             const MusicM3uEdits& unsaved, uint64_t editSeq, uint64_t gone,
                             bool forceReprobe);   // the worker body, on copies
    static bool parseM3u(const std::string& m3uPath, MusicPlaylist& out);  // .m3u/.m3u8 -> playlist, out.unsaved laid over it
    static bool musicHideInAlbums(std::vector<MusicTrack>& tracks, const std::vector<MusicPlaylist>& playlists);
    void musicDrainScanResults();          // render-thread: swap in finished results + rebuild
    // folder import (Media Folders)
    void musicOpenFolders();               // push the music folders screen
    void buildMusicFoldersScreen(Ps3Level& out);
    void musicFolderSelect(const std::string& path);
    void musicRemoveFolder(int idx);
    // content
    void buildMusicColumnItems(std::vector<Ps3Item>& out);   // albums + playlists entry for the Music cat
    void buildMusicAlbumSubmenu(int albumIdx, Ps3Level& out);
    void buildMusicPlaylistsScreen(Ps3Level& out);
    void buildMusicPlaylistSubmenu(int plIdx, Ps3Level& out);
    // helpers
    std::vector<int> musicAlbumTrackIndices(const std::string& album) const;  // sorted track idxs
    std::vector<std::string> musicAlbumNames() const;                          // unique, ordered
    // Sort By (Y) on the Music column: orders the albums (within-album track order
    // stays on-disk by file path, deliberately - user 2026-06-15).
    int  mMusicSortField = 0;               // 0 = name, 1 = date (newest album track mtime), 2 = track count
    int  mMusicSortDir   = 1;               // 0 = desc, 1 = asc (name forced asc)
    std::map<std::string, std::pair<int64_t, size_t>> musicAlbums() const;   // each one's newest file time and track count
    std::string musicSortLabelCur() const;
    void musicSortCycleY();                 // Y on the Music column: cycle sort + banner
    // playlists
    int musicCreatePlaylist(const std::string& name);
    std::string musicPlaylistFolder();
    void musicPlaylistsToCard();
    void musicAddTrackToPlaylist(int plIdx, const std::string& file);
    void musicRemoveTrackFromPlaylist(int plIdx, const std::string& file);   // drop a track from a playlist + save
    void musicMoveInPlaylist(int plIdx, const std::string& file, int dir);   // reorder a track within a playlist (dir -1/+1) + save
    bool musicRemoveFile(const std::string& path);   // delete one file, never a folder
    void musicPlaylistEdited(int plIdx, nanom3u::Edit edit);   // after a change to its files: save it, in its .m3u too
    void musicWriteM3u(const MusicPlaylist& pl);               // ask for its unsaved changes to be written
    void musicM3uWritten(const std::string& m3uPath);
    void musicM3uDeleted(uint64_t seq, bool ok);               // seq: the delete's number, its playlist's editSeq
    void musicDeletePlaylist(int plIdx);   // erase a playlist (user JSON entry; m3u-derived also unlinks the .m3u) + save + rebuild
    // The audio engine instance (decode + AAudio + FFT). Lazy: init() on first Music
    // entry; open()/play() on first track play.
    NanoAudioPlayer mMusicPlayer;

    // AAudioStreamBuilder_openStream() BLOCKS until the audio service + HAL are up, which on a
    // cold boot can exceed the render watchdog (8s) and SIGABRT the whole process into a crash
    // loop. So the DSi ambiance stream is opened on a DETACHED thread, never on the render
    // thread. mAmbiance (NanoMenuSounds.h) says who has the player: the render loop never touches
    // it while its stream is being (asynchronously) opened.
    bool mDirectAmbiancePlaying = false;   // the direct-PCM carousel BGM loop is the active bed (pre-boot)
    bool mDirectWarmHold = false;          // DSi: card held open (silence) from the first frame so the amp is up before the first sound
    bool mPs3DirectHolding = false;        // PS3 theme is holding card0 open through early boot (ps3EarlyAudioTick)
    bool mDirectHandedOff = false;         // the direct-PCM engine's card0 has been handed to the audio HAL (once, post-boot)
    void nanoDirectHandoffTick();  // guaranteed direct-PCM -> HAL handoff even when the home ticks never run (setup wizard)
    // Looping DSi home background ambiance (menu_ambiance.wav), looped by restart-on-ended,
    // stopped off-home.
    NanoAudioPlayer mAmbiancePlayer;
    menusounds::Music mAmbiance;
    void ndsAmbianceTick(bool wantOnHome);   // per-frame: start/loop/stop the carousel ambiance
    void ambianceRest();                     // close it where those frames end: screen off, an app in front, the exit
    void ps3EarlyAudioTick();                // per-frame: PS3 theme holds card0 open through early boot (SFX audibility)
    // Pre-boot-complete menu-effect hook shared by the DSi + PS3 themes: while the RK3568 audio server
    // is still initialising, play the effect on the direct-ALSA one-shot path (mixed over any early
    // BGM) instead of blocked AAudio. Returns true if queued to the direct mixer, false -> use AAudio.
    bool earlySfxOneShot(const char* wavName, float master);
    bool earlyAudioDirect() const;           // the menu sounds go straight to the sound card now (NanoEarlyAudio.h)
    void ndsSfxPlay(int which);              // trigger a DSi interactive SFX (NDS_SFX_* id, NanoMenuPS3Boot.cpp)
    void ndsSfxTick();                       // per-frame: diff menu state -> fire nav/drill/back/launch SFX
    // PS3 XMB cursor/enter sound (SE02_Cursor.wav): a dedicated low-latency SFX player, decoded once
    // and retriggered by a non-blocking atomic on each D-pad/touch move and on item enter. The audio
    // is mixed on the AAudio callback thread so it never touches nano's render performance.
    void ps3NavSound();                      // cursor move (SE02_Cursor); thin wrapper over ps3Sfx
    // Authentic PS3 XMB nav effects (firmware system_plugin: SE02 cursor / SE03 OK / SE04 back /
    // SE05 category / SE08 option / SE09 error). ps3Sfx(PS3_SFX_* id, the namespace-scope Ps3SfxId
    // above) plays via the early-boot direct mixer before the audio server is up, else the pre-loaded
    // AAudio player (NanoMenuPS3Boot.cpp). Enum is at namespace scope so the file-static player array
    // in NanoMenuPS3Boot.cpp can name PS3_SFX_COUNT.
    void ps3Sfx(int which);

    // ==== Video library (R4) ==============================================
    // Mirrors the Music library; HW playback via NanoVideo. Folder import reuses the
    // picker (mFolderPickTarget = 3). The web video section has no library/import/sort
    // (videos are flat demo items); these are a nano addition (user request) on top of
    // a 1:1 player UI. Persisted to nano_video.json. Lazy: parsed on first Video focus.
    struct VideoItem {
        std::string file;        // absolute path
        std::string name;        // display name (filename without extension)
        std::string vcodec;      // "AVC"/"HEVC"/... (column subtitle + Info)
        std::string acodec;
        double durationSec = 0.0;
        int w = 0, h = 0;
        int64_t sz = 0;          // file size in bytes
        int64_t mtime = 0;       // for incremental rescan
        double resumeSec = 0.0;  // last-played position for Resume (0 = none / start fresh)
        bool hasIcon = false;    // a custom Change-Icon poster was set (cached by path, kind 'v')
    };
    // A live stream reference (IPTV channel) carried by the player queue and stored in a
    // playlist alongside local files. Keeps the channel name so it survives an index refresh.
    struct VidStreamRef { std::string name; std::string url; std::string group; };
    struct VideoPlaylist {
        std::string name;
        std::vector<std::string> files;       // references VideoItem.file (user-only; preserved across scans)
        std::vector<VidStreamRef> streams;    // IPTV/live-stream channels added to this playlist
    };
    std::vector<std::string> mVideoFolders;
    std::vector<VideoItem>   mVideos;
    std::map<std::string, double> mVideoResumeAway;   // Resume positions of files no scan finds now (a card that is out)
    std::vector<VideoPlaylist> mVideoPlaylists;
    struct VideoLibrary {                   // what nano_video.json holds
        int version = 0;
        std::vector<std::string> folders;
        std::vector<VideoItem> videos;
        std::map<std::string, double> resumeAway;
        std::vector<VideoPlaylist> playlists;
    };
    std::shared_ptr<libraryfile::LibraryFile<VideoLibrary>> mVideoFile =
        std::make_shared<libraryfile::LibraryFile<VideoLibrary>>("/data/system/nano_video.json");
    // 2 = per-file resume position ("pos"); 3-5 = re-probe TS so the descramble path replaces stale "SCRAMBLED"
    // codec labels; 6 = re-probe .avi only (the length of films over 1 GB, and of recordings that were cut off);
    // 7 = re-probe what is labelled "SCRAMBLED" only (more recordings that are not are recognised);
    // 8 = re-probe what has a codec name like "X-FFMPEG-MJPEG", or a picture and no sound (Linux: AMR), only
    static const int kVideoMetaVersion = 8;
    int  mVideoCfgVersion = 0;              // the one mVideos was read by; raised when a scan's result is taken
    bool mVideoLoaded = false;              // library parsed once (lazy, first Video entry)
    bool mVideoCatsStale = false;           // a scan finished -> rebuild the Video column
    int  mVideoSortField = 0;               // 0 = name, 1 = date (mtime), 2 = duration
    int  mVideoSortDir = 1;                 // 0 = desc, 1 = asc (name forced asc)
    std::mutex mVideoScanMutex;
    std::vector<VideoItem> mVideoScanResults;
    uint64_t mVideoScanGone = 0;            // mMediaGone.count() when their scan began
    std::atomic<bool> mVideoScanReady{false};
    std::atomic<bool> mVideoScanRunning{false};
    std::atomic<bool> mVideoScanPending{false};
    std::atomic<int64_t> mVideoScanRetryAt{0};    // as mPhotoScanRetryAt
    bool videoStorageReady() const;
    bool loadVideoConfig();
    static std::string videoLibraryText(const VideoLibrary& lib);
    void saveVideoConfig();                 // asks the writer thread
    void videoEnsureLoaded();               // parse JSON + kick a stale scan (guarded)
    void videoOnCatFocus();                 // lazy-load when the Video category is focused
    void videoScanAsync();
    void videoScanThreadFunc(const std::vector<std::string>& folders, const std::vector<VideoItem>& cacheVec,
                             int cfgVersion, uint64_t gone);
    void videoDrainScanResults();           // render-thread: swap in finished results + rebuild
    void videoRefresh();                    // user-triggered rescan
    void videoOpenFolders();                // push the video folders screen (import)
    void buildVideoFoldersScreen(Ps3Level& out);
    void videoFolderSelect(const std::string& path);
    void videoRemoveFolder(int idx);
    void buildVideoColumnItems(std::vector<Ps3Item>& out);   // scanned video files for the Video cat
    // Video "Change Icon": grab the current playback frame into the shared thumb cache (keyed by
    // path) and show it as the video's column icon instead of the film badge.
    bool   videoIconWrite(const std::string& videoPath, const uint8_t* rgba, int w, int h);  // (def in NanoMenuPhotos.cpp: reaches the static cache helpers)
    bool   videoIconExists(const std::string& videoPath);   // 'v' poster present on disk? (def in NanoMenuPhotos.cpp)
    GLuint videoPosterTex(const std::string& videoPath);       // to draw now; asks for it when it is not read yet (def in NanoMenuPhotos.cpp)
    GLuint videoRowIcon(const Ps3Item& it, GLuint* nmap = nullptr);   // a row's icon, the poster for a video that has one; *nmap: 0 with a poster
    void   videoPosterGone(const std::string& videoPath);      // its file is not there: a new one is made
    void   videoPosterTick(bool frame);                        // uploads what the worker has read; frame: once per frame, lets go of what is over the limit
    void   videoIconInvalidate(const std::string& videoPath);  // drop + free a cached icon texture
    void   videoIconGrabCurrentFrame();                        // render thread, GL current: FBO grab of the live frame
    PosterCache mVidPosters;                                   // the posters of the rows near the screen
    std::unique_ptr<nanost::Worker<int>> mPosterReader;        // reads them; made at the first one
    bool mVidIconGrabPending = false;                          // a Change-Icon confirm is waiting for the next rendered frame
    std::string mVidIconGrabPath;                              // video PATH whose icon to set (re-resolved at grab time; index would go stale on a rescan)
    // Auto thumbnail generation: one-off decode of a single frame per fresh video, cached to the
    // shared 'v' thumb blob on disk (persists so it never regenerates for unchanged media). The
    // frame is only reachable via NanoVideo's GL path, so this is an INCREMENTAL render-thread state
    // machine driving a dedicated headless decoder (never mVideoTest) one video at a time across
    // frames. Gated hard on "no live decoder" - the SoC has ONE HW video decoder (see wpVideoTick).
    void videoThumbTick();                                     // render thread, GL current: advance the auto-thumb machine one step
    bool videoThumbContended();                                // another owner holds (or is about to take) the HW decoder
    void videoThumbEnqueueMissing();                           // after a drain: queue every fresh video with no 'v' poster on disk
    void videoThumbAbandon();                                  // cancel + async-free the headless decoder + reset to IDLE (decoder contended)
    enum VidThumbState { VT_IDLE = 0, VT_OPENING, VT_WAIT_FRAME, VT_CLOSE };
    NanoVideo* mVidThumbDec = nullptr;                         // headless single-frame decoder (separate from mVideoTest / mWpVideoTop)
    std::vector<std::string> mVidThumbQueue;                   // video paths still needing a poster (drained front to back)
    size_t mVidThumbQIdx = 0;                                  // next queue entry to process (queue is append-only within a session)
    int mVidThumbState = VT_IDLE;                              // VidThumbState
    std::string mVidThumbPath;                                 // the path currently being decoded
    double mVidThumbDeadline = 0.0;                            // mEffectTime past which the current decode is abandoned (bad/DRM/slow file)
    std::thread mVidThumbOpenThread;                           // blocking openAsyncRun worker for the headless decoder
    std::atomic<bool> mVidThumbOpenDone{false};               // worker published its result
    std::atomic<bool> mVidThumbOpenOk{false};                // worker open succeeded
    // Video playlists (a nano addition; the web video section has none) - mirror music/photo.
    void buildVideoPlaylistsScreen(Ps3Level& out);
    void buildVideoPlaylistSubmenu(int plIdx, Ps3Level& out);
    int videoCreatePlaylist(const std::string& name);   // the index of the playlist of that name, new or there before; -1: no name
    void videoAddToPlaylist(int plIdx, const std::string& file);
    void videoRemoveFromPlaylist(int plIdx, const std::string& key, bool isStream);   // drop a file/stream from a video playlist + save
    void videoMoveInPlaylist(int plIdx, const std::string& key, bool isStream, int dir); // reorder a file/stream within its vector + save
    void videoDeletePlaylist(int plIdx);   // erase a video playlist (JSON-only) + save + rebuild
    bool  mVidPlChooserActive = false;
    std::vector<std::string> mVidPlChooserOpts;   // "New Playlist..." + existing names
    int   mVidPlChooserSel = 0;
    std::string mVidPlChooserFile;                // video file being added
    bool  mVidPlChooserIsStream = false;          // true = adding an IPTV channel (mVidPlChooserStream)
    VidStreamRef mVidPlChooserStream;             // the channel being added (when mVidPlChooserIsStream)
    float mVidPlChooserAnim = 0.0f;
    void vidOpenAddChooser(const std::string& file);
    void vidPlChooserMove(int dir);
    void vidPlChooserSelect();
    void vidPlChooserCancel();
    void drawVidPlChooser();
    void drawListPlChoosers();              // this and the music's, opened from a list
    void videoSortApply();                  // re-sort mVideos by the current field+dir
    void videoSortCycleY();                 // Y on the Video column: cycle sort + banner
    std::string videoSortLabelCur() const;
    bool videoSortLess(int a, int b) const;
    void videoAddStreamToPlaylist(int plIdx, const VidStreamRef& s);   // add an IPTV channel to a playlist
    void vidOpenAddStreamChooser(const VidStreamRef& s);               // "Add to Playlist" for a channel

    // ==== IPTV (live channels, nano addition) =============================
    // Channels parsed from the community iptv-org index.m3u (downloaded via device curl,
    // cached under /data, refreshed every 24h, cached copy kept if a refresh fails). Gated
    // by a first-use disclaimer (persist.gammaos.nano.iptv.agreed) and a Video Settings
    // toggle (persist.gammaos.nano.iptv). Grouped by the m3u group-title; activating a
    // channel streams its HLS URL through the video player (openIptvStream).
    // Two-level hierarchy: Group (the m3u group-title - a country or content group) ->
    // Sub (an alphabetical bucket, only when a group is large) -> Channels. A group small
    // enough to list directly has a single unnamed sub and skips straight to its channels.
    std::vector<streamlist::Entry> mIptvChannels;    // published flat list (UI reads under mIptvMutex)
    std::vector<streamlist::Group> mIptvCats;        // category -> bucket -> channels (sorted)
    std::mutex mIptvMutex;                            // guards the published channels/cats + status
    std::atomic<bool> mIptvScanRunning{false};       // a fetch/parse worker is in flight
    std::atomic<bool> mIptvReady{false};             // channels are loaded + usable
    std::atomic<bool> mIptvDirty{false};             // worker finished -> rebuild the open IPTV screen
    std::atomic<bool> mIptvRefused{false};           // the player's new address gave no list: the old one stays, and they are told
    std::string mIptvStatus;                          // "Loading..."/error text (guarded by mIptvMutex)
    std::string mIptvFrom;                            // the address the shown list came from (its worker only, one at a time)
    int mIptvEnabledCache = -1;                       // last-seen persist.gammaos.nano.iptv (live toggle-hide)
    void iptvOpen();                                  // disclaimer-passed entry: load + push the categories screen
    void iptvFetchAsync();                            // spawn the download/parse worker (guarded)
    void iptvFetchThreadFunc(const std::function<bool()>& quit);   // worker: streamlist::refresh (keeps the saved list on a failure)
    void iptvPublish(streamlist::List& list);
    void iptvDrain();                                 // render thread: rebuild the open IPTV screen; live toggle-hide
    void iptvRows(const streamlist::Group& g, int bucket, Ps3Level& out);   // a group's buckets (-1), or one bucket's rows
    void buildIptvCategoriesScreen(Ps3Level& out);    // IPTV -> category list (screenKind IPTV_GROUPS)
    void buildIptvSubmenu(const Ps3Item& row, Ps3Level& out);         // a category's or bucket's row -> its buckets or channels
    void openIptvStream(const std::vector<VidStreamRef>& queue, int startIdx);  // play a channel (queue = the group)
    // (vidOpenStream/vidOpenTitle are now the worker-thread vidOpenStreamRun/vidOpenTitleRun above)

    // ==== Internet Radio (live audio stations, nano addition - Music category) ============
    // Mirrors IPTV but audio-only: stations parsed from a community m3u (default the Pulham
    // Internet-Radio HQ list), downloaded via device curl, cached under /data, refreshed every
    // 24h (cached copy kept on a failed refresh). Gated by a first-use disclaimer
    // (persist.gammaos.nano.radio.agreed) and a Music Settings toggle (persist.gammaos.nano.radio).
    // The user can override the playlist URL (persist.gammaos.nano.radio.url). Grouped by the m3u
    // group-title; lists with no groups become one "All Stations" group split into alpha buckets.
    // Activating a station streams its URL through the MUSIC player (openRadioStation) so it gets
    // the Now-Playing screen, visualizers, clock-bar indicator and background playback.
    using RadioStation = streamlist::Entry;
    std::vector<RadioStation> mRadioStations;         // published flat list (UI reads under mRadioMutex)
    std::vector<streamlist::Group> mRadioCats;        // group -> bucket -> stations (sorted)
    std::mutex mRadioMutex;                            // guards the published stations/cats + status
    std::atomic<bool> mRadioScanRunning{false};       // a fetch/parse worker is in flight
    std::atomic<bool> mRadioReady{false};             // stations are loaded + usable
    std::atomic<bool> mRadioDirty{false};             // worker finished -> rebuild the open radio screen
    std::atomic<bool> mRadioRefused{false};           // the player's new address gave no list: the old one stays, and they are told
    std::string mRadioStatus;                          // "Loading..."/error text (guarded by mRadioMutex)
    std::string mRadioFrom;                            // the address the shown list came from (its worker only, one at a time)
    int mRadioEnabledCache = -1;                       // last-seen persist.gammaos.nano.radio (live toggle-hide)
    void radioOpen();                                  // disclaimer-passed entry: load + push the stations screen
    void radioFetchAsync();                            // spawn the download/parse worker (guarded)
    void radioFetchThreadFunc(const std::function<bool()>& quit);   // worker: streamlist::refresh (keeps the saved list on a failure)
    void radioPublish(streamlist::List& list);
    void radioDrain();                                 // render thread: rebuild the open radio screen; live toggle-hide
    void radioRows(const streamlist::Group& g, int bucket, Ps3Level& out);   // a group's buckets (-1), or one bucket's rows
    void buildRadioRootScreen(Ps3Level& out);          // Internet Radio -> group/bucket/station list (screenKind RADIO_STATIONS)
    void buildRadioSubmenu(const Ps3Item& row, Ps3Level& out);   // a group's or bucket's row -> its buckets or stations
    void openRadioStation(const std::vector<Ps3Item>& list, int listSel);    // play a station in the music player (queue = surrounding stations)

    // ---- Video player screen (R4 V2) - the full-screen 1:1 player (web drawVideoPlayer)
    bool mVidActive = false;                // the player is up
    std::vector<int> mVidList;              // mVideos indices in the player queue (all column videos)
    int  mVidIdx = 0;                       // current index into mVidList (or mVidStreamList for IPTV)
    // IPTV live-stream session: when true the player queue is mVidStreamList (channel URLs)
    // instead of mVidList/mVideos. Streams are live (no duration / seek / Resume).
    bool mVidIsStream = false;
    std::vector<VidStreamRef> mVidStreamList;
    float mVidEnterRaw = 0.0f;              // linear 0..1 (~400ms)
    float mVidEnterT = 0.0f;                // smoothstep of mVidEnterRaw (multiplies every layer's alpha)
    bool mVidPlaying = true;
    int  mVidScreenMode = 0;                // 0 Normal,1 Full Screen,2 Original,3 Zoom,4 Double Scale
    float mVidHintUntil = 0.0f;             // OSD bar auto-hide deadline (mEffectTime seconds)
    bool mVidOsd = false;                   // persistent Display toggle (keeps the bar visible)
    std::string mVidTransient; float mVidTransientUntil = 0.0f;   // top-center flash (FF/Rew/etc.)
    std::string mVidDispMode; float mVidDispModeUntil = 0.0f;     // screen-mode pill
    // Monotonic wall-clock safety net for the two timed OSD strings: mEffectTime is CLOCK_BOOTTIME mod
    // 500s (wraps) and only refreshes on a rendered frame, so a set-near-the-wrap or a stalled framebuffer
    // could leave "Audio: ..."/"Loading subtitles..." stuck. videoTick clears each past this real-time cap.
    int64_t mVidDispModeShownMs = 0; std::string mVidDispModePrev;
    int64_t mVidTransientShownMs = 0; std::string mVidTransientPrev;
    // resumeChoice: -1 = ask (direct Enter shows the Resume prompt for a watched title);
    // 1 = resume now (option-menu "Resume", no prompt); 0 = play from the start (option-menu
    // "Play from Beginning", caller clears the bookmark first).
    void openVideoPlayer(const std::vector<Ps3Item>& list, int listSel, int resumeChoice = -1);
    void closeVideoPlayer();                // release the decoder + fade out
    void videoTick();                       // enter/leave ease + end-of-stream auto-advance
    bool renderVideoPlayer();               // draws the player; true = it owns the screen
    void videoHardFree(bool sync = false);  // full decoder teardown; sync=true blocks (dtor), else async (sleep/occlusion)
    void vidSeek(double deltaSec);          // relative seek (D-pad L/R)
    void vidStepTitle(int dir);             // previous / next video in the queue
    void vidTogglePlay();
    void vidShowTransient(const std::string& text, float ms);

    // ---- Video transport extras (web vidScan/vidSlow/vidStepFrame/vidStop) -----
    // NanoVideo plays only at 1x, so every non-1x rate is timer-driven in videoTick:
    // native playback is paused and the position is seek()ed by rate*dt each frame.
    double mVidRate = 1.0;                   // scan/slow rate (1 = normal; <0 = reverse)
    bool   mVidStopped = false;             // Stop pressed (paused at t=0)
    int    mVidRepeat = 0;                  // 0 off,1 on,2 title,3 A-B,4 folder
    double mVidAbA = -1.0, mVidAbB = -1.0;  // A-B repeat points (seconds; -1 = unset)
    float  mVidVolume = 1.0f;               // 0..1 (applied to the video's audio track)
    int    mVidVolLevel = 4;                // Volume Control bar level -4..+4 (web v.volLevel); vol=(lvl+4)/8 on change. Seeded to +4 so the bar (9/9 full) agrees with the default applied audio (mVidVolume=1.0); level 0 would show "Normal"/0.5 while audio played at 1.0.
    // The video file's audio track: a second HW audio engine (AMediaExtractor/AMediaCodec ->
    // AAudio) opened on the same file, the picture is the master clock and the audio resnaps
    // when it drifts > 0.3s (web vidSyncAux). Lazy: opened on play, released on leave.
    NanoAudioPlayer mVidAudio;
    bool   mVidHasAudio = false;
    bool   mVidAudioStarted = false;        // audio held until the first video frame (avoids warmup desync)
    // Audio-track switch runs mVidAudio.release()+open() on a DETACHED worker, not the render thread:
    // release() joins the decode thread, which can be parked for seconds in a slow AMediaExtractor_seekTo
    // after a far seek. Doing it inline froze the UI (and used to trip the render watchdog). The render
    // thread claims the flag + spawns the worker and returns; vidAudioSwitchJoin() settles it (waits the
    // flag) before any player teardown/close so the worker's release() can never race the close release().
    std::atomic<bool> mVidAudSwitchDone{true};   // false while a switch worker is in flight
    void vidAudioSwitchJoin();                    // wait out an in-flight async audio-track switch (watchdog-exempt)
    float  mVidAudioResyncT = 0.0f;         // last A/V resync time (cooldown so resync never tight-loops)
    int    mVidAudioBrokeOff = 0;           // how often this title's sound was fetched again after it broke off
    // .ts runs through the in-process single-pass demuxer: ONE read pointer feeds both the
    // HW video codec (NanoVideo fed mode) and the audio (liba52 -> mVidAudio fed ring), so
    // A/V stay in lockstep with no system extractor. Everything else uses the normal path.
    NanoTsDemux mVidTsDemux;
    bool   mVidTsMode = false;              // current title's PICTURE is fed by mVidTsDemux
    bool   mVidTsAudio = false;             // current title's audio is fed by mVidTsDemux
    NanoAviDemux mVidAviDemux;              // RIFF/AVI demuxer (NDK extractor has no AVI support)
    bool   mVidAviMode = false;            // current title's picture and audio are fed by mVidAviDemux
    // The .ts video track's real AMediaFormat (captured by vidBuildTracks from the system
    // extractor): handed to NanoVideo's openAsyncRunFed so the HW decoder gets the full format (csd,
    // colour aspects) and cold-starts reliably. Owned here until then.
    AMediaFormat* mVidTsVideoFmt = nullptr;
    // ---- multiple audio tracks + subtitles (built per opened title; web audioTracks/subList) ----
    // One ASS/SSA [V4+ Styles] entry (parsed from the Matroska CodecPrivate header). Colours are
    // pre-decoded from ASS &HAABBGGRR (BGR order, inverted alpha) into straight rgba 0..1.
    struct AssStyle {
        std::string name;                      // style key (matched by the event Style field)
        float fontSizePx = 63.0f;              // PlayRes px (V4+ "Fontsize")
        float pr = 1, pg = 1, pb = 1, pa = 1;  // PrimaryColour rgba
        float ro = 0, go = 0, bo = 0, ao = 1;  // OutlineColour rgba
        float outlinePx = 2.0f;                // "Outline" thickness (PlayRes px)
        bool  bold = false, italic = false;
        int   alignment = 2;                   // numpad 1..9 (SSA legacy converted at parse)
        int   marginL = 0, marginR = 0, marginV = 0;
    };
    // A rendered subtitle cue. For plain tracks (SRT/CEA-608/DVB) only t/d/text are set and styled=false
    // so the renderer uses the legacy bottom-centre path. For ASS the worker fills the typeset layout.
    struct VidCue {
        double t = 0.0, d = 0.0; std::string text;   // start, duration, display text (tags removed)
        bool  styled = false;                   // true => use the positioned/coloured ASS path
        int   alignment = 2;                    // numpad 1..9
        bool  hasPos = false;                   // \pos/\move present => posX/posY anchor, ignore margins
        float posX = -1.0f, posY = -1.0f;       // PlayRes px anchor when hasPos
        float fontSizePx = 0.0f;                // PlayRes px; 0 => style/default
        float pr = 1, pg = 1, pb = 1, pa = 1;   // primary fill rgba
        float ro = 0, go = 0, bo = 0, ao = 1;   // outline rgba
        float outlinePx = 0.0f;                 // PlayRes outline thickness
        bool  bold = false, italic = false;     // flags only (no bold/slant glyph primitive)
        int   marginL = 0, marginR = 0, marginV = 0;   // effective margins (ignored when hasPos)
        int   layer = 0, order = 0;             // draw order: layer asc, then order (ReadOrder/index) asc
    };
    struct VidAudTrk { int idx = 0; std::string name; };           // idx = extractor track index
    struct VidSubTrk { std::string name; bool external = false; std::string file; int embIdx = -1;
                       std::vector<VidCue> cues;
                       bool dvb = false; int dvbPid = -1; int dvbPages[2] = {-1, -1};   // NanoDvbSub::Track
                       bool cea608 = false; int ccChannel = 0;
                       // Matroska embedded text sub: the track is listed cheaply at open, but its cues
                       // (a full-file cluster walk) are loaded LAZILY on first selection so the open never
                       // stalls. mkvNum = the MKV track number (>=0), mkvAss = ASS/SSA vs plain text.
                       int mkvNum = -1; bool mkvAss = false;
                       // ASS header (Matroska CodecPrivate 0x63A2), parsed once at header build on the render
                       // thread; the lazy-cue worker reads a value copy of this (never indexes mVidSubTracks).
                       bool assParsed = false;
                       int  assPlayResX = 1440, assPlayResY = 1080;   // [Script Info] PlayResX/Y (ASS default 384x288 if absent)
                       int  assWrapStyle = 0;                          // WrapStyle (0/3 => \n behaves as a space)
                       bool assScaledBorder = true;                    // ScaledBorderAndShadow (default yes for V4+)
                       std::map<std::string, AssStyle> assStyles;      // keyed by Style Name
                     };  // live line-21 caption (via NanoTsDemux)
    std::vector<VidAudTrk> mVidAudTracks;   // all audio tracks in the current file
    // The file's own time at which the player's position is 0: where the file begins on Linux, whose extractor
    // counts from there; 0 on Android, whose extractor gives the file's own times (vidBuildTracks). The times
    // Nano reads from a Matroska file itself, subtitles and chapters, go through vidbox::playerSec with it.
    int64_t mVidZeroUs = 0;
    std::vector<VidSubTrk> mVidSubTracks;   // embedded text subs + external SRT/VTT sidecars
    mutable std::vector<VidCue> mVidCcCues; // live CEA-608 cues snapshot (refreshed on read)
    int mVidAudCur = 0;                      // current index into mVidAudTracks
    int mVidSubCur = -1;                     // -1 = Off, else index into mVidSubTracks
    // enumerate audio + embedded text subs + sidecars; `demuxed`: mVidTsDemux plays the title and names its sound
    void vidBuildTracks(const std::string& file, bool demuxed);
    void vidReadEmbeddedCues(const std::string& file, int trackIdx, std::vector<VidCue>& out);
    void vidReadMkvEmbeddedSubs(const std::string& file);   // list Matroska sub tracks at open (the extractor lists none)
    void vidLoadMkvSubCues(int subIdx);                     // lazily load one MKV sub track's cues (bg thread)
    void vidPublishMkvSubCues();                            // render thread: adopt a finished lazy cue load
    void drawAssCue(const VidCue& c, float W, float H, int prX, int prY,
                    float sx, float sy, bool scaledBorder, float et);   // positioned/coloured ASS cue
    std::vector<std::string> wrapTextToWidth(const std::string& s, float fs, float maxW);   // greedy word-wrap (keeps \n)
    // wrapTextToWidth, stepping fs and lineH down together until the lines fit maxH (never below minFs).
    std::vector<std::string> wrapTextToFit(const std::string& s, float& fs, float& lineH, float maxW, float maxH, float minFs);
    // ASS header + per-event parse (static: pure logic, no member state; access the private nested
    // VidCue/VidSubTrk/AssStyle types). parseAssHeader runs at track build (render thread);
    // parseAssEvent runs on the lazy-cue worker thread from a value-copied style snapshot.
    static void parseAssHeader(const std::string& codecPrivate, const std::string& codecId, VidSubTrk& out);
    static void parseAssEvent(const std::string& rawBlock, const std::map<std::string, AssStyle>& styles,
                              int wrapStyle, int fileOrder, VidCue& c);
    // Lazy MKV subtitle cue load (see vidLoadMkvSubCues): the worker fills an object of its own and flips
    // ready; the render thread moves the cues into the track. One load at a time; opening another title
    // lets go of it (vidBeginOpen), so a worker still reading the title before never reaches this one's.
    struct VidSubLoad {
        std::atomic<bool>   ready{false};
        int                 idx = -1;
        std::vector<VidCue> cues;
    };
    std::shared_ptr<VidSubLoad> mVidSubLoad;      // render thread only
    void vidSetAudioTrack(int ordinal);             // switch the active audio track (re-opens mVidAudio)
    void vidOpenTitleAudio(const std::string& file);   // open audio for a NON-.ts title (mVidAudio)
    // (vidOpenTitle is now vidOpenTitleRun above - runs on the open worker thread)
    void vidCloseTitleAudio(bool async = true);     // stop the demux (if any) + release mVidAudio (async off the render thread)
    void vidAudioSeek(double sec);                  // seek the audio, routed to the demux for .ts
    double vidDuration() const;                     // duration (s): demux for .ts, else NanoVideo
    std::vector<VidCue> vidParseSrt(const std::string& text);   // SRT/VTT cue parser (web vidParseCues)
    const std::vector<VidCue>* vidActiveSubCues() const;        // cues for the selected sub track, or null
    double mVidScanLastTick = -1.0;         // wall-clock anchor for timer-driven scan
    double mVidScanPos = 0.0;               // commanded scan clock (decoder position lags + snaps to keyframes)
    double mVidLastPos = -1.0;              // buffering detection: last seen playback position
    float  mVidLastPosT = 0.0f;            // time the position last advanced
    bool   mVidBuffering = false;           // no new frame while playing -> show the buffering spinner
    // ---- Resume at last timestamp (per-file, persisted in nano_video.json "pos") ----
    bool   mVidResumeDirty = false;         // resume position changed since the last save
    double mVidResumeSaveT = -1.0;          // last debounced save time (mEffectTime)
    bool   mVidResumeAsk = false;           // the Resume / Play-from-beginning prompt is up
    int    mVidResumeSel = 0;               // 0 = Resume (default), 1 = Play from beginning
    double mVidResumeAskSec = 0.0;          // the saved position offered by the prompt
    void vidCaptureResume();                // store the current position onto the playing VideoItem
    void vidResumeConfirm();                // apply the highlighted Resume-prompt choice
    void drawVideoResume(float et);         // render the Resume prompt
    // Video-player modal dialog (web drawDialog confirm/info/busy), mirroring the home XMB
    // message dialog: Delete + Change Icon confirms, the Creating-icon/result chain, and the
    // no-audio / no-subtitle / Go-To-over-limit errors (web shows centred modals, not the
    // transient flashes nano used). Exists only while open; no allocations.
    bool   mVidDlgActive = false;
    int    mVidDlgKind = 0;                 // 0 = info (OK), 1 = confirm (Yes/No), 2 = busy (no button)
    std::string mVidDlgBody;
    int    mVidDlgSel = 1;                  // confirm: 0 = Yes, 1 = No (web defaultSel = No)
    int    mVidDlgYesAct = 0;               // confirm Yes action: 1 = Delete, 2 = Change Icon
    float  mVidDlgBusyUntil = 0.0f;         // busy auto-advance time (Creating icon... -> result)
    void   vidDlgInfo(const std::string& body);
    void   vidDlgConfirm(const std::string& body, int yesAct);
    void   vidDlgActivate();                // Cross on the dialog
    void   vidDlgBack();                    // Circle/Back on the dialog
    void   drawVideoDialog(float et);       // render the modal
    void vidStop();                         // pause + rewind to 0
    void vidScan(int dir);                  // Fast Forward / Fast Reverse (steps 1.5/10/30/120)
    void vidSlow(int dir);                  // Slow Forward / Slow Reverse (+-0.5)
    void vidStepFrame(int dir);             // single-frame step (pause + seek 1/30s)
    void vidFlash(int dir);                 // Instant Replay / Advance (+-15s)
    void vidBeginning();                    // Return to Beginning (or Previous if near start)

    // ---- Video control panel (VID_CP, web drawVideoPanel) ----------------------
    bool  mVidCpOpen = false;
    int   mVidCpSel = 0;                    // index into kVidCp
    int   mVidCpSelPrev = -1;
    float mVidCpAnimStart = -1.0f;          // open slide/fade start
    float mVidCpFocusStart = -1.0f;         // focus-change ease start
    bool  mVidCpClosing = false;
    float mVidCpCloseStart = -1.0f;
    float mVidCpPressStart = -1.0f;         // button invoke flash
    int   mVidCpPressSel = -1;
    // Panel submenu (screen mode / repeat / volume / AV settings / audio / subtitle)
    bool  mVidSubOpen = false;
    int   mVidSubKind = 0;                  // 0 screenmode,1 repeat,2 volume,4 audio,5 subtitle
    std::string mVidSubLabel;
    std::vector<std::string> mVidSubOpts;
    int   mVidSubSel = 0;
    bool  mVidPanelTouch = false;           // panel opened by a screen tap -> enlarge icons
    // Debounced touch scrub: NanoAudioPlayer::seek() joins+restarts the decode thread
    // (heavy, blocking on the render thread), so a live drag that seeks every move
    // freezes the render heartbeat and trips the 8s watchdog. Instead the drag only
    // previews a pending target; the real vidSeek fires once the finger settles/lifts
    // (mirrors the music player's mMpSeekPending debounce).
    bool   mVidScrubPending = false;
    double mVidScrubTarget = 0.0;           // pending seek target (seconds)
    float  mVidScrubInputT = 0.0f;          // mEffectTime of the last scrub input
    void vidPanelToggle();                  // Triangle: open/close the control panel
    void vidPanelOpen(bool byTouch = false);
    float vidPanelUi();                     // vidUiScale, enlarged when opened by touch
    void vidPanelClose();
    void vidPanelMove(int dx, int dy);      // spatial grid nav (+ submenu wrap)
    void vidPanelActivate();                // Cross on the focused control / submenu row
    void vidPanelBack();                    // Circle: close submenu, else close panel
    void vidSubBuild(int kind);             // populate mVidSubOpts/Sel for a control
    void vidSubConfirm();                   // apply the highlighted submenu row
    void drawVideoPanel(float closeT);      // render the panel (closeT>=0 drives close anim)
    // Shared XMB-style media option dialog (video + photo option lists): a solid dark
    // rounded panel centred on screen with a title + touch-capable rows. One look/behaviour
    // for every media list. With pick, its rows are touch zones: a tap picks the row, a tap outside
    // the panel runs dismiss, and a drag over a windowed list runs step (as Up/Down would).
    struct MediaOptDlg { float cx, cy, top, w, h, titleH, rowH, titleFs, rowFs, pad; int n, first, vis; };
    MediaOptDlg mediaOptDlgGeom(const char* title, const std::vector<std::string>& opts, int sel);
    void drawMediaOptDialog(const char* title, const std::vector<std::string>& opts, int sel, float alpha,
                            std::function<void(int)> pick = nullptr, std::function<void()> dismiss = nullptr,
                            TouchZones::Step step = nullptr);
    GLuint vidIcon(int n);                  // load+cache a videoplayer icon (NanoMenuPS3Icons.cpp)
    float  vidIconAR(int n);                // cached aspect ratio (w/h)
    std::map<int, GLuint> mVidIconCache;
    std::map<int, float>  mVidIconAR;

    // ---- Go To (in-player H:MM:SS seek picker, web drawVideoGoTo) ---------------
    bool mVidGoToOpen = false;
    int  mVidGoToH = 0, mVidGoToM = 0, mVidGoToS = 0;
    int  mVidGoToField = 0;                 // 0 h, 1 m, 2 s
    void vidGoToOpen();
    void vidGoToMove(int dx);               // L/R: change field
    void vidGoToAdjust(int dy);             // U/D: change the focused digit
    void vidGoToActivate();                 // Cross: seek to the chosen time
    void vidGoToClose();
    void drawVideoGoTo();

    // ---- Scene Search (chapter grid, web vidScene* / drawVideoScene) ------------
    // Chapters parsed directly from the container (mp4/mov QT chapter track + Nero
    // chpl; mkv EBML Chapters) since the NDK extractor does not expose chapters.
    struct VidChapter { double t = 0.0; std::string title;
                        GLuint thumbTex = 0; int thumbW = 0, thumbH = 0; };   // per-chapter preview frame (render-thread GL)
    std::vector<VidChapter> mVidChapters;   // sorted by time; empty = "No chapters"
    void vidParseChapters(const std::string& file);   // fill mVidChapters from the file
    // Chapter preview thumbnails: the SoC has a single HW video decoder that mVideoTest holds while a
    // clip plays, so a chapter's frame cannot be decoded independently. Instead the current chapter's
    // thumbnail is grabbed opportunistically from the live mVideoTest frame during playback (zero extra
    // decode), so previews fill in for chapters as they are watched or jumped to. Render thread only.
    int  vidCurrentChapter(double pos) const;      // index of the chapter containing pos (-1 if none)
    void vidCaptureChapterThumb(int idx);          // grab mVideoTest's current frame into chapter idx
    void vidFreeChapterThumbs();                   // glDeleteTextures all chapter thumbs (render thread)
    void vidJumpToChapter(int idx);                // seek player+audio to chapter idx (test hook / shared)
    // Optional PRE-CACHE: at open, before playback, seek the player through each chapter to grab a preview,
    // bounded by an overall wall-clock timeout so a slow MKV seek can never hang startup (the rest fill in
    // opportunistically during playback). Gated by persist.gammaos.nano.video.chapter_precache (default on).
    void   vidChapterPrecacheBegin(double resumeAt);
    void   vidChapterPrecacheTick();               // render thread: drives the open-time seek sweep
    bool   vidPrecacheSkip();                      // a button during the sweep: playback starts now; true = that was all it did
    int    mVidChapPreState = 0;                    // 0 off, 1 seek, 2 settle-then-grab
    int    mVidChapPreIdx = 0;
    double mVidChapPreDeadline = 0.0;               // overall budget (mEffectTime)
    double mVidChapPreSeekAt = 0.0;                 // when the current chapter seek was issued
    double mVidChapPreLandedAt = -1.0;              // when the seek reached the target (position near it)
    double mVidChapPreResumeAt = 0.0;              // position to resume playback at when done
    bool  mVidSceneOpen = false;
    bool  mVidSceneClosing = false;
    int   mVidSceneSel = 0;
    int   mVidSceneSelPrev = 0;
    int   mVidSceneTopRow = 0;          // first grid row shown above the footer
    float mVidSceneAnimStart = -1.0f;       // open fade start
    float mVidSceneCloseStart = -1.0f;
    float mVidSceneFocusStart = -1.0f;      // selection-change ease start
    void vidSceneOpen();                    // Scene Search: open the chapter grid (or "No chapters")
    void vidSceneClose();
    void vidSceneMove(int dx, int dy);      // grid nav (L/R = +-1 wrap, U/D = +-cols)
    void vidSceneActivate();                // Cross: seek to the focused chapter
    void drawVideoScene(float closeT);      // render the grid (closeT>=0 drives close anim)

    // ---- DVB / bitmap subtitles (NanoDvbSub) -----------------------------------
    // Decoded off the render thread (a large .ts can take seconds to stream + the
    // render watchdog would abort on a synchronous decode). Lazy: created only when
    // the user selects a DVB track, the whole pipeline freed on deselect/close.
    NanoDvbSub*       mVidDvb = nullptr;        // decoded subtitle timeline (or null)
    std::thread       mVidDvbThread;            // background decode worker
    std::atomic<bool> mVidDvbReady{false};      // timeline decoded + safe to read
    std::atomic<bool> mVidDvbLoading{false};    // decode in progress (shows a hint)
    std::atomic<bool> mVidDvbAbort{false};      // cancel a long decode on deselect/teardown
    std::string       mVidDvbPath;              // .ts being decoded
    int               mVidDvbPid = -1;          // subtitle PID (from probe)
    std::vector<std::pair<int, GLuint>> mVidDvbTexs;   // the regions on screen: index and picture
    void vidDvbSelect(const VidSubTrk& t);                 // start the background decode
    void vidDvbFree();                                     // join the worker + free all

    // ---- Now-Playing screen state (control panel + visualizers in Phase 3-5) ----
    bool mMpActive = false;            // the Now-Playing fullscreen is up
    std::vector<int> mMpQueue;         // track indices (into mMusicTracks) being played
    std::vector<std::string> mMpQueueFiles;  // parallel file paths so the queue survives a
                                       // library reload (mMusicTracks is replaced by a finished
                                       // rescan / external edit; the indices would otherwise dangle)
    int  mMpIdx = 0;                   // position in mMpQueue
    int  mMpVis = 0;                   // 0 = XMB Waves, 1 = Canyon, 2 = Globe, 3.. = wallpaper effects
    // The player starts on 0. Only the XMB look shows the waves for it at once; the others show their own
    // background until Square has come round to them.
    bool mMpWavesChosen = false;
    bool mpWavesShown() const { return mMpActive && mMpVis == 0 && (lookIsXmb() || mMpWavesChosen); }
    float mMpCanyonAlpha = 0.0f;       // Waves<->Canyon crossfade (eased 0..1 over ~0.5s)
    float mMpGlobeAlpha = 0.0f;        // Globe crossfade (eased 0..1 over ~0.5s)
    float mMpGlobeLon = 0.0f;          // auto-rotating longitude for the Globe visualizer
    bool mMusicResumeShown = false;    // is the Quick Menu "Resume Audio Player" item present
    int  mMpRepeat = 0;                // 0 off / 1 all / 2 one
    bool mMpShuffle = false;
    std::vector<int> mMpOrder;         // playback order (indices into mMpQueue, or mMpRadioQueue when radio)
    // Internet Radio session: when true the player queue is mMpRadioQueue (live station URLs),
    // not mMusicTracks. The Now-Playing screen shows station name / group / LIVE (no seek bar,
    // no FF/REW, no auto-advance on end); L/R step stations. mMpIdx indexes mMpRadioQueue.
    bool mMpIsRadio = false;
    std::vector<RadioStation> mMpRadioQueue;   // the playing station queue (the surrounding group)
    bool mMpRadioErrShown = false;             // one-shot: "Could not open this station." already shown
    void openMusicPlayer(const std::vector<Ps3Item>& list, int listSel);
    void musicRemapQueueAfterReload(); // re-resolve mMpQueue indices by file path after mMusicTracks is replaced
    void closeMusicPlayer();           // full stop + release the audio engine
    void minimizeMusicPlayer();        // hide the Now-Playing UI but keep audio playing
    void freeMusicVisGl();             // free Canyon/Globe GL immediately (park point; idempotent)
    void resumeMusicPlayer();          // reopen the Now-Playing screen on the live queue
    void mpPlayCurrent();
    void mpRebuildOrder();
    void mpStep(int dir, bool isAuto);
    void mpNext();
    void mpPrev();
    void musicTick();                  // per-frame: auto-advance on EOS + fades
    void mpAutoAdvance();              // next track at end of stream (no GL: every loop pass, screen off too)
    bool mpIsOpening() const;          // a track/station is loading (for the open spinner)
    bool mpOpened() const;             // the audio worker is through with the last open
    bool mpOpenDone() const;           // ... and it plays or failed
    void mpDropModals();               // the player's panel, playlist list, delete question and message
    int  mMpOpenId = 0;                // counts the opens; mMpOpenedId is the last one the worker finished
    std::atomic<int> mMpOpenedId{0};
    bool mMpAtEnd = false;             // the queue ended (repeat off), or none of it plays
    int  mMpBadRow = 0;                // tracks in a row that did not play
    float mMpOpenStartT = 0.0f;        // when the current open began (spinner delay + spin)
    bool mMpOpening = false;           // an OpenPlay was issued and audio has not started/failed yet.
                                       // Latch: set in mpPlayCurrent, cleared in musicTick and
                                       // mediaKeysTick once the player starts or fails (mpOpenDone),
                                       // and by a station's Pause or Stop.
    // Shared rotating loading/buffering spinner (icon 114); used by music + video overlays.
    void drawLoadingSpinner(float ccx, float ccy, float sz, float alpha);

    // Bluetooth AVRCP media control (NanoMediaBridge in system_server owns an
    // AVRCP-eligible MediaSession and bridges to these via system properties).
    bool mediaKeysTick(bool run = true);       // the remote's button and the player's state; true: a button came
    int64_t mMediaKeyMs = 0;                   // uptimeMillis() of the remote's last button pollInput took
    bool musicKeepsAwake(bool screenOff);      // screen off by the framework: the music holds the device up
    bool mpLoaded() const { return mMpIsRadio ? !mMpRadioQueue.empty() : !mMpQueue.empty(); }   // music or radio
    void nanoMediaDispatch(const char* cmd);   // one-shot transport command -> active player
    void vidMediaButton(const char* cmd);      // the same for the film that is up (mediakeys::filmButton); START too
    void nanoPublishMediaState();              // publish now-playing state + metadata for the bridge
    void writeMediaMetaJson(const std::string& title, const std::string& artist,
                            const std::string& album, const char* kind, double dur);
    std::string mMediaLastState;               // last-published playback state (change-gated)
    std::string mMediaLastKind;                // last-published source kind
    std::string mMediaLastPlaying;             // last-published media_playing screen-keepalive flag
    std::string mMediaLastPos;                 // last-published whole-second position
    std::string mMediaLastDur;                 // last-published whole-second duration
    std::string mMediaMetaSig;                 // last-published title/artist/album/kind signature
    unsigned    mMediaMetaGen = 0;             // metadata generation counter (bumped on track change)
    // The metadata JSON write (open/write/fsync/rename on /data) must NOT run on the
    // render thread: under heavy I/O (a video/stream playing) + memory pressure the
    // rename can stall for seconds and trip the render watchdog (SIGABRT). The render
    // thread snapshots the metadata and hands it to this detached writer, which does
    // the file write THEN the gen-prop bump (that order, so the bridge watching the
    // prop always reads a current file). Single coalesced slot: only the latest matters.
    NanoWorkerExit mWorkerExit;                // the detached workers using members, ended by ~NanoMenu
    struct MediaMetaReq { std::string title, artist, album, kind; double dur; unsigned gen; };
    std::mutex mMediaWriteMutex;
    std::condition_variable mMediaWriteCv;
    MediaMetaReq mMediaWritePending;
    bool mMediaWriteHasPending = false;
    bool mMediaWriteStarted = false;
    void mediaMetaWriter();                    // detached worker: file write + gen-prop bump
    void queueMediaMetaWrite(const std::string& title, const std::string& artist,
                             const std::string& album, const char* kind, double dur, unsigned gen);

    // Now-Playing fullscreen render + control panel (1:1 web drawMusicPlayer / MP_CP).
    bool mMpFullInfo = true;           // Display toggle (counter/time/codec/seek cluster); shown by default
    // Coalesced (debounced) seek for Left/Right scrub: pressing only updates a target
    // + previews it; the heavy NanoAudio::seek() (it joins+restarts the decoder) is
    // committed once after input settles, so rapid/held scrubbing never blocks the
    // render thread (which would trip the watchdog).
    bool   mMpSeekPending = false;
    double mMpSeekTarget = 0.0;        // desired position (seconds) while scrubbing
    float  mMpSeekInputT = 0.0f;       // mEffectTime of the last scrub press
    // Async audio-control worker: NanoAudio control ops (play/pause/stop/seek/open)
    // can block on the audio server / codec; running them on the render thread risks
    // a watchdog abort or a hang. The render thread enqueues a command (cheap) and a
    // dedicated worker executes the blocking op, so the render loop never stalls.
    enum class MpAudioCmd { Play, Pause, Stop, Seek, OpenPlay, Release };
    struct MpAudioReq { MpAudioCmd cmd = MpAudioCmd::Play; double arg = 0.0; std::string path; bool radio = false; int id = 0; };
    std::mutex mMpAudioMutex;
    std::condition_variable mMpAudioCv;
    std::deque<MpAudioReq> mMpAudioQueue;
    bool mMpAudioStarted = false;
    void mpAudioCmd(MpAudioCmd cmd, double arg = 0.0, const std::string& path = std::string(), bool radio = false);
    void mpAudioWorker();
    // True while an OpenPlay is in flight (mpAutoAdvance clears it): the sound is only between tracks,
    // so the screen-off code keeps the device awake.
    bool mMpAdvancing = false;
    int  mMpVolLevel = 0;              // -4..+4 (web volLevel); maps to (lvl+4)/8 gain
    float mMpEnterT = 0.0f;            // player-presence fade 0..1 (bar fades in), smoothstep of mMpEnterRaw
    float mMpEnterRaw = 0.0f;          // linear 0..1 enter progress (~1.0s), eased into mMpEnterT (web mpEnterRaw)
    float mMpChromeT = 1.0f;           // XMB chrome presence during the player enter cross-fade (1 full, 0 hidden)
    float mMpFullInfoT = 0.0f;         // full-info cluster fade 0..1
    // control panel (TRIANGLE)
    bool  mMpCpOpen = false;
    bool  mMpCpTouch = false;          // panel opened by a screen tap -> enlarge icons
    int   mMpCpSel = 0;                // index into MP_CP
    int   mMpCpSelPrev = -1;
    float mMpCpAnimStart = -1.0f;      // open slide/fade start (mEffectTime)
    float mMpCpFocusStart = -1.0f;     // focus-change ease start
    bool  mMpCpClosing = false;
    float mMpCpCloseStart = -1.0f;
    float mMpCpPressStart = -1.0f;     // button invoke flash
    int   mMpCpPressSel = -1;
    bool  mMpVolSub = false;           // Volume Control submenu inside the panel
    // transient transport glyph (skip/back/ff/rew flash ~900ms)
    int   mMpTransientIcon = -1;
    float mMpTransientUntil = 0.0f;
    // visualizer-name banner + full-screen message chain
    std::string mMpBanner; float mMpBannerStart = -1.0f;
    std::string mMpMsg; float mMpMsgStart = -1.0f; float mMpMsgDur = 0.0f; int mMpMsgThen = 0;
    std::map<int, GLuint> mMpIconCache;
    std::map<int, float> mMpIconAR;   // audioplayer icon aspect ratios (w/h; pills are non-square)
    GLuint mMpJacketTex = 0;
    // Per-track album art (one slot, reloaded when the displayed track changes): a
    // <folder>/<trackname>.<img> overrides a <folder>/<foldername>.<img> album cover;
    // mMpArtTex==0 means "no art for this track -> use the note placeholder".
    int    mMpArtTi = -1;
    GLuint mMpArtTex = 0;
    GLuint mpIcon(int n);              // load+cache an audioplayer icon texture (NanoMenuPS3Icons.cpp)
    float  mpIconAR(int n);           // cached aspect ratio (w/h) of an audioplayer icon, 1.0 if unknown
    GLuint mpJacket();                 // load+cache the default jacket cover texture
    GLuint mpTrackArt(int ti);        // folder/per-track album art for track ti (0 if none)
    void   mpFreeArt();               // free the cached art texture (on close / track change)
    // Per-album folder art for the XMB Music column (embedded in the album icon, like
    // the web photo folders). Cached by album name; 0 means "no art / tried".
    //
    // Resolved on a WORKER, never in draw. Finding album art means probing candidate cover files
    // and, failing that, reading the first track's ID3v2 tag. Both are ordinary-fast on local
    // storage and take seconds per album on a network share, and mpAlbumArt() is called from the
    // draw path - which blocked the render thread long enough for startRenderWatchdog() to abort
    // nano outright the moment a user pointed Music at an FTP share. The render thread now only
    // ever looks up an already-decoded result and uploads it; the filesystem work happens off it.
    std::map<std::string, GLuint> mMpAlbumArt;   // render thread only: album -> texture (0 = none)
    GLuint mpAlbumArt(const std::string& albumName);   // non-blocking: queues, returns 0 until ready

    // One job type for both the per-album cover and the per-track cover in Now-Playing: they do the
    // same filesystem work and must both stay off the render thread.
    // Also carries photo-cover work: same shape (decode off-thread, upload on the render thread),
    // so it shares the worker rather than starting a third one.
    static constexpr int kPhotoCoverPx = 160;   // Photo column cover size
    // Thin wrappers so the art worker (a different translation unit) can decode and upload a photo
    // cover: the real helpers are file-static in NanoMenuPhotos.cpp.
    static bool photoDecodeCoverPixels(const std::string& path, int s, std::vector<uint8_t>* out);
    static bool photoDecodePixels(const std::string& path, int maxDim,   // the whole picture, within maxDim
                                  int* w, int* h, std::vector<uint8_t>* out);
    GLuint      photoUploadCover(const uint8_t* px, int w, int h);
    void        photoWriteCoverCache(const std::string& file, const uint8_t* px, int w, int h);
    struct MpArtJob    { std::string album; std::string track; bool isTrack = false; int ti = -1;
                         bool isPhoto = false; int photoIdx = -1; std::string cacheFile;
                         // wpSlot 0 = top, 1 = bottom; -1 = not a wallpaper job.
                         int wpSlot = -1; int decodePx = 0;
                         int gen = 0; };   // mMpArtGen when it was queued
    // Pixels rather than a texture: GL calls belong to the render thread, so the worker decodes
    // and the render thread uploads.
    struct MpArtResult { std::string album; int w = 0; int h = 0; std::vector<uint8_t> px;
                         bool isTrack = false; int ti = -1;
                         bool isPhoto = false; int photoIdx = -1; std::string cacheFile;
                         // wpSlot 0 = top, 1 = bottom; -1 = not a wallpaper job.
                         int wpSlot = -1; int decodePx = 0;
                         int gen = 0;
                         bool unread = false; };   // nothing, and its file could not be read: ask again later

    void wpQueueShare(int slot, const std::string& path);  // a wallpaper on a network share: the worker reads it
    void mpRequestAlbumArt(const std::string& albumName);  // queue one album (idempotent)
    void mpDrainAlbumArt();                                // render thread: upload finished work
    void mpClearAlbumArt();                                // free the cached covers (on rescan)

    // Folder browser listing, resolved off the render thread.
    //
    // buildFolderBrowser() used to opendir() the directory and stat() every entry inline, on the
    // same thread that draws. That is the screen used to pick a media folder, so pointing it at a
    // network share meant one round trip per entry with the render thread held the whole time -
    // the watchdog kills nano at 8s. The listing now happens on a worker and the screen shows a
    // "Loading..." row until it lands. Only the roots screen stays synchronous: it reads /storage,
    // /mnt/media_rw and the mount table, none of which touch a server.
    void fbRequestListing(const std::string& path);
    void fbTick();                                         // render thread: swap in a finished listing
    bool fbWaiting() const;

    FolderLister             mFbLister;
    // One-entry cache: the browser shows a single directory at a time, so this is all the memory
    // it needs to avoid re-requesting the listing on every rebuild of the same screen.
    std::string              mFbCachePath;
    std::vector<FolderEntry> mFbCacheEntries;
    bool                     mFbCacheOk = false;      // it could be read
    bool                     mFbCacheValid = false;
    void mpStartArtWorker();
    void mpStopArtWorker();
    // preferTrackStem: when set, the track's own basename is tried before the folder's, which is
    // how a per-track cover overrides the album one.
    static bool mpResolveArtPixels(const std::string& firstTrackPath, int maxDim,
                                   int* w, int* h, std::vector<uint8_t>* px,
                                   bool preferTrackStem, bool* unread);

    std::mutex               mMpArtLock;
    std::condition_variable  mMpArtCv;
    std::deque<MpArtJob>     mMpArtQueue;     // guarded by mMpArtLock
    std::vector<MpArtResult> mMpArtDone;      // guarded by mMpArtLock
    std::set<std::string>    mMpArtPending;   // guarded by mMpArtLock: queued or in flight
    std::thread              mMpArtThread;
    std::atomic<bool>        mMpArtQuit{false};
    bool                     mMpArtStarted = false;
    int                      mMpArtGen = 0;       // render thread: the album covers' round (mpClearAlbumArt)
    int64_t                  mMpArtRetryAt = 0;   // render thread, ms: when what could not be read is asked for again (0: nothing)
    void renderMusicPlayer();         // the Now-Playing fullscreen draw
    void openMpOpt(bool byTouch = false);  // open the control panel
    float mpPanelUi();                // mpUiScale, enlarged when opened by touch
    void closeMpOpt();                // close it (or the volume submenu first)
    void mpOptMove(int dx, int dy);   // grid nav (dx +right, dy +grid-up)
    void mpOptActivate();             // X on the focused control
    void mpOptBack();                 // Circle inside the panel (vol-sub -> panel -> close)
    void drawMpOpt(float closeT);     // render the panel (closeT>=0 drives the close anim)
    void drawMpVolMeter(float t);     // the Volume Control submenu meter
    void drawMpStatusRow(float ax, float fade);   // play-state/transport/repeat/shuffle row
    void mpShowMsg(const std::string& text, float durMs, int then);
    void mpCycleVis();                // SQUARE: cycle Waves/Canyon/Globe + wallpaper effects + banner
    int  mpVisCount() const;          // total music visualizers (3 + wallpaper-effect extras)
    int  mpVisEffectId() const;       // wallpaper-effect id for mMpVis>=3, else 0
    // Add-to-Playlist chooser (player): an XMB-style modal list to add the current
    // track to an existing playlist or create a new one (web mpOpenAddChooser).
    bool mMpPlChooserActive = false;
    std::vector<std::string> mMpPlChooserOpts;   // "New Playlist..." + existing names
    int   mMpPlChooserSel = 0;
    std::string mMpPlChooserFile;                // the track being added
    float mMpPlChooserAnim = 0.0f;               // open fade
    void mpOpenAddChooser(int trackIdx = -1);   // build + open the add-to-playlist chooser (trackIdx <0 = the now-playing track)
    void mpPlChooserMove(int dir);    // up/down through the options
    void mpPlChooserSelect();         // commit the highlighted option
    void mpPlChooserCancel();         // dismiss without adding
    void drawMpPlChooser();           // render the modal list

    // In-player Delete confirm: deleting a track keeps the Now-Playing screen up (removes it from
    // the queue and advances to the next), instead of dropping back to the XMB. A small vertical
    // Delete/Cancel modal over the player, driven by the same nav keys as the playlist chooser.
    bool  mMpDelConfirmActive = false;
    int   mMpDelConfirmSel = 0;                  // 0 = Cancel (default), 1 = Delete
    float mMpDelConfirmAnim = 0.0f;              // open fade
    std::string mMpDelConfirmName;               // track title shown in the prompt
    std::string mMpDelConfirmFile;               // its file: what Delete deletes
    void mpDelConfirmOpen();          // open the confirm for the current track
    void mpDelConfirmMove(int dir);   // toggle Delete / Cancel
    void mpDelConfirmSelect();        // act on the highlighted choice
    void mpDelConfirmCancel();        // dismiss without deleting
    void mpDeleteFile(const std::string& f);   // delete a track, then mpDeletedFile
    void mpDeletedFile(const std::string& f);  // its file is gone: drop it from the queue, go on if it was playing
    void drawMpDelConfirm();          // render the confirm modal

    // ======================= Photo viewer (PS3 XMB port) =======================
    // Library model (nano_photo.json), folder import (reuses the folder picker via
    // mFolderPickTarget = 2), the scanner, the Photo-column groups + thumbnail grid,
    // the full-screen viewer and the in-viewer control panel (the same icon style /
    // spacing / focus treatment as the Music MP_CP control panel). 1:1 source of
    // truth: /work/ps3/xmb-app/index.html (the Photo DATA category, photoViewer,
    // drawPhotoGrid, PV_CP / drawPvPanel, drawPvInfo). Implemented in NanoMenuPhotos.cpp.
    struct PhotoItem {
        std::string file;     // absolute path
        std::string name;     // filename without extension (display)
        std::string date;     // "YYYY-MM-DD HH:MM" capture date (file mtime proxy)
        int w = 0, h = 0;     // native pixel dimensions
        int64_t sz = 0;       // file size in bytes
        int64_t mtime = 0;    // for incremental rescan
    };
    struct PhotoPlaylist {
        std::string name;
        std::vector<std::string> files;   // references PhotoItem.file
    };
    std::vector<std::string>   mPhotoFolders;
    std::vector<PhotoItem>     mPhotos;
    std::vector<PhotoPlaylist> mPhotoPlaylists;
    struct PhotoLibrary {                 // what nano_photo.json holds
        std::vector<std::string> folders;
        std::vector<PhotoItem> photos;
        std::vector<PhotoPlaylist> playlists;
    };
    std::shared_ptr<libraryfile::LibraryFile<PhotoLibrary>> mPhotoFile =
        std::make_shared<libraryfile::LibraryFile<PhotoLibrary>>("/data/system/nano_photo.json");
    static const int kPhotoMetaVersion = 1;
    int  mPhotoCfgVersion = 0;
    bool mPhotoLoaded = false;            // library parsed once (lazy, first Photo entry)
    bool mPhotoCatsStale = false;         // a scan finished -> rebuild the Photo column at root
    int  mPhotoGroupIdx = 0;              // 0 By Month, 1 By Year, 2 By Album, 3 All
    // Sort By (web photoSortBy, 5 options): field 0 = film(EXIF) date, 1 = import
    // (file mtime) date, 2 = image name. dir 0 = desc, 1 = asc (name forced asc).
    // Default = Film Date ascending (web subDef 1, the live firmware default).
    int  mPhotoSortField = 0;
    int  mPhotoSortDir   = 1;
    bool photoSortLess(int a, int b) const;   // compare two photo indices by the current field+dir
    void photoApplySort();                    // re-group the column + re-sort the open grid in place
    void photoSetSort(int field, int dir);    // set + apply (option-menu submenu)
    void photoSortCycleY();                   // Y on the grid/folder: cycle the 5 sort options + banner
    std::string photoSortLabelCur() const;    // current sort label for the option-menu "Sort By" row
    // Transient centered banner over the photo column/grid (Sort By / Group Content
    // change feedback, web showGroupBanner). Empty start = inactive (no idle cost).
    std::string mPhotoBanner; float mPhotoBannerStart = -1.0f;
    void photoShowBanner(const std::string& text);
    void drawPhotoBanner();

    // ==== Media folder view (Y toggles) ==================================
    // Y on the Photo / Video / Music column root toggles a FOLDER VIEW: the column regroups by the
    // media file's parent directory (each folder drills into its files) instead of the default view
    // (Photo date groups / flat Video list / Music albums). Persisted per library so it survives a
    // reboot. Sort stays reachable via the Triangle option menu. Read live by the column builders.
    bool mPhotoFolderView = false;
    bool mVideoFolderView = false;
    bool mMusicFolderView = false;
    void photoToggleFolderView();     // Y on the Photo column
    void videoToggleFolderView();     // Y on the Video column
    void musicToggleFolderView();     // Y on the Music column
    void buildVideoFolderSubmenu(const std::string& dir, Ps3Level& out);  // videos in one folder

    // ==== Game category system ordering (Y cycles) =======================
    // Y on the Game category re-orders the system tiles (below the fixed Recently Played /
    // Applications / Favorites / Collections rows). mXmbSystems is NEVER reordered (its order is
    // the user's Game Systems editor order and is persisted separately); buildPs3Cats emits the
    // system tiles through a sorted local index vector. persist.gammaos.nano.gamesort survives a
    // reboot. Modes: 0 Default (editor order), 1 A-Z, 2 Most Games, 3 By Manufacturer.
    int  mGameSortMode = 0;
    void gameSortCycleY();                       // Y: step the mode, persist, rebuild, banner

    // ==== Per-game Display Name view (persist.gammaos.nano.rom.show_display_names) =========
    // ON (default): each game shows its scraped / manually set Display Name (games with no such
    // name fall back to the ROM file name) and the list is ordered by that shown name, so the
    // fall-back items sort alongside the named ones. OFF: games show and are ordered by the raw
    // ROM file name. Read at startup and on the settings toggle; drives applyRomNameOverrides.
    bool mShowDisplayNames = true;
    std::string gameSortLabelCur() const;        // banner label for the current mode
    std::string systemManufacturer(const XmbSystem& s) const;  // best-effort maker for grouping

    // ==== Global search (Select on the home XMB) ==========================
    // A categorized results overlay across every XMB section (Games, Music, Photos,
    // Videos). Lazy: nothing is built until the user runs a search; the result list
    // is freed on close so an idle launcher holds no search state. Reuses the OSK for
    // the query and each section's existing open/launch path to activate a result.
    struct GSearchResult {
        int section = 0;          // 0 Games, 1 Music, 2 Photo, 3 Video, 4 IPTV; 5 Recently Played, 6 Favorites (the home view)
        std::string label;        // primary display text
        std::string sub;          // secondary text (system / artist+album / date / codec)
        int kind = 0;             // dispatch kind (PS3_ROM / PS3_RECENT / PS3_APP / PS3_MUSIC_TRACK / PS3_VIDEO_FILE / PS3_PHOTO)
        // What it opens, never a place in a list (the lists change under the view): the ROM's path and its
        // system's id, a recent's path, the media file, the stream's URL, the app's package.
        std::string sysId, payload;
    };
    bool mGSearchActive = false;
    std::string mGSearchQuery;
    std::vector<GSearchResult> mGSearchResults;
    int mGSearchSel = 0;          // selected result index (into mGSearchResults)
    int mGSearchScrollRow = 0;    // first visible visual row (results + section headers)
    float mGSearchAnim = 0.0f;    // open ease
    // Item searchhome (owner, 2026-12-10): Search opens this view full screen with the search bar
    // highlighted. While the query is empty the list is the HOME: the five games played most recently
    // (section 5, newest first) and, when there are more, a sixth "See more..." row, then the favorites
    // (section 6, alphabetical). "See more..." opens the same view's second list (mGSearchMore): every
    // recently played game, newest first; Back returns to the home on the "See more..." row. The first
    // typed character replaces the lists with the normal results (alphabetical by section); deleting the
    // query brings the home back. Either list is built once and again only when what it shows changed
    // (gsearchSync: a signature twice a second, and mGSearchStale).
    bool mGSearchOnBar = true;            // focus: the search bar (true) or the list (false)
    bool mGSearchHome = false;            // the list shows the home (empty query), not results
    bool mGSearchMore = false;            // ...and it is the "See more..." list (all recents), with mGSearchHome set
    std::string mGSearchBuiltQuery;       // the query the list was last built from
    size_t mGSearchHomeSig = 0;           // gsearchHomeSignature when the list was built
    bool mGSearchStale = false;           // a library changed under the open list: gsearchSync builds it again
    bool mGSearchCut = false;             // more matched than a section lists
    int mGSearchStreamLists = 0;          // mStreamLists when the list was built
    std::atomic<int> mStreamLists{0};     // counts the IPTV and radio lists read (their workers)
    GSearchResult mGSearchWaiting;        // the row whose launch waits (mLaunchPending), with mGSearchWaits
    bool mGSearchWaits = false;
    void gsearchStart(const GSearchResult& r);         // looks up what the row names and opens it
    void gsearchKeepWaiting(const GSearchResult& r);   // after a launch: when it waits, the row waits with it
    void gsearchStartWaiting();                        // the main loop, when it can start
    bool gsearchLaunchWaits() const { return mLaunchPending && mGSearchWaits; }
    std::string mGSearchPendingQuery;     // typed text waiting out the 200 ms debounce
    int64_t mGSearchPendingAtMs = 0;      // when that text last changed (uptimeMillis)
    int64_t mGSearchHomeBuiltMs = 0;      // when the list was last built or compared (every 500 ms)
    void gsearchBuildHome();              // fill the list with the home sections
    void gsearchMarkBuilt();              // the list is built from what there is now
    void gsearchRefresh();                // build the same list again, the highlight on what it was on
    size_t gsearchHomeSignature() const;  // the recents, the favorites and the systems, as one number
    void gsearchSync();                   // once a frame: follow the keyboard's text, refresh a stale list
    std::string gsearchCountText() const; // "12 results"
    void gsearchOpenKeyboard();           // A / a tap on the bar: the keyboard, filled with the query
    void gsearchBack();                   // Back: from the "See more..." list to the home (cursor on "See more..."), else close the view
    std::vector<int> mGSearchRows;        // visual rows, built once per build: a result index, or -(section+1) for a header
    std::vector<int> mGSearchRowOf;       // result index -> its visual row
    void gsearchRebuildRows();            // fill mGSearchRows / mGSearchRowOf from mGSearchResults
    void gsearchOpen();           // Select pressed on the home XMB: open the search view (bar highlighted)
    void gsearchBuild(const std::string& q);  // run the search, populate results
    void gsearchLibraryChanged();             // the games or a media list changed: the open list is built again
    void gsearchClose();
    void gsearchMove(int dir);    // up/down through results
    void gsearchActivate();       // launch / open the selected result
    int  gsearchVisRow(int resultIdx) const;  // visual row of a result (counts preceding headers)
    int  gsearchTotalVisRows() const;         // total visual rows (section headers + item rows)
    int  gsearchResultAtVisRow(int visRow) const;  // result index at a visual row, -1 for a header/oob
    void renderGlobalSearch();    // draw the overlay (returns nothing; caller gates on mGSearchActive)
    void gsearchTouch();          // DSi theme: tap a result row to select+activate, tap Back to cancel
    bool gsearchTouchScroll(int dir);   // DSi results scrolled one row, the selection kept in view

    // VIDEO (R4) - the HW decoder instance for the player. Lazily created in
    // openVideoPlayer, fully torn down in closeVideoPlayer/videoTick so an idle launcher
    // holds no video resources.
    NanoVideo* mVideoTest = nullptr;
    // Decoders being torn down asynchronously (releaseAsync): the worker join + the
    // blocking OMX stop run entirely off the render thread, and vidReapDying frees each
    // wrapper once its background teardown completes. A LIST (not a single pointer): the
    // render thread must never block waiting on an in-flight teardown, so it can never
    // synchronously release a previous one to make room - it just queues another and
    // reaps them as they finish. Drains to empty when idle (no leak).
    std::vector<NanoVideo*> mVidDying;
    void vidAsyncFree(NanoVideo* v);   // hand v to async teardown + queue it for reaping
    void vidReapDying();               // free any queued decoder whose async teardown is done
    // Single HW video decoder: a new title's codec must not be created until the previous
    // title's codec has fully released it, or the create wedges (second-video-hangs-on-switch).
    // mVidPrevCodecFreed is true when no video-codec teardown is pending (mVidDying drained);
    // false on vidAsyncFree, back to mVidDying.empty() in vidReapDying (render thread). The open
    // WORKER is not spawned until it is true: vidBeginOpen DEFERS the spawn (mVidOpenDeferred)
    // and videoTick spawns it once the decoder is free. Nothing blocks the render thread.
    std::atomic<bool> mVidPrevCodecFreed{true};
    // The same for whoever is next, player, wallpaper, preview or theme video: nor is a poster's decoder, the
    // picker's preview or the wallpaper still open (each is closed by its own tick once something else is wanted).
    bool vidDecoderFree() const {
        return mVidPrevCodecFreed.load(std::memory_order_acquire) && !mVidPreviewDec && !mVidThumbDec
            && !mWpVideoTop;
    }
    bool mVidOpenDeferred = false;     // open worker held until the prev codec frees the HW decoder
    void vidSpawnOpenWorker();         // spawn the blocking open worker (vidOpenTitle/StreamRun)
    // scan worker
    std::mutex mPhotoScanMutex;
    std::vector<PhotoItem> mPhotoScanResults;
    uint64_t mPhotoScanGone = 0;           // mMediaGone.count() when their scan began
    std::atomic<bool> mPhotoScanReady{false};
    std::atomic<bool> mPhotoScanRunning{false};
    std::atomic<bool> mPhotoScanPending{false};   // scan again: storage was not mounted yet, or folders changed during one
    std::atomic<int64_t> mPhotoScanRetryAt{0};    // uptime ms before which a scan that found nothing is not repeated
    bool photoStorageReady() const;
    void photoRefresh();
    // persistence + lazy load
    bool loadPhotoConfig();
    static std::string photoLibraryText(const PhotoLibrary& lib);
    bool savePhotoConfig();               // asks the writer thread, a failure is told later; false: not asked
    void photoLibraryChanged();           // mPhotos changed: drops what is kept by index into it
    void photoEnsureLoaded();
    void photoOnCatFocus();
    // scan
    void photoScanAsync();
    void photoScanThreadFunc(const std::vector<std::string>& folders, const std::vector<PhotoItem>& cacheVec,
                             bool forceReprobe, uint64_t gone);
    void photoDrainScanResults();
    // image decode (AImageDecoder scaled-on-decode; NanoMenuPhotos.cpp)
    static bool photoProbeDims(const std::string& path, int* w, int* h, int64_t* sz);
    GLuint photoDecodeTex(const std::string& path, int maxDim, int* outW, int* outH);
    // An MP3's ID3v2 APIC cover as pixels, for the art worker: GL belongs to the render thread.
    static bool musicEmbeddedArtPixels(const std::string& mp3path, int maxDim,
                                       int* outW, int* outH, std::vector<uint8_t>* out);
    // folder import (Media Folders; mFolderPickTarget = 2)
    void photoOpenFolders();
    void buildPhotoFoldersScreen(Ps3Level& out);
    void photoFolderSelect(const std::string& path);
    void photoRemoveFolder(int idx);
    // column content + grouping
    void buildPhotoColumnItems(std::vector<Ps3Item>& out);
    void photoCycleGroup();               // SQUARE in the Photo column -> next Group Content mode
    void photoSetGroup(int mode);         // option-menu Group Content submenu -> a specific mode
    struct PhotoGroup { std::string name; std::vector<int> idx; };
    std::vector<PhotoGroup> photoGroups() const;   // groups per the current mode
    static std::string fmtPhotoDate(const std::string& iso);   // "YYYY-MM-DD HH:MM" -> "D/M/YYYY H:MM"
    static std::string fmtFileSize(int64_t b);
    // thumbnail grid (screenKind PHOTO_GRID)
    std::vector<int> mPhotoGridList;      // photo indices in the open album/grid
    int  mPhotoGridCursor = 0;
    int  mPhotoGridTop = 0;               // top visible row (scroll, kept in sync with the pixel scroll)
    float mPhotoGridScrollY = 0.0f;       // smooth pixel scroll (finger-driven; source of truth for the render)
    std::string mPhotoGridTitle;
    float mPhotoGridAnim = 0.0f;          // open fade-in
    float mPhotoGridFocusStart = -1.0f;   // focus grow tween start
    int  mPhotoGridCursorPrev = -1;
    int  mPhotoGridFromPl = -1;           // playlist index if opened from a playlist, else -1
    std::map<int, GLuint> mPhotoThumbCache;   // photo idx -> thumbnail texture
    void openPhotoGrid(const std::vector<int>& list, const std::string& title, int fromPl);
    void closePhotoGrid();
    void photoGridNav(int dx, int dy);
    void photoGridSelect();
    void renderPhotoGrid();
    GLuint photoThumb(int photoIdx);      // thumbnail (maxDim ~256) from memory or the disk cache, else 0
    void photoLoadThumbs(const std::vector<int>& need);   // the visible ones not loaded yet; decodes on the worker
    void photoThumbEvict(const std::vector<int>& list, int first, int last);   // bound the thumb cache around these places
    void photoFreeThumbs();               // drop the whole thumb cache (on grid close)
    // Group-folder cover: a centre-square thumbnail of the group's first photo,
    // drawn as the column icon (like the Music album art / the web photo folders).
    std::map<int, GLuint> mPhotoCoverCache;   // photo idx -> 160px square cover
    GLuint photoGroupCover(int photoIdx);
    void photoFreeCovers();
    // Draw a folder-shaped column icon (silver folder + tab) with an optional cover
    // photo / album art inset in the body, matching the web XMB photo folders. Shared
    // by the Photo group folders and the Music album folders.
    void drawFolderIcon(float ix, float iy, float dsz, float alpha, GLuint coverTex);

    // full-screen viewer
    bool  mPvActive = false;
    std::vector<int> mPvList;             // photo indices being viewed
    int   mPvIdx = 0;
    int   mPvRot = 0;                     // 0 / 90 / 180 / 270
    float mPvZoom = 1.0f;
    float mPvPanX = 0.0f, mPvPanY = 0.0f;
    float mPvEnterT = 0.0f, mPvEnterRaw = 0.0f;   // enter/exit fade from black (~0.4s)
    float mPvHintUntil = 0.0f;
    std::string mPvEffect;               // "Normal" / "Slide" / "Fade" (Change Effect)
    // photo-to-photo transition (Slide/Fade)
    bool  mPvTrans = false; int mPvTransFrom = -1; float mPvTransStart = 0.0f;
    int   mPvTransDir = 1; std::string mPvTransEffect;
    // interactive touch swipe: the photo tracks the finger horizontally, then either
    // completes to the neighbour or springs back on release (mobile-gallery feel).
    bool  mPvDragActive = false;          // finger currently dragging the photo
    float mPvDragDx = 0.0f;               // live horizontal offset (logical px)
    bool  mPvDragSettle = false;          // releasing: easing dx toward the target
    float mPvDragFrom = 0.0f, mPvDragTo = 0.0f, mPvDragSettleStart = 0.0f;
    int   mPvDragCommitDir = 0;           // step to apply when a commit settle finishes
    bool  mPvPanning = false;             // single-finger pan in progress (while zoomed)
    void  pvGoTo(int newIdx);             // jump to a photo with no Slide/Fade transition
    // decoded viewer textures (current +/- neighbours), keyed by photo idx
    std::map<int, GLuint> mPvTexCache;
    std::map<int, int> mPvTexW, mPvTexH;  // decoded texture dims
    GLuint pvTex(int photoIdx, int* w, int* h);
    void pvPrefetch();
    void pvFreeTextures();
    // Async display-size decode worker: the multi-MP decode runs OFF the render
    // thread (worker produces CPU RGBA); pvDrainDecodes uploads to GL on the render
    // thread each frame. Keeps slideshow/navigation at a locked 60fps and pre-decodes
    // direction-ahead neighbours so each advance is instant. (issue: viewer 60fps)
    struct PvDecReq { int idx; std::string path; int maxDim; uint64_t gen;
                      std::string thumbFile; };   // set: a thumbnail, saved there
    struct PvDecRes { int idx; int w; int h; uint64_t gen; std::vector<uint8_t> px; bool thumb; };   // w 0: failed
    std::thread mPvDecThread;
    std::mutex mPvDecMutex;
    std::condition_variable mPvDecCv;
    std::deque<PvDecReq> mPvDecQueue;
    std::vector<PvDecRes> mPvDecDone;
    std::set<int> mPvDecInFlight;
    std::set<int> mPhotoThumbWait;           // the same for thumbnails
    std::atomic<bool> mPvDecStop{false};
    std::atomic<bool> mPvDecStarted{false};
    std::atomic<int>  mPvFocusIdx{0};        // photo idx the worker decodes first
    std::atomic<uint64_t> mPvDecGen{0};      // bumped on open/free to drop stale results
    int mPvMaxDim = 1920;
    static const int kPvTexCap = 5;          // current +/- 2 uploaded display textures
    void pvDecodeThreadFunc();
    void pvRequestDecode(int photoIdx);
    void pvDrainDecodes();
    void pvDropDecodes();
    void pvStartDecodeWorker();
    void pvStopDecodeWorker();               // stop + join (called from ~NanoMenu)
    void openPhotoViewer(const std::vector<int>& list, int idx);
    void closePhotoViewer();
    void pvStep(int d);
    void pvShow3D();
    // slideshow
    bool  mPvSlideshow = false, mPvPaused = false, mPvRepeat = false;
    float mPvSlideNext = 0.0f, mPvSlideMs = 4000.0f;
    int   mPvSlideStyle = 0;
    std::string mPvSlideSpeed;            // "Slow" / "Normal" / "Fast"
    // info / display mode
    bool  mPvInfo = false;
    std::string mPvDispModeName;          // "Zoom" / "Normal"
    float mPvDispModeUntil = 0.0f;
    // Set as Wallpaper / Trimming range selector
    bool  mPvWpMode = false, mPvTrimMode = false;
    float mPvWpZoom = 1.0f;
    void  pvWallpaperConfirm();
    void  pvShowDeleteConfirm();
    // transient full-screen message (Delete / 2D-3D / wallpaper-set), music-style
    std::string mPvMsg; float mPvMsgStart = -1.0f; float mPvMsgDur = 0.0f;
    void  pvShowMsg(const std::string& text, float durMs);
    // control panel (TRIANGLE) - mirrors the Music MP_CP look
    bool  mPvPanel = false;
    bool  mPvPanelTouch = false;   // panel opened by a screen tap -> enlarge icons for touch
    int   mPvCpSel = 0, mPvCpSelPrev = -1;
    float mPvCpAnimStart = -1.0f, mPvCpFocusStart = -1.0f;
    bool  mPvCpClosing = false; float mPvCpCloseStart = -1.0f;
    float mPvCpPressStart = -1.0f; int mPvCpPressSel = -1;
    // control submenu (Change Effect / Slideshow Speed / Slideshow Style)
    bool  mPvCpSub = false; std::string mPvCpSubKind; std::vector<std::string> mPvCpSubOpts; int mPvCpSubSel = 0;
    void renderPhotoViewer();
    void openPvPanel(bool byTouch = false);
    float pvPanelUi();   // pvUiScale, enlarged when the panel was opened by touch
    void closePvPanel();
    void pvPanelMove(int dx, int dy);
    void pvPanelActivate();
    void pvPanelBack();
    void drawPvPanel(float closeT);
    void drawPvInfo();
    void drawPvDispModePill();
    void drawPvWallpaperSel();
    // photoviewer icons (lazy, /data override + /system/etc fallback)
    std::map<int, GLuint> mPvIconCache;
    std::map<int, float>  mPvIconAR;
    GLuint pvIcon(int n);
    float  pvIconAR(int n);
    // photo playlists
    void buildPhotoPlaylistsScreen(Ps3Level& out);
    void buildPhotoPlaylistGridList(int plIdx, std::vector<int>& out, std::string& title);
    void photoCreatePlaylist(const std::string& name);
    bool photoAddToPlaylist(int plIdx, const std::string& file);   // false: not saved
    void photoRemoveFromPlaylist(int plIdx, const std::string& file);   // drop a photo from a playlist + save
    void photoMoveInPlaylist(int plIdx, const std::string& file, int dir); // reorder a photo within a playlist (dir -1/+1) + save
    void photoDeletePlaylist(int plIdx);   // erase a photo playlist (JSON-only) + save + rebuild
    // add-to-playlist chooser (viewer + grid)
    bool  mPvPlChooserActive = false;
    std::vector<std::string> mPvPlChooserOpts;   // "New Playlist..." + existing names
    int   mPvPlChooserSel = 0;
    std::string mPvPlChooserFile;                // photo file being added
    float mPvPlChooserAnim = 0.0f;
    void pvOpenAddChooser(const std::string& file);
    void pvPlChooserMove(int dir);
    void pvPlChooserSelect();
    void pvPlChooserCancel();
    void drawPvPlChooser();
    void pvSlideshowStart(const std::vector<int>& list, int idx, int style);
    void photoTick();                     // per-frame: viewer enter fade + slideshow + timers
    // Multi-select (Delete Multiple) checkbox screen (web photoMulti):
    // checkbox + thumbnail + name + date rows, Select All / Clear All / OK buttons.
    bool mPhotoMultiActive = false;
    int  mPhotoMultiMode = 0;             // 0 = delete, 1 = copy
    std::vector<int> mPhotoMultiItems;    // photo indices in the open album/grid
    int  mPhotoMultiSel = 0;
    int  mPhotoMultiBtn = -1;             // -1 list, 0 Select All, 1 Clear All, 2 OK
    std::set<int> mPhotoMultiChecked;     // checked row indices
    void photoMultiOpen(int mode);
    void photoMultiMove(int d);           // up/down (list or button column)
    void photoMultiLR(int d);             // left = list, right = the side buttons
    void photoMultiActivate();            // X
    void photoMultiClose();
    void renderPhotoMulti();
    void drawPhotoMsg();                  // shared transient-message render (viewer/grid/multi)

    std::vector<Ps3Item>& ps3CurItems();   // current visible item list (top or submenu)
    int& ps3CurSel();
    // True when the row drills into a deeper submenu list (the same predicate that
    // draws the right-edge ">" chevron). A directional drill (XMB RIGHT, DSi DOWN/
    // RIGHT) only fires for these rows; a leaf (toggle / action like Reboot) stays
    // X/A-only so a drifting stick or temperamental d-pad diagonal cannot confirm it.
    bool ps3ItemOpensSubmenu(const Ps3Item& it) const;
    bool ps3FocusOpensSubmenu();           // the current selection opens a submenu
    void renderPs3Xmb();
    void drawPs3Clock(float fadeMul);   // U-frame + analog face + DD/M H:MM

    // --- PSP Go slide clock (NanoMenuPS3Clock.cpp) --------------------------
    void  drawPspClock(float dtMs);            // per-frame orchestrator (advance + all passes)
    void  renderPspClockSecondary();           // reveal-driven PSP clock on the secondary (bottom) panel
    void  advanceBottomTrail(float dtMs);      // advance the bottom clock's own comet trail (every frame)
    void  bottomClockCacheSnapshot(int w, int h); // snapshot the composited secondary for the 30fps cap
    void  bottomClockCacheBlit();              // re-present the cached secondary frame (30fps skip frame)
    // True while the bottom clock's glow is actively overwriting the shared mGlassBlurTex each frame,
    // so every primary frost consumer (submenu backdrop, dialogs, System Update) must re-capture the
    // wave rather than reuse a stale cache (else the clock's halo bleeds into the frost = flicker).
    bool  frostBufferSharedWithClock() const;

    // --- bottom-screen Control Center (NanoControlCenter.cpp) -----------------
    // Live dashboard on the bottom panel while a single-screen (non-dual-stack) app runs on top.
    bool  controlCenterActive();           // switch (read live) + overlay + app-launched + single-screen + dual-screen gate
    void  renderControlCenterFrame();      // EGL: set up + present the CC on the secondary panel
    void  ccHideForIme();                  // hide the CC secondary layer so the pinned bottom-panel IME shows
    void  hideControlCenterLayer();        // hide the CC secondary layer on teardown
    void  renderControlCenterUI();         // all-immediate dashboard (fallback if the static cache fails)
    void  renderCcPass(int pass);          // shared body; draws the STATIC and/or DYNAMIC layers by mask
    void  renderCcStatic();                // bake pass: frame-invariant layers only
    void  renderCcDynamic();               // per-frame pass: live layers only, over the composited cache
    void  pollControlCenterStats();        // refresh live sysfs stats (throttled)
    void  ccPollTouch();                   // read the BOTTOM digitizer + dispatch (called in the park loop)
    void  ccTouchFrame();                  // decode one touch frame -> tap / wake
    void  ccOnTap(float px, float py);     // hit-test tiles -> toggle actions
    int   ccSliderAt(float px, float py);  // which left-card slider is under a press (-1 = none)
    void  ccApplySlider(int i, float py);  // set a grabbed slider's value from the touch Y (grab + drag)
    void  ccUpdateSleep();                 // graceful bottom-screen dim-to-off / wake ramp (per frame)
    void  ccBeginSleep();                  // start the graceful dim-to-off (Sleep tile tap AND 30s idle auto-sleep)
    void  ccRestoreBacklightIfSlept();     // on CC teardown, restore the bottom backlight if it was slept/dimming
    void  ccSendVolume(int v);             // issue the media_session --set (forks a shell); debounced by callers
    void  ccSetDisplayVolMap(int bot, int top);  // write the per-display volume map (Settings.Global); debounced by callers
    // CC touch + interactive state (render-thread only; no mutex).
    int   mCcRawX = 0, mCcRawY = 0;        // last bottom-digitizer raw coords (0..640 x 0..480)
    float mCcRawMaxX = 0.0f, mCcRawMaxY = 0.0f; // bottom digitizer ABS range (EVIOCGABS, read once; 0 = not yet read)
    bool  mCcTouchDownRaw = false;         // BTN_TOUCH state
    bool  mCcTouchWas = false;             // previous-frame down (edge detect)
    float mCcDownX = -1.0f, mCcDownY = -1.0f;  // press position (tap detection)
    int   mCcHeldSlider = -1;              // slider grabbed by the current touch (-1 = none), for drag
    int   mCcVolLastSet = -1;              // last volume value actually pushed via media_session --set
    int64_t mCcVolLastSetMs = 0;           // when it was pushed (debounce the fork during a drag)
    int   mCcMapLastBot = -1, mCcMapLastTop = -1;  // last per-display volume map values written (debounce)
    int64_t mCcMapLastSetMs = 0;           // when the per-display volume map was last written (debounce the fork)
    bool  mCcSleeping = false;             // bottom screen slept (backlight1 ramping / at 0)
    int   mCcSleepFromBri = 128;           // backlight1 value to restore on wake
    float mCcSleepRamp = 1.0f;             // 1 = full brightness, 0 = off (eased)
    int   mCcSleepDir = 0;                 // -1 dimming to off, +1 ramping back up, 0 idle
    int64_t mCcLastTouchMs = 0;            // monotonic ms of the last bottom-touch activity (idle auto-sleep)
    bool  mCcActiveSeeded = false;         // false until the CC-active edge seeds mCcLastTouchMs (re-arms per activation)
    int64_t mCcWakeTapMs = 0;              // "Double Tap" wake: monotonic ms of the first arming tap while slept (0 = none)
    float mCcFadeIn = 1.0f;                // 0 = full black, 1 = fully revealed; reset to 0 each time the CC comes up
    // CC paging: page 0 = the dashboard, page 1 = the app-launcher grid. mCcPage is the target; mCcPageOffset
    // eases toward it (0 = dashboard, 1 = app grid) for the horizontal slide. mCcPassXoff is the device-px
    // horizontal translation the render adds to X() so a pass can be drawn shifted for the transition.
    int   mCcPage = 0;
    float mCcPageOffset = 0.0f;
    float mCcPassXoff = 0.0f;
    int   mCcAppScroll = 0;                // first app row shown in the grid (vertical scroll)
    const char* mCcNotice = nullptr;       // why the app tapped there did not start (English), shown until
    int64_t mCcNoticeUntilMs = 0;          // this time
    void   renderCcApps(bool st, bool dy); // the app-launcher grid page (icons + labels)
    static bool ccHasAppsPage();          // page 1 is the app grid; without it the screen options
    void   renderCcSettings();             // the screen-options page (double-tap wake, idle timeout)
    void   ccOnSettingsTap(float px, float py);  // options-page hit-test (design space) -> toggle the prop
    void   renderCcPageDots();             // pagination dots (dashboard <-> apps <-> options) at the CC bottom edge
    void   ccEnsureAppList();              // (re)load the installed-app list + apps_generation gate
    // Full-colour PNG -> GL texture (real APK icons). listed: an icon the platform's own app list names
    // (mipmaps for the small places it is drawn in, and no picture larger than an icon).
    GLuint loadColorIconTexAbs(const char* absPath, bool listed = false);
    // An app's own icon, loaded once per package; 0 for none (the caller draws its placeholder).
    // everyFrame: the caller draws each frame, so a file that did not load is not opened each time.
    GLuint appIconTex(const std::string& pkg, bool everyFrame = false);
    int    ccAppAt(float px, float py);    // app-grid hit-test (design space) -> app index or -1
    void   ccLaunchBottomApp(const std::string& pkg);  // launch on the bottom panel (or dual-stack branch)
    // The app replacing the top one (a dual-stack app, or one after a dual-stack app); display < 0: the default.
    void   ccReplaceTopApp(const std::string& cur, const std::string& pkg, int display);
    std::atomic<bool> mCcTopStart{false};  // such an app is being made ready: no other is taken meanwhile
    void   ccPollBottomAppExit();          // watch the launched bottom app; clear + return to CC on exit
    void   ccEndBottomApp(bool stopApp);   // tear down bottom-app state (force-stop optional), restore drop_input
    void   ccCloseBottomApp();             // the CC has ended: close the app opened from it, unless it is the main app now
    void   ccSwitchedOffTick();            // overlay up: the switch went off, so close the app opened from the CC
    bool   ccDrainBottomTouch();           // drain the BOTTOM digitizer; true if a touch-DOWN occurred this poll
    void   ccTouchResync();                // the CC's bottom-digitizer contacts as the device holds them now
    bool   ccPollTopTapDown();             // drain the TOP digitizer (gt9xx-1); true if a touch-DOWN occurred
    // Controller-focus pin: point sys.gammaos.nano.focus.display at the panel that should own the gamepad.
    // The Control Center itself never takes focus (it is touch-only); the pin is the top panel whenever the
    // CC is up with no bottom app, the bottom panel while a bottom app runs, and cleared (-1) when the CC is
    // not active. The framework (RootWindowContainer) honours the pin only if that display has a focused app.
    void   ccSetFocusDisplay(int disp);
    int    mCcFocusDisplay = -1;           // last value written to sys.gammaos.nano.focus.display
    // Focus RING: a ~1s glowing edge pulse on the screen that just took the controller (SF/app mode
    // only). Stamped in ccSetFocusDisplay on a real focus change; driven by uptimeMillis() so it is
    // independent of which park branch renders (mFrameDt is not refreshed on the bottom-app branch).
    int     mCcRingDisp    = -1;           // display id whose ring is pulsing (-1 none; 0 bottom / 2 top)
    int64_t mCcRingStartMs = 0;            // uptimeMillis() the pulse began
    bool    mTopRingShown  = false;        // the top overlay layer was t.show()n for a ring pulse
    bool    ccRingActive();                // a pulse is running (< ~1s since the stamp)
    float   ccRingT();                     // pulse progress 0..1
    void    drawFocusRing(float t01);      // draw the glowing edge frame (transparent centre) at progress t01
    void    renderTopFocusRing();          // present a ring frame on the TOP overlay surface (mSurface)
    void    renderBottomFocusRing();       // present a ring frame on the BOTTOM secondary surface
    void    hideTopFocusRing();            // hide the top overlay layer after a top-ring pulse (guarded)
    // A bottom-screen app launched from the app grid. While set: the CC is hidden (the app owns the bottom
    // panel) and a watcher polls for its exit to re-show the CC. Written only by the render thread.
    std::string mCcBottomApp;              // launched bottom-app package ("" = none, CC visible)
    std::atomic<bool> mCcBottomAppGone{false};  // exit watcher -> render thread: the bottom app exited
    std::atomic<int>  mCcBottomGoneStreak{0};   // consecutive "gone" polls (debounce transient backgrounding)
    std::atomic<uint32_t> mCcBottomGen{0};      // bumped on every launch/teardown; a poll result from a stale
                                                // generation is dropped (no cross-relaunch streak corruption)
    std::atomic<bool> mCcBottomPollBusy{false}; // an exit-watcher poll thread is in flight (serialize polls)
    int64_t mCcBottomWatchMs = 0;          // last exit-watcher poll (throttle)
    // KEY_ALL_APPLICATIONS force-show: a hardware button toggles the Control Center visible on the bottom
    // panel over ANY running app, including a dual-stack app (which controlCenterActive() normally excludes)
    // or a grid-launched bottom app (which normally hides the CC). Toggled by ccPollAllAppsKey() draining the
    // gamepad key device in the park loop; folded into controlCenterActive() and the bottom-app park branch.
    bool   mCcForceVisible = false;        // KEY_ALL_APPLICATIONS override: keep the CC shown over an app
    bool   ccPollAllAppsKey();             // drain the key device; true on a KEY_ALL_APPLICATIONS down-edge
    // CC static-layer cache: the frame-invariant dashboard (background, card bodies, headers, slider
    // TRACKS, speaker/sun icons, clock face + ticks, gauge TRACK rings, fixed labels, and every tile
    // icon/label/background) is baked once into mCcStaticTex, then composited as one full-panel quad each
    // frame; only the live elements redraw over it. Rebuilt only when the signature changes (tile 0/1/2
    // states, date, panel size). Lives on the SECONDARY EGL context; freed in hideControlCenterLayer.
    struct CcStaticSig {
        int   w = -1, h = -1;         // panel size -> layout scale (resize forces a rebuild)
        uint8_t tile[8] = {0};        // per-tile ccActState() 0/1/2 (bg + icon colour + shape + perf label)
        int   wday = -1, mday = -1;   // clock date "MON 20"
        int   locale = -1;            // the UI language (the labels are baked translated)
        uint32_t fontNews = 0;        // letters that came since: a label waited for them
        bool operator==(const CcStaticSig& o) const {
            if (w != o.w || h != o.h || wday != o.wday || mday != o.mday || locale != o.locale ||
                fontNews != o.fontNews) return false;
            for (int i = 0; i < 8; i++) if (tile[i] != o.tile[i]) return false;
            return true;
        }
    };
    CcStaticSig ccStaticSignature() const; // capture the current static-state signature
    CcStaticSig mCcStaticSig;              // signature the current mCcStaticTex was baked with
    bool   mCcStaticValid = false;         // a valid bake exists for mCcStaticSig
    GLuint mCcStaticTex = 0;               // RGBA8 cache, mWidth x mHeight (0 = not created)
    GLuint mCcStaticFbo = 0;               // FBO wrapping mCcStaticTex (0 = not created)
    void   ccEnsureStaticCache();          // (re)bake the static layers when the signature changes
    void   ccFreeStaticCache();            // delete the FBO + texture (teardown / GPU failure)
    void  pspClockPollInput();
    void  pspClockTouchDrag();                 // the clock follows a dragging finger (dismiss: pspClockTouchZones' swipe)
    void  pspClockTouchZones();                // end of frame: the clock's block + swipe up over everything                 // reads the F12 gate prop into mPspClockEnabled
    void  pspClockPollTilt(bool active);       // accel -> smoothed mPspTilt* parallax (gyro peek)
    float pspClockTextFade() const;            // smoothed XMB-text alpha multiplier (5.4)
    float pspClockChromeFade() const;          // whole-canvas backstop opacity (5.5, window 0.58..0.72)
    bool  pspClockBlowCat(int i, float& bx, float& by, float& brot) const;  // category icon blow-away (5.5)
    bool  pspClockBlowItem(int i, float& xShift, float& yLift, float& rot) const; // item icon blow-away (5.5)
  private:
    void  pspClockBackdropBlur(float amt);     // 5.10 (stage 1): the dimmed surround (no blur)
    void  pspClockLens(float cr);              // 5.9 glass refraction disc (stage 2)
    void  pspClockFace(float reveal);          // clock face (stage 3/4)
    void  pspClockPark();                      // the clock is off the screen: nothing of it runs on
    void  pspClockDrop();                      // its overlay went down, or became the launcher, under it
    void  pspClockDateText();                  // clock date readout (TEXT; kept full-res under Half Resolution: Clock)
    // Soft Gaussian glow for the clock chrome (numerals/ticks/hands/hub): render the
    // shapes white into mPspChromeGlowFbo, blur with blurGlassChain, composite additively
    // in the glow colour. drawShapes is a caller-supplied lambda that draws the shapes
    // (in whatever colour/alpha it is handed); downLevels/gaussIters set the halo width.
    void  pspClockChromeGlowPass(const std::function<void(float,float,float,float)>& drawShapes,
                                 int downLevels, int gaussIters,
                                 float gr, float gg, float gb, float alpha,
                                 int cacheSlot = -1, bool cacheable = false);
    void  pspClockSnapshotGlow(int slot);      // copy mGlassBlurTex into the persistent glow cache
    void  pspClockEntrance(float sc, float ox, float oy, float reveal, float angOff, float alphaMul); // 5.11
    void  pspClockEntranceIcons(float sc, float ox, float oy, float reveal, float alphaMul, uint32_t seed);
    void  pspClockAmbientGlyphs(float dtMs);   // 5.7
    void  pspClockGlow(float& r, float& g, float& b) const;  // current glow colour 0..1
    void  pspClockBakeGlyphs();                // rasterize numeral outlines -> alpha textures
    void  pspClockSampleGlow();                // dominant wallpaper colour -> mPspGlow (5.9.4)
    // --- live-app capture (#5) ---
    bool  pspClockLiveAppEnabled() const;      // master gate (persist prop, default OFF)
    bool  pspClockLiveBackdropOn() const;      // Clock Live Backdrop toggle: ON=live app, OFF=dark
    bool  pspClockUseAppSource() const;        // lens should sample the captured app, not the wave
    void  pspClockSampleAppDim();              // app mean brightness -> mPspAppDim
    void  pspClockAppCaptureTick();            // render-thread: start/stop worker + upload latest frame
    static void pspClockCaptureWorker();       // detached bg worker; touches ONLY file-static state
    // Continuous virtual-display mirror (live 60fps, zero-copy) - the preferred live-app
    // backdrop source; supersedes the captureDisplay worker. All render-thread, no mutex.
    bool  pspClockMirrorStart();               // stand up the mirror; false on failure (-> worker)
    void  pspClockMirrorStop();                // tear down + un-flag the overlay layer
    void  pspClockMirrorTick(bool want);       // lifecycle + per-frame newest-buffer pump
    void  pspClockMirrorImportAndBlit(const sp<GraphicBuffer>& buf); // zero-copy import + V-flip
  public:
    // Signal the detached capture worker to stop and (optionally) wait a bounded
    // time for it to exit its loop. Safe to call from teardown; join-free (the worker
    // is detached). Static because it only touches file-static worker state.
    static void pspClockStopCaptureWorker(int drainMs);
  private:
  public:
    // Content-info hover background + description (web HOVER_BG/CINFO_DESC): dwell on a
    // mapped item ("Photo Gallery" is the only one reachable in nano) fades a full-frame
    // bg image + firmware title/description in over the wave, under the chrome.
    // fanFile non-empty => draw a scraped ROM fanart background (no description)
    // instead of the Photo Gallery cinfo bg; the two are mutually exclusive.
    void drawPs3CinfoBg(const char* focusLabel, const std::string& fanFile = std::string());
    GLuint mCinfoTex = 0;            // lazily-loaded cinfo background texture
    bool   mCinfoTexTried = false;   // load attempted (don't retry on failure)
    int    mCinfoTexW = 0, mCinfoTexH = 0;
    float  mCinfoAlpha = 0.0f;       // current visible alpha (0 .. 0.85)
    std::string mCinfoFocusKey;      // currently focused mapped item name (or empty)
    float  mCinfoDwellStart = -1.0f; // mEffectTime when focus moved to the mapped item
    // The texture actually on screen last frame, so a focus move to an item with NO
    // cinfo (a game without fanart) fades OUT whatever was shown instead of cross-
    // showing the Photo Gallery bg. Not owned (aliases mFanartTex / mCinfoTex).
    GLuint mCinfoShownTex = 0;
    int    mCinfoShownW = 0, mCinfoShownH = 0;
    // Scraped ROM fanart hover background (Phase 4): one texture at a time, reloaded
    // when the focused ROM changes, freed on fade-out / leaving Game / occlusion.
    GLuint mFanartTex = 0;
    int    mFanartTexW = 0, mFanartTexH = 0;
    std::string mFanartPath;         // path currently loaded into mFanartTex
    float mFanartPanStart = -1.0f;   // mEffectTime the focused fanart began its slow Ken-Burns pan (-1 = disarmed)
    // Set each frame by drawPs3CinfoBg to the shown scraped ROM fanart texture (0 when
    // none). The option side panel reads it to decide NOT to draw its wave frost - it
    // lets the fanart show through the gradient scrim instead (user: don't blur games
    // with a background).
    GLuint mFanartFrostTex = 0;
    void ps3XmbLeft();
    void ps3XmbRight();
    void ps3XmbUp();
    void ps3XmbDown();
    void ps3XmbBumperSkip(int dir);
    void ps3XmbSelect();
    void ps3XmbBack();
    nanobackgames::Act backToGamesAct() const;   // what Back does at the top level shown now (CU-BACK-GAMES)
    bool backToGames();                          // does it; false: not at a top level of the home, or no Game
    // Time Zone 3D-globe selector (NanoMenuPS3Globe.cpp). Shared 1:1 web tzglobe
    // screen used by BOTH the XMB Date and Time -> Time Zone view (mPs3TzActive)
    // and the first-run setup wizard timezone step.
    void openTimezoneGlobe();              // open the XMB Time Zone view
    void closeTimezoneGlobe(bool apply);   // close it (apply = set persist.sys.timezone)
    void cancelFullScreenPickers();        // Time Zone and System Language, if open: as Back leaves them
    void tzGlobeNav(int dir);              // move the zone selection + re-aim the globe
    void renderTimezoneGlobe();            // full-screen globe + zone-list chrome (both flows)
    float ps3TzFadeAlpha();                // 0..1 XMB->globe cross-fade (360ms smoothstep)
    void beginTzGlobeFade();               // (re)start the cross-fade + aim the globe at mTzSelected
    // System Language picker (NanoMenuPS3Menu.cpp). Settings -> System Settings ->
    // System Language opens the SAME fullscreen language list as the first-run
    // setup wizard, with live locale preview as the cursor moves and
    // persist.sys.locale applied on confirm. mPs3LangActive gates the XMB view.
    void openLanguagePicker();             // open from the System Language item
    void closeLanguagePicker(bool apply);  // close (apply = persist + keep the locale)
    void followSystemLanguage();           // changed elsewhere while the overlay was hidden (overlayShow)
    void langPickerNav(int dir);           // move the highlighted language (clamped)
    void renderLanguagePicker();           // XMB entry: live preview + the shared list
    void renderLanguageList(const char* title, float alpha);  // shared chrome (wizard + XMB)
    // Glass icon pipeline (NanoMenuPS3Icons.cpp).
    void initGlassIcons();                 // compile program, load amb/env textures
    GLuint nmapForIcon(int iconIndex);     // load+cache nmap_NNN.png
    GLuint iconTexForIcon(int iconIndex);  // load+cache xmb_icon_NNN.png colour tex (DSi flat cards)
    GLuint uiIconTexForIcon(int iconIndex);// framework UI icon (idx>=kUiIconBase): mono silhouette as a plain tex (else 0)
    GLuint bevelForIconIdx(int iconIdx);   // bevel normal from a console icon's alpha
    GLuint bevelFromRGBA(const uint8_t* px, int w, int h);   // bevel normal from any silhouette buffer
    static bool bevelPixels(const uint8_t* px, int w, int h, int panelW, int panelH, iconlater::Pixels* out);
    GLuint iconTexColour(const char* file, int cap);         // xmb_icon_NNN.png as a white silhouette
    // Icon textures filled later (NanoIconLater.h), while the menu is built ahead or for a press.
    iconlater::Later mIconLater;
    bool mIconsLater = false;               // the icons asked for now are for a worker
    int mIconsNow = 0;                      // drawn before their pixels were there: made or waited for
    bool iconTexMake(iconlater::Make make, GLuint* first, GLuint* second = nullptr);
    void iconLaterFill(const iconlater::Made& made);
    void iconLaterUpload(int ms);
    void iconTexNow(GLuint tex);
    void iconTexDelete(GLuint tex);         // glDeleteTextures, for an icon that may still be on its way
    // Favourites loveheart icon, rasterised procedurally from the implicit heart curve (no PNG
    // asset needed): a white-on-alpha silhouette uploaded as the flat colour tex (DSi/Minima tint
    // it red) and beveled into a normal map for the XMB glass relight. Lazily built + cached.
    GLuint mHeartIconTex = 0, mHeartNmapTex = 0;
    void   ensureHeartIcon();               // build mHeartIconTex + mHeartNmapTex once
    // Wi-Fi signal icons for 0..4 bars (the Quick Menu's network row), rasterised the same way.
    GLuint mWifiIconTex[5] = {}, mWifiNmapTex[5] = {};
    void   ensureWifiIcons();
    GLuint gpGlassNmap(bool round, float wpx, float hpx);    // cached bevel nmap for a gamepad-tester button shape
    // Resolve a system iconRef (builtin:/retroarch:/core:/file:) to a (colour
    // tex, glass bevel nmap) pair, cached by ref string. See NanoMenuPS3Icons.cpp.
    void resolveSystemIcon(const std::string& ref, GLuint* outTex, GLuint* outNmap);
    // Decode a RetroArch icon (by name, no .png) to a mono-white RGBA buffer.
    // Resolves the dev override then the bundled set. Used by the grid picker.
    bool decodeRetroIconRGBA(const std::string& name, std::vector<uint8_t>* outPx, int* w, int* h);
    // A user's own icon, a PNG or JPEG, in its colours and reduced to an icon's size; and saved as a PNG.
    static bool decodeUserIcon(const std::string& path, std::vector<uint8_t>* outPx, int* w, int* h);
    static bool writeUserIcon(const std::string& path, const std::vector<uint8_t>& px, int w, int h);
    GLuint loadPs3NmapTex(const char* file);             // RGBA normal-map loader
    // Draw an icon with the glass shader (device px coords, like drawIconTex).
    // Refraction samples the live wave (ps3bg work texture) behind the icon.
    void drawGlassIcon(GLuint nmapTex, float x, float y, float w, float h,
                       float cr, float cg, float cb, float alpha, float rot = 0.0f);

    // Background scan thread — scans ROM paths off the render thread
    struct BgScanResult {
        std::vector<std::string> roms;
        std::vector<std::string> displayNames;
        std::vector<std::string> activePaths;
        std::string activePath;
        bool valid;              // true if scan found at least one path
        uint32_t scanInputsGen = 0;  // the system's scanInputsGen when the scan read it
        std::string id;              // the system scanned (a delete or reorder moves systems)
        bool wholeList = false;      // the games are ScummVM's own list, read whole (syncScummvmList)
        PlatformArtMap platformArt;  // the pictures of a platform system's games (platformArtFind)
    };
    std::mutex mBgScanMutex;
    std::vector<BgScanResult> mBgScanResults; // one per system, guarded by mutex
    std::atomic<bool> mBgScanResultReady;     // set by thread, cleared by render loop
    std::atomic<bool> mBgScanThreadRunning;   // true while thread is active
    bool mBgScanAgain = false;                // a rescan was asked for while one was running
    SetupScan mSetupScan;                     // the scan under the setup wizard's last pages
    LibraryRead mLibraryRead;                 // whether "no games" can be said yet (NanoLibraryRead.h)
    int64_t mBgScanLastMs = 0;                // when the last scan's results were taken (elapsedRealtime), 0 = none yet
    // The thread entry point, on copies of the systems and of each one's platformGamesFor.
    void bgScanThreadFunc(std::vector<XmbSystem> systems, const std::vector<PlatformGames>& platform,
                          const std::function<bool()>& quit);

    // Settings column. Pinned as the leftmost XMB column at sentinel index -2.
    // Order: -2 Settings | -1 Recently Played | 0..N-1 Systems.
    // The vertical list shows mSettingsItems instead of ROMs when
    // mXmbSystemIndex == -2 (see isOnSettingsColumn()).
    std::vector<SettingsItem> mSettingsItems;
    int mSettingsSelectedIndex;  // cursor inside the settings vertical list

    // Wi-Fi sub-screen state
    std::vector<WifiNetEntry> mWifiEntries;
    NanoRelaxed<int> mWifiEntrySelected;   // a fresh list, from a worker, clamps it
    int mWifiScrollTop;
    int64_t mWifiLastScanMs;
    std::atomic<int> mWifiScanInProgress;   // the running scan's number, 0 = none
    std::atomic<int> mWifiToggling{0};      // the radio switch under way, 0 = none
    std::atomic<int> mWifiSwitches{0};      // switches begun so far, for the net poll
    bool mWifiListDirty;            // bg thread produced a fresh list; render should re-read
    std::mutex mWifiListMutex;
    NanoStatusText mWifiStatus;
    // Pending new-network add: when the user picks an unsaved SSID we pop
    // the OSK password prompt, and stash the SSID+security here so the
    // callback can finish the `cmd wifi connect-network` invocation.
    std::string mWifiPendingSsid;
    int mWifiPendingSecurity;
    // ---- Wi-Fi manage dialog (saved-network Connect / Change Password / Forget) ----
    // Opened when the user activates a SAVED row in the Wi-Fi list. Themed for both
    // XMB (dark PS3 panel) and DSi (glossy DS card); controller + touch driven.
    enum WifiManageAction { WMA_CONNECT = 0, WMA_DISCONNECT, WMA_CHANGE_PW, WMA_FORGET };
    bool mWifiManageActive = false;
    int  mWifiManageSel = 0;
    int  mWifiManageNetId = -1;          // saved network id being managed
    std::string mWifiManageSsid;
    int  mWifiManageSecurity = 0;        // 0=open,1=wep,2=wpa2,3=wpa3,4=owe
    bool mWifiManageConnected = false;
    std::vector<int> mWifiManageActions; // WifiManageAction values, in display order
    // Auto re-prompt after a wrong-password failure: wifiAttemptApply (input thread) sets these
    // from the attempt's outcome and the input loop pops the password OSK.
    std::atomic<bool> mWifiRepromptPending{false};
    std::string mWifiRepromptSsid;
    int  mWifiRepromptSecurity = 2;
    // The latest connect attempt (see wifiAttemptBegin). The strings and the failure are guarded by
    // mWifiAttemptMutex; the state and the generation are atomics.
    std::atomic<int> mWifiAttemptState{WAS_IDLE};
    std::atomic<int> mWifiAttemptGen{0};
    std::atomic<bool> mWifiAttemptFresh{false};   // a final outcome the input thread has not applied yet
    std::atomic<int64_t> mWifiAttemptStartMs{0};
    std::mutex mWifiJoinMutex;   // an attempt's look at the generation and its join are one step
    std::mutex mWifiAttemptMutex;
    std::string mWifiAttemptSsid;
    int  mWifiAttemptSecurity = 0;
    bool mWifiAttemptWizard = false;
    bool mWifiAttemptForgotten = false;
    nanowifi::Fail mWifiAttemptFail = nanowifi::Fail::None;
    int  mPs3WizSavedNetId = -1;   // the Save page reconnects this saved network (Connect), not a new key
    // Internet Connection Test (Network Settings dialog): an async thread runs the
    // connectivity checks and publishes progressive result text here; renderPs3Dialog
    // copies it into the dialog body each frame while mPs3NetTestLive is set.
    bool mPs3NetTestLive = false;        // the open dialog is the live connection test
    std::atomic<bool> mPs3NetTestActive{false};
    std::atomic<int> mPs3NetTestRun{0};  // the running test's number, 0 = none
    std::string mPs3NetTestBody;
    std::mutex mPs3NetTestMutex;

    // ---- Internet Connection Settings wizard (NanoMenuPS3Menu.cpp) -------------
    // 1:1 port of the web NETCONF wireless flow with a real cmd-wifi backend:
    // intro -> method -> connection -> WLAN scan/AP list -> security/key (OSK) ->
    // IP/DNS/MTU/proxy (Custom) -> review -> save (connect) -> test. Rendered
    // with the same chrome as the fullscreen dialogs + a horizontal slide.
    bool   mPs3WizActive = false;
    int    mPs3WizExit = 0;               // on close: +1 completed/forward, -1 cancelled/back (for the setup step)
    bool   mSetupNetWizSeen = false;      // setup-wizard tracking of the network step's wizard
    int    mPs3WizId = 0;                 // current screen (WizScreen enum, file-local)
    std::vector<int> mPs3WizStack;        // back stack of screen ids
    int    mPs3WizSel = 0;                // chooser/list selection
    int    mPs3WizScroll = 0;             // scan-list scroll top
    float  mPs3WizAnim = 0.0f;            // open fade 0..1
    float  mPs3WizSlide = 0.0f;           // body slide offset (virtual px), eases to 0
    int    mPs3WizSlideDir = 1;           // +1 forward (enter from right), -1 back
    float  mPs3WizSlideStart = 0.0f;      // mEffectTime at the start of the slide
    float  mPs3WizScreenStart = 0.0f;     // mEffectTime when the current screen opened
    int    mPs3WizBootDeferred = 0;   // the scan / connect / test screen (id) waiting for sys.boot_completed
    void   wizStartNetWork(int id);
    bool   wizNeedWifi(bool scan);    // turns Wi-Fi on when it is off (true), then scans if SCAN
    bool   mPs3WizScanTurnedOn = false;   // the scan page's scan had to turn Wi-Fi on
    int    mPs3WizTextField = 0;          // which value the open OSK is editing (WizField)
    std::string mPs3WizFieldError;        // inline validation message under the current text field (red)
    // Collected values (mirror web wizState.values):
    std::string mPs3WizSsid;              // chosen SSID
    std::string mPs3WizApName;            // the scan list's network under the cursor, and its row
    int    mPs3WizApRow = -1;
    void   wizApFollow();                 // a new scan result: the cursor stays on that network
    int    mPs3WizSecTok = 0;             // cmd-wifi security token: 0 open,1 wep,2 wpa2,3 wpa3,4 owe
    std::string mPs3WizSecLabel;          // display security label
    std::string mPs3WizKey;               // WEP/WPA passphrase
    bool   mPs3WizChangePwOnly = false;   // saved-net "Change Password": key -> WS_SAVE (skip IP/advanced walk)
    std::string mPs3WizMethod, mPs3WizConn, mPs3WizWlanMode;
    std::string mPs3WizIpMode, mPs3WizDnsMode, mPs3WizMtuMode, mPs3WizProxyMode;
    std::string mPs3WizIpAddr, mPs3WizSubnet, mPs3WizRouter, mPs3WizPdns, mPs3WizSdns;
    std::string mPs3WizMtu, mPs3WizProxyAddr, mPs3WizProxyPort;
    std::string mPs3WizOpmode, mPs3WizSpeedDuplex;          // wired op-mode + speed/duplex
    std::string mPs3WizEapUser, mPs3WizEapPass;             // EAP authentication
    int mPs3WizPendingTextField = -1;   // text-field OSK to open from the render loop
                                        // (deferred so chained text fields don't open
                                        // a new OSK from inside the old OSK's callback)
    // Wizard lifecycle + render (NanoMenuPS3Menu.cpp).
    void startNetWizard();
    // Network: Internet Browser / Internet Search (open the user's browser, see launchUrl).
    void openInternetBrowser();
    void openInternetSearch();
    void openGoToUrl();                  // OSK prefilled https:// -> launch the typed URL
    bool tryOpenSearchEngineChooser();   // X/Triangle: Internet Search -> engine chooser, Internet Browser -> Go to URL
    void launchUrl(const std::string& url);
    // The VIEW hand-off for browser activity comp opening url, written to the launch intent file
    // (launchUrl's and the overlay's URL launches); false when the file could not be written.
    static bool writeUrlIntent(const std::string& comp, const std::string& url);
    void startDateTimeWizard(int mode);   // 0 = Set via Internet, 1 = Set Manually (reuses net-wizard UI)
    void wizEnter(int id, int dir);       // push/go to a screen
    void wizConfirm();                    // X / Enter
    // The Internet Connection wizard's Save page shows how the connect really ended
    // (PHASE: 0 connecting, 1 connected / saved, 2 failed), not "Save completed" at once.
    struct WizSavePage { int phase = 1; std::string body; bool ok = true; nanowifi::Fail fail = nanowifi::Fail::None; };
    WizSavePage wizSavePage();
    bool wizSavePending();                // on the Save page and the connect has not ended yet
    void wizSaveRetry(nanowifi::Fail fail);   // OK on a failed Save page
    void wizBack();                       // O / Back
    void wizNav(int dir, bool horizontal);// Up/Down/Left/Right
    void wizOpenTextField(int field);     // open the OSK for a value field
    std::string validateWizField(int field, const std::string& val);  // "" = ok, else error message
    void wizRescan();                     // X: re-scan APs on the scan-list screen
    int  wizNextScreen(int id, int sel);  // forward-nav table (commits the choice)
    void renderNetWizard();
    // What its three painters show the same (NanoMenuPS3Menu.cpp).
    void wizChooser(std::string& body, std::string& name, std::vector<std::pair<std::string, std::string>>& opts);
    std::vector<std::pair<std::string, std::string>> wizPairs();
    std::string wizFieldValue(bool mask, float fs, float room, float* w);
    float wizKeyboardTop(TouchRect* button);
    // DSi-theme painter for the WiFi/Bluetooth setup wizard: renderNetWizard() runs the
    // shared state machine then delegates the DRAW to this when mNdsTheme, so the wizard
    // matches the DSi System Menu (scanline field, banner header, glossy list buttons,
    // Back/OK bar) instead of the XMB chrome. Panel rect = the bottom DS touch screen.
    void renderNdsNetWizardBody(float rx, float ry, float rw, float rh);
    void ndsWizTouch();                   // DSi wizard bottom-panel touch: tap rows / Yes-No / Back-OK-Search bar
    void renderMinimaNetWizardBody(float rx, float ry, float rw, float rh);   // Minima-styled Wi-Fi/BT wizard

    // Bluetooth sub-screen state
    std::vector<BtDevEntry> mBtEntries;
    NanoRelaxed<int> mBtEntrySelected;   // a fresh list, from a worker, clamps it
    int mBtScrollTop;
    int64_t mBtLastScanMs;
    std::atomic<int> mBtScanInProgress;        // the running one's number, 0 = none
    std::atomic<int> mBtDiscoveryInProgress;
    bool mBtListDirty;
    std::mutex mBtListMutex;
    NanoStatusText mBtStatus;

    // Accessory Settings Bluetooth wizard (PS3 UI). Reuses the net-wizard
    // screen machinery (WS_BT_* screens, renderNetWizard, wizConfirm/Nav/Back)
    // but drives the real gammaos-net bt backend on background threads.
    int  mBtWizMode = 0;                      // 0 Manage, 1 BD Remote, 2 Audio Device
    std::vector<BtDevEntry> mBtWizBonded;     // bonded devices for the Manage chooser
    std::vector<BtDevEntry> mBtWizScan;       // discovered devices for the Register list
    std::mutex mBtWizMutex;                   // guards mBtWizBonded / mBtWizScan
    std::atomic<bool> mBtWizBusy{false};      // a bg scan/pair/connect/disconnect/unpair is running
    std::atomic<bool> mBtWizOpOk{false};      // result of the last bg op (for the done screen)
    std::string mBtWizSelAddr, mBtWizSelName; // selected bonded device (opts / info)
    int  mBtWizSelCod = 0;                    // its class-of-device
    bool mBtWizSelConnected = false;          // its live connection state
    int  mBtWizAdInput = 0, mBtWizAdOutput = 0, mBtWizAdMic = 2;  // audio device choices
    std::string mBtWizPin;                    // user PIN entered for outbound classic pairing
    int  mBtWizInVariant = -1;                // inbound pairing variant (0 = classic PIN)
    std::string mBtWizInPasskey;              // inbound passkey to display for confirmation
    std::atomic<bool> mBtWizRadioOn{true};    // cached real radio state (dumpsys enabled:)
    std::atomic<int>  mBtWizToggling{0};      // the radio switch that is settling, 0 = none
    std::atomic<bool> mBtWizRefreshing{false}, mBtWizRefreshAgain{false};   // btWizRefreshBondedAsync
    std::atomic<int>  mBtWizJob{0};           // the job mBtWizBusy and mBtWizOpOk are about
    int  btWizJobBegin();
    void btWizJobEnd(int job, bool ok);
    bool btWizReadBonded(const std::string& addr);   // blocks; whether addr is paired
    std::atomic<int>  mBtWizBondedGen{0};     // bumped each time mBtWizBonded is replaced
    float mBtWizManageRefreshT = -999.0f;     // last live-refresh time while sitting on Manage
    void btWizToggleRadioAsync(bool on);      // enable/disable the radio + settle + refresh

    void startBtWizard(int mode);             // mode 0 Manage, 1 BD Remote, 2 Audio Device
    void btWizRefreshBondedAsync();           // gammaos-net bt list-bonded -> mBtWizBonded
    void btWizScanAsync();                    // gammaos-net bt scan -> mBtWizScan
    void btWizPairAsync(const std::string& addr, const std::string& pin);
    void btWizConnectAsync(const std::string& addr);
    void btWizDisconnectAsync(const std::string& addr);
    void btWizUnpairAsync(const std::string& addr);
    void btWizStartReceive();                 // discoverable + open inbound bridge
    void btWizStopReceive();                  // stop discoverable + close inbound bridge
    void btWizInboundAcceptAsync(const std::string& addr, int variant);  // confirm + await bond

    // OSK password mode: when active, keystrokes append to mOskQuery, but
    // the HUD renders masked chars. On Enter, mOskPasswordCallback fires
    // with the raw string and the overlay closes. Reusing mOskActive so the
    // existing render path still handles dismissal + keyboard grid.
    bool mOskPasswordMode;
    bool mOskPlaintext = false;
    std::string mOskPasswordPrompt;
    std::function<void(const std::string&)> mOskPasswordCallback;
    // Numeric field auto-formatting: 0 = free text, 1 = date (YYYY/MM/DD),
    // 2 = time (HH:MM). For 1/2 the OSK accepts digits only and inserts the
    // separators automatically as the user types (real-IME field behaviour).
    int mOskFieldFmt = 0;

    // Hierarchical settings tree
    std::vector<SettingNode> mSettingsNodes;
    std::vector<int> mSettingsNavStack;
    std::vector<int> mSettingsTreeVisible;
    int mSettingsTreeSelected;
    int mSettingsTreeScrollTop;
    int mSettingsEditNodeIdx;
    std::unordered_map<int, std::string> mSettingsUnlisted;   // a list row's value that is none of its choices
    nanoconfirm::Confirm mSettingsConfirm;   // an action that erases (Factory Reset) asks first, on No
    mutable std::mutex mSettingsValueMutex;
    // The rows saved from the tree, each with its place in the order of saves (under that mutex).
    std::unordered_map<int, unsigned> mSettingsValueWritten;
    unsigned mSettingsValueWrites = 0;
    std::unordered_map<int, std::string> mSettingsValueCache;
    size_t mSettingsBuiltNodes = 0;    // the builder's nodes; External Controllers' made rows follow them
    int mSettingsExtPadsListSel = 0;   // the cursor in External Controllers when Player Number opened
    std::string mSettingsNotice;       // External Controllers' one-line answer (no banner in this tree)
    int64_t mSettingsNoticeUntilMs = 0;

    // Icon rendering
    void initIconTextures();
    GLuint makeIconTexture(int i, int iconCap);
    void ps3LoadCatIcons();          // (re)load the 7 category icon textures + their glass normal maps
    void ps3LoadCatIcon(int i);      // one of them, if it is not loaded yet
    void drawIcon(int iconIdx, float x, float y, float size,
                  float r, float g, float b, float a);
    // Draw an arbitrary GL texture handle (PS3 category icons live outside
    // mIconTextures[]). Supports a non-square w/h. (NanoMenuPS3Menu.cpp)
    void drawIconTex(GLuint tex, float x, float y, float w, float h,
                     float r, float g, float b, float a, float rot = 0.0f, bool flipV = false,
                     float sharpUpW = 0.0f, float sharpUpH = 0.0f,
                     float uMaxU = 1.0f, float uMaxV = 1.0f, bool flipH = false);
    // Like drawIconTex but through the ES-DE FX program, applying the element's ES-DE brightness
    // (0 = none) and saturation (1 = none) to the sampled texture. Used only for ES-DE covers /
    // backdrops that set a non-default value; falls back to drawIconTex if the FX program is absent.
    void drawIconTexFx(GLuint tex, float x, float y, float w, float h,
                       float r, float g, float b, float a, float rot,
                       float saturation, float brightness, float cornerRadius = 0.0f,
                       const float* gradEnd = nullptr, bool gradHoriz = true,
                       bool flipH = false, bool flipV = false);
    // Each uploaded when it is first read (initShaders), like a plain array of names otherwise.
    startupwork::LateHandles<GLuint, 21> mIconTextures; // 0-14=systems, 15=history, 16=generic game cartridge, 17=setting, 18=app-grid, 19=4-square grid (Applications), 20=push-pin (Pinned Apps)

    // On-screen keyboard. mOskActive + mOskQuery are the keep-stable members
    // external code reads/writes directly; all new runtime state is in mOsk.
    bool mOskActive;           // OSK is visible and receiving input
    bool  mOskGlassValid = false;  // OSK frosted-panel blur cached (avoid per-frame full-FB resolve)
    float mOskGlassT = 0.0f;       // mEffectTime of the last OSK panel capture
    std::string mOskQuery;     // current typed buffer (committed text)
    NanoOskState mOsk;         // page/shift/focus/caret/popup/candidates/IME state
    // OSK clipboard paste (Y). nano is native (bootanim) and can't call ClipboardManager,
    // so oskPaste() asks the SystemServer clipboard bridge via sys.gammaos.nano.clip_req and
    // oskTick() picks up the reply (clip_ready + /data/system/nano_clipboard.txt) and inserts
    // it - non-blocking so the render/input thread never stalls.
    bool    mOskPastePending = false;  // a paste request is in flight
    long    mOskPasteNonce = 0;        // request id echoed back by the bridge in clip_ready
    int64_t mOskPasteReqMs = 0;        // when the request was sent (for timeout)
    // Touchscreen OSK input. The digitizer is read straight from the same evdev
    // stream (ABS_MT_POSITION_X/Y + BTN_TOUCH); each touchscreen's range is read as it is
    // first seen (touchPanel). Raw -> panel-normalized -> logical is corrected per device by
    // the osk_touch_swap/flipx/flipy props (DRM-rotated panels need them; SF and
    // upright panels use the defaults). Works on both DRM and SF back-ends.
    nanotouch::TouchRange mTouchRange;      // of the panel the gesture is on, or was last (touchPanelsMirror)
    int   mTouchRawX = -1, mTouchRawY = -1; // last raw ABS_MT position (slot 0)
    int   mTouchDevRot = -1;                 // digitizer mounting, quarter turns (-1 = not read yet)
    bool  mTouchDown = false, mTouchWasDown = false;
    // Mouse/keyboard support for the nano UI. The cursor is accumulated from EV_REL in
    // logical-pixel space and drawn on top each frame; a left click is routed through the
    // existing touch hit-test (touchMapRaw returns the cursor position when mTouchFromPointer).
    float   mCursorX = 0.0f, mCursorY = 0.0f;   // logical-pixel cursor position
    bool    mCursorVisible = false;             // shown while recently moved/clicked
    int64_t mLastPointerMs = 0;                 // last pointer activity (auto-hide timer)
    bool    mTouchFromPointer = false;          // current touch frame is a mouse click, not a finger
    int     mTouchInputOff = -1;                // Touch Input set to Off (Nano ignores the touchscreen); -1 = not read yet
    bool    mKbdShiftHeld = false;              // physical-keyboard shift state (for OSK typing)
    void    drawPointerCursor();                // draw the mouse cursor overlay (NanoMenuRender.cpp)
    nanokbd::Locks mKbdLocks;                   // physical-keyboard Caps Lock and Num Lock (NanoKeyboardText.h)
    // The connected keyboards' lamps, read into mKbdLocks. openedFd: a device just plugged in, and nothing is
    // read when it has no such lamp (a pad); -1: read.
    void    kbdLocksRead(int openedFd = -1);
    // Multi-touch slot tracking (Type-B), per touchscreen: the pinch-zoom and the two- and three-finger
    // taps. mTouchId/SX/SY are the contacts of the panel the gesture is on (mTouchPanelFd).
    static constexpr int kTouchSlots = 5;
    struct TouchPanel {
        bool direct = true;                 // a touchscreen; a touchpad (a pad's) drives no menu touch
        bool mt = false;                    // has slots (ABS_MT_SLOT)
        bool btn = false;                   // BTN_TOUCH
        bool ignored = false;               // down when another panel's gesture ended: ignored until it lifts
        int  slot = 0;                      // current ABS_MT_SLOT selector
        nanotouch::TouchRange range;
        int  id[kTouchSlots] = { -1, -1, -1, -1, -1 };
        int  sx[kTouchSlots] = {}, sy[kTouchSlots] = {};
        int  contacts() const { int n = 0; for (int v : id) n += v >= 0; return n; }
    };
    std::unordered_map<int, TouchPanel> mTouchPanels;   // by fd
    int   mTouchPanelFd = -1;
    TouchPanel& touchPanel(int fd);
    static nanotouch::TouchRange touchRangeOf(int fd);
    void  touchPanelsMirror();              // the gesture panel's contacts into mTouchId/SX/SY
    int   mTouchLead = 0;                   // the slot the single-finger path follows: the finger that landed first
    bool  touchLeadNext();                  // two thumbs on the keyboard: the followed one lifted, on to the other
    // A panel's contacts as the device holds them now (fd -1: every panel), run at the report ending a
    // drop or once that fd was read to EAGAIN; discarded: its events were dropped unread, so a slotless
    // panel's contact is let go.
    void  touchResync(int fd = -1, bool discarded = false);
    void  touchPanelGone(int fd);           // a removed device: its contacts are let go
    void  touchAfterChange(bool changed);
    std::vector<int> mTouchResyncFds;       // dropped events (SYN_DROPPED) or a lost queue: resync pending
    bool  multiTapAllowed();                // the two- and three-finger taps may act here
    bool  launchHeldByFinger();             // a touch launch waits for the finger to lift
    int64_t mTouchLastEvMs = 0;             // last touchscreen event (the resync watchdog)
    int   mTouchId[kTouchSlots] = { -1, -1, -1, -1, -1 };   // per-slot tracking id (-1 = no contact)
    int   mTouchSX[kTouchSlots] = {};       // per-slot raw X
    int   mTouchSY[kTouchSlots] = {};       // per-slot raw Y
    int   touchContacts() const { int n = 0; for (int v : mTouchId) n += v >= 0; return n; }
    bool  mPvPinchActive = false;           // two-finger pinch in progress (photo)
    // A gesture in which a second finger touched: no handler taps, selects or scrolls for it, from
    // the second finger down until all are up. Let go still, two fingers toggle the Quick Menu and
    // three the Applications view.
    bool  mTouchMulti = false, mTouchMultiMoved = false;
    bool  mTouchGestureLive = false, mTouchGestureOsk = false;   // a gesture under way; it began on the keyboard
    bool  mTouchPressUsed = false;          // a button acted as the gesture's finger landed: the rest does nothing
    // A press button's action waits this long after its finger lands (or until the finger lifts), so a
    // two-finger tap whose first finger lands on a button opens the Quick Menu instead.
    static constexpr int64_t kTouchPressDeferMs = 50;
    std::function<void()> mTouchPressAct;   // the press waiting to act (touchGestureAbort drops it)
    int64_t mTouchPressDueMs = 0;
    void  touchPress(std::function<void()> act);   // a press button under a landing finger
    void  touchPressTick(bool lifted);      // runs the waiting press once due, or at once when lifted
    std::string touchPressScreen() const;   // the dialog / wizard shown: a press made on another is dropped
    std::string mTouchPressScreen;          // touchPressScreen() when the waiting press was made
    int   mPointerFd = -1;                  // the mouse whose held click is mTouchDown (mTouchFromPointer)
    bool  mLaunchByTouch = false;           // a touch started the launch under way (launchHeldByFinger)
    bool  mLaunchNoted = false;             // launchStartNote saw the launch under way
    void  launchStartNote();
    // Movement that makes a press a drag: about 8 px at 640x480 (at least 10 px), in logical pixels and
    // in DS units.
    float touchSlopPx() const { return std::max(10.0f, (float)std::min(mWidth, mHeight) / 60.0f); }   // at least 10 px
    static constexpr float kNdsTouchSlopDs = 4.0f;   // 10 px on the RG DS bottom panel (2.5 px per DS unit)
    int64_t mNdsTouchMoveMs = 0;            // last DSi drag sample: a lift after a stop does not fling
    int   ndsBarHit(float dsX, float dsY, bool flash);   // the DSi bottom bar: -1 Back, +1 OK, 0 neither
    void  ndsPressFlash(float x, float y, float w, float h);   // a bottom-panel press lights up (DS units)
    void  drawNdsPressFlash();              // in the DSi secondary-panel pass
    TouchRect mNdsFlashR;
    int64_t mNdsFlashMs = 0;
    int   mTouchMultiMax = 0;               // most contacts down at once in the gesture
    int64_t mTouchMultiMs = 0;
    int   mTouchMultiId[kTouchSlots] = { -1, -1, -1, -1, -1 };   // the contact each start is for
    int   mTouchMultiX[kTouchSlots] = {}, mTouchMultiY[kTouchSlots] = {};
    bool  multiTouchFrame();                // true while the gesture is a multi-finger one
    void  touchGestureAbort();
    void  threeFingerTap();
    float mPvPinchStartDist = 0.0f, mPvPinchStartZoom = 1.0f;
    // raw -> logical px (the first: of the panel the gesture is on)
    bool  touchMapRaw(int rawX, int rawY, float& px, float& py) { return touchMapRaw(mTouchRange, rawX, rawY, px, py); }
    bool  touchMapRaw(const nanotouch::TouchRange& range, int rawX, int rawY, float& px, float& py);
    void  touchTuneLoad();                  // the calibration and the platform's mounting, once
    bool  mOskTouchTuneRead = false;
    bool  mOskTouchSwap = false, mOskTouchFlipX = false, mOskTouchFlipY = false;
    nanotouch::DigitizerMount mDigitizerMount;   // the platform's, for the DRM-direct home and a canvas of Nano's own (W40-C10)
    // Touch gesture state shared by the media players' and Minima's hit-testers. Positions are
    // in logical pixels (post swap/flip), matching touchMapRaw's output.
    bool    mXmbTouchTracking = false;   // a finger-down gesture is being followed
    bool    mXmbTouchMoved = false;      // exceeded the slop -> a drag, not a tap
    int64_t mXmbTouchDownMs = 0;         // press start (uptimeMillis)
    float   mXmbTouchDownPX = 0.0f, mXmbTouchDownPY = 0.0f;   // press position
    float   mXmbTouchLastPX = 0.0f, mXmbTouchLastPY = 0.0f;   // previous-frame position
    std::vector<SearchResult> mSearchResults;
    int mSearchSelectedIndex;
    bool mSearchActive;        // Search results being displayed

    // FreeType font rendering. The array holds the ~10 system faces (Noto Latin/CJK/emoji/Arabic +
    // the DSi DSVec/DSVecNum faces) PLUS every ES-DE theme fontPath loaded on demand (esdeFontFace).
    // A single ES-DE theme can declare many fonts (aura/canvas use 6, atari 3); the last theme's go as
    // another is loaded (esdeFreeFonts). A too-small cap silently drops a theme's fonts to the default
    // face (e.g. Atari 50 Menu's carousel losing HarryHeavy). Each slot is one pointer; the glyph-cache
    // key packs the face index into bits 41+, so 48 stays well within range.
    static const int MAX_FT_FACES = 48;
    // Only the fonts of nearly every text are open from the start (openFontFaces), whole in Nano's memory; the
    // others are mFonts', which reads what a text needs of them in the background.
    using FontBytes = std::shared_ptr<const std::vector<uint8_t>>;
    FT_Library mFtLib;
    FT_Face mFtFaces[MAX_FT_FACES];       // nullptr: mFonts'
    FontBytes mFtBytes[MAX_FT_FACES];     // the file, for as long as its face is open
    std::vector<std::pair<std::string, FontBytes>> mFontFiles;   // those open since the start, by their path: for the
                                                                 // Button Map and the boot screen, with faces of their own
    FontBytes fontFileInMemory(const std::string& path) const;   // nullptr: not one of them
    int mFtFont[MAX_FT_FACES];            // the font's number in mFonts, -1: it has its face here
    bool mFtPictures[MAX_FT_FACES] = {};  // an emoji font
    std::shared_ptr<nanofont::FontSet> mFonts;
    FT_Face fontFace(int slot) const;     // nullptr: not open now
    uint32_t mFontNews = 0;               // counted up when texts look different since letters came: baked texts
    int mFtNumFaces;
    int mFtOwnFaces = 0;   // Nano's own, first in the array; the theme's follow
    int mCjkSlot = -1;     // the CJK file's place in it, -1 = not loaded
    int mCjkLocale = -1;   // the NanoLocale its face was last chosen for (followCjkFace)
    void followCjkFace();  // the language's own letters, and the CJK file's face for it (NanoCjkFace.h)
    int mFontSize;  // render pixel size
    GLuint mGlyphAtlasTex;
    int mAtlasW, mAtlasH;
    int mAtlasCurX, mAtlasCurY, mAtlasRowH;
    // Guards against re-resetting the glyph atlas more than once per frame: the
    // atlas is recycled (cache cleared, cursor rewound) the first time it fills
    // mid-frame so glyphs keep rasterizing instead of re-reading the compressed
    // font off EROFS every frame (a sustained decompress storm -> kernel OOM).
    // render() clears this at the top of each frame.
    bool mGlyphAtlasReset = false;
    uint32_t mGlyphAtlasGen = 0;   // bumped by each recycle: glyphs looked up before it are stale
    uint32_t mGlyphGenAtFrame = 0;
    int mGlyphRecycleStreak = 0;   // frames in a row that recycled the atlas
    // The atlas starts low and grows to mAtlasMaxH (nanoglyph::startH; CU-MENU-MEMORY-4). The letters in it stay
    // where they are; mGlyphAtlasGen moves on, as their v coordinates change.
    int mAtlasMaxH = 0;
    int64_t mAtlasGrowMs = 0;   // not before this again: the GPU had no room (nanoglyph::mayGrow)
    bool growGlyphAtlas();   // false: it is as large as it may be, or the GPU has no room
    void glyphAtlasRoom();   // before a picture: grows one that is nearly full, so that it need not midway
    void resetGlyphAtlas();
    void glyphPanelPass();
    // Currently-set atlas MIN_FILTER (texture-object state). setGlyphAtlasAA()
    // flips this to GL_LINEAR_MIPMAP_NEAREST only around the home-XMB menu
    // content and back to GL_LINEAR everywhere else, skipping redundant GL sets.
    GLint mGlyphAtlasMinFilter = GL_LINEAR;
    // Keyed by (rasterPx << 32 | codepoint): one entry per glyph per display
    // size, so each is rendered crisp at its native pixel size.
    std::unordered_map<uint64_t, GlyphInfo> mGlyphCache;
    // Scale-independent text widths keyed by string (see measureText). The font size is
    // fixed at init and glyphs only get added; a letter that is not read yet has its
    // width from the fonts' index, and should it turn out otherwise all of this goes.
    // Value: {summed advance of the regular glyphs, summed advance of the colour (emoji) glyphs}, each
    // scaled at the end by its own magnification (they differ once text is over the master size).
    std::unordered_map<std::string, std::pair<float, float>> mTextWidthCache;
    // Logical UTF-8 -> visual (Arabic-shaped / bidi-reordered) strings for
    // textForDisplay. Only strings whose bytes can carry RTL or zero-width
    // codepoints land here. Cleared wholesale past a size backstop because
    // OSK typing feeds it unbounded user text. [1] is for an Arabic or Hebrew Nano.
    std::unordered_map<std::string, std::string> mBidiCache[2];

    // Text shader (per-vertex color for emoji support)
    GLuint mTextProgram;
    GLint  mTextLocPosition;
    GLint  mTextLocTexCoord;
    GLint  mTextLocColor;
    GLint  mTextLocTexture;
    GLint  mTextLocRotation = -1;
    GLint  mTextLocSharp = -1;   // uSharp uniform: crisp analytic edge AA amount
    GLint  mTextLocSharpUp = -1;   // uSharpUp: sharp-bilinear upscale source size (texels), 0=off
    // ES-DE cover FX program (brightness/saturation); 0 if it failed to link (drawIconTexFx then
    // falls back to the plain drawIconTex path).
    GLuint mEsdeFxProgram = 0;
    GLint  mEsdeFxLocPosition = -1;
    GLint  mEsdeFxLocTexCoord = -1;
    GLint  mEsdeFxLocColor = -1;
    GLint  mEsdeFxLocLocal = -1;
    GLint  mEsdeFxLocTexture = -1;
    GLint  mEsdeFxLocRotation = -1;
    GLint  mEsdeFxLocSat = -1;
    GLint  mEsdeFxLocBright = -1;
    GLint  mEsdeFxLocHalf = -1;
    GLint  mEsdeFxLocRadius = -1;
    GLint  mSceneFbo = 0;          // scene FBO captured once per XMB pass (half-res icons perf)
    GLint  mSceneVp[4] = {0,0,0,0}; // scene viewport captured once per XMB pass
    float  mTextSharp = 0.0f;    // current uSharp value (set by setGlyphAtlasAA), uploaded by drawText

    // Rounded-rect shader (OSK keys)
    GLuint mRoundProgram = 0;
    GLint  mRoundLocPosition = -1;
    GLint  mRoundLocLocal = -1;
    GLint  mRoundLocRotation = -1;
    GLint  mRoundLocHalf = -1;
    GLint  mRoundLocRadius = -1;
    GLint  mRoundLocInset = -1;
    GLint  mRoundLocColor = -1;
    // Frosted-glass shader (OSK panel) + framebuffer snapshot texture
    GLuint mGlassProgram = 0;
    GLint  mGlassLocPosition = -1;
    GLint  mGlassLocLocal = -1;
    GLint  mGlassLocTexCoord = -1;
    GLint  mGlassLocRotation = -1;
    GLint  mGlassLocHalf = -1;
    GLint  mGlassLocRadius = -1;
    GLint  mGlassLocTexture = -1;
    GLint  mGlassLocTexel = -1;
    GLint  mGlassLocTint = -1;
    GLint  mGlassLocAlpha = -1;
    GLint  mGlassLocTonemap = -1;
    GLuint mGlassTex = 0;
    int    mGlassTexW = 0, mGlassTexH = 0;
    // Dual-Kawase downsample blur for the frosted panel: render the full-res
    // capture down through box-filter passes into progressively smaller FBO
    // textures, then upsample with a tent filter in the panel pass. Every source
    // pixel contributes (unlike sparse single-pass taps), so the result is a
    // smooth aero-glass blur instead of a pixelated/ghosted one.
    GLuint mGlassDownProgram      = 0;
    GLint  mGlassDownLocPosition  = -1;
    GLint  mGlassDownLocTexCoord  = -1;
    GLint  mGlassDownLocTexture   = -1;
    GLint  mGlassDownLocHalfpixel = -1;
    GLint  mGlassDownLocOffset    = -1;
    GLuint mGlassFbo[4]      = {0, 0, 0, 0};   // 4 down levels: 1/2..1/16
    GLuint mGlassDownTex[4]  = {0, 0, 0, 0};
    int    mGlassDownW[4]    = {0, 0, 0, 0};
    int    mGlassDownH[4]    = {0, 0, 0, 0};
    // Separable Gaussian (H then V) run on the 1/8 downsample, ping-ponging
    // between two scratch buffers so we never sample and render the same texture
    // in one pass. mGlassGaussTex[1] is the final blur source.
    GLuint mGlassGaussProgram     = 0;
    GLint  mGlassGaussLocPosition = -1;
    GLint  mGlassGaussLocTexCoord = -1;
    GLint  mGlassGaussLocTexture  = -1;
    GLint  mGlassGaussLocDir      = -1;
    GLuint mGlassGaussFbo[2]      = {0, 0};
    GLuint mGlassGaussTex[2]      = {0, 0};
    int    mGlassGaussW[2]        = {0, 0};
    int    mGlassGaussH[2]        = {0, 0};
    GLuint mGlassBlurTex     = 0;   // final blurred texture sampled by the panel
    int    mGlassBlurW       = 0;
    int    mGlassBlurH       = 0;
    // PS3 XMB submenu depth-of-field cache: the capture+blur chain is expensive
    // (~26ms), so capture exactly once per submenu visit and reuse the cached
    // blur for every frame (the panel draw itself is cheap). Invalidated on
    // returning to the top level.
    bool   mPs3GlassValid      = false;
    float  mPs3GlassBlurT      = 0.0f;   // mEffectTime of last submenu wave-blur (30Hz cadence)
    float  mPs3DlgBlurT        = 0.0f;   // mEffectTime of last dialog backdrop wave-blur
    // Run the downsample + Gaussian passes on srcTex (srcW x srcH); leaves the
    // result in mGlassBlurTex. Called by captureGlass (FB snapshot) and
    // captureGlassFromWave (ps3bg::workTex, no FB capture).
    void   blurGlassChain(GLuint srcTex, int srcW, int srcH,
                          int downLevels = 3, int gaussIters = 2);
    // Blur the live PS3 wave/gradient (ps3bg::workTex) with no framebuffer
    // capture - cheap enough to sustain 60fps. Result is in LOGICAL orientation;
    // draw with drawFrostedGlass(..., waveSpace=true). False if wave not ready.
    bool   captureGlassFromWave();
    // OSK rounded-rect + frosted-glass primitives (NanoMenuRender.cpp)
    void drawRoundedRect(float x, float y, float w, float h, float radius,
                         float r, float g, float b, float a);
    void drawTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                      float r, float g, float b, float a);
    // A lightning bolt filling the box (x, y, w, h): the charging mark drawn inside the battery
    // glyph of every home theme (a colour change alone was reported as too subtle).
    void drawBolt(float x, float y, float w, float h, float r, float g, float b, float a);
    // Per-vertex-alpha triangle in logical device px, single RGB. Used to build
    // anti-aliased procedural shapes (feathered edges ramp alpha to 0). Emits into
    // the solid batch (per-vertex colour) when active; falls back to a flat solid
    // triangle at the mean alpha otherwise.
    void triAA(float x0, float y0, float a0,
               float x1, float y1, float a1,
               float x2, float y2, float a2,
               float r, float g, float b);
    // Snapshot the framebuffer region [x,y,w,h] (logical px) into mGlassTex.
    // Returns false if capture is unavailable (e.g. active DRM GL rotation).
    bool captureGlass(float x, float y, float w, float h);
    // The last captureGlass's blur in a texture of the caller's own (made or resized here), as the next
    // blur of anything overwrites it. False when the blur did not run in full.
    bool copyGlassBlur(GLuint* tex, int* w, int* h);
    void freeGlassScratch();   // release glass-blur scratch buffers (parked overlay)
    // Draw a frosted-glass panel over the captured region (call captureGlass
    // first with the same rect). tint rgb darkens; tintA = panel opacity.
    void drawFrostedGlass(float x, float y, float w, float h, float radius,
                          float tr, float tg, float tb, float tintA, float fade,
                          bool waveSpace = false, float tonemapOverride = -1.0f,
                          GLuint srcTexOverride = 0, int srcOverrideW = 0, int srcOverrideH = 0);

    // Setup wizard state
    bool mSetupWizardActive;
    SetupWizardStep mSetupStep;
    float mSetupTransitionAlpha;
    float mSetupSlideOffset;
    bool mSetupTransitioning;
    SetupWizardStep mSetupTransitionTarget;
    bool mSetupBootWaited;
    // Language selection
    int mLangSelected;
    int mLangScrollTop;
    // Welcome greeting animation (iOS-style cycling)
    int mGreetingIndex;
    float mGreetingTimer;
    float mGreetingFade;     // 0..1 current greeting opacity
    bool mGreetingFadingOut; // true = fading out, false = fading in / holding
    int mGreetingTransType;  // randomized transition style (0-5)
    // Timezone
    std::vector<TimezoneEntry> mTzEntries;
    int mTzSelected;
    int mTzScrollTop;
    // Time Zone 3D-globe selector state (shared by the setup wizard step + the
    // XMB Date and Time -> Time Zone view). mPs3TzActive gates the XMB view;
    // mTzGlobeFadeStart drives the 360ms XMB->globe cross-fade (mEffectTime when
    // the screen opened, <0 = no fade / fully shown).
    bool mPs3TzActive = false;
    float mTzGlobeFadeStart = -1.0f;
    int mTzGlobeWarmFrames = -1;  // >=0 while warming up (loading textures): hold the
                                  // globe on black until ready so the one-time texture
                                  // load spike isn't charged against the 360ms fade
    int mTzSelOnOpen = 0;         // mTzSelected when the globe opened (restore on cancel)
    // Setup's time zone step, online: the clock is set from the internet and the zone looked up from
    // the connection (mTzAutoState 0 not started, 1 looking, 2 found, 3 not found / offline). The
    // found zone (mTzAutoId, its standard offset mTzAutoOffMin) is selected as list row mTzAutoSel,
    // a row of its own when the list has none, unless the user has moved the cursor first.
    std::atomic<int> mTzAutoState{0};
    std::string mTzAutoId;
    int mTzAutoOffMin = 0;
    bool mTzAutoClockSet = false;
    int mTzAutoSel = -1;
    bool mTzAutoShown = false;
    bool mTzUserMoved = false;
    static bool setClockFromInternet();     // network time (blocking): true when the clock was set
    static int tzStandardOffset(const std::string& id);
    int tzRowFor(const std::string& id, int stdOffMin);
    void tzAutoDetectAsync();
    void tzAutoDetectTick();
    std::string tzSetupChoiceId() const;   // the zone the setup step applies
    void setupApplyTimezone(const std::string& tz);
    void applySetupClockFormats(const std::string& tz);   // US zone: MM/DD/YYYY + 12-hour
    void setSetupClockFormats(int dateIdx, int timeIdx);
    // The clock's 12- or 24-hour format everywhere Nano keeps it (NanoMenuSetupWizard.cpp).
    void applyTimeFormat(bool h12);
    // Setup's Date and Time screen: the selected row (0 Time Zone, 1 Date Format, 2 Time Format;
    // Left/Right change it, A and Start continue), whether the found zone has been applied, and whether the
    // time zone step was opened from it (it then returns there).
    int mSetupDtSel = 0;
    bool mSetupDtApplied = false;
    bool mSetupTzFromDt = false;
    bool mSetupTransitionBack = false;   // the running transition slides as going back
    GLuint mPs3TzHeaderTex = 0;   // cached xmb_icon_022 colour texture (header glyph)
    // System Language picker (Settings -> System Settings -> System Language).
    bool mPs3LangActive = false;  // gates the XMB fullscreen language picker
    int mLangSelOnOpen = 0;       // mLangSelected when the picker opened (revert on cancel)
    float mPs3LangAnim = 0.0f;    // 0->1 open transition (frosted backdrop + fade-in)
    // Setup script log tailing: the newest lines, and how many there have been (mSetupLogMutex)
    std::vector<std::string> mSetupLogLines;
    int64_t mSetupLogCount = 0;
    std::atomic<int64_t> mSetupLogLastMs{0};   // when the last one came
    // Cached word-wrapped tail of the install log (text + colour kind). Re-wrapped
    // only when the log grows or the frame width changes so the running setup
    // script never makes the Configuring screen re-wrap every frame.
    std::vector<std::pair<std::string, int>> mSetupLogRows;
    int64_t mSetupLogRowsForLines = -1;
    float mSetupLogRowsForW = -1.0f;
    int mSetupLogScrollTop;
    std::atomic<bool> mSetupScriptRunning;   // with mSetupResult: set by the log-tail thread too
    std::atomic<nanoseam::setupinstall::Result> mSetupResult{nanoseam::setupinstall::Result{}};   // Running
    // Defer startSetupScript() until the enter-transition into the installing step
    // has fully faded in AND a short grace period has passed, so setup.sh's CPU
    // spike does not stutter the animation or its final presented frame.
    bool mSetupScriptPending = false;
    int64_t mSetupScriptReadyMs = 0;   // 0 = grace not armed yet
    int64_t mSetupScriptDoneMs = 0;    // when setup.sh finished (uptime ms); the installing step auto-advances 10 s later
    std::thread mSetupLogThread;
    std::mutex mSetupLogMutex;
    std::atomic<bool> mSetupLogExitRequested;

    // Setup's microSD and BIOS steps, and Game Settings > Install Your Own BIOS Files (NanoBiosUi.cpp).
    // The BIOS dialog lists the files the emulators use (biosDialogRows), each row's other versions
    // (Alternates), everything the installer takes (All Supported Files), then installs from a
    // folder (the folder browser's entries, in the dialog) with progress and a report. In setup it is the
    // SETUP_BIOS page; from Game Settings it is a modal over the menu (mBiosDlgActive).
    enum BiosDlgMode { BIOS_LIST = 0, BIOS_ALTS, BIOS_PICK, BIOS_PROGRESS, BIOS_REPORT, BIOS_ALL };
    struct BiosLine {
        std::string text; int style = 0; int row = -1; float indent = 0.0f;
        bool link = false;                  // the row's Alternates link at its right
        int linkFrom = -1, linkTo = -1;     // bytes of text that are the All Supported Files link
    };
    bool mBiosDlgActive = false;            // the Game Settings modal is up
    bool mBiosDlgSetup = false;             // the dialog is setup's page
    int  mBiosDlgMode = BIOS_LIST;
    std::vector<BiosDialogRow> mBiosRows;
    std::vector<BiosLine> mBiosLines;       // the page, wrapped
    std::vector<int> mBiosRowFirst, mBiosRowLast;   // a row's (list) or entry's (picker) lines
    float mBiosLinesFs = -1.0f, mBiosLinesW = -1.0f;
    int   mBiosLinesMode = -1;
    bool  mBiosLinesDirty = true;
    int   mBiosScroll = 0;                  // first line shown
    int   mBiosVisible = 1;                 // lines that fit (last frame)
    int   mBiosSel = 0;                     // list: a row, or rows + button; picker: an entry
    int   mBiosAltRow = -1;                 // the row the Alternates page shows
    int   mBiosLinkFirst = -1, mBiosLinkLast = -1;   // the lines of the All Supported Files sentence
    Ps3Level mBiosPick;                     // setup's folder list (buildFolderBrowser)
    std::string mBiosPickWhere;             // the folder it lists, as shown above it (folderShownPath)
    BiosInstallProgress mBiosReport;        // the finished install
    int64_t mBiosProgStartMs = 0;           // the progress page opened (uptime ms)
    bool    mBiosWaitEarlier = false;       // the progress page waits for a re-install to end
    bool    mBiosCancelAsked = false;       // Cancel pressed on the progress page
    void biosDlgCancel();
    void biosDrawButtons(float x, float w, float btnCy, float fs, const float* pal, float a);
    void biosBuildPick(const std::string& path);
    bool biosDlgRepick(int dir);            // the focus off the page: a row (or the link) in view
    bool biosWorkerBusy() const { return mBios && mBios->running.load(); }   // launches wait, overlay ones too
    bool biosDlgShown() const { return mBiosDlgActive || (mBiosDlgSetup && mSetupWizardActive && mSetupStep == SETUP_BIOS); }
    void biosDialogOpen(bool setup);
    void biosDialogClose();
    void biosFolderChosen(const std::string& path);   // the picker's Select This Folder
    void biosDlgTick();
    void biosDlgNav(int dir);               // Up / Down
    void biosDlgHoriz(int dir);             // Left / Right
    void biosDlgPage(int dir);              // L1 / R1
    void biosDlgSelect();
    void biosDlgBack();
    bool biosDlgKey(uint16_t code);         // the buttons the dialog takes (not the d-pad); true = taken
    bool biosDlgScroll(int dir);
    void biosDlgActivate(int focus);        // a row, a button or a picker entry (key or tap)
    void biosDlgSetMode(int mode);
    void biosDlgEnsureVisible();
    void biosBuildLines(float fs, float maxW);
    void biosDrawPage(float x, float y, float w, float h, float fs, float btnCy, const float* pal, float a);
    void renderBiosDialog();                // the modal, over any theme
    void renderSetupBios();
    // SETUP_SDCARD / SETUP_SDMOVE.
    bool mSetupSdEsde = false, mSetupSdEmu = false;   // the two options (Off unless turned on, ES-DE On
                                                      // when the card has an ES-DE folder)
    bool mSetupSdHasEsde = false;           // the card has an ES-DE folder
    bool mSetupSdHasEmu = false;            // the card has emulator_config (emulator files On)
    int  mSetupSdSel = 0;                   // 0 ES-DE, 1 emulator files (A and Start continue)
    int  mSetupMovePhase = 0;               // 0 ES-DE, 1 its job, 2 emulators, 3 their job, 4 done
    int64_t mSetupMoveDoneMs = 0;
    bool mSetupMoveCancel = false;          // B: what is left of the moves is not done (setupSdMoveCancel)
    int64_t mSetupMoveCancelMs = 0;         // when (elapsed ms)
    void renderSetupSdCard();
    void renderSetupSdMove();
    // The setup pages' footer (NanoBiosUi.cpp): one or two button hints on the footer line, in
    // the slots the other setup pages use, each a touch zone pressing its button. Glyph 0 is
    // Confirm (A), 1 Cancel (B), 2 Start, drawn by ps3DlgHintG (Button Prompts theme, OK/Cancel
    // swap). S, offX and offY are the page's PS3 dialog frame (XC(vx) = S * XCF(vx) + offX).
    struct SetupFooterHint { int glyph; const char* label; };
    void drawSetupFooter(std::initializer_list<SetupFooterHint> hints, float S, float offX, float offY,
                         float alpha);
    void setupSdCardSelect();
    void setupSdMoveTick();
    void setupSdMoveCancel();
    // The setup page has slid and faded in: the pages with options take no press before it, so a
    // second press meant for the page before cannot skip or change a choice unseen.
    bool setupPageSettled() const { return !mSetupTransitioning && mSetupTransitionAlpha >= 1.0f; }
    // The moves without questions (setup): only what has files, card copies kept, internal ones deleted.
    bool mSdMoveAuto = false;
    bool mSdMoveAdopt = false;   // a card adopted at the home screen (emuSdTick): auto, but said in banners
    // Setup: a move's internal copies being deleted on a worker that never touches this object;
    // the handle's destructor (with NanoMenu's) tells it to stop, what is left stays in the backup.
    struct SdAutoDelState { std::atomic<bool> cancel{false}, done{false}; };
    struct SdAutoDelHandle {
        std::shared_ptr<SdAutoDelState> st;
        ~SdAutoDelHandle() { if (st) st->cancel.store(true); }
    };
    SdAutoDelHandle mSdAutoDel;
    bool sdAutoDeleting() const { return mSdAutoDel.st && !mSdAutoDel.st->done.load(); }
    std::string mSdMoveAutoNote;            // what the moves said, for the setup page
    void sdMoveNotice(const std::string& msg);   // a banner, or (setup) a line for its page
    bool esdeMoveAuto();                    // true when a move job started
    // Keep ES-DE on the microSD card whatever happens to the moves (NanoSdMove.cpp, NanoSdAdopt.h).
    void esdeUseCard(const std::string& esdeDir);   // the card's ES-DE folder as the store, as it is
    void esdeSdWant(const std::string& card);       // setup's choice: that card ("" none)
    void esdeSetupAfterMove();                      // setup: the card's folder when its move failed
    bool esdeSdTick();                              // the home: the choice done once it can be
    void esdeHomeMoveEnd(bool cancelled);           // the home: its move did not go through
    bool mEsdeSdRetry = false;      // the ES-DE move esdeSdTick started
    int mEsdeSdLockFd = -1;         // held while esdeSdTick adopts and while a move of ES-DE runs (one Nano process does)
    int64_t mEsdeSdCheckMs = 0;
    bool emuMoveAuto();
    static void emuSyncAskStop();   // a settings sync that runs ends after the file it is at
    // Emulator files kept on the card (NanoSdMove.cpp, NanoEmuSync.cpp).
    bool emuSdMode();
    int emuSettingsSync(const std::string& card, const std::string& onlyPkg, bool launching, bool appWins,
                        bool adopt = false);
    std::string emuSdSlotCard();
    void emuSettingsSyncAsync(const std::string& card, bool appWins = false, bool adopt = false);
    void emuSettingsSyncLaunch(const std::string& pkg, bool beside = false);
    // An app opened on a screen of its own: prepared as every launch is, then started. Worker threads only.
    void startAppOnScreen(const std::string& stopPkg, const std::string& pkg, int display,
                          const std::function<bool()>& wanted = nullptr);
    const char* appStartHeld(const std::string& pkg);   // why it must not start now; nullptr: it may
    // Such starts still being made ready: the watch for an app that has gone (panelAppTick,
    // ccPollBottomAppExit) begins once they have run.
    std::atomic<int> mScreenStarts{0};
    void emuSdTick();
    void emuSdAdoptBegin(const std::string& card, bool appWins);
    void emuSdForeignDialog();
    void emuSdForeignChoice(int sel);
    void emuSdAdoptDone(bool ok);
    // A card being adopted: launches wait while its settings sync or its move runs (files moving
    // under the emulators), or while it waits to move (not when other work holds it up, nor under an app
    // or game: the move then waits for the home, which can be hours).
    bool emuSdAdopting() const;
    std::atomic<int> mEmuSyncRunning{0};
    std::atomic<bool> mEmuSyncDone{false};   // a sync ended: the home looks without waiting
    std::atomic<bool> mEmuSdAdoptSynced{false};   // the adoption's sync ran (repointed what names an old card)
    std::atomic<int64_t> mLaunchHandOffMs{0};   // a game being handed off: no move or sync starts under it
    std::string mEmuSdAdoptCard;   // the card mEmuSdAdoptPending is for
    bool mEmuSdAsking = false;     // the card question is up
    bool mEmuMoveBusy = false;     // emuMoveStart found another move or a sync running (tried again)
    bool mEmuMoveRefused = false;  // emuMoveStart would not move (no card, a folder not the emulator's)
    int mEmuMoveLockFd = -1;       // a move of emulator files holds it (kEmuMoveLock) until it ends
    std::atomic<int> mEmuSyncRestored{0};   // files the syncs brought into apps (setup's page)
    std::string mEmuSdCard;   // the card this Nano looked at ("" none yet, or out)
    std::string mEmuSdKey;    // that card by its id and serial (emusync::cardKey): another one has the same path
    int64_t mEmuSdCheckMs = 0, mEmuSdSyncMs = 0;
    bool mEmuSdAdoptPending = false;
    bool mEmuSdAppWins = false;   // the card being adopted takes this device's files
    bool mEmuSdRecheck = false;   // emulators not yet pointed at the adopted card are looked for again
    bool mSdMoveQuiet = false;    // that check's notices only go to the log
    bool mSdMoveQuietJob = false; // the move it started: its notices too
    bool mEmuSdAdoptStalled = false;   // the adoption waits on a scrape, a BIOS install or setup
    std::string mEmuSdAdoptingId;      // the card the adoption's move is for, by its key (kEmuSdCardProp once done)
    int mEmuSdLockFd = -1;
    // What waits while emulator files move (NanoMoveGate.h; NanoSdMove.cpp). An overlay launch waits
    // only for a move that touches it, a game for any; after a game's move (or for the card to
    // mount) it is queued and starts by itself once nothing holds it.
    std::vector<std::string> mEmuMovingPkgs;   // the packages whose files this Nano's move moves (until it ends)
    struct QueuedLaunch {
        std::string pkg, cmd; bool game = false; std::string arcadeCore, arcadeRom; DiscIndexWrite discIndex;
        LaunchKeys keys;
    };
    QueuedLaunch mLaunchQueued;                // the overlay launch waiting (emuMoveWaitTick starts it)
    bool mEmuWaitShown = false;                // the look after a game's move shows its progress (a launch waited, or slow)
    std::string mEmuWaitNote, mEmuSlowNote;    // that modal's lines: what starts after it, and the slow card
    nanomovegate::MoveWatch mEmuMoveWatch;
    mutable nanomovegate::CardWait mEmuCardWait;
    mutable bool mEmuCardWaitLogged = false;
    bool emuQuietMoveRunning() const { return mFileJobKind == 4 && mSdMoveQuietJob; }   // the look after a game's move
    bool overlayLaunchWaits(const std::string& pkg, bool game);
    bool emuCardWaiting() const;               // the card emulator files are kept on is still mounting
    void emuMoveWaitShow();                    // a launch hit the look after a game's move: its progress shows
    void emuMoveWaitTick();                    // every frame: the slow card, the modal closed, the queued launch
};

} // namespace android

#endif // GAMMAOS_NANO_MENU_H
