// GammaOS Nano - ES-DE theme engine renderer (see docs/THEME_ENGINE.md).
//
// Draws an ES-DE theme's `system` and `gamelist` views with nano's GLES2 primitives,
// bound to the shared game-system model (mXmbSystems) and scraped art. The parse model
// lives in NanoEsdeTheme (GL-free); this file is the NanoMenu:: render + nav skin, added
// as a fourth home theme gated on persist.gammaos.nano.ndstheme=3 (mEsdeTheme).
//
// MVP scope: background/image (PNG), text/datetime/clock, and the primary navigation
// element (textlist / carousel) listing systems (system view) or games (gamelist view).
// SVG logos, video, animation and per-system logo resolution are follow-ups; unsupported
// elements are skipped, never fatal.
#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoEsdeTheme.h"
#include "NanoFontScripts.h"
#include "NanoThemeFonts.h"
#include "NanoEsdeFiles.h"     // folderHolds, FolderNames
#include "NanoEsdeThemeFallback.h"   // OA-37: a chosen set that is not installed
#include "NanoEsdeSystemName.h"
#include "NanoI18n.h"
#include "NanoImageCap.h"      // the size limit of every decoded picture
#include "NanoLocaleCode.h"    // themeLocale
#include "NanoThaiMarks.h"     // the room a tone mark needs above its line
#include "NanoUtf8Case.h"
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoScraper.h"       // cacheKey (the ES-DE return position)
#include "NanoManual.h"        // nanomanual::kManualExts
#include "NanoPlatform.h"      // Display::bootStatus
#include "NanoArchive.h"       // nanoarc: whether a comic book manual's format can be read
#include <tinyxml2.h>          // parse ES-DE gamelist.xml for per-game metadata (matches the control)
#include "nanosvg.h"           // vendored SVG parser (declarations; impl in libnanosvg_nano)
#include "nanosvgrast.h"       // vendored SVG rasterizer
#include "platform/seams/Apps.h"   // androidGamesIconDir
#include "platform/seams/StorePaths.h"   // storeOnItsWay
#include "stb_image.h"         // stbi_info for raster art dimensions (impl in NanoMenuPS3Icons.cpp)

#include <android/imagedecoder.h>   // universal raster decode (webp/gif/heif/avif) - many ES-DE themes ship webp
#include <png.h>                    // theme-art decode workers (libpng, as loadColorIconTexAbs)
#include <chrono>
#include <android/bitmap.h>         // ANDROID_BITMAP_FORMAT_RGBA_8888
#include <fcntl.h>                  // open() for AImageDecoder_createFromFd

#include <GLES2/gl2.h>         // glDisable(GL_SCISSOR_TEST) after scissorLogicalRect (grid clip)

#include <algorithm>           // std::min

#include <log/log.h>
#include <cutils/properties.h>
#include <utils/SystemClock.h>   // uptimeMillis (carousel slide animation clock)
#include <sys/system_properties.h>   // prop_info, __system_property_find
// Exported by libc but declared only in the internal <sys/_system_properties.h> (as in
// NanoMenuInput.cpp): re-read the media folder only when its property changes.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);

#include <unistd.h>
#include <sys/stat.h>          // mkdir for the on-demand default rating-star cache
#include <cerrno>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <ctime>
#include <string>
#include <vector>

// Theme-set search roots. /data wins so a set can be adb-pushed during development; esdeUserThemes is
// the ES-DE Android user theme folder (ES-DE/themes) so a user can just drop a theme set there
// and pick it - the same location real ES-DE reads. It is watched for changes (esdeSdcardThemesTick).
static const char* kEsdeDataDir = "/data/system/nano_esde_themes";
static const char* kEsdeSystemDir = "/system/etc/nano_esde_themes";
// The default theme set, and the one a set that fails to load falls back to: Colorful
// (Simplified), which the Thimsy build installs in kEsdeSystemDir (mods/50-nano.sh).
static const char* kEsdeDefaultSet = "thimsy-es-de";
// The ES-DE folder's themes (on the card once ES-DE was moved there).
static std::string esdeUserThemes() {
    char d[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.esde.dir", d, "");
    std::string dir = d;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    return (dir.size() > 1 && dir[0] == '/' ? dir : std::string("/storage/emulated/0/ES-DE")) + "/themes";
}

// Resolve the active theme-set directory: <root>/<name> for the first root that has it.
static std::string esdeSetDir(const std::string& name) {
    if (name.empty()) return "";
    for (const std::string& root : {std::string(kEsdeDataDir), std::string(kEsdeSystemDir), esdeUserThemes()}) {
        std::string d = root + "/" + name;
        if (access((d + "/capabilities.xml").c_str(), F_OK) == 0) return d;
    }
    return "";
}

// Resolve a bundled ES-DE asset (help glyphs, controller/badge icons): a
// /data/system/nano_esde_assets/<sub>/<file> dev-override wins if present, else the
// shipped /system/etc/nano_esde_assets/<sub>/<file> (installed by the nano_esde_*_icons
// prebuilt_etc modules). Returns the data path when neither exists (harmless: esdeArtTex
// then decodes nothing). Fixes the missing legend button icons / badges: the engine only
// ever looked under /data, which nothing populated, so the glyphs never loaded.
static std::string esdeAssetPath(const char* sub, const std::string& file) {
    std::string dataP = std::string("/data/system/nano_esde_assets/") + sub + "/" + file;
    if (access(dataP.c_str(), R_OK) == 0) return dataP;
    std::string sysP = std::string("/system/etc/nano_esde_assets/") + sub + "/" + file;
    if (access(sysP.c_str(), R_OK) == 0) return sysP;
    return dataP;
}

using android::esdesys::esdeArtSystemName;
using android::esdesys::esdeCanonSystemName;
using android::esdesys::esdeKnownSystem;
using android::esdesys::esdeSystemFullName;
using android::esdesys::esdeThemeSystemName;

// The ES-DE name of a system folder: its own name when that is an ES-DE system (ROMs/megadrive is
// ES-DE's megadrive even under Nano's genesis), else the Nano system's. In store mode a folder of
// ES-DE's ROM folder that ES-DE has no system for (md, 3ds) keeps its name: ES-DE lists it as a
// custom system of that name (esdeStoreWriteCustomSystems) and keeps its files under it.
std::string android::NanoMenu::esdeRootFolder(const std::string& root, int sysIdx) {
    const size_t sl = root.find_last_of('/');
    const std::string base = sl == std::string::npos ? root : root.substr(sl + 1);
    if (esdeKnownSystem(base)) return base;
    if ((esdeStoreMode() || !mEsdeStagingRomDir.empty()) && sl != std::string::npos && sl > 0) {
        const std::string romDir = mEsdeStagingRomDir.empty() ? esdeRomDirectory() : mEsdeStagingRomDir;
        if (!romDir.empty() && sameFile(esdeAppPathOf(root.substr(0, sl)), esdeAppPathOf(romDir))) {
            std::string low = base;
            for (auto& c : low) c = (char)tolower((unsigned char)c);
            return esdeKnownSystem(low) ? low : base;
        }
    }
    const std::string canon = esdeCanonSystemName(base, std::string());
    if (!canon.empty() && esdeKnownSystem(canon)) return canon;
    return esdeSystemFolder(sysIdx);
}

// The ES-DE name of a system's folders under gamelists/ and downloaded_media/.
std::string android::NanoMenu::esdeSystemFolder(int sysIdx) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return std::string();
    const XmbSystem& s = mXmbSystems[sysIdx];
    std::string n = esdeCanonSystemName(s.romDir, s.shortname);
    if (n.empty()) {
        n = s.romDir;
        for (auto& c : n) c = (char)tolower((unsigned char)c);
    }
    return n;
}

// The name a theme shows for a system: the ES-DE es_systems.xml full name, or nano's own name for a
// non-standard system. A second system of a platform ("psx_2") is one: it has the first's art
// (esdeArtSystemName), and its own name tells the two apart.
static std::string esdeShownName(const android::NanoMenu::XmbSystem& s) {
    if (s.id[0] == '*') return android::trDyn(s.name.c_str());   // Applications, Recently Played
    const std::string full = esdeSystemFullName(esdeThemeSystemName(s.romDir, s.shortname));
    return full.empty() ? s.name : full;
}

// Build the ${system.*} variables ES-DE themes reference. system.fullName is sysName (esdeShownName);
// per-system logo resolution keys off system.theme.
static std::map<std::string, std::string> esdeSysVars(const std::string& sysTheme,
                                                       const std::string& sysName) {
    std::map<std::string, std::string> v;
    v["system.theme"] = sysTheme;
    // ES-DE ${system.name} is the es_systems.xml SHORT <name> (e.g. "n64"), not the display
    // fullname - SystemData exposes name (short) and fullName separately, and themes that want the
    // long form use ${system.fullName}. simplemenu's gamelist header is <text>${system.name}</text>
    // + letterCase uppercase, so it reads "N64", not "NINTENDO 64". nano had mapped system.name to
    // the full display name; use the short theme id (romDir/shortname) to match, consistent with the
    // per-path resolver which already substitutes ${system.name} with the short id.
    v["system.name"] = sysTheme;
    v["system.fullName"] = sysName;   // the parser answers the .noCollections/.autoCollections/... forms
    return v;
}

// Apply an ES-DE letterCase transform in place: "uppercase", "lowercase" or "capitalize"
// (Title Case - lowercase then upper-case the first letter of each whitespace-delimited word,
// matching Utils::String::toCapitalized). Any other value (incl. "none") leaves the text as-is.
static void esdeLetterCase(std::string& s, const std::string& lc) {
    if (lc == "uppercase") s = android::nanoUtf8Upper(s);
    else if (lc == "lowercase") s = android::nanoUtf8Lower(s);
    else if (lc == "capitalize") s = android::nanoUtf8Capitalize(s);
}

// A 1x1 white texture, created once. Lets a solid ES-DE colour band be drawn through the cover FX
// shader (which needs a texture) so it can carry a colorEnd gradient; white * per-vertex tint = the
// gradient fill.
static GLuint esdeWhiteTex() {
    static GLuint t = 0;
    if (t == 0) {
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        const unsigned char white[4] = { 255, 255, 255, 255 };
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return t;
}

// A theme's or gamelist's number, or def for one that is none ("nan", "inf"). On the bits: with
// -ffast-math a comparison or std::isfinite cannot be relied on for those (as njson::nonFinite).
static float esdeNum(float v, float def) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return ((bits >> 23) & 0xFF) == 0xFF ? def : v;
}

// ES-DE magnification filter for an image/video element: nearest by default (crisp pixels), so a
// low-res source (a retro screenshot, a small logo) drawn larger than its native size stays sharp
// like real ES-DE instead of the blurry linear upscale. interpolation="linear" (or an arbitrarily
// rotated image, which ES-DE smooths) selects linear (ImageComponent.cpp:582-603). Set on the bound
// texture right before the draw; minification stays linear so a large source scaled down is smooth.
static GLint esdeImageMagFilter(const nanoesde::Element* e) {
    if (!e) return GL_NEAREST;
    // ES-DE names the property "interpolation" on image/video/animation/badges/rating but
    // "imageInterpolation" on carousel and grid (ThemeData.cpp). An element only ever carries one
    // of the two, so read whichever it has (carousel/grid icons were defaulting to nearest before).
    const std::string& interp = e->has("imageInterpolation")
                                    ? e->getS("imageInterpolation", std::string())
                                    : e->getS("interpolation", std::string());
    if (interp == "linear")  return GL_LINEAR;
    if (interp == "nearest") return GL_NEAREST;
    float rot = std::min(1.0e6f, std::max(-1.0e6f, esdeNum(e->getF("rotation", 0.0f), 0.0f)));
    long r = (long)rot;
    bool arbitraryRot = rot != 0.0f && ((float)r != rot || (r % 90) != 0);
    return arbitraryRot ? GL_LINEAR : GL_NEAREST;
}

namespace android {

static const std::vector<std::string>& esdeMediaRoots();
static const char* esdeMediaSubdir(const std::string& imageType);

// True if any game in the system has scraped art matching one of `mediaTypes`. nano keeps a
// single per-game image (the scraped box, also drawn for the video element) plus an optional
// fanart, so every ES-DE image/video mediaType maps onto "has a box" and "fanart" onto "has a
// fan". Mirrors ES-DE's ViewController scan (any one matching file cancels the trigger). Fails
// open (true) on a bad index or empty type list so a system is never wrongly stripped of art.
bool NanoMenu::esdeSystemHasMedia(int sysIdx, const std::vector<std::string>& mediaTypes) {
    if (!esdeHasSys(sysIdx) || sysIdx == nanoesdeplatforms::kApps) return true;
    if (mediaTypes.empty()) return true;
    bool wantBox = false, wantFan = false;
    for (const auto& t : mediaTypes) {
        if (t == "fanart") wantFan = true;
        else wantBox = true;   // cover / screenshot / miximage / video / ... -> nano's box
    }
    scraperEnsureLoaded();
    const XmbSystem& s = esdeSys(sysIdx);
    // The media folders for a game's folder that hold anything of these types, each looked at once.
    std::unordered_map<std::string, bool> holds;
    auto mediaDirs = [&](const std::string& rom) {
        std::vector<std::string> out, sysDirs, stems;
        if (!esdeMediaLayout(rom, -1, &sysDirs, &stems, nullptr)) return out;
        for (const auto& t : mediaTypes) {
            const char* sub = esdeMediaSubdir(t);
            if (!sub) continue;
            for (const auto& root : esdeMediaRoots())
                for (const auto& sd : sysDirs) {
                    const std::string dir = root + sd + "/" + sub;
                    auto it = holds.find(dir);
                    if (it == holds.end()) it = holds.emplace(dir, esdefiles::folderHolds(dir)).first;
                    if (it->second) out.push_back(dir);
                }
        }
        return out;
    };
    esdefiles::FolderNames names;
    auto named = [&](const std::string& rom, const std::vector<std::string>& dirs) {
        std::vector<std::string> sysDirs, stems;
        if (dirs.empty() || !esdeMediaLayout(rom, -1, &sysDirs, &stems, nullptr)) return false;
        for (const auto& dir : dirs)
            for (const auto& stem : stems)
                if (names.has(dir, stem)) return true;
        return false;
    };
    // Real ES-DE downloaded_media of the exact requested type. The DISPLAY path (esdeGameMediaTex
    // -> esdeGameMediaPath) reads downloaded_media FIRST, so the trigger MUST scan it too, or a
    // game whose only cover lives in ES-DE downloaded_media shows that cover while the layout
    // stays on the no-media fallback variant (Art Book Next's gamelist-list-metadata-cover would
    // stay on gamelist-list-basic even with a cover present). That looks for a file per type, name and
    // file type, so only for a game that has one by the folders' names (mayHaveFile).
    auto gameHas = [&](const std::string& rom, bool mayHaveFile) {
        const bool app = nanoscraper::appFile(rom);
        for (const auto& t : mediaTypes)
            if ((mayHaveFile && !esdeGameMediaPath(rom, t).empty()) || (app && !androidGameIcon(rom, t).empty()))
                return true;
        // nano's own scrape store: a single per-game box (also used for the video element) plus an
        // optional fanart, so a box/cover/screenshot/... type maps onto "has a box".
        const ScrapeEntry* se = scrapeEntryFor(rom);
        return se && ((wantBox && !se->box.empty()) || (wantFan && !se->fan.empty()));
    };
    // The game that had some the last time (at first the first one) nearly always answers, without the
    // names of a folder of thousands of pictures.
    size_t& at = mEsdeMediaAt[{sysIdx, mediaTypes}];
    if (at < s.roms.size() && gameHas(s.roms[at], !mediaDirs(s.roms[at]).empty())) return true;
    std::string folder = "?";   // of the last game, and the media folders for it
    std::vector<std::string> dirs;
    for (size_t i = 0; i < s.roms.size(); i++) {
        const std::string& rom = s.roms[i];
        const size_t sl = rom.find_last_of('/');
        const size_t len = sl == std::string::npos ? 0 : sl;
        if (len != folder.size() || rom.compare(0, len, folder) != 0) {
            folder.assign(rom, 0, len);
            dirs = mediaDirs(rom);
        }
        if (gameHas(rom, named(rom, dirs))) {
            at = i;
            return true;
        }
    }
    return false;
}

// The variant to use for a system: the selected one, or the one its noMedia / noVideos trigger names for a
// system without such media, as ES-DE's ViewController has it. With none selected it is the trigger of the
// theme's first variant, which is the one drawn then (nanoesde::variantForMedia). nano maps "video" onto its
// box, so the noVideos condition is "no box" too. ES-DE's ThemeVariantTriggers setting is a property here.
std::string NanoMenu::esdeEffectiveVariant(const std::string& selectedVariant, int sysIdx) {
    char vt[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.variant_triggers", vt, "1");
    if (vt[0] == '0') return selectedVariant;   // default on
    return nanoesde::variantForMedia(selectedVariant, mEsdeDoc.capabilities().variants,
                                     [&](const std::vector<std::string>& types) { return esdeSystemHasMedia(sysIdx, types); });
}

// ---------------------------------------------------------------- theme builds (worker threads)

// The theme keys the last boot built ("rep" / "repx": ensureEsdeTheme's representative-system load
// and its variant-trigger reload, "foc": the first focused-system reload), one record per line with
// \x1f between fields. Read at startup so those builds can start before EGL is up.
static const char* kEsdePrebuildFile = "/data/system/nano_esde_prebuild";

// Parses themes on worker threads. Each build parses into its own nanoesde::Theme, and a finished
// one is handed over whole by obtain(), so no Theme is ever shared or written by two threads. Every
// job carries a generation; invalidate() raises the floor, cancels the running jobs (the parse stops
// at its next file) and drops the queued and finished ones, so a stale build is never adopted.
// Worker threads for theme loading and art decoding: the cores beside the render thread, 1 to 4, so
// a 4-core part (an H700, say) keeps a core for drawing and for Android's own start.
static size_t esdeWorkerCount() {
    static const size_t n = [] {
        const long cores = sysconf(_SC_NPROCESSORS_CONF);
        return (size_t)std::max(1L, std::min(4L, cores - 1));
    }();
    return n;
}

// Decoded art waiting for upload: 48 MB on a 3 GB device or larger (its MemTotal, which leaves out
// the kernel's reservations, is about 2.7 GiB), 16 MB below.
static size_t esdeArtDoneBudget() {
    static const size_t bytes = [] {
        const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
        const unsigned long long ram = pages > 0 && page > 0 ? (unsigned long long)pages * page : 0;
        return ram >= (5ull << 29) ? (size_t)(48u << 20) : (size_t)(16u << 20);
    }();
    return bytes;
}

// Error of a theme build obtain() gave up waiting for.
static const char* const kEsdeTimedOut = "timed out (the theme build did not finish in 20 s)";
// A chosen set whose first load timed out runs on the default theme until this time, when it is
// tried once more (once per set and session: storage that hung once may be back).
static int64_t sEsdeRetryAtMs = 0;
static std::string sEsdeRetrySet;

struct NanoMenu::EsdeThemeBuilder {
    struct Job {
        EsdeBuildKey key;
        uint64_t gen = 0;
        std::shared_ptr<std::atomic<bool>> cancel;
    };
    struct Done {
        EsdeBuildKey key;
        uint64_t gen = 0;
        std::unique_ptr<nanoesde::Theme> doc;
        int64_t ms = 0;
    };
    const size_t kMaxThreads = esdeWorkerCount();

    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::vector<Job> running;
    std::vector<Done> done;
    uint64_t nextGen = 1;
    uint64_t floor = 1;
    bool stop = false;
    std::vector<std::thread> threads;
    nanofont::ThemeFonts fonts;   // the files the themes write with, for esdeFontFace on the render thread
    std::atomic<bool> readDefaultFont{false};   // ES-DE's own typeface too: the menu came up in another home

    ~EsdeThemeBuilder() {
        {
            std::lock_guard<std::mutex> lk(mu);
            stop = true;
            queue.clear();
            for (auto& j : running) j.cancel->store(true, std::memory_order_relaxed);
        }
        fonts.stop();
        cv.notify_all();
        for (auto& t : threads) if (t.joinable()) t.join();
    }
    // A build of k that will be kept is queued, running or finished.
    bool liveLocked(const EsdeBuildKey& k) const {
        for (const auto& d : done) if (d.gen >= floor && d.key == k) return true;
        for (const auto& j : running) if (j.gen >= floor && j.key == k) return true;
        for (const auto& j : queue) if (j.gen >= floor && j.key == k) return true;
        return false;
    }
    void submitLocked(const EsdeBuildKey& k, bool front) {
        Job j;
        j.key = k;
        j.gen = nextGen++;
        j.cancel = std::make_shared<std::atomic<bool>>(false);
        if (front) queue.push_front(std::move(j));
        else queue.push_back(std::move(j));
        // A job the render thread waits for never queues behind other builds for a worker: it may
        // start one thread beyond the cap.
        if (threads.size() < kMaxThreads + (front ? 1 : 0) && running.size() + queue.size() > threads.size())
            threads.emplace_back([this] { run(); });
        cv.notify_all();
    }
    void prebuild(const EsdeBuildKey& k) {
        std::lock_guard<std::mutex> lk(mu);
        if (!liveLocked(k)) submitLocked(k, /*front=*/false);
    }
    void invalidate() {
        std::lock_guard<std::mutex> lk(mu);
        floor = nextGen;
        queue.clear();
        done.clear();
        for (auto& j : running) j.cancel->store(true, std::memory_order_relaxed);
    }
    // With the theme, so that the render thread finds them in memory.
    void readFonts(const nanoesde::Theme& doc) {
        std::set<std::string> paths;
        if (readDefaultFont.load(std::memory_order_relaxed)) paths.insert(NanoMenu::esdeDefaultFontPath());
        for (const char* v : {"system", "gamelist"})
            if (const nanoesde::View* view = doc.view(v))
                for (const auto& [name, e] : view->elements)
                    if (!e.getPath("fontPath").empty()) paths.insert(e.getPath("fontPath"));
        nanofont::FileReader reader;
        fonts.read(reader, paths);
    }
    // The build of k: one already finished or under way (prebuilt), else a new one. Waits for it.
    std::unique_ptr<nanoesde::Theme> obtain(const EsdeBuildKey& k, bool* prebuilt, int64_t* buildMs) {
        std::unique_lock<std::mutex> lk(mu);
        *prebuilt = liveLocked(k);
        if (!*prebuilt) {
            submitLocked(k, /*front=*/true);
        } else {
            for (size_t i = 0; i < queue.size(); i++) {
                if (queue[i].gen < floor || !(queue[i].key == k)) continue;
                Job j = std::move(queue[i]);
                queue.erase(queue.begin() + (long)i);
                queue.push_front(std::move(j));
                if (threads.size() < kMaxThreads + 1 && running.size() + queue.size() > threads.size())
                    threads.emplace_back([this] { run(); });
                cv.notify_all();
                break;
            }
        }
        // The parser's limits end any theme in well under a second; this only keeps a build that
        // is stuck anyway (storage that stops answering) from freezing the render thread for good.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;) {
            for (size_t i = 0; i < done.size(); i++) {
                if (done[i].gen < floor || !(done[i].key == k)) continue;
                std::unique_ptr<nanoesde::Theme> doc = std::move(done[i].doc);
                *buildMs = done[i].ms;
                done.erase(done.begin() + (long)i);
                return doc;
            }
            if (!liveLocked(k)) submitLocked(k, /*front=*/true);
            if (cv.wait_until(lk, deadline) == std::cv_status::timeout) {
                for (auto& j : running) if (j.key == k) j.cancel->store(true, std::memory_order_relaxed);
                for (size_t i = queue.size(); i-- > 0;)
                    if (queue[i].key == k) queue.erase(queue.begin() + (long)i);
                ALOGW("esde: theme build (sys='%s') did not finish in 20 s, given up", k.sysTheme.c_str());
                *buildMs = -1;
                auto failed = std::make_unique<nanoesde::Theme>();
                failed->setError(kEsdeTimedOut);
                return failed;
            }
        }
    }
    void run() {
        // Normal priority, as the art decoders: a worker made from the render thread would
        // otherwise inherit its real-time class.
        sched_param sp{};
        pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), -4);
        pthread_setname_np(pthread_self(), "nano-esdetheme");
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return stop || !queue.empty(); });
                if (stop) return;
                job = std::move(queue.front());
                queue.pop_front();
                running.push_back(job);
            }
            const int64_t t0 = (int64_t)uptimeMillis();
            std::unique_ptr<nanoesde::Theme> doc = std::make_unique<nanoesde::Theme>();
            doc->setCancel(job.cancel.get());
            doc->setLocale(job.key.locale);
            doc->load(job.key.dir, /*systemName=*/"", job.key.variant, job.key.colorScheme,
                      /*aspect=*/job.key.aspectRatio, job.key.fontSize, job.key.aspect,
                      esdeSysVars(job.key.sysTheme, job.key.sysName));
            doc->setCancel(nullptr);
            if (doc->valid() && !job.cancel->load(std::memory_order_relaxed)) readFonts(*doc);
            const int64_t ms = (int64_t)uptimeMillis() - t0;
            {
                std::lock_guard<std::mutex> lk(mu);
                for (size_t i = 0; i < running.size(); i++)
                    if (running[i].gen == job.gen) { running.erase(running.begin() + (long)i); break; }
                const bool keep = !stop && job.gen >= floor && !job.cancel->load(std::memory_order_relaxed);
                ALOGI("esde: theme build %llu (sys='%s' variant='%s') finished in %lld ms at %lld ms%s",
                      (unsigned long long)job.gen, job.key.sysTheme.c_str(), job.key.variant.c_str(),
                      (long long)ms, (long long)uptimeMillis(), keep ? "" : ", discarded (stale)");
                if (keep) {
                    Done d;
                    d.key = std::move(job.key);
                    d.gen = job.gen;
                    d.doc = std::move(doc);
                    d.ms = ms;
                    done.push_back(std::move(d));
                }
            }
            cv.notify_all();
            // A discarded build's theme is freed here, outside the lock.
        }
    }
};

bool NanoMenu::esdeTakeFont(const std::string& path, FontBytes* bytes) {
    return mEsdeBuilder && mEsdeBuilder->fonts.take(path, bytes);
}
void NanoMenu::esdeForgetFonts() {
    if (mEsdeBuilder) mEsdeBuilder->fonts.forget();
}

// Startup (readyToRun, before EGL): start the builds the last boot used, if the persisted theme
// choice still matches them. Needs only persist props and the theme files in /data or /system.
void NanoMenu::esdePrebuildStart() {
    if (property_get_int32("persist.gammaos.nano.ndstheme", 0) != 3) return;
    mEsdePredict.clear();
    std::string content;
    if (FILE* f = fopen(kEsdePrebuildFile, "re")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) content.append(buf, n);
        fclose(f);
    }
    size_t pos = 0;
    while (pos < content.size()) {
        size_t eol = content.find('\n', pos);
        if (eol == std::string::npos) eol = content.size();
        std::vector<std::string> fl;
        size_t a = pos;
        for (;;) {
            size_t b = content.find('\x1f', a);
            if (b == std::string::npos || b > eol) b = eol;
            fl.push_back(content.substr(a, b - a));
            if (b >= eol) break;
            a = b + 1;
        }
        pos = eol + 1;
        if (fl.size() != 12) continue;
        EsdeBuildKey k;
        k.set = fl[1]; k.dir = fl[2]; k.selVariant = fl[3]; k.variant = fl[4];
        k.colorScheme = fl[5]; k.aspectRatio = fl[6]; k.fontSize = fl[7]; k.locale = fl[8];
        k.sysTheme = fl[9]; k.sysName = fl[10];
        k.aspect = strtof(fl[11].c_str(), nullptr);
        if (esdeNum(k.aspect, 0.0f) <= 0.0f) continue;
        mEsdePredict.emplace_back(fl[0], std::move(k));
    }

    char ts[PROPERTY_VALUE_MAX] = {0}, fs[PROPERTY_VALUE_MAX] = {0}, cs[PROPERTY_VALUE_MAX] = {0};
    char va[PROPERTY_VALUE_MAX] = {0}, ar[PROPERTY_VALUE_MAX] = {0}, loc[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.themeset", ts, "");
    property_get("persist.gammaos.nano.esde.fontsize", fs, "");
    property_get("persist.gammaos.nano.esde.colorscheme", cs, "");
    property_get("persist.gammaos.nano.esde.variant", va, "");
    property_get("persist.gammaos.nano.esde.aspectratio", ar, "automatic");
    property_get("persist.sys.locale", loc, "");
    if (!loc[0]) property_get("ro.product.locale", loc, "en-US");
    const std::string want = ts[0] ? nanoesdeplatforms::migratedSet(ts) : kEsdeDefaultSet;
    const std::string dir = esdeSetDir(want);
    const std::string locale = nanolocale::themeLocale(loc);
    std::vector<EsdeBuildKey> keys;
    for (const auto& r : mEsdePredict) {
        const EsdeBuildKey& k = r.second;
        if (dir.empty() || k.set != want || k.dir != dir || k.selVariant != va || k.colorScheme != cs ||
            k.fontSize != fs || k.aspectRatio != ar || k.locale != locale)
            continue;
        bool dup = false;
        for (const auto& o : keys) if (o == k) dup = true;
        if (!dup) keys.push_back(k);
    }
    if (keys.empty()) {
        ALOGI("esde: theme prebuild: nothing to start for '%s' (%zu records)", want.c_str(), mEsdePredict.size());
        return;
    }
    mEsdeBuilder = std::make_shared<EsdeThemeBuilder>();
    for (const auto& k : keys) mEsdeBuilder->prebuild(k);
    mEsdePrebuildOpen = true;
    ALOGI("esde: theme prebuild started at %lld ms: %zu build(s) of '%s'", (long long)uptimeMillis(),
          keys.size(), want.c_str());
}

// Build (or take the prebuilt) theme for k and swap it into mEsdeDoc. Returns mEsdeDoc.valid().
bool NanoMenu::esdeBuildTheme(const EsdeBuildKey& k, const char* why) {
    if (!mEsdeBuilder) mEsdeBuilder = std::make_shared<EsdeThemeBuilder>();
    if (!mEsdePrebuildOpen) mEsdeBuilder->invalidate();   // nothing built before this request is used
    mEsdeBuilder->readDefaultFont = mEsdeDefaultFace >= 0 && !mFtFaces[mEsdeDefaultFace];
    const int64_t t0 = (int64_t)uptimeMillis();
    bool prebuilt = false;
    int64_t buildMs = 0;
    std::unique_ptr<nanoesde::Theme> doc = mEsdeBuilder->obtain(k, &prebuilt, &buildMs);
    if (!doc->valid() && !strcmp(why, "system") && mEsdeDoc.valid()) {
        // Only the per-system details would have changed: keep showing the theme already up,
        // and report success so the same system is not asked for (and waited on) every frame.
        // A theme being copied over fails here half written; its watch loads it again when it is done.
        ALOGW("esde: per-system theme build failed: %s; keeping the current theme", doc->error().c_str());
        return true;
    }
    mEsdeDoc.swap(*doc);
    mEsdeDocKey = k;
    mEsdeDocSerial++;
    mEsdeGamelistGrid = -1;   // a system without pictures can have a list where another has a grid
    ALOGI("esde: adopted %s theme (sys='%s' variant='%s') at %lld ms: %s, render thread waited %lld ms, parse %lld ms",
          why, k.sysTheme.c_str(), k.variant.c_str(), (long long)uptimeMillis(),
          prebuilt ? "started early" : "built on request", (long long)((int64_t)uptimeMillis() - t0),
          (long long)buildMs);
    return mEsdeDoc.valid();
}

// The variant to parse for a system: esdeEffectiveVariant's media check, except while storage is not
// readable yet (media unknown), when the variant the last boot resolved for the system is used. The
// focused system is resolved again once storage comes up (renderEsde, mEsdeMediaSig). The records are the
// chosen set's: the default standing in for another set (OA-37) goes to esdeEffectiveVariant itself.
std::string NanoMenu::esdeVariantFor(const std::string& selVariant, int sysIdx, const std::string& sysTheme) {
    if (!mStorageReady && mEsdeMissingSet.empty()) {   // the records are the chosen set's, not a stand-in's
        for (const char* tag : {"foc", "repx", "rep"})
            for (const auto& r : mEsdePredict)
                if (r.first == tag && r.second.set == mEsdeSetName && r.second.sysTheme == sysTheme &&
                    r.second.selVariant == selVariant)
                    return r.second.variant;
    }
    return esdeEffectiveVariant(selVariant, sysIdx);
}

// Remember (k) or forget (nullptr) the build for a record tag; the file is rewritten on a change.
void NanoMenu::esdePredictRecord(const char* tag, const EsdeBuildKey* k) {
    if (k) {   // a name from the theme that holds the file's own separators would read back as other records
        for (const std::string* f : {&k->set, &k->dir, &k->selVariant, &k->variant, &k->colorScheme, &k->aspectRatio,
                                     &k->fontSize, &k->locale, &k->sysTheme, &k->sysName})
            if (f->find_first_of("\x1f\n") != std::string::npos) { k = nullptr; break; }
        if (k && esdeNum(k->aspect, 0.0f) <= 0.0f) k = nullptr;
    }
    size_t i = 0;
    while (i < mEsdePredict.size() && mEsdePredict[i].first != tag) i++;
    if (k) {
        if (i < mEsdePredict.size()) {
            if (mEsdePredict[i].second == *k && mEsdePredict[i].second.set == k->set &&
                mEsdePredict[i].second.selVariant == k->selVariant)
                return;
            mEsdePredict[i].second = *k;
        } else {
            mEsdePredict.emplace_back(tag, *k);
        }
    } else {
        if (i >= mEsdePredict.size()) return;
        mEsdePredict.erase(mEsdePredict.begin() + (long)i);
    }
    std::string out;
    for (const auto& r : mEsdePredict) {
        const EsdeBuildKey& e = r.second;
        char asp[48];
        snprintf(asp, sizeof(asp), "%a", (double)e.aspect);
        for (const std::string* f : {&r.first, &e.set, &e.dir, &e.selVariant, &e.variant, &e.colorScheme,
                                     &e.aspectRatio, &e.fontSize, &e.locale, &e.sysTheme, &e.sysName}) {
            out += *f;
            out += '\x1f';
        }
        out += asp;
        out += '\n';
    }
    const std::string tmp = std::string(kEsdePrebuildFile) + ".tmp";
    if (FILE* f = fopen(tmp.c_str(), "we")) {
        const bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
        if (fclose(f) == 0 && ok) rename(tmp.c_str(), kEsdePrebuildFile);
        else unlink(tmp.c_str());
    }
}

// (Re)load the selected theme set if the selection changed or nothing is loaded.
void NanoMenu::ensureEsdeTheme() {
    char buf[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.themeset", buf, "");
    std::string want = buf[0] ? nanoesdeplatforms::migratedSet(buf) : kEsdeDefaultSet;
    if (mEsdeLoaded && want == mEsdeSetName) {
        if (sEsdeRetryAtMs == 0 || want != sEsdeRetrySet || (int64_t)uptimeMillis() < sEsdeRetryAtMs) return;
        sEsdeRetryAtMs = 0;
        ALOGI("esde: trying theme set '%s' again after its load timed out", want.c_str());
    }
    // OA-37 at boot: a chosen set not found before storage is readable may be on it, so the first
    // load waits for it (esdethemefb::waitForStorage) instead of building the default now and the set
    // again once storage is up. The set is looked for once, as the wait starts; nothing is latched or
    // cleared while it lasts, and the boot screen stays up over the home meanwhile.
    if (mEsdeStorageWait != 2) {
        const int64_t now = (int64_t)uptimeMillis();
        if (mEsdeStorageWait == 0) {
            mEsdeStorageWait =
                mBootScreenActive && !mStorageReady && want != kEsdeDefaultSet && esdeSetDir(want).empty() ? 1 : 2;
            mEsdeStorageWaitMs = now;
            if (mEsdeStorageWait == 1)
                ALOGI("esde: theme set '%s' not found before storage is readable; waiting for it", want.c_str());
        }
        if (mEsdeStorageWait == 1) {
            if (mEsdeStorageSoundMs == 0 && bootSoundState() != 0) mEsdeStorageSoundMs = now;
            if (esdethemefb::waitForStorage(mBootScreenActive, mStorageReady, now, mEsdeStorageSoundMs)) return;
            ALOGI("esde: stopped waiting for storage after %lld ms (%s)", (long long)(now - mEsdeStorageWaitMs),
                  mStorageReady ? "storage readable" : mBootScreenActive ? "timed out" : "boot screen gone");
            mEsdeStorageWait = 2;
        }
    }

    nanoplat::get().display->bootStatus("theme");   // at a start on Linux, under the boot screen's picture
    if (!mEsdeEverLoaded && want != kEsdeDefaultSet) {   // the default never waits, nor asks for the drives
        const int64_t from = (int64_t)uptimeMillis();
        int64_t waited = 0;
        while (esdethemefb::waitForStore(want, !esdeSetDir(want).empty(), kEsdeDefaultSet, nanoseam::storeOnItsWay(),
                                         waited)) {
            mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);
            usleep(20000);
            waited = (int64_t)uptimeMillis() - from;
        }
        if (waited > 0)
            ALOGI("esde: waited %lld ms for the drive with theme set '%s': %s", (long long)waited, want.c_str(),
                  esdeSetDir(want).empty() ? "not found" : "found");
    }
    mEsdeSetName = want;
    mEsdeLoaded = true;   // latch even on failure so we don't retry every frame
    { nanoesde::Theme none; mEsdeAltDoc.swap(none); }   // the other aspect's parse of the old files
    mEsdeAltDocKey = EsdeBuildKey();
    esdeArtCancelAll();   // no decode of the old set may land in the new caches
    for (auto& kv : mEsdeTexCache) if (kv.second) glDeleteTextures(1, &kv.second);
    mEsdeTexCache.clear();
    mEsdeArtUse.clear();
    for (auto& kv : mEsdeSvgCache) if (kv.second.tex) glDeleteTextures(1, &kv.second.tex);
    mEsdeSvgCache.clear();
    for (auto& kv : mEsdeAnimCache) for (GLuint t : kv.second.frames) if (t) glDeleteTextures(1, &t);
    mEsdeAnimCache.clear();
    mEsdePngDims.clear();
    esdeFreeFonts();
    esdeBgVideoStop();     // stop any theme background video; the new set re-starts it if it has one
    mEsdeVidWantPath.clear(); mEsdeVidWantPrio = -1; mEsdeVidLastWantMs = 0;   // nothing the old theme asked for
    mEsdeCamCursor = -1;   // snap the carousel to the new set instead of sliding into it
    mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f; mEsdeGamelistGrid = -1;   // reset grid state/cache
    mEsdeOtherViewAnim = EsdeViewAnim();   // and the other view's, in dual screen mode

    // OA-37: a chosen set that is not installed (it was on a card that is out, say) is stood in for
    // by the default; the stored choice stays, and esdeMissingSetRecheck loads it once it is back.
    std::string dir = esdeSetDir(want);
    const std::string standInDir = dir.empty() ? esdeSetDir(kEsdeDefaultSet) : std::string();
    const std::string load = esdethemefb::setToLoad(want, !dir.empty(), kEsdeDefaultSet, !standInDir.empty());
    mEsdeMissingSet = esdethemefb::missingSet(want, !dir.empty(), kEsdeDefaultSet);
    mEsdeMissingCheckMs = (int64_t)uptimeMillis();
    if (dir.empty()) {
        ALOGW("esde: theme set '%s' not found under %s, %s or %s%s",
              want.c_str(), kEsdeDataDir, kEsdeSystemDir, esdeUserThemes().c_str(),
              load.empty() ? "" : "; the default theme stands in until it is back");
        if (load.empty()) return;
        dir = standInDir;
    }
    // Pick a representative system's theme folder for the shared layout load.
    std::string sysTheme = "default", sysName = "System";
    int repIdx = -1;
    for (int i = 0; i < (int)mXmbSystems.size(); i++) {
        if (!mXmbSystems[i].enabled) continue;
        sysTheme = esdeArtSystemName(mXmbSystems[i].romDir, mXmbSystems[i].shortname);
        sysName = esdeShownName(mXmbSystems[i]);
        repIdx = i;
        break;
    }
    mEsdeRepSysTheme = sysTheme;   // remembered so the carousel can swap in each system's folder
    char fs[PROPERTY_VALUE_MAX] = {0}, cs[PROPERTY_VALUE_MAX] = {0}, va[PROPERTY_VALUE_MAX] = {0};
    char ar[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.fontsize", fs, "");
    property_get("persist.gammaos.nano.esde.colorscheme", cs, "");
    property_get("persist.gammaos.nano.esde.variant", va, "");
    property_get("persist.gammaos.nano.esde.aspectratio", ar, "automatic");
    if (load != want) {   // the chosen set's options are not the stand-in's (as the load-failure fallback)
        va[0] = cs[0] = fs[0] = '\0';
        snprintf(ar, sizeof(ar), "%s", "automatic");
    }
    float aspect = mHeight > 0 ? (float)mWidth / (float)mHeight : 1.7778f;
    char loc[PROPERTY_VALUE_MAX] = {0};
    {   // the theme's <language> block follows the device locale, as ES-DE's automatic setting does
        property_get("persist.sys.locale", loc, "");
        if (!loc[0]) property_get("ro.product.locale", loc, "en-US");
    }
    if (mEsdeEverLoaded) mEsdePrebuildOpen = false;   // a reload: nothing built at startup applies
    mEsdeEverLoaded = true;
    EsdeBuildKey key;
    key.set = load; key.dir = dir; key.selVariant = va; key.variant = va;
    key.colorScheme = cs; key.aspectRatio = ar; key.fontSize = fs; key.locale = nanolocale::themeLocale(loc);
    key.sysTheme = sysTheme; key.sysName = sysName; key.aspect = aspect;
    bool ok = esdeBuildTheme(key, load == want ? "set" : "default (chosen set missing)");
    if (load == want) esdePredictRecord("rep", &key);   // a stand-in leaves the chosen set's records for its return
    // Now that capabilities are parsed, honour the selected variant's noMedia/noVideos trigger
    // for the representative system and reparse once if it resolves to a different variant.
    if (ok && repIdx >= 0) {
        // The stand-in (OA-37) follows its own variant's trigger, not the chosen set's records.
        std::string eff = load == want ? esdeVariantFor(va, repIdx, sysTheme) : esdeEffectiveVariant(va, repIdx);
        if (eff != va) {
            EsdeBuildKey effKey = key;
            effKey.variant = eff;
            ok = esdeBuildTheme(effKey, "set (variant trigger)");
            if (load == want) esdePredictRecord("repx", &effKey);
        } else if (load == want) {
            esdePredictRecord("repx", nullptr);
        }
    }
    if (!ok && load != kEsdeDefaultSet) {
        ALOGW("esde: load '%s' failed: %s; falling back to the default theme", want.c_str(),
              mEsdeDoc.error().c_str());
        if (mEsdeDoc.error() == kEsdeTimedOut && sEsdeRetrySet != want) {
            sEsdeRetrySet = want;
            sEsdeRetryAtMs = (int64_t)uptimeMillis() + 60000;
        }
        const std::string defDir = esdeSetDir(kEsdeDefaultSet);
        if (!defDir.empty()) {
            EsdeBuildKey dk = key;
            dk.set = kEsdeDefaultSet; dk.dir = defDir;
            dk.selVariant.clear(); dk.variant.clear(); dk.colorScheme.clear(); dk.fontSize.clear();
            dk.aspectRatio = "automatic";
            ok = esdeBuildTheme(dk, "default (fallback)");
        }
    }
    if (!ok)
        ALOGW("esde: load '%s' failed: %s", want.c_str(), mEsdeDoc.error().c_str());
    else {
        auto animName = [](nanoesde::XsAnim a) {
            return a == nanoesde::XsAnim::SLIDE ? "slide" : a == nanoesde::XsAnim::FADE ? "fade" : "instant";
        };
        ALOGI("esde: loaded '%s' set (variant='%s' colorScheme='%s' font='%s' aspect='%s' xsSysToGl=%s xsGlToSys=%s)",
              load.c_str(), va, cs, fs, mEsdeDoc.selectedAspect().c_str(),
              animName(mEsdeDoc.xsSystemToGamelist()), animName(mEsdeDoc.xsGamelistToSystem()));
    }
    esdeCacheSounds();        // snapshot the theme's navigation-sound paths for esdeSfx
    mEsdeLoadedSysIdx = -1;   // force a per-focused-system re-resolve on the next render
}

// System Language changed: a theme with texts in several languages is loaded again in the new one, by
// the next ensureEsdeTheme. One without them has nothing to change.
void NanoMenu::esdeLanguageChanged() {
    if (nanoesdeplatforms::isExtra(mEsdeLoadedSysIdx)) mEsdeLoadedSysIdx = -1;   // their names are Nano's texts
    if (!mEsdeLoaded || mEsdeDoc.capabilities().languages.empty()) return;
    char loc[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.sys.locale", loc, "");
    if (!loc[0]) property_get("ro.product.locale", loc, "en-US");
    if (nanolocale::themeLocale(loc) == mEsdeDoc.locale()) return;
    mEsdeLoaded = false;
    mDisplayDirty = true;
}

// OA-37: look for the chosen theme set again (why: what prompted the look, for the log). While the
// default stands in for it, the set is loaded once it is back; while the set itself is up, the
// default is brought in once its folder has gone (its card was pulled, or swapped for one without
// it). Either way the next ensureEsdeTheme does the load. A few access() calls: the callers run it
// on a storage or theme-folder change, a focused-system reparse that finds the set's folder gone, a
// raise of the home, the theme menu opening, and, while a set is missing, at most every
// esdethemefb::kRecheckMs from esdeSdcardThemesTick, never per frame.
void NanoMenu::esdeMissingSetRecheck(const char* why) {
    if (mEsdeMissingSet.empty()) {
        if (!esdethemefb::loadedSetGone(mEsdeLoaded, mEsdeDocKey.set, mEsdeSetName, kEsdeDefaultSet, false) ||
            !esdeSetDir(mEsdeSetName).empty())
            return;
        ALOGW("esde: theme set '%s' is gone (%s); the default theme stands in until it is back",
              mEsdeSetName.c_str(), why);
        mEsdeLoaded = false;
        mDisplayDirty = true;
        return;
    }
    mEsdeMissingCheckMs = (int64_t)uptimeMillis();
    if (esdeSetDir(mEsdeMissingSet).empty()) return;
    ALOGI("esde: theme set '%s' is back (%s); loading it", mEsdeMissingSet.c_str(), why);
    mEsdeMissingSet.clear();
    mEsdeLoaded = false;
    mDisplayDirty = true;
}

// Watch the user theme folder (/sdcard/ES-DE/themes) so a set dropped in there - or an edit to the
// ACTIVE set - is picked up live without a restart. Polls a cheap mtime/size signature a few times a
// second (inotify is unreliable on the sdcard FUSE mount). On a change it re-scans the installed list
// (so a new set appears in the theme picker) and, if the active set's own files changed, forces a
// reload on the next ensureEsdeTheme.
void NanoMenu::esdeSdcardThemesTick() {
    if (!mEsdeTheme) return;
    int64_t now = (int64_t)uptimeMillis();
    if (now - mEsdeSdcardPollMs < 1500) return;   // a few polls/sec is plenty for a manual file drop
    mEsdeSdcardPollMs = now;
    if (esdethemefb::recheckDue(mEsdeMissingSet, now, mEsdeMissingCheckMs)) esdeMissingSetRecheck("periodic check");
    struct stat st;

    // Two independent signatures so a sibling theme dropped in does NOT needlessly reparse the
    // active set. dirSig tracks the theme folder's own entry (mtime/size), which changes when a
    // set is added or removed -> re-enumerate the picker only. activeSig tracks the active set's
    // theme.xml/capabilities.xml when it lives on the sdcard, which changes on an in-place edit
    // -> reparse just that set.
    uint64_t dirSig = 1;
    const std::string userThemes = esdeUserThemes();
    if (stat(userThemes.c_str(), &st) == 0)
        dirSig = dirSig * 1000003u + (uint64_t)st.st_mtime * 131u + (uint64_t)st.st_size;
    const std::string active = esdeSetDir(mEsdeSetName);
    const size_t sroot = userThemes.size();
    const bool activeOnSdcard = active.size() >= sroot && active.compare(0, sroot, userThemes) == 0;
    uint64_t activeSig = 0;
    if (activeOnSdcard) {
        activeSig = 1;
        for (const char* fn : {"/theme.xml", "/capabilities.xml"})
            if (stat((active + fn).c_str(), &st) == 0)
                activeSig = activeSig * 1000003u + (uint64_t)st.st_mtime * 131u + (uint64_t)st.st_size;
    }
    if (mEsdeSdcardSig == 0) {                     // first poll: seed both, never act
        mEsdeSdcardSig = dirSig;
        mEsdeSdcardActiveSig = activeSig;
        return;
    }
    const bool dirChanged = (dirSig != mEsdeSdcardSig);
    const bool activeChanged = (activeSig != mEsdeSdcardActiveSig);
    if (!dirChanged && !activeChanged) return;
    // The active set has just become readable (storage or its card came up) and is the one loaded
    // already, from that folder (by esdeMissingSetRecheck or a first load that waited for storage):
    // nothing to reparse (OA-37).
    const bool justReadable = mEsdeSdcardActiveSig == 0 && mEsdeDocKey.dir == active;
    mEsdeSdcardSig = dirSig;
    mEsdeSdcardActiveSig = activeSig;
    if (dirChanged) esdeMenuEnumerateInstalled();  // a set appeared / disappeared: refresh the picker
    esdeMissingSetRecheck(dirChanged ? "theme folder changed" : "theme set's files changed");
    if (activeChanged && activeOnSdcard && !justReadable) mEsdeLoaded = false;   // edited in place: reparse it
    mDisplayDirty = true;
    ALOGI("esde: user theme folder changed (dir=%d active=%d)", (int)dirChanged, (int)activeChanged);
}

// Re-parse the loaded theme for one focused system so per-system data (slate's systeminfo.xml
// info lines, per-system band colours) tracks the carousel. Only the XML model is rebuilt; the GL
// texture caches and the carousel animation state are untouched, so it is cheap and flicker-free.
void NanoMenu::esdeReloadForSystem(int sysIdx) {
    esdeForgetMediaMisses();   // art added since (the Android Games helper) shows on re-entry
    if (!mEsdeLoaded || mEsdeSetName.empty()) return;
    if (!esdeHasSys(sysIdx)) return;
    // The chosen set failed to load, or is missing (OA-37), and the default stands in for it
    // (ensureEsdeTheme): the stand-in's key is used below.
    const bool standIn = mEsdeDocKey.set == kEsdeDefaultSet && mEsdeSetName != kEsdeDefaultSet;
    std::string dir = esdeSetDir(mEsdeSetName);
    if (dir.empty() && !standIn) {   // the chosen set went while it was up (OA-37): the default comes in
        if (mEsdeMissingSet.empty()) esdeMissingSetRecheck("focused system reparse");
        return;
    }
    const auto& s = esdeSys(sysIdx);
    std::string sysTheme = esdeArtSystemName(s.romDir, s.shortname);
    std::string sysName = esdeShownName(s);
    char fs[PROPERTY_VALUE_MAX] = {0}, cs[PROPERTY_VALUE_MAX] = {0}, va[PROPERTY_VALUE_MAX] = {0};
    char ar[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.fontsize", fs, "");
    property_get("persist.gammaos.nano.esde.colorscheme", cs, "");
    property_get("persist.gammaos.nano.esde.variant", va, "");
    property_get("persist.gammaos.nano.esde.aspectratio", ar, "automatic");
    float aspect = mHeight > 0 ? (float)mWidth / (float)mHeight : 1.7778f;
    // Resolve this system's noMedia/noVideos variant trigger up front (capabilities are already
    // parsed from the prior load), so a media-less system reparses straight into its fallback
    // variant instead of the selected one - matching ES-DE's per-system ViewController scan.
    std::string eff = esdeVariantFor(va, sysIdx, sysTheme);
    EsdeBuildKey key;
    key.set = mEsdeSetName; key.dir = dir; key.selVariant = va; key.variant = eff;
    key.colorScheme = cs; key.aspectRatio = ar; key.fontSize = fs; key.locale = mEsdeDoc.locale();
    key.sysTheme = sysTheme; key.sysName = sysName; key.aspect = aspect;
    if (standIn) {   // its own options, and its variant trigger for this system (as ensureEsdeTheme's)
        key.set = mEsdeDocKey.set; key.dir = mEsdeDocKey.dir;
        key.selVariant = mEsdeDocKey.selVariant;
        key.variant = esdeEffectiveVariant(key.selVariant, sysIdx);
        key.colorScheme = mEsdeDocKey.colorScheme; key.aspectRatio = mEsdeDocKey.aspectRatio;
        key.fontSize = mEsdeDocKey.fontSize;
    }
    // Measured ~11-16 ms on the A133P (XML re-parse only, no texture decode); it runs once when
    // the carousel settles on a new system, not per frame, so a brief settle-time cost is fine.
    // The first resolve after a load (or a storage recheck) keeps the doc just built when it was
    // built from these same inputs.
    const bool first = mEsdeLoadedSysIdx < 0;
    const bool ok = (first && mEsdeDoc.valid() && key == mEsdeDocKey) || esdeBuildTheme(key, "system");
    if (first && mEsdeMissingSet.empty()) esdePredictRecord("foc", &key);
    if (ok) {
        mEsdeRepSysTheme = sysTheme;
        mEsdeLoadedSysIdx = sysIdx;
        // The carousel rests on it: the names of its games, before the list opens.
        if (sysIdx >= 0 && sysIdx < (int)mXmbSystems.size()) foreseeText(nanofont::scriptsIn(mXmbSystems[sysIdx].displayNames));
    }
}

// Whether the ES-DE home shows Applications or Recently Played: its switch in Game Systems, on by default.
bool NanoMenu::esdePlatformShown(int id) const {
    if (id == nanoesdeplatforms::kApps && !nanoplat::get().has(nanoplat::Cap::Applications)) return false;
    return property_get_bool(esdePlatformSwitch(id), true);
}

const char* NanoMenu::esdePlatformSwitch(int id) {
    return id == nanoesdeplatforms::kApps ? "persist.gammaos.nano.esde.apps" : "persist.gammaos.nano.esde.recent";
}

// The games of Recently Played, read again only when the list played, the library or a game's place in it
// changed, and not under a launch, whose game and return place are the rows on the screen. OPEN: its game list is
// open, and the highlight stays on its game.
void NanoMenu::esdeRefreshRecent(bool open) {
    if (mWaitForRelease || mLaunchFadeStart != 0 || (mOverlayMode && mOverlayLaunchPending)) return;
    std::vector<std::string>& roms = mEsdeExtra[nanoesdeplatforms::kRecent - nanoesdeplatforms::kApps].roms;
    if (!mEsdeRecent.stale(mXmbSystems, mXmbRecent, roms)) return;
    const std::vector<std::string> before = roms;
    mEsdeRecent.update(mXmbSystems, mXmbRecent, [this](const XmbRecentEntry& re) { return recentSystemIndex(re); },
                       [](const std::string& a, const std::string& b) { return sameFile(a, b); }, &roms);
    if (roms == before) return;
    // The names and favourites of a system that came after the prefetch (a card put in).
    if (mEsdeGlPrefetched) {
        int s = -1, g = -1;
        std::set<int> of;
        for (int row = 0; row < (int)roms.size(); row++)
            if (mEsdeRecent.at(mXmbSystems, roms, row, &s, &g) && of.insert(s).second) esdeEnsureGamelistLoaded(s, kGlPrefetch);
    }
    if (open) mEsdeGameSel = listmove::Moved(before, roms).highlight(mEsdeGameSel);
    // Another game has the art the theme's variant is chosen by.
    if (mEsdeLoadedSysIdx == nanoesdeplatforms::kRecent) mEsdeLoadedSysIdx = -1;
}

bool NanoMenu::esdeRowGame(int row, int* sysIdx, int* gameIdx) const {
    const int id = esdeFocused();
    if (id == nanoesdeplatforms::kRecent) return mEsdeRecent.at(mXmbSystems, esdeSys(id).roms, row, sysIdx, gameIdx);
    if (id < 0 || row < 0 || row >= (int)esdeSys(id).roms.size()) return false;
    *sysIdx = id;
    *gameIdx = row;
    return true;
}

int NanoMenu::esdeFocusedLibrarySystem() const {
    const int id = esdeFocused();
    if (!nanoesdeplatforms::isExtra(id)) return id;
    int s = -1, g = -1;
    return esdeRowGame(mEsdeGameSel, &s, &g) ? s : -1;
}

// The platforms list: the library's systems that are on and have games, then Applications and Recently
// Played. Rebuilt into a reused member vector so there is no per-frame allocation after warmup.
bool NanoMenu::esdeThemeSortsByRelease() const {
    const std::string& set = mEsdeDocKey.set.empty() ? mEsdeSetName : mEsdeDocKey.set;
    return set == nanoesdeplatforms::kTilesSet || set == "colorful-simplified-es-de";
}

void NanoMenu::esdeRebuildSysList() {
    // Remember the selected SYSTEM (not its index) so it survives the reorder below.
    int selSys = (mEsdeSysSel >= 0 && mEsdeSysSel < (int)mEsdeSysList.size())
                     ? mEsdeSysList[mEsdeSysSel] : -1;
    // Pair each visible system with its ES-DE sort key so the key (a linear-scan fullName lookup) is
    // computed once per system, not once per comparison. ES-DE orders the system carousel
    // alphabetically by the es_systems.xml full name, upper-cased (SystemData::sortSystems sorts by
    // sortName, which defaults to fullName, then by fullName). nano's mXmbSystems keeps the user's
    // game-systems order and must never be reordered, so the view's index list is sorted to match.
    std::vector<std::pair<std::string, int>> keyed;
    for (int i = 0; i < (int)mXmbSystems.size(); i++) {
        if (!mXmbSystems[i].enabled || mXmbSystems[i].roms.empty()) continue;
        const auto& s = mXmbSystems[i];
        std::string full = esdeSystemFullName(esdeThemeSystemName(s.romDir, s.shortname));
        if (full.empty()) full = s.name;
        for (auto& ch : full) ch = (char)toupper((unsigned char)ch);
        keyed.emplace_back(std::move(full), i);
    }
    // By release year or by name: the Platform Sort row, else the theme (owner, 2026-12-31).
    char sort[PROPERTY_VALUE_MAX] = {0};
    property_get(nanoesdeplatforms::kSortProp, sort, "");
    const bool byRelease = nanoesdeplatforms::byReleaseYear(sort, esdeThemeSortsByRelease());
    if (!byRelease)
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const std::pair<std::string, int>& a, const std::pair<std::string, int>& b) {
                             return a.first < b.first;
                         });
    mEsdeSysList.clear();
    for (auto& kv : keyed) mEsdeSysList.push_back(kv.second);
    esdeRefreshRecent(selSys == nanoesdeplatforms::kRecent && mEsdeInGamelist);
    nanoesdeplatforms::append(&mEsdeSysList, esdePlatformShown(nanoesdeplatforms::kApps),
                              esdePlatformShown(nanoesdeplatforms::kRecent)
                                  && !esdeSys(nanoesdeplatforms::kRecent).roms.empty());
    if (byRelease)
        nanoesdeplatforms::orderByRelease(
            &mEsdeSysList,
            [this](int i) { return mXmbSystems[i].romDir == nanoseam::featuredSystemDir(); },
            [this](int i) {
                const auto& s = mXmbSystems[i];
                const int y = android::esdesys::esdeSystemReleaseYear(android::esdesys::esdeArtSystemName(s.romDir, s.shortname));
                return y ? y : nanoesdeplatforms::kNoYear;
            },
            [&keyed](int i) {
                for (const auto& kv : keyed)
                    if (kv.second == i) return kv.first;
                return std::string();
            });
    // Re-point the cursor at the same system after the reorder.
    if (selSys >= 0)
        for (int i = 0; i < (int)mEsdeSysList.size(); i++)
            if (mEsdeSysList[i] == selSys) { mEsdeSysSel = i; break; }
    if (nanoesdeplatforms::isExtra(selSys) && esdeFocused() != selSys) {   // switched off, or its last game left
        mEsdeSysSel = std::max(0, (int)mEsdeSysList.size() - 1);
        mEsdeGameSel = 0;
        if (!esdeSplit()) mEsdeInGamelist = false;   // its list was open: back to the platforms
    }
    if (mEsdeSysSel >= (int)mEsdeSysList.size() || mEsdeSysSel < 0) mEsdeSysSel = 0;
    // Applications has no game list; only the panel beside a monitor's platforms list stays on it.
    if (esdeFocused() == nanoesdeplatforms::kApps && !esdeSplit()) mEsdeInGamelist = false;
    // Clamp the game cursor too: a rescan can shrink the selected system's rom list.
    if (!mEsdeSysList.empty()) {
        int gn = (int)esdeSys(esdeFocused()).roms.size();
        if (mEsdeGameSel >= gn) mEsdeGameSel = gn > 0 ? gn - 1 : 0;
        if (mEsdeGameSel < 0) mEsdeGameSel = 0;
    }
    // Debug/testing aid: persist.gammaos.nano.esde.gotosys=<system internal name> jumps straight into
    // that system's gamelist once per process, so a control A/B needs no (flaky) dpad navigation.
    // Empty = off. Applied once so manual navigation still works afterwards.
    if (!mEsdeGotoDone && !mEsdeSysList.empty()) {
        char go[PROPERTY_VALUE_MAX] = {0};
        property_get("persist.gammaos.nano.esde.gotosys", go, "");
        if (go[0]) {
            std::string want = go;
            for (int i = 0; i < (int)mEsdeSysList.size(); i++) {
                const auto& s = esdeSys(mEsdeSysList[i]);
                std::string sn = esdeThemeSystemName(s.romDir, s.shortname);
                if (sn == want) {
                    mEsdeSysSel = i; mEsdeInGamelist = true; mEsdeGameSel = 0;
                    mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f;
                    mEsdeOtherViewAnim = EsdeViewAnim();
                    mEsdeGridAnimDur = 0.0f; mEsdeGridTransFactor = 1.0f;
                    break;
                }
            }
        }
        mEsdeGotoDone = true;
    }
    if (mEsdeReturnReadMs == 0 && !mEsdeSysList.empty()) {
        mEsdeReturnReadMs = (int64_t)android::uptimeMillis();
        char v[PROPERTY_VALUE_MAX] = {0};
        property_get("sys.gammaos.nano.esde_return", v, "");
        if (v[0]) property_set("sys.gammaos.nano.esde_return", "");   // one-shot
        mEsdeReturn = v;
        // A fresh start has no place to go back to: a Startup Menu system's games open, by the same rules.
        if (mEsdeReturn.empty() && !mOverlayMode && mLastPressMs == 0) {
            property_get("persist.gammaos.nano.boot_to", v, "");
            if (strncmp(v, "sys:", 4) == 0) mEsdeReturn = std::string(v + 4) + "|1|";
        }
        mEsdeHadReturn = !mEsdeReturn.empty();
    }
    // Recently Played is where a fresh home starts, also when the library brings it in later.
    if (esdeThemeSortsByRelease() && mLastPressMs == 0 && !mEsdeHadReturn && !mEsdeInGamelist) {
        const int at = nanoesdeplatforms::startPlace(mEsdeSysList);
        if (at >= 0 && at != mEsdeSysSel) {
            mEsdeSysSel = at;
            mEsdeGameSel = 0;
            mEsdeCamCursor = -1;   // no slide to it
            mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f;
            mDisplayDirty = true;
        }
    }
    // Retried as the library loads, for a while, and never once the user has moved.
    if (!mEsdeReturn.empty()
        && ((int64_t)android::uptimeMillis() - mEsdeReturnReadMs > 20000 || mLastPressMs > mEsdeReturnReadMs
            || esdeApplyReturn()))
        mEsdeReturn.clear();
}

void NanoMenu::esdeSaveReturnPath() {
    if (esdeFocused() < 0) return;
    const XmbSystem& s = esdeSys(esdeFocused());
    std::string v = s.id + "|" + (mEsdeInGamelist ? "1" : "0") + "|";
    if (mEsdeInGamelist && mEsdeGameSel >= 0 && mEsdeGameSel < (int)s.roms.size())
        v += nanoscraper::cacheKey(s.roms[mEsdeGameSel]);
    if (v.size() >= PROPERTY_VALUE_MAX) v.clear();
    property_set("sys.gammaos.nano.esde_return", v.c_str());
}

bool NanoMenu::esdeApplyReturn() {
    const size_t a = mEsdeReturn.find('|'), b = a == std::string::npos ? a : mEsdeReturn.find('|', a + 1);
    if (b == std::string::npos) return true;   // malformed: drop it
    const std::string id = mEsdeReturn.substr(0, a);
    const bool gamelist = mEsdeReturn.compare(a + 1, b - a - 1, "1") == 0;
    const std::string rom = mEsdeReturn.substr(b + 1);
    for (int i = 0; i < (int)mEsdeSysList.size(); i++) {
        const XmbSystem& s = esdeSys(mEsdeSysList[i]);
        if (s.id != id) continue;
        int sel = 0;
        bool found = rom.empty();
        for (int r = 0; r < (int)s.roms.size() && !found; r++)
            if (nanoscraper::cacheKey(s.roms[r]) == rom) { sel = r; found = true; }
        if (mEsdeSysSel != i || mEsdeInGamelist != gamelist || mEsdeGameSel != sel) {
            mEsdeSysSel = i;
            mEsdeInGamelist = gamelist;
            mEsdeGameSel = sel;
            mEsdeCamCursor = -1;   // snap the carousel instead of sliding to it
            mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f;
            mEsdeOtherViewAnim = EsdeViewAnim();
            mEsdeGridAnimDur = 0.0f; mEsdeGridTransFactor = 1.0f;
            mDisplayDirty = true;
        }
        return found;   // not yet: the game list may still be loading
    }
    return false;   // the system is not in the library yet
}

// Decode a standard base64 string (RFC 4648) into raw bytes, skipping any whitespace/newlines.
// Used for SVGs whose only content is an embedded <image href="data:image/...;base64,..."> raster.
static std::vector<unsigned char> esdeBase64Decode(const char* s, size_t n) {
    int8_t T[256];
    for (int i = 0; i < 256; i++) T[i] = -1;
    static const char* A =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; i++) T[(unsigned char)A[i]] = (int8_t)i;
    std::vector<unsigned char> out;
    out.reserve(n * 3 / 4 + 3);
    uint32_t val = 0;   // only its low bits are read; a signed one would overflow
    int bits = -8;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '=') break;
        int8_t d = T[c];
        if (d < 0) continue;                       // skip newlines/whitespace/invalid
        val = (val << 6) | (uint32_t)d; bits += 6;
        if (bits >= 0) { out.push_back((unsigned char)((val >> bits) & 0xFF)); bits -= 8; }
    }
    return out;
}

// ---------------------------------------------------------------- theme-art decode workers
//
// Theme art is decoded off the render thread: esdeArtTex queues the file, a small pool decodes it
// into a tight RGBA buffer (AImageDecoder / stb_image / libpng / nanosvg; no GL on the workers) and
// the render thread uploads finished buffers, at most mEsdeDecodeBudget per frame. A raster is
// decoded at the size it is drawn (the cover-fit of the requested box, never above native or the
// 2048 texture cap); mEsdePngDims keeps the NATIVE size, which layout uses.

namespace {

struct EsdeArtPixels {
    std::vector<unsigned char> rgba;   // tight RGBA, texW x texH; empty when the decode failed
    int texW = 0, texH = 0;
    int nativeW = 0, nativeH = 0;      // raster: the source size
    int outW = 0, outH = 0;            // SVG: the contain-fit size in the box
};

constexpr int kEsdeTexCap = 2048;      // GLES2 texture cap of the weakest supported Mali

// The texture size for a sw x sh raster drawn into boxW x boxH. Cover-fit, so the contain, stretch
// (<size>) and cover (cropSize, imageFit) draws of the one cached texture are all at least 1:1; the
// long side is rounded up to 16 px. A power-of-two source stays a power of two, as tiled art is drawn
// with GL_REPEAT.
void esdeArtTargetSize(int sw, int sh, int boxW, int boxH, int* tw, int* th) {
    *tw = sw; *th = sh;
    if (sw < 1 || sh < 1 || boxW < 1 || boxH < 1) return;
    const float capS = std::min(1.0f, std::min((float)kEsdeTexCap / sw, (float)kEsdeTexCap / sh));
    const float s = std::min(capS, std::max((float)boxW / sw, (float)boxH / sh));
    if (s >= 1.0f) return;
    if ((sw & (sw - 1)) == 0 && (sh & (sh - 1)) == 0) {
        const int needW = (int)ceilf(sw * s), needH = (int)ceilf(sh * s);
        int w = sw, h = sh;
        while ((w > 1 || h > 1) && std::max(1, w / 2) >= needW && std::max(1, h / 2) >= needH) {
            w = std::max(1, w / 2); h = std::max(1, h / 2);
        }
        *tw = w; *th = h;
        return;
    }
    const int longN = std::max(sw, sh);
    const int capLong = std::max(1, (int)floorf(longN * capS));
    int longT = ((int)ceilf(longN * s) + 15) & ~15;
    longT = std::max(1, std::min(longT, capLong));
    if (longT >= longN) return;
    const float k = (float)longT / (float)longN;
    *tw = std::max(1, (int)lroundf(sw * k));
    *th = std::max(1, (int)lroundf(sh * k));
}

// Area-average downscale of straight-alpha RGBA, colour weighted by alpha so transparent texels do
// not darken the edges.
void esdeArtDownscale(const unsigned char* src, int sw, int sh, int dw, int dh, std::vector<unsigned char>* dst) {
    dst->assign((size_t)dw * dh * 4, 0);
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((int64_t)y * sh / dh), y1 = (int)((int64_t)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((int64_t)x * sw / dw), x1 = (int)((int64_t)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            uint64_t r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int yy = y0; yy < y1 && yy < sh; yy++) {
                const unsigned char* p = src + ((size_t)yy * sw + x0) * 4;
                for (int xx = x0; xx < x1 && xx < sw; xx++, p += 4) {
                    r += (uint64_t)p[0] * p[3]; g += (uint64_t)p[1] * p[3]; b += (uint64_t)p[2] * p[3];
                    a += p[3]; n++;
                }
            }
            unsigned char* d = dst->data() + ((size_t)y * dw + x) * 4;
            if (a) { d[0] = (unsigned char)(r / a); d[1] = (unsigned char)(g / a); d[2] = (unsigned char)(b / a); }
            d[3] = n ? (unsigned char)(a / n) : 0;
        }
    }
}

// Fit a decoded sw x sh buffer to the target size for the box and hand it over.
void esdeArtFinish(std::vector<unsigned char>&& px, int sw, int sh, int nativeW, int nativeH,
                   int boxW, int boxH, EsdeArtPixels* out) {
    int tw, th;
    esdeArtTargetSize(nativeW, nativeH, boxW, boxH, &tw, &th);
    out->nativeW = nativeW; out->nativeH = nativeH;
    if (sw > tw || sh > th) {
        esdeArtDownscale(px.data(), sw, sh, tw, th, &out->rgba);
        out->texW = tw; out->texH = th;
    } else {
        out->rgba = std::move(px);
        out->texW = sw; out->texH = sh;
    }
}

// AImageDecoder: webp/gif/heif/avif/png/jpg/bmp. WebP scales to any size on decode; JPEG and PNG
// only sample (straight alpha cannot be matrix-scaled), so they decode at the nearest sampled size
// at or above the target and are box-filtered down here.
bool esdeArtDecodeAid(const char* path, int boxW, int boxH, EsdeArtPixels* out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromFd(fd, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) { close(fd); return false; }
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    const int sw = AImageDecoderHeaderInfo_getWidth(hi), sh = AImageDecoderHeaderInfo_getHeight(hi);
    if (sw < 1 || sh < 1) { AImageDecoder_delete(dec); close(fd); return false; }
    AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    int tw, th;
    esdeArtTargetSize(sw, sh, boxW, boxH, &tw, &th);
    int dw = sw, dh = sh;
    if (tw != sw || th != sh) {
        if (AImageDecoder_setTargetSize(dec, tw, th) == ANDROID_IMAGE_DECODER_SUCCESS) {
            dw = tw; dh = th;
        } else {
            int bw = sw, bh = sh;
            for (int s = 2; s <= 16; s++) {
                int w = 0, h = 0;
                if (AImageDecoder_computeSampledSize(dec, s, &w, &h) != ANDROID_IMAGE_DECODER_SUCCESS) break;
                if (w < tw || h < th) break;
                bw = w; bh = h;
            }
            if ((bw != sw || bh != sh) && AImageDecoder_setTargetSize(dec, bw, bh) == ANDROID_IMAGE_DECODER_SUCCESS) {
                dw = bw; dh = bh;
            }
        }
    }
    if (!nanoimage::sizeOk(dw, dh)) { AImageDecoder_delete(dec); close(fd); return false; }
    const size_t stride = AImageDecoder_getMinimumStride(dec);
    std::vector<unsigned char> buf(stride * (size_t)dh);
    const int rc = AImageDecoder_decodeImage(dec, buf.data(), stride, buf.size());
    AImageDecoder_delete(dec);
    close(fd);
    if (rc != ANDROID_IMAGE_DECODER_SUCCESS) return false;
    if (stride != (size_t)dw * 4) {
        std::vector<unsigned char> tight((size_t)dw * dh * 4);
        for (int y = 0; y < dh; y++) memcpy(&tight[(size_t)y * dw * 4], &buf[(size_t)y * stride], (size_t)dw * 4);
        buf.swap(tight);
    }
    esdeArtFinish(std::move(buf), dw, dh, sw, sh, boxW, boxH, out);
    return true;
}

bool esdeArtDecodeStb(const char* path, int boxW, int boxH, EsdeArtPixels* out) {
    int w = 0, h = 0;
    unsigned char* px = nanoimage::loadRgba(path, &w, &h);
    if (!px || w < 1 || h < 1) { if (px) stbi_image_free(px); return false; }
    std::vector<unsigned char> buf(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    esdeArtFinish(std::move(buf), w, h, w, h, boxW, boxH, out);
    return true;
}

// libpng, with the same expansions as loadColorIconTexAbs.
bool esdeArtDecodePng(const char* path, int boxW, int boxH, EsdeArtPixels* out) {
    FILE* fp = fopen(path, "rbe");
    if (!fp) return false;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) { fclose(fp); return false; }
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); fclose(fp); return false; }
    std::vector<unsigned char> pixels;
    std::vector<png_bytep> rows;
    if (setjmp(png_jmpbuf(png))) { png_destroy_read_struct(&png, &info, nullptr); fclose(fp); return false; }
    png_init_io(png, fp);
    png_read_info(png, info);
    const int w = (int)png_get_image_width(png, info), h = (int)png_get_image_height(png, info);
    const int color = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
    if (!nanoimage::sizeOk(w, h)) { png_destroy_read_struct(&png, &info, nullptr); fclose(fp); return false; }
    if (depth == 16) png_set_strip_16(png);
    if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (color == PNG_COLOR_TYPE_RGB || color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    const size_t rowbytes = png_get_rowbytes(png, info);
    if (rowbytes != (size_t)w * 4) { png_destroy_read_struct(&png, &info, nullptr); fclose(fp); return false; }
    pixels.resize(rowbytes * (size_t)h);
    rows.resize((size_t)h);
    for (int y = 0; y < h; y++) rows[(size_t)y] = pixels.data() + (size_t)y * rowbytes;
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(fp);
    esdeArtFinish(std::move(pixels), w, h, w, h, boxW, boxH, out);
    return true;
}

bool esdeArtDecodeRaster(const std::string& path, int boxW, int boxH, EsdeArtPixels* out) {
    auto isExt = [&](const char* e) {
        size_t n = strlen(e);
        return path.size() > n && strcasecmp(path.c_str() + path.size() - n, e) == 0;
    };
    const char* p = path.c_str();
    bool ok;
    if (isExt(".png")) ok = esdeArtDecodePng(p, boxW, boxH, out);
    else if (isExt(".jpg") || isExt(".jpeg") || isExt(".bmp")) ok = esdeArtDecodeStb(p, boxW, boxH, out);
    else ok = esdeArtDecodeAid(p, boxW, boxH, out);
    // Universal fallbacks, as before: AImageDecoder, then stb, then libpng.
    if (!ok) ok = esdeArtDecodeAid(p, boxW, boxH, out);
    if (!ok) ok = esdeArtDecodeStb(p, boxW, boxH, out);
    if (!ok) ok = esdeArtDecodePng(p, boxW, boxH, out);
    return ok;
}

// The CPU half of esdeRasterSvg: the SVG rasterised (or its embedded raster decoded) into RGBA plus
// its contain-fit size in the box.
bool esdeArtRasterSvgCpu(const std::string& path, int boxW, int boxH, EsdeArtPixels* out) {
    bool ok = false;
    NSVGimage* img = nsvgParseFromFile(path.c_str(), "px", 96.0f);
    // nanosvg ignores <image> elements, so an SVG that is only a wrapper around an embedded raster
    // (ps5-menu's icon-controller.svg is a <use> of an <image href="data:image/png;base64,...">)
    // parses with a valid viewBox but ZERO vector shapes and would rasterize to a transparent quad.
    // Decode the embedded PNG and fit it into the box instead, so the icon shows like the real app.
    if (img && img->width > 0.5f && img->height > 0.5f && img->shapes == nullptr) {
        FILE* f = fopen(path.c_str(), "rbe");
        if (f) {
            fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
            std::string txt;
            if (sz > 0 && sz <= nanoimage::kMaxFileBytes) { txt.resize((size_t)sz); if (fread(&txt[0], 1, (size_t)sz, f) != (size_t)sz) txt.clear(); }
            fclose(f);
            size_t dp = txt.find("data:image/");
            size_t bp = dp == std::string::npos ? std::string::npos : txt.find("base64,", dp);
            if (bp != std::string::npos) {
                bp += 7;
                size_t ep = txt.find_first_of("\"'", bp);
                if (ep == std::string::npos) ep = txt.size();
                std::vector<unsigned char> raw = esdeBase64Decode(txt.c_str() + bp, ep - bp);
                int pw = 0, ph = 0;
                unsigned char* px = nanoimage::loadRgba(raw.data(), raw.size(), &pw, &ph);
                if (px && pw > 0 && ph > 0) {
                    // Fit the SVG viewBox (the layout box the theme sized the icon to) into the target
                    // box; the embedded raster fills that viewBox via its <use> transform.
                    float s = (float)boxW / img->width, sy = (float)boxH / img->height;
                    if (sy < s) s = sy;
                    out->outW = std::max(1, (int)(img->width * s + 0.5f));
                    out->outH = std::max(1, (int)(img->height * s + 0.5f));
                    // At the size it is drawn, like the other pictures.
                    esdeArtFinish(std::vector<unsigned char>(px, px + (size_t)pw * ph * 4), pw, ph, pw, ph,
                                  out->outW, out->outH, out);
                    ok = true;
                }
                if (px) stbi_image_free(px);
            }
        }
    } else if (img && img->width > 0.5f && img->height > 0.5f) {
        float s = (float)boxW / img->width;
        float sy = (float)boxH / img->height;
        if (sy < s) s = sy;                                  // aspect-fit
        const int ow = std::max(1, (int)(img->width * s + 0.5f));
        const int oh = std::max(1, (int)(img->height * s + 0.5f));
        NSVGrasterizer* rast = nsvgCreateRasterizer();
        if (rast) {
            out->rgba.assign((size_t)ow * oh * 4, 0);
            nsvgRasterize(rast, img, 0.0f, 0.0f, s, out->rgba.data(), ow, oh, ow * 4);
            nsvgDeleteRasterizer(rast);
            out->texW = out->outW = ow;
            out->texH = out->outH = oh;
            ok = true;
        }
    }
    if (img) nsvgDelete(img);
    return ok;
}

GLuint esdeArtUpload(const unsigned char* px, int w, int h) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return tex;
}

}  // namespace

struct NanoMenu::EsdeArtResult {
    std::string key;
    uint64_t ticket = 0;
    bool svg = false;
    bool cancelled = false;   // dropped from a full queue before it was decoded
    EsdeArtPixels px;
};

// Newest request first (the focused carousel item is drawn last). The queue and the finished
// results are bounded; a full queue drops its oldest job, reported as cancelled so the render thread
// asks again if it still draws it. cancelAll bumps the epoch, so a decode already running when the
// cache was cleared is thrown away instead of delivered.
struct NanoMenu::EsdeArtPool {
    struct Job { std::string key, path; uint64_t ticket = 0; bool svg = false; bool trim = false;
                 int boxW = 0, boxH = 0; };
    static constexpr size_t kMaxQueued = 64;
    const size_t kMaxDoneBytes = esdeArtDoneBudget();

    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::vector<EsdeArtResult> done;
    size_t doneBytes = 0;
    uint64_t epoch = 0;
    bool stop = false;
    std::vector<std::thread> threads;
    std::atomic<int> decodes{0};
    std::atomic<int64_t> decodeUs{0};

    explicit EsdeArtPool(int n) {
        for (int i = 0; i < n; i++) threads.emplace_back([this] { run(); });
    }
    ~EsdeArtPool() {
        {
            std::lock_guard<std::mutex> lk(mu);
            stop = true;
            queue.clear();
            done.clear();
        }
        cv.notify_all();
        for (auto& t : threads) if (t.joinable()) t.join();
    }
    void submit(Job&& j) {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (queue.size() >= kMaxQueued) {
                EsdeArtResult c;
                c.key = std::move(queue.front().key);
                c.ticket = queue.front().ticket;
                c.cancelled = true;
                done.push_back(std::move(c));
                queue.pop_front();
            }
            queue.push_back(std::move(j));
        }
        cv.notify_all();
    }
    void cancelAll() {
        {
            std::lock_guard<std::mutex> lk(mu);
            queue.clear();
            done.clear();
            doneBytes = 0;
            epoch++;
        }
        cv.notify_all();
    }
    bool take(const std::string& key, uint64_t ticket, EsdeArtResult* out) {
        std::lock_guard<std::mutex> lk(mu);
        for (size_t i = 0; i < done.size(); i++) {
            if (done[i].ticket != ticket || done[i].key != key) continue;
            doneBytes -= done[i].px.rgba.size();
            *out = std::move(done[i]);
            done.erase(done.begin() + (long)i);
            cv.notify_all();
            return true;
        }
        return false;
    }
    // Hand back the results `live` still wants (at most maxUploads that carry pixels; cancelled
    // notes always) and drop the ones it does not.
    template <typename Live>
    void drain(int maxUploads, Live live, std::vector<EsdeArtResult>* out) {
        std::lock_guard<std::mutex> lk(mu);
        size_t w = 0;
        for (size_t i = 0; i < done.size(); i++) {
            EsdeArtResult& r = done[i];
            const bool want = live(r);
            if (want && (r.cancelled || r.px.rgba.empty() || maxUploads > 0)) {
                if (!r.cancelled && !r.px.rgba.empty()) maxUploads--;
                doneBytes -= r.px.rgba.size();
                out->push_back(std::move(r));
            } else if (!want) {
                doneBytes -= r.px.rgba.size();
            } else {
                if (w != i) done[w] = std::move(r);
                w++;
            }
        }
        done.resize(w);
        cv.notify_all();
    }
    void run() {
        // Decoders run at normal priority (not the render thread's real-time class), slightly ahead
        // of ordinary background work.
        sched_param sp{};
        pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), -4);
        pthread_setname_np(pthread_self(), "nano-esdeart");
        for (;;) {
            Job job;
            uint64_t ep;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return stop || !queue.empty(); });
                if (stop) return;
                job = std::move(queue.back());
                queue.pop_back();
                ep = epoch;
            }
            EsdeArtResult r;
            r.key = std::move(job.key);
            r.ticket = job.ticket;
            r.svg = job.svg;
            const auto t0 = std::chrono::steady_clock::now();
            bool ok = job.svg ? esdeArtRasterSvgCpu(job.path, job.boxW, job.boxH, &r.px)
                              : esdeArtDecodeRaster(job.path, job.boxW, job.boxH, &r.px);
            if (!ok) r.px = EsdeArtPixels{};
            // Trimmed art (Thimsy): the content alone is the picture, so its size is the
            // native size the fit and the upgrade check go by.
            if (ok && job.trim && esdeart::trimTransparent(&r.px.rgba, &r.px.texW, &r.px.texH)) {
                r.px.nativeW = r.px.texW;
                r.px.nativeH = r.px.texH;
            }
            decodes.fetch_add(1, std::memory_order_relaxed);
            decodeUs.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now() - t0).count(),
                               std::memory_order_relaxed);
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] {
                return stop || epoch != ep || done.empty() || doneBytes + r.px.rgba.size() <= kMaxDoneBytes;
            });
            if (stop) return;
            if (epoch != ep) continue;
            doneBytes += r.px.rgba.size();
            done.push_back(std::move(r));
        }
    }
};

void NanoMenu::esdeArtSubmit(const std::string& key, const std::string& path, bool svg, int boxW, int boxH,
                             bool upgrade, bool trim) {
    if (!mEsdeArtPool) mEsdeArtPool = std::make_shared<EsdeArtPool>((int)esdeWorkerCount());
    EsdeArtPending p;
    p.ticket = ++mEsdeArtTicket;
    p.upgrade = upgrade;
    mEsdeArtPending[key] = p;
    EsdeArtPool::Job j;
    j.key = key; j.path = path; j.ticket = p.ticket; j.svg = svg; j.trim = trim;
    j.boxW = boxW; j.boxH = boxH;
    mEsdeArtPool->submit(std::move(j));
}

// A finished decode into its cache, if it is still the request in flight for that key. A failed
// decode caches an empty entry (as the synchronous path did) so the file is not retried each frame;
// a failed upgrade keeps the texture there is.
void NanoMenu::esdeArtApply(EsdeArtResult& r) {
    auto pit = mEsdeArtPending.find(r.key);
    if (pit == mEsdeArtPending.end() || pit->second.ticket != r.ticket) return;
    const bool upgrade = pit->second.upgrade;
    mEsdeArtPending.erase(pit);
    if (r.cancelled) return;
    mDisplayDirty = true;
    GLuint tex = 0;
    if (!r.px.rgba.empty()) {
        tex = esdeArtUpload(r.px.rgba.data(), r.px.texW, r.px.texH);
        mEsdeDecodeBudget--;
    }
    if (r.svg) {
        EsdeSvg o;
        if (tex) { o.tex = tex; o.w = r.px.outW; o.h = r.px.outH; }
        auto it = mEsdeSvgCache.find(r.key);
        if (it != mEsdeSvgCache.end() && it->second.tex) glDeleteTextures(1, &it->second.tex);
        mEsdeSvgCache[r.key] = o;
        if (tex) mEsdeArtUse.made(r.key, (size_t)r.px.texW * (size_t)r.px.texH * 4);
        return;
    }
    if (r.px.nativeW > 0 && r.px.nativeH > 0) mEsdePngDims[r.key] = {r.px.nativeW, r.px.nativeH};
    auto it = mEsdeTexCache.find(r.key);
    if (upgrade && !tex) {
        if (r.px.nativeW > 0) mEsdeTexDecDims[r.key] = {r.px.nativeW, r.px.nativeH};   // stop retrying
        return;
    }
    if (it != mEsdeTexCache.end() && it->second && it->second != tex) glDeleteTextures(1, &it->second);
    mEsdeTexCache[r.key] = tex;
    if (tex) {
        mEsdeTexDecDims[r.key] = {r.px.texW, r.px.texH};
        mEsdeArtUse.made(r.key, (size_t)r.px.texW * (size_t)r.px.texH * 4);
    } else {
        mEsdeTexDecDims.erase(r.key);
        mEsdeArtUse.forget(r.key);
    }
}

// Take this key's finished decode now if this frame can still upload, so it is drawn this frame.
bool NanoMenu::esdeArtTakeNow(const std::string& key) {
    auto pit = mEsdeArtPending.find(key);
    if (pit == mEsdeArtPending.end() || !mEsdeArtPool || mEsdeDecodeBudget <= 0) return false;
    EsdeArtResult r;
    if (!mEsdeArtPool->take(key, pit->second.ticket, &r)) return false;
    esdeArtApply(r);
    return true;
}

// The key of an animation's frames in mEsdeArtUse: its file, which a still of it has too.
static const std::string kAnimUse = "\x1f" "frames";

// The pictures not drawn for the longest go once all take more than the limit (NanoEsdeArt.h).
void NanoMenu::esdeArtTrim() {
    static const long kMemKb = menumemory::kbOf(menumemory::readAll("/proc/meminfo"), "MemTotal");
    static const int kSetMb = property_get_int32("persist.gammaos.nano.art_mb", 0);
    mEsdeArtUse.limit(kSetMb > 0 ? (size_t)kSetMb << 20 : esdeart::Use::limitFor(kMemKb, mWidth, mHeight));
    esdeArtDelete(mEsdeArtUse.over());
}

void NanoMenu::esdeArtDelete(const std::vector<std::string>& keys) {
    for (const std::string& key : keys) {
        const size_t n = kAnimUse.size();
        if (key.size() > n && key.compare(key.size() - n, n, kAnimUse) == 0) {
            auto a = mEsdeAnimCache.find(key.substr(0, key.size() - n));
            if (a == mEsdeAnimCache.end()) continue;
            for (GLuint t : a->second.frames) if (t) glDeleteTextures(1, &t);
            mEsdeAnimCache.erase(a);
            continue;
        }
        auto s = mEsdeSvgCache.find(key);
        if (s != mEsdeSvgCache.end()) {
            if (s->second.tex) glDeleteTextures(1, &s->second.tex);
            mEsdeSvgCache.erase(s);
        }
        auto t = mEsdeTexCache.find(key);
        if (t != mEsdeTexCache.end()) {
            if (t->second) glDeleteTextures(1, &t->second);
            mEsdeTexCache.erase(t);
        }
        mEsdePngDims.erase(key);
        esdeArtForget(key);
    }
}

// Once per frame: upload what finished (upgrades are swapped in only here, at the frame start, so no
// texture a caller already holds this frame is deleted under it) and drop stale results.
void NanoMenu::esdeArtPump() {
    esdeArtTrim();
    if (!mEsdeArtPool) return;
    std::vector<EsdeArtResult> got;
    mEsdeArtPool->drain(mEsdeDecodeBudget, [this](const EsdeArtResult& r) {
        auto pit = mEsdeArtPending.find(r.key);
        return pit != mEsdeArtPending.end() && pit->second.ticket == r.ticket;
    }, &got);
    for (auto& r : got) esdeArtApply(r);
}

// Every cache was cleared (theme switch, GPU park): nothing in flight may land in the new caches.
void NanoMenu::esdeArtCancelAll() {
    mEsdeArtPending.clear();
    mEsdeTexDecDims.clear();
    mEsdeArtPendingFrame = 0;
    if (mEsdeArtPool) mEsdeArtPool->cancelAll();
}

// One file was replaced or deleted: a decode of the old one still running must not be cached.
void NanoMenu::esdeArtForget(const std::string& path) {
    mEsdeArtPending.erase(path);
    mEsdeTexDecDims.erase(path);
    mEsdeArtUse.forget(path);
    const std::string trimmed = path + "\x1f" "trim";   // the same picture trimmed (esdeArtTex)
    mEsdeArtPending.erase(trimmed);
    mEsdeTexDecDims.erase(trimmed);
    mEsdeArtUse.forget(trimmed);
}

void NanoMenu::esdeArtStats(int* decodes, int64_t* decodeMs) const {
    *decodes = mEsdeArtPool ? mEsdeArtPool->decodes.load(std::memory_order_relaxed) : 0;
    *decodeMs = mEsdeArtPool ? mEsdeArtPool->decodeUs.load(std::memory_order_relaxed) / 1000 : 0;
}

// An SVG file (theme logo / console art) as a texture made to fit texW x texH, cached under "path@WxH",
// and the size it is drawn at to fit boxW x boxH. Every size is rasterised on a decode worker. For the
// first of a file the call returns pending meanwhile; for a further one it returns the nearest size there
// is, so the art never blinks out. Returns {0,0,0} for a file that cannot be drawn (the caller then skips
// the element).
NanoMenu::EsdeSvg NanoMenu::esdeRasterSvg(const std::string& path, int boxW, int boxH, int texW, int texH) {
    // Cap the raster so a large element cannot spike VRAM/CPU, but only at the panel size (a themed
    // box never sensibly exceeds the screen) bounded by the GLES2 max texture size. A fixed 512 cap
    // shrank wide logos - ABN's system-logo box is 0.65*screenW (666px on 1024x768), so a 512 cap
    // contain-fit the logo far narrower than ES-DE, which fits the full maxSize box.
    const int capW = mWidth > 0 ? std::min(mWidth, 2048) : 2048;
    const int capH = mHeight > 0 ? std::min(mHeight, 2048) : 2048;
    boxW = std::min(std::max(boxW, 1), capW);
    boxH = std::min(std::max(boxH, 1), capH);
    texW = std::min(std::max(texW, 1), capW);
    texH = std::min(std::max(texH, 1), capH);
    auto fitted = [&](const std::string& key, EsdeSvg s) {
        mEsdeArtUse.drawn(key);
        const std::pair<int, int> d = esdeart::fit(s.w, s.h, boxW, boxH);
        s.w = d.first; s.h = d.second;
        return s;
    };
    const std::string key = path + "@" + std::to_string(texW) + "x" + std::to_string(texH);
    auto it = mEsdeSvgCache.find(key);
    if (it == mEsdeSvgCache.end() && esdeArtTakeNow(key)) it = mEsdeSvgCache.find(key);
    if (it != mEsdeSvgCache.end() && it->second.tex) {
        if (texW != boxW || texH != boxH) return fitted(key, it->second);
        mEsdeArtUse.drawn(key);
        return it->second;
    }

    // The nearest of the other sizes. A size that failed is not tried again, nor is a file of which only
    // failures are known.
    const std::string pre = path + "@";
    auto best = mEsdeSvgCache.end();
    bool known = false;
    for (auto o = mEsdeSvgCache.lower_bound(pre);
         o != mEsdeSvgCache.end() && o->first.compare(0, pre.size(), pre) == 0; ++o) {
        known = true;
        if (o->second.tex && esdeart::standsInBetter(o->second.w, best == mEsdeSvgCache.end() ? 0 : best->second.w, texW))
            best = o;
    }
    if (known && best == mEsdeSvgCache.end()) return EsdeSvg{};
    if (it == mEsdeSvgCache.end()) {
        bool inFlight = false;
        for (const auto& kv : mEsdeArtPending)
            if (kv.first.compare(0, pre.size(), pre) == 0) { inFlight = true; break; }
        if (!inFlight) esdeArtSubmit(key, path, /*svg=*/true, texW, texH, false);
        mEsdeWantsFastFrame = true;
        mDisplayDirty = true;
    }
    if (best != mEsdeSvgCache.end()) return fitted(best->first, best->second);
    mEsdeArtPendingFrame++;
    EsdeSvg p;
    p.pending = true;
    return p;
}

// Substitute the ${system.*} placeholders (left raw by the parser) with a system's values.
std::string NanoMenu::esdeResolveSystemPath(const std::string& raw, int sysIdx) {
    if (raw.find("${system.") == std::string::npos) return raw;
    if (!esdeHasSys(sysIdx)) return raw;
    const auto& s = esdeSys(sysIdx);
    std::string theme = esdeArtSystemName(s.romDir, s.shortname);
    std::string out = raw;
    // Resumes after each replacement: a folder named "${system.theme}" must not loop forever.
    auto rep = [&](const char* k, const std::string& v) {
        const size_t kl = strlen(k);
        for (size_t p = 0; (p = out.find(k, p)) != std::string::npos; p += v.size()) out.replace(p, kl, v);
    };
    rep("${system.theme}", theme);
    rep("${system.fullName}", s.name);
    rep("${system.name}", theme);
    return out;
}

// Universal raster decode via Android's AImageDecoder (libjnigraphics). stb_image and libpng
// cannot decode WebP/GIF/HEIF/AVIF, yet many modern ES-DE themes (Linear, Canvas, Aura, ...)
// ship their system art and backgrounds as .webp, so those elements would silently draw nothing
// (or fall back to a system-name text label). AImageDecoder handles png/jpg/webp/gif/heif/bmp
// uniformly, so it is both the decoder for those formats and a last-ditch fallback for the others.
// Straight (unpremultiplied) RGBA to match the libpng/stb paths and nano's SRC_ALPHA blend.
// Downscaled on decode so neither side exceeds the 2048 GPU texture cap; the caller's contain-fit
// uses native dimensions (aspect is preserved), so *outW/*outH report the native size.
static GLuint esdeLoadImageDecoderTex(const char* path, int* outW, int* outH) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromFd(fd, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) { close(fd); return 0; }
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    int sw = AImageDecoderHeaderInfo_getWidth(hi), sh = AImageDecoderHeaderInfo_getHeight(hi);
    if (sw < 1 || sh < 1) { AImageDecoder_delete(dec); close(fd); return 0; }
    if (outW) *outW = sw; if (outH) *outH = sh;
    AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
    AImageDecoder_setUnpremultipliedRequired(dec, true);
    const int cap = 2048;
    int tw = sw, th = sh;
    if (sw > cap || sh > cap) {
        float s = std::min((float)cap / sw, (float)cap / sh);
        tw = std::max(1, (int)(sw * s + 0.5f)); th = std::max(1, (int)(sh * s + 0.5f));
        AImageDecoder_setTargetSize(dec, tw, th);
    }
    size_t stride = AImageDecoder_getMinimumStride(dec);
    std::vector<unsigned char> buf(stride * (size_t)th);
    int r = AImageDecoder_decodeImage(dec, buf.data(), stride, buf.size());
    AImageDecoder_delete(dec); close(fd);
    if (r != ANDROID_IMAGE_DECODER_SUCCESS) return 0;
    const unsigned char* up = buf.data();
    std::vector<unsigned char> tight;
    if (stride != (size_t)tw * 4) {   // repack to tightly-packed rows for glTexImage2D
        tight.resize((size_t)tw * th * 4);
        for (int y = 0; y < th; y++) memcpy(&tight[(size_t)y * tw * 4], &buf[(size_t)y * stride], (size_t)tw * 4);
        up = tight.data();
    }
    GLuint tex = 0; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, up);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

// Native dimensions of any AImageDecoder-supported raster (webp/heif/... that stbi_info cannot read),
// without decoding the pixels. Used for contain-fit when the format is not a stb/libpng one.
static bool esdeImageDecoderDims(const char* path, int* w, int* h) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromFd(fd, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) { close(fd); return false; }
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    int sw = AImageDecoderHeaderInfo_getWidth(hi), sh = AImageDecoderHeaderInfo_getHeight(hi);
    AImageDecoder_delete(dec); close(fd);
    if (sw < 1 || sh < 1) return false;
    if (w) *w = sw; if (h) *h = sh;
    return true;
}

// Decode every frame of an animated raster (GIF) into its own GL texture via AImageDecoder's frame
// API, recording each frame's on-screen duration. Frames are downscaled so the longer edge is at
// most kAnimCap px: at native size a full-screen animation would cost one 1024x768 RGBA texture
// (3 MB) PER frame, so the cap keeps a typical loop to a few MB of VRAM on A133-class parts. Frames
// are decoded sequentially into one persistent buffer, which lets AImageDecoder composite each GIF
// frame's disposal/blend against the previous one for us. Lottie (.json) is unsupported and returns
// null. Cached by path (an empty entry is cached on failure so we do not retry the decode per frame);
// freed with the other art caches on theme reload.
const NanoMenu::EsdeAnim* NanoMenu::esdeAnimGet(const std::string& path) {
    auto it = mEsdeAnimCache.find(path);
    if (it != mEsdeAnimCache.end()) {
        if (it->second.frames.empty()) return nullptr;
        mEsdeArtUse.drawn(path + kAnimUse);
        return &it->second;
    }
    EsdeAnim anim;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) { mEsdeAnimCache[path] = anim; return nullptr; }
    AImageDecoder* dec = nullptr;
    if (AImageDecoder_createFromFd(fd, &dec) != ANDROID_IMAGE_DECODER_SUCCESS || !dec) {
        close(fd); mEsdeAnimCache[path] = anim; return nullptr;
    }
    const AImageDecoderHeaderInfo* hi = AImageDecoder_getHeaderInfo(dec);
    int sw = AImageDecoderHeaderInfo_getWidth(hi), sh = AImageDecoderHeaderInfo_getHeight(hi);
    if (sw < 1 || sh < 1) { AImageDecoder_delete(dec); close(fd); mEsdeAnimCache[path] = anim; return nullptr; }
    anim.nw = sw; anim.nh = sh;
    AImageDecoder_setAndroidBitmapFormat(dec, ANDROID_BITMAP_FORMAT_RGBA_8888);
    AImageDecoder_setUnpremultipliedRequired(dec, true);   // straight alpha, matches the still path
    const int kAnimCap = 512;
    int tw = sw, th = sh;
    if (sw > kAnimCap || sh > kAnimCap) {
        float s = std::min((float)kAnimCap / sw, (float)kAnimCap / sh);
        int cw = std::max(1, (int)(sw * s + 0.5f)), ch = std::max(1, (int)(sh * s + 0.5f));
        // AImageDecoder_setTargetSize downscales single-frame images, but it is NOT supported
        // for ANIMATED images (it returns an error, leaving the decoder at native size). Only
        // adopt the scaled dimensions if the decoder actually accepts them, else keep native -
        // otherwise the target buffer is sized for the scaled dims while decodeImage still wants
        // the native size, and every frame decode fails with BAD_PARAMETER (a >512px animated
        // GIF, e.g. Cathode's 800x167 hud-ele, then rendered nothing at all).
        if (AImageDecoder_setTargetSize(dec, cw, ch) == ANDROID_IMAGE_DECODER_SUCCESS) {
            tw = cw; th = ch;
        }
    }
    size_t stride = AImageDecoder_getMinimumStride(dec);
    // All the frames stay on the GPU: 64 MB of them at most (some decoders give native size only).
    const size_t frameBytes = (size_t)tw * (size_t)th * 4, kAnimBytes = 64u << 20;
    if (frameBytes > kAnimBytes) {
        AImageDecoder_delete(dec); close(fd); mEsdeAnimCache[path] = anim; return nullptr;
    }
    std::vector<unsigned char> buf(stride * (size_t)th), tight;
    AImageDecoderFrameInfo* fi = AImageDecoderFrameInfo_create();
    const int kMaxFrames = 240;   // backstop for a pathological file; a normal loop is far shorter
    for (int i = 0; i < kMaxFrames && (size_t)(i + 1) * frameBytes <= kAnimBytes; i++) {
        if (AImageDecoder_decodeImage(dec, buf.data(), stride, buf.size()) != ANDROID_IMAGE_DECODER_SUCCESS)
            break;
        const unsigned char* up = buf.data();
        if (stride != (size_t)tw * 4) {   // repack to tight rows for glTexImage2D
            tight.resize((size_t)tw * th * 4);
            for (int y = 0; y < th; y++)
                memcpy(&tight[(size_t)y * tw * 4], &buf[(size_t)y * stride], (size_t)tw * 4);
            up = tight.data();
        }
        GLuint tex = 0; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, up);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        int durMs = 100;   // GIF fallback when a frame declares no delay
        if (fi && AImageDecoder_getFrameInfo(dec, fi) == ANDROID_IMAGE_DECODER_SUCCESS) {
            int64_t ns = AImageDecoderFrameInfo_getDuration(fi);
            if (ns > 0) durMs = (int)(ns / 1000000);
        }
        if (durMs < 10) durMs = 10;   // clamp absurdly short frames so the loop is not a strobe
        anim.frames.push_back(tex); anim.delaysMs.push_back(durMs); anim.totalMs += durMs;
        if (AImageDecoder_advanceFrame(dec) != ANDROID_IMAGE_DECODER_SUCCESS) break;   // FINISHED -> done
    }
    if (fi) AImageDecoderFrameInfo_delete(fi);
    AImageDecoder_delete(dec); close(fd);
    mEsdeAnimCache[path] = std::move(anim);
    auto& a = mEsdeAnimCache[path];
    if (a.frames.empty()) return nullptr;
    mEsdeArtUse.made(path + kAnimUse, a.frames.size() * frameBytes, /*animation=*/true);
    return &a;
}

GLuint NanoMenu::esdeDecodeImageTex(const std::string& path, int* w, int* h) {
    return esdeLoadImageDecoderTex(path.c_str(), w, h);
}

// Load theme art (SVG or raster) and return the texture + its contain-fit size in the box.
NanoMenu::EsdeSvg NanoMenu::esdeArtTex(const std::string& path, int boxW, int boxH, int texW, int texH,
                                       bool trim) {
    if (path.empty() || boxW < 1 || boxH < 1) return EsdeSvg{};
    if (texW < 1 || texH < 1) { texW = boxW; texH = boxH; }
    // Trimmed art is cached apart from the whole picture. It is decoded a third larger than the box
    // it is drawn in, so the content left after the padding comes off is still made at about the
    // size it is drawn.
    const std::string key = trim ? path + "\x1f" "trim" : path;
    const int decW = trim ? texW * 4 / 3 : texW, decH = trim ? texH * 4 / 3 : texH;
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".svg") == 0)
        return esdeRasterSvg(path, boxW, boxH, texW, texH);   // vector: aspect-fit + cached internally
    // Raster: texture owned by mEsdeTexCache, native dims cached in mEsdePngDims. A miss is decoded
    // on the theme-art workers (PNG via libpng, JPEG/BMP via stb_image, the rest via AImageDecoder,
    // each falling back to the others) at the size it is drawn; until the texture is uploaded this
    // returns pending WITHOUT caching and keeps the loop drawing, so a heavy theme (Aura: ~1600 webp)
    // never stalls a frame toward the 8s render watchdog. Uploads are capped per frame
    // (mEsdeDecodeBudget).
    GLuint tex;
    auto tit = mEsdeTexCache.find(key);
    if (tit != mEsdeTexCache.end()) {
        tex = tit->second;
        // Drawn larger than it was decoded for (a focus scale, another element): decode it again at
        // the new size and keep drawing the smaller one meanwhile.
        auto dd = tex ? mEsdeTexDecDims.find(key) : mEsdeTexDecDims.end();
        auto nd = mEsdePngDims.find(key);
        if (dd != mEsdeTexDecDims.end() && nd != mEsdePngDims.end() && dd->second.first < nd->second.first &&
            mEsdeArtPending.find(key) == mEsdeArtPending.end()) {
            int tw, th;
            esdeArtTargetSize(nd->second.first, nd->second.second, texW, texH, &tw, &th);
            if (tw * 20 > dd->second.first * 23 || th * 20 > dd->second.second * 23)
                esdeArtSubmit(key, path, /*svg=*/false, decW, decH, /*upgrade=*/true, trim);
        }
    } else {
        if (!esdeArtTakeNow(key) && mEsdeArtPending.find(key) == mEsdeArtPending.end())
            esdeArtSubmit(key, path, /*svg=*/false, decW, decH, /*upgrade=*/false, trim);
        tit = mEsdeTexCache.find(key);
        if (tit == mEsdeTexCache.end()) {
            mEsdeArtPendingFrame++;
            mEsdeWantsFastFrame = true;
            mDisplayDirty = true;
            EsdeSvg p;
            p.pending = true;
            return p;
        }
        tex = tit->second;
    }
    if (!tex) return EsdeSvg{};
    mEsdeArtUse.drawn(key);
    int iw, ih;
    auto dit = mEsdePngDims.find(key);
    if (dit != mEsdePngDims.end()) { iw = dit->second.first; ih = dit->second.second; }
    else if (trim) { iw = boxW; ih = boxH; }   // the decode sets the trimmed size; never the whole file's
    else {
        int ic = 0;
        if (!stbi_info(path.c_str(), &iw, &ih, &ic) || iw < 1 || ih < 1) {
            if (!esdeImageDecoderDims(path.c_str(), &iw, &ih)) { iw = ih = 1; }   // webp/heif dims
        }
        mEsdePngDims[key] = {iw, ih};
    }
    float s = std::min((float)boxW / iw, (float)boxH / ih);   // contain-fit
    EsdeSvg out;
    out.tex = tex;
    out.w = std::max(1, (int)(iw * s + 0.5f));
    out.h = std::max(1, (int)(ih * s + 0.5f));
    return out;
}

// androidGameIcon's key in mEsdeMediaPath, after the game's path; no image type is written so.
static const std::string kAppIconKey = "\x1f" "app icon";

void NanoMenu::esdeForgetMediaMisses() {
    mEsdeGsPick.clear();
    const size_t n = kAppIconKey.size();
    for (auto it = mEsdeMediaPath.begin(); it != mEsdeMediaPath.end();) {
        const std::string& k = it->first;   // an app icon is shown for a miss, and is looked for again with it
        const bool icon = k.size() > n && k.compare(k.size() - n, n, kAppIconKey) == 0;
        it = it->second.empty() || icon ? mEsdeMediaPath.erase(it) : std::next(it);
    }
}

// Resolve a game's media for an ES-DE imageType from the shared ES-DE downloaded_media tree
// (downloaded_media/<system>/<subdir>/<rom-basename>.<ext>), the same files real ES-DE draws, so a
// gamelist element that asks for a screenshot/marquee/titlescreen shows that instead of nano's single
// scraped box. imageType may be a comma/space list (ES-DE tries each in order); the first present
// file wins. Falls back to nano's own scraped cover (romBoxartTex) when no media file is found, so a
// theme still shows something. The resolved path is cached so the extension probe runs once per game.
// Resolve the on-disk media file for a rom + ES-DE imageType (or "" if none exists), caching the
// result per rom+type so the extension probe runs once. Shared by esdeGameMediaTex (to load the
// texture) and the <gameselector> pick (to prefer a game that actually has the requested media).
// The downloaded_media folders to read, in order: the ES-DE Media Folder setting (ES-DE's
// MediaDirectory, persist.gammaos.nano.esde.mediadir) when set, then the default one, so media not
// moved there keeps showing. Re-read only when the property changes (render thread only).
// In store mode only the ES-DE folder's own (the card is the one place the media is).
static const std::vector<std::string>& esdeMediaRoots() {
    static std::vector<std::string> roots;
    static const prop_info* pi = nullptr;
    static const prop_info* dirPi = nullptr;
    static uint32_t serial = 0, dirSerial = 0;
    static bool built = false;
    if (!pi) pi = __system_property_find("persist.gammaos.nano.esde.mediadir");
    if (!dirPi) dirPi = __system_property_find("persist.gammaos.nano.esde.dir");
    const uint32_t now = pi ? __system_property_serial(pi) : 0;
    const uint32_t dirNow = dirPi ? __system_property_serial(dirPi) : 0;
    if (built && now == serial && dirNow == dirSerial) return roots;
    built = true; serial = now; dirSerial = dirNow;
    roots.clear();
    char d[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.esde.dir", d, "");
    std::string store = d;
    while (store.size() > 1 && store.back() == '/') store.pop_back();
    if (store.size() > 1 && store[0] == '/') {
        roots.push_back(store + "/downloaded_media/");
        return roots;
    }
    property_get("persist.gammaos.nano.esde.mediadir", d, "");
    std::string custom = d;
    while (custom.size() > 1 && custom.back() == '/') custom.pop_back();
    if (custom.size() > 1 && custom[0] == '/') roots.push_back(custom + "/");
    roots.push_back("/storage/emulated/0/ES-DE/downloaded_media/");
    return roots;
}

// ES-DE imageType -> downloaded_media subfolder, null for a type without one. "image" is the miximage.
static const char* esdeMediaSubdir(const std::string& imageType) {
    static const std::unordered_map<std::string, const char*> kSub = {
        {"image", "miximages"},        {"miximage", "miximages"},
        {"cover", "covers"},           {"backcover", "backcovers"},
        {"screenshot", "screenshots"}, {"titlescreen", "titlescreens"},
        {"marquee", "marquees"},       {"3dbox", "3dboxes"},
        {"physicalmedia", "physicalmedia"}, {"fanart", "fanart"},
        {"manual", "manuals"},         {"video", "videos"},
    };
    const auto it = kSub.find(imageType);
    return it == kSub.end() ? nullptr : it->second;
}

// File extensions a media subfolder holds, best first. ES-DE opens only PDF manuals; Nano also opens
// comic book archives with the same name (OA-42), after the PDF.
static const char* const* esdeMediaExts(const std::string& subdir) {
    static const char* const kImage[] = {".png", ".jpg", ".jpeg", ".webp", nullptr};
    static const char* const kVideo[] = {".mp4", ".mkv", ".webm", ".avi", nullptr};
    if (subdir == "manuals") return nanomanual::kManualExts;
    return subdir == "videos" ? kVideo : kImage;
}

// Whether the manual reader opens this manual: a PDF, or a comic book archive in a format nanoarc
// reads, judged by its content as the reader judges it (NanoMenuPdf.cpp).
static bool esdeManualOpens(const std::string& path) {
    if (nanomanual::kindOf(path) != nanomanual::Kind::Comic) return true;
    return nanoarc::canRead(nanomanual::comicFormat(path, nanoarc::formatFromContent(path)));
}

// Where a game's ES-DE media can be: the system folder names to try and the file names (without
// extension) to try, best first. ES-DE keeps a game's media under the same subfolders as the game
// (covers/Game/EBOOT.png for psp/Game/EBOOT.PBP), so two games in different folders with the same
// file name never share media. A rom outside every scanned folder falls back to its parent folder
// as the system. canon (may be null) gets the ES-DE name of the rom's system, if known.
bool NanoMenu::esdeMediaLayout(const std::string& romPath, int sysIdx, std::vector<std::string>* sysDirs,
                               std::vector<std::string>* names, std::string* canon) {
    int romSys = -1;
    std::string sys, rel;
    if (!esdeRomSubPath(romPath, sysIdx, &romSys, &sys, &rel)) {
        size_t sl = romPath.find_last_of('/');
        std::string dir = (sl == std::string::npos) ? std::string() : romPath.substr(0, sl);
        size_t sl2 = dir.find_last_of('/');
        sys = (sl2 == std::string::npos) ? dir : dir.substr(sl2 + 1);
        rel = (sl == std::string::npos) ? romPath : romPath.substr(sl + 1);
    }
    size_t relSl = rel.find_last_of('/');
    const std::string sub = (relSl == std::string::npos) ? std::string() : rel.substr(0, relSl + 1);   // "Game/"
    const std::string file = (relSl == std::string::npos) ? rel : rel.substr(relSl + 1);
    size_t dot = file.find_last_of('.');
    const std::string base = (dot == std::string::npos) ? file : file.substr(0, dot);
    if (sys.empty() || base.empty()) return false;
    // The names to try: the subfolder path, then (a game in its own folder) the folder's name.
    *names = { sub + base };
    if (!sub.empty()) names->push_back(sub.substr(0, sub.size() - 1));

    // ES-DE names downloaded_media/<system> after the ES-DE system (psx, ngpc, nds), which is not
    // always the ROM's folder name (an SD card laid out as PS/, NGP/, NDS/). Try the folder as is,
    // lowercased, and the ES-DE name of the rom's system (else of the focused system).
    *sysDirs = { sys };
    std::string low = sys;
    for (auto& c : low) c = (char)tolower((unsigned char)c);
    if (low != sys) sysDirs->push_back(low);
    int si = romSys >= 0 ? romSys : sysIdx;
    if (si < 0) si = esdeFocusedLibrarySystem();
    std::string esn;
    if (si >= 0 && si < (int)mXmbSystems.size()) {
        esn = esdeThemeSystemName(mXmbSystems[si].romDir, mXmbSystems[si].shortname);
        // A system still stored as trs_80 had that name here before it was ES-DE's trs-80: its media stays found.
        if (mXmbSystems[si].romDir == "trs_80" &&
            std::find(sysDirs->begin(), sysDirs->end(), "trs_80") == sysDirs->end())
            sysDirs->push_back("trs_80");
        if (!esn.empty() && std::find(sysDirs->begin(), sysDirs->end(), esn) == sysDirs->end())
            sysDirs->push_back(esn);
    }
    if (esdeStoreMode()) {   // the ES-DE folder of the game's system folder, where the store writes
        std::string r, f;
        if (esdeRomRef(romPath, nullptr, &r, &f) && !f.empty()) {
            auto at = std::find(sysDirs->begin(), sysDirs->end(), f);
            if (at != sysDirs->end()) sysDirs->erase(at);
            sysDirs->insert(sysDirs->begin(), f);
        }
    }
    if (canon) *canon = esn;
    return true;
}

// Where scraped extra media goes: <writeDir><subdir>/<names[0]>.<ext>, writeDir being the first media
// folder and the system folder the lookup tries first. An existing copy counts under any of
// haveDirs with any of names. False when the chosen media folder (an SD card) is not there.
bool NanoMenu::esdeMediaStems(const std::string& romPath, int sysIdx, std::string* writeDir,
                              std::vector<std::string>* names, std::vector<std::string>* haveDirs) {
    std::vector<std::string> sysDirs;
    std::string canon;
    if (!esdeMediaLayout(romPath, sysIdx, &sysDirs, names, &canon)) return false;
    const std::vector<std::string>& roots = esdeMediaRoots();
    if (roots.size() > 1 || esdeStoreMode()) {   // a chosen folder (an SD card) must be there; checked once a second, not per game
        static std::string sRoot;
        static int64_t sCheckedMs = -10000;
        static bool sOk = false;
        const int64_t now = (int64_t)uptimeMillis();
        if (roots[0] != sRoot || now - sCheckedMs > 1000) {
            sRoot = roots[0]; sCheckedMs = now;
            sOk = access(roots[0].c_str(), W_OK) == 0;
        }
        if (!sOk) return false;
    }
    // In ES-DE's folder the media goes where ES-DE looks: under the ES-DE name of the game's folder.
    std::string folder;
    if (esdeStoreMode()) {
        std::string rel;
        if (!esdeRomRef(romPath, nullptr, &rel, &folder)) folder.clear();
    }
    *writeDir = roots[0] + (!folder.empty() ? folder : sysDirs[0]) + "/";
    haveDirs->clear();
    for (const auto& root : roots)
        for (const auto& sd : sysDirs) haveDirs->push_back(root + sd + "/");
    return true;
}

// tools/android-games marks its icons with a tEXt chunk ("Software" = its package) right after the
// PNG signature and IHDR (8 + 25 bytes).
bool NanoMenu::androidGamesIcon(const std::string& path) {
    return nanoscraper::isAndroidGamesIcon(path);
}

// Delete Game's media: every file the media lookups would find for the game (each media folder,
// each of its system folders and names, every media type and file type), except those another game
// finds too (two files of one game title, or two systems with one media folder, share their media).
int NanoMenu::esdeDeleteGameMedia(const std::string& romPath, int sysIdx, const std::vector<std::string>& gone) {
    std::vector<std::string> sysDirs, names;
    if (!esdeMediaLayout(romPath, sysIdx, &sysDirs, &names, nullptr) || names.empty()) return 0;
    std::set<std::string> shared;   // "<system folder>/<name>" another game finds its media under
    auto keepOf = [&](const std::string& other, int si) {
        // A name of its media is part of its path: most games are passed over by that alone.
        if (std::none_of(names.begin(), names.end(),
                         [&](const std::string& n) { return other.find(n) != std::string::npos; }))
            return;
        if (other == romPath || std::find(gone.begin(), gone.end(), other) != gone.end()) return;
        std::vector<std::string> od, on;
        if (!esdeMediaLayout(other, si, &od, &on, nullptr)) return;
        for (const auto& d : od)
            for (const auto& n : on) shared.insert(d + "/" + n);
    };
    for (int si = 0; si < (int)mXmbSystems.size(); si++)
        for (const auto& r : mXmbSystems[si].roms) keepOf(r, si);
    for (const auto& kv : mHiddenGames) keepOf(kv.second, sysIdx);   // a hidden game keeps its media
    static const char* const kSubdirs[] = {"covers", "backcovers", "3dboxes", "physicalmedia", "marquees",
                                           "miximages", "screenshots", "titlescreens", "fanart", "manuals",
                                           "videos"};
    int deleted = 0;
    for (const auto& root : esdeMediaRoots())
        for (const auto& sd : sysDirs)
            for (const char* sub : kSubdirs)
                for (const auto& nm : names)
                    for (const char* const* ext = esdeMediaExts(sub); *ext; ext++) {
                        if (shared.count(sd + "/" + nm)) break;
                        const std::string p = root + sd + "/" + sub + "/" + nm + *ext;
                        if (unlink(p.c_str()) != 0) continue;
                        deleted++;
                        esdeArtForget(p);
                        auto t = mEsdeTexCache.find(p);
                        if (t != mEsdeTexCache.end()) {
                            if (t->second) glDeleteTextures(1, &t->second);
                            mEsdeTexCache.erase(t);
                        }
                    }
    esdeForgetGameMedia(romPath);
    return deleted;
}

void NanoMenu::esdeForgetGameMedia(const std::string& romPath) {
    mEsdeGsPick.clear();
    const std::string prefix = romPath + "\x1f";
    for (auto it = mEsdeMediaPath.begin(); it != mEsdeMediaPath.end();)
        it = it->first.compare(0, prefix.size(), prefix) == 0 ? mEsdeMediaPath.erase(it) : std::next(it);
}

std::string NanoMenu::esdeGameMediaPath(const std::string& romPath, const std::string& imageType) {
    if (romPath.empty()) return std::string();
    // Forget cached misses when a media folder appears or disappears (an SD card folder mounts
    // after boot), checked every few seconds. A full flush every time would rescan whole systems
    // (gameselector, noMedia triggers) on the render thread; esdeReloadForSystem also forgets them.
    const int64_t nowMs = (int64_t)uptimeMillis();
    if (nowMs - mEsdeMediaMissFlushMs > 5000) {
        mEsdeMediaMissFlushMs = nowMs;
        uint32_t present = 0, bit = 1;
        for (const auto& root : esdeMediaRoots()) { if (access(root.c_str(), R_OK) == 0) present |= bit; bit <<= 1; }
        if (present != mEsdeMediaRootsPresent) {
            mEsdeMediaRootsPresent = present;
            esdeForgetMediaMisses();
        }
    }
    std::string cacheKey = romPath + "\x1f" + imageType;
    auto ci = mEsdeMediaPath.find(cacheKey);
    if (ci != mEsdeMediaPath.end()) return ci->second;

    std::vector<std::string> sysDirs, names;
    if (!esdeMediaLayout(romPath, -1, &sysDirs, &names, nullptr)) {
        mEsdeMediaPath[cacheKey] = std::string();
        return std::string();
    }
    // An Android game's icon gives way to a cover scraped or picked in Nano.
    const ScrapeEntry* se = romPath.size() > 4 && romPath.compare(romPath.size() - 4, 4, ".app") == 0
                                ? scrapeEntryFor(romPath) : nullptr;
    const bool skipIcons = se && !se->box.empty();
    // Try each imageType token in order (ES-DE tries the list left-to-right); first present file wins.
    std::string found;
    const std::vector<std::string>& roots = esdeMediaRoots();
    auto tokens = imageType;
    size_t start = 0;
    while (start <= tokens.size() && found.empty()) {
        size_t comma = tokens.find_first_of(", ", start);
        std::string tok = tokens.substr(start, comma == std::string::npos ? comma : comma - start);
        // trim
        while (!tok.empty() && (tok.front() == ' ')) tok.erase(tok.begin());
        while (!tok.empty() && (tok.back() == ' ')) tok.pop_back();
        if (const char* const subdir = esdeMediaSubdir(tok)) {
            // A manual the reader can't open (a .cbr where nanoarc has no RAR reader) gives way to
            // one of the game's manuals it can open, wherever that is; it is offered only when the
            // game has no other, and says why when opened (OA-42, OA-4).
            const bool manuals = !strcmp(subdir, "manuals");
            std::string unopenable;
            for (const auto& root : roots) {
                for (const auto& sd : sysDirs) {
                    for (const auto& nm : names) {
                        std::string stem = root + sd + "/" + subdir + "/" + nm;
                        for (const char* const* ext = esdeMediaExts(subdir); *ext; ext++) {
                            std::string p = stem + *ext;
                            if (access(p.c_str(), R_OK) != 0 || (skipIcons && androidGamesIcon(p))) continue;
                            if (manuals && !esdeManualOpens(p)) {
                                if (unopenable.empty()) unopenable = p;
                                continue;
                            }
                            found = p;
                            break;
                        }
                        if (!found.empty()) break;
                    }
                    if (!found.empty()) break;
                }
                if (!found.empty()) break;
            }
            if (found.empty()) found = unopenable;
            // A PortMaster port's own screenshot, unless the list has a type before it that the port's
            // cover or Nano's fan art stands in for (both come through scrapeEntryFor: esdeGameMediaTex).
            if (found.empty() && tok == "screenshot")
                if (const PlatformArt* art = platformArtOf(romPath)) {
                    const ScrapeEntry* have = scrapeEntryFor(romPath);
                    if (!nanoscraper::standsInBefore(tok, imageType, have && !have->box.empty(), have && !have->fan.empty()))
                        found = art->own.screenshot;
                }
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    mEsdeMediaPath[cacheKey] = found;   // cache the hit or the miss
    return found;
}

// Asked only for a game with no file of the types (esdeGameMediaPath), which stays a miss there: a
// picture that comes later is found as for any game without one. The file is looked for once.
std::string NanoMenu::androidGameIcon(const std::string& romPath, const std::string& imageTypes) {
    static const std::string dir = nanoseam::apps::androidGamesIconDir();
    const std::string file = nanoscraper::androidGamesIconFile(dir, romPath);
    if (file.empty()) return file;
    const ScrapeEntry* se = scrapeEntryFor(romPath);
    if (!nanoscraper::androidGamesIconTurn(imageTypes, se && !se->box.empty(), se && !se->fan.empty()))
        return std::string();
    const auto [it, fresh] = mEsdeMediaPath.try_emplace(romPath + kAppIconKey);
    if (fresh && access(file.c_str(), R_OK) == 0) it->second = file;
    return it->second;
}

GLuint NanoMenu::esdeGameMediaTex(const std::string& romPath, const std::string& imageType, float* outAR) {
    if (outAR) *outAR = 1.0f;
    if (romPath.empty()) return 0;
    // ES-DE imageType="none" (mImageTypeNone) means the element shows NO static image at all - not even
    // nano's own scraped boxart fallback below. A grid/carousel with imageType=none is a name list
    // (X-Grid's gamelistGrid shows game names); without this the romBoxartTex fallback painted those
    // text cells with box art. Whole-string "none" only, matching ES-DE (it is not a comma-list token).
    {
        size_t a = imageType.find_first_not_of(" \t\r\n"), b = imageType.find_last_not_of(" \t\r\n");
        if (a != std::string::npos && imageType.compare(a, b - a + 1, "none") == 0) return 0;
    }
    // A cover the user picked (Set Boxart) takes the place of the game's ES-DE cover and miximage,
    // unless a type listed before it is present.
    if (const ScrapeEntry* me = scrapeEntryFor(romPath); me && me->scraper == "manual" && !me->box.empty()) {
        bool any = false;
        size_t p = 0;
        while (p <= imageType.size()) {
            size_t q = imageType.find_first_of(", \t\r\n", p);
            if (q == std::string::npos) q = imageType.size();
            const std::string tok = imageType.substr(p, q - p);
            p = q + 1;
            if (tok.empty()) continue;
            any = true;
            if (nanoscraper::boxLikeType(tok)) return romBoxartTex(romPath, outAR);
            if (!esdeGameMediaPath(romPath, tok).empty()) break;
        }
        if (!any) return romBoxartTex(romPath, outAR);
    }
    std::string found = esdeGameMediaPath(romPath, imageType);
    if (found.empty()) found = androidGameIcon(romPath, imageType);
    if (found.empty()) {
        // No ES-DE media of any listed type. nano's own scraper keeps two images per game, the 2D
        // box and a fanart, so they stand in where ES-DE would show the same kind of image: the box
        // for a cover/box type and for ES-DE's miximage ("image"/"miximage", which is the box art
        // composited over a screenshot; nano's scraper makes none, so slate's media panel, which
        // asks for "image", stayed empty for every game), and the fanart for "fanart" (Analogue 3D
        // OS Menu's background). The list is tried in order, as ES-DE does; any other type
        // (marquee, screenshot, titlescreen, ...) has no stand-in and the caller draws its text
        // fallback (Artflix's marquee gamelist wheel shows game names, not box art). An empty
        // imageType is ES-DE's default, the cover.
        const ScrapeEntry* se = scrapeEntryFor(romPath);
        const bool haveBox = romUsesCartArt(romPath) || (se && !se->box.empty());
        bool any = false;
        size_t p = 0;
        while (p <= imageType.size()) {
            size_t q = imageType.find_first_of(", \t\r\n", p);
            if (q == std::string::npos) q = imageType.size();
            const std::string tok = imageType.substr(p, q - p);
            p = q + 1;
            if (tok.empty()) continue;
            any = true;
            if (nanoscraper::boxLikeType(tok) && haveBox) return romBoxartTex(romPath, outAR);
            if (tok == "fanart" && se && !se->fan.empty()) {
                EsdeSvg fa = esdeArtTex(se->fan, mWidth, mHeight);
                if (fa.tex) {
                    auto fd = mEsdePngDims.find(se->fan);
                    if (fd != mEsdePngDims.end() && fd->second.second > 0 && outAR)
                        *outAR = (float)fd->second.first / (float)fd->second.second;
                    return fa.tex;
                }
            }
        }
        if (!any && haveBox) return romBoxartTex(romPath, outAR);   // default type: the cover
        return 0;                                                   // let the caller draw text
    }
    EsdeSvg a = esdeArtTex(found, mWidth, mHeight);           // load + cache (decode-budgeted)
    if (!a.tex && !a.pending && nanoscraper::appFile(romPath) && access(found.c_str(), F_OK) != 0) {
        // Gone since it was found, as the icons older versions of the Android Games helper saved in
        // ES-DE's folder are once it has cleared them: look again, for the game's own pictures first.
        mEsdeTexCache.erase(found);
        esdeForgetGameMedia(romPath);
        return esdeGameMediaTex(romPath, imageType, outAR);
    }
    if (!a.tex) return 0;
    auto dit = mEsdePngDims.find(found);
    if (dit != mEsdePngDims.end() && dit->second.second > 0 && outAR)
        *outAR = (float)dit->second.first / (float)dit->second.second;
    return a.tex;
}

// ES-DE gamelists are read on a worker thread (EsdeGamelistPool). The render thread works out which
// of nano's roms each gamelist entry can be (esdeGamelistInput), the worker parses the XML, and the
// render thread adopts the result (esdeGamelistAdopt). Every ES-DE system is queued at idle priority
// as soon as the system list exists (esdeGamelistPrefetch), so the lists are usually read before
// they are shown without taking CPU from the boot; the focused system's list jumps the queue.

// One gamelist.xml and the roms its <path> entries can match.
struct NanoMenu::EsdeGamelistInput {
    std::string path;
    bool platform = false;   // the platform's own gamelist, read first (gamelistsInReadOrder)
    std::unordered_map<std::string, std::string> byRel, byBase;
    std::unordered_map<std::string, int> baseCount;
};

struct NanoMenu::EsdeGamelistPool {
    struct Job { uint64_t id = 0; bool urgent = false; std::vector<EsdeGamelistInput> inputs; };
    struct Result { uint64_t id = 0; std::vector<std::pair<std::string, ScrapeEntry>> meta; };
    std::mutex mu;
    std::condition_variable cv, doneCv;
    std::deque<Job> queue;
    std::vector<Result> done;
    bool stop = false;
    bool idle = false;   // the worker is at SCHED_IDLE (under mu)
    pid_t tid = 0;
    std::thread th;

    EsdeGamelistPool() { th = std::thread([this] { run(); }); }
    ~EsdeGamelistPool() {
        { std::lock_guard<std::mutex> lk(mu); stop = true; }
        cv.notify_all();
        doneCv.notify_all();
        if (th.joinable()) th.join();
    }
    // Under mu. Whatever the worker is parsing is in the way of a list wanted now.
    void setIdleLocked(bool want) {
        if (idle == want || tid == 0) return;
        sched_param sp{};
        sched_setscheduler(tid, want ? SCHED_IDLE : SCHED_OTHER, &sp);
        idle = want;
    }
    void submit(Job&& j) {
        { std::lock_guard<std::mutex> lk(mu);
          if (j.urgent) { setIdleLocked(false); queue.push_front(std::move(j)); }
          else queue.push_back(std::move(j)); }
        cv.notify_all();
    }
    // A queued job is wanted now: to the front, at normal priority.
    void promote(uint64_t id) {
        std::lock_guard<std::mutex> lk(mu);
        setIdleLocked(false);
        for (size_t i = 0; i < queue.size(); i++) {
            if (queue[i].id != id) continue;
            Job j = std::move(queue[i]);
            queue.erase(queue.begin() + (long)i);
            j.urgent = true;
            queue.push_front(std::move(j));
            return;
        }
    }
    void take(std::vector<Result>* out) {
        std::lock_guard<std::mutex> lk(mu);
        for (auto& r : done) out->push_back(std::move(r));
        done.clear();
    }
    // Blocks until job id has finished (it is left in done for take).
    void wait(uint64_t id) {
        std::unique_lock<std::mutex> lk(mu);
        doneCv.wait(lk, [&] {
            if (stop) return true;
            for (const auto& r : done) if (r.id == id) return true;
            return false;
        });
    }
    void run() {
        pthread_setname_np(pthread_self(), "nano-gamelist");
        // Created from the render thread, so it would inherit SCHED_FIFO and nice -20.
        const pid_t self = (pid_t)syscall(SYS_gettid);
        sched_param sp{};
        sched_setscheduler(self, SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, (id_t)self, 0);
        { std::lock_guard<std::mutex> lk(mu); tid = self; }
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return stop || !queue.empty(); });
                if (stop) return;
                job = std::move(queue.front());
                queue.pop_front();
                // Prefetches take only spare CPU; a list being shown is parsed at normal priority.
                setIdleLocked(!job.urgent);
            }
            Result r;
            r.id = job.id;
            size_t platformGames = 0;
            for (const auto& in : job.inputs) {
                parse(in, &r.meta);
                if (in.platform) platformGames = r.meta.size();
            }
            android::esdesys::keepPlatformTexts(&r.meta, platformGames);
            { std::lock_guard<std::mutex> lk(mu); done.push_back(std::move(r)); }
            doneCv.notify_all();
            FrameFlag::wake();   // esdeGamelistAdopt applies it on the next frame
        }
    }
    static void parse(const EsdeGamelistInput& in, std::vector<std::pair<std::string, ScrapeEntry>>* out) {
        // The whole file becomes a tree in memory, several times its size: ten thousand games are some 15 MB.
        struct stat sb;
        if (stat(in.path.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode)) return;
        if (sb.st_size > 64 * 1024 * 1024) {
            ALOGW("esde: %s is too large to read (%lld bytes)", in.path.c_str(), (long long)sb.st_size);
            return;
        }
        tinyxml2::XMLDocument doc;
        if (doc.LoadFile(in.path.c_str()) != tinyxml2::XML_SUCCESS) return;
        tinyxml2::XMLElement* root = doc.FirstChildElement("gameList");
        if (!root) return;
        auto childText = [](tinyxml2::XMLElement* g, const char* k) -> std::string {
            tinyxml2::XMLElement* c = g->FirstChildElement(k);
            const char* t = c ? c->GetText() : nullptr;
            return t ? std::string(t) : std::string();
        };
        for (tinyxml2::XMLElement* g = root->FirstChildElement("game"); g; g = g->NextSiblingElement("game")) {
            std::string p = childText(g, "path");
            if (p.empty()) continue;
            while (p.compare(0, 2, "./") == 0) p.erase(0, 2);
            // ES-DE writes paths inside the system folder; one climbing out of it is not a game of
            // this list, even when its file name matches one.
            if (p == ".." || p.compare(0, 3, "../") == 0 || p.find("/../") != std::string::npos ||
                (p.size() >= 3 && p.compare(p.size() - 3, 3, "/..") == 0))
                continue;
            auto bi = in.byRel.find(p);
            if (bi == in.byRel.end()) {
                size_t sl = p.find_last_of('/');
                const std::string base = (sl == std::string::npos) ? p : p.substr(sl + 1);
                auto c = in.baseCount.find(base);
                if (c == in.baseCount.end() || c->second != 1) continue;   // not in nano's scan, or ambiguous
                bi = in.byBase.find(base);
            }
            ScrapeEntry e;   // box and fan come from nano's scrape store as the entry is read (esdeMetaFor)
            e.title      = childText(g, "name");
            e.synopsis   = childText(g, "desc");
            e.rating     = childText(g, "rating");
            e.developer  = childText(g, "developer");
            e.publisher  = childText(g, "publisher");
            e.genre      = childText(g, "genre");
            e.players    = childText(g, "players");
            std::string rd = childText(g, "releasedate");           // ISO basic YYYYMMDDThhmmss
            if (rd.size() >= 8 && rd.compare(0, 8, "19700101") != 0) // 19700101 = ES-DE's "unset" epoch
                e.releaseDate = rd.substr(0, 4) + "-" + rd.substr(4, 2) + "-" + rd.substr(6, 2);
            e.lastPlayed = childText(g, "lastplayed");               // ISO basic, or unset -> never
            e.playTime   = childText(g, "playtime");                 // whole seconds, or 0 -> unknown
            e.playCount  = childText(g, "playcount");                // launch tally, or unset -> 0
            e.favorite   = childText(g, "favorite")  == "true";      // badge slots (GamelistView.cpp)
            e.completed  = childText(g, "completed") == "true";
            e.kidgame    = childText(g, "kidgame")   == "true";
            e.broken     = childText(g, "broken")    == "true";
            e.controller = childText(g, "controller");               // controller shortName for the overlay
            e.altemulator = childText(g, "altemulator");
            out->push_back({bi->second, std::move(e)});
        }
    }
};

// Parse ES-DE's own gamelist.xml for a system and cache each game's metadata keyed by the full rom
// path, so the ES-DE theme engine shows the identical text ES-DE does. ES-DE stores the release date
// as ISO basic ("19980501T000000"); convert it to YYYY-MM-DD by pure string slicing (NO mktime/
// localtime, which is what shifted nano's own store back a day). The <path> is relative to the rom
// dir, so match games to nano's scanned roms by basename. Cover paths are kept from nano's scrape
// store (gamelist.xml has no media paths - ES-DE derives those by convention). Absent file -> no-op,
// and esdeMetaFor falls back to the scrape store, so nano still works with no ES-DE data present.
// mode: kGlPrefetch queues it at idle priority, kGlNow at the front, kGlWait also waits for it.
void NanoMenu::esdeEnsureGamelistLoaded(int sysIdx, int mode) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    const auto& sys = mXmbSystems[sysIdx];
    auto pend = mEsdeGlReading.find(sys.id);
    if (pend != mEsdeGlReading.end() && mode != kGlPrefetch && mEsdeGlPool) {
        mEsdeGlPool->promote(pend->second.id);
        if (mode == kGlWait) { mEsdeGlPool->wait(pend->second.id); esdeGamelistAdopt(); }
        return;
    }
    // In store mode every ES-DE folder the system's games are in (ES-DE keeps one per ROM folder).
    std::vector<std::string> paths;
    if (esdeStoreMode()) {
        for (const auto& r : esdeSystemRoots(sysIdx)) {
            const std::string p = esdeDataDir() + "/gamelists/" + esdeRootFolder(r, sysIdx) + "/gamelist.xml";
            if (std::find(paths.begin(), paths.end(), p) == paths.end()) paths.push_back(p);
        }
    } else {
        const std::string sysName = esdeCanonSystemName(sys.romDir, sys.shortname);
        if (!sysName.empty()) paths.push_back(esdeDataDir() + "/gamelists/" + sysName + "/gamelist.xml");
    }
    // W40-D10: the platform's own gamelist for this folder (Linux's PortMaster ports, each port's
    // gameinfo.xml merged in) first, so ES-DE's entries, read after it, win for a game both list
    // (the texts they lack stay the platform's: keepPlatformTexts).
    // None on Android, where this adds only platformGamelistFor's empty-map check.
    const std::string platformGl = platformGamelistFor(sysIdx);
    if (!platformGl.empty()) paths = android::esdesys::gamelistsInReadOrder(paths, platformGl);
    if (paths.empty() || sys.roms.empty()) return;
    // Parse again when a file changes (or appears) or the system's games change, checked every
    // few seconds.
    EsdeGamelistStamp& st = mEsdeGamelistStamp[paths.size() == 1 ? paths[0] : "\x1f" + sys.id];
    const int64_t nowMs = (int64_t)uptimeMillis();
    if (st.checkedMs != 0 && nowMs - st.checkedMs < 3000 && st.roms == sys.roms.size()) return;
    st.checkedMs = nowMs;
    long long mtime = -1, size = -1;
    for (const auto& path : paths) {
        struct stat sb;
        if (stat(path.c_str(), &sb) != 0) continue;
        const long long m = (long long)sb.st_mtim.tv_sec * 1000000000LL + sb.st_mtim.tv_nsec;
        // Unsigned: nanoseconds times 31 leave a long long. Kept above the "none there" values.
        mtime = mtime < 0 ? m : (long long)(((unsigned long long)mtime * 31ULL + (unsigned long long)m) >> 1);
        size = size < 0 ? (long long)sb.st_size : size * 31 + (long long)sb.st_size;
    }
    if (mtime == st.mtime && size == st.size && st.roms == sys.roms.size()) return;
    const bool firstParse = mEsdeGamelistParsed.insert(sysIdx).second;   // per system: two can share a gamelist
    st.mtime = mtime; st.size = size; st.roms = sys.roms.size();
    EsdeGlPending pd;
    pd.id = ++mEsdeGlNextId;
    pd.first = firstParse;
    if (mtime < 0) {   // no gamelist (any more): drop what was read
        mEsdeGlReading.erase(sys.id);
        esdeGamelistApply(sysIdx, pd.first, {});
        return;
    }
    mEsdeGlReading[sys.id] = pd;
    EsdeGamelistPool::Job job;
    job.id = pd.id;
    job.urgent = mode != kGlPrefetch;
    for (const auto& path : paths) job.inputs.push_back(esdeGamelistInput(sysIdx, path));
    if (!mEsdeGlPool) mEsdeGlPool = std::make_shared<EsdeGamelistPool>();
    mEsdeGlPool->submit(std::move(job));
    if (mode == kGlWait) { mEsdeGlPool->wait(pd.id); esdeGamelistAdopt(); }
}

// Which of the system's roms each <path> of one gamelist can be: by the path relative to the system
// folder, and by file name where that is unique.
NanoMenu::EsdeGamelistInput NanoMenu::esdeGamelistInput(int sysIdx, const std::string& path) {
    const auto& sys = mXmbSystems[sysIdx];
    EsdeGamelistInput in;
    in.path = path;
    // The platform's own gamelist (W40-D10) is for every game of the system, its <path>s relative
    // to its own folder, not to an ES-DE folder.
    if (path == platformGamelistFor(sysIdx)) {
        in.platform = true;
        for (const auto& r : sys.roms) {
            const std::string rel = android::esdesys::gamelistRelPath(path, r);
            if (!rel.empty()) in.byRel[rel] = r;
            const size_t rs = r.find_last_of('/');
            const std::string b = rs == std::string::npos ? r : r.substr(rs + 1);
            in.byBase[b] = r;
            in.baseCount[b]++;
        }
        return in;
    }
    // In store mode one gamelist per ES-DE folder: a system with folders of two ES-DE names has two,
    // each for the games in its folders.
    std::vector<std::pair<std::string, bool>> roots;   // hiddenKey(root), its gamelist is this one
    bool split = false;
    if (esdeStoreMode()) {
        for (const auto& r : esdeSystemRoots(sysIdx)) {
            const bool mine = esdeDataDir() + "/gamelists/" + esdeRootFolder(r, sysIdx) + "/gamelist.xml" == path;
            roots.push_back({hiddenKey(r), mine});
            if (!mine) split = true;
        }
    }
    for (const auto& r : sys.roms) {
        if (split) {
            const std::string rk = hiddenKey(r);
            size_t best = 0;
            bool mine = false;
            for (const auto& rt : roots)
                if (rt.first.size() > best && rk.size() > rt.first.size() && rk.compare(0, rt.first.size(), rt.first) == 0
                    && rk[rt.first.size()] == '/') { best = rt.first.size(); mine = rt.second; }
            if (!mine) continue;
        }
        std::string rel;
        if (esdeRomSubPath(r, sysIdx, nullptr, nullptr, &rel)) in.byRel[rel] = r;
        size_t sl = r.find_last_of('/');
        const std::string b = sl == std::string::npos ? r : r.substr(sl + 1);
        in.byBase[b] = r;
        in.baseCount[b]++;
    }
    return in;
}

// What the platform has for the system's folder (W40-D10, NanoMenu::platformSystemsAdd): its own
// gamelist.xml and its games' picture, both "" for a system it has nothing for (always on Android).
NanoMenu::PlatformGames NanoMenu::platformGamesFor(int sysIdx) const {
    if (mPlatformGames.empty() || sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return {};
    std::string key = mXmbSystems[sysIdx].romDir;
    for (char& c : key) c = (char)tolower((unsigned char)c);
    auto it = mPlatformGames.find(key);
    return it == mPlatformGames.end() ? PlatformGames{} : it->second;
}

// The picture of each game that is below the gamelist's folder (NanoPlatformArt.h), on the ROM scan's
// thread. Every such game has an entry, so one whose picture went is known too. A gamelist that is
// missing or damaged names no pictures: they are looked for in the games' own folders.
NanoMenu::PlatformArtMap NanoMenu::platformArtFind(const PlatformGames& from, const std::vector<std::string>& roms) {
    PlatformArtMap out;
    if (roms.empty()) return out;
    std::unordered_map<std::string, std::string> images;   // a game's <path> below the folder -> its <image>
    std::string text;
    tinyxml2::XMLDocument doc;
    if (esdefiles::readFile(from.gamelist, &text) && doc.Parse(text.c_str(), text.size()) == tinyxml2::XML_SUCCESS) {
        const tinyxml2::XMLElement* root = doc.FirstChildElement("gameList");
        for (const tinyxml2::XMLElement* g = root ? root->FirstChildElement("game") : nullptr; g;
             g = g->NextSiblingElement("game")) {
            const tinyxml2::XMLElement* p = g->FirstChildElement("path");
            const tinyxml2::XMLElement* i = g->FirstChildElement("image");
            if (!p || !p->GetText() || !i || !i->GetText()) continue;
            std::string rel = p->GetText();
            while (rel.compare(0, 2, "./") == 0) rel.erase(0, 2);
            images.emplace(std::move(rel), i->GetText());
        }
    }
    platformart::Finder finder(from.gamelist);
    for (const auto& rom : roms) {
        const std::string rel = esdesys::gamelistRelPath(from.gamelist, rom);
        if (rel.empty()) continue;
        const auto it = images.find(rel);
        PlatformArt& art = out[rom];
        art.own = finder.find(rom, it == images.end() ? std::string() : it->second);
        art.icon = from.icon;
    }
    return out;
}

// Finished gamelists into the metadata cache (render thread, once a frame and when waited for).
void NanoMenu::esdeGamelistAdopt() {
    if (!mEsdeGlPool) return;
    std::vector<EsdeGamelistPool::Result> got;
    mEsdeGlPool->take(&got);
    for (auto& r : got) {
        for (auto it = mEsdeGlReading.begin(); it != mEsdeGlReading.end(); ++it) {
            if (it->second.id != r.id) continue;
            const std::string sysId = it->first;
            const bool first = it->second.first;
            mEsdeGlReading.erase(it);
            for (int i = 0; i < (int)mXmbSystems.size(); i++) {
                if (mXmbSystems[i].id != sysId) continue;
                esdeGamelistApply(i, first, std::move(r.meta));
                mDisplayDirty = true;
                break;
            }   // the system is gone: nothing to apply
            break;
        }   // not pending any more: superseded by a newer read of the same system
    }
}

// The system's games' gamelist metadata replaced by meta. A change to ES-DE's favourites re-orders
// the list (favoritesFirst), next frame.
void NanoMenu::esdeGamelistApply(int sysIdx, bool first, std::vector<std::pair<std::string, ScrapeEntry>> meta) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    const auto& sys = mXmbSystems[sysIdx];
    auto metaFavs = [&]() {
        std::vector<std::string> v;
        for (const auto& r : sys.roms) { auto it = mEsdeGamelistMeta.find(r); if (it != mEsdeGamelistMeta.end() && it->second.favorite) v.push_back(r); }
        return v;
    };
    const std::vector<std::string> before = metaFavs();
    for (const auto& r : sys.roms) mEsdeGamelistMeta.erase(r);
    for (auto& kv : meta) mEsdeGamelistMeta[kv.first] = std::move(kv.second);
    if (metaFavs() == before) return;
    for (const auto& q : mFavResortSys) if (q.first == sysIdx) return;
    mFavResortSys.push_back({sysIdx, first});
}

// Every ES-DE system's gamelist queued at idle priority, the focused one first.
void NanoMenu::esdeGamelistPrefetch() {
    mEsdeGlPrefetched = true;
    const int n = (int)mEsdeSysList.size();
    const int start = (mEsdeSysSel >= 0 && mEsdeSysSel < n) ? mEsdeSysSel : 0;
    for (int k = 0; k < n; k++) esdeEnsureGamelistLoaded(mEsdeSysList[(start + k) % n], kGlPrefetch);
    ALOGI("esde: %zu gamelist(s) queued at %lld ms", mEsdeGlReading.size(), (long long)uptimeMillis());
}

const NanoMenu::ScrapeEntry* NanoMenu::esdeMetaFor(const std::string& romPath) {
    auto it = mEsdeGamelistMeta.find(romPath);
    if (it != mEsdeGamelistMeta.end()) {
        // The art is nano's own scrape, which can change after the gamelist was read.
        const ScrapeEntry* s = scrapeEntryFor(romPath);
        const std::string& box = s ? s->box : std::string();
        const std::string& fan = s ? s->fan : std::string();
        if (it->second.box != box) it->second.box = box;
        if (it->second.fan != fan) it->second.fan = fan;
        return &it->second;
    }
    return scrapeEntryFor(romPath);
}

bool NanoMenu::esdeRomSubPath(const std::string& romPath, int sysIdx, int* outSys, std::string* outDir,
                              std::string* outRel) {
    size_t bestLen = 0; int bestSys = -1; std::string bestRoot;
    const int lo = sysIdx >= 0 ? sysIdx : 0;
    const int hi = sysIdx >= 0 ? std::min(sysIdx + 1, (int)mXmbSystems.size()) : (int)mXmbSystems.size();
    for (int s = lo; s < hi; s++) {
        for (std::string root : mXmbSystems[s].activePaths) {
            while (root.size() > 1 && root.back() == '/') root.pop_back();
            if (root.size() > bestLen && romPath.size() > root.size() + 1 &&
                romPath.compare(0, root.size(), root) == 0 && romPath[root.size()] == '/') {
                bestLen = root.size(); bestSys = s; bestRoot = root;
            }
        }
    }
    if (bestSys < 0) return false;
    if (outSys) *outSys = bestSys;
    if (outDir) { size_t sl = bestRoot.find_last_of('/'); *outDir = sl == std::string::npos ? bestRoot : bestRoot.substr(sl + 1); }
    if (outRel) *outRel = romPath.substr(bestLen + 1);
    return true;
}

// ES-DE lastplayed: a <datetime metadata="lastplayed"> auto-enables displayRelative, so a set time
// reads the relative age "N days/hours/minutes/seconds ago" (DateTimeComponent::getDisplayString).
// The gamelist value is ISO basic YYYYMMDDThhmmss; parse it as UTC (timegm) and compare to now so the
// age is timezone-clean, matching ES-DE's <82800s cutoff. Returns "" for an UNSET/never-played time so
// the caller can pick the element's <defaultValue> first (ES-DE only shows "never" when none is set).
static std::string esdeLastPlayedString(const std::string& iso) {
    if (iso.size() < 8 || iso.compare(0, 8, "19700101") == 0) return "";
    std::tm tm{};
    tm.tm_year = atoi(iso.substr(0, 4).c_str()) - 1900;
    tm.tm_mon  = atoi(iso.substr(4, 2).c_str()) - 1;
    tm.tm_mday = atoi(iso.substr(6, 2).c_str());
    if (iso.size() >= 15 && iso[8] == 'T') {
        tm.tm_hour = atoi(iso.substr(9, 2).c_str());
        tm.tm_min  = atoi(iso.substr(11, 2).c_str());
        tm.tm_sec  = atoi(iso.substr(13, 2).c_str());
    }
    time_t t = timegm(&tm);
    if (t < 82800) return "";   // unset -> caller resolves <defaultValue> or "never"
    long dur = (long)(time(nullptr) - t);
    if (dur < 0) dur = 0;
    auto ago = [](long n, const char* one, const char* many) {
        char b[64];
        snprintf(b, sizeof(b), n == 1 ? one : many, n);
        return std::string(b);
    };
    if (dur / 86400 > 0) return ago(dur / 86400, trDyn("%ld day ago"), trDyn("%ld days ago"));
    if (dur / 3600 > 0)  return ago(dur / 3600, trDyn("%ld hour ago"), trDyn("%ld hours ago"));
    if (dur / 60 > 0)    return ago(dur / 60, trDyn("%ld minute ago"), trDyn("%ld minutes ago"));
    return ago(dur, trDyn("%ld second ago"), trDyn("%ld seconds ago"));
}

// ES-DE playtime (FileData::getPlayTimeString): 1..119s -> "1 minute"; 2..119 min -> "N minutes";
// >= 120 min -> "N hours" with a ".tenth" fraction when the leftover minutes are >= 6 (minutes/6),
// mimicking how Steam presents play time. Returns "" for zero play time so the caller can pick the
// element's <defaultValue> first (ES-DE substitutes it for the "unknown" default; TextComponent.cpp:388).
static std::string esdePlayTimeString(const std::string& secsStr) {
    long secs = 0;
    if (!secsStr.empty()) secs = std::clamp(strtol(secsStr.c_str(), nullptr, 10), 0L, 2000000000L);
    int hour = (int)(secs / 3600), min = (int)((secs % 3600) / 60), sec = (int)(secs % 60);
    auto pl = [](int n, const char* one, const char* many) {
        char b[64];
        snprintf(b, sizeof(b), n == 1 ? one : many, n);
        return std::string(b);
    };
    if (hour == 0 && min == 0 && sec == 0) return "";   // unset -> caller resolves <defaultValue> or "unknown"
    if (hour == 0 && min == 0) return pl(1, trDyn("%d minute"), trDyn("%d minutes"));
    if (hour < 2) return pl(hour * 60 + min, trDyn("%d minute"), trDyn("%d minutes"));
    std::string h = std::to_string(hour);
    if (min >= 6) h += "." + std::to_string(min / 6);
    char out[64];
    snprintf(out, sizeof(out), trDyn("%s hours"), h.c_str());
    return out;
}

// ES-DE text metadata="rating": RatingComponent::getRatingValue expresses the stored 0..1 rating as a
// 0..5 star count rounded to a tenth (round(r / 0.1) / 10 * 5), so 0.8 -> "4", 0.7 -> "3.5". %g emits
// the value with the shortest form (no trailing zeros), matching ES-DE's default stringstream output.
static std::string esdeRatingValue(const std::string& rating) {
    float r = rating.empty() ? 0.0f : esdeNum(strtof(rating.c_str(), nullptr), 0.0f);
    float stars = (std::round(r / 0.1f) / 10.0f) * 5.0f;
    char buf[16]; snprintf(buf, sizeof(buf), "%g", (double)stars);
    return buf;
}

// ES-DE's RatingComponent uses two built-in star graphics when a <rating> element omits filledPath/
// unfilledPath (the common case - Linear, Slate and most themes rely on the defaults). They are a
// single five-point star: filled = solid, unfilled = outline only, both tinted by the element color.
// nano has no bundled resource tree, so materialise the same two SVGs into a cache dir on first use
// and hand their paths back for the shared esdeArtTex path to rasterise. Without this a themed rating
// row drew nothing (a scraped game's stars vanished on Linear/Slate).
static const char* kStarFilledSvg =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"128\" height=\"128\" viewBox=\"0 0 128 128\">"
    "<path d=\"m 64,17.090983 c -5.307206,0 -12.400847,25.54313 -16.694468,28.662627 -4.293619,3.119497 "
    "-30.778633,1.972687 -32.418649,7.020139 -1.640017,5.047453 20.460887,19.687168 22.100904,24.734622 "
    "1.640016,5.047452 -7.634984,29.881809 -3.341365,33.001309 4.29362,3.1195 25.046372,-13.37579 "
    "30.353578,-13.37579 5.307206,1e-6 26.059954,16.49529 30.353573,13.37579 4.29362,-3.11949 "
    "-4.981379,-27.953859 -3.341362,-33.001312 C 92.652228,72.460916 114.75313,57.821204 113.11312,52.773752 "
    "111.4731,47.726299 84.988083,48.873106 80.694463,45.753609 76.400844,42.634111 69.307206,17.090982 "
    "64,17.090983 Z\" style=\"fill:#ffffff;fill-opacity:1\"/></svg>";
static const char* kStarUnfilledSvg =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"128\" height=\"128\" viewBox=\"0 0 128 128\">"
    "<path d=\"m 64,17.090983 c -5.307206,0 -12.400847,25.54313 -16.694468,28.662627 -4.293619,3.119497 "
    "-30.778633,1.972687 -32.418649,7.020139 -1.640017,5.047453 20.460887,19.687168 22.100904,24.734622 "
    "1.640016,5.047452 -7.634984,29.881809 -3.341365,33.001309 4.29362,3.1195 25.046372,-13.37579 "
    "30.353578,-13.37579 5.307206,1e-6 26.059954,16.49529 30.353573,13.37579 4.29362,-3.11949 "
    "-4.981379,-27.953859 -3.341362,-33.001312 C 92.652228,72.460916 114.75313,57.821204 113.11312,52.773752 "
    "111.4731,47.726299 84.988083,48.873106 80.694463,45.753609 76.400844,42.634111 69.307206,17.090982 "
    "64,17.090983 Z\" style=\"fill:none;stroke:#ffffff;stroke-opacity:1;stroke-width:4;stroke-linejoin:round\"/></svg>";

std::string NanoMenu::esdeDefaultStarPath(bool filled) {
    static const char* kDir = "/data/system/nano_esde_themes/.defaults";
    std::string path = std::string(kDir) + (filled ? "/star_filled.svg" : "/star_unfilled.svg");
    if (access(path.c_str(), R_OK) != 0) {
        mkdir(kEsdeDataDir, 0755);   // not there on a device with only the build's own themes
        mkdir(kDir, 0755);
        if (FILE* f = fopen(path.c_str(), "wb")) {
            const char* svg = filled ? kStarFilledSvg : kStarUnfilledSvg;
            fwrite(svg, 1, strlen(svg), f);
            fclose(f);
        }
    }
    return access(path.c_str(), R_OK) == 0 ? path : std::string();
}

// ---------------------------------------------------------------- render

// The theme parsed for this surface's aspect ratio (the layout depends on it): the one for the other
// aspect is kept, so a monitor and the panel beside it, or the UI moving between them, swap rather
// than parse again unless something else (the focused system) changed meanwhile.
void NanoMenu::esdeDocForAspect() {
    if (!mEsdeDoc.valid() || mHeight <= 0) return;
    const float aspect = (float)mWidth / (float)mHeight;
    if (fabsf(mEsdeDocKey.aspect - aspect) < 0.01f) return;
    EsdeBuildKey want = mEsdeDocKey;
    want.aspect = aspect;
    if (want == mEsdeAspectFailKey && (int64_t)uptimeMillis() < mEsdeAspectFailUntilMs) return;
    mEsdeDoc.swap(mEsdeAltDoc);
    std::swap(mEsdeDocKey, mEsdeAltDocKey);
    mEsdeGamelistGrid = -1;   // the gamelist primary is the new theme's
    if (mEsdeDoc.valid() && mEsdeDocKey == want && mEsdeDocKey.set == want.set) return;
    if (!esdeBuildTheme(want, "aspect")) {   // keep drawing with the other aspect's theme for a minute
        mEsdeDoc.swap(mEsdeAltDoc);
        std::swap(mEsdeDocKey, mEsdeAltDocKey);
        mEsdeAltDocKey = EsdeBuildKey();
        mEsdeAspectFailKey = want;
        mEsdeAspectFailUntilMs = (int64_t)uptimeMillis() + 60000;
    }
}

bool NanoMenu::esdeSplit() const {
    // Not under a player on the monitor: the theme's video would take its decoder.
    // Only beside a monitor: a monitor as the second screen has no touchscreen for the game list.
    return mDualPanel && mTargetMonitor && !mUiOnPanel && !mSecondaryEglSurfaces.empty() && mPanelApp.empty() &&
           !ndsPlayerActive();
}

void NanoMenu::esdeSwapViewAnim() {
    EsdeViewAnim& o = mEsdeOtherViewAnim;
    std::swap(o.camOffset, mEsdeCamOffset);
    std::swap(o.camStart, mEsdeCamStart);
    std::swap(o.camTarget, mEsdeCamTarget);
    std::swap(o.camAnimDur, mEsdeCamAnimDur);
    std::swap(o.camAnimStart, mEsdeCamAnimStart);
    std::swap(o.camCursor, mEsdeCamCursor);
    std::swap(o.gridScroll, mEsdeGridScroll);
    std::swap(o.gridScrollStart, mEsdeGridScrollStart);
    std::swap(o.gridScrollTarget, mEsdeGridScrollTarget);
    std::swap(o.gridAnimDur, mEsdeGridAnimDur);
    std::swap(o.gridAnimStart, mEsdeGridAnimStart);
    std::swap(o.gridCursor, mEsdeGridCursor);
    std::swap(o.gridLastCursor, mEsdeGridLastCursor);
    std::swap(o.gridColumns, mEsdeGridColumns);
    std::swap(o.gridTransFactor, mEsdeGridTransFactor);
    std::swap(o.marqueeLbl, mEsdeMarqueeLbl);
    std::swap(o.marqueeStart, mEsdeMarqueeStart);
    std::swap(o.hScrollRom, mEsdeHScrollRom);
    std::swap(o.hScrollStart, mEsdeHScrollStart);
}

void NanoMenu::renderEsde() {
    ensureEsdeTheme();
    mEsdeArtUse.theme();
    esdeDocForAspect();
    {   // storage or the ES-DE folder came or went: the focused system's variant is chosen again
        const int mediaSig = (mStorageReady ? 1 : 0) | (mEsdeStoreWasOk ? 2 : 0);
        if (mediaSig != mEsdeMediaSig) {
            if (mEsdeMediaSig >= 0) mEsdeLoadedSysIdx = -1;
            mEsdeMediaSig = mediaSig;
            esdeMissingSetRecheck("storage changed");   // OA-37: a set on the card that came back or went
        }
    }
    if (mEsdeLoadedSysIdx >= 0 && mEsdeLoadedSysIdx < (int)mXmbSystems.size() &&
        mXmbSystems[mEsdeLoadedSysIdx].romDir == "androidgames") {
        // Android Games is focused: when the folder of its app icons changes (the helper saved or removed
        // one, or internal storage was unlocked after the card), the system's art and variant are chosen
        // again. Checked every 5 s, and only here: opening Android Games from another system looks anyway.
        const int64_t now = (int64_t)uptimeMillis();
        if (now - mEsdeAppIconsCheckMs > 5000) {
            mEsdeAppIconsCheckMs = now;
            struct stat st;
            const int64_t stamp = stat(nanoseam::apps::androidGamesIconDir(), &st) == 0
                                      ? (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec : 0;
            if (stamp != mEsdeAppIconsStamp) mEsdeLoadedSysIdx = -1;
            mEsdeAppIconsStamp = stamp;
        }
    }
    esdeRebuildSysList();
    if (!mEsdeGlPrefetched && !mEsdeSysList.empty()) esdeGamelistPrefetch();
    esdeGamelistAdopt();
    esdeVideoResolve();

    // Clear the deferred menu-help cache each frame; esdeDrawHelp re-sets it if a helpsystem
    // matching the current view exists, so a theme without one leaves renderEsdeMenu no stale
    // bar to redraw. The view's help rows are laid out again with its first helpsystem element.
    mEsdeHelpElem = nullptr;
    mEsdeHelpBars.clear();

    // Theme art decodes on worker threads (see esdeArtTex); the render thread only uploads finished
    // pictures, at most 6 per frame, so a heavy theme's first frames stay short.
    mEsdeDecodeBudget = 6;
    mEsdeArtPendingFrame = 0;
    esdeArtPump();
    // Decodes still running (sharper redecodes too): keep drawing frames so each lands when ready.
    if (!mEsdeArtPending.empty()) { mEsdeWantsFastFrame = true; mDisplayDirty = true; }

    // ES-DE draws text flat - no drop shadow or outline (its Font has none). nano's drawText
    // otherwise adds an outline/shadow (mTextOutlineMode), so force flat here and restore on exit,
    // as the DSi/Minima themes do, so the ES-DE typeface reads clean instead of haloed.
    const int esdePrevOutline = mTextOutlineMode;
    mTextOutlineMode = 2;

    // Per-system theme data (slate's info panel from systeminfo.xml, per-system band colours, the
    // game list's ${system.fullName} header) is resolved at load time, so re-parse it for the focused
    // system once the carousel settles on a new one. This is a cheap XML re-parse; the GL texture
    // caches and the carousel animation state are left untouched, so there is no flicker or reset.
    // Only the system view's carousel advances (and ends) its slide, so in a game list the slide is
    // not waited for: a list entered while the carousel was still sliding would otherwise keep the
    // system it was entered from, and every system flipped to from it would show that one's name.
    if (!mEsdeSysList.empty() && mEsdeSysSel >= 0 && mEsdeSysSel < (int)mEsdeSysList.size() &&
        (mEsdeCamAnimDur <= 0.0f || mEsdeInGamelist)) {
        int foc = mEsdeSysList[mEsdeSysSel];
        if (foc != mEsdeLoadedSysIdx) esdeReloadForSystem(foc);
    }
    if (mEsdePrebuildOpen && (mEsdeLoadedSysIdx >= 0 || mEsdeSysList.empty())) {
        mEsdePrebuildOpen = false;   // startup is over: drop (and stop) the builds not taken
        if (mEsdeBuilder) mEsdeBuilder->invalidate();
    }

    // mEsdeForceView lets a slide transition render either view (from the stored selection) so both
    // can be composited; 0 = follow the live mEsdeInGamelist.
    const bool inGamelist = mEsdeForceView ? (mEsdeForceView == 2) : mEsdeInGamelist;
    const bool gamelist = inGamelist && !mEsdeSysList.empty();
    const nanoesde::View* view =
        mEsdeDoc.valid() ? mEsdeDoc.view(gamelist ? "gamelist" : "system") : nullptr;
    // Touch: a swipe anywhere changes system, opens one or goes back; the primary adds its drag
    // and its entries over it. Not while a view transition plays.
    if (esdeHomeTouchLive())
        mTouch.swipe({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this](int axis, int dir) { esdeTouchSwipe(axis, dir); });

    // In-game overlay scrim: when nano is the overlay layer composited over a still-running app
    // (mOverlayMode && !mOverlayWallpaper), the dispatcher clears the frame to a translucent black
    // scrim so the app shows through (NanoMenuRender.cpp). The ES-DE home must then NOT repaint an
    // opaque background over that scrim - the same rule the XMB/DSi/Minima homes follow through their
    // own inGameScrim gate. Chrome (logos, text, metadata, the carousel/grid primary) is never
    // full-screen so it still draws over the scrim; only a screen-covering opaque background element
    // is skipped (esdeCoversScreen below). When the app is exited (mOverlayWallpaper true) this is
    // false and the full opaque home draws as normal.
    const bool esdeInGameScrim = overAppScrim();

    // Fallback: theme missing/invalid -> a readable notice instead of a blank panel.
    if (!view) {
        if (!esdeInGameScrim)   // over a live app: keep the notice text but not the opaque panel
            drawQuad(0, 0, (float)mWidth, (float)mHeight, 0.06f, 0.07f, 0.09f, 1.0f);
        float sc = std::min(mWidth, mHeight) * 0.03f / FONT_CHAR_H;   // font: shorter dim (ES-DE)
        char msg[512], setLine[256];
        if (mEsdeDoc.valid()) snprintf(msg, sizeof(msg), "%s", trDyn("ES-DE theme has no matching view"));
        else snprintf(msg, sizeof(msg), trDyn("ES-DE theme not loaded: %s"), trDyn(mEsdeDoc.error().c_str()));
        snprintf(setLine, sizeof(setLine), trDyn("set: %s"), mEsdeSetName.c_str());
        drawText(msg, mWidth * 0.06f, mHeight * 0.45f, sc, 0.9f, 0.9f, 0.95f, 1.0f);
        drawText(setLine, mWidth * 0.06f, mHeight * 0.52f,
                 sc * 0.8f, 0.7f, 0.7f, 0.75f, 1.0f);
        mTextOutlineMode = esdePrevOutline;
        return;
    }

    // --- small element helpers (lambdas so they can reach the private GL primitives) ---
    auto rectOf = [&](const nanoesde::Element* e, float& x, float& y, float& w, float& h) {
        float px = e->getPair("pos", 0, 0), py = e->getPair("pos", 1, 0);
        float sw = e->getPair("size", 0, 0), sh = e->getPair("size", 1, 0);
        if (sw <= 0 && sh <= 0) { sw = e->getPair("maxSize", 0, 0); sh = e->getPair("maxSize", 1, 0); }
        float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
        // Within 20 screens, so that every use as a whole number holds it.
        auto lim = [](float v) { return std::min(20.0f, std::max(-20.0f, esdeNum(v, 0.0f))); };
        w = lim(sw) * mWidth; h = lim(sh) * mHeight;
        x = lim(px) * mWidth - lim(ox) * w; y = lim(py) * mHeight - lim(oy) * h;
    };
    auto colorOf = [&](const nanoesde::Element* e, const char* key,
                       float dr, float dg, float db, float da, float out[4]) {
        if (!e->getColor(key, out)) { out[0] = dr; out[1] = dg; out[2] = db; out[3] = da; }
        out[3] *= e->getF("opacity", 1.0f);
    };
    // ES-DE scales a themed fontSize by the SHORTER screen dimension: screenWidth when the
    // panel is vertical (W<H), screenHeight when landscape (H<=W) - i.e. min(W,H) either way
    // (es-core Font.cpp getFromTheme + Font.h defaults). On a landscape panel min == height, so
    // this matches the old height-relative sizing; on a portrait panel it keeps text from being
    // (H/W)x too large.
    const float fontDim = (float)std::min(mWidth, mHeight);
    auto fontPx = [&](const nanoesde::Element* e, float defNorm) -> float {
        const float f = esdeNum(e->getF("fontSize", defNorm), defNorm);
        return (f >= 0.0f && f <= 1.5f ? f : defNorm) * fontDim / (float)FONT_CHAR_H;   // ES-DE's range; not NaN
    };
    // True when an element is a screen-covering, effectively-opaque background (a theme wallpaper:
    // full-screen <image>/<video>/<animation> or a full-screen solid colour band). ES-DE has no
    // nano-synthesized background - the wallpaper is an ordinary element that spans the viewport - so
    // it is detected by geometry + tint opacity rather than by name. A partial element (chrome) or a
    // translucent one (already composites the app through) is left alone.
    auto esdeCoversScreen = [&](const nanoesde::Element* e) -> bool {
        if (e->type != "image" && e->type != "video" && e->type != "animation") return false;
        float bw = 0.0f, bh = 0.0f;
        if (e->has("cropSize")) {                       // cropSize cover-fit box (e.g. Canvas 1 1 wallpaper)
            bw = e->getPair("cropSize", 0, 1.0f) * mWidth;
            bh = e->getPair("cropSize", 1, 1.0f) * mHeight;
        } else {
            float ex, ey; rectOf(e, ex, ey, bw, bh);    // <size>/<maxSize> box
            if ((bw <= 1.0f || bh <= 1.0f) && (e->type == "video" || e->type == "animation"))
                { bw = (float)mWidth; bh = (float)mHeight; }   // fullBg video/animation (no explicit box)
        }
        if (bw < mWidth * 0.985f || bh < mHeight * 0.985f) return false;   // not full-screen
        float col[4]; colorOf(e, "color", 1, 1, 1, 1, col);
        return col[3] >= 0.98f;                                            // opaque tint only
    };
    // Resolve a text element's fontPath to an mFtFaces index so its text is drawn in the theme's
    // own typeface (Art Book Next's Mulish, etc.) rather than the default UI font. -1 = default.
    auto faceOf = [&](const nanoesde::Element* e) -> int {
        return e ? esdeFontFace(e->getPath("fontPath")) : -1;
    };
    auto drawAligned = [&](const std::string& s, float x, float y, float w, float sc,
                           const char* align, float col[4], int face = -1) {
        float tw = measureText(s.c_str(), sc, face);
        float tx = x;
        if (align && !strcmp(align, "center")) tx = x + (w - tw) * 0.5f;
        else if (align && !strcmp(align, "right")) tx = x + (w - tw);
        drawText(s.c_str(), tx, y, sc, col[0], col[1], col[2], col[3], face);
    };
    // Greedy word-wrap into [x,y] width boxW, clipped to boxH rows (ES-DE container text such as
    // the gamelist synopsis). Splits on whitespace and honors embedded newlines.
    auto drawWrapped = [&](const std::string& s, float x, float y, float boxW, float boxH,
                           float sc, float lineSp, const char* align, float col[4],
                           const std::string& scrollKey = std::string(), int face = -1,
                           const char* vAlign = nullptr, float startDelayMs = 4500.0f,
                           float scrollSpeedConst = 4.0f, float resetDelayMs = 7000.0f,
                           bool ellipsize = false) {
        float lineH = sc * FONT_CHAR_H * (lineSp > 0 ? lineSp : 1.0f);
        std::vector<std::string> lines;
        std::string cur, tok;
        auto flush = [&]() { lines.push_back(cur); cur.clear(); };
        auto pushWord = [&](const std::string& wd) {
            if (wd.empty()) return;
            std::string trial = cur.empty() ? wd : cur + " " + wd;
            if (measureText(trial.c_str(), sc, face) <= boxW) { cur = trial; return; }
            // Doesn't fit alongside the current line content: break the line first.
            if (!cur.empty()) flush();
            // The word fits on its own line, or there is no width budget to honour.
            if (boxW <= 0.0f || measureText(wd.c_str(), sc, face) <= boxW) { cur = wd; return; }
            // ES-DE Font::wrapText breaks a single word that is wider than the line at the character
            // boundary (a long game name like "AEROGAUGE" splits to "AEROGAU"/"GE" in a narrow covers-
            // carousel item box), rather than letting it overrun. Split on UTF-8 code points.
            std::string chunk;
            for (size_t i = 0; i < wd.size(); ) {
                size_t j = i + 1;
                while (j < wd.size() && (((unsigned char)wd[j]) & 0xC0) == 0x80) j++;
                std::string piece = wd.substr(i, j - i);
                if (!chunk.empty() && measureText((chunk + piece).c_str(), sc, face) > boxW) {
                    lines.push_back(chunk); chunk = piece;
                } else {
                    chunk += piece;
                }
                i = j;
            }
            cur = chunk;
        };
        size_t n = s.size();
        for (size_t k = 0; k <= n; k++) {
            char ch = k < n ? s[k] : ' ';
            if (ch == '\n') { pushWord(tok); tok.clear(); flush(); }
            else if (ch == ' ' || ch == '\t') { pushWord(tok); tok.clear(); }
            else tok.push_back(ch);
        }
        if (!cur.empty()) flush();

        // ES-DE seats a text block's first baseline at (yTop + yBot)/2 below the box top
        // (Font::buildTextCache with offsetY 0: yTop = the 'S' cap-height bearing, yBot =
        // em*lineSpacing), which leaves a top margin of (yBot - yTop)/2 above the first line.
        // nano's drawText seats the baseline 0.8*em below the draw origin, so add the shortfall
        // as a first-line top inset to reproduce ES-DE's vertical text centering - without it a
        // gamelist description (or any wrapped block) rides ~0.4*em too high inside its box.
        float emPx = sc * (float)FONT_CHAR_H;
        int capRpx = (int)lroundf(emPx); if (capRpx < 6) capRpx = 6;
        const GlyphInfo* capG = ensureGlyph('S', capRpx, face);
        float yTopCap = capG ? (float)capG->bearingY : emPx * 0.72f;
        float yBotLine = emPx * (lineSp > 0 ? lineSp : 1.0f);
        float topInset = (yTopCap + yBotLine) * 0.5f - emPx * 0.8f;

        float contentH = topInset + (float)lines.size() * lineH;
        // ES-DE ScrollableContainer: when a description overflows its box it pauses 4.5s at the
        // top, scrolls up, pauses 7s at the bottom, then fades back to the top. Only engaged when
        // a scrollKey (the game id) is supplied and the text is taller than the box.
        bool scrollMode = !scrollKey.empty() && boxH > 0.0f && contentH > boxH + 1.0f;
        float scrollY = 0.0f;
        if (scrollMode) {
            const int64_t kDelay = (int64_t)startDelayMs, kReset = (int64_t)resetDelayMs;  // containerStartDelay / containerResetDelay (ES-DE defaults 4500 / 7000)
            // ES-DE ScrollableContainer crawl speed = ms per pixel step =
            //   rowModifier * clamp(contentW/(fontSize*1.3),10,40) * (AUTO_SCROLL_SPEED/scrollSpeed)
            //   / resolutionModifier,  resolutionModifier = min(screenW,screenH)/1080,
            //   rowModifier = lines<8 ? lines/8 : 1  (fewer visible lines scroll faster).
            float fontSizePx = sc * FONT_CHAR_H;
            float widthUnits = fontSizePx > 0.0f ? boxW / (fontSizePx * 1.3f) : 10.0f;
            float speedMod = std::min(40.0f, std::max(10.0f, widthUnits));
            float resMod = (float)std::min(mWidth, mHeight) / 1080.0f;
            if (resMod <= 0.0f) resMod = 1.0f;
            speedMod = speedMod * scrollSpeedConst / resMod;  // AUTO_SCROLL_SPEED/containerScrollSpeed (default 4.0)
            float visLines = lineH > 0.0f ? boxH / lineH : 8.0f;
            float rowModifier = visLines < 8.0f ? visLines / 8.0f : 1.0f;
            float msPerPx = rowModifier * speedMod;
            if (msPerPx < 1.0f) msPerPx = 1.0f;
            float maxScroll = contentH - boxH;
            int64_t now = (int64_t)uptimeMillis();
            if (scrollKey != mEsdeDescKey) {
                mEsdeDescKey = scrollKey; mEsdeDescStart = now; mEsdeDescAtEnd = false;
            }
            int64_t elapsed = now - mEsdeDescStart;
            if (elapsed >= kDelay) {
                float px = (float)(elapsed - kDelay) / msPerPx;
                if (px >= maxScroll) {
                    scrollY = maxScroll;
                    if (!mEsdeDescAtEnd) { mEsdeDescAtEnd = true; mEsdeDescEndStart = now; }
                    else if (now - mEsdeDescEndStart >= kReset) {
                        mEsdeDescStart = now; mEsdeDescAtEnd = false; scrollY = 0.0f;
                    }
                } else scrollY = px;
            }
            mEsdeWantsFastFrame = true; mDisplayDirty = true;   // keep animating while it scrolls
        }

        if (scrollMode) {
            // A Thai tone mark of the first line stands above the inset of a theme with a tight line spacing.
            const float over = !lines.empty() && nanothai::hasToneMark(lines[0].c_str())
                                   ? fmaxf(0.0f, nanothai::aboveLine(emPx * mUserFontScale) - topInset) : 0.0f;
            scissorLogicalRect(x, y - over, boxW, boxH + over);
            for (int li = 0; li < (int)lines.size(); li++) {
                float ly = y + topInset - scrollY + li * lineH;
                if (ly > y + boxH || ly + lineH < y) continue;   // cull off-box lines
                float tw = measureText(lines[li].c_str(), sc, face), tx = x;
                if (align && !strcmp(align, "center")) tx = x + (boxW - tw) * 0.5f;
                else if (align && !strcmp(align, "right")) tx = x + (boxW - tw);
                drawText(lines[li].c_str(), tx, ly, sc, col[0], col[1], col[2], col[3], face);
            }
            glDisable(GL_SCISSOR_TEST);
        } else {
            int maxLines = boxH > 0 ? (int)(boxH / lineH) : (int)lines.size();
            if (maxLines < 1) maxLines = 1;
            // ES-DE TextComponent appends a horizontal ellipsis (U+2026) to the last visible line
            // when the wrapped text overflows the fixed box and horizontal scrolling is off, rather
            // than hard-clipping mid-word (the carousel item name does this). Trim the last shown line
            // until it plus the ellipsis fits boxW.
            if (ellipsize && (int)lines.size() > maxLines && maxLines >= 1) {
                std::string last = lines[maxLines - 1];
                const char* ell = "\xE2\x80\xA6";   // U+2026
                while (!last.empty() && measureText((last + ell).c_str(), sc, face) > boxW) {
                    // drop a whole UTF-8 code point off the end
                    size_t cut = last.size() - 1;
                    while (cut > 0 && (((unsigned char)last[cut]) & 0xC0) == 0x80) cut--;
                    last.erase(cut);
                    while (!last.empty() && last.back() == ' ') last.pop_back();
                }
                lines[maxLines - 1] = last + ell;
            }
            // ES-DE positions a text block that FITS its box by verticalAlignment (default CENTER),
            // not pinned to the top (TextComponent yOff, :283-301): a single-line name in a tall box
            // (Catppuccin's game-name, origin-centred 0.13-tall box) centres. Only an overflowing block
            // stays top-anchored (handled by the scroll path above).
            float blockVOff = 0.0f;
            if (boxH > contentH) {
                if (vAlign && !strcmp(vAlign, "top")) blockVOff = 0.0f;
                else if (vAlign && !strcmp(vAlign, "bottom")) blockVOff = boxH - contentH;
                else blockVOff = (boxH - contentH) * 0.5f;   // center = ES-DE default
            }
            for (int li = 0; li < (int)lines.size() && li < maxLines; li++) {
                float tw = measureText(lines[li].c_str(), sc, face), tx = x;
                if (align && !strcmp(align, "center")) tx = x + (boxW - tw) * 0.5f;
                else if (align && !strcmp(align, "right")) tx = x + (boxW - tw);
                drawText(lines[li].c_str(), tx, y + blockVOff + topInset + li * lineH, sc, col[0], col[1], col[2], col[3], face);
            }
        }
    };

    // Current game/system context for metadata + art binding.
    const std::string curRom =
        (gamelist && mEsdeSysSel < (int)mEsdeSysList.size())
            ? [&] {
                  const auto& sys = esdeSys(esdeFocused());
                  return (mEsdeGameSel >= 0 && mEsdeGameSel < (int)sys.roms.size())
                             ? sys.roms[mEsdeGameSel] : std::string();
              }()
            : std::string();

    // The primary navigation element (systems carousel / games textlist / grid). Drawn INLINE
    // at its own zIndex position (ES-DE draws strictly by zIndex) so higher-zIndex chrome
    // (logo, clock, systemstatus, helpsystem) paints on top of it rather than being covered.
    auto drawPrimary = [&](const nanoesde::Element* primary) {
        float x, y, w, h; rectOf(primary, x, y, w, h);
        // Set once the carousel band clip is established (below); a cover item restores this instead
        // of blanket-disabling the scissor, so it does not strip the band clip off later items.
        bool carClip = false;
        const bool isCarousel = primary->type == "carousel";
        const bool isGrid = primary->type == "grid";
        // ES-DE CarouselComponent::applyTheme seeds size = (1.0, 0.23240) and pos = (0, 0.38378)
        // BEFORE reading theme values, so a variant that omits the carousel's pos/size (e.g.
        // slate's noGameMedia system view, reached via the noMedia trigger) still gets a centred
        // full-width band instead of collapsing to the top-left. Apply the same defaults for any
        // missing axis, re-anchoring by origin.
        if (isCarousel && (!primary->has("size") || !primary->has("pos"))) {
            float ox = primary->getPair("origin", 0, 0), oy = primary->getPair("origin", 1, 0);
            if (!primary->has("size") && !primary->has("maxSize")) {
                w = mWidth; h = mHeight * 0.23240f;
            }
            float px = primary->has("pos") ? primary->getPair("pos", 0, 0.0f) : 0.0f;
            float py = primary->has("pos") ? primary->getPair("pos", 1, 0.0f) : 0.38378f;
            x = px * mWidth - ox * w;
            y = py * mHeight - oy * h;
        }
        int count = gamelist
                        ? (mEsdeSysSel < (int)mEsdeSysList.size()
                               ? (int)esdeSys(esdeFocused()).roms.size() : 0)
                        : (int)mEsdeSysList.size();
        int sel = gamelist ? mEsdeGameSel : mEsdeSysSel;
        const bool touchRec = esdeHomeTouchLive();   // its drag and entries take touch
        const TouchRect touchArea{x, y, w, h};
        auto label = [&](int i) -> std::string {
            if (gamelist) {
                const auto& sys = esdeSys(esdeFocused());
                bool haveRom = (i >= 0 && i < (int)sys.roms.size());
                // ES-DE labels each game by its <name> metadata (gamelist.xml), not the filename-
                // derived display name, so a game named "Dangan" whose file is "Dangan GB.gb" reads
                // "Dangan" like the control. Fall back to nano's display name when no metadata name.
                const ScrapeEntry* se = haveRom ? esdeMetaFor(sys.roms[i]) : nullptr;
                std::string nm;
                int gs = -1, gi = -1;
                if (se && !se->title.empty()) nm = se->title;
                else if (esdeRowGame(i, &gs, &gi) && gi < (int)mXmbSystems[gs].displayNames.size())
                    nm = mXmbSystems[gs].displayNames[gi];
                // ES-DE's TextListComponent prepends a favourite indicator (the Font Awesome star
                // U+F005, or "* " in ascii mode) before a favourited game, gated by the textlist's
                // <indicators> (default "symbols"; "none" disables it). Only the textlist primary
                // shows it (GamelistBase), never the carousel/grid, and never in a favourites
                // collection (nano has none). The star renders through nano's FA fallback face.
                if (haveRom && !isCarousel && !isGrid &&
                    esdeIsFavorite(sys.roms[i], se)) {
                    std::string ind = primary->getS("indicators", std::string("symbols"));
                    if (ind == "ascii")     nm = "* " + nm;
                    else if (ind != "none") nm = "\xEF\x80\x85  " + nm;   // U+F005 + two spaces
                }
                return nm;
            }
            // System view: ES-DE labels each entry with the system's FULL name (getFullName from
            // es_systems.xml), not the short id, so map nano's system to its ES-DE full name and
            // fall back to nano's own name for a non-standard system.
            if (i < 0 || i >= (int)mEsdeSysList.size()) return std::string();
            return esdeShownName(esdeSys(mEsdeSysList[i]));
        };
        // Per-cell rom path for the grid's cover art (reuses the sys.roms indexing).
        auto gameRom = [&](int i) -> std::string {
            if (!gamelist || mEsdeSysSel >= (int)mEsdeSysList.size()) return std::string();
            const auto& sys = esdeSys(esdeFocused());
            return (i >= 0 && i < (int)sys.roms.size()) ? sys.roms[i] : std::string();
        };

        if (count <= 0) {
            // "No systems" only once the games were read with the drives in (NanoLibraryRead.h): before
            // that (no list kept from an earlier start) the library is unknown. In the middle of the
            // element (of the screen, on an axis the theme gives no size), as
            // high as the text of a menu, and never wider than the element: a theme's header may cover
            // the element's top.
            // Applications has no game list: the panel beside a monitor names what A opens there.
            const char* msg = gamelist ? trDyn(esdeFocused() == nanoesdeplatforms::kApps ? "Applications" : "No games")
                              : mLibraryRead.known() ? trDyn("No systems") : trDyn("Scanning for games...");
            const float bw = w > 0 ? w : (float)mWidth, bh = h > 0 ? h : (float)mHeight;
            const float bx = w > 0 ? x : 0.0f, by = h > 0 ? y : 0.0f;
            float px = std::min(bh * 0.6f, mHeight * 0.05f);
            float tw = measureText(msg, px / FONT_CHAR_H);
            if (tw > bw * 0.9f) { px *= bw * 0.9f / tw; tw = bw * 0.9f; }
            drawText(msg, bx + (bw - tw) * 0.5f, by + (bh - px) * 0.5f, px / FONT_CHAR_H, 0.8f, 0.8f, 0.85f, 1.0f);
        } else if (isCarousel) {
            // ES-DE horizontal carousel (CarouselComponent): items sit at fixed positions
            // spaced by itemSpacing = ((size - itemSize*maxItemCount)/maxItemCount) + itemSize;
            // a floating "camera offset" (mEsdeCamOffset) slides across them and the item under
            // it is centred. The index wraps, so the strip loops seamlessly with no black edges.
            // ES-DE fills the carousel box with its background band before the items (drawRect over
            // the whole carousel using color/colorEnd, gradientType direction). The DEFAULT band is
            // 0xFFFFFFD8 (white, alpha 0.847), NOT transparent (CarouselComponent.h:1335), so a theme
            // that omits <color> (carbon) still shows the light band; a theme wanting none sets
            // color=00000000 explicitly (art-book-next, aura, canvas, modern, analogue). nano
            // defaulted this to transparent and drew nothing, dropping carbon's band. Seed the
            // upstream default so it survives, honour a colour->colorEnd gradient like ES-DE.
            float carBg[4] = {1.0f, 1.0f, 1.0f, 0xD8 / 255.0f};   // ES-DE default 0xFFFFFFD8
            primary->getColor("color", carBg);                    // theme override (may be 00000000)
            float carEnd[4]; bool carGrad = primary->getColor("colorEnd", carEnd);
            bool carGradHoriz = primary->getS("gradientType", std::string("horizontal")) != "vertical";
            // In-game overlay: a normal (partial) carousel band is chrome and still draws over the
            // scrim, but a band that fills the whole screen opaquely would re-occlude the app, so skip
            // only that case (mirrors esdeCoversScreen for the primary's own band).
            bool carFullOpaque = (w >= mWidth * 0.985f && h >= mHeight * 0.985f && carBg[3] >= 0.98f && !carGrad);
            if (w > 1 && h > 1 && !(esdeInGameScrim && carFullOpaque) &&
                (carBg[3] > 0.0f || (carGrad && carEnd[3] > 0.0f))) {
                if (carGrad && (carEnd[0] != carBg[0] || carEnd[1] != carBg[1] ||
                                carEnd[2] != carBg[2] || carEnd[3] != carBg[3]))
                    drawIconTexFx(esdeWhiteTex(), x, y, w, h, carBg[0], carBg[1], carBg[2], carBg[3],
                                  0.0f, 1.0f, 0.0f, 0.0f, carEnd, carGradHoriz);
                else
                    drawQuad(x, y, w, h, carBg[0], carBg[1], carBg[2], carBg[3]);
            }
            float maxItemCount = primary->getF("maxItemCount", 3.0f);
            maxItemCount = std::min(30.0f, std::max(0.5f, maxItemCount));   // ES-DE clamp
            float itemScale = std::min(3.0f, std::max(0.2f, primary->getF("itemScale", 1.2f)));
            // Distance-based item shading: unfocused items fade to unfocusedItemOpacity
            // (default 0.5) and dim toward unfocusedItemDimming (default 1.0 = off), both
            // interpolated to full at the centre, exactly as CarouselComponent does.
            float unfOpacity = std::min(1.0f, std::max(0.0f, primary->getF("unfocusedItemOpacity", 0.5f)));
            float unfDimming = std::min(1.0f, std::max(0.0f, primary->getF("unfocusedItemDimming", 1.0f)));
            // ES-DE sizes carousel items relative to the SCREEN (not the carousel box), default
            // {0.25, 0.155}, clamped to [0.05, 1.0] (CarouselComponent).
            float isx = std::min(1.0f, std::max(0.05f, primary->getPair("itemSize", 0, 0.25f)));
            float isy = std::min(1.0f, std::max(0.05f, primary->getPair("itemSize", 1, 0.155f)));
            float itemW = isx * mWidth;
            float itemH = isy * mHeight;
            // ES-DE carousel type: horizontal (items along X) or vertical (items along Y, e.g.
            // Analogue OS Menu's gamelist carousel). The spacing/slide axis swaps accordingly; the
            // wheel variants fall back to their straight axis here. ES-DE's tokens are camelCase:
            // horizontal | vertical | horizontalWheel | verticalWheel (CarouselComponent.h:1345),
            // so only the two vertical tokens select the Y axis.
            std::string carType = primary->getS("type", std::string("horizontal"));
            bool isVertical = (carType == "vertical" || carType == "verticalWheel");
            float spacing = isVertical
                ? ((h - itemH * maxItemCount) / maxItemCount) + itemH
                : ((w - itemW * maxItemCount) / maxItemCount) + itemW;
            if (spacing < 1.0f) spacing = isVertical ? itemH : itemW;
            if (touchRec) esdeTouchListZone(touchArea, gamelist, isVertical ? TouchZones::kUpDown : TouchZones::kAcross, spacing);
            // ES-DE WHEEL carousels (verticalWheel / horizontalWheel): items are NOT laid out along a
            // straight axis. They sit co-located at the wheel centre (itemSpacing stays {0,0}) and each
            // one is rotated by itemRotation*distance about a pivot itemRotationOrigin*itemSize away, so
            // the items trace an arc and each tilts by that angle (CarouselComponent.h:490 isWheel,
            // :745 itemSpacing{0,0}, :1128-1145 the per-item translate-rotate-translate). Non-wheel
            // carousels ignore all of this. Defaults itemRotation 7.5, itemRotationOrigin {-3,0.5}
            // (CarouselComponent.h:248). Everything below is gated on isWheel so straight carousels are
            // untouched.
            const bool isWheel = (carType == "verticalWheel" || carType == "horizontalWheel");
            // ES-DE itemAxisHorizontal (CarouselComponent.h:1147): when set, a wheel positions each
            // item along its arc but keeps the item box UPRIGHT (the rotation is discarded from the
            // draw transform, only the arc position is kept), so a marquee/text wheel curves without
            // tilting each label. This also zeroes the pivot's cross-axis (yOffTrans) for a vertical
            // wheel (CarouselComponent.h:1132).
            const bool wheelAxisHoriz = primary->getB("itemAxisHorizontal", false);
            // wheelHorizontalAlignment (vertical wheel) / wheelVerticalAlignment (horizontal wheel)
            // seat the focused item against an edge of the component box rather than its centre
            // (CarouselComponent.h:785-810,760-780). Parsed here, applied to cx/cyc below.
            const std::string wheelHAlign = primary->getS("wheelHorizontalAlignment", std::string("center"));
            const std::string wheelVAlign = primary->getS("wheelVerticalAlignment", std::string("center"));
            float wheelDegPerDist = 0.0f, wheelPivotX = 0.0f, wheelPivotY = 0.0f;
            if (isWheel) {
                wheelDegPerDist = primary->getF("itemRotation", 7.5f);
                float wroX = primary->getPair("itemRotationOrigin", 0, -3.0f);
                float wroY = primary->getPair("itemRotationOrigin", 1, 0.5f);
                // xOffTrans/yOffTrans = -itemRotationOrigin * itemSize; a horizontalWheel, or any wheel
                // with itemAxisHorizontal, makes the item axis horizontal so its pivot has no cross-axis
                // (Y) component.
                wheelPivotX = -wroX * itemW;
                wheelPivotY = (carType == "horizontalWheel" || wheelAxisHoriz) ? 0.0f : -wroY * itemH;
            }
            // Cross-axis item centre honouring itemHorizontalAlignment (vertical carousels) and
            // itemVerticalAlignment (horizontal carousels), mirroring ES-DE's xOff/yOff
            // (CarouselComponent.h:815-831): left/top seats the item box against the near edge,
            // right/bottom against the far edge, else centred. Default centre = unchanged.
            std::string itemHA = primary->getS("itemHorizontalAlignment", std::string());
            std::string itemVA = primary->getS("itemVerticalAlignment", std::string());
            float cx = isVertical
                       ? ((itemHA == "left")  ? x + itemW * 0.5f
                          : (itemHA == "right") ? x + w - itemW * 0.5f
                                                : x + w * 0.5f)
                       : x + w * 0.5f;
            float cyc = !isVertical
                        ? ((itemVA == "top")    ? y + itemH * 0.5f
                           : (itemVA == "bottom") ? y + h - itemH * 0.5f
                                                  : y + h * 0.5f)
                        : y + h * 0.5f;
            // ES-DE wheel edge alignment (CarouselComponent.h:756-810): a wheel seats its focused item
            // against the LEFT/RIGHT edge (vertical wheel, wheelHorizontalAlignment) or TOP/BOTTOM edge
            // (horizontal wheel, wheelVerticalAlignment) of the component box, plus the enlarged-item
            // margin scaleSize = itemExtent*(itemScale-1). nano previously centred every wheel, so a
            // left/right seated wheel (Artflix's marquee wheel) sat off in the wrong place or off-screen.
            // These override the straight-carousel cross-axis centre computed above; the base value
            // (mSize-mItemSize)/2 + itemSize/2 reduces to mSize/2 (centred item) for the CENTER default.
            if (isWheel) {
                if (carType == "verticalWheel") {
                    float scaleSize = itemW * itemScale - itemW;
                    float xOff = (w - itemW) * 0.5f;
                    if (wheelHAlign == "right") {
                        xOff += w * 0.5f;
                        if (itemHA == "left")       xOff -= itemW * 0.5f + scaleSize;
                        else if (itemHA == "right") xOff -= itemW * 0.5f;
                        else                        xOff -= itemW * 0.5f + scaleSize * 0.5f;
                    } else if (wheelHAlign == "left") {
                        xOff -= w * 0.5f;
                        if (itemHA == "left")       xOff += itemW * 0.5f;
                        else if (itemHA == "right") xOff += itemW * 0.5f + scaleSize;
                        else                        xOff += itemW * 0.5f + scaleSize * 0.5f;
                    } else {  // center
                        if (itemHA == "right")      xOff += scaleSize * 0.5f;
                        else if (itemHA == "left")  xOff -= scaleSize * 0.5f;
                    }
                    cx  = x + xOff + itemW * 0.5f;
                    cyc = y + h * 0.5f;
                } else {  // horizontalWheel
                    float scaleSize = itemH * itemScale - itemH;
                    float yOff = (h - itemH) * 0.5f;
                    if (wheelVAlign == "top") {
                        yOff -= h * 0.5f;
                        if (itemVA == "top")        yOff += itemH * 0.5f;
                        else if (itemVA == "bottom") yOff += itemH * 0.5f + scaleSize;
                        else                        yOff += itemH * 0.5f + scaleSize * 0.5f;
                    } else if (wheelVAlign == "bottom") {
                        yOff += h * 0.5f;
                        if (itemVA == "top")        yOff -= itemH * 0.5f + scaleSize;
                        else if (itemVA == "bottom") yOff -= itemH * 0.5f;
                        else                        yOff -= itemH * 0.5f + scaleSize * 0.5f;
                    } else {  // center
                        if (itemVA == "bottom")     yOff += scaleSize * 0.5f;
                        else if (itemVA == "top")   yOff -= scaleSize * 0.5f;
                    }
                    cx  = x + w * 0.5f;
                    cyc = y + yOff + itemH * 0.5f;
                }
            }
            // ES-DE horizontalOffset/verticalOffset (CarouselComponent.h:833-834): a uniform
            // per-item shift of mSize.x*hOff / mSize.y*vOff (clamped [-1,1]) applied to EVERY
            // item regardless of orientation, so a theme can seat the wheel off-centre (canvas
            // pushes its marquee strip left, aura drops its boxart row down). Fold it into the
            // base centres; both axes shift together as ES-DE does. Dropped at parse before, so
            // these carousels sat centred. No-op at the 0 default.
            {
                auto cl11 = [](float v) { return std::min(1.0f, std::max(-1.0f, v)); };
                cx  += (float)w * cl11(primary->getF("horizontalOffset", 0.0f));
                cyc += (float)h * cl11(primary->getF("verticalOffset", 0.0f));
            }
            float imgC[4] = {1, 1, 1, 1}; primary->getColor("imageColor", imgC);
            float unC[4]; colorOf(primary, "textColor", 0.85f, 0.85f, 0.85f, 0.6f, unC);
            // ES-DE CarouselComponent seeds mTextSelectedColor from mTextColor (CarouselComponent.cpp
            // :1786) and only overrides it when the theme sets textSelectedColor, so the focused item
            // shares the textColor unless told otherwise - analogue-os-menu's carousel sets only
            // textColor 000000 (black on its fafafa plate), so the selected name must be black, not
            // white. nano used to default the selected colour to white, painting the focused item's
            // name invisibly onto its light plate.
            float selC[4];
            if (primary->has("textSelectedColor")) colorOf(primary, "textSelectedColor", 1, 1, 1, 1, selC);
            else { selC[0] = unC[0]; selC[1] = unC[1]; selC[2] = unC[2]; selC[3] = unC[3]; }
            const std::string artTmpl = gamelist ? std::string() : primary->getPath("staticImage");
            const std::string defTmpl = gamelist ? std::string() : primary->getPath("defaultImage");

            // Advance the eased camera offset toward the current cursor (shortest wrapped path).
            const float posMax = (float)count;
            if (mEsdeCamCursor < 0) {                        // first frame: snap, no slide
                mEsdeCamOffset = (float)sel; mEsdeCamCursor = sel; mEsdeCamAnimDur = 0.0f;
            } else if (sel != mEsdeCamCursor) {              // cursor moved: start a new slide
                float startPos = mEsdeCamOffset, target = (float)sel, endPos = target;
                float dist = fabsf(endPos - startPos);
                if (fabsf(target + posMax - startPos) < dist) endPos = target + posMax;
                else if (fabsf(target - posMax - startPos) < dist) endPos = target - posMax;
                mEsdeCamStart = startPos; mEsdeCamTarget = endPos;
                mEsdeCamAnimStart = (int64_t)uptimeMillis(); mEsdeCamAnimDur = 400.0f;
                mEsdeCamCursor = sel;
            }
            if (mEsdeCamAnimDur > 0.0f) {
                float t = (float)((int64_t)uptimeMillis() - mEsdeCamAnimStart) / mEsdeCamAnimDur;
                if (t >= 1.0f) { t = 1.0f; mEsdeCamAnimDur = 0.0f; }
                else { mEsdeWantsFastFrame = true; mDisplayDirty = true; }   // keep rendering until settled
                float te = 1.0f - (1.0f - t) * (1.0f - t);   // ease-out (ES-DE curve)
                float f = mEsdeCamTarget * te + mEsdeCamStart * (1.0f - te);
                while (f < 0.0f) f += posMax;
                while (f >= posMax) f -= posMax;
                mEsdeCamOffset = f;
            }
            const float camOffset = mEsdeCamOffset;

            int center = (int)floorf(camOffset + 0.5f);
            int span = (int)ceilf(maxItemCount / 2.0f) + 3;
            // A wheel draws a fixed count each side (itemsBeforeCenter/After, default 8), NOT maxItemCount
            // (CarouselComponent.h:499). Replace the span with that count so e.g. aura's fullscreen logo
            // (itemsBeforeCenter/After 0) shows only the focused item instead of over-drawing stacked
            // neighbours. Capped so a huge count cannot blow the per-frame draw budget.
            if (isWheel) {
                // itemsBeforeCenter/itemsAfterCenter are UINT props, so they must be read from the
                // integer field (getU); getF returns 0 for a UINT prop, which collapsed the span to
                // zero and drew ONLY the focused item (the whole wheel of neighbours vanished).
                int wb = (int)primary->getU("itemsBeforeCenter", 8);
                int wa = (int)primary->getU("itemsAfterCenter", 8);
                span = std::min(12, std::max(wb, wa));
            }
            // A page of games (esdePage): what fits the box; of a wheel, the entries whose middle is in sight.
            const TouchRect inSight = touchArea.clippedTo({0.0f, 0.0f, (float)mWidth, (float)mHeight});
            int wheelShown = 0;
            auto wrapIdx = [&](int v) { int n = count; return ((v % n) + n) % n; };
            auto drawItem = [&](int iRaw) {
                int idx = wrapIdx(iRaw);
                float distance = (float)iRaw - camOffset;
                // ES-DE selectedItemMargins: open a gap around the selected item along the scroll
                // axis - items BEFORE it shift by -margin.x, items AFTER it by +margin.y (the pair
                // is clamped [-1,1] and scaled by screen height (vertical) / width (horizontal)),
                // scaled by |distance| for the near items during a slide (CarouselComponent.h:945-962).
                float selMargin = 0.0f;
                if (primary->has("selectedItemMargins")) {
                    auto cl11 = [](float v) { return std::min(1.0f, std::max(-1.0f, v)); };
                    float mBefore = cl11(primary->getPair("selectedItemMargins", 0, 0.0f));
                    float mAfter = cl11(primary->getPair("selectedItemMargins", 1, 0.0f));
                    float dim = isVertical ? (float)mHeight : (float)mWidth;
                    if (distance < 0.0f) selMargin = -mBefore * dim;
                    else if (distance > 0.0f) selMargin = mAfter * dim;
                    if (fabsf(distance) < 1.0f) selMargin *= fabsf(distance);
                }
                // Items slide along X (horizontal) or Y (vertical); the other axis stays centred.
                // A wheel instead rotates each item about the pivot: pos = centre + (R(angle)-I)*pivot,
                // angle = itemRotation*distance, and the item quad is tilted by that same angle.
                float slotCx, slotCy, itemAngleRad = 0.0f;
                if (isWheel) {
                    // ES-DE renders in the SAME top-left / Y-down screen space nano uses (its wheel
                    // transform is translate(-pivot) . rotate(itemRotation*distance) . translate(pivot)
                    // with pivot = -itemRotationOrigin*itemSize), so the item is rotated about the pivot
                    // by exactly itemRotation*distance with NO sign flip - the position AND the tilt.
                    itemAngleRad = (wheelDegPerDist * distance) * (float)(M_PI / 180.0);
                    float caw = cosf(itemAngleRad), saw = sinf(itemAngleRad);
                    float rx = wheelPivotX * caw - wheelPivotY * saw;
                    float ry = wheelPivotX * saw + wheelPivotY * caw;
                    slotCx = cx + (rx - wheelPivotX);
                    slotCy = cyc + (ry - wheelPivotY);
                    if (inSight.contains(slotCx, slotCy)) wheelShown++;
                    // itemAxisHorizontal keeps the ARC position but discards the tilt from the item's
                    // own draw transform, so the marquee/text is drawn upright on the curve.
                    if (wheelAxisHoriz) itemAngleRad = 0.0f;
                } else {
                    slotCx = isVertical ? cx : cx + distance * spacing + selMargin;
                    slotCy = isVertical ? cyc + distance * spacing + selMargin : cyc;
                }
                // ES-DE selectedItemOffset: nudge the selected item (and its near neighbours) off the
                // rail as it settles - both components of the [-1,1] pair scale by ONE screen
                // dimension (width for horizontal carousels, height for vertical) and fall off with
                // (1 - |distance|) so only |distance|<1 items move (CarouselComponent.h:964-971,1466).
                if (!isWheel && primary->has("selectedItemOffset")) {
                    auto cl11 = [](float v) { return std::min(1.0f, std::max(-1.0f, v)); };
                    float fall = 1.0f - std::min(1.0f, fabsf(distance));
                    if (fall > 0.0f) {
                        float dimS = isVertical ? (float)mHeight : (float)mWidth;
                        slotCx += fall * cl11(primary->getPair("selectedItemOffset", 0, 0.0f)) * dimS;
                        slotCy += fall * cl11(primary->getPair("selectedItemOffset", 1, 0.0f)) * dimS;
                    }
                }
                float ss = 1.0f;
                if (itemScale > 1.0f) {                      // center item largest, neighbours 1x
                    ss = 1.0f + (itemScale - 1.0f) * (1.0f - fabsf(distance));
                    ss = std::min(itemScale, std::max(1.0f, ss));
                } else if (itemScale < 1.0f) {               // center item 1x, neighbours shrink
                    ss = 1.0f + (1.0f - itemScale) * (fabsf(distance) - 1.0f);
                    ss = std::max(itemScale, std::min(1.0f, ss));
                }
                // ES-DE anchors the item's TOP EDGE (not the centre) when itemVerticalAlignment=top on a
                // horizontal carousel, so a scaled focused item sinks by half its growth to hold that
                // edge: superstation-one gamelist-carousel-cover is top-aligned with itemScale 1.2, and
                // without this its cover rides up scaleSize/2 = itemH*(ss-1)/2 above the selector frame
                // (leaving a black band at the frame bottom). Scoped to itemVerticalAlignment=top - the
                // only alignment/carousel this is verified against (superstation is the sole theme using
                // it) - so centre-aligned carousels (the default; sagadiamond, analogue, ...) and ss==1
                // items are untouched. The symmetric bottom/left edge cases are NOT applied here: they
                // could not be cleanly verified (artflix's bottom logo sits behind character art), so
                // they keep the existing centre-scale behaviour rather than risk a regression.
                if (!isWheel && !isVertical && ss != 1.0f && itemVA == "top")
                    slotCy += itemH * (ss - 1.0f) * 0.5f;
                int bw = (int)(itemW * ss), bh = (int)(itemH * ss);
                const float artS = esdeart::restingScale(ss, 1.0f, itemScale);
                const int artW = (int)(itemW * artS), artH = (int)(itemH * artS);   // the box its art is made for
                if (touchRec) esdeTouchEntryZone(touchArea, {slotCx - bw * 0.5f, slotCy - bh * 0.5f, (float)bw, (float)bh}, gamelist, idx);
                float ad = fabsf(distance);
                float opacity = (distance == 0.0f || unfOpacity == 1.0f) ? 1.0f
                              : (ad >= 1.0f ? unfOpacity
                                 : unfOpacity + ((1.0f - unfOpacity) - (1.0f - unfOpacity) * ad));
                float dimming = (distance == 0.0f || unfDimming == 1.0f) ? 1.0f
                              : (ad >= 1.0f ? unfDimming
                                 : unfDimming + ((1.0f - unfDimming) - (1.0f - unfDimming) * ad));
                // ES-DE carousel saturation: imageSaturation applies to every item; unfocusedItemSat-
                // uration desaturates off-centre items toward that value, interpolated by |distance|
                // exactly like opacity/dimming above (CarouselComponent.h:1033-1042). Route the cover
                // through the FX shader only when the result is non-default (Analogue's greyscale
                // thumbnails, ABN famicom monochrome); a plain carousel keeps the shared draw path.
                float imgSat  = primary->getF("imageSaturation", 1.0f);
                float unfSat  = primary->has("unfocusedItemSaturation")
                              ? primary->getF("unfocusedItemSaturation", 1.0f) : imgSat;
                float itemSat = (distance == 0.0f || unfSat == imgSat) ? imgSat
                              : (ad >= 1.0f ? unfSat
                                 : unfSat + ((imgSat - unfSat) - (imgSat - unfSat) * ad));
                // ES-DE scales the item corner radius by the focused-item scale (CarouselComponent),
                // like the grid does, so the enlarged selected item's corners are not too tight.
                float carRad = std::min(0.5f, std::max(0.0f, primary->getF("imageCornerRadius", 0.0f)))
                             * (itemScale > 1.0f ? itemScale : 1.0f) * mWidth;
                auto drawCover = [&](GLuint tx, float dx, float dy, float dw, float dh,
                                     float cr, float cg, float cb, float ca) {
                    if (itemSat != 1.0f || carRad > 0.0f)
                        drawIconTexFx(tx, dx, dy, dw, dh, cr, cg, cb, ca, itemAngleRad, itemSat, 0.0f, carRad);
                    else
                        drawIconTex(tx, dx, dy, dw, dh, cr, cg, cb, ca, itemAngleRad);
                };
                if (!gamelist && !artTmpl.empty()) {
                    int sysIdx = mEsdeSysList[idx];
                    EsdeSvg art = esdeArtTex(esdeResolveSystemPath(artTmpl, sysIdx), bw, bh, artW, artH);
                    if (!art.tex && !art.pending && !defTmpl.empty())
                        art = esdeArtTex(esdeResolveSystemPath(defTmpl, sysIdx), bw, bh, artW, artH);
                    if (art.pending) return;   // still decoding: not the default or the name meanwhile
                    if (art.tex) {
                        // ES-DE tints the focused item with imageSelectedColor when the theme sets
                        // it, and every other item with imageColor.
                        float ic[4] = {imgC[0], imgC[1], imgC[2], imgC[3]};
                        if (idx == sel) primary->getColor("imageSelectedColor", ic);
                        // ES-DE CarouselComponent imageFit (contain default / fill / cover) applies to
                        // the static per-system image too - shinretro's system-carousel fanart sets
                        // imageFit=cover, so the focused fanart is a zoomed centre crop that FILLS the
                        // itemSize box, not a letterboxed contain-fit. esdeArtTex already contain-fits,
                        // so art.w/art.h carry the native aspect: use them as-is for contain (unchanged
                        // for every theme that omits imageFit, i.e. defaults to contain) and recompute
                        // for fill/cover. The GL texture is the full-resolution image, so drawing it at
                        // the larger cover rect upsamples from source, not from the contain thumbnail.
                        std::string fit = primary->getS("imageFit", std::string("contain"));
                        float ar = art.h > 0 ? (float)art.w / (float)art.h : 1.0f;
                        float fw, fh; bool clip = false;
                        if (fit == "fill") {
                            fw = (float)bw; fh = (float)bh;
                        } else if (fit == "cover" && ar > 0.0f) {
                            if ((float)bw / ar >= (float)bh) { fw = (float)bw; fh = (float)bw / ar; }
                            else { fh = (float)bh; fw = (float)bh * ar; }
                            clip = true;
                        } else {                       // contain (esdeArtTex already fit it)
                            fw = (float)art.w; fh = (float)art.h;
                        }
                        float drawX = slotCx - fw * 0.5f, drawY = slotCy - fh * 0.5f;
                        if (clip) {
                            float cpx = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 0, 0.5f)));
                            float cpy = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 1, 0.5f)));
                            drawX += (0.5f - cpx) * (fw - (float)bw);
                            drawY += (0.5f - cpy) * (fh - (float)bh);
                            scissorLogicalRect(slotCx - bw * 0.5f, slotCy - bh * 0.5f, (float)bw, (float)bh);
                        }
                        drawCover(art.tex, drawX, drawY, fw, fh,
                                  ic[0] * dimming, ic[1] * dimming, ic[2] * dimming,
                                  ic[3] * opacity);
                        if (clip) { if (carClip) scissorLogicalRect(x, y, w, h); else glDisable(GL_SCISSOR_TEST); }
                        return;
                    }
                }
                // Gamelist carousel: ES-DE shows each game's imageType media (screenshot/cover/...).
                // nano keeps one scraped image per game (the box), so contain-fit that into the item
                // box; games with no box fall through to the text label below (ES-DE's text fallback).
                // imageType=none is a TEXT carousel (Atari 50 Menu lists game names, no media), so
                // skip the art entirely and let the label draw.
                if (gamelist && primary->getS("imageType", std::string()) != "none") {
                    std::string rom = gameRom(idx);
                    const int pendBefore = mEsdeArtPendingFrame;
                    float ar = 1.0f; GLuint tex = rom.empty() ? 0
                        : esdeGameMediaTex(rom, primary->getS("imageType", std::string("cover")), &ar);
                    if (!tex && mEsdeArtPendingFrame != pendBefore) return;   // its media is still decoding
                    if (tex && ar > 0.0f && bw > 1 && bh > 1) {
                        float ic[4] = {imgC[0], imgC[1], imgC[2], imgC[3]};
                        if (idx == sel) primary->getColor("imageSelectedColor", ic);
                        // ES-DE CarouselComponent imageFit: contain (default; fit within the box),
                        // fill (stretch to the box, aspect ignored), cover (scale to fill the box and
                        // clip the overflow, like CSS object-fit: cover - Analogue's gamelist carousel).
                        const std::string& fit = primary->getS("imageFit", std::string("contain"));
                        float fw, fh; bool clip = false;
                        if (fit == "fill") {
                            fw = (float)bw; fh = (float)bh;
                        } else if (fit == "cover") {
                            if ((float)bw / ar >= (float)bh) { fw = (float)bw; fh = (float)bw / ar; }
                            else { fh = (float)bh; fw = (float)bh * ar; }
                            clip = true;
                        } else {                       // contain
                            fw = (float)bw; fh = fw / ar;
                            if (fh > bh) { fh = (float)bh; fw = fh * ar; }
                        }
                        float drawX = slotCx - fw * 0.5f, drawY = slotCy - fh * 0.5f;
                        if (clip) {
                            // ES-DE cover honours imageCropPos (default 0.5 = centred): cropPos.y=0
                            // keeps the TOP slice of a tall cover, 1 the bottom (coverFitCrop
                            // mCropOffset). Only one axis overflows, so the other offset is zero.
                            float cpx = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 0, 0.5f)));
                            float cpy = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 1, 0.5f)));
                            drawX += (0.5f - cpx) * (fw - (float)bw);
                            drawY += (0.5f - cpy) * (fh - (float)bh);
                            scissorLogicalRect(slotCx - bw * 0.5f, slotCy - bh * 0.5f, (float)bw, (float)bh);
                        }
                        drawCover(tex, drawX, drawY, fw, fh,
                                  ic[0] * dimming, ic[1] * dimming, ic[2] * dimming, ic[3] * opacity);
                        // Restore the carousel band clip rather than turning scissoring off, or later
                        // items in this frame lose the band and bleed past it.
                        if (clip) { if (carClip) scissorLogicalRect(x, y, w, h); else glDisable(GL_SCISSOR_TEST); }
                        return;
                    }
                    // A game with no media of this imageType shows the carousel's <defaultImage>
                    // placeholder (ES-DE CarouselComponent), NOT its name - so a cover carousel of
                    // un-scraped games shows placeholder tiles rather than overlapping text labels.
                    if (bw > 1 && bh > 1) {
                        std::string di = primary->getPath("defaultImage");
                        if (!di.empty()) {
                            EsdeSvg da = esdeArtTex(esdeResolveSystemPath(di, mEsdeSysList[mEsdeSysSel]), bw, bh, artW, artH);
                            if (da.tex) {
                                float ic[4] = {imgC[0], imgC[1], imgC[2], imgC[3]};
                                if (idx == sel) primary->getColor("imageSelectedColor", ic);
                                drawCover(da.tex, slotCx - da.w * 0.5f, slotCy - da.h * 0.5f,
                                          (float)da.w, (float)da.h,
                                          ic[0] * dimming, ic[1] * dimming, ic[2] * dimming, ic[3] * opacity);
                                return;
                            }
                        }
                    }
                }
                std::string s = label(idx); if (s.empty()) return;
                // ES-DE cases the carousel entry text (system name in the system view, game name in
                // the gamelist) by the primary's letterCase when it builds the entry list
                // (SystemView/GamelistBase applying getLetterCase()); apply the same transform so a
                // themed uppercase/lowercase/capitalize carousel label matches. Unset -> no-op.
                esdeLetterCase(s, primary->getS("letterCase", std::string()));
                bool selected = (idx == sel);
                // ES-DE's carousel builds its text labels at FONT_SIZE_LARGE_FIXED when the theme sets
                // no fontSize (Font.h: 0.085*min(W,H) landscape, 0.080 vertical - screen orientation,
                // not carousel axis), and scales the whole focused item - text included - by itemScale
                // (getFromTheme is passed itemScale as the size multiplier). nano scales the item by
                // `ss` (itemScale at the centre, 1 for neighbours), so size the label the same way:
                // the base large font times ss, honoring a themed fontSize via fontPx. The unfocused
                // dimming stays in the label colour (unC), not the size.
                float largeFont = (mWidth < mHeight) ? 0.080f : 0.085f;
                float fsc = fontPx(primary, largeFont) * ss;
                int lblFace = faceOf(primary);
                float* col = selected ? selC : unC;
                // ES-DE renders EVERY carousel entry (wheel, horizontal or vertical) as a TextComponent
                // with a FIXED box of itemSize*itemScale (CarouselComponent.h:387-392), centred on the
                // item slot, so a long name WRAPS within the item width and ellipsises to the item
                // height instead of running off as one line - the Artflix covers-carousel game names
                // stack "AEROGAU"/"GE"/"(JAPAN)"/"(DEMO)..." in a box rather than overlapping in a
                // single row. Honour the item h/v alignment + lineSpacing, ellipsise the overflow, and
                // draw the item's textBackgroundColor plate behind the text (the covers carousel uses an
                // opaque black plate). The straight carousels previously drew a single line at y+h*0.4,
                // which overlapped for long names and dropped the plate.
                const std::string& itemHA = primary->getS("itemHorizontalAlignment", std::string());
                const std::string& itemVA = primary->getS("itemVerticalAlignment", std::string());
                float boxW = (float)bw, boxH = (float)bh;
                const char* hAl = (itemHA == "left") ? "left" : (itemHA == "right") ? "right" : "center";
                const char* vAl = (itemVA == "top") ? "top" : (itemVA == "bottom") ? "bottom" : nullptr;
                // ES-DE TextComponent renders its backgroundColor behind the whole component box
                // (setRenderBackground true) when the theme sets textBackgroundColor; the covers
                // carousel uses 000000FF. Draw it first, sized to the item box, faded by opacity.
                float tbg[4];
                if (primary->getColor("textBackgroundColor", tbg) && tbg[3] > 0.0f)
                    drawQuad(slotCx - boxW * 0.5f, slotCy - boxH * 0.5f, boxW, boxH,
                             tbg[0], tbg[1], tbg[2], tbg[3] * opacity);
                float col4[4] = {col[0] * dimming, col[1] * dimming, col[2] * dimming, col[3] * opacity};
                float lineSp = std::min(3.0f, std::max(0.5f, primary->getF("lineSpacing", 1.5f)));
                drawWrapped(s, slotCx - boxW * 0.5f, slotCy - boxH * 0.5f, boxW, boxH, fsc,
                            lineSp, hAl, col4, std::string(), lblFace, vAl,
                            4500.0f, 4.0f, 7000.0f, /*ellipsize=*/true);
            };
            // ES-DE clips the carousel to its own box (CarouselComponent::render pushClipRect of
            // pos/size), so it shows exactly maxItemCount items and the strip never bleeds past its
            // band - e.g. Atari 50 Menu's gamelist name list stays inside its panel instead of
            // spilling into the header. Mirror that with a scissor of the carousel box, but only when
            // the box is INSET (a full-screen scissor suppresses the draw on the DRM path - the same
            // gotcha as the image/video cropSize clip).
            bool carInset = x > 0.5f || y > 0.5f || x + w < mWidth - 0.5f || y + h < mHeight - 0.5f;
            carClip = carInset && w > 1.0f && h > 1.0f;
            if (carClip) scissorLogicalRect(x, y, w, h);
            // Draw far-to-near so the centred item ends up on top of its overlapping neighbours.
            // ES-DE renders a single-entry carousel as one centered item with no flanking slots;
            // without this guard wrapIdx maps every slot back to index 0 and the lone item is drawn
            // repeated across the band at unfocused opacity.
            if (count == 1) {
                drawItem(center);
            } else {
                for (int k = span; k >= 1; k--) { drawItem(center - k); drawItem(center + k); }
                drawItem(center);
            }
            if (gamelist) mEsdeShown = {isWheel ? wheelShown : nanoesdepage::whole(maxItemCount), 1};
            if (carClip) glDisable(GL_SCISSOR_TEST);
        } else if (isGrid) {
            // ES-DE GridComponent: a multi-column cover grid with row-window scrolling and a
            // focus scale + dim/opacity ease. Rows are windowed so only visible covers are bound
            // (romBoxartTex self-caps at 96). Saturation is applied via the FX shader per cell
            // (below); brightness/gradients are still no-ops; dimming folds into the RGB tint,
            // opacity into alpha.
            auto clampf = [](float v, float lo, float hi) { v = esdeNum(v, lo); return v < lo ? lo : (v > hi ? hi : v); };
            auto mixf = [](float a, float b, float t) { return a + (b - a) * t; };
            // ES-DE grid imageSaturation / unfocusedItemSaturation (GridComponent): every cover is
            // desaturated toward these, per-cell by focus. Constant for the element; the per-cell
            // value is eased below. Reuses the safe drawIconTexFx (falls back if the FX shader is out).
            // ES-DE clamps these in Grid/CarouselComponent: imageSaturation and
            // unfocusedItemSaturation to [0,1], imageBrightness to [-2,2]. An out-of-range theme
            // value would otherwise over/under-drive the FX shader past what the control shows.
            const float gImgSat = clampf(primary->getF("imageSaturation", 1.0f), 0.0f, 1.0f);
            const float gUnfSat = primary->has("unfocusedItemSaturation")
                                ? clampf(primary->getF("unfocusedItemSaturation", 1.0f), 0.0f, 1.0f) : gImgSat;
            const float gImgBright = clampf(primary->getF("imageBrightness", 0.0f), -2.0f, 2.0f);   // fixed per cover in ES-DE

            float itemScaleForRad;   // set below once itemScale is known (used by cornerRad)
            auto cornerRad = [&](const char* k) {   // ES-DE: clamp(r,0,0.5)*max(itemScale,1)*width
                return clampf(primary->getF(k, 0.0f), 0.0f, 0.5f) * itemScaleForRad * mWidth;
            };

            float itemSX = primary->getPair("itemSize", 0, 0.15f);
            float itemSY = primary->getPair("itemSize", 1, 0.25f);
            float itemW = itemSX * mWidth, itemH = itemSY * mHeight;
            if (itemSX < 0) itemW = itemH;
            if (itemSY < 0) itemH = itemW;
            itemW = clampf(itemW, 0.05f * mWidth, (float)mWidth);
            itemH = clampf(itemH, 0.05f * mHeight, (float)mHeight);
            float itemScale = clampf(primary->getF("itemScale", 1.05f), 0.5f, 2.0f);
            itemScaleForRad = itemScale >= 1.0f ? itemScale : 1.0f;
            bool scaleInwards = primary->getB("scaleInwards", false) && itemScale > 1.0f;
            bool fractionalRows = primary->getB("fractionalRows", false);
            // Auto itemSpacing = 0 when itemScale<1 (ES-DE GridComponent), else the scale margin;
            // never negative (a negative spacing would inflate columns and shrink visRows).
            // ES-DE clamps an explicit itemSpacing to [0, 0.1] of the screen dimension
            // (GridComponent applyTheme); an omitted spacing auto-derives from the scale margin.
            float spX = primary->has("itemSpacing")
                        ? clampf(primary->getPair("itemSpacing", 0, 0.0f), 0.0f, 0.1f) * mWidth
                        : (itemScale < 1.0f ? 0.0f : ((itemScale - 1.0f) * itemW) * 0.5f);
            float spY = primary->has("itemSpacing")
                        ? clampf(primary->getPair("itemSpacing", 1, 0.0f), 0.0f, 0.1f) * mHeight
                        : (itemScale < 1.0f ? 0.0f : ((itemScale - 1.0f) * itemH) * 0.5f);
            float hMargin = 0.0f, vMargin = 0.0f;
            if (itemScale >= 1.0f) {
                hMargin = (itemW * (scaleInwards ? 1.0f : itemScale) - itemW) * 0.5f;
                vMargin = (itemH * (scaleInwards ? 1.0f : itemScale) - itemH) * 0.5f;
            }
            int columns = 0;
            { float acc = hMargin * 2.0f;
              // At most 100: a theme's size can be a huge one.
              while (columns < 100) { acc += itemW; if (columns != 0) acc += spX; if (acc > w) break; ++columns; } }
            if (columns < 1) columns = 1;
            mEsdeGridColumns = columns;
            int rowsTotal = (count + columns - 1) / columns;

            float visRows = h / (itemH + spY);
            visRows -= (vMargin / h) * visRows * 2.0f;
            visRows += (spY / h) * visRows;
            if (!fractionalRows) visRows = floorf(visRows);
            if (h <= 0.0f || visRows <= 0.0f) visRows = 1.0f;   // no height: the division has no result
            if (visRows > 1000.0f) visRows = 1000.0f;
            if (gamelist) mEsdeShown = {nanoesdepage::whole(visRows), columns};   // a page (esdePage)

            // Scroll toward the cursor's row (clamped, no wrap = LIST_PAUSE_AT_END).
            int cursorRow = sel / columns;
            float endRow = 0.0f;
            if ((float)(cursorRow + 1) > visRows) endRow = (float)(cursorRow + 1) - visRows;
            float maxScroll = fmaxf(0.0f, (float)rowsTotal - visRows);
            endRow = clampf(endRow, 0.0f, maxScroll);
            // A grid with more rows than it shows follows the finger.
            if (!gamelist) mEsdeSysGridScrolls = maxScroll > 0.0f;
            if (touchRec && maxScroll > 0.0f) {
                const float pitch = itemH + spY;
                esdeTouchSmoothZone(touchArea, gamelist, pitch, [this, gamelist, visRows, maxScroll](float part) {
                    const float to = std::min(maxScroll, std::max(0.0f, mEsdeGridScroll + part));
                    if (to == mEsdeGridScroll) return false;
                    mEsdeGridScroll = to;
                    mEsdeGridAnimDur = 0.0f;
                    mEsdeGridTransFactor = 1.0f;
                    const int n = gamelist ? (int)esdeSys(esdeFocused()).roms.size() : (int)mEsdeSysList.size();
                    int& cur = gamelist ? mEsdeGameSel : mEsdeSysSel;
                    const int at = nanoesdepage::shownSelection(n, cur, mEsdeGridColumns, to, visRows);
                    if (at != cur) {
                        cur = at;
                        mEsdeGridCursor = mEsdeGridLastCursor = at;   // no ease: the finger places the grid
                        if (!gamelist) mEsdeGameSel = 0;
                        esdeSfx(gamelist ? 3 : 0);
                    }
                    return true;
                });
            } else if (touchRec) {
                esdeTouchListZone(touchArea, gamelist, TouchZones::kUpDown, itemH + spY);
            }
            if (mEsdeGridCursor < 0) {
                mEsdeGridScroll = endRow; mEsdeGridTransFactor = 1.0f;
                mEsdeGridCursor = sel; mEsdeGridLastCursor = sel; mEsdeGridAnimDur = 0.0f;
            } else if (sel != mEsdeGridCursor) {
                mEsdeGridScrollStart = mEsdeGridScroll; mEsdeGridScrollTarget = endRow;
                mEsdeGridAnimStart = (int64_t)uptimeMillis(); mEsdeGridAnimDur = 250.0f;  // ES-DE GridComponent
                mEsdeGridLastCursor = mEsdeGridCursor; mEsdeGridCursor = sel;
                mEsdeGridTransFactor = 0.0f;
            }
            if (mEsdeGridAnimDur > 0.0f) {
                float t = (float)((int64_t)uptimeMillis() - mEsdeGridAnimStart) / mEsdeGridAnimDur;
                if (t >= 1.0f) { t = 1.0f; mEsdeGridAnimDur = 0.0f; } else { mEsdeWantsFastFrame = true; mDisplayDirty = true; }
                float te = 1.0f - (1.0f - t) * (1.0f - t);
                mEsdeGridScroll = mEsdeGridScrollTarget * te + mEsdeGridScrollStart * (1.0f - te);
                // ES-DE feeds the SAME eased t into mTransitionFactor (the focus scale/
                // opacity/dim ramp), so the selected cover grows and brightens on the
                // ease-out curve, not linearly.
                mEsdeGridTransFactor = te;
            }
            float scroll = mEsdeGridScroll, tf = mEsdeGridTransFactor;

            float dimY = h;
            if (!fractionalRows && h > itemH) dimY = visRows * (itemH + spY) + vMargin * 2.0f - spY;
            scissorLogicalRect(x, y, w, dimY);

            int currRow = (int)ceilf(scroll);
            int visInt = (int)ceilf(visRows);
            bool anim = mEsdeGridAnimDur > 0.0f || scroll != floorf(scroll);   // between rows: both ends show
            int startRow, loadRows = visInt + 1;
            if (currRow > 0) {
                startRow = (anim || spY <= vMargin) ? currRow - 1 : (fractionalRows ? currRow - 1 : currRow);
                if (spY < vMargin && anim) { startRow -= 1; loadRows += 1; }
                if (startRow < 0) startRow = 0;
                loadRows += 1;
            } else startRow = 0;
            int startPos = startRow * columns;
            int endPos = std::min(count, startPos + loadRows * columns);

            int focSys = (!mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size())
                             ? mEsdeSysList[mEsdeSysSel] : -1;
            // NOTE: ES-DE clamps unfocusedItemOpacity to [0.1, 1.0] (Grid/CarouselComponent), i.e. it
            // never fully hides an unfocused item; nano floors at 0.0. Two aura fullscreen system
            // views set unfocusedItemOpacity=0, so the control keeps a faint 0.1 ghost during the
            // slide while nano hides it. Left at 0.0 pending a 6c00 A/B (the control runs 3.4.0-56;
            // this tree is 3.4.0-253) since a prior note claimed the control shows 0 here.
            float unfOp = clampf(primary->getF("unfocusedItemOpacity", 1.0f), 0.0f, 1.0f);
            float unfDim = clampf(primary->getF("unfocusedItemDimming", 1.0f), 0.0f, 1.0f);
            std::string defTmpl = primary->getPath("defaultImage");
            std::string glc = primary->getS("letterCase", std::string());
            // Thimsy's platforms (owner, 2027-01-01): a tile's backdrop is the Background
            // Colour setting's colour and the selected tile's highlight the Colour setting's, in
            // place of the theme's own (which carry the Thimsy Blue / Thimsy Red defaults).
            const bool tiles = nanoesdeplatforms::tilesPlatforms(mEsdeDocKey.set, gamelist);
            float tileBg[3] = {0.0f, 0.0f, 0.0f}, tileHi[3] = {0.0f, 0.0f, 0.0f};
            if (tiles) { minimaSolidBg(&tileBg[0], &tileBg[1], &tileBg[2]); minimaAccent(tileHi[0], tileHi[1], tileHi[2]); }
            bool anyPending = false;

            auto drawCell = [&](int i) {
                int col = i % columns, row = i / columns;
                float ccx = x + hMargin + itemW * col + itemW * 0.5f + spX * col;
                float ccy = y + vMargin + itemH * row + itemH * 0.5f + spY * row - (itemH + spY) * scroll;
                float scale, opacity, dim, sat;
                // ES-DE grid saturation mirrors dim/opacity: the focused cell reaches imageSaturation,
                // unfocused cells sit at unfocusedItemSaturation, eased by the focus factor tf.
                if (i == sel) { scale = mixf(1.0f, itemScale, tf); opacity = mixf(unfOp, 1.0f, tf); dim = mixf(unfDim, 1.0f, tf); sat = mixf(gUnfSat, gImgSat, tf); }
                else if (i == mEsdeGridLastCursor) { scale = mixf(itemScale, 1.0f, tf); opacity = mixf(1.0f, unfOp, tf); dim = mixf(1.0f, unfDim, tf); sat = mixf(gImgSat, gUnfSat, tf); }
                else { scale = 1.0f; opacity = unfOp; dim = unfDim; sat = gUnfSat; }
                const GLint gridMag = esdeImageMagFilter(primary);
                auto drawCell = [&](GLuint tx, float dx, float dy, float dw, float dh,
                                    float cr, float cg, float cb, float ca) {
                    float rad = cornerRad("imageCornerRadius");   // ES-DE grid rounds the cover cell
                    glBindTexture(GL_TEXTURE_2D, tx);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gridMag);
                    if (sat != 1.0f || gImgBright != 0.0f || rad > 0.0f)
                        drawIconTexFx(tx, dx, dy, dw, dh, cr, cg, cb, ca, 0.0f, sat, gImgBright, rad);
                    else
                        drawIconTex(tx, dx, dy, dw, dh, cr, cg, cb, ca);
                };
                if (scaleInwards && scale != 1.0f) {                    // keep the scaled cell inside at edges
                    // ES-DE tests the item's STATIC (un-scrolled) layout position against the FULL
                    // element bounds using the CONSTANT itemScale (GridComponent.h:836-849), then
                    // anchors the animated cell to that edge; using the scrolled centre / animated
                    // scale / clipped height (as before) shifted the pull-in mid-scroll.
                    float staticCy = y + vMargin + itemH * row + itemH * 0.5f + spY * row;
                    if (row == 0) ccy += (itemH * 0.5f) * (scale - 1.0f);
                    else if (staticCy + (itemH * 0.5f) * itemScale > y + h)
                        ccy -= (itemH * 0.5f) * (scale - 1.0f);
                    if (col == 0) ccx += (itemW * 0.5f) * (scale - 1.0f);
                    else if (col == columns - 1) ccx -= (itemW * 0.5f) * (scale - 1.0f);
                }
                float cellW = itemW * scale, cellH = itemH * scale;
                const float artS = esdeart::restingScale(scale, 1.0f, itemScale);
                const float artW = itemW * artS, artH = itemH * artS;   // the cell its art is made for
                float bx = ccx - cellW * 0.5f, by = ccy - cellH * 0.5f;
                if (touchRec) esdeTouchEntryZone(touchArea, {bx, by, cellW, cellH}, gamelist, i);
                // ES-DE grid selector (GridComponent): a selectorImage tinted by selectorColor if the
                // theme sets one, else a selectorColor rounded rect. selectorLayer chooses the draw
                // order relative to the cell background box and the cell art (GridComponent.h
                // 871/908/953): BOTTOM = behind the background, MIDDLE = over the background but UNDER
                // the art (gameOS's opaque pink cursor plate with the system logo on top), TOP
                // (default) = over the art (Catppuccin's selector frame). nano handled only bottom vs
                // top and drew "middle" as top, so gameOS's pink selector buried the selected system's
                // logo. Emit at the correct layer of the three.
                std::string selLayer = primary->getS("selectorLayer", std::string("top"));
                bool selBottom = (selLayer == "bottom");
                bool selMiddle = (selLayer == "middle");
                auto emitSel = [&]() {
                    if (i != sel) return;
                    float srs = clampf(primary->getF("selectorRelativeScale", 1.0f), 0.2f, 1.0f);
                    float selW = cellW * srs, selH = cellH * srs;
                    float selc[4] = {}; bool hasCol = primary->getColor("selectorColor", selc);
                    if (tiles) { selc[0] = tileHi[0]; selc[1] = tileHi[1]; selc[2] = tileHi[2]; selc[3] = 1.0f; hasCol = true; }
                    std::string selImg = primary->getPath("selectorImage");
                    if (!selImg.empty()) {
                        EsdeSvg si = esdeArtTex(selImg, (int)selW, (int)selH, (int)(artW * srs), (int)(artH * srs));
                        if (si.tex) {
                            float r = hasCol ? selc[0] : 1.0f, g = hasCol ? selc[1] : 1.0f,
                                  b = hasCol ? selc[2] : 1.0f, aa = hasCol ? selc[3] : 1.0f;
                            // ES-DE sizes the selector image with setResize(itemSize * scale), which
                            // STRETCHES it to that box (both axes set), not a contain-fit: a 1x1 tint
                            // image (DS theme's space.webp) is the whole item rectangle, not a square
                            // narrower than the item's text.
                            drawIconTex(si.tex, ccx - selW * 0.5f, ccy - selH * 0.5f,
                                        selW, selH, r, g, b, aa * opacity);
                            return;
                        }
                    }
                    if (hasCol && selc[3] > 0.0f)
                        drawRoundedRect(ccx - selW * 0.5f, ccy - selH * 0.5f, selW, selH,
                                        cornerRad("selectorCornerRadius"),
                                        selc[0], selc[1], selc[2], selc[3] * opacity);
                };
                if (selBottom) emitSel();       // behind the background box
                float bgc[4] = {};
                bool hasBgc = primary->getColor("backgroundColor", bgc);
                if (tiles) { bgc[0] = tileBg[0]; bgc[1] = tileBg[1]; bgc[2] = tileBg[2]; bgc[3] = 1.0f; hasBgc = true; }
                // ES-DE GridComponent backgroundImage: drawn behind every cell, stretched to
                // itemSize * backgroundRelativeScale (setResize), tinted by backgroundColor, rounded by
                // backgroundCornerRadius; only without one does backgroundColor draw a plain rect.
                // nano never drew the image, so a theme whose cells are framed tiles (the DS theme's
                // gridback.svg) showed bare text on the page.
                GLuint bgTex = 0;
                {
                    const std::string& bgImg = primary->getPath("backgroundImage");
                    if (!bgImg.empty()) {
                        float bgScale = clampf(primary->getF("backgroundRelativeScale", 1.0f), 0.2f, 1.0f);
                        float bw2 = cellW * bgScale, bh2 = cellH * bgScale;
                        EsdeSvg bi = esdeArtTex(bgImg, (int)bw2, (int)bh2,
                                                (int)(artW * bgScale), (int)(artH * bgScale));
                        if (bi.tex) {
                            bgTex = bi.tex;
                            float t[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                            if (hasBgc) { t[0] = bgc[0]; t[1] = bgc[1]; t[2] = bgc[2]; t[3] = bgc[3]; }
                            float rad = cornerRad("backgroundCornerRadius");
                            if (rad > 0.0f)
                                drawIconTexFx(bi.tex, ccx - bw2 * 0.5f, ccy - bh2 * 0.5f, bw2, bh2,
                                              t[0] * dim, t[1] * dim, t[2] * dim, t[3] * opacity,
                                              0.0f, 1.0f, 0.0f, rad);
                            else
                                drawIconTex(bi.tex, ccx - bw2 * 0.5f, ccy - bh2 * 0.5f, bw2, bh2,
                                            t[0] * dim, t[1] * dim, t[2] * dim, t[3] * opacity);
                        }
                    }
                }
                if (!bgTex && hasBgc) {
                    float bgScale = clampf(primary->getF("backgroundRelativeScale", 1.0f), 0.2f, 1.0f);
                    float rad = cornerRad("backgroundCornerRadius");
                    drawRoundedRect(ccx - cellW * bgScale * 0.5f, ccy - cellH * bgScale * 0.5f,
                                    cellW * bgScale, cellH * bgScale, rad,
                                    bgc[0] * dim, bgc[1] * dim, bgc[2] * dim, bgc[3] * opacity);
                }
                if (selMiddle) emitSel();       // over the background, under the cell art
                // System-view grid (e.g. adroit's Grid variant): each cell is a system logo,
                // staticImage resolved per system (./files/logos/${system.theme}.svg), with the
                // defaultImage as the fallback. The cells, cursor and layout are already
                // system-indexed above, so only the per-cell art/label differ from the gamelist.
                if (!gamelist) {
                    int cellSys = (i >= 0 && i < (int)mEsdeSysList.size()) ? mEsdeSysList[i] : -1;
                    float relS = clampf(primary->getF("imageRelativeScale", 1.0f), 0.2f, 1.0f);
                    int bW = (int)(cellW * relS), bH = (int)(cellH * relS);
                    const int tW = (int)(artW * relS), tH = (int)(artH * relS);
                    std::string tmpl = primary->getPath("staticImage");
                    EsdeSvg a{};
                    if (cellSys >= 0 && !tmpl.empty())
                        a = esdeArtTex(esdeResolveSystemPath(tmpl, cellSys), bW, bH, tW, tH, tiles);
                    if (!a.tex && !a.pending && !defTmpl.empty())
                        a = esdeArtTex(defTmpl, bW, bH, tW, tH, tiles);
                    if (a.pending) {
                        // still decoding: neither the default nor the name meanwhile
                    } else if (a.tex) {
                        // The focused cell uses imageSelectedColor (adroit tints it dark so the
                        // logo reads against the light selector); others use imageColor.
                        float ic[4] = {1, 1, 1, 1};
                        if (!(i == sel && primary->getColor("imageSelectedColor", ic)))
                            primary->getColor("imageColor", ic);
                        drawCell(a.tex, ccx - a.w * 0.5f, ccy - a.h * 0.5f, (float)a.w, (float)a.h,
                                 ic[0] * dim, ic[1] * dim, ic[2] * dim, ic[3] * opacity);
                    } else {
                        // ES-DE GridComponent::mTextColor defaults to 0x000000FF (BLACK)
                        // (GridComponent.h), overridden only when the theme sets <textColor>. A
                        // coverless cell with no textColor is black, not white.
                        float tc[4] = {0, 0, 0, 1}; primary->getColor("textColor", tc);
                        // ES-DE colours the FOCUSED cell's label with textSelectedColor (which defaults
                        // to textColor when unset), the others with textColor (GridComponent.h:920-924).
                        // X-Grid's monochrome systemGrid selects with white (textSelected FFFFFF) text
                        // vs grey (textPrimary A8A8A8); without this the selected system read grey too.
                        if (i == sel) { float ts[4]; if (primary->getColor("textSelectedColor", ts))
                                        { tc[0] = ts[0]; tc[1] = ts[1]; tc[2] = ts[2]; tc[3] = ts[3]; } }
                        // Thimsy's coverless tile label (owner, 2027-01-01): dark or white on the
                        // tile it sits on, the highlight when selected, the backdrop when not.
                        if (tiles) {
                            const float* on = i == sel ? tileHi : tileBg;
                            const float v = nanoesdeplatforms::darkTextOn(on[0], on[1], on[2]) ? 0.0f : 1.0f;
                            tc[0] = tc[1] = tc[2] = v; tc[3] = 1.0f;
                        }
                        // A grid element without a themed <fontSize> uses ES-DE's default grid font,
                        // FONT_SIZE_MEDIUM_FIXED = 0.045 * min(screenH, screenW) (Font.h getMediumFixedFont),
                        // not 0.03 - so a coverless cell's label wraps at the same width as the real app.
                        float fsc = fontPx(primary, 0.045f) * scale;
                        // ES-DE labels a coverless system grid cell with the system's FULL name
                        // (GridComponent uses getFullName, e.g. "Sony PlayStation"), same as the
                        // carousel/textlist. Resolve nano's system to its ES-DE full name rather than
                        // the short id ("psx") so a system-name grid (X-Grid) matches the control; fall
                        // back to nano's own name for a non-standard system.
                        std::string s;
                        if (cellSys >= 0) s = esdeShownName(esdeSys(cellSys));
                        esdeLetterCase(s, glc);
                        int gFace = faceOf(primary);
                        float glyphH = fsc * FONT_CHAR_H, tw = measureText(s.c_str(), fsc, gFace);
                        // ES-DE sizes the label TextComponent to itemSize*textRelativeScale (a box inset
                        // from the cell), centres it (ALIGN_CENTER), but with textHorizontalScrolling
                        // left-anchors and marquee-scrolls it once it overflows that box (GridComponent
                        // builds the label with the scroll flags; an overflowing scrolling label
                        // left-anchors at the box origin). nano has no per-cell marquee, so match the
                        // scroll's START frame: left-anchor an overflowing scrolling label at the box
                        // left so its BEGINNING shows (X-Grid's long full names) instead of centring it
                        // (which would show the clipped middle). Clip to the text box either way so the
                        // label cannot bleed into the neighbour, exactly as ES-DE bounds it.
                        float gTrs = clampf(primary->getF("textRelativeScale", 1.0f), 0.2f, 1.0f);
                        float tBoxW = cellW * gTrs, tbLeft = ccx - tBoxW * 0.5f;
                        float textX = ccx - tw * 0.5f;
                        bool tOverflow = tw > tBoxW;
                        if (tOverflow && primary->getB("textHorizontalScrolling", false)) textX = tbLeft;
                        if (tOverflow) scissorLogicalRect(tbLeft, by, tBoxW, cellH);
                        drawText(s.c_str(), textX, ccy - glyphH * 0.5f, fsc,
                                 tc[0] * dim, tc[1] * dim, tc[2] * dim, opacity, gFace);
                        if (tOverflow) scissorLogicalRect(x, y, w, dimY);
                    }
                    if (!selBottom && !selMiddle) emitSel();   // top-layer selector over the system logo
                    return;
                }
                float ar = 1.0f; GLuint cover = 0;
                std::string rom = primary->has("imageType") ? gameRom(i) : std::string();
                if (!rom.empty()) cover = esdeGameMediaTex(rom, primary->getS("imageType", std::string("cover")), &ar);
                if (cover && ar > 0.0f) {
                    float relS = clampf(primary->getF("imageRelativeScale", 1.0f), 0.2f, 1.0f);
                    float boxW = cellW * relS, boxH = cellH * relS;
                    // GridComponent imageFit: contain (default), fill (stretch), cover (fill+clip).
                    const std::string& fit = primary->getS("imageFit", std::string("contain"));
                    float fw, fh; bool clip = false;
                    if (fit == "fill") { fw = boxW; fh = boxH; }
                    else if (fit == "cover") {
                        if (boxW / ar >= boxH) { fw = boxW; fh = boxW / ar; }
                        else { fh = boxH; fw = boxH * ar; }
                        clip = true;
                    } else { fw = boxW; fh = boxW / ar; if (fh > boxH) { fh = boxH; fw = boxH * ar; } }
                    // ES-DE tints the SELECTED cell's cover by imageSelectedColor (default =
                    // imageColor, so unset = no change), and the other cells by imageColor
                    // (GridComponent.h: setColorShift(mImageSelectedColor) on the cursor entry,
                    // mImageColor otherwise). Mirror the system-logo path so a theme that gives the
                    // focused cover a distinct tint (adroit) matches; unfocused dimming stays in `dim`.
                    float ic[4] = {1, 1, 1, 1};
                    if (!(i == sel && primary->getColor("imageSelectedColor", ic)))
                        primary->getColor("imageColor", ic);
                    float drawX = ccx - fw * 0.5f, drawY = ccy - fh * 0.5f;
                    if (clip) {
                        // ES-DE cover honours imageCropPos (default 0.5 = centred): cropPos.y=0 keeps
                        // the top slice of a tall cover, 1 the bottom (coverFitCrop mCropOffset).
                        float cpx = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 0, 0.5f)));
                        float cpy = std::min(1.0f, std::max(0.0f, primary->getPair("imageCropPos", 1, 0.5f)));
                        drawX += (0.5f - cpx) * (fw - boxW);
                        drawY += (0.5f - cpy) * (fh - boxH);
                        scissorLogicalRect(ccx - boxW * 0.5f, ccy - boxH * 0.5f, boxW, boxH);
                    }
                    drawCell(cover, drawX, drawY, fw, fh,
                             ic[0] * dim, ic[1] * dim, ic[2] * dim, ic[3] * opacity);
                    // Restore the grid's outer band clip (set at the top of the grid branch) rather
                    // than disabling scissoring, or later cells this frame bleed past the grid.
                    if (clip) scissorLogicalRect(x, y, w, dimY);
                } else {
                    // Repaint only while the cover's decode is in flight (esdeArtTex sees to the
                    // other media itself), never for a game without one or whose picture did not
                    // decode, nor for an imageType that shows no cover (none, marquee) - else the
                    // grid would spin the dirty flag at full rate for as long as it is open.
                    if (!rom.empty()) {
                        const ScrapeEntry* se = scrapeEntryFor(rom);
                        if (se && saArtPending(romUsesCartArt(rom) ? SA_CART_BOX : SA_BOX, se->box)) anyPending = true;
                    }
                    EsdeSvg d{};
                    if (!defTmpl.empty()) d = esdeArtTex(esdeResolveSystemPath(defTmpl, focSys), (int)cellW, (int)cellH,
                                                            (int)artW, (int)artH);
                    if (d.tex) drawCell(d.tex, ccx - d.w * 0.5f, ccy - d.h * 0.5f, (float)d.w, (float)d.h, dim, dim, dim, opacity);
                    else {
                        float tbg[4];
                        if (primary->getColor("textBackgroundColor", tbg))
                            drawRoundedRect(bx, by, cellW, cellH, cornerRad("textBackgroundCornerRadius"),
                                            tbg[0] * dim, tbg[1] * dim, tbg[2] * dim, tbg[3] * opacity);
                        // ES-DE GridComponent::mTextColor default is 0x000000FF (BLACK), not white -
                        // a coverless game cell without <textColor> renders black (GridComponent.h).
                        float tc[4] = {0, 0, 0, 1}; primary->getColor("textColor", tc);
                        // The focused cell's label uses textSelectedColor (defaults to textColor);
                        // others use textColor (GridComponent.h:920-924).
                        if (i == sel) { float ts[4]; if (primary->getColor("textSelectedColor", ts))
                                        { tc[0] = ts[0]; tc[1] = ts[1]; tc[2] = ts[2]; tc[3] = ts[3]; } }
                        float trs = clampf(primary->getF("textRelativeScale", 1.0f), 0.2f, 1.0f);
                        // Default grid font is FONT_SIZE_MEDIUM_FIXED (0.045 * min(H,W)), not 0.03,
                        // so a coverless game name wraps at the same width as the real app.
                        float fsc = fontPx(primary, 0.045f) * scale;
                        std::string s = label(i);
                        esdeLetterCase(s, glc);
                        // ES-DE builds the coverless cell's name TextComponent with the grid's scroll
                        // flags, sized to itemSize*textRelativeScale with a centred origin. WITHOUT
                        // textHorizontalScrolling a long name WRAPS to multiple lines centred in the box
                        // (GridComponent.h:388-397). WITH it, the name is a SINGLE line that left-anchors
                        // and marquee-scrolls once it overflows (like the system-name cell); nano has no
                        // per-cell marquee, so it renders the scroll's start frame - left-anchor an
                        // overflowing name at the box left so its beginning shows, clipped to the box -
                        // matching X-Grid's gamelistGrid (a name grid) instead of wrapping mid-word.
                        float tBoxW = cellW * trs, tBoxH = cellH * trs;
                        float col4[4] = {tc[0] * dim, tc[1] * dim, tc[2] * dim, opacity};
                        if (primary->getB("textHorizontalScrolling", false)) {
                            int gFace = faceOf(primary);
                            float glyphH = fsc * FONT_CHAR_H, tw = measureText(s.c_str(), fsc, gFace);
                            float tbLeft = ccx - tBoxW * 0.5f, textX = ccx - tw * 0.5f;
                            bool ov = tw > tBoxW;
                            if (ov) { textX = tbLeft; scissorLogicalRect(tbLeft, by, tBoxW, cellH); }
                            drawText(s.c_str(), textX, ccy - glyphH * 0.5f, fsc,
                                     col4[0], col4[1], col4[2], col4[3], gFace);
                            if (ov) scissorLogicalRect(x, y, w, dimY);
                        } else {
                            // ES-DE's grid fallback TextComponent ellipsizes the last visible line
                            // (U+2026) when the name overflows the itemSize*textRelativeScale box with
                            // horizontal scrolling off - a tiny grid-8 cell shows "AeroG..." not a hard
                            // clip. Wider cells (grid-3/4) fit within maxLines so nothing is trimmed.
                            drawWrapped(s, ccx - tBoxW * 0.5f, ccy - tBoxH * 0.5f, tBoxW, tBoxH, fsc,
                                        primary->getF("lineSpacing", 1.5f), "center", col4,
                                        std::string(), faceOf(primary), "center",
                                        4500.0f, 4.0f, 7000.0f, /*ellipsize=*/true);
                        }
                    }
                }
                if (!selBottom && !selMiddle) emitSel();   // top-layer selector over the cover cell
            };
            // Non-cursor cells first, then last-cursor and the cursor on top (overlap-correct).
            for (int i = startPos; i < endPos; i++)
                if (i != sel && i != mEsdeGridLastCursor) drawCell(i);
            if (mEsdeGridLastCursor >= startPos && mEsdeGridLastCursor < endPos && mEsdeGridLastCursor != sel)
                drawCell(mEsdeGridLastCursor);
            if (sel >= startPos && sel < endPos) drawCell(sel);
            glDisable(GL_SCISSOR_TEST);
            if (anyPending) { mEsdeWantsFastFrame = true; mDisplayDirty = true; }   // repaint as covers finish decoding

        } else {
            // textlist: a vertical list, selection row highlighted with a selector bar.
            float sc = fontPx(primary, 0.045f);
            // ES-DE textlist entry pitch = fontSize * lineSpacing (TextListComponent), default 1.5.
            // Art Book Next's 4:3 gamelist sets 1.944, so honor the theme value (clamped) rather
            // than a hardcoded 1.5, which was packing the rows too tightly.
            float lineSp = primary->getF("lineSpacing", 1.5f);
            lineSp = esdeNum(lineSp, 1.5f);
            lineSp = lineSp < 0.5f ? 0.5f : (lineSp > 3.0f ? 3.0f : lineSp);
            float rowH = fontPx(primary, 0.045f) * FONT_CHAR_H * lineSp;
            if (rowH < 1) rowH = mHeight * 0.06f;
            // ES-DE TextListComponent fits ceil-ish rows: floor((size.y + lineSpacingHeight/2) /
            // entrySize) where lineSpacingHeight = entrySize - fontSize. This can fit one more row
            // than a plain floor(h/entrySize) when the remainder is at least half the extra spacing.
            float lineSpacingH = rowH - fontPx(primary, 0.045f) * FONT_CHAR_H;
            int rows = h > 0 ? (int)std::min(1000.0f, (h + lineSpacingH * 0.5f) / rowH) : 8; if (rows < 1) rows = 8;
            if (gamelist) mEsdeShown = {rows, 1};   // a page (esdePage)
            if (sel != mEsdeListFracSel) { mEsdeListFrac = 0.0f; mEsdeListFracSel = sel; }
            // A game list follows the finger; the platforms' list steps, and loops.
            const float frac = gamelist ? mEsdeListFrac : 0.0f;
            const float firstAt = nanoesdepage::firstRow(count, rows, sel, frac);
            const int first = (int)firstAt;
            const float shift = (firstAt - (float)first) * rowH;
            if (touchRec && gamelist) {
                esdeTouchSmoothZone(touchArea, gamelist, rowH, [this](float part) {
                    const int n = (int)esdeSys(esdeFocused()).roms.size();
                    const auto to = nanoesdepage::scrolled(n, mEsdeGameSel, mEsdeListFrac, part);
                    if (to.sel == mEsdeGameSel && to.frac == mEsdeListFrac) return false;
                    if (to.sel != mEsdeGameSel) esdeSfx(3);
                    mEsdeGameSel = mEsdeListFracSel = to.sel;
                    mEsdeListFrac = to.frac;
                    return true;
                });
            } else if (touchRec) {
                esdeTouchListZone(touchArea, gamelist, TouchZones::kUpDown, rowH);
            }
            float primC[4]; colorOf(primary, "primaryColor", 0.85f, 0.85f, 0.85f, 1, primC);
            // ES-DE: selectedColor falls back to primaryColor when the theme omits it
            // (TextListComponent), not to white.
            float selC[4];
            if (primary->has("selectedColor")) colorOf(primary, "selectedColor", 1, 1, 1, 1, selC);
            else { selC[0] = primC[0]; selC[1] = primC[1]; selC[2] = primC[2]; selC[3] = primC[3]; }
            // ES-DE's selector defaults to 0x333333FF and is drawn for the selected row;
            // a theme that wants none sets selectorColor=00000000 (as art-book-next does,
            // preferring its selectedBackgroundColor plate). The sum>0 guard below keeps a
            // transparent selector from drawing anything.
            float selBar[4] = {0.2f, 0.2f, 0.2f, 1.0f}; primary->getColor("selectorColor", selBar);
            float selBg[4] = {0, 0, 0, 0}; bool hasSelBg = primary->getColor("selectedBackgroundColor", selBg);
            // Thimsy's game list (owner, 2027-01-01/02): on the Background Colour background,
            // text is white on a dark colour and black on a light one; the selected row inverts:
            // white plate with black text on dark, dark plate with white text on light.
            if (gamelist && mEsdeDocKey.set == nanoesdeplatforms::kTilesSet) {
                float bg[3] = {0.0f, 0.0f, 0.0f};
                minimaSolidBg(&bg[0], &bg[1], &bg[2]);
                const float v = nanoesdeplatforms::darkTextOn(bg[0], bg[1], bg[2]) ? 0.0f : 1.0f;
                primC[0] = primC[1] = primC[2] = v;
                selBg[0] = selBg[1] = selBg[2] = v; selBg[3] = 1.0f;
                hasSelBg = true;
                selC[0] = selC[1] = selC[2] = 1.0f - v; selC[3] = 1.0f;
            }
            // ES-DE selectedBackgroundMargins default to {0,0} (no invented pad) so the plate hugs
            // the text; a positive x margin would push the plate left of the row and its rounded
            // corner would be clipped by the row scissor.
            float selMx = primary->getPair("selectedBackgroundMargins", 0, 0.0f) * mWidth;
            float selMy = primary->getPair("selectedBackgroundMargins", 1, 0.0f) * mWidth;
            float selRad = primary->getF("selectedBackgroundCornerRadius", 0.0f) * mWidth;
            // ES-DE draws the plate at the selector height (mSelectorHeight = font pixel size * 1.5
            // by default, or the theme's selectorHeight as a fraction of screen height), NOT the
            // tight glyph height - a short plate makes a large cornerRadius look cut off. nano's
            // font pixel size is the draw scale times FONT_CHAR_H, so scale that by 1.5.
            float selPlateH = primary->has("selectorHeight")
                ? std::min(1.0f, std::max(0.0f, primary->getF("selectorHeight", 0.0f))) * mHeight
                : fontPx(primary, 0.045f) * FONT_CHAR_H * 1.5f;
            float glyphH = sc * FONT_CHAR_H;
            // ES-DE centers each entry's text in a box of height fontSize*1.5 anchored at the ROW
            // TOP (TextListComponent::addEntry sizes the entry TextComponent to {0, fontSize*1.5}
            // with ALIGN_CENTER), and draws the selector/plate at the row top + selectorVerticalOffset
            // with height mSelectorHeight - NOT centered in the full row pitch. With the default
            // lineSpacing 1.5 the box equals the pitch so this is identical to centering in the row;
            // a larger lineSpacing (e.g. art-book-next's 1.944) then keeps the text and highlight in
            // the top fontSize*1.5 of the slot instead of sinking to the middle.
            float entryBoxH = fontPx(primary, 0.045f) * FONT_CHAR_H * 1.5f;
            float selYOff = primary->getF("selectorVerticalOffset", 0.0f) * mHeight;
            std::string alignS = primary->getS("horizontalAlignment", std::string());
            const char* align = alignS.c_str();
            // ES-DE indents textlist rows by mHorizontalMargin (the theme's horizontalMargin as a
            // fraction of screen width, default 0), NOT a hardcoded fraction of the element width.
            // Using the theme value keeps the rows and the selection plate aligned with the control.
            float padX = primary->getF("horizontalMargin", 0.0f) * mWidth;
            std::string tlCase = primary->getS("letterCase", std::string());
            // ES-DE clips textlist rows to the element bounds so a long game name can't bleed past
            // the list; keep every row inside (x,y,w,h).
            if (w > 1 && h > 1) scissorLogicalRect(x, y, w, h);
            float clipY = y;   // higher for a first row with a Thai tone mark, which stands above the row
            for (int r = 0; r < rows + (shift > 0.0f ? 1 : 0) && first + r < count; r++) {
                int i = first + r;
                float ry = y + r * rowH - shift;
                if (touchRec) esdeTouchEntryZone(touchArea, {x, ry, w, rowH}, gamelist, i);
                bool cur = (i == sel);
                std::string lbl = label(i);
                esdeLetterCase(lbl, tlCase);
                if (cur && (selBar[0] + selBar[1] + selBar[2] + selBar[3]) > 0.0f) {
                    // ES-DE TextListComponent draws the selector as a rect of selectorWidth at
                    // selectorHorizontalOffset/selectorVerticalOffset (both screen-relative). The width
                    // defaults to the full element width (a full-row highlight), but a theme can set a
                    // thin value - Linear uses 0.003 for a ~3px left cursor bar. Without honouring it
                    // nano painted the whole row in the selector colour, hiding the selected game name
                    // (white text on a white bar).
                    float selW = primary->has("selectorWidth")
                        ? std::min(1.0f, std::max(0.0f, primary->getF("selectorWidth", 0.0f))) * mWidth
                        : w;
                    float selXOff = primary->getF("selectorHorizontalOffset", 0.0f) * mWidth;
                    // ES-DE's selector rect is mSelectorHeight tall (fontSize*1.5 by default, or the
                    // theme's selectorHeight), anchored at the row top + selectorVerticalOffset, not
                    // the full row pitch.
                    // ES-DE draws the selector with a selectorColor->selectorColorEnd gradient
                    // (selectorGradientType horizontal/vertical); a flat colour is end==start. Route
                    // through the gradient path only when a distinct end is set, else keep the flat rect.
                    float selBarEnd[4]; bool selGrad = primary->getColor("selectorColorEnd", selBarEnd);
                    bool selHoriz = primary->getS("selectorGradientType", std::string("horizontal")) != "vertical";
                    // A theme can supply a graphical selector cursor via selectorImagePath (an svg
                    // capsule/frame - aura, canvas, cathode, epic-noir). ES-DE stretches it to
                    // selectorWidth x selectorHeight (mSelectorImage setResize) at the selector offsets
                    // and tints it by selectorColor (setColorShift, TextListComponent.h:735-741),
                    // drawing it INSTEAD of the flat/gradient bar. Match that: draw the image stretched
                    // to the selector box, tinted by selectorColor.
                    const std::string& selImgPath = primary->getPath("selectorImagePath");
                    EsdeSvg selImg = selImgPath.empty() ? EsdeSvg{}
                                                        : esdeArtTex(selImgPath, (int)selW, (int)selPlateH);
                    if (selImg.tex)
                        drawIconTex(selImg.tex, x + selXOff, ry + selYOff, selW, selPlateH,
                                    selBar[0], selBar[1], selBar[2], selBar[3]);
                    else if (selGrad && (selBarEnd[0] != selBar[0] || selBarEnd[1] != selBar[1] ||
                                    selBarEnd[2] != selBar[2] || selBarEnd[3] != selBar[3]))
                        drawIconTexFx(esdeWhiteTex(), x + selXOff, ry + selYOff, selW, selPlateH,
                                      selBar[0], selBar[1], selBar[2], selBar[3],
                                      0.0f, 1.0f, 0.0f, 0.0f, selBarEnd, selHoriz);
                    else
                        drawQuad(x + selXOff, ry + selYOff, selW, selPlateH,
                                 selBar[0], selBar[1], selBar[2], selBar[3]);
                }
                // ES-DE selectedBackgroundColor: a rounded plate sized to the selected text plus
                // margins (ABN's subtle row highlight), drawn behind the label.
                if (cur && hasSelBg && selBg[3] > 0.0f) {
                    // ES-DE: width = text width + both margins; positioned at the text left minus
                    // the x margin; height = selector height; corners rounded by cornerRadius. The
                    // plate legitimately extends left of the text by the x margin (e.g. analogue's
                    // 0.0375), which is left of the row's text-clip scissor - ES-DE never scissors
                    // the selector (it truncates the text instead), so drop the scissor around the
                    // plate or its rounded left corner gets sliced into a straight edge.
                    // Measure with the SAME font the label is drawn in (faceOf(primary)); measuring
                    // with the default face sized the plate to a wider glyph run than the themed text,
                    // so the plate overhung the text (Analogue's system-name pill was too wide).
                    float tw = measureText(lbl.c_str(), sc, faceOf(primary));
                    // ES-DE sizes the plate to the entry TextComponent's width plus margins
                    // (TextListComponent.h:439). For a horizontal-scrolling list ES-DE CLAMPS that
                    // TextComponent width to the element text area (mSize.x - 2*horizontalMargin) when
                    // the name overflows, so it marquees inside a FIXED box - the plate is then the
                    // element width, NOT the full name width (TextListComponent.h:216-225). nano sized
                    // the plate to the whole name, so a long selected name (ABN's scrolling game name)
                    // drew an over-long pill. Clamp to the available width to match.
                    float aw = w - padX * 2.0f;
                    float ptw = std::min(tw, aw);
                    // ES-DE anchors the plate to the selected entry's TEXT position, so it must follow
                    // the textlist horizontalAlignment - a center/right list positions the label away
                    // from the row's left edge and the plate has to move with it. Without this a
                    // center-aligned list (SuperStation One Menu) drew the plate at the left while the
                    // label centred, so the highlight sat beside the text instead of behind it.
                    float textLeft = x + padX;
                    if (alignS == "center")     textLeft += (aw - ptw) * 0.5f;
                    else if (alignS == "right") textLeft += (aw - ptw);
                    bool hadScissor = (w > 1 && h > 1);
                    if (hadScissor) glDisable(GL_SCISSOR_TEST);
                    drawRoundedRect(textLeft - selMx, ry + selYOff,
                                    ptw + selMx + selMy, selPlateH, selRad,
                                    selBg[0], selBg[1], selBg[2], selBg[3]);
                    if (hadScissor) glEnable(GL_SCISSOR_TEST);
                }
                float* col = cur ? selC : primC;
                // Center the label in the fontSize*1.5 entry box at the row top (matching ES-DE's
                // ALIGN_CENTER entry TextComponent). Em-centering here rather than the exact S-bearing
                // baseline: nano's glyph metrics do not track ES-DE's FreeType metrics closely enough
                // for the finer form to be safe, and em-centering already matches the control for the
                // default lineSpacing 1.5 while removing the row sink for larger lineSpacing.
                float availW = w - padX * 2;
                float ty = ry + (entryBoxH - glyphH) * 0.5f;
                if (r == 0 && w > 1 && h > 1 && nanothai::hasToneMark(lbl.c_str())) {
                    clipY = std::min(y, ty - nanothai::aboveLine(glyphH * mUserFontScale));
                    scissorLogicalRect(x, clipY, w, y + h - clipY);
                }
                float tw = cur ? measureText(lbl.c_str(), sc, faceOf(primary)) : 0.0f;
                // ES-DE TextListComponent marquees the SELECTED entry when its text overflows the
                // element width (mHorizontalScrolling defaults on): after a delay it scrolls left at a
                // font-relative speed with a trailing gap, a second copy making the wrap seamless
                // (TextComponent::update). Speed is the summed advance of the 26 capitals * 0.247;
                // delay/speed/gap follow the theme's textHorizontalScroll* (defaults 3s / 1.0 / 1.5).
                if (cur && w > 1.0f && h > 1.0f && primary->getB("textHorizontalScrolling", true) &&
                    tw > availW + 1.0f) {
                    if (lbl != mEsdeMarqueeLbl) {
                        mEsdeMarqueeLbl = lbl; mEsdeMarqueeStart = (int64_t)uptimeMillis();
                    }
                    float sizeRef = measureText("ABCDEFGHIJKLMNOPQRSTUVWXYZ", sc, faceOf(primary));
                    float spd = sizeRef * 0.247f *
                        std::min(10.0f, std::max(0.1f, primary->getF("textHorizontalScrollSpeed", 1.0f)));
                    float gap = std::min(5.0f, std::max(0.1f, primary->getF("textHorizontalScrollGap", 1.5f)));
                    float delay = std::min(10.0f, std::max(0.0f,
                        primary->getF("textHorizontalScrollDelay", 3.0f))) * 1000.0f;
                    float retLen = spd * gap;
                    float scT = spd > 0.0f ? tw * 1000.0f / spd : 0.0f;
                    float retT = spd > 0.0f ? retLen * 1000.0f / spd : 0.0f;
                    float maxT = delay + scT + retT;
                    float t = maxT > 0.0f
                        ? std::fmod((float)((int64_t)uptimeMillis() - mEsdeMarqueeStart), maxT) : 0.0f;
                    float st2 = scT + retT, off = 0.0f;
                    if (t >= delay && st2 > 0.0f && t < delay + st2)
                        off = (tw + retLen) * (t - delay) / st2;
                    scissorLogicalRect(x + padX, clipY, availW, y + h - clipY);   // clip to the entry text box
                    drawText(lbl.c_str(), x + padX - off, ty, sc,
                             col[0], col[1], col[2], col[3], faceOf(primary));
                    drawText(lbl.c_str(), x + padX - off + tw + retLen, ty, sc,
                             col[0], col[1], col[2], col[3], faceOf(primary));
                    scissorLogicalRect(x, clipY, w, y + h - clipY);   // restore the row scissor for later entries
                    mEsdeWantsFastFrame = true; mDisplayDirty = true;
                } else {
                    drawAligned(lbl, x + padX, ty, availW, sc, align, col, faceOf(primary));
                }
            }
            if (w > 1 && h > 1) glDisable(GL_SCISSOR_TEST);
        }
    };

    // ES-DE draws a <clock> only with its DisplayClock setting on (off by default there). Nano
    // shows it by default, as its own menus show the time; the prop turns it off.
    const bool esdeShowClock = property_get_bool("persist.gammaos.nano.esde.clock", true);

    // ES-DE's SystemView/GamelistView keep exactly ONE primary navigation element per view (the
    // first textlist/carousel/grid by name, skipping the rest), so a variant that layers a
    // carousel/grid over the base textlist (e.g. Analogue OS Menu's gamelist-carousel) draws only
    // that one, not the base list underneath. esdeChosenPrimary picks the same element.
    const nanoesde::Element* chosenPrimary = esdeChosenPrimary(view);

    // ES-DE <gameselector>: an image/video can bind its media to a game the selector picks from the
    // FOCUSED system (random / lastplayed / mostplayed) rather than the navigated game. In the system
    // view there is no curRom, so a gameselector-bound background (atari's full-screen screenshot)
    // rendered nothing. Collect the view's gameselector definitions (name -> selection) and resolve a
    // stable rom per focused system. The pick is stable (hashed) to avoid per-frame flicker; ES-DE
    // re-rolls random on each system visit but a valid game's media is what matters here, and
    // lastplayed/mostplayed are not tracked per rom yet so they fall back to the same stable pick.
    std::map<std::string, std::string> esdeGsSel;
    for (const nanoesde::Element* ge : view->drawOrder)
        if (ge->type == "gameselector") esdeGsSel[ge->name] = ge->getS("selection", std::string("random"));
    const int esdeFocSys = (!mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size())
                           ? mEsdeSysList[mEsdeSysSel] : -1;
    // Pull the focused system's ES-DE gamelist.xml metadata (once) so the metadata elements below
    // read the same description/rating/date/etc as real ES-DE rather than nano's own scrape store.
    if (const int s = esdeFocusedLibrarySystem(); s >= 0) {
        esdeEnsureGamelistLoaded(s);
        // Draw the list again as soon as its gamelist arrives.
        if (mEsdeGlReading.count(mXmbSystems[s].id)) mEsdeWantsFastFrame = true;
    }
    auto esdeGsRom = [&](const std::string& selName, const std::string& imageType) -> std::string {
        if (esdeGsSel.empty() || esdeFocSys < 0) return std::string();
        const XmbSystem& gsSys = esdeSys(esdeFocSys);
        const auto& roms = gsSys.roms;
        if (roms.empty()) return std::string();
        // Stable starting pick (hashed so it does not flicker per frame). Prefer a game that actually
        // has the requested media so a background screenshot renders even on a sparsely-scraped
        // library: scan from the pick, returning the first rom whose media exists; else the raw pick.
        const std::string pickOf = gsSys.shortname + ":" + selName;
        size_t h = std::hash<std::string>{}(pickOf);
        size_t startIdx = h % roms.size();
        // The search goes through the whole list when no game has that media: once, not every frame.
        EsdeGsPick& pick = mEsdeGsPick[gsSys.id + "\x1f" + pickOf + "\x1f" + imageType];
        if (pick.count == roms.size() && roms[pick.idx] == pick.rom) return pick.rom;
        size_t idx = startIdx;
        for (size_t i = 0; i < roms.size(); ++i) {
            const size_t at = (startIdx + i) % roms.size();
            if (!esdeGameMediaPath(roms[at], imageType).empty()) { idx = at; break; }
        }
        // By key again: the search can forget the picks with the media paths.
        mEsdeGsPick[gsSys.id + "\x1f" + pickOf + "\x1f" + imageType] = {idx, roms.size(), roms[idx]};
        return roms[idx];
    };
    // The focused system's favourites, counted at most once per frame however many elements show them.
    int esdeFocFavs = -1;
    auto favCount = [&]() {
        if (esdeFocFavs < 0) {
            esdeFocFavs = 0;
            for (const auto& r : esdeSys(esdeFocSys).roms)
                if (esdeIsFavorite(r, esdeMetaFor(r))) esdeFocFavs++;
        }
        return esdeFocFavs;
    };

    // --- draw every element in zIndex order ---
    for (const nanoesde::Element* e : view->drawOrder) {
        if (!e->getB("visible", true)) continue;
        if (e->type == "clock" && !esdeShowClock) continue;   // ES-DE's DisplayClock
        // scope=none hides an element in this view (ABN hides the clock in gamelist);
        // scope=menu elements only show over a menu, which this view path never draws.
        const std::string& scope = e->getS("scope", std::string());
        if (scope == "none" || scope == "menu") continue;
        // In-game overlay: skip a screen-covering opaque background so the running app shows through.
        if (esdeInGameScrim && esdeCoversScreen(e)) continue;
        const std::string& t = e->type;

        if (t == "image") {
            float x, y, w, h; rectOf(e, x, y, w, h);
            float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
            if ((nanoesdeplatforms::backgroundElement(mEsdeDocKey.set, gamelist, e->name) ||
                 nanoesdeplatforms::gamelistBackgroundElement(mEsdeDocKey.set, gamelist, e->name)) &&
                !minimaSolidBg(&c[0], &c[1], &c[2]))
                c[0] = c[1] = c[2] = 0.0f;   // Background Colour is Black: the page/list is black
            // ES-DE rotates the element `rotation` degrees clockwise on screen about rotationOrigin
            // (default 0.5 0.5 = centre; GuiComponent::getTransform). drawIconTex rotates about the
            // quad centre, matching the default origin; themes use it for tilted frames/gradients
            // (Canvas' background gradient, Aura). degrees -> radians.
            float rotRad = e->getF("rotation", 0.0f) * 0.017453293f;
            // ES-DE applies the element's brightness (default 0 = none) and saturation (default 1 =
            // full colour) to the sampled texture (core.glsl). Route the image draws through the FX
            // shader only when a non-default value is set - a darkened/greyscale backdrop or vignette
            // (aura, epic-noir, canvas); plain covers keep the shared drawIconTex path untouched.
            // ES-DE cornerRadius rounds the drawn image quad (ImageComponent.cpp:608-610, clamp
            // 0..0.5 * screenWidth). Folded into the same FX shader as brightness/saturation.
            // ES-DE clamps these at parse (GuiComponent): saturation 0..1, brightness -2..2.
            float imgSat = std::min(1.0f, std::max(0.0f, e->getF("saturation", 1.0f)));
            float imgBright = std::min(2.0f, std::max(-2.0f, e->getF("brightness", 0.0f)));
            float imgRad = std::min(0.5f, std::max(0.0f, e->getF("cornerRadius", 0.0f))) * mWidth;
            // ES-DE colorEnd + gradientType: the tint is a colour->colorEnd gradient across the quad
            // (horizontal left->right, or vertical top->bottom). The element's `color` is the start.
            float imgEnd[4]; bool imgGrad = e->getColor("colorEnd", imgEnd);
            // ES-DE folds the element opacity into the alpha of BOTH gradient stops (ImageComponent::
            // updateColors); colorOf already did it for the start colour, so match it for colorEnd.
            if (imgGrad) imgEnd[3] *= e->getF("opacity", 1.0f);
            bool imgGradHoriz = e->getS("gradientType", std::string("horizontal")) != "vertical";
            bool imgFx = (imgSat != 1.0f || imgBright != 0.0f || imgRad > 0.0f || imgGrad);
            // ES-DE flipHorizontal / flipVertical mirror the image (ImageComponent setFlipX/Y); e.g.
            // Linear mirrors one gradient bar to build the opposite-edge one. Default off (no-op).
            bool imgFlipH = e->getB("flipHorizontal", false);
            bool imgFlipV = e->getB("flipVertical", false);
            const GLint esdeMag = esdeImageMagFilter(e);
            auto drawImg = [&](GLuint tx, float dx, float dy, float dw, float dh,
                               float cr, float cg, float cb, float ca, float rr) {
                glBindTexture(GL_TEXTURE_2D, tx);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, esdeMag);
                if (imgFx) drawIconTexFx(tx, dx, dy, dw, dh, cr, cg, cb, ca, rr, imgSat, imgBright, imgRad,
                                         imgGrad ? imgEnd : nullptr, imgGradHoriz, imgFlipH, imgFlipV);
                else       drawIconTex(tx, dx, dy, dw, dh, cr, cg, cb, ca, rr, imgFlipV,
                                       0.0f, 0.0f, 1.0f, 1.0f, imgFlipH);
            };
            // A tiled spacer image tinted with a colour is ES-DE's idiom for a solid colour
            // panel/band (ABN backgrounds, slate bands): tiling a 1px pixel just fills the box
            // with the colour, so draw that directly rather than contain-fitting the spacer into
            // a centred square. Only for coloured, sized boxes; real tiled art is rare here.
            // ES-DE sizes a tiled image to mTargetSize verbatim then clamps each axis to [1px,
            // 3*screen] (ImageComponent::resize + the mSize clamp), so a thin border spacer with a
            // zero axis - epic-noir's gamelist-nav-border <size>0 1</size> / gamelist-top-border
            // <size>1 0.0009</size> - becomes a 1px line, NOT an aspect-expanded square. nano's old
            // w>1 && h>1 guard dropped those through to drawSysImage, which expanded the 16x16 white
            // spacer into a full-height grey bar that buried the gamelist system-artwork. Clamp to
            // 1px and fill for any tiled+colour box that carries an explicit <size>.
            if (e->getB("tile", false) && e->has("color") && e->has("size")) {
                w = std::max(1.0f, w);
                h = std::max(1.0f, h);
                // ES-DE ImageComponent::render draws NOTHING when the texture fails to load
                // (mTexture == nullptr) - the <color> is only a tint on a loaded texture, never a
                // standalone fill. So if the spacer image file is genuinely MISSING (an incomplete
                // theme install, e.g. modern-es-de's ./assets/box.png), skip the fill and leave the
                // box empty, matching the control. A present spacer still fills (ABN/slate unchanged);
                // a texture that exists but nano cannot decode keeps the old fill (access() succeeds).
                std::string tp = e->getPath("path");
                if (!tp.empty() && tp.find("${system.") != std::string::npos) {
                    int fs = (!mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size())
                                 ? mEsdeSysList[mEsdeSysSel] : -1;
                    if (fs >= 0) tp = esdeResolveSystemPath(tp, fs);
                }
                if (!tp.empty() && access(tp.c_str(), R_OK) != 0) continue;   // missing image -> nothing
                // A colorEnd turns the solid band into a gradient: draw a white 1px through the FX
                // shader so the per-vertex colour->colorEnd tint fills the box.
                if (imgGrad) drawImg(esdeWhiteTex(), x, y, w, h, c[0], c[1], c[2], c[3], 0.0f);
                // cornerRadius rounds the solid fill (ps5-menu's metadata/gamecount/search scrims are
                // tiled spacer images tinted grey with cornerRadius 0.0188, or 1 for a full pill) -
                // drawQuad would leave them square. drawRoundedRect clamps the radius to a pill.
                else if (imgRad > 0.0f) drawRoundedRect(x, y, w, h, imgRad, c[0], c[1], c[2], c[3]);
                else         drawQuad(x, y, w, h, c[0], c[1], c[2], c[3]);
                continue;
            }
            const int focSys = (!mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size())
                                   ? mEsdeSysList[mEsdeSysSel] : -1;
            // Per-system art/logo. Draw the element resolved for one system, shifted by xoff.
            // ES-DE size with one axis 0 means "derive it from the image aspect ratio" (e.g.
            // ABN's releasedate-icon <size>0 0.0625</size>): expand the zero axis so the aspect-fit
            // fills the fixed axis, then anchor by origin against the fitted size.
            std::string rawPath = e->getPath("path");
            // ES-DE cropSize: cover-fit the image to a box of (cropSize * screen), scaling to fill
            // and cropping the overflow while keeping aspect (ImageComponent resize() mTargetIsCrop
            // + coverFitCrop). Used for full-screen wallpapers that set ONLY cropSize and no <size>
            // (Canvas' background-art .webp), which nano otherwise sized to a zero box and skipped.
            if (e->has("cropSize") && !rawPath.empty()) {
                float csx = e->getPair("cropSize", 0, 1.0f), csy = e->getPair("cropSize", 1, 1.0f);
                float boxW = csx * mWidth, boxH = csy * mHeight;
                std::string p = (rawPath.find("${system.") != std::string::npos && focSys >= 0)
                                    ? esdeResolveSystemPath(rawPath, focSys) : rawPath;
                if (boxW >= 1.0f && boxH >= 1.0f && !p.empty()) {
                    EsdeSvg a = esdeArtTex(p, (int)boxW, (int)boxH);   // loads tex + caches native dims
                    if (a.pending) continue;   // still decoding: no fallback art meanwhile
                    if (a.tex) {
                        int iw = a.w, ih = a.h;                        // fall back to fitted aspect
                        auto dit = mEsdePngDims.find(p);
                        if (dit != mEsdePngDims.end() && dit->second.first > 0 && dit->second.second > 0)
                            { iw = dit->second.first; ih = dit->second.second; }
                        // ES-DE tile=true REPEATS the image across the box at its native size (or
                        // tileSize) instead of scaling it - MinUI's colour-scheme backgrounds are a tiny
                        // gradient PNG (e.g. 4x4) tiled into a fine wash; cover-fitting it stretched the
                        // gradient into a couple of big bands. Tile via GL_REPEAT (POT source only, since
                        // GLES2 forbids NPOT repeat), the UV spanning box/tileSize; a non-POT tile falls
                        // through to the cover-fit below. A full-box cropSize=1 1 tile fills the screen.
                        auto isPow2 = [](int v) { return v > 0 && (v & (v - 1)) == 0; };
                        if (e->getB("tile", false) && isPow2(iw) && isPow2(ih)) {
                            float tsx = e->has("tileSize") ? e->getPair("tileSize", 0, 0.0f) * mWidth : (float)iw;
                            float tsy = e->has("tileSize") ? e->getPair("tileSize", 1, 0.0f) * mHeight : (float)ih;
                            if (tsx < 1.0f) tsx = (float)iw;
                            if (tsy < 1.0f) tsy = (float)ih;
                            float bx0 = e->getPair("pos", 0, 0.0f) * mWidth -
                                        e->getPair("origin", 0, 0.0f) * boxW;
                            float by0 = e->getPair("pos", 1, 0.0f) * mHeight -
                                        e->getPair("origin", 1, 0.0f) * boxH;
                            glBindTexture(GL_TEXTURE_2D, a.tex);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
                            drawIconTex(a.tex, bx0, by0, boxW, boxH, c[0], c[1], c[2], c[3], rotRad,
                                        false, 0.0f, 0.0f, boxW / tsx, boxH / tsy);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                            continue;
                        }
                        float cf = std::max(boxW / (float)iw, boxH / (float)ih);   // cover factor
                        float sw = iw * cf, sh = ih * cf;
                        float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
                        float bx = e->getPair("pos", 0, 0.0f) * mWidth - ox * boxW;
                        float by = e->getPair("pos", 1, 0.0f) * mHeight - oy * boxH;
                        // cropPos: fraction of the overflow taken from the top-left (default 0.5 = centred).
                        float cpx = e->getPair("cropPos", 0, 0.5f), cpy = e->getPair("cropPos", 1, 0.5f);
                        // Clip the cover overflow to the box only when the box is inset from the
                        // screen: a full-screen box (a wallpaper) is already clipped by the viewport,
                        // and setting a full-screen scissor here suppressed the draw on this path.
                        bool overflow = (sw > boxW + 1.0f) || (sh > boxH + 1.0f);
                        bool inset = bx > 0.5f || by > 0.5f ||
                                     bx + boxW < mWidth - 0.5f || by + boxH < mHeight - 0.5f;
                        bool needClip = overflow && inset;
                        if (needClip) scissorLogicalRect(bx, by, boxW, boxH);
                        drawImg(a.tex, bx - (sw - boxW) * cpx, by - (sh - boxH) * cpy, sw, sh,
                                c[0], c[1], c[2], c[3], rotRad);
                        if (needClip) glDisable(GL_SCISSOR_TEST);
                        continue;
                    }
                }
            }
            auto drawSysImage = [&](int sysIdx, float xoff) -> bool {
                std::string p = (sysIdx >= 0) ? esdeResolveSystemPath(rawPath, sysIdx) : rawPath;
                if (p.empty()) return false;
                float szx = e->getPair("size", 0, -1), szy = e->getPair("size", 1, -1);
                // ES-DE ImageComponent: an explicit <size> (both axes) STRETCHES the image to fill
                // the box (slate's vertical bands, frames); <maxSize> or a single axis contain-fits
                // / derives from aspect. nano used to contain-fit everything, collapsing a spacer
                // like slate's band.png into a tiny centred square.
                bool stretch = e->has("size") && szx > 0.0f && szy > 0.0f;
                int rw = (int)w, rh = (int)h;
                if (szx == 0.0f && szy > 0.0f) rw = (int)(h * 8.0f);
                else if (szy == 0.0f && szx > 0.0f) rh = (int)(w * 8.0f);
                EsdeSvg a = esdeArtTex(p, rw, rh);
                if (a.pending) return true;   // still decoding: no fallback art meanwhile
                if (!a.tex) return false;
                if (stretch) {
                    drawImg(a.tex, x + xoff, y, w, h, c[0], c[1], c[2], c[3], rotRad);
                    return true;
                }
                // ES-DE anchors the contain-fitted image by the element origin against the FITTED
                // size (ImageComponent sets mSize to the fitted size, getTransform translates by
                // -origin*mSize), not by centering it inside the maxSize box. Same rule for the
                // aspect-derived and the maxSize cases.
                float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
                float dx = e->getPair("pos", 0, 0) * mWidth - ox * a.w;
                float dy = e->getPair("pos", 1, 0) * mHeight - oy * a.h;
                drawImg(a.tex, dx + xoff, dy, (float)a.w, (float)a.h, c[0], c[1], c[2], c[3], rotRad);
                return true;
            };
            // During a system change ES-DE slides the per-system extras in step with the carousel:
            // render the straddling systems translated by (i - camOffset)*width so the logo slides
            // in and out instead of snapping. Only for a per-system path in the system view.
            bool perSystem = !gamelist && rawPath.find("${system.") != std::string::npos;
            if (perSystem && mEsdeCamAnimDur > 0.0f && (int)mEsdeSysList.size() > 1) {
                float camOffset = mEsdeCamOffset; int n = (int)mEsdeSysList.size();
                for (int i = (int)floorf(camOffset); i <= (int)ceilf(camOffset); i++) {
                    int idx = ((i % n) + n) % n;
                    drawSysImage(mEsdeSysList[idx], (float)(i - camOffset) * mWidth);
                }
                continue;
            }
            if (!rawPath.empty() && drawSysImage(focSys, 0.0f)) continue;
            // No static art: bind the scraped cover (gamelist imageType), else the default.
            GLuint tex = 0; float coverAr = 1.0f;
            const int pendBefore = mEsdeArtPendingFrame;
            if (e->has("imageType")) {
                // The navigated game, or a gameselector-picked game (system-view background art).
                std::string iRom = curRom;
                const std::string imgType = e->getS("imageType", std::string("cover"));
                if (iRom.empty()) {
                    std::string gs = e->getS("gameselector", std::string());
                    // ES-DE auto-links an image that names no <gameselector> to the view's SINGLE
                    // gameselector ("if only one gameselector is defined it does not need to be
                    // explicitly linked"). codywheel's system-view <image name="artwork"> (imageType
                    // screenshot, no gameselector attribute) relies on this to show a picked game's
                    // screenshot as the background; without the fallback nano drew nothing (black).
                    if (gs.empty() && esdeGsSel.size() == 1) gs = esdeGsSel.begin()->first;
                    if (!gs.empty()) iRom = esdeGsRom(gs, imgType);
                }
                if (!iRom.empty())
                    tex = esdeGameMediaTex(iRom, imgType, &coverAr);
            }
            if (!tex && mEsdeArtPendingFrame != pendBefore) continue;   // media still decoding: not the default
            if (!tex) {
                // ES-DE loads <default> through the SAME setImage/resize path as the resolved media
                // (ImageComponent::setDefaultImage), so the fallback honors the element's size/maxSize/
                // cropSize box: stretched for a both-axis <size>, cover-cropped for <cropSize>, contain-
                // fit for <maxSize>/single-axis. Bind it as the texture with its native aspect and fall
                // through to the shared fit block below. (rectOf gives a 0-box for a cropSize-only
                // element, so drawing the default at esdeArtTex's contain-fit size skipped it entirely -
                // a cropSize <default> background then vanished instead of cover-filling; a both-axis
                // size default contain-fit instead of stretching. maxSize stays byte-identical.)
                std::string def = e->getPath("default");
                if (focSys >= 0) def = esdeResolveSystemPath(def, focSys);
                if (!def.empty()) {
                    float lbW = w, lbH = h;   // rasterise target; take the cropSize box when rectOf gave 0
                    if (lbW < 1.0f || lbH < 1.0f) {
                        lbW = e->getPair("cropSize", 0, 1.0f) * mWidth;
                        lbH = e->getPair("cropSize", 1, 1.0f) * mHeight;
                    }
                    if (lbW < 1.0f) lbW = (float)mWidth;
                    if (lbH < 1.0f) lbH = (float)mHeight;
                    EsdeSvg a = esdeArtTex(def, (int)lbW, (int)lbH);
                    if (a.tex) {
                        tex = a.tex;
                        int diw = a.w, dih = a.h;   // esdeArtTex returns the contain-fit size; the fit
                        auto dit = mEsdePngDims.find(def);   // block needs the NATIVE aspect
                        if (dit != mEsdePngDims.end() && dit->second.first > 0 && dit->second.second > 0)
                            { diw = dit->second.first; dih = dit->second.second; }
                        coverAr = dih > 0 ? (float)diw / (float)dih : 1.0f;
                    }
                }
            }
            if (tex) {
                float ar = coverAr > 0.0f ? coverAr : 1.0f;
                if (e->has("cropSize")) {
                    // ES-DE cover-crops a scraped cover carrying <cropSize> (setCroppedSize ->
                    // coverFitCrop): scale to FILL the cropSize box, crop the overflow honoring
                    // cropPos. rectOf gives w=h=0 for a cropSize-only element, so the box must be
                    // taken from cropSize here (a full-screen gamelist background is cropSize 1 1);
                    // without this the scraped background was contain-fit into a 0x0 box and vanished.
                    // Mirrors the static-path cropSize sub-path above and the video-still cover path.
                    float boxW = e->getPair("cropSize", 0, 1.0f) * mWidth;
                    float boxH = e->getPair("cropSize", 1, 1.0f) * mHeight;
                    float fw, fh;
                    if (boxW / ar >= boxH) { fw = boxW; fh = boxW / ar; }
                    else                   { fh = boxH; fw = boxH * ar; }
                    float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
                    float bx = e->getPair("pos", 0, 0) * mWidth - ox * boxW;
                    float by = e->getPair("pos", 1, 0) * mHeight - oy * boxH;
                    float cpx = e->getPair("cropPos", 0, 0.5f), cpy = e->getPair("cropPos", 1, 0.5f);
                    bool overflow = (fw > boxW + 1.0f) || (fh > boxH + 1.0f);
                    bool inset = bx > 0.5f || by > 0.5f ||
                                 bx + boxW < mWidth - 0.5f || by + boxH < mHeight - 0.5f;
                    bool needClip = overflow && inset;
                    if (needClip) scissorLogicalRect(bx, by, boxW, boxH);
                    drawImg(tex, bx - (fw - boxW) * cpx, by - (fh - boxH) * cpy, fw, fh,
                            c[0], c[1], c[2], c[3], rotRad);
                    if (needClip) glDisable(GL_SCISSOR_TEST);
                } else if (e->has("size") && e->getPair("size", 0, -1.0f) > 0.0f &&
                                             e->getPair("size", 1, -1.0f) > 0.0f) {
                    // ES-DE both-axes <size> = setResize = STRETCH the scraped cover to fill the box
                    // (aspect ignored), matching the static-path drawSysImage stretch. A <maxSize> or a
                    // single-axis <size> stays contain-fit below. Fit precedence cropSize -> size ->
                    // maxSize mirrors ImageComponent::applyTheme.
                    float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
                    float dx = e->getPair("pos", 0, 0) * mWidth - ox * w;
                    float dy = e->getPair("pos", 1, 0) * mHeight - oy * h;
                    drawImg(tex, dx, dy, w, h, c[0], c[1], c[2], c[3], rotRad);
                } else if (e->has("size") &&
                           ((e->getPair("size", 0, -1.0f) == 0.0f && e->getPair("size", 1, -1.0f) > 0.0f) ||
                            (e->getPair("size", 1, -1.0f) == 0.0f && e->getPair("size", 0, -1.0f) > 0.0f))) {
                    // ES-DE <size> with ONE axis 0 (setResize with a 0 component): fix the non-zero
                    // axis and DERIVE the other from the image aspect ratio, keeping the image whole
                    // (ImageComponent::resize). Artflix's gamelistfanart uses "0 1" = full height,
                    // width from aspect, right-anchored - contain-fitting into a 0-width box collapsed
                    // it to nothing (black), which is why the brick-wall default never showed.
                    float szx = e->getPair("size", 0, 0.0f), szy = e->getPair("size", 1, 0.0f);
                    float fw, fh;
                    if (szx == 0.0f) { fh = szy * mHeight; fw = fh * ar; }
                    else             { fw = szx * mWidth;  fh = fw / ar; }
                    float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
                    float dx = e->getPair("pos", 0, 0) * mWidth - ox * fw;
                    float dy = e->getPair("pos", 1, 0) * mHeight - oy * fh;
                    drawImg(tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3], rotRad);
                } else {
                    // Contain-fit the cover to its own aspect ratio inside the element box, as
                    // ES-DE does for a maxSize image and as nano's own video path already does,
                    // rather than stretching it to fill the box.
                    float fw = w, fh = w / ar;
                    if (fh > h) { fh = h; fw = h * ar; }
                    float ox = e->getPair("origin", 0, 0), oy = e->getPair("origin", 1, 0);
                    float dx = e->getPair("pos", 0, 0) * mWidth - ox * fw;
                    float dy = e->getPair("pos", 1, 0) * mHeight - oy * fh;
                    drawImg(tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3], rotRad);
                }
            } else if (w > 1 && h > 1 && e->has("color"))
                drawQuad(x, y, w, h, c[0], c[1], c[2], c[3]);   // solid band (no texture)

        } else if (t == "animation") {
            // ES-DE animation element: an animated GIF (Lottie .json is unsupported). Decode every
            // frame once (esdeAnimGet), pick the current one by wall clock, and draw it like an
            // <image> minus the crop mode ES-DE does not offer here: an explicit <size> (both axes)
            // stretches; a single 0 axis or <maxSize> derives/contain-fits from the frame aspect;
            // anchored by origin, tinted by color/colorEnd, filtered by brightness/saturation/
            // cornerRadius, faded by opacity, rotated by rotation. mDisplayDirty advances the loop.
            std::string rawPath = e->getPath("path");
            const int focSys = (!mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size())
                                   ? mEsdeSysList[mEsdeSysSel] : -1;
            if (rawPath.find("${system.") != std::string::npos && focSys >= 0)
                rawPath = esdeResolveSystemPath(rawPath, focSys);
            auto isGif = [](const std::string& s) {
                if (s.size() < 4) return false;
                std::string e4 = s.substr(s.size() - 4);
                for (auto& ch : e4) ch = (char)tolower((unsigned char)ch);
                return e4 == ".gif";
            };
            const EsdeAnim* an = (!rawPath.empty() && isGif(rawPath) &&
                                  access(rawPath.c_str(), R_OK) == 0) ? esdeAnimGet(rawPath) : nullptr;
            if (an && !an->frames.empty()) {
                int64_t ph = an->totalMs > 0 ? ((int64_t)uptimeMillis() % an->totalMs) : 0;
                int fidx = 0, acc = 0;
                for (; fidx + 1 < (int)an->frames.size(); fidx++) {
                    acc += an->delaysMs[fidx];
                    if (ph < acc) break;
                }
                GLuint tex = an->frames[fidx];
                float op = e->getF("opacity", 1.0f);
                float rot = e->getF("rotation", 0.0f) * 0.017453293f;
                float ar = an->nh > 0 ? (float)an->nw / (float)an->nh : 1.0f;
                float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
                // ES-DE AnimationComponent has no cover/crop mode (ThemeData rejects cropSize on
                // <animation>): a both-axis <size> stretches, a single-0 <size> or <maxSize>
                // contain-fits from the frame aspect, anchored by origin (GIFAnimComponent/
                // LottieAnimComponent resize()).
                float szx = e->getPair("size", 0, 0.0f), szy = e->getPair("size", 1, 0.0f);
                float mxx = e->getPair("maxSize", 0, 0.0f), mxy = e->getPair("maxSize", 1, 0.0f);
                float fw, fh;
                if (e->has("size") && szx > 0.0f && szy > 0.0f) {          // stretch to the box
                    fw = szx * mWidth; fh = szy * mHeight;
                } else if (e->has("size") && szx > 0.0f) {                 // derive height from aspect
                    fw = szx * mWidth; fh = fw / ar;
                } else if (e->has("size") && szy > 0.0f) {                 // derive width from aspect
                    fh = szy * mHeight; fw = fh * ar;
                } else if (e->has("maxSize") && mxx > 0.0f && mxy > 0.0f) { // contain-fit
                    float bw = mxx * mWidth, bh = mxy * mHeight;
                    fw = bw; fh = bw / ar;
                    if (fh > bh) { fh = bh; fw = bh * ar; }
                } else {                                                   // native pixels
                    fw = (float)an->nw; fh = (float)an->nh;
                }
                float dx = e->getPair("pos", 0, 0.0f) * mWidth - ox * fw;
                float dy = e->getPair("pos", 1, 0.0f) * mHeight - oy * fh;
                // ES-DE tints the animation by color->colorEnd (gradientType horizontal/vertical) and
                // applies brightness/saturation/cornerRadius through the same shader path as <image>
                // (GIFAnimComponent/LottieAnimComponent applyTheme; defaults white/none = untinted).
                // interpolation picks the magnify filter (default nearest, matching ES-DE).
                float col[4]; colorOf(e, "color", 1, 1, 1, 1, col);
                float gradEnd[4]; bool grad = e->getColor("colorEnd", gradEnd);
                if (grad) gradEnd[3] *= op;
                bool gradHoriz = e->getS("gradientType", std::string("horizontal")) != "vertical";
                float aSat = std::min(1.0f, std::max(0.0f, e->getF("saturation", 1.0f)));
                float aBright = std::min(2.0f, std::max(-2.0f, e->getF("brightness", 0.0f)));
                float aRad = std::min(0.5f, std::max(0.0f, e->getF("cornerRadius", 0.0f))) * mWidth;
                bool aFx = (aSat != 1.0f || aBright != 0.0f || aRad > 0.0f || grad);
                glBindTexture(GL_TEXTURE_2D, tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, esdeImageMagFilter(e));
                if (aFx) drawIconTexFx(tex, dx, dy, fw, fh, col[0], col[1], col[2], col[3], rot,
                                       aSat, aBright, aRad, grad ? gradEnd : nullptr, gradHoriz);
                else     drawIconTex(tex, dx, dy, fw, fh, col[0], col[1], col[2], col[3], rot);
                if (an->frames.size() > 1) { mEsdeWantsFastFrame = true; mDisplayDirty = true; }   // keep advancing the loop
            }

        } else if (t == "text" || t == "gamelistinfo") {
            float x, y, w, h; rectOf(e, x, y, w, h);
            float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
            // Thimsy's platform banner text (owner, 2027-01-01/02): on the transparent banner
            // over the page (the Game Boy banner is the reference look), white on a dark
            // Background Colour and black on a light one.
            if (e->name == "system-name" &&
                nanoesdeplatforms::tilesPlatforms(mEsdeDocKey.set, gamelist)) {
                float bg[3] = {0.0f, 0.0f, 0.0f};
                minimaSolidBg(&bg[0], &bg[1], &bg[2]);
                c[0] = c[1] = c[2] =
                    nanoesdeplatforms::darkTextOn(bg[0], bg[1], bg[2]) ? 0.0f : 1.0f;
            }
            // ES-DE TextComponent default fontSize is 0.045; the system-view game counter path keeps
            // its historical 0.035 default, so only branch the fallback for a fontPath-less gamelistinfo.
            float sc = fontPx(e, t == "gamelistinfo" ? 0.045f : 0.035f);
            std::string s = e->getS("text", std::string());
            // ES-DE gamelistinfo (GamelistView): a persistent line in the gamelist view showing the
            // system's game count and favorite count, each preceded by a FontAwesome glyph (controller
            // U+F11B, star U+F005), rendered through the FA fallback face. nano does not model per-folder
            // entry or search filters here, so the folder/filter string variants are not emitted.
            if (t == "gamelistinfo" && !mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size()
                && esdeFocused() != nanoesdeplatforms::kApps) {
                const auto& sys = esdeSys(esdeFocused());
                // Count a game as a favourite from either nano's own store or the ES-DE <favorite>
                // metadata, so the counter matches the control and the textlist star indicator.
                int total = (int)sys.roms.size(), favs = favCount();
                s = "\xEF\x84\x9B " + std::to_string(total) +      // U+F11B controller
                    "  \xEF\x80\x85 " + std::to_string(favs);      // U+F005 star
            }
            if (s.empty() && e->has("metadata")) {
                const std::string& md = e->getS("metadata", std::string());
                if (!curRom.empty()) {
                    const ScrapeEntry* se = esdeMetaFor(curRom);
                    if (se) {
                        if (md == "description") s = se->synopsis;
                        else if (md == "genre") s = se->genre;
                        else if (md == "developer") s = se->developer;
                        else if (md == "publisher") s = se->publisher;
                        else if (md == "players") s = se->players;
                        else if (md == "name") s = se->title;
                        // ES-DE playtime is a text metadata formatted by getPlayTimeString: an
                        // unplayed game reads "unknown", else "N minutes" / "N.t hours" like Steam.
                        else if (md == "playtime") s = esdePlayTimeString(se->playTime);
                        // ES-DE playcount is the raw launch tally (metadata default 0), rating a text
                        // element shows the 0..5 star value via RatingComponent::getRatingValue.
                        else if (md == "playcount") s = se->playCount.empty() ? "0" : se->playCount;
                        else if (md == "rating") s = esdeRatingValue(se->rating);
                    }
                    // rating and playcount are numeric metadata with a built-in "0" default, so the
                    // real app renders "0" (getRatingValue("0") -> "0") even for an unscraped game with
                    // no gamelist.xml entry: TextComponent::setValue sees a non-empty value and never
                    // substitutes a :space: defaultValue. Without this an unscraped rating/playcount
                    // row showed the blank :space: placeholder instead of the control's "0".
                    if (md == "rating" && s.empty()) s = esdeRatingValue(se ? se->rating : std::string());
                    else if (md == "playcount" && s.empty()) s = "0";
                    // ES-DE FileData::getName defaults to the cleaned file name when a game carries no
                    // <name> metadata, so a "name" text/container (Artflix's top-left game-name) shows
                    // the filename-derived title even for an unscraped game. nano only had the scrape
                    // title, so an unscraped game drew nothing. Fall back to the rom's display name
                    // (basename without extension), matching the wheel label and the control.
                    if (md == "name" && s.empty()) {
                        size_t sl = curRom.find_last_of('/');
                        std::string base = (sl == std::string::npos) ? curRom : curRom.substr(sl + 1);
                        size_t dot = base.find_last_of('.');
                        if (dot != std::string::npos) base = base.substr(0, dot);
                        s = base;
                    }
                }
                // The game's system name (Analogue's gamelist-carousel subtitle "game-system-name",
                // adroit's systemFullname). System-level, so independent of the scrape entry. As in
                // ES-DE's collections, the source of a game of Recently Played is its own system.
                if (s.empty() && !curRom.empty() &&
                    (md == "sourceSystemName" || md == "sourceSystemFullname" ||
                     md == "systemName" || md == "systemFullname") &&
                    !mEsdeSysList.empty() && mEsdeSysSel < (int)mEsdeSysList.size()) {
                    const int own = md.rfind("source", 0) == 0 ? esdeFocusedLibrarySystem() : -1;
                    const int id = own >= 0 ? own : esdeFocused();
                    const bool longName = md == "sourceSystemFullname" || md == "systemFullname";
                    s = longName || nanoesdeplatforms::isExtra(id) ? esdeShownName(esdeSys(id)) : esdeSys(id).name;
                }
            }
            if (s.empty() && e->has("systemdata") && !mEsdeSysList.empty() &&
                mEsdeSysSel < (int)mEsdeSysList.size()) {
                const auto& sys = esdeSys(esdeFocused());
                const std::string& sd = e->getS("systemdata", std::string());
                // ES-DE systemdata (SystemView.cpp): "name" is the internal es_systems.xml name
                // (SystemData::getName, e.g. "nes") and "fullname" the display full name
                // (getFullName, e.g. "Nintendo Entertainment System"). The value is LOWER-case;
                // nano matched the camelCase "fullName" that no theme emits, so every
                // <systemdata>fullname</systemdata> title (artflix/ps5-menu/xmb-menu/codywheel
                // system-name) resolved empty and vanished. Map "name" to the internal key and
                // "fullname" through nano's ES-DE full-name table (the same lookup the carousel uses).
                std::string sysKey = esdeThemeSystemName(sys.romDir, sys.shortname);
                if (sd == "name") s = !sysKey.empty() ? sysKey : sys.name;
                else if (sd == "fullname") s = esdeShownName(sys);
                else if (sd.rfind("gamecount", 0) == 0 && esdeFocused() != nanoesdeplatforms::kApps) {
                    // ES-DE SystemView::updateGameCount: the bare "gamecount" renders
                    // "N games (M favorites)" with singular/plural on both counts; the
                    // *Games / *Favorites variants keep just one half; the *NoText variants
                    // emit the raw number. A game counts as a favorite from nano's own store or the
                    // ES-DE <favorite> metadata (the focused system's gamelist is already loaded).
                    int total = (int)sys.roms.size();
                    const int favs = favCount();
                    auto plural = [](int n, const char* one, const char* many) {
                        char b[64];
                        snprintf(b, sizeof(b), n == 1 ? one : many, n);
                        return std::string(b);
                    };
                    if (sd == "gamecountGamesNoText") s = std::to_string(total);
                    else if (sd == "gamecountFavoritesNoText") s = std::to_string(favs);
                    else if (sd == "gamecountGames") s = plural(total, trDyn("%d game"), trDyn("%d games"));
                    else if (sd == "gamecountFavorites") s = plural(favs, trDyn("%d favorite"), trDyn("%d favorites"));
                    else s = plural(total, trDyn("%d game"), trDyn("%d games")) + " (" +
                             plural(favs, trDyn("%d favorite"), trDyn("%d favorites")) + ")";
                }
            }
            // ES-DE: a metadata/systemdata-bound text with no value falls back to <defaultValue>
            // (":space:" -> a single space placeholder), so an unscraped Developer/Publisher/Genre
            // row still holds its slot instead of collapsing (TextComponent::setValue). A literal
            // <text> element is unaffected (it already carries its own string).
            if (s.empty() && (e->has("metadata") || e->has("systemdata"))) {
                s = e->getS("defaultValue", std::string());
                if (s == ":space:") s = " ";
                // With no theme <defaultValue>, ES-DE shows the metadata field's built-in default
                // value, and genre/developer/publisher/players/playtime all read "unknown" (the value
                // TextComponent::setValue substitutes the defaultValue for; TextComponent.cpp:388). So
                // an unscraped genre / an unplayed game's playtime row reads "unknown", not blank -
                // e.g. Atari 50 Menu's game-genre. Other fields default to empty and stay blank.
                if (s.empty() && e->has("metadata")) {
                    const std::string& md = e->getS("metadata", std::string());
                    if (md == "genre" || md == "developer" || md == "publisher" ||
                        md == "players" || md == "playtime")
                        s = trDyn("unknown");
                }
            }
            if (!s.empty()) {
                const std::string& lc = e->getS("letterCase", std::string());
                esdeLetterCase(s, lc);
                // ES-DE applies <rotation> to a text element; nano's glyph layout is axis-aligned, so a
                // rotated text goes through the offscreen-FBO rotate path, pivoting about the element's
                // rotationOrigin (default origin). Opt-in: rotation==0 falls straight through unchanged.
                float rotDeg = e->getF("rotation", 0.0f);
                if (rotDeg != 0.0f) {
                    float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
                    float rox = e->has("rotationOrigin") ? e->getPair("rotationOrigin", 0, ox) : ox;
                    float roy = e->has("rotationOrigin") ? e->getPair("rotationOrigin", 1, oy) : oy;
                    float szx = e->getPair("size", 0, 0.0f), szy = e->getPair("size", 1, 0.0f);
                    float pxn = e->getPair("pos", 0, 0.0f), pyn = e->getPair("pos", 1, 0.0f);
                    esdeDrawRotatedText(s, (pxn + (rox - ox) * szx) * mWidth,
                                           (pyn + (roy - oy) * szy) * mHeight,
                                        sc, faceOf(e), c, rotDeg);
                    continue;
                }
                // ES-DE TextComponent renderBackground: a filled rounded rect the size of the
                // element box (mSize) widened by backgroundMargins.x+.y and shifted left by
                // backgroundMargins.x, drawn BEHIND the glyphs (TextComponent.cpp:262-271; margins
                // and cornerRadius clamped 0..0.5 and scaled by screen width, :613-622). Only a
                // SIZED text element has a defined box here; auto-sized labels are a follow-up.
                // No-op unless the theme sets backgroundColor, so plate-less labels are unchanged.
                if (w > 1.0f && h > 1.0f) {
                    float bg[4];
                    if (e->getColor("backgroundColor", bg) && bg[3] > 0.0f) {
                        bg[3] *= e->getF("opacity", 1.0f);
                        auto cl = [](float v) { return std::min(0.5f, std::max(0.0f, v)); };
                        float bmX = cl(e->getPair("backgroundMargins", 0, 0.0f)) * mWidth;
                        float bmY = cl(e->getPair("backgroundMargins", 1, 0.0f)) * mWidth;
                        float rad = cl(e->getF("backgroundCornerRadius", 0.0f)) * mWidth;
                        drawRoundedRect(x - bmX, y, w + bmX + bmY, h, rad, bg[0], bg[1], bg[2], bg[3]);
                    }
                }
                // ES-DE anchors a text by its rendered glyph box (TextComponent mSize), so a
                // bottom/right/center origin shifts the text by its own measured extent. rectOf
                // only offsets by an explicit <size>; when a dimension is absent (w or h came out
                // 0) apply the origin against the content here - e.g. the atari title's origin
                // (0 1) seats its baseline on the anchor instead of hanging a line-height below it.
                float eox = e->getPair("origin", 0, 0.0f), eoy = e->getPair("origin", 1, 0.0f);
                if (w <= 1.0f && eox != 0.0f) x -= eox * measureText(s.c_str(), sc, faceOf(e));
                if (h <= 1.0f && eoy != 0.0f) y -= eoy * sc * FONT_CHAR_H;
                std::string alignS = e->getS("horizontalAlignment", std::string());
                // A sized multi-line box (e.g. the gamelist synopsis container) word-wraps and
                // clips; a single-line label draws aligned in place. ES-DE turns the description
                // into an auto-scrolling container by default, so pass the game id as the scroll
                // key for a description (or an explicit container) to enable the vertical crawl.
                const std::string& mdT = e->getS("metadata", std::string());
                bool container = e->getB("container", mdT == "description");
                // ES-DE seats every text baseline at (yTop+yBot)/2 below its box top
                // (Font::buildTextCache): yTop = the 'S' cap-height bearing, yBot =
                // getHeight(lineSpacing) = em*lineSpacing (default 1.5). A box taller than that
                // 1.5*em text height then vertical-aligns within the slack (render yOff); a
                // shorter or auto-height box just centres the single line. nano's drawText seats
                // the baseline 0.8*em below the draw origin, so fold ES-DE's seating into a y
                // offset - the single-line twin of drawWrapped's topInset. Without it an
                // auto-height label (e.g. adroit's system-name header) rides ~0.3*em too high.
                float emPx = sc * (float)FONT_CHAR_H;
                int capRpx = (int)lroundf(emPx); if (capRpx < 6) capRpx = 6;
                const GlyphInfo* capG = ensureGlyph('S', capRpx, faceOf(e));
                float yTopCap = capG ? (float)capG->bearingY : emPx * 0.72f;
                // ES-DE clamps lineSpacing to [0.5, 3.0] (TextComponent::setLineSpacing).
                float yBot = emPx * std::min(3.0f, std::max(0.5f, e->getF("lineSpacing", 1.5f)));
                const std::string& va = e->getS("verticalAlignment", std::string());
                float baseFromTop;
                if (h > yBot && !container && va == "top")
                    baseFromTop = (yTopCap + yBot) * 0.5f;
                else if (h > yBot && !container && va == "bottom")
                    baseFromTop = h - (yBot - yTopCap) * 0.5f;
                else {
                    // center (ES-DE default) and every box <= the text height: the line centres,
                    // which for a sized box works out to (boxH + yTop)/2 and for auto-height to
                    // (1.5*em + yTop)/2 - both expressed as (hEff + yTop)/2.
                    float hEff = (h > 1.0f && !container) ? h : yBot;
                    baseFromTop = (hEff + yTopCap) * 0.5f;
                }
                float vOff = baseFromTop - emPx * 0.8f;
                // ES-DE TextComponent word-wraps to any defined width; a height of 0 just makes the
                // component auto-height (it grows to fit the wrapped lines) rather than single-line.
                // analogue-os-menu's carousel game-name is <size>0.4375 0</size> and wraps "AeroGauge
                // (Japan)" / "(Demo) (Kiosk)" over two lines; nano only wrapped when the box was tall
                // enough, so an auto-height name ran off the screen as one line. Wrap whenever a width
                // is set - a short name still lays out as one line, and drawWrapped draws every line
                // from the top when boxH is 0. The seating matches the single-line path for one line.
                if (w > 1.0f && (h > sc * FONT_CHAR_H * 1.6f || h <= 1.0f)) {
                    // Pass the element's verticalAlignment so a fitting wrapped block (e.g. a
                    // single-line game-name in a tall box) centres in its box as ES-DE does, rather
                    // than pinning to the top; an overflowing container still top-anchors and scrolls.
                    // A CONTAINER is the exception: ES-DE wraps its text in an auto-height component
                    // (mSize.y == textHeight), so the valign offset branch (mSize.y > textHeight) never
                    // fires and the ScrollableContainer always renders its content from the top. A
                    // container that sets verticalAlignment=bottom (artflix's system-name heading, a
                    // single line in a 0.2-tall box) must therefore still top-anchor, not sink to the
                    // box bottom and overlap the game count / description below it.
                    std::string vAlignS = container ? std::string("top")
                                                     : e->getS("verticalAlignment", std::string());
                    // ES-DE ScrollableContainer honours per-element scroll overrides (setScrollParameters,
                    // ScrollableContainer.cpp:115-129): containerStartDelay (s, clamp 0..10),
                    // containerScrollSpeed (clamp 0.1..10, speed = AUTO_SCROLL_SPEED/value) and
                    // containerResetDelay (s, clamp 0..20). Defaults 4.5s / 1.0 / 7.0s.
                    float startDelayMs = e->has("containerStartDelay")
                        ? std::min(10.0f, std::max(0.0f, e->getF("containerStartDelay", 4.5f))) * 1000.0f
                        : 4500.0f;
                    float scrollSpeedConst = 4.0f /
                        std::min(10.0f, std::max(0.1f, e->getF("containerScrollSpeed", 1.0f)));
                    float resetDelayMs = e->has("containerResetDelay")
                        ? std::min(20.0f, std::max(0.0f, e->getF("containerResetDelay", 7.0f))) * 1000.0f
                        : 7000.0f;
                    drawWrapped(s, x, y, w, h, sc,
                                std::min(3.0f, std::max(0.5f, e->getF("lineSpacing", 1.5f))),
                                alignS.c_str(), c,
                                container ? curRom : std::string(), faceOf(e), vAlignS.c_str(),
                                startDelayMs, scrollSpeedConst, resetDelayMs);
                }
                else if (w > 1.0f) {
                    // ES-DE horizontal container (containerType=horizontal, e.g. linear's Developer/
                    // Publisher): a single-line value that, when it overflows the box, LEFT-anchors
                    // (ignoring the theme alignment; TextComponent.cpp:240-247 offsetX=0 on overflow)
                    // and marquee-scrolls left after containerStartDelay, with a trailing gap + a second
                    // copy wrapping seamlessly (mHorizontalScrolling / ScrollableContainer horizontal).
                    // nano used to centre + clip it, showing the middle of the string; match ES-DE.
                    bool hCont = container &&
                                 e->getS("containerType", std::string()) == "horizontal";
                    float twH = hCont ? measureText(s.c_str(), sc, faceOf(e)) : 0.0f;
                    if (hCont && twH > w + 1.0f) {
                        if (curRom != mEsdeHScrollRom) { mEsdeHScrollRom = curRom; mEsdeHScrollStart.clear(); }
                        std::string hk = e->name;
                        auto hi = mEsdeHScrollStart.find(hk);
                        if (hi == mEsdeHScrollStart.end())
                            hi = mEsdeHScrollStart.emplace(hk, (int64_t)uptimeMillis()).first;
                        // Same speed/delay/gap model as the textlist marquee: speed = the 26-capital
                        // advance * 0.247 * containerScrollSpeed; delay = containerStartDelay (default
                        // 1.5s here, matching TextComponent mScrollDelay); return gap = speed * gap.
                        float sizeRef = measureText("ABCDEFGHIJKLMNOPQRSTUVWXYZ", sc, faceOf(e));
                        float spd = sizeRef * 0.247f *
                            std::min(10.0f, std::max(0.1f, e->getF("containerScrollSpeed", 1.0f)));
                        float cgap = std::min(5.0f, std::max(0.1f, e->getF("containerScrollGap", 1.5f)));
                        float delay = std::min(10.0f, std::max(0.0f,
                            e->getF("containerStartDelay", 1.5f))) * 1000.0f;
                        float retLen = spd * cgap;
                        float scT = spd > 0.0f ? twH * 1000.0f / spd : 0.0f;
                        float retT = spd > 0.0f ? retLen * 1000.0f / spd : 0.0f;
                        float maxT = delay + scT + retT;
                        float t = maxT > 0.0f
                            ? std::fmod((float)((int64_t)uptimeMillis() - hi->second), maxT) : 0.0f;
                        float st2 = scT + retT, off = 0.0f;
                        if (t >= delay && st2 > 0.0f && t < delay + st2)
                            off = (twH + retLen) * (t - delay) / st2;
                        scissorLogicalRect(x, y - sc * FONT_CHAR_H, w, sc * FONT_CHAR_H * 3.0f);
                        drawText(s.c_str(), x - off, y + vOff, sc, c[0], c[1], c[2], c[3], faceOf(e));
                        drawText(s.c_str(), x - off + twH + retLen, y + vOff, sc,
                                 c[0], c[1], c[2], c[3], faceOf(e));
                        glDisable(GL_SCISSOR_TEST);
                        mEsdeWantsFastFrame = true; mDisplayDirty = true;
                    } else {
                        // ES-DE clips a single-line text element to its width, so an over-long value
                        // (e.g. modern's Publisher/Developer) does not bleed into the next column.
                        scissorLogicalRect(x, y - sc * FONT_CHAR_H, w, sc * FONT_CHAR_H * 3.0f);
                        drawAligned(s, x, y + vOff, w, sc, alignS.c_str(), c, faceOf(e));
                        glDisable(GL_SCISSOR_TEST);
                    }
                } else
                    drawAligned(s, x, y + vOff, w, sc, alignS.c_str(), c, faceOf(e));
            }

        } else if (t == "video") {
            // A <video> with an imageType shows the game's media; nano has no live game video so it
            // renders that imageType's scraped boxart (the only per-game art nano keeps) as a static
            // stand-in. A <video> with only a fixed <path> and NO imageType is a played media FILE -
            // e.g. Adroit's backgroundvideo -> ${backgroundmp4}, a full-screen size 1 1 background.
            // Play it through the HW decoder (esdeBgVideo) when the file exists; ./none / missing ->
            // stop any running background video and draw nothing (never stretch the box art here).
            // nano has ONE hardware video decoder, so a no-imageType <video> (a fixed <path> media
            // file, not a per-game preview) can only play if it is a single substantial background:
            // the theme's full-screen video (Adroit's size 1 1 backgroundvideo). A theme that also
            // uses small overlay videos (catppuccin's animated accent bars, size 1 0.01) would starve
            // the one decoder and mis-size, so only a substantial/background video is played; anything
            // nano does not play must still show the element's STATIC image, so we fall through to the
            // <defaultImage> path below instead of returning here. Threshold is area, so a full or
            // half-screen background plays while a thin bar does not.
            const bool noImageType = !e->has("imageType");
            bool playedBg = false;
            if (noImageType) {
                float vsx = e->getPair("size", 0, 0.0f), vsy = e->getPair("size", 1, 0.0f);
                if (vsx * vsy >= 0.2f) {
                    // A substantial/background fixed-path video asks for the decoder (a game's
                    // video outranks it); without the decoder the element shows its defaultImage.
                    const std::string& vpath = e->getPath("path");
                    bool playable = !vpath.empty() && access(vpath.c_str(), R_OK) == 0;
                    if (playable) {
                        esdeVideoWant(vpath, 0, false);
                        if (mEsdeBgVideoPath == vpath) {
                            float x, y, w, h; rectOf(e, x, y, w, h);
                            if (w < 1.0f) w = (float)mWidth;
                            if (h < 1.0f) h = (float)mHeight;
                            esdeBgVideoDraw(x, y, w, h);
                            playedBg = true;
                        }
                    }
                }
            }
            // The still image inside a <video> follows ImageComponent fit semantics (VideoComponent
            // sets up mStaticImage via setResize/setMaxSize/setCroppedSize): size/maxSize contain-fit
            // the cover, cropSize cover-crops it. mDrawPillarboxes only draws the video's black-bar
            // frame and never crops the still image, so a theme's pillarboxes=false (e.g. alekfull's
            // boxart) must NOT fill-crop the cover - it stays contained in its maxSize box.
            float iw = e->getPair("imageMaxSize", 0, 0.0f), ih = e->getPair("imageMaxSize", 1, 0.0f);
            if (iw <= 0 && ih <= 0) { iw = e->getPair("maxSize", 0, 0.0f); ih = e->getPair("maxSize", 1, 0.0f); }
            if (iw <= 0 && ih <= 0) { iw = e->getPair("size", 0, 0.0f); ih = e->getPair("size", 1, 0.0f); }
            bool cropFit = false;
            if (iw <= 0 && ih <= 0) {
                float cx = e->getPair("cropSize", 0, 0.0f), cy = e->getPair("cropSize", 1, 0.0f);
                if (cx > 0 && cy > 0) { iw = cx; ih = cy; cropFit = true; }
            }
            float boxW = iw * mWidth, boxH = ih * mHeight;
            // ES-DE GuiComponent defaults both origin and position to {0,0} (top-left) and only
            // changes them when the element declares "origin"/"pos" - the same defaults nano's image
            // paths use. Defaulting either to 0.5 here silently mis-centres a video that sets pos but
            // no origin: Cathode's system-view backgroundpromo (pos "0 0", cropSize "1 .9", no origin)
            // then anchored its box centre at the screen's top-left corner and pushed its defaultImage
            // (and any still) mostly off-screen. When BOTH are unset the pair still yields a full-screen
            // box, so this only corrects the pos-set/origin-unset case and matches ES-DE exactly.
            float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
            float px = e->getPair("pos", 0, 0.0f) * mWidth, py = e->getPair("pos", 1, 0.0f) * mHeight;
            // ES-DE rounds the video's static image by imageCornerRadius (VideoComponent.cpp:287-288,
            // clamped 0..0.5 * screenWidth); videoCornerRadius rounds the live video box. nano only ever
            // draws the static stand-in, so it applies imageCornerRadius, falling back to
            // videoCornerRadius so a tile the theme rounds only on its video is not drawn hard-cornered.
            // Effective on a contain-fit still (the fitted quad is the drawn image); a cover-cropped
            // still is scissor-clipped to a square box, so the rounding is inert there (as it is round
            // the overflow), matching that nano cannot round a cropped box corner.
            float vRad = e->getF("imageCornerRadius", -1.0f);
            if (vRad < 0.0f) vRad = e->getF("videoCornerRadius", 0.0f);
            vRad = std::min(0.5f, std::max(0.0f, vRad)) * mWidth;
            // The media game: the navigated rom, or a gameselector-picked game from the focused
            // system (atari's full-screen background screenshot). A background video with no explicit
            // box fills the screen and covers it (pillarboxes=false), rather than contain-fitting a
            // sized preview.
            const std::string vImgType = e->getS("imageType", std::string("cover"));
            // ES-DE's VideoComponent treats imageType="none" as "no static image fallback": the
            // element shows only the live per-game video (or its <defaultImage>), never box art
            // (setGameImage has no "none" branch, so the static path stays empty - mImageTypeNone).
            // nano cannot decode a per-game video, so a pure-none <video> draws NOTHING here rather
            // than standing in with the scraped cover, matching what the control shows when a game
            // has no video (aura/xmb-menu/ps5-menu game-video regions). A mixed list keeps its
            // cover-family fallback below; only the whole-string "none" is suppressed.
            std::string vRom = curRom;
            if (vRom.empty()) {
                std::string gs = e->getS("gameselector", std::string());
                // Same ES-DE single-gameselector auto-link as the <image> path above.
                if (gs.empty() && esdeGsSel.size() == 1) gs = esdeGsSel.begin()->first;
                if (!gs.empty()) vRom = esdeGsRom(gs, vImgType);
            }
            const bool fullBg = (boxW <= 1.0f || boxH <= 1.0f);
            if (fullBg) { boxW = (float)mWidth; boxH = (float)mHeight; }
            bool drewVideo = false;
            // A <video> without a fixed path plays the game's own video (else its <default> video)
            // once the game has been selected for <delay> seconds (ES-DE's 1.5 by default), showing
            // the static image until the first frame. Waiting holds the decoder off any other video.
            // Dual screen: the game list's pass on the panel owns the game's video and its delay.
            if (e->getPath("path").empty() && !vRom.empty() && esdeGameVideoAllowed() && !mEsdeDualHomePass) {
                const int64_t now = (int64_t)uptimeMillis();
                if (vRom != mEsdeGameVidRom) { mEsdeGameVidRom = vRom; mEsdeGameVidSinceMs = now; }
                std::string gv = esdeGameMediaPath(vRom, "video");
                if (gv.empty()) {
                    const std::string& dv = e->getPath("default");
                    if (!dv.empty() && access(dv.c_str(), R_OK) == 0) gv = dv;
                }
                if (!gv.empty()) {
                    const float delayMs = std::min(15.0f, std::max(0.0f, e->getF("delay", 1.5f))) * 1000.0f;
                    if (now - mEsdeGameVidSinceMs < (int64_t)delayMs) {
                        // Waiting: stop the last game's video, but let a background video play on.
                        if (mEsdeBgVideoPrio >= 1) esdeVideoWant(std::string(), 1, false);
                        mEsdeWantsFastFrame = true; mDisplayDirty = true;   // start on time
                    } else {
                        // The sound is opened whenever the theme allows it; music and Video Audio
                        // mute or unmute it as they change (esdeBgVideoTick).
                        esdeVideoWant(gv, 1, e->getB("audio", true));
                        const float vAr = mEsdeBgVideoPath == gv ? esdeBgVideoAspect() : 0.0f;
                        if (vAr > 0.0f) {
                            // ES-DE's VideoComponent: size fits the video inside the box (black
                            // pillarboxes round it), maxSize shrinks the box to the video's shape, and
                            // cropSize or no size fill the box and crop the overflow.
                            float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
                            const float sw = e->getPair("size", 0, 0.0f) * mWidth, sh = e->getPair("size", 1, 0.0f) * mHeight;
                            const float mw = e->getPair("maxSize", 0, 0.0f) * mWidth, mh = e->getPair("maxSize", 1, 0.0f) * mHeight;
                            const float cw = e->getPair("cropSize", 0, 0.0f) * mWidth, ch = e->getPair("cropSize", 1, 0.0f) * mHeight;
                            float rw, rh;
                            int fit = 0;
                            bool clip = false, bars = false;
                            if (sw > 1.0f || sh > 1.0f) {
                                rw = sw > 1.0f ? sw : sh * vAr;
                                rh = sh > 1.0f ? sh : sw / vAr;
                                bars = sw > 1.0f && sh > 1.0f && e->getB("pillarboxes", true);
                            } else if (mw > 1.0f && mh > 1.0f) {
                                rw = mw; rh = mw / vAr;
                                if (rh > mh) { rh = mh; rw = mh * vAr; }
                            } else if (cw > 1.0f && ch > 1.0f) {
                                rw = cw; rh = ch; fit = 1; clip = true;   // (only when inset, below)
                            } else {
                                rw = (float)mWidth; rh = (float)mHeight; fit = 1;
                            }
                            const float rx = px - ox * rw, ry = py - oy * rh;
                            // A full-screen scissor suppresses the draw on the DRM path (see the image
                            // cropSize path); the viewport clips a full-screen box anyway.
                            clip = clip && (rx > 0.5f || ry > 0.5f || rx + rw < mWidth - 0.5f || ry + rh < mHeight - 0.5f);
                            if (bars) drawQuad(rx, ry, rw, rh, 0.0f, 0.0f, 0.0f, c[3]);
                            if (clip) scissorLogicalRect(rx, ry, rw, rh);
                            drewVideo = esdeBgVideoDraw(rx, ry, rw, rh, fit, c[3]);
                            if (clip) glDisable(GL_SCISSOR_TEST);
                        }
                    }
                }
            }
            {
                size_t a = vImgType.find_first_not_of(" \t\r\n");
                size_t b = vImgType.find_last_not_of(" \t\r\n");
                if (!drewVideo && a != std::string::npos && vImgType.substr(a, b - a + 1) == "none") continue;
            }
            if (!drewVideo && !noImageType && !vRom.empty() && boxW > 1 && boxH > 1) {
                float ar = 1.0f;
                GLuint tex = esdeGameMediaTex(vRom, vImgType, &ar);
                if (tex && ar > 0.0f) {
                    // Cover-fit (fill the box, crop the overflow) only for a full-screen background
                    // or an explicit cropSize; otherwise contain-fit the still cover inside the box,
                    // exactly as ImageComponent does for a size/maxSize static image.
                    const bool cover = fullBg || cropFit;
                    float fw, fh;
                    if (cover) { if (boxW / ar >= boxH) { fw = boxW; fh = boxW / ar; } else { fh = boxH; fw = boxH * ar; } }
                    else       { fw = boxW; fh = boxW / ar; if (fh > boxH) { fh = boxH; fw = boxH * ar; } }
                    // ES-DE anchors by origin against the FITTED size (ImageComponent sets mSize to it).
                    float bx = px - ox * boxW, by = py - oy * boxH;   // the element box (for clipping)
                    float dx = px - ox * fw,   dy = py - oy * fh;     // the fitted image
                    float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
                    // ES-DE clamps saturation to [0,1] and brightness to [-2,2] in GuiComponent
                    // (applied to the video's static image); match so an out-of-range theme value
                    // cannot over-drive the FX shader past the control.
                    float vSat = std::min(1.0f, std::max(0.0f, e->getF("saturation", 1.0f)));
                    float vBright = std::min(2.0f, std::max(-2.0f, e->getF("brightness", 0.0f)));
                    // Clip the cover overflow only when the box is INSET from the screen (a full-screen
                    // box is already clipped by the viewport, and a full-screen scissor here suppresses
                    // the draw on the DRM path - see the image cropSize path).
                    bool inset = bx > 0.5f || by > 0.5f || bx + boxW < mWidth - 0.5f || by + boxH < mHeight - 0.5f;
                    bool needClip = cover && (fw > boxW + 1.0f || fh > boxH + 1.0f) && inset;
                    if (needClip) scissorLogicalRect(bx, by, boxW, boxH);
                    glBindTexture(GL_TEXTURE_2D, tex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, esdeImageMagFilter(e));
                    if (vSat != 1.0f || vBright != 0.0f || vRad > 0.0f)
                        drawIconTexFx(tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3], 0.0f, vSat, vBright, vRad);
                    else
                        drawIconTex(tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3]);
                    if (needClip) glDisable(GL_SCISSOR_TEST);
                    drewVideo = true;
                }
            }
            // ES-DE's VideoComponent ALWAYS shows a static image (VideoComponent::setImage falls back to
            // mDefaultImagePath): the game's imageType media, or the <defaultImage> when there is no
            // media - which includes the SYSTEM view (no navigated game) and any unscraped game. nano
            // cannot play the video, so when it drew no media it must still render the defaultImage,
            // contain-fit in the box like ImageComponent, or the element shows nothing (e.g. Showcase's
            // system-view TV, whose md_video defaults to splash.svg).
            if (!drewVideo && !playedBg) {
                std::string di = e->getPath("defaultImage");
                if (!di.empty() && boxW > 1 && boxH > 1) {
                    std::string dp = (di.find("${system.") != std::string::npos && esdeFocSys >= 0)
                                         ? esdeResolveSystemPath(di, esdeFocSys) : di;
                    EsdeSvg a = esdeArtTex(dp, (int)boxW, (int)boxH);
                    if (a.tex && a.w > 0 && a.h > 0) {
                        // The static image follows the video's own fit: a full-screen or cropSize box
                        // cover-fills and crops the overflow (honouring cropPos, default 0.5, like
                        // coverFitCrop); a size/maxSize box contain-fits. Cathode's system-view
                        // backgroundpromo defaults to a full-width cropSize TV frame, so it must cover,
                        // not letterbox to a small centred square.
                        float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
                        float vSat = std::min(1.0f, std::max(0.0f, e->getF("saturation", 1.0f)));
                        float vBright = std::min(2.0f, std::max(-2.0f, e->getF("brightness", 0.0f)));
                        const bool cover = fullBg || cropFit;
                        float ar = (float)a.w / (float)a.h;
                        float fw, fh, dx, dy;
                        float bx = px - ox * boxW, by = py - oy * boxH;
                        if (cover) {
                            if (boxW / ar >= boxH) { fw = boxW; fh = boxW / ar; }
                            else                   { fh = boxH; fw = boxH * ar; }
                            float cpx = std::min(1.0f, std::max(0.0f, e->getPair("cropPos", 0, 0.5f)));
                            float cpy = std::min(1.0f, std::max(0.0f, e->getPair("cropPos", 1, 0.5f)));
                            dx = bx - (fw - boxW) * cpx; dy = by - (fh - boxH) * cpy;
                        } else {
                            fw = (float)a.w; fh = (float)a.h;
                            dx = px - ox * fw; dy = py - oy * fh;
                        }
                        bool inset = bx > 0.5f || by > 0.5f || bx + boxW < mWidth - 0.5f || by + boxH < mHeight - 0.5f;
                        bool needClip = cover && (fw > boxW + 1.0f || fh > boxH + 1.0f) && inset;
                        if (needClip) scissorLogicalRect(bx, by, boxW, boxH);
                        glBindTexture(GL_TEXTURE_2D, a.tex);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, esdeImageMagFilter(e));
                        if (vSat != 1.0f || vBright != 0.0f || vRad > 0.0f)
                            drawIconTexFx(a.tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3], 0.0f, vSat, vBright, vRad);
                        else
                            drawIconTex(a.tex, dx, dy, fw, fh, c[0], c[1], c[2], c[3]);
                        if (needClip) glDisable(GL_SCISSOR_TEST);
                    }
                }
            }

        } else if (t == "rating") {
            // Five stars: the first round(rating*5) use filledPath, the rest unfilledPath.
            float frac = 0.0f;
            if (!curRom.empty()) {
                const ScrapeEntry* se = esdeMetaFor(curRom);
                if (se && !se->rating.empty()) {
                    frac = std::max(0.0f, esdeNum((float)atof(se->rating.c_str()), 0.0f));
                    if (frac > 20.0f) frac /= 100.0f;       // 0..100
                    else if (frac > 5.0f) frac /= 20.0f;    // 0..20 (ScreenScraper raw)
                    else if (frac > 1.0f) frac /= 5.0f;     // 0..5
                }
            }
            if (frac > 0.0f || !e->getB("hideIfZero", false)) {
                // ES-DE RatingComponent default star height = 0.06 * screenHeight when the theme
                // omits <size> (ABN sets 0.05 explicitly, so this only changes size-less themes).
                float starH = e->getPair("size", 1, 0.06f) * mHeight;
                if (starH <= 0) starH = 0.06f * mHeight;
                const int stars = 5; float totalW = starH * stars;
                // ES-DE's RatingComponent does not set its own origin, so it inherits GuiComponent's
                // default (0,0) - the star row anchors its top-left at pos. nano previously defaulted
                // origin.y to 0.5, seating a size-less rating half a star-height too high vs the
                // control on the many themes (canvas/shinretro/alekfull/art-book-next) that position
                // a rating with <pos>/<size> but omit <origin>.
                float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
                float x0 = e->getPair("pos", 0, 0.9f) * mWidth - ox * totalW;
                float yTop = e->getPair("pos", 1, 0.6f) * mHeight - oy * starH;
                std::string fp = e->getPath("filledPath"), up = e->getPath("unfilledPath");
                // ES-DE falls back to its built-in star graphics when the theme omits the paths, which
                // is the norm (Linear/Slate). Materialise the same defaults so the row is not blank.
                if (fp.empty()) fp = esdeDefaultStarPath(true);
                if (up.empty()) up = esdeDefaultStarPath(false);
                float col[4]; colorOf(e, "color", 1, 1, 1, 1, col);
                // ES-DE rounds the rating to the nearest 0.1 then draws the full unfilled
                // 5-star row and overlays the filled row clipped to frac of the total width,
                // so half and fractional stars are shown (not whole-star quantised).
                float rv = roundf(frac * 10.0f) / 10.0f;
                if (rv > 1.0f) rv = 1.0f;
                auto drawStarRow = [&](const std::string& p) {
                    if (p.empty()) return;
                    for (int si = 0; si < stars; si++) {
                        EsdeSvg a = esdeArtTex(p, (int)starH, (int)starH);
                        if (a.tex) drawIconTex(a.tex, x0 + si * starH + (starH - a.w) * 0.5f,
                                               yTop + (starH - a.h) * 0.5f, (float)a.w, (float)a.h,
                                               col[0], col[1], col[2], col[3]);
                    }
                };
                float clipW = rv * totalW;
                // ES-DE `overlay` (default true) draws the FULL unfilled row and overlays the filled
                // row clipped to the fill fraction. overlay=false (Slate/Linear/Catppuccin) instead
                // CLIPS the unfilled row to the region to the RIGHT of the fill, so with a
                // semi-transparent filled star the unfilled does not show through it
                // (RatingComponent::setValue: mIconUnfilled.setClipRegion({clipValue,0,mSize.x,...})).
                // For opaque stars (every reference theme) the two are visually identical, since the
                // filled star fully covers the unfilled one on the filled side either way.
                if (e->getB("overlay", true)) {
                    drawStarRow(up);
                } else if (clipW < totalW) {
                    scissorLogicalRect(x0 + clipW, yTop, totalW - clipW, starH);
                    drawStarRow(up);
                    glDisable(GL_SCISSOR_TEST);
                }   // overlay=false + full rating: no unfilled drawn (the full filled row covers it)
                if (clipW > 0.0f && !fp.empty()) {
                    scissorLogicalRect(x0, yTop, clipW, starH);
                    drawStarRow(fp);
                    glDisable(GL_SCISSOR_TEST);
                }
            }

        } else if (t == "clock") {
            esdeDrawClock(e);

        } else if (t == "datetime") {
            float x, y, w, h; rectOf(e, x, y, w, h);
            float c[4]; colorOf(e, "color", 1, 1, 1, 1, c);
            float sc = fontPx(e, 0.033f);
            std::string s;
            {
                // datetime: a per-game metadata date, NOT the current time. nano shows the scraped
                // release date and the ES-DE gamelist lastplayed (playtime is a text element below).
                const std::string& md = e->getS("metadata", std::string());
                if (!curRom.empty() && md == "releasedate") {
                    const ScrapeEntry* se = esdeMetaFor(curRom);
                    if (se) s = se->releaseDate;
                }
                // ES-DE lastplayed auto-enables displayRelative, so it reads "never" for an unplayed
                // game (nano tracks no play history of its own) or "N ... ago" for one played in ES-DE.
                // A theme that forces displayRelative=false gets the absolute YYYY-MM-DD (then run
                // through <format> below, like releasedate).
                else if (!curRom.empty() && md == "lastplayed") {
                    const ScrapeEntry* se = esdeMetaFor(curRom);
                    if (se) {
                        if (e->getB("displayRelative", true))
                            s = esdeLastPlayedString(se->lastPlayed);
                        else if (se->lastPlayed.size() >= 8 &&
                                 se->lastPlayed.compare(0, 8, "19700101") != 0)
                            s = se->lastPlayed.substr(0, 4) + "-" + se->lastPlayed.substr(4, 2) +
                                "-" + se->lastPlayed.substr(6, 2);
                    }
                }
                // ES-DE DateTimeComponent formats the stored date through the element's strftime
                // <format> (getDisplayString -> timeToString(mTime, mFormat)), so <format>%Y</format>
                // shows just the year, %Y-%m the year-month, etc. nano stores the scraped date as
                // "YYYY-MM-DD" or "YYYY" (NanoScraper.h); parse it and re-emit via strftime, falling
                // back to the raw string if it does not parse. Generic for any datetime element.
                if (!s.empty() && e->has("format")) {
                    std::string fmt = e->getS("format", std::string());
                    if (!fmt.empty()) {
                        // Seed day-of-month to 1 like ES-DE's stringToTime (TimeUtil.cpp inits the tm
                        // with tm_mday=1): a year-only date parsed by strptime("%Y") never sets
                        // tm_mday, so a zero-initialised tm would strftime "%Y-%m-%d" as "2020-01-00".
                        // With tm_mday=1 a year-only date resolves to Jan 1, matching ES-DE exactly.
                        struct tm dt = {}; dt.tm_mday = 1; const char* parsed = nullptr;
                        if (s.size() >= 10)      parsed = strptime(s.c_str(), "%Y-%m-%d", &dt);
                        else if (s.size() == 4)  parsed = strptime(s.c_str(), "%Y", &dt);
                        if (parsed) {
                            char out[64] = {0};
                            if (strftime(out, sizeof(out), fmt.c_str(), &dt) > 0) {
                                out[sizeof(out) - 1] = 0; s = out;
                            }
                        }
                    }
                }
                if (s.empty()) {
                    s = e->getS("defaultValue", std::string());
                    // ES-DE DateTimeComponent treats ":space:" as a blank placeholder (a single
                    // space) for an unset value, e.g. linear's Last Played; render it as such
                    // instead of the literal token.
                    if (s == ":space:") s = " ";
                    // With no <defaultValue>, a relative lastplayed on a never-played game reads
                    // "never" (DateTimeComponent.cpp:96).
                    if (s.empty() && md == "lastplayed" && e->getB("displayRelative", true))
                        s = trDyn("never");
                    // Any other unset date (stored time 0, e.g. an unscraped releasedate or a
                    // non-relative unplayed lastplayed) with no theme defaultValue displays
                    // "unknown", NOT blank (DateTimeComponent::getDisplayString, :128-132) -
                    // showcase's release element shows "unknown" for an unscraped game.
                    else if (s.empty())
                        s = trDyn("unknown");
                }
            }
            // ES-DE datetime/clock inherit TextComponent's letterCase (uppercase/lowercase/
            // capitalize), e.g. slate uppercases its release / last-played dates. Parsed but
            // never applied before; no-op when the theme omits it.
            esdeLetterCase(s, e->getS("letterCase", std::string()));
            if (!s.empty()) {
                // Draw the theme's rounded plate behind the text (ES-DE clock/datetime
                // backgroundColor), sized to the glyph box, then the text on top.
                float tw = measureText(s.c_str(), sc), th = sc * FONT_CHAR_H;
                // rectOf only offsets by an explicit <size>; a clock/datetime with an origin and no
                // <size> must seat its center/right on the anchor (ES-DE anchors by the rendered glyph
                // box), same as the text branch. Without this a clock with origin 0 0.5 (e.g.
                // Catppuccin's) hangs half a line below its pos instead of centering on it.
                float eox = e->getPair("origin", 0, 0.0f), eoy = e->getPair("origin", 1, 0.0f);
                if (w <= 1.0f && eox != 0.0f) x -= eox * tw;
                // ES-DE DateTimeComponent (applyTheme, :396-408) KEEPS the themed box when a non-zero
                // <size> is set and vertically aligns its single line within it (it inherits
                // TextComponent's default CENTER); only WITHOUT a size (or a clock) does it auto-size
                // the box to one line. A datetime value that sits just below a label (showcase's
                // RELEASED: over its release year) must therefore centre in its size box, or it rides
                // up and overlaps the label. Reuse the text branch's centre seating for the sized box;
                // keep the one-line collapse (origin.y*th below pos) for a no-size datetime.
                bool sizedDate = h > th * 1.05f;
                if (sizedDate) {
                    float emPx = sc * (float)FONT_CHAR_H;
                    int capRpx = (int)lroundf(emPx); if (capRpx < 6) capRpx = 6;
                    const GlyphInfo* capG = ensureGlyph('S', capRpx, faceOf(e));
                    float yTopCap = capG ? (float)capG->bearingY : emPx * 0.72f;
                    float yBot = emPx * std::min(3.0f, std::max(0.5f, e->getF("lineSpacing", 1.5f)));
                    const std::string& va = e->getS("verticalAlignment", std::string());
                    float baseFromTop = (va == "top")    ? (yTopCap + yBot) * 0.5f
                                      : (va == "bottom") ? h - (yBot - yTopCap) * 0.5f
                                                         : (h + yTopCap) * 0.5f;   // center (default)
                    y += baseFromTop - emPx * 0.8f;   // rectOf already seated the box top by origin
                } else {
                    y = e->getPair("pos", 1, 0.0f) * mHeight - eoy * th;
                }
                esdeDrawPlate(e, x, y, tw, th);
                drawAligned(s, x, y, w, sc,
                            e->getS("horizontalAlignment", std::string()).c_str(), c, faceOf(e));
            }

        } else if (t == "helpsystem") {
            esdeDrawHelp(e, gamelist, chosenPrimary, view);

        } else if (t == "systemstatus") {
            esdeDrawSystemStatus(e);

        } else if (t == "textlist" || t == "carousel" || t == "grid") {
            if (e == chosenPrimary)   // ES-DE keeps only the first primary per view
                drawPrimary(e);       // in-place at its zIndex; chrome (higher zIndex) draws over it

        } else if (t == "badges") {
            // ES-DE BadgeComponent: a flexbox of small game-state icons bound to the game's
            // metadata. A slot activates per GamelistView.cpp: favorite/completed/kidgame/broken from
            // the "true" bool metadata, controller/altemulator when their string is non-empty. Each
            // active slot draws the theme's <customBadgeIcon> or the bundled ES-DE default, tinted by
            // badgeIconColor, laid out row/column with left/center/right alignment (FlexboxComponent).
            // The controller badge overlays the specific controller icon on the controller base.
            if (curRom.empty()) continue;
            const ScrapeEntry* meta = esdeMetaFor(curRom);
            // Declared slot order ("all" expands to every slot in ES-DE's canonical order).
            static const char* kAllSlots[] = {"collection", "folder", "favorite", "completed",
                                              "kidgame", "broken", "controller", "altemulator",
                                              "manual"};
            std::vector<std::string> slots;
            {
                std::string slotsStr = e->getS("slots", std::string("all"));
                std::string cur;
                auto flush = [&]() {
                    size_t a = cur.find_first_not_of(" \t"), b = cur.find_last_not_of(" \t");
                    if (a != std::string::npos) { std::string s = cur.substr(a, b - a + 1);
                        for (auto& c : s) c = (char)tolower((unsigned char)c); slots.push_back(s); }
                    cur.clear();
                };
                for (char c : slotsStr) { if (c == ',' || isspace((unsigned char)c)) flush(); else cur += c; }
                flush();
                if (std::find(slots.begin(), slots.end(), std::string("all")) != slots.end()) {
                    slots.erase(std::remove(slots.begin(), slots.end(), std::string("all")), slots.end());
                    for (const char* s : kAllSlots)
                        if (std::find(slots.begin(), slots.end(), std::string(s)) == slots.end())
                            slots.push_back(s);
                }
            }
            // Active slots (metadata condition holds), preserving the declared order.
            struct ActiveBadge { std::string slot, controller; };
            std::vector<ActiveBadge> active;
            for (auto& slot : slots) {
                bool on = false; std::string ctrl;
                if (slot == "favorite")         on = esdeIsFavorite(curRom, meta);
                else if (slot == "completed")   on = meta && meta->completed;
                else if (slot == "kidgame")     on = meta && meta->kidgame;
                else if (slot == "broken")      on = meta && meta->broken;
                else if (slot == "altemulator") on = meta && !meta->altemulator.empty();
                else if (slot == "manual")      on = !esdeGameMediaPath(curRom, "manual").empty();
                else if (slot == "controller") { if (meta && !meta->controller.empty()) { on = true; ctrl = meta->controller; } }
                // folder / collection: nano's ES-DE gamelist has no folder entries or collection
                // editing, so those slots never activate (matches an empty-metadata game).
                if (on) active.push_back({slot, ctrl});
            }
            if (active.empty()) continue;
            float x, y, w, h; rectOf(e, x, y, w, h);
            if (w < 1 || h < 1) continue;
            int perLine = (int)e->getU("itemsPerLine", 4); perLine = perLine < 1 ? 1 : (perLine > 10 ? 10 : perLine);
            int nLines  = (int)e->getU("lines", 3);        nLines  = nLines  < 1 ? 1 : (nLines  > 10 ? 10 : nLines);
            std::string dir = e->getS("direction", std::string("row"));
            std::string align = e->getS("horizontalAlignment", std::string("left"));
            // itemMargin honours ES-DE's -1 sentinel (mirror the other axis, scaled by width/height).
            float imX = e->getPair("itemMargin", 0, 0.01f), imY = e->getPair("itemMargin", 1, 0.01f);
            float mx = (imX == -1.0f) ? roundf(imY * mHeight) : roundf(imX * mWidth);
            float my = (imY == -1.0f) ? roundf(imX * mWidth)  : roundf(imY * mHeight);
            mx = std::max(0.0f, std::min(mx, w * 0.5f)); my = std::max(0.0f, std::min(my, h * 0.5f));
            // Grid dims; if the declared grid cannot hold all active badges, widen the primary axis.
            float gx = (dir == "row") ? (float)perLine : (float)nLines;
            float gy = (dir == "row") ? (float)nLines  : (float)perLine;
            if (gx * gy < (float)active.size()) { if (dir == "row") gx = (float)active.size(); else gy = (float)active.size(); }
            // Square item size: (size + margin - grid*margin)/grid, constrained to the badge's square
            // aspect (min axis), matching FlexboxComponent maxItemSize.
            float cw = (w + mx - gx * mx) / gx, ch = (h + my - gy * my) / gy;
            float bs = roundf(std::min(cw, ch)); if (bs < 1.0f) continue;
            float pitchX = bs + mx, pitchY = bs + my;
            float bc[4] = {1, 1, 1, 1}; e->getColor("badgeIconColor", bc);
            bc[3] *= e->getF("opacity", 1.0f);
            // The controller glyph overlaid on the controller badge has its OWN tint and scale in
            // ES-DE (BadgeComponent controllerIconColor + FlexboxItem::overlaySize), independent of the
            // base plate: controllerIconColor defaults to white (not badgeIconColor), and the overlay
            // scale defaults to 0.5 of the base badge width (FlexboxComponent.h overlaySize{0.5f}), not
            // full size. A theme that recolours the plate via badgeIconColor must leave the glyph white.
            float cc[4] = {1, 1, 1, 1}; e->getColor("controllerIconColor", cc);
            cc[3] *= e->getF("opacity", 1.0f);
            float ctrlSize = e->getF("controllerSize", 0.5f);   // controller-overlay scale (carbon 0.8)
            int rows = dir == "row" ? (((int)active.size() + perLine - 1) / perLine) : nLines;
            (void)rows;
            for (size_t i = 0; i < active.size(); i++) {
                int col, row;
                // itemsPerLine (perLine) is the item count along the fill axis, `lines` (nLines) the
                // number of lines. In row mode a line is a row (fill across); in column mode a line is
                // a COLUMN (fill DOWN), so items stack vertically perLine-per-column, not horizontally.
                // nano used nLines here, which for a lines=1 column laid every badge in one row (ES-DE
                // FlexboxComponent column mode fills y-inner: row = i % itemsPerLine, col = i / it).
                if (dir == "row") { col = (int)i % perLine; row = (int)i / perLine; }
                else              { row = (int)i % perLine; col = (int)i / perLine; }
                float bx = x + col * pitchX, by = y + row * pitchY;
                if (dir == "row") {
                    // ES-DE FlexboxComponent applies TWO shifts for center/right alignment (left needs
                    // neither). (1) A BASE offset on EVERY item that repositions the whole grid inside
                    // the element box: the gx columns occupy (bs+mx)*gx - mx, so the horizontal slack is
                    // w - that = w - pitchX*gx + mx. Right shifts by the full slack, center by half. The
                    // square-aspect item size (bs, height-driven for a wide-short badges box) usually
                    // leaves the grid far narrower than w, so without this a center/right cluster sat at
                    // the element's left edge. (2) A per-(last)-row offset by the empty columns, so a
                    // partial row is itself right/center-aligned within the grid (ES-DE's last-row /
                    // non-full-row comp). Both are additive, mirroring FlexboxComponent.cpp.
                    float base = (float)w - pitchX * gx + mx;
                    if (align == "right")       bx += roundf(base);
                    else if (align == "center") bx += roundf(base * 0.5f);
                    int itemsThisRow = std::min(perLine, (int)active.size() - row * perLine);
                    float empties = (float)((int)gx - itemsThisRow);
                    if (align == "right")       bx += empties * pitchX;
                    else if (align == "center") bx += empties * pitchX * 0.5f;
                }
                // Base icon: the theme's customBadgeIcon or the bundled ES-DE default.
                std::string iconPath = e->getPath(("customBadgeIcon:" + active[i].slot).c_str());
                if (iconPath.empty())
                    iconPath = esdeAssetPath("badges", "badge_" + active[i].slot + ".svg");
                EsdeSvg a = esdeArtTex(iconPath, (int)bs, (int)bs);
                if (a.tex) drawIconTex(a.tex, bx + (bs - a.w) * 0.5f, by + (bs - a.h) * 0.5f,
                                       (float)a.w, (float)a.h, bc[0], bc[1], bc[2], bc[3]);
                // Controller overlay: the specific controller icon, scaled by controllerSize, centred.
                if (active[i].slot == "controller" && !active[i].controller.empty()) {
                    // The gamelist's text: a name, not a path to some other picture.
                    const bool named = active[i].controller.find('/') == std::string::npos;
                    std::string cp = esdeAssetPath("controllers", active[i].controller + ".svg");
                    if (!named || access(cp.c_str(), R_OK) != 0)
                        cp = esdeAssetPath("controllers", "unknown.svg");
                    int os = (int)roundf(bs * ctrlSize); if (os < 1) os = 1;
                    EsdeSvg ov = esdeArtTex(cp, os, os);
                    if (ov.tex) drawIconTex(ov.tex, bx + (bs - ov.w) * 0.5f, by + (bs - ov.h) * 0.5f,
                                            (float)ov.w, (float)ov.h, cc[0], cc[1], cc[2], cc[3]);
                }
            }
        }
        // gamelistinfo / animation: follow-ups (see docs/THEME_ENGINE.md support matrix).
    }

    // ES-DE's SystemView and GamelistView ALWAYS add a default clock and a default systemstatus
    // when the theme declares none (SystemView.cpp:779, GamelistView.cpp:381). The default status
    // cluster (top-right Bluetooth / Wi-Fi / battery icon + battery %) is gated only by hardware
    // presence and the SystemStatus* settings, all of which default ON, so a theme like SimpleMenu
    // that omits <systemstatus> still shows the status bar on real ES-DE. The default clock is gated
    // by DisplayClock (esdeShowClock here). Synthesize the upstream
    // default element and route it through the same draw path so every theme matches the control.
    bool viewHasStatus = false, viewHasClock = false;
    for (const nanoesde::Element* e : view->drawOrder) {
        if (e->type == "systemstatus") viewHasStatus = true;
        else if (e->type == "clock")   viewHasClock = true;
    }
    auto esdeDefPair = [](nanoesde::Element& el, const char* k, float a, float b) {
        nanoesde::Prop p; p.type = nanoesde::PT_NORMALIZED_PAIR; p.v[0] = a; p.v[1] = b; el.props[k] = p;
    };
    auto esdeDefF = [](nanoesde::Element& el, const char* k, float a) {
        nanoesde::Prop p; p.type = nanoesde::PT_FLOAT; p.f = a; el.props[k] = p;
    };
    if (!viewHasStatus) {
        // SystemStatusComponent defaults (SystemStatusComponent.cpp:164-192): pos {0.982,0.016},
        // origin {1,0}, height round(0.035*screenHeight in landscape), textRelativeScale 0.9, white.
        nanoesde::Element def; def.type = "systemstatus"; def.name = "systemstatus_default";
        esdeDefPair(def, "pos", 0.982f, 0.016f);
        esdeDefPair(def, "origin", 1.0f, 0.0f);
        esdeDefF(def, "height", 0.035f);
        esdeDefF(def, "textRelativeScale", 0.9f);
        esdeDrawSystemStatus(&def);
    }
    if (!viewHasClock && esdeShowClock) {
        // DateTimeComponent clock defaults (DateTimeComponent.cpp:191-204): pos {0.018,0.016},
        // origin {0,0}, FONT_SIZE_SMALL (0.035*min(W,H)), white, format "%H:%M".
        nanoesde::Element def; def.type = "clock"; def.name = "clock_default";
        esdeDefPair(def, "pos", 0.018f, 0.016f);
        esdeDefF(def, "fontSize", 0.035f);
        esdeDrawClock(&def);
    }
    mTextOutlineMode = esdePrevOutline;
}

// Rounded ES-DE plate behind a content box [cx,cy,cw,ch] (the tight text/icon box the caller lays
// out). Matches the plate math shared by HelpComponent / DateTimeComponent / SystemStatusComponent:
// backgroundHorizontalPadding / backgroundVerticalPadding are NORMALIZED_PAIRs of (near, far) sides -
// the box is translated top-left by the near pad and grown by (near + far), horizontal pads scaled by
// screen width and vertical by screen height, each clamped to [0,1]; backgroundCornerRadius clamps to
// [0,0.5] of the width. ES-DE has no height-proportional padding, so the plate hugs the text when the
// theme sets no padding. No-op when backgroundColor is absent/transparent.
void NanoMenu::esdeDrawPlate(const nanoesde::Element* e, float cx, float cy, float cw, float ch) {
    float bg[4];
    if (!e->getColor("backgroundColor", bg)) return;
    bg[3] *= e->getF("opacity", 1.0f);
    if (bg[3] <= 0.0f) return;
    auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    float hNear = clamp01(e->getPair("backgroundHorizontalPadding", 0, 0.0f)) * mWidth;
    float hFar  = clamp01(e->getPair("backgroundHorizontalPadding", 1, 0.0f)) * mWidth;
    float vNear = clamp01(e->getPair("backgroundVerticalPadding", 0, 0.0f)) * mHeight;
    float vFar  = clamp01(e->getPair("backgroundVerticalPadding", 1, 0.0f)) * mHeight;
    float rv = e->getF("backgroundCornerRadius", 0.0f);
    rv = rv < 0.0f ? 0.0f : (rv > 0.5f ? 0.5f : rv);
    drawRoundedRect(cx - hNear, cy - vNear, cw + hNear + hFar, ch + vNear + vFar,
                    rv * mWidth, bg[0], bg[1], bg[2], bg[3]);
}

// The face button a help prompt id is drawn as. ES-DE's x and y prompts name Xbox letters, but Nano's
// menus read the face buttons by their print on every pad (NanoAbxy.h), and its ES-DE home gives
// VIEW MEDIA (ES-DE's x) to the button printed Y (BTN_WEST) and FAVORITES (ES-DE's y) to the one
// printed X (BTN_NORTH). So x is drawn as Y and y as X: the letters on the buttons that do them, on
// the Cube's pad (Y left, X top, where ES-DE has them) and on an Xbox-layout pad (Y top, X left).
static std::string esdeHelpPrintedId(const std::string& id) {
    if (id == "x") return "y";
    if (id == "y") return "x";
    return id;
}

// Map a help prompt id to the ES-DE customButtonIcon "button" key for the active (XBOX) controller
// set, so a theme's <customButtonIcon button="..."> can override the built-in glyph (Analogue OS
// Menu ships its own minimalist help icons). Empty if the id has no override key. x and y take the
// key of the button printed with the letter they are drawn as (esdeHelpPrintedId).
static std::string esdeHelpCustomKey(const std::string& prompt) {
    const std::string id = esdeHelpPrintedId(prompt);
    static const std::map<std::string, std::string> m = {
        {"a", "button_a_XBOX"}, {"b", "button_b_XBOX"}, {"x", "button_x_XBOX"},
        {"y", "button_y_XBOX"}, {"start", "button_start_XBOX"}, {"back", "button_back_XBOX"},
        {"left/right", "dpad_leftright"}, {"up/down", "dpad_updown"},
        {"up/down/left/right", "dpad_all"}, {"lr", "button_lr"}, {"ltrt", "button_ltrt"},
        {"l", "button_l"}, {"r", "button_r"}, {"lt", "button_lt"}, {"rt", "button_rt"},
        {"thumbstickclick", "thumbstick_click"},
    };
    auto it = m.find(id);
    return it == m.end() ? std::string() : it->second;
}

// Absolute path to the ES-DE built-in help button graphic for a prompt id (XBOX/generic set,
// bundled under nano's shared ES-DE assets), x and y drawn as their printed buttons
// (esdeHelpPrintedId). Empty if the id has no icon.
std::string NanoMenu::esdeHelpIconPath(const std::string& prompt) {
    const std::string id = esdeHelpPrintedId(prompt);
    static const std::map<std::string, std::string> m = {
        {"a", "button_a_XBOX.svg"}, {"b", "button_b_XBOX.svg"},
        {"x", "button_x_XBOX.svg"}, {"y", "button_y_XBOX.svg"},
        {"start", "button_start_XBOX.svg"}, {"back", "button_back_XBOX.svg"},
        {"left/right", "dpad_leftright.svg"}, {"up/down", "dpad_updown.svg"},
        {"up", "dpad_up.svg"}, {"down", "dpad_down.svg"},
        {"up/down/left/right", "dpad_all.svg"}, {"lr", "button_lr.svg"},
        {"ltrt", "button_ltrt.svg"}, {"l", "button_l.svg"}, {"r", "button_r.svg"},
        {"lt", "button_lt.svg"}, {"rt", "button_rt.svg"}, {"thumbstickclick", "thumbstick.svg"},
    };
    auto it = m.find(id);
    if (it == m.end()) return std::string();
    return esdeAssetPath("help", it->second);
}

// Whether a helpsystem element belongs to this view: by its name (help-system-view, help-gamelist-view;
// a "system,gamelist" view carries both into each).
static bool esdeHelpInView(const nanoesde::Element* e, bool gamelist) {
    const bool forGamelist = e->name.find("gamelist") != std::string::npos;
    const bool forSystem = e->name.find("system") != std::string::npos;
    return gamelist ? (forGamelist || !forSystem) : (forSystem || !forGamelist);
}

// The view's full ES-DE prompt set (icon id, label), matching SystemView/GamelistView::
// getHelpPrompts + ViewController's global start=menu, under the reference device settings
// ("lr" pages here where ES-DE has its QuickSystemSelect; FavoritesAddButton on -> y/Favorites,
// RandomEntryButton=games -> gamelist thumbstickclick/random, ScreensaverControls off). A
// theme's <entries> list then selects which of these actually show (ABN trims the gamelist
// bar to back,start,a = OPTIONS MENU SELECT); "all"/absent keeps every prompt.
void NanoMenu::esdeViewPrompts(bool gamelist, const nanoesde::Element* primary, nanohelprow::Prompts& prompts) {
    const bool kiosk = kioskMode();   // Start opens Applications; Select does nothing in a game list
    if (gamelist) {
        // The buttons that change platform are the directions the list does not use itself (esdeNav):
        // left/right over a vertical carousel or a textlist, up/down over a horizontal carousel. A grid
        // uses all four and has no such prompt: Back leads to the platforms, and on the panel beside a
        // monitor up/down change platform only past the first and last row. The shoulders page (esdePage),
        // where ES-DE's own prompt is its QuickSystemSelect.
        std::string sysIcon = "left/right";
        if (primary) {
            if (primary->type == "grid") sysIcon.clear();
            else if (primary->type == "carousel") {
                std::string ct = primary->getS("type", std::string("horizontal"));
                if (ct != "vertical" && ct != "verticalWheel") sysIcon = "up/down";
            }
        }
        if (!sysIcon.empty()) prompts.push_back({sysIcon, "system"});
        prompts.push_back({"lr", "page"});
        prompts.push_back({"a", "select"});
        prompts.push_back({"b", "back"});
        prompts.push_back({"x", "view media"});
        if (!kiosk) prompts.push_back({"back", "options"});  // Game Options, as ES-DE's gamelist options menu
        prompts.push_back({"thumbstickclick", "random"});
        prompts.push_back({"y", "Favorites"});
        prompts.push_back({"start", kiosk ? "applications" : "menu"});
    } else {
        // The "choose" icon tracks the system view's primary: a vertical carousel or a textlist
        // navigates up/down, a horizontal carousel left/right, a grid all four directions.
        std::string chooseIcon = "left/right";
        if (primary) {
            if (primary->type == "grid") chooseIcon = "up/down/left/right";
            else if (primary->type == "textlist") chooseIcon = "up/down";
            else if (primary->type == "carousel") {
                std::string ct = primary->getS("type", std::string("horizontal"));
                if (ct == "vertical" || ct == "verticalWheel") chooseIcon = "up/down";
            }
        }
        prompts.push_back({chooseIcon, "choose"});
        prompts.push_back({"a", "select"});
        // ES-DE's "X SCREENSAVER" prompt is left out: nano has no ES-DE screensaver.
        prompts.push_back({"back", "search"});
        prompts.push_back({"start", kiosk ? "applications" : "menu"});
    }
}

// The rows of prompts of these helpsystem elements (one view's, or the options menu's one): what each
// shows and how it looks, then the places and sizes that fit them all (NanoHelpRow.h). view: whose clock
// and status icons a row must not run into; null for the options menu, which covers them.
void NanoMenu::esdeHelpLayout(const std::vector<const nanoesde::Element*>& elems, bool gamelist,
                              const nanoesde::Element* primary, const nanoesde::View* view, bool menu) {
    const float W = (float)mWidth, H = (float)mHeight;
    const float fontDim = std::min(W, H);   // font scales by the shorter dim (ES-DE)
    mEsdeHelpBars.assign(elems.size(), EsdeHelpBar());
    mEsdeHelpRows.assign(elems.size(), nanohelprow::Row());

    std::vector<nanohelprow::Prompts> prompts(elems.size());
    std::vector<bool> seen(elems.size(), false);
    nanohelprow::Prompts all;
    if (!menu) esdeViewPrompts(gamelist, primary, all);
    for (size_t i = 0; i < elems.size(); i++) {
        const nanoesde::Element* e = elems[i];
        EsdeHelpBar& b = mEsdeHelpBars[i];
        nanohelprow::Row& r = mEsdeHelpRows[i];
        b.e = e;
        const float fs = e->getF("fontSize", 0.035f);
        const float ers = std::min(3.0f, std::max(0.2f, e->getF("entryRelativeScale", 1.0f)));
        // ES-DE loads the help font at fontSize*entryRelativeScale (the label is entryRelativeScale
        // times the entry/icon height), so with ABN's 0.7 the prompt text is 30% smaller than the
        // icons. nano previously drew the label at the full fontSize, making the bar oversized.
        b.glyphH = fs * ers * fontDim;
        b.sc = b.glyphH / (float)FONT_CHAR_H;
        b.face = esdeFontFace(e->getPath("fontPath"));   // help labels in the theme font
        // ES-DE sizes each help icon to mLetterHeight = the help font's letter (cap) height * 1.25
        // (HelpComponent.cpp:187/643,665), NOT the raw font pixel size, so the icon tracks the cap height
        // of the actual help typeface rather than its full em. Measure the 'S' cap height of the help face
        // at the unscaled help font size and match it; fall back to the em box if the glyph is unavailable.
        b.iconBox = fs * fontDim;                        // icon/entry height at the unscaled size
        {
            int hpx = (int)lroundf(fs * fontDim); if (hpx < 6) hpx = 6;
            const GlyphInfo* capS = ensureGlyph('S', hpx, b.face);
            if (capS && capS->bmpH > 0) b.iconBox = (float)capS->bmpH * 1.25f;
        }
        if (!e->getColor("iconColor", b.iconC)) { b.iconC[0] = b.iconC[1] = b.iconC[2] = 0.47f; b.iconC[3] = 1; }
        if (!e->getColor("textColor", b.textC)) { b.textC[0] = b.textC[1] = b.textC[2] = 0.47f; b.textC[3] = 1; }
        // Thimsy (owner, 2027-01-02): the button prompts invert against a bright Background
        // Colour, as the clock and the status icons already do; alpha is the theme's. This
        // layout serves the platform view, the gamelist and the menu's help bar alike. The
        // platform/gamelist element has no plate, so the ink is minimaInk(); an element
        // with a mostly opaque plate (the menu-scope one, 222222) keeps ink that reads on
        // the plate instead of on the page behind it.
        if (mEsdeDocKey.set == nanoesdeplatforms::kTilesSet) {
            float plate[4];
            const float ink = (e->getColor("backgroundColor", plate) && plate[3] > 0.5f)
                ? (nanoesdeplatforms::darkTextOn(plate[0], plate[1], plate[2]) ? 0.0f : 1.0f)
                : minimaInk();
            b.iconC[0] = b.iconC[1] = b.iconC[2] = ink;
            b.textC[0] = b.textC[1] = b.textC[2] = ink;
        }
        const float op = e->getF("opacity", 1.0f); b.iconC[3] *= op; b.textC[3] *= op;

        r.entrySp = e->getF("entrySpacing", 0.00833f) * W;
        r.iconSp = e->getF("iconTextSpacing", 0.00416f) * W;
        // ES-DE's default help position (HelpComponent.cpp:23-27) is the bottom-LEFT corner,
        // (0.012, 0.9515) landscape / (0.012, 0.975) portrait, origin (0,0) - a left-aligned bar. nano
        // defaulted pos.x to 0.5, centring/right-shifting the bar for every theme that omits the help
        // <pos> (carbon and most others), so their gamelist help ran off the right edge instead of
        // sitting left-aligned like the control. Match the upstream default; a theme that sets its own
        // pos/origin (ABN anchors bottom-right) still overrides it.
        r.anchor = e->getPair("pos", 0, 0.012f) * W;
        r.origin = e->getPair("origin", 0, 0.0f);
        r.height = b.iconBox > b.glyphH ? b.iconBox : b.glyphH;
        b.posY = e->getPair("pos", 1, (H > W) ? 0.975f : 0.9515f) * H;
        b.originY = e->getPair("origin", 1, 0.0f);
        r.top = b.posY - b.originY * r.height;
        r.minScale = nanohelprow::minScale(b.glyphH, fontDim);
        float bg[4];
        r.plate = e->getColor("backgroundColor", bg) && bg[3] * op > 0.0f;
        auto padOf = [&](const char* key, int k, float dim) {   // as esdeDrawPlate
            return std::min(1.0f, std::max(0.0f, e->getPair(key, k, 0.0f))) * dim;
        };
        r.padL = padOf("backgroundHorizontalPadding", 0, W);
        r.padR = padOf("backgroundHorizontalPadding", 1, W);
        r.padT = padOf("backgroundVerticalPadding", 0, H);
        r.padB = padOf("backgroundVerticalPadding", 1, H);
        // A theme hides its help by making it transparent or putting it past an edge.
        seen[i] = (b.iconC[3] > 0.0f || b.textC[3] > 0.0f) && r.top < H && r.top + r.height > 0.0f
                  && !(r.anchor >= W && r.origin <= 0.0f) && !(r.anchor <= 0.0f && r.origin >= 1.0f);
        // The menu's own prompts are never theme-filtered (they belong to the menu GUI, not the view), and
        // keep the ES-DE order esdeMenuBuildHelpPrompts emits: ES-DE's DEFAULT HelpComponent renders
        // getHelpPrompts strictly in vector order.
        if (menu) esdeMenuBuildHelpPrompts(prompts[i]);
        else prompts[i] = nanohelprow::themePrompts(e->getS("entries", std::string()), all);
    }
    // A row drawn twice for a glow or a shadow is one row (nanohelprow::echoes).
    const std::vector<int> echo = nanohelprow::echoes(mEsdeHelpRows, prompts, seen, fontDim * 0.01f);
    for (size_t i = 0; i < elems.size(); i++) if (echo[i] >= 0) seen[i] = false;
    // Nano's own buttons always show, whatever the theme's entries lists: X and Y in a game list, and
    // Select (search) in the system view. In one element only, where the theme has more than one.
    if (!menu)
        nanohelprow::addOwn(prompts, seen, gamelist
            ? nanohelprow::Prompts{{"x", "view media"}, {"y", "Favorites"}}
            : nanohelprow::Prompts{{"back", "search"}});

    for (size_t i = 0; i < elems.size(); i++) {
        if (!seen[i]) continue;
        const nanoesde::Element* e = elems[i];
        EsdeHelpBar& b = mEsdeHelpBars[i];
        nanohelprow::Row& r = mEsdeHelpRows[i];
        const std::string lc = e->getS("letterCase", std::string("uppercase"));
        const std::vector<int> worth = nanohelprow::worth(prompts[i]);
        b.entries.reserve(prompts[i].size());
        for (size_t k = 0; k < prompts[i].size(); k++) {
            const nanohelprow::Prompt& p = prompts[i][k];
            EsdeHelpBar::Entry en;
            en.id = p.first;
            // A theme's <customButtonIcon> overrides the built-in glyph for this button (Analogue OS
            // Menu replaces the whole set with its own icons); fall back to the built-in otherwise.
            std::string path;
            std::string ckey = esdeHelpCustomKey(en.id);
            if (!ckey.empty()) path = e->getPath(("customButtonIcon:" + ckey).c_str());
            if (path.empty()) path = esdeHelpIconPath(en.id);
            if (!path.empty()) {
                EsdeSvg a = esdeArtTex(path, (int)b.iconBox, (int)b.iconBox);
                en.tex = a.tex; en.iw = (float)a.w; en.ih = (float)a.h;
            }
            en.label = trDyn(p.second.c_str());
            esdeLetterCase(en.label, lc);
            nanohelprow::Row::Item it;
            it.icon = en.tex ? en.iw : 0.0f;
            it.label = measureText(en.label.c_str(), b.sc, b.face);
            it.worth = worth[k];
            r.items.push_back(it);
            b.entries.push_back(en);
        }
    }

    // The clock and the status icons, when they stand on a row's line (hardly any theme): only then is
    // their width worked out.
    std::vector<nanohelprow::Box> boxes;
    if (view) for (const nanoesde::Element* e : view->drawOrder) {
        const bool clock = e->type == "clock";
        if ((!clock && e->type != "systemstatus") || !e->getB("visible", true)) continue;
        const std::string& scope = e->getS("scope", std::string());
        if (scope == "none" || scope == "menu" || e->getF("opacity", 1.0f) <= 0.0f) continue;
        const float h = clock ? e->getF("fontSize", 0.033f) * fontDim
                              : std::min(0.5f, std::max(0.01f, e->getF("height", 0.035f))) * fontDim
                                    * std::max(1.0f, e->getF("textRelativeScale", 0.9f));
        const float y = e->getPair("pos", 1, clock ? 0.0f : 0.016f) * H - e->getPair("origin", 1, 0.0f) * h;
        const bool onLine = std::any_of(mEsdeHelpRows.begin(), mEsdeHelpRows.end(), [&](const nanohelprow::Row& r) {
            return !r.items.empty() && y < r.top + r.height && r.top < y + h;
        });
        if (!onLine || (clock && !property_get_bool("persist.gammaos.nano.esde.clock", true))) continue;
        TouchRect at{0.0f, 0.0f, 0.0f, 0.0f};
        if (clock) esdeDrawClock(e, &at); else esdeDrawSystemStatus(e, &at);
        if (at.w <= 0.0f) continue;
        float bg[4], pad[2] = {0.0f, 0.0f};   // its plate would cover a prompt too (a band across the screen aside)
        if (e->getColor("backgroundColor", bg) && bg[3] > 0.0f)
            for (int k = 0; k < 2; k++)
                if (const float p = e->getPair("backgroundHorizontalPadding", k, 0.0f); p > 0.0f && p <= 0.05f) pad[k] = p * W;
        boxes.push_back({at.x - pad[0], at.y, at.w + pad[0] + pad[1], at.h});
    }
    nanohelprow::fit(mEsdeHelpRows, boxes, W, W * 0.01f, [this](int row, int item, float scale) {
        const EsdeHelpBar& b = mEsdeHelpBars[row];
        return measureText(b.entries[item].label.c_str(), b.sc * scale, b.face);
    });
    for (size_t i = 0; i < elems.size(); i++) {
        if (echo[i] < 0) continue;
        nanohelprow::Row& r = mEsdeHelpRows[i];
        const float dx = r.anchor - mEsdeHelpRows[echo[i]].anchor;
        const bool plate = r.plate;
        r = mEsdeHelpRows[echo[i]];
        r.x += dx; r.plate = plate;
        mEsdeHelpBars[i].entries = mEsdeHelpBars[echo[i]].entries;
        mEsdeHelpBars[i].echo = true;
    }
}

// One element's row, as esdeHelpLayout placed it: icon + label entries on the element's pos/origin with a
// rounded background plate, matching HelpComponent 1:1. zones: each prompt can be tapped where it stands.
void NanoMenu::esdeDrawHelpBar(size_t i, bool zones) {
    const EsdeHelpBar& b = mEsdeHelpBars[i];
    const nanohelprow::Row& r = mEsdeHelpRows[i];
    if (r.shown.empty()) return;
    const float k = r.scale;
    const float rowH = r.height * k, glyphH = b.glyphH * k;
    const float yTop = b.posY - b.originY * rowH;
    esdeDrawPlate(b.e, r.x, yTop, r.width, rowH);
    float cx = r.x;
    for (int idx : r.shown) {
        const EsdeHelpBar::Entry& en = b.entries[idx];
        const float ex = cx;
        if (en.tex) {
            drawIconTex(en.tex, cx, yTop + (rowH - en.ih * k) * 0.5f, en.iw * k, en.ih * k,
                        b.iconC[0], b.iconC[1], b.iconC[2], b.iconC[3]);
            cx += en.iw * k + r.iconGap;
        }
        drawText(en.label.c_str(), cx, yTop + (rowH - glyphH) * 0.5f, b.sc * k,
                 b.textC[0], b.textC[1], b.textC[2], b.textC[3], b.face);
        cx += k == 1.0f ? r.items[idx].label : measureText(en.label.c_str(), b.sc * k, b.face);
        if (zones && !b.echo) touchHelpPrompt(en.id, {ex, yTop, cx - ex, rowH});
        cx += r.entryGap;
    }
}

// A helpsystem element of the view being drawn. The first one lays out the whole view's.
void NanoMenu::esdeDrawHelp(const nanoesde::Element* e, bool gamelist, const nanoesde::Element* primary,
                            const nanoesde::View* view) {
    if (!esdeHelpInView(e, gamelist)) return;
    // When the options menu is open its help bar belongs to the top GUI and must draw OVER the
    // dimmed/blurred background (ES-DE's HelpComponent). This home element pass runs before
    // renderEsdeMenu lays that background down, so defer: cache the view-matched helpsystem
    // element here and let renderEsdeMenu draw the menu's prompts in its style (esdeDrawMenuHelp).
    if (mEsdeMenuActive || mEsdeMenuClosing) {
        if (mEsdeHelpElem && e->getF("opacity", 1.0f) <= 0.0f) return;   // not the one the theme hides
        mEsdeHelpElem = e; mEsdeHelpGamelist = gamelist; mEsdeHelpPrimary = primary;
        return;
    }
    if (mEsdeHelpBars.empty()) {
        std::vector<const nanoesde::Element*> elems;
        for (const nanoesde::Element* o : view->drawOrder) {
            if (o->type != "helpsystem" || !o->getB("visible", true) || !esdeHelpInView(o, gamelist)) continue;
            const std::string& scope = o->getS("scope", std::string());
            if (scope != "none" && scope != "menu") elems.push_back(o);
        }
        esdeHelpLayout(elems, gamelist, primary, view, /*menu=*/false);
    }
    for (size_t i = 0; i < mEsdeHelpBars.size(); i++)
        if (mEsdeHelpBars[i].e == e) esdeDrawHelpBar(i, /*zones=*/!mEsdeXsActive);
}

// The options menu's help bar, over its backdrop: the prompts of the focused row, in the style and at the
// place of the view's helpsystem element.
void NanoMenu::esdeDrawMenuHelp() {
    if (!mEsdeHelpElem) return;
    esdeHelpLayout({mEsdeHelpElem}, mEsdeHelpGamelist, mEsdeHelpPrimary, nullptr, /*menu=*/true);
    esdeDrawHelpBar(0, /*zones=*/!mEsdeXsActive && mEsdeMenuActive);
    mEsdeHelpBars.clear();
}

// The status cluster (wifi + battery), right-anchored per the element's pos/origin. Uses the
// theme's customIcon SVGs (ABN ships icon-wifi / icon-battery-*), tinted by the status color,
// with the battery percent as text and a rounded background plate.
// A <clock>: the time in the element's strftime format (DateTimeComponent), one line seated on
// its pos by its origin, on the theme's plate.
void NanoMenu::esdeDrawClock(const nanoesde::Element* e, TouchRect* measure) {
    std::string fmt = e->getS("format", std::string());
    if (fmt.empty()) fmt = "%H:%M";
    for (const char* sec : {"%S", "%T", "%r", "%X", "%c", "%s"})
        if (fmt.find(sec) != std::string::npos) mClockSecondsShown = true;   // a clock that ticks each second
    time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
    char out[64] = {0};
    if (strftime(out, sizeof(out), fmt.c_str(), &lt) == 0) out[0] = 0;
    std::string s = out;
    esdeLetterCase(s, e->getS("letterCase", std::string()));
    if (s.empty()) return;
    float c[4];
    if (!e->getColor("color", c)) { c[0] = c[1] = c[2] = c[3] = 1.0f; }
    // Thimsy (owner, 2027-01-02): clock ink follows the Background Colour, not theme white.
    if (mEsdeDocKey.set == nanoesdeplatforms::kTilesSet) c[0] = c[1] = c[2] = minimaInk();
    c[3] *= e->getF("opacity", 1.0f);
    const float sc = e->getF("fontSize", 0.033f) * (float)std::min(mWidth, mHeight) / (float)FONT_CHAR_H;
    const int face = esdeFontFace(e->getPath("fontPath"));
    float w = e->getPair("size", 0, 0.0f), h = e->getPair("size", 1, 0.0f);
    if (w <= 0.0f && h <= 0.0f) w = e->getPair("maxSize", 0, 0.0f);
    w *= mWidth;
    const float ox = e->getPair("origin", 0, 0.0f), oy = e->getPair("origin", 1, 0.0f);
    const float tw = measureText(s.c_str(), sc), th = sc * FONT_CHAR_H;
    float x = e->getPair("pos", 0, 0.0f) * mWidth - ox * w;
    if (w <= 1.0f && ox != 0.0f) x -= ox * tw;
    const float y = e->getPair("pos", 1, 0.0f) * mHeight - oy * th;
    const std::string& align = e->getS("horizontalAlignment", std::string());
    const float dw = measureText(s.c_str(), sc, face);
    float tx = x;
    if (align == "center") tx = x + (w - dw) * 0.5f;
    else if (align == "right") tx = x + (w - dw);
    if (measure) { *measure = {tx, y, dw, th}; return; }
    esdeDrawPlate(e, x, y, tw, th);
    drawText(s.c_str(), tx, y, sc, c[0], c[1], c[2], c[3], face);
}

// Over Nano's own menus (the Quick Menu, Game Options...) in the ES-DE theme: the current view's
// clock and status icons where the home shows them, so the two match. Elements scoped to the view
// only stay off, those scoped to menus come on, as ES-DE does over its menus; a view without them
// gets ES-DE's defaults, as in renderEsde.
void NanoMenu::esdeDrawStatusBar() {
    const nanoesde::View* view = mEsdeDoc.valid() ? mEsdeDoc.view(mEsdeInGamelist ? "gamelist" : "system") : nullptr;
    const bool showClock = property_get_bool("persist.gammaos.nano.esde.clock", true);
    { time_t tt = time(nullptr); struct tm lt; localtime_r(&tt, &lt); mPs3DstNow = (lt.tm_isdst > 0); }   // as drawPs3Clock
    mEsdeDecodeBudget = std::max(mEsdeDecodeBudget, 2);   // renderEsde, which refills it, is not running
    esdeArtPump();
    const int prevOutline = mTextOutlineMode;
    mTextOutlineMode = 2;
    bool hasStatus = false, hasClock = false;
    if (view) for (const nanoesde::Element* e : view->drawOrder) {
        if (e->type != "systemstatus" && e->type != "clock") continue;
        (e->type == "clock" ? hasClock : hasStatus) = true;
        const std::string& scope = e->getS("scope", std::string());
        if (!e->getB("visible", true) || scope == "none" || scope == "view") continue;
        if (e->type == "clock") { if (showClock) esdeDrawClock(e); }
        else esdeDrawSystemStatus(e);
    }
    auto pair = [](nanoesde::Element& el, const char* k, float a, float b) {
        nanoesde::Prop p; p.type = nanoesde::PT_NORMALIZED_PAIR; p.v[0] = a; p.v[1] = b; el.props[k] = p;
    };
    auto num = [](nanoesde::Element& el, const char* k, float a) {
        nanoesde::Prop p; p.type = nanoesde::PT_FLOAT; p.f = a; el.props[k] = p;
    };
    if (!hasStatus) {
        nanoesde::Element def; def.type = "systemstatus"; def.name = "systemstatus_default";
        pair(def, "pos", 0.982f, 0.016f); pair(def, "origin", 1.0f, 0.0f);
        num(def, "height", 0.035f); num(def, "textRelativeScale", 0.9f);
        esdeDrawSystemStatus(&def);
    }
    if (!hasClock && showClock) {
        nanoesde::Element def; def.type = "clock"; def.name = "clock_default";
        pair(def, "pos", 0.018f, 0.016f); num(def, "fontSize", 0.035f);
        esdeDrawClock(&def);
    }
    mTextOutlineMode = prevOutline;
}

void NanoMenu::esdeDrawSystemStatus(const nanoesde::Element* e, TouchRect* measure) {
    // ES-DE's SystemStatusComponent default textRelativeScale is 0.9 (applyTheme), not 1.0.
    float rel = e->getF("textRelativeScale", 0.9f);
    float statusDim = (float)std::min(mWidth, mHeight);   // text + icons scale by the shorter dim
    // ES-DE sizes the status cluster to the element's height (ABN's systemStatusHeight, 0.0417
    // at the medium font size) with the text at height*textRelativeScale. The default is
    // round(0.035*scale) (nano used 0.03, undersizing it) and the theme height is clamped to
    // [0.01, 0.5] of the scale dimension (SystemStatusComponent.cpp:183/192); honor both.
    float hgt = std::min(0.5f, std::max(0.01f, e->getF("height", 0.035f)));
    float iconBox = statusDim * hgt;
    float glyphH = statusDim * hgt * (rel > 0.0f ? rel : 1.0f);
    float sc = glyphH / (float)FONT_CHAR_H;
    int statusFace = e ? esdeFontFace(e->getPath("fontPath")) : -1;   // status text in the theme font
    // ES-DE spaces the status entries (icons + battery %) by entrySpacing, a fraction of screen WIDTH
    // (default 0.005, clamped 0..0.04; SystemStatusComponent.cpp:37/304), NOT a fraction of the glyph
    // height. nano's glyphH*0.35 gap ran wider than the control; use the upstream width-relative spacing.
    float gap = std::min(0.04f, std::max(0.0f, e->getF("entrySpacing", 0.005f))) * mWidth;

    float col[4]; if (!e->getColor("color", col)) { col[0]=col[1]=col[2]=1; col[3]=1; }
    // Thimsy (owner, 2027-01-02): status icons/text ink follows the Background Colour.
    if (mEsdeDocKey.set == nanoesdeplatforms::kTilesSet) col[0] = col[1] = col[2] = minimaInk();
    col[3] *= e->getF("opacity", 1.0f);

    // Icon source: the theme's customIcon if it sets one, else ES-DE's built-in default status
    // SVG (bundled with nano at .../nano_xmb/systemstatus/, /data override first), so a theme that
    // defines a systemstatus element but no customIcons (Canvas, Aura) shows the same bluetooth /
    // wifi / battery glyphs ES-DE draws instead of a bare percentage. `defName` is the ES-DE
    // resource basename (bluetooth, wifi, battery_charging/low/medium/high/full).
    auto iconFor = [&](const char* customKey, const char* defName) -> std::string {
        std::string c = e->getPath((std::string("customIcon:") + customKey).c_str());
        if (!c.empty()) return c;
        std::string dev = std::string("/data/system/nano_xmb/systemstatus/") + defName + ".svg";
        if (access(dev.c_str(), R_OK) == 0) return dev;
        return std::string("/system/etc/nano_xmb/systemstatus/") + defName + ".svg";
    };

    // Assemble items left-to-right in ES-DE's order: bluetooth, wifi, battery icon, battery percent.
    struct Item { GLuint tex; float w, h; std::string text; float tw; float after; };
    std::vector<Item> items;
    float total = 0.0f;
    // A scrape running in the background: its count, ahead of the icons.
    if (const std::string scrape = scrapeStatusLabel(); !scrape.empty()) {
        Item it{}; it.text = scrape;
        it.tw = measureText(scrape.c_str(), sc, statusFace);
        it.after = gap * 2.0f;
        items.push_back(it); total += it.tw + it.after;
    }
    auto addIcon = [&](const std::string& path) {
        if (path.empty()) return;
        EsdeSvg a = esdeArtTex(path, (int)iconBox, (int)iconBox);
        if (!a.tex) return;
        Item it{}; it.tex = a.tex; it.w = (float)a.w; it.h = (float)a.h;
        items.push_back(it); total += it.w + gap;
    };
    // Radio state from the event-driven net bridge (same source as mWifiRadioOn), current in every
    // view - unlike mNdsBtOn, which only the DSi status path refreshes via pollNdsStatus().
    if (mBtLevel >= kBtLevel_On) addIcon(iconFor("icon_bluetooth", "bluetooth"));
    if (mWifiRadioOn)            addIcon(iconFor("icon_wifi", "wifi"));
    {
        // ES-DE SystemStatusComponent capacity buckets: <=25 low, <=60 medium, <=90 high,
        // >90 full (charging overrides all).
        const char* bat = mBatteryCharging ? "battery_charging"
                        : mBatteryPercent > 90 ? "battery_full"
                        : mBatteryPercent > 60 ? "battery_high"
                        : mBatteryPercent > 25 ? "battery_medium" : "battery_low";
        addIcon(iconFor((std::string("icon_") + bat).c_str(), bat));
    }
    if (mBatteryPercent >= 0) {
        // ES-DE sizes the battery-percentage cell to "100%" (the widest it will ever show) and draws
        // the actual value LEFT-aligned inside it (SystemStatusComponent.cpp:129-137, ALIGN_LEFT), so a
        // shorter reading like "26%" leaves a trailing gap before the right anchor. nano measured the
        // live text and filled to the anchor, seating the whole cluster ~1 digit too far right. Reserve
        // the "100%" advance and left-align the live text to match.
        Item it{}; it.tex = 0; it.text = std::to_string(mBatteryPercent) + "%";
        it.tw = measureText("100%", sc, statusFace);
        items.push_back(it); total += it.tw;
    }
    if (items.empty()) return;
    // ES-DE applies entrySpacing only BETWEEN entries (SystemStatusComponent.cpp:117 skips the
    // last entry), so the final entry must not add a trailing gap. The battery-percent text is
    // always last when present and already adds none; the only case that over-counts is a
    // trailing icon (no battery reading), where the extra gap would shift the right-anchored
    // cluster left by one entrySpacing. Drop that trailing gap to match the control's anchor.
    if (items.back().tex) total -= gap;

    float rowH = iconBox > glyphH ? iconBox : glyphH;
    // ES-DE's SystemStatusComponent default origin is {1.0, 0.0} (right-anchored, TOP-anchored;
    // SystemStatusComponent.cpp:166). A 0.5 y-origin centred the cluster on the near-top pos.y and
    // clipped the icons off the top of the screen.
    // ES-DE's default position is {0.982, 0.016} of the screen (SystemStatusComponent.cpp:164);
    // nano used {0.96, 0.06}, seating the cluster too far in and too low for a theme that omits pos.
    float ox = e->getPair("origin", 0, 1.0f), oy = e->getPair("origin", 1, 0.0f);
    float x0 = e->getPair("pos", 0, 0.982f) * mWidth - ox * total;
    float yTop = e->getPair("pos", 1, 0.016f) * mHeight - oy * rowH;
    if (measure) { *measure = {x0, yTop, total, rowH}; return; }

    esdeDrawPlate(e, x0, yTop, total, rowH);

    float cx = x0;
    for (auto& it : items) {
        if (it.tex) {
            drawIconTex(it.tex, cx, yTop + (rowH - it.h) * 0.5f, it.w, it.h,
                        col[0], col[1], col[2], col[3]);
            cx += it.w + gap;
        } else {
            drawText(it.text.c_str(), cx, yTop + (rowH - glyphH) * 0.5f, sc,
                     col[0], col[1], col[2], col[3], statusFace);
            cx += it.tw + it.after;
        }
    }
}

// The bottom panel (dual-screen devices): MVP paints a plain backdrop so it is not the
// XMB wave. A themed secondary view is a follow-up.
void NanoMenu::renderEsdeSecondary() {
    // This pass starts with whatever GL state the ES-DE primary pass ended in, which can leave
    // blending off; text drawn then blended nothing, so every glyph quad filled its whole box (the
    // search keyboard, and the dual screen game list beside a monitor, showed blocks instead of
    // letters). Set the alpha blend every other secondary uses.
    setUiBlend();
    if (esdeSplit()) {   // the game list beside the monitor's system view (renderEsdeHome)
        mEsdeDualPanelPass = true;
        mEsdeForceView = 2;
        renderEsde();
        mEsdeForceView = 0;
        mEsdeDualPanelPass = false;
        return;
    }
    // Over a live app (in-game scrim) leave the dispatcher's app-dim scrim clear untouched instead of
    // repainting an opaque backdrop, so the running app shows through the bottom panel too (mirrors
    // renderMinimaSecondary). The opaque fill returns once back at the launcher (mOverlayWallpaper).
    if (mOverlayMode && !mOverlayWallpaper) return;
    drawQuad(0, 0, (float)mWidth, (float)mHeight, 0.05f, 0.06f, 0.08f, 1.0f);
}

// ---------------------------------------------------------------- navigation

// True if the loaded gamelist view's primary element is a grid (cached; -1 = unknown). Grids
// need column-aware up/down; textlists move one row.
const nanoesde::Element* NanoMenu::esdeChosenPrimary(const nanoesde::View* v) {
    const nanoesde::Element* chosen = nullptr;
    if (v) for (const auto& kv : v->elements) {
        const nanoesde::Element& el = kv.second;
        if (el.type == "textlist" || el.type == "carousel" || el.type == "grid")
            if (!chosen || el.name < chosen->name) chosen = &el;
    }
    return chosen;
}

bool NanoMenu::esdeGamelistIsGrid() {
    if (mEsdeGamelistGrid < 0) {
        // Grid nav only when the CHOSEN primary is a grid (a variant may layer a grid over the
        // base textlist; the render keeps just one, so the nav model must agree).
        const nanoesde::View* v = mEsdeDoc.valid() ? mEsdeDoc.view("gamelist") : nullptr;
        const nanoesde::Element* p = esdeChosenPrimary(v);
        mEsdeGamelistGrid = (p && p->type == "grid") ? 1 : 0;
    }
    return mEsdeGamelistGrid == 1;
}

// True when the gamelist's chosen primary is a horizontal carousel (Analogue 3D OS Menu, Analogue OS
// Menu): its games run left to right, so ES-DE scrolls it with left/right (CarouselComponent input).
bool NanoMenu::esdeGamelistIsHorizontal() {
    const nanoesde::View* v = mEsdeDoc.valid() ? mEsdeDoc.view("gamelist") : nullptr;
    const nanoesde::Element* p = esdeChosenPrimary(v);
    if (!p || p->type != "carousel") return false;
    const std::string t = p->getS("type", std::string("horizontal"));
    return t == "horizontal" || t == "horizontalWheel";
}

// The platform DIR away, on its first game, with a game list open. Applications has none and is passed over;
// the panel beside a monitor's platforms list is all that chooses there, and stops on it.
void NanoMenu::esdeStepSystem(int dir) {
    mEsdeSysSel = nanoesdeplatforms::step(mEsdeSysList, mEsdeSysSel, dir, esdeSplit());
    mEsdeGameSel = 0;
    // snap the grid to the new system instead of animating from the old cursor/scroll
    mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f; mEsdeGridAnimDur = 0.0f; mEsdeGridTransFactor = 1.0f;
}

// A button press takes over from a fling: the monitor's zones and, beside it, the panel's own list. A
// step a drag or fling takes itself (mEsdeTouchStepping) leaves its own fling alone.
void NanoMenu::esdeStopFlings() {
    if (mEsdeTouchStepping) return;
    mTouch.stopFling();
    mTouchPanel.stopFling();
}

// dx: system change (system view) / unused in gamelist; dy: row move. Kept simple and
// self-contained; launching reuses the shared launchXmbGame() path.
void NanoMenu::esdeNav(int dx, int dy) {
    esdeStopFlings();
    if (mEsdeXsActive) return;                 // ignore navigation while a view transition plays
    esdeRebuildSysList();
    if (mEsdeSysList.empty()) return;
    const int nSys = (int)mEsdeSysList.size();
    auto wrap = [](int v, int n) { return ((v % n) + n) % n; };
    if (!mEsdeInGamelist) {
        // A carousel/textlist system view scrolls by one on either axis; a system-view GRID
        // (adroit) moves a whole row on up/down and one cell on left/right. Follow the chosen
        // primary so a grid layered over a base textlist still navigates as a grid.
        const nanoesde::View* sv = mEsdeDoc.valid() ? mEsdeDoc.view("system") : nullptr;
        const nanoesde::Element* svp = esdeChosenPrimary(sv);
        bool sysGrid = svp && svp->type == "grid";
        if (sysGrid && dy != 0) {
            // A whole row, wrapping at the ends; down into a partial last row with no entry
            // in this column lands on that row's first entry (owner, 2027-01-02), where a
            // plain wrap(sel + cols) overshot it and cycled to the top.
            mEsdeSysSel = nanoesdeplatforms::gridVerticalStep(mEsdeSysSel, nSys,
                                                              mEsdeGridColumns, dy, /*wrap=*/true);
            mEsdeGameSel = 0;
            esdeSfx(0);                        // systembrowse: system grid move
        } else if (dx + dy) {
            mEsdeSysSel = wrap(mEsdeSysSel + dx + dy, nSys); mEsdeGameSel = 0;
            esdeSfx(0);                        // systembrowse: system carousel/list move
        }
    } else if (dx) {                           // gamelist L/R
        if (esdeGamelistIsGrid() || esdeGamelistIsHorizontal()) {
            // A grid needs L/R to move the cursor one item (with wrap, ES-DE List::listInput):
            // up/down only jump whole rows, so this is the only way to reach items within a row.
            // Switching systems from a grid is via BACK to the system view. A horizontal carousel
            // scrolls its games with L/R the same way (it used to flip systems instead, so its games
            // could not be reached at all); there U/D switches systems (below).
            int n = (int)esdeSys(esdeFocused()).roms.size();
            if (n > 0) { mEsdeGameSel = wrap(mEsdeGameSel + dx, n); esdeSfx(3); }  // scroll
        } else {
            // A list flips systems while staying in the gamelist (a nano convenience).
            esdeStepSystem(dx);
            esdeSfx(0);                         // systembrowse: system flip
        }
    } else if (dy && esdeGamelistIsHorizontal()) {
        // Horizontal game carousel: U/D is the free axis, so it switches systems in place, the
        // way L/R does over a vertical list.
        esdeStepSystem(dy);
        esdeSfx(0);                             // systembrowse: system flip
    } else if (dy && esdeSplit() && esdeGamelistIsGrid() && !mEsdeTouchStepping
               && mNavHeldDir != (dy < 0 ? NavDir::Up : NavDir::Down)   // a press, not its repeat
               && nanoesdepage::atEdgeRow((int)esdeSys(esdeFocused()).roms.size(), mEsdeGameSel, dy, mEsdeGridColumns)) {
        // The panel's grid beside a monitor uses all four directions and Back does not lead to the
        // platforms: Up in its first row and Down in its last one switch system. A held one stops there.
        esdeStepSystem(dy);
        esdeSfx(0);                             // systembrowse: system flip
        mNavRepeatHold = true;
    } else if (dy) {                           // gamelist: U/D scrolls games (grid = whole-row jump)
        int n = (int)esdeSys(esdeFocused()).roms.size();
        if (n > 0) {
            int prevSel = mEsdeGameSel;
            if (esdeGamelistIsGrid()) {
                // ES-DE GridComponent guards vertical moves by row membership: Up in the
                // first row and Down in the (possibly partial) last row are no-ops, so the
                // highlight never jumps sideways to a different column at an edge. That
                // no-wrap edge behaviour stays (beside a monitor it is also what hands the
                // press to the system switch above); down from the second-to-last row into
                // a partial last row with no entry in this column lands on that row's first
                // entry instead of stepping past the end (owner, 2027-01-02).
                mEsdeGameSel = nanoesdeplatforms::gridVerticalStep(mEsdeGameSel, n,
                                                                   mEsdeGridColumns, dy,
                                                                   /*wrap=*/false);
            } else {
                mEsdeGameSel = wrap(mEsdeGameSel + dy, n);
            }
            if (mEsdeGameSel != prevSel) esdeSfx(3);   // scroll: gamelist cursor moved
        }
    }
    mDisplayDirty = true;
}

bool NanoMenu::esdeSelect() {
    esdeStopFlings();                          // the list must not run on behind what this opens
    if (mEsdeXsActive) return true;            // ignore input while a view transition plays
    esdeRebuildSysList();
    if (mEsdeSysList.empty()) return true;
    if (esdeFocused() == nanoesdeplatforms::kApps) {
        esdeSfx(1);
        openApplicationsView();                // Back there returns to this entry
        return true;
    }
    if (!mEsdeInGamelist) {
        esdeBeginTransition(true);             // system -> gamelist (cut / slide / fade per the theme)
        esdeSfx(1);                            // select: system -> gamelist
        return true;
    }
    int s = -1, g = -1;
    if (esdeRowGame(mEsdeGameSel, &s, &g)) {   // from Recently Played too: as from the game's own system
        mXmbSystemIndex = s;
        mXmbGameIndex = g;
        mSearchActive = false;                 // as the XMB's launches: a stale search would launch from its results
        esdeSfx(5);                            // launch
        launchXmbGame();
    } else {
        const XmbSystem& sys = esdeSys(esdeFocused());
        ALOGW("esde: select on game %d of %zu in %s", mEsdeGameSel, sys.roms.size(), sys.name.c_str());
    }
    return true;
}

bool NanoMenu::esdeBack() {
    esdeStopFlings();
    if (mEsdeXsActive) return true;            // ignore input while a view transition plays
    if (esdeSplit()) return false;             // dual screen: the platforms list is on the monitor all the while
    if (mEsdeInGamelist) { esdeBeginTransition(false); esdeSfx(2); return true; }
    return false;   // at the platforms list: the caller goes up (handleBack)
}

// ---------------------------------------------------------------- touch

// ---- touch (NanoTouch.h): the primary registers its drag and entries as it draws them

// The home's own zones: not while a view transition plays, the ES-DE menu is up or a game is
// being launched.
bool NanoMenu::esdeHomeTouchLive() const {
    return !mEsdeXsActive && !mEsdeMenuActive && !mEsdeMenuClosing && !mWaitForRelease
           && mLaunchFadeStart == 0 && !(mOverlayMode && mOverlayLaunchPending);
}

// A drag along the primary's axis moves it one entry per pitch; in the system view, one system a
// swipe, with no flick.
void NanoMenu::esdeTouchListZone(const TouchRect& area, bool games, int axis, float pitch) {
    if (pitch < 1.0f) pitch = std::min(mWidth, mHeight) * 0.2f;   // a wheel carousel has no straight pitch
    mTouch.scroll(area, axis, pitch, [this, games, axis](int dir) { return esdeTouchStep(games, axis, dir); },
                  /*single=*/!games);
}

// A step is two pixels of the drag; TouchZones carries a flick on until move() refuses.
void NanoMenu::esdeTouchSmoothZone(const TouchRect& area, bool games, float rowPitch,
                                   std::function<bool(float)> move) {
    if (rowPitch <= 0.0f) return;
    mTouch.scroll(area, TouchZones::kUpDown, 2.0f, [this, games, rowPitch, move](int dir) {
        if (!esdeHomeTouchLive() || games != mEsdeInGamelist || mEsdeSysList.empty()) return false;
        if (!move((float)dir * 2.0f / rowPitch)) return false;
        mEsdeWantsFastFrame = true;
        mDisplayDirty = true;
        return true;
    });
}

// An entry where it was drawn, inside the primary's box (what is clipped off is not touchable).
void NanoMenu::esdeTouchEntryZone(const TouchRect& area, const TouchRect& r, bool games, int idx) {
    const TouchRect hit = (area.w > 1.0f && area.h > 1.0f) ? r.clippedTo(area) : r;
    mTouch.tap(hit, [this, games, idx]() { esdeTouchEntry(games, idx); });
}

// A tap: a system opens; a game is picked, and starts when it already was.
void NanoMenu::esdeTouchEntry(bool games, int idx) {
    if (!esdeHomeTouchLive() || games != mEsdeInGamelist) return;
    esdeRebuildSysList();
    if (mEsdeSysList.empty()) return;
    if (!games) {
        if (idx < 0 || idx >= (int)mEsdeSysList.size()) return;
        if (idx != mEsdeSysSel) { mEsdeSysSel = idx; mEsdeGameSel = 0; }
        esdeSelect();
    } else if (idx == mEsdeGameSel) {
        esdeSelect();
    } else {
        if (idx < 0 || idx >= (int)esdeSys(esdeFocused()).roms.size()) return;
        mEsdeGameSel = idx;
        esdeSfx(3);
    }
    mDisplayDirty = true;
}

// One entry of a drag or fling (dir +1 = later entries); false at the end. The systems loop; a game
// list stops at its first and last game.
bool NanoMenu::esdeTouchStep(bool games, int axis, int dir) {
    if (!esdeHomeTouchLive() || games != mEsdeInGamelist) return false;
    esdeRebuildSysList();
    if (mEsdeSysList.empty()) return false;
    const int dx = axis == TouchZones::kAcross ? dir : 0, dy = axis == TouchZones::kUpDown ? dir : 0;
    mEsdeTouchStepping = true;
    bool moved = true;
    if (!games) {
        esdeNav(dx, dy);
    } else {
        const int n = (int)esdeSys(esdeFocused()).roms.size();
        const int before = mEsdeGameSel;
        if (esdeGamelistIsGrid() && dy) esdeNav(0, dy);   // a whole row, stopping at the first and last
        else if (mEsdeGameSel + dir >= 0 && mEsdeGameSel + dir < n) esdeNav(dx, dy);
        moved = mEsdeGameSel != before;
    }
    mEsdeTouchStepping = false;
    return moved;
}

// A swipe no list took: across changes system (in a game list too), up opens the system's games,
// down does what Back does: the systems, and from there the root menu.
void NanoMenu::esdeTouchSwipe(int axis, int dir) {
    if (!esdeHomeTouchLive()) return;
    if (axis != TouchZones::kAcross && dir > 0) { handleBack(); return; }   // with no platform too
    esdeRebuildSysList();
    if (mEsdeSysList.empty()) return;
    if (axis == TouchZones::kAcross) {
        const int step = -dir;   // a swipe left brings the next system
        if (!mEsdeInGamelist) { esdeNav(step, 0); return; }
        esdeStepSystem(step);
        esdeSfx(0);
        mDisplayDirty = true;
    } else if ((!mEsdeInGamelist && !mEsdeSysGridScrolls) || esdeFocused() == nanoesdeplatforms::kApps) {
        // (A platforms grid that scrolls takes a drag up as scrolling, at its end too.)
        esdeSelect();
    }
}

// Whether a gamelist is in front: false outside one or during a view transition.
bool NanoMenu::esdeGamelistFront() {
    if (mEsdeXsActive || !mEsdeInGamelist) return false;
    esdeRebuildSysList();
    return !mEsdeSysList.empty();
}

// The gamelist's focused game, by its place in the library.
bool NanoMenu::esdeFocusedGame(int& sysIdx, int& gameIdx) {
    return esdeGamelistFront() && esdeRowGame(mEsdeGameSel, &sysIdx, &gameIdx);
}

// The gamelist's Y FAVORITES help prompt: toggle the focused game's favourite, which the gamelist's
// star, favourite badge and favourite counts read. Switching off a favourite imported from ES-DE's
// metadata is remembered in mEsdeUnfavorites.
void NanoMenu::esdeToggleFavorite() {
    esdeStopFlings();
    int s, g;
    if (!esdeFocusedGame(s, g)) return;
    esdeToggleFavoriteRom(std::string(mXmbSystems[s].roms[g]), s);   // a copy: the toggle re-sorts the list
}

// sysIdx: the system it is listed under (the first system holding it when -1).
void NanoMenu::esdeToggleFavoriteRom(const std::string& rom, int sysIdx) {
    if (esdeStoreMode()) {   // the favourites are the gamelists' own: one list
        toggleFavorite(rom);
        if (sysIdx >= 0) favoritesResort(sysIdx, rom);
        else favoritesResort(rom);
        esdeSfx(4);
        mDisplayDirty = true;
        return;
    }
    const ScrapeEntry* meta = esdeMetaFor(rom);
    const bool metaFav = meta && meta->favorite;
    auto un = std::find(mEsdeUnfavorites.begin(), mEsdeUnfavorites.end(), rom);
    if (esdeIsFavorite(rom, meta)) {
        if (isFavorite(rom)) toggleFavorite(rom);
        if (metaFav && un == mEsdeUnfavorites.end()) { mEsdeUnfavorites.push_back(rom); saveFavorites(); }
    } else {
        if (un != mEsdeUnfavorites.end()) { mEsdeUnfavorites.erase(un); saveFavorites(); }
        if (!metaFav) toggleFavorite(rom);
    }
    if (sysIdx >= 0) favoritesResort(sysIdx, rom);
    else favoritesResort(rom);
    esdeSfx(4);                                // favorite
    mDisplayDirty = true;
}

// The gamelist's X VIEW MEDIA help prompt: the focused game's media viewer.
void NanoMenu::esdeOpenGameInfo() {
    esdeStopFlings();
    int s, g;
    if (esdeFocusedGame(s, g)) esdeViewerOpen(s, g);
}

// The gamelist's BACK OPTIONS help prompt (Select): the focused game's Game Options - its own
// emulator, title, box art and scraping, as ES-DE's gamelist options menu edits them.
bool NanoMenu::esdeOpenGameOptions() {
    esdeStopFlings();
    int s, g;
    if (!esdeFocusedGame(s, g)) return false;
    openGameOptions(s, g);
    return true;
}

// The gamelist's L/R PAGE help prompt: the shoulders go a page up or down, as many games as the list
// shows at once, and stop at the first and the last one (CU-ESDE-PAGE).
void NanoMenu::esdePage(int dir) {
    esdeStopFlings();
    if (!esdeGamelistFront()) return;
    const int n = (int)esdeSys(esdeFocused()).roms.size();
    if (n <= 0) return;
    const int sel = nanoesdepage::step(n, mEsdeGameSel, dir, mEsdeShown);
    if (sel != mEsdeGameSel) { mEsdeGameSel = sel; esdeSfx(3); }   // scroll
    mDisplayDirty = true;
}

// The triggers jump to the first or last game, as in ES-DE's gamelists.
void NanoMenu::esdeJumpToEdge(int dir) {
    esdeStopFlings();
    if (!esdeGamelistFront()) return;
    const int n = (int)esdeSys(esdeFocused()).roms.size();
    if (n <= 0) return;
    const int sel = dir < 0 ? 0 : n - 1;
    if (sel != mEsdeGameSel) { mEsdeGameSel = sel; esdeSfx(3); }   // scroll
    mDisplayDirty = true;
}

// The gamelist's thumbstick-click RANDOM help prompt: focus a random game, without launching it.
void NanoMenu::esdeRandomGame() {
    esdeStopFlings();
    if (!esdeGamelistFront()) return;
    const int n = (int)esdeSys(esdeFocused()).roms.size();
    if (n < 2) return;
    int sel = rand() % (n - 1);
    if (sel >= mEsdeGameSel) sel++;            // never the game already focused
    mEsdeGameSel = sel;
    esdeSfx(3);                                // scroll
    mDisplayDirty = true;
}

// Apply the actual system<->gamelist state change. On entering a gamelist the grid cursor/scroll
// are snapped so it does not ease in from the previous system's state.
void NanoMenu::esdeApplyViewSwap(bool toGamelist) {
    mEsdeInGamelist = toGamelist;
    if (toGamelist) {
        mEsdeGameSel = 0;
        mEsdeGridCursor = -1; mEsdeGridScroll = 0.0f; mEsdeGridAnimDur = 0.0f; mEsdeGridTransFactor = 1.0f;
    }
    mDisplayDirty = true;
}

// Start a system<->gamelist transition using the theme's resolved animation (an optional
// persist.gammaos.nano.esde.transition override forces instant/slide/fade). INSTANT applies the
// swap immediately (the historical cut); SLIDE swaps now and composites both views while the camera
// pans; FADE defers the swap to the fully-black midpoint. See docs/theme-engine/VIEW_TRANSITIONS.md.
void NanoMenu::esdeBeginTransition(bool toGamelist) {
    nanoesde::XsAnim anim =
        toGamelist ? mEsdeDoc.xsSystemToGamelist() : mEsdeDoc.xsGamelistToSystem();
    char ov[PROPERTY_VALUE_MAX] = {0};
    property_get("persist.gammaos.nano.esde.transition", ov, "automatic");
    std::string o = ov;
    if (o == "instant")    anim = nanoesde::XsAnim::INSTANT;
    else if (o == "slide") anim = nanoesde::XsAnim::SLIDE;
    else if (o == "fade")  anim = nanoesde::XsAnim::FADE;
    if (anim == nanoesde::XsAnim::INSTANT || mEsdeSysList.empty()) {
        esdeApplyViewSwap(toGamelist);
        return;
    }
    mEsdeXsActive = true;
    mEsdeXsSlide = (anim == nanoesde::XsAnim::SLIDE);
    mEsdeXsToGamelist = toGamelist;
    mEsdeXsStart = (int64_t)uptimeMillis();
    mEsdeXsSwapped = false;
    mEsdeXsSnapped = false;
    if (mEsdeXsSlide) {
        // The slide renders both views; make the incoming one current straight away so its live
        // state (scroll, cursor) is correct as it slides in. The fade instead swaps at the midpoint.
        esdeApplyViewSwap(toGamelist);
        mEsdeXsSwapped = true;
    }
    mDisplayDirty = true;
}

// Off-screen target for one composited view during a slide. Allocates the RGBA texture each call
// (cheap for a one-shot ~400ms transition and keeps A and B independent).
static bool esdeEnsureFbo(GLuint* fbo, GLuint* tex, int w, int h) {
    if (!*fbo) glGenFramebuffers(1, fbo);
    if (!*tex) glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

// Draw a rotated <text> element. nano's glyph renderer lays out only axis-aligned quads, so a text
// with a non-zero <rotation> is first rendered upright into an offscreen FBO, then that texture is
// blitted rotated about (pivotX, pivotY) - the element's rotationOrigin point - through drawIconTex,
// which already tumbles a quad about its centre. Only reached for rotation != 0, so ordinary text is
// untouched. Used by CarAlt's -90 game-count gauges (two thin vertical labels that otherwise draw
// horizontal and overlap). Text is measured with the same face/scale as the normal path so the
// rotated result matches the layout width.
void NanoMenu::esdeDrawRotatedText(const std::string& s, float pivotX, float pivotY, float sc,
                                   int face, const float col[4], float rotDeg) {
    if (s.empty() || sc <= 0.0f) return;
    float tw = measureText(s.c_str(), sc, face);
    float th = sc * (float)FONT_CHAR_H;
    const int pad = 6;                                   // room for the glyph outline + ascenders
    int fw = (int)ceilf(tw) + pad * 2;
    int fh = (int)ceilf(th) + pad * 2;
    if (fw < 2 || fh < 2 || fw > 2048 || fh > 2048) return;
    // Snapshot the CURRENT target (the on-screen framebuffer / viewport / scissor) BEFORE
    // esdeEnsureFbo binds the scratch FBO, or the "restore" below would rebind the scratch FBO and
    // every later element would render off-screen (a black frame).
    GLint prevFbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    GLint vp[4]; glGetIntegerv(GL_VIEWPORT, vp);
    GLboolean sciss = glIsEnabled(GL_SCISSOR_TEST);
    if (!esdeEnsureFbo(&mEsdeTextRotFbo, &mEsdeTextRotTex, fw, fh)) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);   // or the rest of the frame goes into it
        return;
    }
    mEsdeTextRotW = fw; mEsdeTextRotH = fh;
    glBindFramebuffer(GL_FRAMEBUFFER, mEsdeTextRotFbo);
    glViewport(0, 0, fw, fh);
    if (sciss) glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f); glClear(GL_COLOR_BUFFER_BIT);
    // drawText derives its NDC from mWidth/mHeight; point them at the FBO so the text fills it.
    int savedW = mWidth, savedH = mHeight; mWidth = fw; mHeight = fh;
    drawText(s.c_str(), (float)pad, (float)pad, sc, col[0], col[1], col[2], col[3], face);
    mWidth = savedW; mHeight = savedH;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    if (sciss) glEnable(GL_SCISSOR_TEST);
    // The FBO holds premultiplied-alpha text (glyphs blended over a transparent target), so blit it
    // with premultiplied "over" or the anti-aliased edges get multiplied by coverage a second time.
    // flipV because an FBO has the GL bottom-left origin; rotate about the rect centre = the pivot.
    float rotRad = rotDeg * 0.017453293f;
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    drawIconTex(mEsdeTextRotTex, pivotX - fw * 0.5f, pivotY - fh * 0.5f, (float)fw, (float)fh,
                1.0f, 1.0f, 1.0f, col[3], rotRad, /*flipV=*/true, 0.0f, 0.0f, 1.0f, 1.0f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

// renderEsde() wrapped with the active view transition. No transition -> straight passthrough.
void NanoMenu::renderEsdeHome() {
    // Dual screen: the monitor shows the system view and the panel the focused system's game list
    // (the secondary pass), which the controller drives as anywhere (esdeNav): Left/Right change system
    // over a textlist, L1/R1 page, A starts. While the UI itself is on the panel it draws as usual.
    if (esdeSplit()) {
        mEsdeXsActive = false;
        if (!mEsdeInGamelist) esdeApplyViewSwap(true);
        mEsdeWantsFastFrame = false;
        esdeSwapViewAnim();
        mEsdeDualHomePass = true;
        mEsdeForceView = 1;
        renderEsde();
        mEsdeForceView = 0;
        mEsdeDualHomePass = false;
        esdeSwapViewAnim();
        return;
    }
    // Over a live app (in-game scrim), the slide transition captures each view into an offscreen FBO
    // cleared to OPAQUE black and blits it full-screen, and the fade draws a black quad - both are
    // opaque by construction and would re-occlude the app. Cut straight to the scrim-aware renderEsde
    // (which skips the opaque background) so the app keeps showing through; the animated transition
    // resumes at the launcher (mOverlayWallpaper true).
    if (mOverlayMode && !mOverlayWallpaper) {
        mEsdeXsActive = false; mEsdeWantsFastFrame = false; renderEsde();
        return;
    }
    if (!mEsdeXsActive) {
        mEsdeWantsFastFrame = false; renderEsde();
        return;
    }
    const int64_t now = (int64_t)uptimeMillis();
    const int64_t t = now - mEsdeXsStart;

    if (!mEsdeXsSlide) {
        // FADE: 120ms out (opacity 0->1) / 200ms black hold / 120ms in, view swapped at the black
        // point (ViewController::playViewTransition FADE_DURATION/FADE_WAIT).
        const int64_t OUT = 120, HOLD = 200, IN = 120, TOTAL = OUT + HOLD + IN;
        if (!mEsdeXsSwapped && t >= OUT) { esdeApplyViewSwap(mEsdeXsToGamelist); mEsdeXsSwapped = true; }
        float op;
        if (t < OUT)             op = (float)t / (float)OUT;
        else if (t < OUT + HOLD) op = 1.0f;
        else if (t < TOTAL)      op = 1.0f - (float)(t - OUT - HOLD) / (float)IN;
        else                     { op = 0.0f; mEsdeXsActive = false; }
        renderEsde();
        if (op > 0.001f) drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, op);
        mDisplayDirty = true;
        return;
    }

    // SLIDE: a 400ms ease-out-cubic vertical camera pan. Both views are static for the duration (the
    // selection is fixed), so capture each to its own FBO ONCE and then only composite the two cached
    // textures per frame - this keeps the per-frame cost to two textured quads instead of re-rendering
    // both views every frame (important on A133-class GPUs). mEsdeInGamelist already holds the incoming
    // view; mEsdeForceView lets renderEsde draw either from the stored selection.
    if (!mEsdeXsSnapped) {
        GLint prevFbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        bool ok = esdeEnsureFbo(&mEsdeXsFboA, &mEsdeXsTexA, mWidth, mHeight);
        if (ok) {
            glBindFramebuffer(GL_FRAMEBUFFER, mEsdeXsFboA);
            glViewport(0, 0, mWidth, mHeight);
            glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
            mEsdeForceView = 1; renderEsde();                  // system view -> A
            ok = esdeEnsureFbo(&mEsdeXsFboB, &mEsdeXsTexB, mWidth, mHeight);
        }
        if (ok) {
            glBindFramebuffer(GL_FRAMEBUFFER, mEsdeXsFboB);
            glViewport(0, 0, mWidth, mHeight);
            glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
            mEsdeForceView = 2; renderEsde();                  // gamelist view -> B
        }
        mEsdeForceView = 0;
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glViewport(0, 0, mWidth, mHeight);
        if (!ok) { renderEsde(); mEsdeXsActive = false; return; }   // FBO failure -> safe cut
        mEsdeXsSnapped = true;
    }
    float lin = (float)t / 400.0f; if (lin < 0.0f) lin = 0.0f; if (lin > 1.0f) lin = 1.0f;
    float p = (lin - 1.0f) * (lin - 1.0f) * (lin - 1.0f) + 1.0f;   // ease-out cubic
    const float H = (float)mHeight;
    // Top-left y of each full-screen view during the vertical pan. sys->gl: system exits up
    // (-p*H), gamelist enters from the bottom ((1-p)*H); reverse for gl->sys. FBO textures are
    // bottom-up vs nano's top-down draw, so drawIconTex samples them with flipV.
    float sysY, glY;
    if (mEsdeXsToGamelist) { sysY = -p * H;          glY = (1.0f - p) * H; }
    else                   { sysY = -(1.0f - p) * H; glY = p * H; }
    drawIconTex(mEsdeXsTexA, 0.0f, sysY, (float)mWidth, H, 1, 1, 1, 1, 0.0f, true);   // system
    drawIconTex(mEsdeXsTexB, 0.0f, glY,  (float)mWidth, H, 1, 1, 1, 1, 0.0f, true);   // gamelist
    if (lin >= 1.0f) mEsdeXsActive = false;
    mDisplayDirty = true;
}

}  // namespace android
