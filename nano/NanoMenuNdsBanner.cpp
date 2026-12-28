// DSi theme: DS ROM banner icon + title. See NanoNdsBanner.h for the parser, the records and what
// is looked at when; this file is the lazy GL upload and the thread plumbing around it.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"

#include <cutils/properties.h>
#include <unistd.h>
#include <stdlib.h>
#include <thread>
#include <utils/SystemClock.h>
#include <log/log.h>

namespace android {

static const char* const kNdsBannerCacheDir = "/data/system/nano_cache/nds_banner";

static bool endsNoCase(const std::string& s, const char* suf) {
    const size_t n = strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) { char a = s[s.size() - n + i]; if (a >= 'A' && a <= 'Z') a = (char)(a + 32); if (a != suf[i]) return false; }
    return true;
}
static bool isDsRomPath(const std::string& p) { return endsNoCase(p, ".nds") || endsNoCase(p, ".zip"); }

bool NanoMenu::ndsRomTitleEnabled() {
    return property_get_bool("persist.gammaos.nano.nds.romtitle", true);
}

bool NanoMenu::ndsIsDsRomItem(const Ps3Item& it, std::string* romPath) {
    std::string rp;
    if (it.kind == PS3_ROM) {
        if (it.a < 0 || it.a >= (int)mXmbSystems.size()) return false;
        const XmbSystem& sys = mXmbSystems[it.a];
        std::string dir = sys.romDir; for (auto& c : dir) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (dir != "nds" && sys.shortname != "NDS") return false;
        if (it.b < 0 || it.b >= (int)sys.roms.size()) return false;
        rp = sys.roms[it.b];
    } else if (it.kind == PS3_RECENT) {
        if (it.a < 0 || it.a >= (int)mXmbRecent.size()) return false;
        if (mXmbRecent[it.a].systemName != "NDS") return false;
        rp = mXmbRecent[it.a].romPath;
    } else {
        return false;
    }
    if (!isDsRomPath(rp)) return false;
    if (romPath) *romPath = rp;
    return true;
}

// Whether DS games go by their banner's title. Read from the persisted properties rather than mNdsTheme:
// the cached game list (and the first name apply) is restored before the theme flags are initialised,
// and that is exactly the moment the banners should start parsing. Read each time (once per name
// apply, never per frame): Home Theme changes it live.
static bool ndsThemeSelected() { return property_get_int32("persist.gammaos.nano.ndstheme", 0) == 1; }
bool NanoMenu::ndsTitlesShown() { return ndsThemeSelected() && ndsRomTitleEnabled(); }

// Queue every DS ROM of a list for the worker, which also sees whether a known one is another file
// now. No I/O here: this is called from the render thread's name apply.
void NanoMenu::ndsBannerPrefetch(const std::vector<std::string>& roms) {
    if (!ndsThemeSelected()) return;
    const int64_t now = (int64_t)uptimeMillis();
    std::lock_guard<std::mutex> lk(mNdsBannerMu);
    bool added = false;
    for (const auto& r : roms)
        if (isDsRomPath(r) && mNdsBannerBook.look(r, now)) added = true;
    if (added) { ndsBannerStartWorkerLocked(); mNdsBannerCv.notify_one(); }
}

void NanoMenu::ndsBannerStartWorkerLocked() {
    if (mNdsBannerWorkerUp) return;
    mNdsBannerWorkerUp = true;
    std::thread([this, running = mWorkerExit.enter()]() {
        nanoThreadNormalPriority();
        setpriority(PRIO_PROCESS, (int)syscall(SYS_gettid), 10);
        bool owed = false;   // something to show has landed since the last sure frame
        for (;;) {
            NdsBannerJob job;
            {
                std::unique_lock<std::mutex> lk(mNdsBannerMu);
                mNdsBannerCv.wait(lk, [this] { return mWorkerExit.quitting() || mNdsBannerBook.queued(); });
                if (mWorkerExit.quitting()) return;
                mNdsBannerBook.next(&job);
            }
            NdsBannerLoaded got = ::ndsBannerLoad(kNdsBannerCacheDir, job);
            bool batchDone;
            {
                std::lock_guard<std::mutex> lk(mNdsBannerMu);
                const NdsBannerBook::News news = mNdsBannerBook.land(job.rom, std::move(got), (int64_t)uptimeMillis());
                if (news.names) mNdsBannerLanded.store(true);
                if (news.stale) mNdsBannerStale.store(true);
                owed = owed || news.any();
                batchDone = !mNdsBannerBook.queued();
            }
            // ndsBannerTick acts on the names once the batch is done; icons show as they land.
            if (!owed) continue;
            if (batchDone) { owed = false; FrameFlag::wake(); }
            else FrameFlag::wakeThrottled();
        }
    }).detach();
}

// Once per frame on the render thread: when the worker has finished a batch with new titles, re-derive
// the DS systems' display names and rebuild the carousel once.
void NanoMenu::ndsBannerTick() {
    if (!mNdsTheme) return;
    if (mNdsBannerStale.exchange(false)) {   // icons of files that changed underneath: the new ones show
        std::vector<std::string> drop;
        { std::lock_guard<std::mutex> lk(mNdsBannerMu); drop = mNdsBannerBook.takeStale(); }
        for (const auto& r : drop) {
            auto t = mNdsBannerTex.find(r);
            if (t == mNdsBannerTex.end()) continue;
            if (t->second.tex) glDeleteTextures(1, &t->second.tex);
            mNdsBannerTex.erase(t);
        }
    }
    if (!mNdsBannerLanded.load()) return;
    {
        std::lock_guard<std::mutex> lk(mNdsBannerMu);
        if (mNdsBannerBook.queued()) return;   // let the batch finish: one re-sort, not one per ROM
        mNdsBannerLanded.store(false);
    }
    if (!ndsRomTitleEnabled()) return;
    for (size_t s = 0; s < mXmbSystems.size(); s++) {
        const XmbSystem& sys = mXmbSystems[s];
        std::string dir = sys.romDir; for (auto& c : dir) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (dir != "nds" && sys.shortname != "NDS") continue;
        // The titles re-sort the list, and an open DS list (the Startup Menu can boot straight into
        // it) with it. mPs3CatsStale only refreshes the root.
        resortGames((int)s);
    }
    applyRomNameOverridesToRecents();
    mPs3CatsStale = true;
    mDisplayDirty = true;
}

std::string NanoMenu::ndsBannerTitleFor(const std::string& rom) {
    std::lock_guard<std::mutex> lk(mNdsBannerMu);
    return mNdsBannerBook.title(rom);
}

static GLuint ndsUploadIcon(const std::vector<uint8_t>& px) {
    GLuint tex = 0; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    // Pixel art: keep the 32x32 crisp when scaled onto the tile.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

GLuint NanoMenu::ndsBannerTex(const std::string& rom) {
    auto it = mNdsBannerTex.find(rom);
    if (it != mNdsBannerTex.end()) { it->second.used = ++mNdsBannerDraws; return it->second.tex; }
    std::vector<uint8_t> px;
    {
        std::lock_guard<std::mutex> lk(mNdsBannerMu);
        // Not prefetched (a recent entry), its storage not up at the first try, or an icon that made
        // room for others: the worker brings it, so no file is read on the render thread.
        bool queued = false;
        const NdsBannerBook::Icon got = mNdsBannerBook.icon(rom, (int64_t)uptimeMillis(), &px, &queued);
        if (queued) { ndsBannerStartWorkerLocked(); mNdsBannerCv.notify_one(); }
        if (got == NdsBannerBook::Icon::Later) return 0;
    }
    if (mNdsBannerTex.size() >= NdsBannerBook::kIconsHeld) {
        auto old = ndsLeastUsed(mNdsBannerTex);
        if (old->second.tex) glDeleteTextures(1, &old->second.tex);
        mNdsBannerTex.erase(old);
    }
    // A game without a usable banner is kept too (tex 0), so the lookup stops here.
    NdsBannerTexEntry e; e.used = ++mNdsBannerDraws;
    if (!px.empty()) e.tex = ndsUploadIcon(px);
    mNdsBannerTex[rom] = e;
    return e.tex;
}

} // namespace android
