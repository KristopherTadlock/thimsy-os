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
 */

// NanoMenu glue for the boxart/cover scraper: the on-disk manifest, the
// background scrape worker (mirrors the music scanner: snapshot inputs, work
// without locks, publish under a mutex, drain on the render thread), per-system
// credential/engine resolution, and the progress modal. The network + image
// fetching lives in NanoScraper.cpp; this file owns the NanoMenu state.

#define LOG_TAG "GammaOSNano"

#include <ctype.h>
#include "NanoMenu.h"
#include "NanoMenuPS3.h"   // ps3::gFontScale
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoScraper.h"
#include "NanoScrapePlan.h"   // which games a scrape leaves out
#include "NanoJson.h"
#include "NanoImageCap.h"  // loadRgba: a picture too large is not decoded
#include "NanoSdAdopt.h"   // a damaged index set aside
#include "NanoSharedFiles.h"   // the art folder may be one that games write
#include "NanoI18n.h"    // trDyn() runtime translation of hardcoded UI strings
#include "platform/seams/StorePaths.h"   // a card's paths under its other ids (G2)
#include "stb_image.h"   // stbi_load (impl in NanoMenuPS3Icons.cpp); AImageDecoder fails on the scrape art

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <dirent.h>
#include <functional>
#include <linux/input.h>   // BTN_* codes for the touch button hints
#include <fcntl.h>
#include <errno.h>
#include <utils/SystemClock.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <string.h>
#include <thread>
#include <cmath>

#include <cutils/properties.h>
#include <log/log.h>

namespace android {

// index.json written off the render thread, one write at a time: while a scrape runs it is saved every
// few seconds, and a sync to a slow card must not hold a frame. Never freed (a write may outlive the menu).
struct IndexWriter {
    std::mutex mu;
    std::condition_variable cv;
    bool writing = false;               // under mu
    std::atomic<bool> failed{false};    // the last one did not reach the disk
};
static IndexWriter& indexWriter() {
    static IndexWriter* const w = new IndexWriter;
    return *w;
}
// Before the index is read or written anywhere else.
static void indexWriterWait() {
    IndexWriter& w = indexWriter();
    std::unique_lock<std::mutex> lk(w.mu);
    w.cv.wait(lk, [&w] { return !w.writing; });
}

// An error the scrape service reported (in English, it loads no translations): its translation,
// or for a ScreenScraper reply it does not know, the translated prefix and the reply as sent.
static std::string scrapeErrorText(const std::string& e) {
    static const char kSs[] = "ScreenScraper: ";
    const char* t = trDyn(e.c_str());
    if (t != e.c_str() || e.compare(0, sizeof(kSs) - 1, kSs) != 0) return t;
    return std::string(trDyn(kSs)) + e.substr(sizeof(kSs) - 1);
}

// Up to size bytes of an open file into *content: what was read. The card through /storage (FUSE)
// may give a big file in parts, and one read() would cut it short. *readError (when given): the read
// stopped on an error (EIO from a card going out), not at the file's end.
static size_t scrapeReadAll(int fd, std::string* content, size_t size, bool* readError = nullptr) {
    content->resize(size);
    size_t got = 0;
    if (readError) *readError = false;
    while (got < size) {
        const ssize_t rd = read(fd, &(*content)[got], size - got);
        if (rd < 0 && errno == EINTR) continue;
        if (rd < 0 && readError) *readError = true;
        if (rd <= 0) break;
        got += (size_t)rd;
    }
    content->resize(got);
    return got;
}

// Title overrides stay on internal storage whatever the boxart folder is: they are tiny, they
// must survive the SD card being pulled, and the PC Boxart Tool writes them here.

// ---------------------------------------------------------------------------
// Cache folder: default internal, or the user's Boxart Folder (persist.gammaos.scraper.dir).
// ---------------------------------------------------------------------------
void NanoMenu::scraperRefreshDir() {
    char buf[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.scraper.dir", buf, "");
    std::string d = (buf[0] == '/') ? buf : kScrapeDefaultDir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    mScrapeCacheDir = d;
}

// The default dir is on /data, which is always there. A custom folder lives on a volume that
// mounts after boot (or gets hot-plugged), and vold only creates /storage/<UUID> while the card
// is mounted, so a plain stat answers "is it reachable right now".
bool NanoMenu::scraperDirAvailable() const {
    if (mScrapeCacheDir == kScrapeDefaultDir) return true;
    struct stat st;
    return stat(mScrapeCacheDir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// ---------------------------------------------------------------------------
// Manifest (index.json): romPath -> {box, fan, title, scraper, when}
// ---------------------------------------------------------------------------
void NanoMenu::scraperEnsureLoaded() {
    if (mScrapeIndexLoaded) return;
    mScrapeIndexLoaded = true;
    scraperRefreshDir();
    // Make sure the cache dir exists (0700, owned by system). Fails harmlessly while the
    // volume holding a custom folder is not mounted; scraperStorageTick loads it later.
    mkdir(mScrapeCacheDir.c_str(), 0700);
    mScrapeDirAvail = scraperDirAvailable();
    loadScrapeIndex();
}

void NanoMenu::loadScrapeIndex(bool again) {
    indexWriterWait();
    mScrapeIndex.clear();
    // Whether an Android game's icon shows depends on its cover here: resolve those again.
    for (auto it = mEsdeMediaPath.begin(); it != mEsdeMediaPath.end();) {
        const size_t sep = it->first.find('\x1f');
        const bool app = sep != std::string::npos && sep > 4 && it->first.compare(sep - 4, 4, ".app") == 0;
        it = app ? mEsdeMediaPath.erase(it) : std::next(it);
    }
    mScrapeIndexLoadErr = false;
    mScrapeJournalRun.clear();
    mScrapeJournalOffset = 0;
    mScrapeJournalRead = false;
    if (!scraperDirAvailable()) {
        // The folder is not mounted: nothing to show, and nothing may be written (a save would
        // create a bare index next to nothing, then be shadowed once the card comes back).
        mScrapeIndexLoadErr = true;
        ALOGI("scraper: boxart folder %s not available yet; waiting for the volume", mScrapeCacheDir.c_str());
        return;
    }
    const std::string indexPath = scrapeIndexPath();
    int fd = open(indexPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0 && errno != ENOENT) {
        // There but not opened (the card failing, no access): kept, and nothing saved over it.
        const int err = errno;
        mScrapeIndexLoadErr = true;
        ALOGW("scraper: index.json cannot be opened (%s); refusing to overwrite (no data loss)", strerror(err));
        return;
    }
    if (fd < 0) { scraperJournalAtEnd(); return; }   // absent: clean start, safe to save
    std::string content;
    struct stat st = {};
    bool whole = true;
    bool readError = false;   // a read that failed (not one that ended early): the file is kept as it is
    if (fstat(fd, &st) != 0) {
        mScrapeIndexLoadErr = true;
    } else if (st.st_size > 0) {
        // 128MB ceiling. The read allocates the ACTUAL file size (lazy), not 128MB, so this reserves
        // no extra memory; it only lets a genuinely huge scraped library (thousands of games with
        // synopses) load instead of being discarded.
        if (st.st_size < 128 * 1024 * 1024) {
            bool err1 = false, err2 = false;
            whole = scrapeReadAll(fd, &content, st.st_size, &err1) == (size_t)st.st_size;
            if (!whole) {   // read short (the card through FUSE): once more from the start
                const bool rewound = lseek(fd, 0, SEEK_SET) == 0;
                whole = rewound && scrapeReadAll(fd, &content, st.st_size, &err2) == (size_t)st.st_size;
                readError = !whole && (!rewound || err1 || err2);
            }
        } else {
            mScrapeIndexLoadErr = true;          // present but over the ceiling: never let a save clobber it
        }
    }
    close(fd);
    if (mScrapeIndexLoadErr) {
        ALOGW("scraper: index.json present but too big or unreadable; refusing to overwrite (no data loss)");
        return;
    }
    if (whole && content.empty()) return;
    njson::Value root;
    const bool parsed = whole && njson::parse(content, &root) && sdadopt::itemsRoot(root);
    if (!parsed) {
        // Damaged (a write the card lost, a bad block): set aside beside it, never written over, and
        // a new index started that fills again as games are scraped. Only unread (the card going
        // out): kept, and nothing saved over it.
        std::string aside;
        if (readError)
            ALOGW("scraper: index.json read failed part way (%zu of %lld bytes); kept as it is",
                  content.size(), (long long)st.st_size);
        if (sdadopt::indexVerdict(whole, parsed, scraperDirAvailable(), readError) == sdadopt::Index::Damaged) {
            if (sdadopt::setAsideIfSame(indexPath, st, time(nullptr), &aside)) {
                ALOGW("scraper: index.json cannot be read (%zu of %lld bytes); set aside as %s, a new one started",
                      content.size(), (long long)st.st_size, aside.c_str());
                scraperJournalAtEnd();
                saveScrapeIndex();
                return;
            }
            // Not the file read any more: the other Nano process set it aside first. Its new one is read.
            struct stat now;
            if (!again && (lstat(indexPath.c_str(), &now) != 0 || !sdadopt::sameFile(now, st))) {
                ALOGI("scraper: index.json was set aside meanwhile; read again");
                loadScrapeIndex(true);
                return;
            }
        }
        mScrapeIndexLoadErr = true;              // corrupt/partial: keep the file, do not clobber
        ALOGW("scraper: index.json parse failed (%zu of %lld bytes read); refusing to overwrite (no data loss)",
              content.size(), (long long)st.st_size);
        return;
    }
    // How much of the scrape service's results this manifest already holds.
    if (const njson::Value* j = root.find("journal"); j && j->isObject()) {
        mScrapeJournalRun = j->getString("run");
        mScrapeJournalOffset = j->getInt("offset");
        mScrapeJournalRead = nanoscraper::validRunToken(mScrapeJournalRun) && mScrapeJournalRun.size() <= 18 &&
                             mScrapeJournalOffset >= 0;
        if (!mScrapeJournalRead) {   // one no scrape wrote (a damaged or edited index): as if it said nothing
            mScrapeJournalRun.clear();
            mScrapeJournalOffset = 0;
            scraperJournalAtEnd();
        }
    } else {
        scraperJournalAtEnd();
    }
    const njson::Value* items = root.find("items");
    if (!items || !items->isArray()) return;
    // On the card (the ES-DE folder) anything can write the index: its pictures are only the ones in
    // the media folders Nano uses (they are deleted with Clear Boxart).
    const bool onCard = esdeStoreMode();
    // Paths written under another id of this card (the Cube's /storage/00000000-..., G2) are read as
    // the card is mounted here, so the art checks below and the lookups by game see them; a save
    // writes them so (LIBRARY-FORMAT 4.11, OA-64 A30). Android reads every path as it is.
    const std::string foundIn = mScrapeCacheDir;
    auto artOk = [&](const std::string& p) {
        if (!onCard || p.empty()) return true;
        if (p.find("..") != std::string::npos) return false;
        for (const std::string& pre : {esdeDataDir() + "/downloaded_media/", mScrapeCacheDir + "/"})
            if (pre.size() > 1 && p.compare(0, pre.size(), pre) == 0) return true;
        return false;
    };
    for (const auto& it : items->arr) {
        if (!it.isObject()) continue;
        const std::string raw = it.getString("rom");
        if (raw.empty()) continue;
        std::string rom = nanoseam::canonicalStorePath(raw, foundIn);
        if (rom != raw && mScrapeIndex.count(rom)) continue;   // the card's own spelling wins
        ScrapeEntry e;
        e.box     = nanoseam::canonicalStorePath(it.getString("box"), foundIn);
        e.fan     = nanoseam::canonicalStorePath(it.getString("fan"), foundIn);
        if (!artOk(e.box)) e.box.clear();
        if (!artOk(e.fan)) e.fan.clear();
        e.title   = it.getString("title");
        e.scraper = it.getString("scraper");
        e.when    = (long long)it.getInt("when", 0);
        e.synopsis    = it.getString("desc");
        e.genre       = it.getString("genre");
        e.players     = it.getString("players");
        e.rating      = it.getString("rating");
        e.releaseDate = it.getString("date");
        e.developer   = it.getString("dev");
        e.publisher   = it.getString("pub");
        e.extrasMissing   = it.getInt("xmiss", 0);
        e.extrasCheckedAt = (long long)it.getInt("xwhen", 0);
        e.notFound.at = (long long)it.getInt("nfwhen", 0);
        e.notFound.ask.by = it.getString("nfby");
        e.notFound.ask.query = it.getString("nfq");
        e.notFound.ask.plat = it.getInt("nfplat", 0);
        e.notFound.ask.file = it.getString("nffile");
        e.artKept = it.getInt("kept", 0);
        e.artLater = it.getInt("later", 0);
        e.search = it.getString("search");
        mScrapeIndex[rom] = std::move(e);
    }
    ALOGD("scraper: loaded %zu manifest entries", mScrapeIndex.size());
}

bool NanoMenu::saveScrapeIndex() {
    // Never clobber good on-disk data: if the last load failed (present but too big,
    // unreadable, or corrupt) mScrapeIndex is empty and writing it would DELETE the
    // user's whole scraped library. Refuse.
    if (mScrapeIndexLoadErr) {
        ALOGW("scraper: NOT saving index.json - prior load failed (avoiding data loss)");
        return false;
    }
    indexWriterWait();   // an older text never lands after this one
    const std::string dest = scrapeIndexPath();
    if (nanoshared::replaceFile(dest, scrapeIndexText(mScrapeIndex), 0600, true)) return true;
    ALOGW("scraper: cannot write %s: %s", dest.c_str(), strerror(errno));
    return false;
}

// The same on a thread of its own. False while the last one is still being written: tried again later.
bool NanoMenu::saveScrapeIndexSoon() {
    if (mScrapeIndexLoadErr) return saveScrapeIndex();   // refused, and logged
    IndexWriter& w = indexWriter();
    {
        std::lock_guard<std::mutex> lk(w.mu);
        if (w.writing) return false;
        w.writing = true;
    }
    std::thread([&w, dest = scrapeIndexPath(), text = scrapeIndexText(mScrapeIndex)] {
        if (!nanoshared::replaceFile(dest, text, 0600, true)) {
            ALOGW("scraper: cannot write %s: %s", dest.c_str(), strerror(errno));
            w.failed.store(true);
        }
        std::lock_guard<std::mutex> lk(w.mu);
        w.writing = false;
        w.cv.notify_all();
    }).detach();
    return true;
}

bool NanoMenu::scrapeIndexSaved() {
    IndexWriter& w = indexWriter();
    std::lock_guard<std::mutex> lk(w.mu);
    return !mScrapeIndexDirty && !w.writing && !w.failed.load();
}

std::string NanoMenu::scrapeIndexText(const std::unordered_map<std::string, ScrapeEntry>& index) {
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(2);
    njson::Value items = njson::Value::makeArray();
    for (const auto& kv : index) {
        njson::Value o = njson::Value::makeObject();
        o.set("rom")     = njson::Value::makeString(kv.first);
        if (!kv.second.box.empty())     o.set("box")     = njson::Value::makeString(kv.second.box);
        if (!kv.second.fan.empty())     o.set("fan")     = njson::Value::makeString(kv.second.fan);
        if (!kv.second.title.empty())   o.set("title")   = njson::Value::makeString(kv.second.title);
        if (!kv.second.scraper.empty()) o.set("scraper") = njson::Value::makeString(kv.second.scraper);
        if (!kv.second.synopsis.empty())    o.set("desc")    = njson::Value::makeString(kv.second.synopsis);
        if (!kv.second.genre.empty())       o.set("genre")   = njson::Value::makeString(kv.second.genre);
        if (!kv.second.players.empty())     o.set("players") = njson::Value::makeString(kv.second.players);
        if (!kv.second.rating.empty())      o.set("rating")  = njson::Value::makeString(kv.second.rating);
        if (!kv.second.releaseDate.empty()) o.set("date")    = njson::Value::makeString(kv.second.releaseDate);
        if (!kv.second.developer.empty())   o.set("dev")     = njson::Value::makeString(kv.second.developer);
        if (!kv.second.publisher.empty())   o.set("pub")     = njson::Value::makeString(kv.second.publisher);
        o.set("when")    = njson::Value::makeNumber((double)kv.second.when);
        if (kv.second.artKept) o.set("kept") = njson::Value::makeNumber((double)kv.second.artKept);
        if (kv.second.artLater) o.set("later") = njson::Value::makeNumber((double)kv.second.artLater);
        if (!kv.second.search.empty()) o.set("search") = njson::Value::makeString(kv.second.search);
        if (kv.second.extrasMissing) {
            o.set("xmiss") = njson::Value::makeNumber((double)kv.second.extrasMissing);
            o.set("xwhen") = njson::Value::makeNumber((double)kv.second.extrasCheckedAt);
        }
        if (kv.second.notFound.at) {
            const nanoscraper::LookupAsk& a = kv.second.notFound.ask;
            o.set("nfwhen") = njson::Value::makeNumber((double)kv.second.notFound.at);
            o.set("nfby") = njson::Value::makeString(a.by);
            if (!a.query.empty()) o.set("nfq") = njson::Value::makeString(a.query);
            if (a.plat) o.set("nfplat") = njson::Value::makeNumber((double)a.plat);
            if (!a.file.empty()) o.set("nffile") = njson::Value::makeString(a.file);
        }
        items.arr.push_back(std::move(o));
    }
    root.set("items") = std::move(items);
    if (!mScrapeJournalRun.empty()) {
        njson::Value j = njson::Value::makeObject();
        j.set("run") = njson::Value::makeString(mScrapeJournalRun);
        j.set("offset") = njson::Value::makeNumber((double)mScrapeJournalOffset);
        root.set("journal") = std::move(j);
    }
    return njson::serialize(root, true);
}

static bool endsWithNoCase(const std::string& s, const char* suf) {
    const size_t n = strlen(suf);
    if (s.size() <= n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != suf[i]) return false;
    return true;
}

// A PICO-8 cart that is a picture: Celeste.p8.png, or a .p8 that is really a PNG. Carts are shared
// both ways - the .p8 extension is also used for the plain-text source format - so a .p8 is told
// apart by its PNG signature. Asked for every visible ROM every frame, so the answer for a .p8 is
// read from the file once and remembered; any other path is answered from its name alone.
bool NanoMenu::isPico8Cart(const std::string& path) {
    if (endsWithNoCase(path, ".p8.png")) return true;
    if (!endsWithNoCase(path, ".p8")) return false;
    static std::mutex mu;
    static std::unordered_map<std::string, bool> known;
    {
        std::lock_guard<std::mutex> lk(mu);
        auto it = known.find(path);
        if (it != known.end()) return it->second;
    }
    static const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    uint8_t head[8] = {};
    bool png = false, readable = false;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        readable = true;
        png = read(fd, head, sizeof(head)) == (ssize_t)sizeof(head) && !memcmp(head, kPng, sizeof(kPng));
        close(fd);
    }
    // Storage that is not up yet (a card still mounting) is asked again later, not cached as text.
    if (readable) { std::lock_guard<std::mutex> lk(mu); known[path] = png; }
    return png;
}

// The cover of a PICO-8 cart is the cart itself (a .p8.png is the cartridge picture with the game
// data stored in it), which ScreenScraper rarely has and sometimes matches to the wrong game. A cover
// the user set by hand (scraper "manual") still wins; any scraped metadata and fanart are kept. A
// PortMaster port brings its picture too (mPlatformArt): it is the cover while Nano has none, picked or
// scraped, and again after Reset Boxart; a port without one shows PortMaster's icon. Called
// per visible ROM per frame, so the synthesized entry is cached and rebuilt only when its manifest
// entry changes.
const NanoMenu::ScrapeEntry* NanoMenu::scrapeEntryFor(const std::string& romPath) {
    const ScrapeEntry* e = scrapeIndexLookup(romPath);
    const bool cart = isPico8Cart(romPath);
    if (e && !e->box.empty() && (!cart || e->scraper == "manual")) return e;
    const std::string* own = cart ? &romPath : nullptr;
    if (!cart)
        if (const PlatformArt* art = platformArtOf(romPath)) own = art->own.cover.empty() ? &art->icon : &art->own.cover;
    if (!own || own->empty()) return e;
    CartArt& c = mCartArt[romPath];
    const bool stale = !c.valid || c.src != e || c.entry.box != *own ||
        (e && (c.srcWhen != e->when || c.srcScraper != e->scraper || c.srcBox != e->box));
    if (stale) {
        c.entry = e ? *e : ScrapeEntry{};
        c.entry.box = *own;
        // Set Boxart's mark outlives Reset Boxart where the entry has other data: this is no pick.
        if (!cart && c.entry.scraper == "manual") c.entry.scraper.clear();
        c.src = e;
        c.srcWhen = e ? e->when : 0;
        c.srcScraper = e ? e->scraper : std::string();
        c.srcBox = e ? e->box : std::string();
        c.valid = true;
    }
    return &c.entry;
}

bool NanoMenu::romUsesCartArt(const std::string& romPath) {
    if (!isPico8Cart(romPath)) return false;
    const ScrapeEntry* e = scrapeIndexLookup(romPath);
    return !(e && e->scraper == "manual" && !e->box.empty());
}

bool NanoMenu::romBoxartResettable(const std::string& romPath) {
    const ScrapeEntry* e = scrapeIndexLookup(romPath);
    return e && !e->box.empty() && !romUsesCartArt(romPath);
}

const NanoMenu::PlatformArt* NanoMenu::platformArtOf(const std::string& romPath) const {
    if (mPlatformArt.empty()) return nullptr;
    const auto it = mPlatformArt.find(romPath);
    return it == mPlatformArt.end() ? nullptr : &it->second;
}

float NanoMenu::cartPixelSize(float target, float maxSide) {
    const float px = (float)kCartLabelPx;
    int k = (int)lroundf(target / px);                      // nearest integer scale to the target
    while (k > 1 && px * k > maxSide) k--;                  // ...but it has to fit
    if (k >= 1 && px * k <= maxSide) return px * k;
    // Smaller than the label itself: an integer fraction, so pixels still drop out evenly.
    const float lim = fminf(target, maxSide);
    int d = 2;
    while (px / d > lim && d < 64) d++;
    return px / d;
}

bool NanoMenu::romBoxartIsPixel(const std::string& romPath) {
    auto it = mRomBoxartCache.find(romPath);
    return it != mRomBoxartCache.end() && it->second.pixel;
}

const NanoMenu::ScrapeEntry* NanoMenu::scrapeIndexLookup(const std::string& romPath) {
    scraperEnsureLoaded();
    auto it = mScrapeIndex.find(romPath);
    if (it != mScrapeIndex.end()) return &it->second;
    // Storage-alias normalization: /storage/emulated/0, /data/media/0, /sdcard and
    // /storage/self/primary all name the SAME internal storage, but the Recently
    // Played playlist (RetroArch history) and the ROM scanner can use different ones,
    // so a recent game's path may not string-match the manifest key. Retry the lookup
    // with each equivalent prefix so boxart/fanart/Information resolve for recents too.
    static const char* const kAliases[] = {
        "/storage/emulated/0", "/data/media/0", "/sdcard", "/storage/self/primary" };
    std::string rest; size_t matchedLen = 0;
    for (const char* a : kAliases) {
        size_t al = strlen(a);
        if (romPath.size() > al && romPath.compare(0, al, a) == 0 && romPath[al] == '/') {
            rest = romPath.substr(al); matchedLen = al; break;
        }
    }
    if (matchedLen > 0) {
        for (const char* a : kAliases) {
            std::string alt = std::string(a) + rest;
            if (alt == romPath) continue;
            auto it2 = mScrapeIndex.find(alt);
            if (it2 != mScrapeIndex.end()) return &it2->second;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Per-game title override sidecar (names.json): romPath -> user-typed title.
// The override is BOTH the shown display name (all themes + recents + search +
// Info) and the scraper search query. Same atomic tmp+rename write + storage-alias
// lookup as the scrape manifest above.
// ---------------------------------------------------------------------------
void NanoMenu::loadRomNameOverrides() {
    mRomNameOverride.clear();
    mEsdeStoreNames.clear();
    mRomNamesLoadErr = false;
    const std::string namesPath = romNamesPath();
    struct EsdeSnapshot {   // in store mode, what the gamelists hold now
        NanoMenu* m;
        ~EsdeSnapshot() { if (m->esdeStoreMode()) m->mEsdeStoreNames = m->mRomNameOverride; }
    } snapshot{this};
    if (esdeStoreMode() && !esdeStoreReady()) {   // the card is out: read them when it is in
        mRomNamesLoadErr = true;
        mEsdeNamesNeedLoad = true;
        return;
    }
    // 64 MB: far more than any library's titles; a bigger file is kept and never saved over.
    njson::Value root;
    std::string note;
    switch (sdadopt::loadItems(namesPath, 64 * 1024 * 1024, time(nullptr), &root, &note)) {
        case sdadopt::Load::Read:
            break;
        case sdadopt::Load::None:                // clean start, safe to save
            return;
        case sdadopt::Load::SetAside:            // the next title typed starts a new one
            ALOGW("scraper: names.json is damaged; set aside as %s", note.c_str());
            esdeNoteWrite(namesPath);            // Nano's own change, not one made elsewhere
            return;
        case sdadopt::Load::Unread:              // the card failing, too big: keep the file, do not clobber
            mRomNamesLoadErr = true;
            ALOGW("scraper: names.json cannot be read (%s); refusing to overwrite (no data loss)", note.c_str());
            return;
    }
    const njson::Value* items = root.find("items");
    if (!items || !items->isArray()) return;
    // A game named under another id of this card (the Cube's, G2) is the game as the card is mounted
    // here; the card's own spelling wins over it. Android reads every path as it is.
    const std::string foundIn = namesPath.substr(0, namesPath.find_last_of('/'));
    for (const auto& it : items->arr) {
        if (!it.isObject()) continue;
        const std::string raw = it.getString("rom");
        std::string name = it.getString("name");
        if (raw.empty() || name.empty()) continue;
        std::string rom = nanoseam::canonicalStorePath(raw, foundIn);
        if (rom != raw && mRomNameOverride.count(rom)) continue;
        // A title changed elsewhere (ES-DE, another card's copy) is the gamelist's: the override goes.
        if (!mEsdeGlNames.empty()) {
            auto gi = mEsdeGlNames.find(esdeKey(rom));
            if (gi != mEsdeGlNames.end() && gi->second != name) continue;
        }
        mRomNameOverride[rom] = std::move(name);
    }
    ALOGD("scraper: loaded %zu name overrides", mRomNameOverride.size());
}

void NanoMenu::saveRomNameOverrides() {
    // Never clobber good on-disk data if the last load failed (see saveScrapeIndex).
    if (mRomNamesLoadErr) {
        ALOGW("scraper: NOT saving names.json - prior load failed (avoiding data loss)");
        photoShowBanner(trDyn("Save failed"));
        return;
    }
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(1);
    njson::Value items = njson::Value::makeArray();
    const std::string namesFile = romNamesPath();
    const std::string namesDir = namesFile.substr(0, namesFile.find_last_of('/'));
    for (const auto& kv : mRomNameOverride) {
        if (kv.first.empty() || kv.second.empty()) continue;
        // Prune entries whose ROM file no longer exists (skip network/content paths,
        // which stat unreliably; keep those). A stale local path just wastes a line. Only
        // with the game's folder there: a card that is out keeps its games' titles.
        bool localPath = kv.first.rfind("content://", 0) != 0
                         && kv.first.rfind("/mnt/shares/", 0) != 0;
        if (localPath) {
            // A game under another id of this card (G2) is looked for on the card as it is mounted.
            if (nanoscraper::romGone(nanoseam::canonicalStorePath(kv.first, namesDir), nanoscraper::isVolumeRoot)) continue;
        }
        njson::Value o = njson::Value::makeObject();
        o.set("rom")  = njson::Value::makeString(kv.first);
        o.set("name") = njson::Value::makeString(kv.second);
        items.arr.push_back(std::move(o));
    }
    root.set("items") = std::move(items);
    std::string text = njson::serialize(root, true);
    const std::string namesPath = romNamesPath();
    if (esdeStoreMode()) mkdir(namesPath.substr(0, namesPath.find_last_of('/')).c_str(), 0775);
    if (!nanoshared::replaceFile(namesPath, text, 0600, true)) {
        ALOGW("scraper: cannot write %s: %s", namesPath.c_str(), strerror(errno));
        photoShowBanner(trDyn("Save failed"));
        return;   // the gamelists are left too: the next save has it all
    }
    esdeNoteWrite(namesPath);
    esdeStoreSaveNames();
}

const std::string* NanoMenu::romNameOverrideFor(const std::string& romPath) {
    if (!mRomNameOverrideLoaded) { mRomNameOverrideLoaded = true; loadRomNameOverrides(); }
    if (romPath.empty()) return nullptr;
    auto it = mRomNameOverride.find(romPath);
    if (it != mRomNameOverride.end()) return &it->second;
    // Storage-alias normalization: the same internal-storage ROM can be keyed under
    // different prefixes by the scanner vs the Recently Played playlist (see
    // scrapeEntryFor). Retry each equivalent prefix so a rename resolves for recents too.
    static const char* const kAliases[] = {
        "/storage/emulated/0", "/data/media/0", "/sdcard", "/storage/self/primary" };
    std::string rest; size_t matchedLen = 0;
    for (const char* a : kAliases) {
        size_t al = strlen(a);
        if (romPath.size() > al && romPath.compare(0, al, a) == 0 && romPath[al] == '/') {
            rest = romPath.substr(al); matchedLen = al; break;
        }
    }
    if (matchedLen > 0) {
        for (const char* a : kAliases) {
            std::string alt = std::string(a) + rest;
            if (alt == romPath) continue;
            auto it2 = mRomNameOverride.find(alt);
            if (it2 != mRomNameOverride.end()) return &it2->second;
        }
    }
    return nullptr;
}

void NanoMenu::setRomNameOverride(const std::string& romPath, const std::string& name) {
    if (!mRomNameOverrideLoaded) { mRomNameOverrideLoaded = true; loadRomNameOverrides(); }
    if (romPath.empty() || name.empty()) return;
    clearRomNameOverride(romPath);   // one title a game, whatever name of the storage it was typed under
    mRomNameOverride[romPath] = name;
}

void NanoMenu::clearRomNameOverride(const std::string& romPath) {
    if (!mRomNameOverrideLoaded) { mRomNameOverrideLoaded = true; loadRomNameOverrides(); }
    if (romPath.empty()) return;
    mRomNameOverride.erase(romPath);
    // Also drop any entry stored under an equivalent storage-alias prefix, so a revert
    // does not leave a stale override the alias-aware lookup would still resolve.
    static const char* const kAliases[] = {
        "/storage/emulated/0", "/data/media/0", "/sdcard", "/storage/self/primary" };
    std::string rest; size_t matchedLen = 0;
    for (const char* a : kAliases) {
        size_t al = strlen(a);
        if (romPath.size() > al && romPath.compare(0, al, a) == 0 && romPath[al] == '/') {
            rest = romPath.substr(al); matchedLen = al; break;
        }
    }
    if (matchedLen > 0)
        for (const char* a : kAliases) {
            std::string alt = std::string(a) + rest;
            if (alt != romPath) mRomNameOverride.erase(alt);
        }
}

// ---------------------------------------------------------------------------
// Custom box art: use any user-picked image as a game's cover. Stored in the same
// cover cache + manifest the scraper writes, so every theme (XMB / DSi / Minima)
// renders it through scrapeEntryFor/romBoxartTex with no per-theme change.
// ---------------------------------------------------------------------------
void NanoMenu::boxartApplyPick(const std::string& srcFile) {
    scraperEnsureLoaded();
    mkdir(mScrapeCacheDir.c_str(), 0700);
    const std::string rom = mBoxartPickRom;
    auto refuse = [this](const char* why) {
        if (why) photoShowBanner(trDyn(why));
        mBoxartPickRom.clear(); mBoxartPickName.clear();
    };
    if (rom.empty() || srcFile.empty()) { refuse(nullptr); return; }
    // A scrape's results or a folder move would write over the pick.
    scraperBgPoll(true);
    if (mScrapeRunning) { refuse("Another copy or scrape is running"); return; }
    if (!scraperDirAvailable() || mScrapeIndexLoadErr) { refuse("Boxart folder is not available"); return; }
    // A picture Nano can show, before it takes the old cover's place.
    struct stat srcSt;
    int picW = 0, picH = 0, picN = 0;
    if (stat(srcFile.c_str(), &srcSt) != 0 || !S_ISREG(srcSt.st_mode) || srcSt.st_size > nanoimage::kMaxFileBytes ||
        !stbi_info(srcFile.c_str(), &picW, &picH, &picN) || !nanoimage::sizeOk(picW, picH)) {
        ALOGW("boxart: %s is no picture Nano can show", srcFile.c_str());
        refuse("Load failed");
        return;
    }

    // Same filename the scraper uses for a cover, so the decoder path is identical (it
    // content-sniffs, so a .png holding jpg bytes is fine). Copied beside it and renamed over any
    // existing cover; a link under any of the names is never followed (NanoSharedFiles.h).
    nanoscraper::ArtDest art;
    const std::string dest = esdeArtDest(rom, -1, &art) ? art.box : mScrapeCacheDir + "/" + nanoscraper::cacheKey(rom) + ".box.png";
    if (!art.box.empty()) {
        const std::string covers = dest.substr(0, dest.find_last_of('/'));
        for (size_t i = 1; i <= covers.size(); i++)
            if ((i == covers.size() || covers[i] == '/') && !nanoscraper::isVolumeRoot(covers.substr(0, i)))
                mkdir(covers.substr(0, i).c_str(), 0775);
    }
    if (!nanoshared::copyFile(srcFile, dest)) {
        ALOGW("boxart: %s not copied to %s: %s", srcFile.c_str(), dest.c_str(), strerror(errno));
        refuse("Copy failed.");
        return;
    }

    // Merge the manifest: set/overwrite only the cover fields, leaving any scraped
    // fanart + metadata untouched. A box-only entry is valid (saveScrapeIndex serializes
    // only non-empty fields). A game listed under another name of the same storage (a Recently
    // Played path) updates the entry the lookups find.
    std::string key = rom;
    if (!mScrapeIndex.count(rom))
        if (const ScrapeEntry* old = scrapeIndexLookup(rom))
            for (const auto& kv : mScrapeIndex)
                if (&kv.second == old) { key = kv.first; break; }
    ScrapeEntry& e = mScrapeIndex[key];
    e.box     = dest;
    e.artKept &= ~1;   // Nano's now
    e.scraper = "manual";
    e.when    = (long long)time(nullptr);
    if (e.title.empty()) e.title = mBoxartPickName;
    if (!saveScrapeIndex()) photoShowBanner(trDyn("Save failed"));
    esdeForgetGameMedia(rom);   // an Android game's icon gives way to the new cover
    mEsdeLoadedSysIdx = -1;     // the system's first picture: its layout with pictures again

    // Live refresh: drop the cached textures of the old picture (under every name of the game, and
    // the ES-DE media texture of a cover file that was overwritten) so the new one loads.
    for (auto it = mRomBoxartCache.begin(); it != mRomBoxartCache.end();) {
        if (it->first != rom && scrapeIndexLookup(it->first) != &e) { ++it; continue; }
        if (it->second.tex) glDeleteTextures(1, &it->second.tex);
        it = mRomBoxartCache.erase(it);
    }
    auto t = mEsdeTexCache.find(dest);
    if (t != mEsdeTexCache.end()) {
        if (t->second) glDeleteTextures(1, &t->second);
        mEsdeTexCache.erase(t);
    }
    mEsdePngDims.erase(dest);
    esdeArtForget(dest);
    mDisplayDirty = true;
    mBoxartPickRom.clear();
    mBoxartPickName.clear();
}

// Remove a game's custom (or scraped) cover: delete the cover file, drop it from the
// manifest (erasing the whole entry only when nothing else is left), and free the live
// texture so the generic cartridge icon returns immediately.
void NanoMenu::scraperUnlinkArt(const std::string& path) const {
    if (path.empty() || path.find("/../") != std::string::npos || !nanoscraper::isPictureName(path)) return;
    for (const std::string& dir : {mScrapeCacheDir, std::string(kScrapeDefaultDir), esdeDataDir() + "/downloaded_media"})
        if (dir.size() > 1 && path.compare(0, dir.size() + 1, dir + "/") == 0) { unlink(path.c_str()); return; }
    ALOGW("scraper: %s is outside the art folders; left there", path.c_str());
}

// Deletes these pictures, but one the index still names for another game: two files of one name
// (Game.zip, Game.7z) share a cover in the ES-DE folder.
void NanoMenu::scraperUnlinkUnused(std::set<std::string> files) const {
    for (const auto& kv : mScrapeIndex) {
        if (files.empty()) return;
        files.erase(kv.second.box);
        files.erase(kv.second.fan);
    }
    for (const auto& f : files) scraperUnlinkArt(f);
}

void NanoMenu::resetBoxart(const std::string& romPath) {
    if (romPath.empty()) return;
    if (scraperRefuseWhileBusy()) return;   // a scrape would write the art back
    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        photoShowBanner(trDyn("Boxart folder is not available"));
        return;
    }
    // The game may be listed under another name of the same storage (a Recently Played path):
    // act on the entry the lookups find, and drop its cached textures under every name.
    const ScrapeEntry* old = scrapeIndexLookup(romPath);
    for (auto it = mRomBoxartCache.begin(); it != mRomBoxartCache.end();) {
        if (it->first != romPath && (!old || scrapeIndexLookup(it->first) != old)) { ++it; continue; }
        if (it->second.tex) glDeleteTextures(1, &it->second.tex);
        it = mRomBoxartCache.erase(it);
    }
    auto mi = mScrapeIndex.end();
    for (auto i = mScrapeIndex.begin(); old && i != mScrapeIndex.end(); ++i)
        if (&i->second == old) { mi = i; break; }
    if (mi != mScrapeIndex.end()) {
        ScrapeEntry& e = mi->second;
        std::set<std::string> gone;
        if (!(e.artKept & 1)) gone.insert(e.box);   // a picture the ES-DE folder had stays
        e.artKept &= ~1;
        e.box.clear();
        nanoscraper::forgetSearch(!e.fan.empty(), &e.search, &e.artLater);   // its name may have found the wrong game
        // Nothing else worth keeping (no fanart, no metadata) -> drop the entry entirely.
        if (e.fan.empty() && e.synopsis.empty() && e.genre.empty() && e.players.empty()
            && e.rating.empty() && e.releaseDate.empty() && e.developer.empty()
            && e.publisher.empty())
            mScrapeIndex.erase(mi);
        // The index first: a cover it still names is never deleted.
        if (saveScrapeIndex()) scraperUnlinkUnused(std::move(gone));
        else photoShowBanner(trDyn("Save failed"));
    }
    esdeForgetGameMedia(romPath);   // an Android game's icon shows again
    mDisplayDirty = true;
}

bool NanoMenu::scraperBoxartEnabled() {
    return property_get_bool("persist.gammaos.scraper.boxart", true);
}

// GL-free half of the decode: stb_image load + nearest-downscale to a tightly
// packed RGBA buffer. Safe on the async worker thread (no GL). maxDim>0 bounds the
// long side. *outAR = the TRUE source aspect (width/height).
bool NanoMenu::scraperDecodeRGBACpu(const std::string& path, int maxDim, int* outW,
                                    int* outH, float* outAR, std::vector<uint8_t>& out) {
    int w = 0, h = 0;
    stbi_uc* d = nanoimage::loadRgba(path.c_str(), &w, &h);
    if (!d) return false;
    if (outAR) *outAR = (float)w / (float)h;
    int sw = w, sh = h;
    int longSide = w > h ? w : h;
    if (maxDim > 0 && longSide > maxDim) {
        float s = (float)maxDim / (float)longSide;
        int tw = (int)(w * s + 0.5f), th = (int)(h * s + 0.5f);
        if (tw < 1) tw = 1; if (th < 1) th = 1;
        out.resize((size_t)tw * th * 4);
        for (int y = 0; y < th; y++) {
            int sy = (int)(((float)y + 0.5f) / th * h); if (sy >= h) sy = h - 1;
            for (int x = 0; x < tw; x++) {
                int sx = (int)(((float)x + 0.5f) / tw * w); if (sx >= w) sx = w - 1;
                memcpy(&out[((size_t)y * tw + x) * 4], &d[((size_t)sy * w + sx) * 4], 4);
            }
        }
        sw = tw; sh = th;
    } else {
        out.resize((size_t)w * h * 4);
        memcpy(out.data(), d, out.size());
    }
    stbi_image_free(d);
    if (outW) *outW = sw; if (outH) *outH = sh;
    return true;
}

// Upload a packed RGBA buffer to a GL texture (render thread only).
static GLuint saUploadRGBA(const uint8_t* px, int w, int h,
                           GLenum minFilter = GL_LINEAR, GLenum magFilter = GL_LINEAR) {
    if (!px || w <= 0 || h <= 0) return 0;
    GLuint t = 0; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

// Synchronous decode-to-GL (kept for any inline use; the three hot art sites now go
// through the async worker below). Render thread only.
GLuint NanoMenu::scraperDecodeTex(const std::string& path, int maxDim, float* outAR) {
    int w = 0, h = 0; std::vector<uint8_t> px;
    if (!scraperDecodeRGBACpu(path, maxDim, &w, &h, outAR, px)) return 0;
    return saUploadRGBA(px.data(), w, h);
}

// ---- async scraper-art decode worker (mirrors the photo-viewer pattern) --------
static std::string saTagKey(int target, const std::string& path) {
    return std::string(1, (char)('0' + target)) + "|" + path;
}

void NanoMenu::saStartArtWorker() {
    if (mSaDecStarted.load()) return;
    mSaDecStop.store(false);
    mSaDecThread = std::thread([this] { saArtThreadFunc(); });
    mSaDecStarted.store(true);
}

void NanoMenu::saStopArtWorker() {
    if (!mSaDecStarted.load()) return;
    mSaDecStop.store(true);
    mSaDecCv.notify_all();
    if (mSaDecThread.joinable()) mSaDecThread.join();
    mSaDecStarted.store(false);
    mSaDecGen.fetch_add(1);                   // drop any in-flight/finished results
    std::lock_guard<std::mutex> lk(mSaDecMutex);
    mSaDecQueue.clear(); mSaDecDone.clear(); mSaDecInFlight.clear(); mSaDecFailed.clear();
}

// Worker: pop a request, decode RGBA off-thread (NO GL), publish for the drain.
void NanoMenu::saArtThreadFunc() {
    for (;;) {
        SaDecReq req;
        {
            std::unique_lock<std::mutex> lk(mSaDecMutex);
            mSaDecCv.wait(lk, [&] { return mSaDecStop.load() || !mSaDecQueue.empty(); });
            if (mSaDecStop.load()) return;
            req = mSaDecQueue.front(); mSaDecQueue.pop_front();
        }
        if (req.gen != mSaDecGen.load()) {    // stale (left Game / reopened)
            std::lock_guard<std::mutex> lk(mSaDecMutex);
            mSaDecInFlight.erase(saTagKey(req.target, req.path));
            continue;
        }
        SaDecRes res; res.path = req.path; res.target = req.target; res.key = req.key; res.gen = req.gen;
        bool ok = scraperDecodeRGBACpu(req.path, req.maxDim, &res.w, &res.h, &res.ar, res.px);
        // A PICO-8 cart picture is 160x205: the cartridge frame, the title, and the game's
        // 128x128 label at (16,24). The label is the game's own art, so that is the cover.
        if (ok && req.target == SA_CART_BOX && res.w == 160 && res.h == 205) {
            const int L = kCartLabelPx, ox = 16, oy = 24;
            std::vector<uint8_t> lab((size_t)L * L * 4);
            for (int y = 0; y < L; y++)
                memcpy(&lab[(size_t)y * L * 4], &res.px[((size_t)(oy + y) * res.w + ox) * 4], (size_t)L * 4);
            res.px.swap(lab); res.w = res.h = L; res.ar = 1.0f;
        }
        std::lock_guard<std::mutex> lk(mSaDecMutex);
        mSaDecInFlight.erase(saTagKey(req.target, req.path));
        if (req.gen == mSaDecGen.load()) {
            if (ok) mSaDecDone.push_back(std::move(res));
            else mSaDecFailed[saTagKey(req.target, req.path)] = android::uptimeMillis();
        }
        FrameFlag::wake();   // uploaded on the next frame
    }
}

void NanoMenu::saRequestArt(const std::string& path, int maxDim, int target, const std::string& key) {
    if (path.empty()) return;
    saStartArtWorker();
    {
        std::lock_guard<std::mutex> lk(mSaDecMutex);
        std::string tk = saTagKey(target, path);
        if (mSaDecInFlight.count(tk)) return;     // already queued / decoding
        // A file that did not decode is asked for in every frame: not read again for half a minute.
        const auto failed = mSaDecFailed.find(tk);
        if (failed != mSaDecFailed.end()) {
            if (android::uptimeMillis() - failed->second < 30000) return;
            mSaDecFailed.erase(failed);
        }
        mSaDecInFlight.insert(tk);
        SaDecReq r; r.path = path; r.maxDim = maxDim; r.target = target; r.key = key; r.gen = mSaDecGen.load();
        mSaDecQueue.push_back(std::move(r));
    }
    mSaDecCv.notify_one();
}

bool NanoMenu::saArtPending(int target, const std::string& path) {
    std::lock_guard<std::mutex> lk(mSaDecMutex);
    return mSaDecInFlight.count(saTagKey(target, path)) != 0 ||
           std::any_of(mSaDecDone.begin(), mSaDecDone.end(),
                       [&](const SaDecRes& r) { return r.target == target && r.path == path; });
}

// What a ROM scan found (render thread). A game whose pictures are new, changed or gone (PortMaster
// installed, updated or removed it) drops what was cached of the old ones; the next draw asks again.
void NanoMenu::platformArtAdopt(int sysIdx, PlatformArtMap found) {
    bool changed = false;
    for (auto& kv : found) {
        const auto [it, fresh] = mPlatformArt.try_emplace(kv.first);
        if (!fresh && it->second == kv.second) continue;
        changed = true;
        for (const std::string& f : {it->second.own.cover, it->second.own.screenshot}) {
            if (f.empty()) continue;
            {   // half written at the last look, say: read again at once, not in half a minute
                std::lock_guard<std::mutex> lk(mSaDecMutex);
                mSaDecFailed.erase(saTagKey(SA_BOX, f));
            }
            auto t = mEsdeTexCache.find(f);
            if (t != mEsdeTexCache.end()) {
                if (t->second) glDeleteTextures(1, &t->second);
                mEsdeTexCache.erase(t);
            }
            mEsdePngDims.erase(f);
            esdeArtForget(f);
        }
        it->second = std::move(kv.second);
        const auto box = mRomBoxartCache.find(kv.first);
        if (box != mRomBoxartCache.end()) {
            if (box->second.tex) glDeleteTextures(1, &box->second.tex);
            mRomBoxartCache.erase(box);
        }
        esdeForgetGameMedia(kv.first);
    }
    if (!changed) return;
    if (mEsdeLoadedSysIdx == sysIdx) mEsdeLoadedSysIdx = -1;   // the system's first pictures: its layout with pictures
    mDisplayDirty = true;
}

// Render thread: upload any finished CPU decodes to GL and route each to its target.
void NanoMenu::saDrainArt() {
    std::vector<SaDecRes> done;
    { std::lock_guard<std::mutex> lk(mSaDecMutex); if (mSaDecDone.empty()) return; done.swap(mSaDecDone); }
    uint64_t gen = mSaDecGen.load();
    std::set<std::string> landed;   // the cover files uploaded now
    for (auto& r : done) {
        if (r.gen != gen) continue;
        // A cover dropped from the cache while it decoded is not wanted any more.
        if ((r.target == SA_BOX || r.target == SA_CART_BOX) && !mRomBoxartCache.count(r.key)) continue;
        // Fan art (the full-frame hover / dialog background) uses NEAREST so the
        // upscale to fill the frame stays crisp instead of a soft bilinear blur; the
        // small boxart column covers keep LINEAR (NEAREST would alias thumbnails).
        bool fan = (r.target == SA_CINFO_FAN || r.target == SA_DLG_FAN || r.target == SA_NDS_FAN
                    || r.target == SA_CART_BOX);   // cart labels are pixel art: NEAREST too
        GLuint tex = fan ? saUploadRGBA(r.px.data(), r.w, r.h, GL_NEAREST, GL_NEAREST)
                         : saUploadRGBA(r.px.data(), r.w, r.h);
        if (!tex) continue;
        switch (r.target) {
            case SA_BOX:
            case SA_CART_BOX: {
                BoxTex& bt = mRomBoxartCache[r.key];
                if (bt.tex) glDeleteTextures(1, &bt.tex);
                bt.tex = tex; bt.ar = r.ar; bt.bytes = (size_t)r.w * r.h * 4;
                bt.pixel = (r.target == SA_CART_BOX && r.w == kCartLabelPx && r.h == kCartLabelPx);
                landed.insert(r.path);
                break;
            }
            case SA_CINFO_FAN:
                if (mFanartPath == r.path) {
                    if (mFanartTex) glDeleteTextures(1, &mFanartTex);
                    mFanartTex = tex; mFanartTexW = r.w; mFanartTexH = r.h;
                } else glDeleteTextures(1, &tex);
                break;
            case SA_NDS_FAN:
                // DSi top-screen preview fanart (#66): keep only if it is still the focus.
                if (mNdsFanPath == r.path) {
                    if (mNdsFanTex) glDeleteTextures(1, &mNdsFanTex);
                    mNdsFanTex = tex; mNdsFanW = r.w; mNdsFanH = r.h;
                } else glDeleteTextures(1, &tex);
                break;
            case SA_DLG_FAN:
                if (mPs3DlgRomInfo && mPs3DlgPendingFan == r.path) {
                    if (mPs3DlgFanTex) glDeleteTextures(1, &mPs3DlgFanTex);
                    mPs3DlgFanTex = tex; mPs3DlgFanW = r.w; mPs3DlgFanH = r.h;
                } else glDeleteTextures(1, &tex);
                break;
            case SA_DLG_BOX:
                if (mPs3DlgRomInfo && mPs3DlgPendingBox == r.path) {
                    if (mPs3DlgBoxTex) glDeleteTextures(1, &mPs3DlgBoxTex);
                    mPs3DlgBoxTex = tex; mPs3DlgBoxW = r.w; mPs3DlgBoxH = r.h;
                } else glDeleteTextures(1, &tex);
                break;
            default: glDeleteTextures(1, &tex); break;
        }
    }
    // Another game with the same cover file asked while it decoded and got no decode of its own: its
    // empty placeholder goes, so the next draw asks for it.
    if (landed.empty()) return;
    for (auto it = mRomBoxartCache.begin(); it != mRomBoxartCache.end();) {
        const ScrapeEntry* e = it->second.tex ? nullptr : scrapeEntryFor(it->first);   // ports share a picture too
        it = e && landed.count(e->box) ? mRomBoxartCache.erase(it) : std::next(it);
    }
}

// Lazy per-ROM cover texture. The decode is now ASYNC (saRequestArt): the first
// call enqueues the cover and inserts a 0-texture placeholder so the column draws
// the generic cartridge icon until the worker finishes; saDrainArt fills the entry
// in and the cover appears the next frame. Render thread (drawList). Freed by
// scraperFreeBoxart().
GLuint NanoMenu::romBoxartTex(const std::string& romPath, float* outAR) {
    auto it = mRomBoxartCache.find(romPath);
    if (it != mRomBoxartCache.end()) {
        it->second.used = ++mBoxartUseClock;
        if (outAR) *outAR = it->second.ar;
        return it->second.tex;
    }
    // The ES-DE theme draws covers far larger than the XMB's icons, so it decodes them at screen
    // size and, when the cache is full, drops the least recently drawn quarter rather than all of
    // them (a dense grid draws more covers than a wipe-everything cache could hold).
    const bool esde = mEsdeTheme || mEsdeSettingsMinima;
    // Covers drawn in this frame or the last are never dropped, so a grid showing more than the
    // cap lets the cache grow past it rather than churn. Queued decodes for dropped covers are
    // cancelled. The cache is held to 96 covers and 64 MB.
    size_t boxBytes = 0;
    if (esde) for (const auto& kv : mRomBoxartCache) boxBytes += kv.second.bytes;
    if (esde && (mRomBoxartCache.size() >= 96 || boxBytes > (64u << 20))) {
        std::vector<std::pair<uint64_t, std::string>> byUse;
        byUse.reserve(mRomBoxartCache.size());
        for (const auto& kv : mRomBoxartCache)
            if (kv.second.used <= mBoxartPrevFrameClock) byUse.push_back({kv.second.used, kv.first});
        std::sort(byUse.begin(), byUse.end());
        std::set<std::string> evicted;
        const size_t drop = mRomBoxartCache.size() / 4;
        for (size_t k = 0; k < byUse.size() && k < drop; k++) {
            auto ev = mRomBoxartCache.find(byUse[k].second);
            if (ev->second.tex) glDeleteTextures(1, &ev->second.tex);
            mRomBoxartCache.erase(ev);
            evicted.insert(byUse[k].second);
        }
        if (!evicted.empty()) {
            std::lock_guard<std::mutex> lk(mSaDecMutex);
            for (auto q = mSaDecQueue.begin(); q != mSaDecQueue.end();) {
                if ((q->target == SA_BOX || q->target == SA_CART_BOX) && evicted.count(q->key)) {
                    mSaDecInFlight.erase(saTagKey(q->target, q->path));
                    q = mSaDecQueue.erase(q);
                } else {
                    ++q;
                }
            }
        }
    }
    // Backstop FIRST (before enqueueing) so the just-queued request is not wiped:
    // if the cache grows large (browsing many systems without leaving Game), free it
    // all + stop the worker, then re-request lazily. Normal lifecycle = leave-Game.
    if (!esde && mRomBoxartCache.size() >= 96) scraperFreeBoxart();
    if (romUsesCartArt(romPath)) {
        saRequestArt(romPath, 0, SA_CART_BOX, romPath);    // full size: the label is cropped from it
    } else {
        const ScrapeEntry* e = scrapeEntryFor(romPath);
        std::string box = e ? e->box : std::string();
        if (box.empty() && romPath.size() > 4 && romPath.compare(romPath.size() - 4, 4, ".app") == 0) {
            // An Android game with no cover of Nano's: ES-DE's, else the icon the Android Games helper
            // saved. Either may have arrived since the last look.
            esdeForgetGameMedia(romPath);
            box = esdeGameMediaPath(romPath, "cover");
            if (box.empty()) box = androidGameIcon(romPath, "cover");
        }
        if (!box.empty()) saRequestArt(box, esde ? std::min(720, std::min(mWidth, mHeight)) : 256, SA_BOX, romPath);
    }
    mRomBoxartCache[romPath].used = ++mBoxartUseClock;   // tex=0 placeholder; drain fills it
    if (outAR) *outAR = 1.0f;
    return 0;
}

// Per-frame scraper-art lifecycle, shared by the XMB (renderPs3Xmb) and the DSi theme
// (renderNds*). Caches the boxart toggle (drawList / the DSi tiles read it per visible
// ROM), frees all cover/fanart GL + joins the decode worker whenever the Game category
// is not active (so nothing lingers when not browsing games; it reloads lazily from the
// disk cache on return), and uploads any finished async art decodes to GL on the render
// thread. MUST be called once per frame from whichever theme render path is live, or
// async covers never land (the DSi bug: renderPs3Xmb was the only caller of saDrainArt).
// Live reload from disk without a Nano restart. An external editor (the PC
// GammaOS Boxart Tool) rewrites index.json/names.json out-of-process, then bumps
// sys.gammaos.nano.scrape_reload with a fresh token. We notice the token change
// here on the render thread (GL context live), reload both sidecars, drop every
// cached cover/fanart texture so the new art re-decodes, re-apply the title
// overrides, and echo the token back on sys.gammaos.nano.scrape_reload_ack so the
// tool knows the reload landed (and can skip the heavier ctl.restart fallback).
void NanoMenu::scraperPollReload() {
    char tok[PROPERTY_VALUE_MAX] = {};
    if (property_get("sys.gammaos.nano.scrape_reload", tok, "") <= 0 || !tok[0]) return;
    if (mScrapeReloadToken == tok) return;         // already handled this token
    mScrapeReloadToken = tok;
    scraperReloadFromDisk();
    property_set("sys.gammaos.nano.scrape_reload_ack", tok);
    ALOGD("scraper: live-reloaded index/names (token %s), %zu entries", tok, mScrapeIndex.size());
}

void NanoMenu::scraperReloadFromDisk() {
    // Reload the manifest + name overrides from disk. loadScrapeIndex clears and
    // refills mScrapeIndex (and honours the no-data-loss guard on a bad file).
    mScrapeIndexLoaded = true;                      // keep the loaded-guard satisfied
    loadScrapeIndex();
    loadRomNameOverrides();
    mScrapeIndexDirty = false;

    // Drop all live scraper textures so covers/fanart re-decode from the new files.
    scraperFreeBoxart();
    if (mPs3DlgBoxTex) { glDeleteTextures(1, &mPs3DlgBoxTex); mPs3DlgBoxTex = 0; mPs3DlgBoxW = mPs3DlgBoxH = 0; }
    if (mPs3DlgFanTex) { glDeleteTextures(1, &mPs3DlgFanTex); mPs3DlgFanTex = 0; }

    // Re-apply titles so renamed/newly-scraped games show their name immediately.
    for (int i = 0; i < (int)mXmbSystems.size(); i++) resortGames(i);
    applyRomNameOverridesToRecents();
    mPs3CatsStale = true;
    mDisplayDirty = true;
}

void NanoMenu::scraperArtTick() {
    mBoxartPrevFrameClock = mBoxartFrameClock;
    mBoxartFrameClock = mBoxartUseClock;
    mEsdeArtUse.frame();
    mScrapeBoxartOn = scraperBoxartEnabled();
    mNdsTileIcon = mNdsTheme && property_get_bool("persist.gammaos.nano.nds.tileicon", false);
    // The ES-DE theme browses games through its own selection (not the shared mPs3CatIdx
    // category rail), so keep boxart alive whenever it is active; otherwise a per-frame
    // free/rebuild would thrash the decode worker and the cover would never land.
    bool inGame = mEsdeTheme || mEsdeSettingsMinima ||
                  (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                   && mPs3Cats[mPs3CatIdx].name == "Game");
    if (!inGame && (!mRomBoxartCache.empty() || mFanartTex || mNdsFanTex || mSaDecStarted.load()))
        scraperFreeBoxart();
    saDrainArt();
    ndsBannerTick();
}

void NanoMenu::scraperFreeBoxart() {
    saStopArtWorker();                          // join the worker so nothing runs at idle
    for (auto& kv : mRomBoxartCache)
        if (kv.second.tex) glDeleteTextures(1, &kv.second.tex);
    mRomBoxartCache.clear();
    // Also drop the hover-fanart texture (Phase 4) so no scraper GL lingers.
    if (mFanartTex) { glDeleteTextures(1, &mFanartTex); mFanartTex = 0; }
    mFanartPath.clear(); mFanartTexW = mFanartTexH = 0;
    // DSi top-screen preview fanart (#66) shares the Game-category lifecycle.
    if (mNdsFanTex) { glDeleteTextures(1, &mNdsFanTex); mNdsFanTex = 0; }
    mNdsFanPath.clear(); mNdsFanW = mNdsFanH = 0;
    // The cinfo "shown" alias may point at the fanart we just freed; clear it so the
    // hover-bg fade-out never reads a dangling texture after leaving Game.
    mCinfoShownTex = 0; mCinfoShownW = mCinfoShownH = 0;
}
bool NanoMenu::scraperFanartEnabled() {
    return property_get_bool("persist.gammaos.scraper.fanart", true);
}

// ---------------------------------------------------------------------------
// Boxart folder lifecycle (render thread, once a second). A custom folder on the SD card is
// not there at boot (vold mounts the card well after the home is up) and can be pulled or
// re-inserted at any time. Load the manifest the moment the folder appears, drop every entry
// and live texture the moment it is gone (so nothing is written to a vanished card and the
// generic icons return), and pick up a folder change made by the other nano process.
// ---------------------------------------------------------------------------
void NanoMenu::scraperStorageTick() {
    const int64_t now = android::uptimeMillis();
    if (now - mScrapeDirPollMs < 1000) return;
    mScrapeDirPollMs = now;
    scraperEnsureLoaded();
    if (!mScrapeMoveDst.empty()) return;            // a relocation owns the folder until it lands
    const std::string before = mScrapeCacheDir;
    scraperRefreshDir();
    const bool dirChanged = (mScrapeCacheDir != before);
    const bool avail = scraperDirAvailable();
    if (!dirChanged && avail == mScrapeDirAvail) return;
    mScrapeDirAvail = avail;
    if (avail) {
        mkdir(mScrapeCacheDir.c_str(), 0700);
        loadScrapeIndex();
        ALOGI("scraper: boxart folder %s available, %zu entries", mScrapeCacheDir.c_str(), mScrapeIndex.size());
    } else {
        mScrapeIndex.clear();
        mScrapeIndexLoadErr = true;                 // refuse saves until the folder is back
        ALOGI("scraper: boxart folder %s unmounted, art hidden until it returns", mScrapeCacheDir.c_str());
    }
    scraperFreeBoxart();
    if (mPs3DlgBoxTex) { glDeleteTextures(1, &mPs3DlgBoxTex); mPs3DlgBoxTex = 0; mPs3DlgBoxW = mPs3DlgBoxH = 0; }
    if (mPs3DlgFanTex) { glDeleteTextures(1, &mPs3DlgFanTex); mPs3DlgFanTex = 0; }
    for (int i = 0; i < (int)mXmbSystems.size(); i++) resortGames(i);
    applyRomNameOverridesToRecents();
    mPs3CatsStale = true;
    mDisplayDirty = true;
}

// Settings > Boxart Scraper > Boxart Folder (folder-picker target 7). Validates the folder like
// a data folder (created if missing, must be writable), then moves every cover and
// fanart file the manifest knows about from the current folder on a worker thread behind the
// scraper progress modal; scraperDrainResults switches the live folder + property when it is
// done. Empty / "@default" (the "Use Default Folder" row) moves everything back to internal.
void NanoMenu::boxartFolderSelect(const std::string& path) {
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == GS_FOLDERBROWSE) mPs3Stack.pop_back();
    mDisplayDirty = true;
    if (esdeStoreMode()) {   // the ES-DE folder on the card holds the art
        photoShowBanner(trDyn("Box art is kept in the ES-DE folder on the microSD card."));
        return;
    }
    scraperEnsureLoaded();
    std::string dst = (path.empty() || path == "@default") ? std::string(kScrapeDefaultDir) : path;
    while (dst.size() > 1 && dst.back() == '/') dst.pop_back();
    // Remembered in a property, which holds no longer value: the folder would be lost at the next look.
    if (dst.size() >= PROPERTY_VALUE_MAX) { photoShowBanner(trDyn("The path is too long.")); return; }
    if (dst == mScrapeCacheDir) { photoShowBanner(trDyn("Boxart folder unchanged")); return; }
    if (mScrapeRunning || !mScrapeMoveDst.empty()) { photoShowBanner(trDyn("Scraper is busy")); return; }
    struct stat st = {};
    if (stat(dst.c_str(), &st) != 0) ::mkdir(dst.c_str(), 0775);
    if (stat(dst.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || access(dst.c_str(), W_OK) != 0) {
        photoShowBanner(trDyn("Boxart folder: not writable"));
        ALOGW("scraper: boxart folder %s rejected: %s", dst.c_str(), strerror(errno));
        return;
    }
    // The current folder may be unreachable (card pulled): nothing to move, just switch. The
    // manifest is reloaded from the new folder (empty or whatever it already holds).
    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        mScrapeCacheDir = dst;
        property_set("persist.gammaos.scraper.dir", dst == kScrapeDefaultDir ? "" : dst.c_str());
        mScrapeDirAvail = true;
        loadScrapeIndex();
        scraperFreeBoxart();
        mPs3CatsStale = true;
        photoShowBanner(trDyn("Boxart folder set"));
        ALOGI("scraper: boxart folder -> %s (previous folder unavailable, nothing moved)", dst.c_str());
        return;
    }
    // Snapshot the entries whose files live in the current folder; the worker never touches
    // mScrapeIndex. Entries elsewhere (a manual cover picked from another path) stay as they are.
    std::vector<std::pair<std::string, ScrapeEntry>> entries;
    const std::string prefix = mScrapeCacheDir + "/";
    for (const auto& kv : mScrapeIndex) {
        const bool boxHere = kv.second.box.compare(0, prefix.size(), prefix) == 0;
        const bool fanHere = kv.second.fan.compare(0, prefix.size(), prefix) == 0;
        if (boxHere || fanHere) entries.push_back(kv);
    }
    int files = 0;   // those moveOne counts
    for (const auto& e : entries)
        for (const std::string& f : {e.second.box, e.second.fan}) files += f.compare(0, prefix.size(), prefix) == 0;
    mScrapeMoveSrc = mScrapeCacheDir;
    mScrapeMoveDst = dst;
    mScrapeMoveMode = true; mScrapeCopyMode = false;
    mScrapeProgActive = true;
    mScrapeDoneFlag = false;
    mScrapeCancel = false;
    mScrapeError.clear();
    mScrapeStatus.clear();
    mScrapeDone = 0; mScrapeHits = 0; mScrapeFail = 0;
    mScrapeTotal = files;
    mScrapeRunning = true;
    ALOGI("scraper: moving %d files (%zu games) %s -> %s", files, entries.size(), mScrapeMoveSrc.c_str(), dst.c_str());
    std::thread(&NanoMenu::scrapeMoveThreadFunc, this, std::move(entries), mScrapeMoveSrc, dst).detach();
}

void NanoMenu::scrapeMoveThreadFunc(std::vector<std::pair<std::string, ScrapeEntry>> entries,
                                    std::string src, std::string dst) {
    const std::string prefix = src + "/";
    // Room on the new folder's drive, before anything moves. Files go one at a time (renamed, or
    // copied then deleted), so on the same storage only the largest one needs room; on another
    // drive all of them do. Compared through the backing paths: /storage/emulated/0 is /data's.
    {
        std::string dir = rawStoragePath(dst);
        struct stat dirSt;
        while (dir.size() > 1 && stat(dir.c_str(), &dirSt) != 0) dir = dir.substr(0, dir.find_last_of('/'));
        struct statvfs vfs;
        if (dir.size() > 1 && statvfs(dir.c_str(), &vfs) == 0) {
            const uint64_t cluster = vfs.f_bsize ? (uint64_t)vfs.f_bsize : 4096;
            uint64_t want = 8ull * 1024 * 1024, largest = 0;
            auto add = [&](const std::string& p) {
                struct stat st;
                if (p.empty() || p.compare(0, prefix.size(), prefix) != 0 || stat(rawStoragePath(p).c_str(), &st) != 0) return;
                const uint64_t size = ((uint64_t)st.st_size + cluster - 1) / cluster * cluster;
                if (st.st_dev != dirSt.st_dev) want += size;
                else largest = std::max(largest, size);
            };
            for (const auto& e : entries) { add(e.second.box); add(e.second.fan); }
            want += largest;
            const uint64_t avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
            if (want > avail) {
                ALOGW("scraper: move to %s needs %llu bytes, %llu free", dst.c_str(),
                      (unsigned long long)want, (unsigned long long)avail);
                char buf[256];
                snprintf(buf, sizeof(buf), trDyn("Not enough space: %.1f MB needed, %.1f MB free. Nothing was moved."),
                         want / 1048576.0, avail / 1048576.0);
                std::lock_guard<std::mutex> lk(mScrapeMutex);
                mScrapeMoveNoRoom = true;
                mScrapeFail++;
                mScrapeError = buf;
                mScrapeRunning = false;
                mScrapeDoneFlag = true; FrameFlag::wake();
                return;
            }
        }
    }
    auto moveOne = [&](std::string& p) {
        if (p.empty() || p.compare(0, prefix.size(), prefix) != 0) return;
        const std::string np = dst + p.substr(src.size());
        struct stat st;
        bool ok;
        if (stat(p.c_str(), &st) != 0) ok = (stat(np.c_str(), &st) == 0 && S_ISREG(st.st_mode));   // already there (retry)
        else ok = nanoshared::moveFile(p, np);
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapeDone++; FrameFlag::wakeThrottled();
        if (ok) { mScrapeHits++; p = np; }
        else { mScrapeFail++; if (mScrapeError.empty()) mScrapeError = trDyn("Some files could not be moved."); }
    };
    for (auto& e : entries) {
        {
            std::lock_guard<std::mutex> lk(mScrapeMutex);
            if (mScrapeCancel) break;
            mScrapeStatus = e.second.title.empty() ? e.first : e.second.title;
        }
        moveOne(e.second.box);
        moveOne(e.second.fan);
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapePending.emplace_back(e.first, e.second);
    }
    std::lock_guard<std::mutex> lk(mScrapeMutex);
    mScrapeRunning = false;
    mScrapeDoneFlag = true; FrameFlag::wake();
}

// Game Systems editor > Clear Boxart: delete the covers, fanart and manifest entries of every
// game in the system (the storage-alias twins too, like clearRomNameOverride), then free the
// live textures so the generic icons come back at once. Title overrides are not touched.
void NanoMenu::gsClearSystemArt(int sysIdx) {
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    if (scraperRefuseWhileBusy()) return;   // a scrape would write the art back
    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        photoShowBanner(trDyn("Boxart folder is not available"));
        return;
    }
    static const char* const kAliases[] = {
        "/storage/emulated/0", "/data/media/0", "/sdcard", "/storage/self/primary" };
    int cleared = 0;
    std::set<std::string> gone;
    auto dropEntry = [&](const std::string& key) {
        auto it = mScrapeIndex.find(key);
        if (it == mScrapeIndex.end()) return;
        // A picture the ES-DE folder already had stays (only the entry goes).
        if (!(it->second.artKept & 1)) gone.insert(it->second.box);
        if (!(it->second.artKept & 2)) gone.insert(it->second.fan);
        mScrapeIndex.erase(it);
        cleared++;
    };
    for (const std::string& rom : mXmbSystems[sysIdx].roms) {
        dropEntry(rom);
        for (const char* a : kAliases) {
            size_t al = strlen(a);
            if (rom.size() > al && rom.compare(0, al, a) == 0 && rom[al] == '/') {
                for (const char* b : kAliases) { std::string alt = std::string(b) + rom.substr(al); if (alt != rom) dropEntry(alt); }
                break;
            }
        }
        // A cover file may exist without a manifest entry (interrupted scrape); remove it too.
        gone.insert(mScrapeCacheDir + "/" + nanoscraper::cacheKey(rom) + ".box.png");
        gone.insert(mScrapeCacheDir + "/" + nanoscraper::cacheKey(rom) + ".fan.jpg");
    }
    const bool saved = saveScrapeIndex();   // the index first: a picture it still names is never deleted
    if (saved) scraperUnlinkUnused(std::move(gone));
    scraperFreeBoxart();
    if (mPs3DlgBoxTex) { glDeleteTextures(1, &mPs3DlgBoxTex); mPs3DlgBoxTex = 0; mPs3DlgBoxW = mPs3DlgBoxH = 0; }
    if (mPs3DlgFanTex) { glDeleteTextures(1, &mPs3DlgFanTex); mPs3DlgFanTex = 0; }
    // Scraped titles came from the manifest; rebuild the display names from filenames/overrides.
    for (int i = 0; i < (int)mXmbSystems.size(); i++) resortGames(i);
    applyRomNameOverridesToRecents();
    mPs3CatsStale = true;
    mDisplayDirty = true;
    char msg[160];
    snprintf(msg, sizeof(msg), cleared == 1 ? trDyn("Cleared boxart for %d game") : trDyn("Cleared boxart for %d games"), cleared);
    photoShowBanner(saved ? msg : trDyn("Save failed"));
    ALOGI("scraper: cleared art for %d games in %s", cleared, mXmbSystems[sysIdx].name.c_str());
}

// ---------------------------------------------------------------------------
// Per-system credential / engine resolution (global Settings + per-system
// override). Empty per-system fields inherit the global value.
// ---------------------------------------------------------------------------
nanoscraper::Credentials NanoMenu::scraperCredsFor(int sysIdx) {
    nanoscraper::Credentials c = nanoscraper::globalCredentials();
    if (sysIdx >= 0 && sysIdx < (int)mXmbSystems.size()) {
        const XmbSystem& s = mXmbSystems[sysIdx];
        if (!s.scrapeUser.empty()) c.ssUser = s.scrapeUser;   // account override
        if (!s.scrapePass.empty()) c.ssPass = s.scrapePass;
        if (!s.scrapeKey.empty())  c.tgdbKey = s.scrapeKey;
    }
    return c;
}

// Why nothing could be scraped for want of credentials: ScreenScraper answers no software without
// developer credentials, which a build from the public source does not include (see
// NanoScraperDevCreds.h); a user account does not replace them. TheGamesDB needs an API key.
std::string NanoMenu::scraperMissingCredsMsg(bool needSsDev, bool needTgdb) {
    if (!needSsDev && !needTgdb) return trDyn("Scraping is off for these systems.");
    if (needSsDev && needTgdb)
        return trDyn("This build has no ScreenScraper developer credentials, and TheGamesDB needs an API key (Boxart Scraper settings).");
    return needSsDev ? trDyn("This build has no ScreenScraper developer credentials. Use TheGamesDB with an API key instead.")
                     : trDyn("Set your TheGamesDB API key in Boxart Scraper settings.");
}

nanoscraper::Engine NanoMenu::scraperEngineFor(int sysIdx, const nanoscraper::Credentials& cred) {
    (void)cred;
    std::string eng;
    if (sysIdx >= 0 && sysIdx < (int)mXmbSystems.size()) {
        const std::string& ov = mXmbSystems[sysIdx].scraperOverride;
        if (ov == "off")  return nanoscraper::ENGINE_OFF;
        if (!ov.empty())  eng = ov;   // explicit per-system engine
    }
    if (eng.empty()) {
        char buf[PROPERTY_VALUE_MAX];
        property_get("persist.gammaos.scraper.engine", buf, "screenscraper");
        eng = buf;
    }
    return nanoscraper::engineFromName(eng);
}

// ---------------------------------------------------------------------------
// Kick off a scrape of the given systems (render thread). Builds the job list
// (skipping already-scraped ROMs unless Overwrite is on), opens the modal, and
// launches the worker.
// ---------------------------------------------------------------------------
void NanoMenu::scrapeSystemsAsync(const std::vector<int>& sysIdxs) {
    if (scraperCopyBusy()) return;
    scraperEnsureLoaded();
    mkdir(mScrapeCacheDir.c_str(), 0700);

    bool wantBox = scraperBoxartEnabled();
    bool wantFan = scraperFanartEnabled();
    bool overwrite = property_get_bool("persist.gammaos.scraper.overwrite", false);
    const std::vector<int> extraTypes = scrapeEnabledExtras();

    std::vector<ScrapeJob> jobs;
    bool anyConfigured = false;     // at least one system had a usable engine + creds
    bool needSsDev = false;         // a ScreenScraper system was skipped for no developer credentials
    bool needTgdb = false;          // a TheGamesDB system was skipped for no API key
    // Overwrite off: every system's ES-DE gamelist is queued first, so they are read side by side on
    // the gamelist worker (again only once one changes); each system below waits for its own.
    if (!overwrite)
        for (int sysIdx : sysIdxs) {
            if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size() || !mXmbSystems[sysIdx].enabled) continue;
            esdeEnsureGamelistLoaded(sysIdx, kGlNow);
            mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);   // a large library takes a while
        }
    for (int sysIdx : sysIdxs) {
        if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) continue;
        const XmbSystem& s = mXmbSystems[sysIdx];
        if (!s.enabled) continue;
        nanoscraper::Credentials cred = scraperCredsFor(sysIdx);
        nanoscraper::Engine eng = scraperEngineFor(sysIdx, cred);
        if (eng == nanoscraper::ENGINE_OFF) continue;
        // Skip systems whose engine has no credentials at all (nothing to do).
        bool haveCreds = (eng == nanoscraper::ENGINE_SCREENSCRAPER)
                             ? (!cred.ssDevId.empty() && !cred.ssDevPw.empty())
                             : !cred.tgdbKey.empty();
        if (!haveCreds) { (eng == nanoscraper::ENGINE_SCREENSCRAPER ? needSsDev : needTgdb) = true; continue; }
        anyConfigured = true;
        nanoscraper::PlatformIds plat =
            nanoscraper::platformForSystem(s.romDir, s.shortname, s.name, s.scrapePlatform);
        const std::string engName = eng == nanoscraper::ENGINE_THEGAMESDB ? "thegamesdb" : "screenscraper";
        const int engPlat = eng == nanoscraper::ENGINE_THEGAMESDB ? plat.tgdb : plat.ss;
        const long long now = (long long)time(nullptr);
        // Overwrite off: the system's ES-DE gamelist is read first, so a game ES-DE already described
        // is not looked up for its metadata. The render thread waits for it: the watchdog is told
        // between systems.
        if (!overwrite) {
            esdeEnsureGamelistLoaded(sysIdx, kGlWait);
            mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);
        }
        auto hasMeta = [](const ScrapeEntry& e) {
            return nanoscraper::hasMetadata(e.synopsis, e.genre, e.players, e.rating, e.releaseDate, e.developer,
                                            e.publisher);
        };
        for (size_t i = 0; i < s.roms.size(); i++) {
            const std::string& rom = s.roms[i];
            // A game this service did not know, asked the same way (search name, platform, file),
            // waits 24 hours (Overwrite and Scrape This Game ask again).
            const std::string* ov = romNameOverrideFor(rom);
            auto it = mScrapeIndex.find(rom);
            // A PortMaster port with its own picture has its art. No service knows ports as a system, so a
            // lookup could only find another game of that name (Overwrite and Scrape This Game still ask).
            const PlatformArt* own = overwrite ? nullptr : platformArtOf(rom);
            if (own && !own->own.cover.empty() && (it == mScrapeIndex.end() || it->second.box.empty())) continue;
            // The search name: what the game was found under, else the title the user typed, so a
            // corrected one can match, else the file name (searchName).
            std::string query = ov ? *ov : std::string();
            if (!overwrite && it != mScrapeIndex.end())
                query = nanoscraper::searchName(!it->second.box.empty() || !it->second.fan.empty(),
                                                it->second.artLater, it->second.search, query);
            if (it != mScrapeIndex.end() && it->second.notFound.at > 0) {
                nanoscraper::LookupAsk ask;
                ask.by = engName;
                ask.query = query;
                ask.plat = engPlat;
                ask.file = nanoscraper::romStamp(rom);
                if (nanoscraper::notFoundWaits(overwrite, false, it->second.notFound, ask, now)) continue;
            }
            ScrapeJob j;
            j.romPath = rom;
            j.engine = (int)eng;
            // A game the service did not know is asked about another way now: its extra media too.
            scrapeJobAddExtras(sysIdx, j, extraTypes, overwrite,
                               it != mScrapeIndex.end() && it->second.notFound.at > 0);
            // The game's metadata wherever it is: Nano's index entry, or its ES-DE gamelist entry
            // (scrape44-9). Missing, the service looks it up even with all its art there.
            const ScrapeEntry* se = it != mScrapeIndex.end() ? &it->second : nullptr;
            auto gl = mEsdeGamelistMeta.find(rom);
            j.needMeta = nanoscraper::metadataMissing(overwrite, wantBox || wantFan || !j.extras.empty(),
                                                      se && nanoscraper::lookedUp(se->scraper), se && hasMeta(*se),
                                                      gl != mEsdeGamelistMeta.end() && hasMeta(gl->second));
            if (!overwrite) {
                if (se && (!se->box.empty() || !se->fan.empty())) {
                    const int toGet = nanoscraper::artStillToGet(se->artLater, !se->box.empty(), !se->fan.empty());
                    j.wantBox = wantBox && (toGet & 1);   // the worker fetches only what is missing: a picture
                    j.wantFan = wantFan && (toGet & 2);   // that did not arrive, extra media and metadata
                    if (!j.wantBox && !j.wantFan && j.extras.empty() && !j.needMeta) continue;
                }
            }
            esdeArtDest(rom, sysIdx, &j.art);
            j.art.keep = !overwrite;   // ES-DE's own cover and fan art of a game stay
            j.displayName = (i < s.displayNames.size()) ? s.displayNames[i] : rom;
            j.sysName = s.name;
            j.queryName = query;
            j.engine = (int)eng;
            j.ssUser = s.scrapeUser; j.ssPass = s.scrapePass; j.tgdbKey = s.scrapeKey;
            j.plat = plat;
            jobs.push_back(std::move(j));
        }
    }

    if (scraperOfferQueue(jobs, wantBox, wantFan,
                          anyConfigured ? trDyn("All games already have art (enable Overwrite to refresh).")
                                        : scraperMissingCredsMsg(needSsDev, needTgdb)))
        return;
    // Show the modal regardless so the user gets feedback (incl. "set credentials").
    scraperOpenProgress((int)jobs.size());

    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        // The boxart folder (SD card) is not mounted, or its index could not be read: downloading
        // now would land files nowhere or clobber the manifest. Explain instead.
        mScrapeError = scraperDirAvailable() ? trDyn("The boxart index could not be read.")
                                             : trDyn("Boxart folder is not available. Insert the SD card or pick another folder.");
        mScrapeTotal = 0;
        mScrapeDoneFlag = true; FrameFlag::wake();
        return;
    }
    if (jobs.empty()) {
        // Nothing to do: explain why (no credentials, or already complete).
        mScrapeError = anyConfigured ? trDyn("All games already have art (enable Overwrite to refresh).")
                                     : scraperMissingCredsMsg(needSsDev, needTgdb);
        mScrapeDoneFlag = true; FrameFlag::wake();
        return;
    }
    scraperStartBackground(std::move(jobs), wantBox, wantFan);
}

std::vector<int> NanoMenu::scrapeEnabledExtras() const {
    std::vector<int> out;
    for (int t = 0; t < nanoscraper::kExtraMediaCount; t++) {
        const std::string prop = std::string("persist.gammaos.scraper.media.") + nanoscraper::kExtraMedia[t].key;
        if (property_get_bool(prop.c_str(), false)) out.push_back(t);
    }
    return out;
}

// The extra media of types the job's service offers, each with the folders a copy may already be in
// (checked by the worker, so no file access here). Overwrite fetches them again. Media the service
// did not have last time is not asked for again for 24 hours, unless recheck (one game on request, or
// one the service did not know) or Overwrite (extrasMissingWaits).
void NanoMenu::scrapeJobAddExtras(int sysIdx, ScrapeJob& j, const std::vector<int>& types, bool overwrite,
                                  bool recheck) {
    if (types.empty()) return;
    std::string writeDir;
    if (!esdeMediaStems(j.romPath, sysIdx, &writeDir, &j.haveNames, &j.haveDirs)) return;
    if (overwrite) j.haveDirs.clear();
    auto it = mScrapeIndex.find(j.romPath);
    const ScrapeEntry* se = it == mScrapeIndex.end() ? nullptr : &it->second;
    const bool waits = se && nanoscraper::extrasMissingWaits(overwrite, recheck, se->extrasCheckedAt,
                                                             (long long)time(nullptr));
    for (int t : types) {
        const nanoscraper::ExtraMediaType& mt = nanoscraper::kExtraMedia[t];
        if (j.engine == (int)nanoscraper::ENGINE_THEGAMESDB && !mt.tgdbType) continue;
        if (waits && (se->extrasMissing & (1 << t))) continue;
        nanoscraper::ExtraMediaJob x;
        x.type = t;
        x.stem = writeDir + mt.subdir + "/" + j.haveNames[0];
        j.extras.push_back(std::move(x));
    }
}

void NanoMenu::scrapeAllSystems() {
    std::vector<int> all;
    for (int i = 0; i < (int)mXmbSystems.size(); i++)
        if (mXmbSystems[i].enabled) all.push_back(i);
    scrapeSystemsAsync(all);
}

void NanoMenu::scrapeOneSystem(int sysIdx) {
    scrapeSystemsAsync(std::vector<int>{sysIdx});
}

// ---------------------------------------------------------------------------
// Re-scrape a single ROM (the per-game "Scrape This Game" option). Unlike
// scrapeSystemsAsync this always forces overwrite (the user asked to re-fetch)
// and uses the title override as the search query so a corrected name matches.
// Builds a one-element job the same way scrapeSystemsAsync does and runs the
// existing worker + progress modal.
// ---------------------------------------------------------------------------
void NanoMenu::scrapeOneRom(int sysIdx, int romIdx, const std::string& queryOverride) {
    if (scraperCopyBusy()) return;
    if (sysIdx < 0 || sysIdx >= (int)mXmbSystems.size()) return;
    scraperEnsureLoaded();
    mkdir(mScrapeCacheDir.c_str(), 0700);

    const XmbSystem& s = mXmbSystems[sysIdx];
    if (romIdx < 0 || romIdx >= (int)s.roms.size()) return;

    bool wantBox = scraperBoxartEnabled();
    bool wantFan = scraperFanartEnabled();

    std::vector<ScrapeJob> jobs;
    bool anyConfigured = false;
    bool needSsDev = false, needTgdb = false;
    if (s.enabled) {
        nanoscraper::Credentials cred = scraperCredsFor(sysIdx);
        nanoscraper::Engine eng = scraperEngineFor(sysIdx, cred);
        if (eng != nanoscraper::ENGINE_OFF) {
            bool haveCreds = (eng == nanoscraper::ENGINE_SCREENSCRAPER)
                                 ? (!cred.ssDevId.empty() && !cred.ssDevPw.empty())
                                 : !cred.tgdbKey.empty();
            needSsDev = !haveCreds && eng == nanoscraper::ENGINE_SCREENSCRAPER;
            needTgdb = !haveCreds && eng != nanoscraper::ENGINE_SCREENSCRAPER;
            if (haveCreds) {
                anyConfigured = true;
                nanoscraper::PlatformIds plat =
                    nanoscraper::platformForSystem(s.romDir, s.shortname, s.name, s.scrapePlatform);
                const std::string& rom = s.roms[romIdx];
                ScrapeJob j;
                j.romPath = rom;
                j.engine = (int)eng;
                // A search under a corrected name may match another game: its media replaces the old.
                scrapeJobAddExtras(sysIdx, j, scrapeEnabledExtras(), !queryOverride.empty(), true);
                esdeArtDest(rom, sysIdx, &j.art);
                j.displayName = (romIdx < (int)s.displayNames.size()) ? s.displayNames[romIdx] : rom;
                j.sysName = s.name;
                // A one-off custom search name (user typed it for this scrape only) wins over the
                // saved title override; neither persists a rename here.
                if (!queryOverride.empty()) j.queryName = queryOverride;
                else if (const std::string* ov = romNameOverrideFor(rom)) j.queryName = *ov;
                j.engine = (int)eng;
                j.ssUser = s.scrapeUser; j.ssPass = s.scrapePass; j.tgdbKey = s.scrapeKey;
                j.plat = plat;
                jobs.push_back(std::move(j));
            }
        }
    }

    if (scraperOfferQueue(jobs, wantBox, wantFan,
                          anyConfigured ? trDyn("Scraping is disabled for this system.")
                                        : scraperMissingCredsMsg(needSsDev, needTgdb)))
        return;
    // Show the modal regardless so the user gets feedback (incl. "set credentials").
    scraperOpenProgress((int)jobs.size());

    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        mScrapeError = scraperDirAvailable() ? trDyn("The boxart index could not be read.")
                                             : trDyn("Boxart folder is not available. Insert the SD card or pick another folder.");
        mScrapeTotal = 0;
        mScrapeDoneFlag = true; FrameFlag::wake();
        return;
    }
    if (jobs.empty()) {
        mScrapeError = anyConfigured ? trDyn("Scraping is disabled for this system.")
                                     : scraperMissingCredsMsg(needSsDev, needTgdb);
        mScrapeDoneFlag = true; FrameFlag::wake();
        return;
    }
    scraperStartBackground(std::move(jobs), wantBox, wantFan);
}

// A folder move ended: its entries join the manifest, which is written in the new folder together with what an
// index already there lists (a card used before, or in another device): this home's entries win, none of the
// others is lost. The old index goes only once the new one is on the disk, so a later return to the default
// folder brings back no stale entries. false: the new folder could not take it, and the old one stays the
// folder (the entries name every file where it is now). No GL: the menu's end calls it too.
bool NanoMenu::scraperAdoptMove(std::vector<std::pair<std::string, ScrapeEntry>>& moved) {
    for (auto& p : moved) mScrapeIndex[p.first] = std::move(p.second);
    const std::string from = mScrapeCacheDir, oldIndex = scrapeIndexPath();
    std::unordered_map<std::string, ScrapeEntry> mine = std::move(mScrapeIndex);
    const std::string run = mScrapeJournalRun;
    const long long offset = mScrapeJournalOffset;
    mScrapeCacheDir = mScrapeMoveDst;
    loadScrapeIndex();
    if (mScrapeIndexLoadErr && scraperDirAvailable()) {   // too big or unreadable: kept beside, never written over
        std::string aside;
        if (sdadopt::setAside(scrapeIndexPath(), time(nullptr), &aside)) {
            ALOGW("scraper: the index already in %s cannot be read; set aside as %s", mScrapeCacheDir.c_str(), aside.c_str());
            mScrapeIndex.clear();
            mScrapeIndexLoadErr = false;
        }
    }
    for (auto& kv : mine) mScrapeIndex[kv.first] = std::move(kv.second);
    // The later scrape of the two, as sdadopt::mergeItems keeps it: with this home's alone, the device the
    // index came from would apply its own last scrape again, over the merged entries.
    if (!mScrapeJournalRead || !sdadopt::journalLater(mScrapeJournalRun, mScrapeJournalOffset, run, offset)) {
        mScrapeJournalRun = run;
        mScrapeJournalOffset = offset;
    }
    const bool ok = saveScrapeIndex() &&
                    property_set("persist.gammaos.scraper.dir",
                                 mScrapeCacheDir == kScrapeDefaultDir ? "" : mScrapeCacheDir.c_str()) == 0;
    if (ok) {
        if (oldIndex != scrapeIndexPath()) unlink(oldIndex.c_str());
    } else {
        ALOGW("scraper: %s did not take the index; the boxart folder stays %s", mScrapeMoveDst.c_str(), from.c_str());
        mScrapeCacheDir = from;
        mScrapeIndexLoadErr = false;
        saveScrapeIndex();
    }
    mScrapeDirAvail = scraperDirAvailable();
    mScrapeMoveSrc.clear(); mScrapeMoveDst.clear();
    return ok;
}

// The menu ends (a game starts, another home takes over): a folder move stops after the file it is on and
// what it moved is recorded, as a cancel does. Its thread uses this menu, so it is waited for.
void NanoMenu::scraperMoveStop() {
    if (mScrapeMoveDst.empty()) return;
    std::vector<std::pair<std::string, ScrapeEntry>> moved;
    for (int i = 0; i < 500; i++) {   // 10 s: one cover on a slow card takes far less
        {
            std::lock_guard<std::mutex> lk(mScrapeMutex);
            mScrapeCancel = true;
            if (!mScrapeRunning) {
                if (mScrapeMoveNoRoom) return;   // nothing moved
                moved.swap(mScrapePending);
                break;
            }
        }
        if (i == 499) { ALOGW("scraper: the folder move is still busy; leaving it"); return; }
        usleep(20000);
    }
    scraperAdoptMove(moved);
}

// ---------------------------------------------------------------------------
// Render thread: merge finished entries into the manifest + save. Called every
// frame from the main loop; cheap when idle.
// ---------------------------------------------------------------------------
void NanoMenu::scraperDrainResults() {
    fileJobTick();
    biosStartupTick();
    esdeGamelistTick();
    emuSdTick();
    emuMoveWaitTick();   // after it: a move it just started is watched at once
    scraperBgPoll(false);
    std::vector<std::pair<std::string, ScrapeEntry>> pending;
    bool done = false, noRoom = false;
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        if (!mScrapePending.empty()) pending.swap(mScrapePending);
        done = mScrapeDoneFlag;
        if (done) { noRoom = mScrapeMoveNoRoom; mScrapeMoveNoRoom = false; }
    }
    if (done && noRoom && !mScrapeMoveDst.empty()) {   // nothing moved: the folder stays as it was
        ALOGI("scraper: boxart folder stays %s (not enough space at %s)", mScrapeCacheDir.c_str(), mScrapeMoveDst.c_str());
        mScrapeMoveSrc.clear(); mScrapeMoveDst.clear();
        mDisplayDirty = true;
    } else if (done && !mScrapeMoveDst.empty()) {
        // Relocation worker finished (or was cancelled part-way; every moved file already has its
        // new path in `pending`, unmoved ones keep the old absolute path, so the manifest stays
        // correct either way). Switch the live folder (scraperAdoptMove).
        if (!scraperAdoptMove(pending)) photoShowBanner(trDyn("Save failed"));
        pending.clear();
        scraperFreeBoxart();
        if (mPs3DlgBoxTex) { glDeleteTextures(1, &mPs3DlgBoxTex); mPs3DlgBoxTex = 0; mPs3DlgBoxW = mPs3DlgBoxH = 0; }
        if (mPs3DlgFanTex) { glDeleteTextures(1, &mPs3DlgFanTex); mPs3DlgFanTex = 0; }
        ALOGI("scraper: boxart folder now %s (%d files moved, %d failed)",
              mScrapeCacheDir.c_str(), mScrapeHits, mScrapeFail);
        mPs3CatsStale = true;
        mDisplayDirty = true;
    }
    if (!pending.empty()) {
        // A scrape that fetched only extra media keeps the game's entry and records what was missing.
        std::unordered_set<std::string> roms;
        std::unordered_map<const ScrapeEntry*, bool> covers;   // the entries merged: true = its cover file is new
        for (auto& p : pending) {
            ScrapeEntry& e = p.second;
            roms.insert(p.first);
            std::vector<std::string> replaced = e.extrasWritten;
            if (!e.box.empty()) replaced.push_back(e.box);
            if (!e.fan.empty()) replaced.push_back(e.fan);
            for (const auto& f : replaced) {   // a replaced file must not keep showing its old texture
                auto t = mEsdeTexCache.find(f);
                if (t != mEsdeTexCache.end()) {
                    if (t->second) glDeleteTextures(1, &t->second);
                    mEsdeTexCache.erase(t);
                }
                mEsdePngDims.erase(f);
                esdeArtForget(f);
            }
            e.extrasWritten.clear();
            auto it = mScrapeIndex.find(p.first);
            // What a lookup said beside the art: the extra media the service did not have, and
            // whether it knew the game (one it did not know waits 24 hours: notFoundWaits).
            auto note = [&e](ScrapeEntry& o) {
                nanoscraper::noteExtras(&o.extrasMissing, &o.extrasCheckedAt, e.extrasTried, e.extrasMissing, e.when);
                nanoscraper::noteLookup(&o.notFound, e.notFound, e.matched);
            };
            if (e.artOnly) {
                // No lookup (only the art already at its ES-DE names, kept and never deleted by Nano),
                // or a "not found": that joins the entry, which keeps everything else it holds.
                const bool fresh = it == mScrapeIndex.end();
                ScrapeEntry& o = mScrapeIndex[p.first];
                if (fresh) o.when = e.when;
                nanoscraper::mergeKeptArt(&o.box, &o.fan, &o.artKept, e.box, e.fan, e.artKept);
                note(o);
                covers.emplace(&o, false);
                continue;
            }
            if (e.extrasOnly && it != mScrapeIndex.end()) {
                note(it->second);
                continue;
            }
            e.extrasOnly = false;
            int missing = 0;
            long long checkedAt = 0;
            // Overwrite, one game on request, or a name that may have found another game starts anew.
            if (it != mScrapeIndex.end() && !e.metaForce &&
                nanoscraper::sameGameAsked(it->second.search, it->second.notFound, e.search)) {
                missing = it->second.extrasMissing;
                checkedAt = it->second.extrasCheckedAt;
            }
            nanoscraper::noteExtras(&missing, &checkedAt, e.extrasTried, e.extrasMissing, e.when);
            e.extrasMissing = missing;
            e.extrasCheckedAt = checkedAt;
            const bool newCover = !e.box.empty() && !(e.artKept & 1);
            if (it != mScrapeIndex.end()) {   // a cover or fan art that failed this time keeps the old one
                e.scraper = nanoscraper::resultScraper(it->second.scraper, !it->second.box.empty(), !e.box.empty(),
                                                       e.scraper);
                if (e.box.empty()) { e.box = it->second.box; e.artKept |= it->second.artKept & 1; }
                if (e.fan.empty()) { e.fan = it->second.fan; e.artKept |= it->second.artKept & 2; }
            }
            esdeGamelistPushScrape(p.first, e);
            ScrapeEntry& now = mScrapeIndex[p.first];
            now = std::move(e);
            covers[&now] |= newCover;
        }
        // The covers on screen: an old picture of a file written again, and the empty placeholder of a
        // game that had none, go, so the next draw asks for the new one (under every name of the game).
        for (auto it = mRomBoxartCache.begin(); it != mRomBoxartCache.end();) {
            const auto c = covers.find(scrapeIndexLookup(it->first));
            if (c == covers.end() || (it->second.tex && !c->second)) { ++it; continue; }
            if (it->second.tex) glDeleteTextures(1, &it->second.tex);
            it = mRomBoxartCache.erase(it);
        }
        // New or replaced media shows in the viewer and themes.
        for (auto it = mEsdeMediaPath.begin(); it != mEsdeMediaPath.end();) {
            const size_t sep = it->first.find('\x1f');
            if (sep != std::string::npos && roms.count(it->first.substr(0, sep))) it = mEsdeMediaPath.erase(it);
            else ++it;
        }
        mScrapeIndexDirty = true;
        // A scrape supplies a matched game title: refresh the display names so each scraped game shows
        // its title instead of the ROM filename right away (not only after the next rescan). A manual
        // Rename/Edit Title still wins (applyRomNameOverrides checks the override first).
        for (int i = 0; i < (int)mXmbSystems.size(); i++) {
            const auto& have = mXmbSystems[i].roms;
            if (std::any_of(have.begin(), have.end(), [&](const std::string& r) { return roms.count(r) > 0; })) resortGames(i);
        }
        applyRomNameOverridesToRecents();
        mPs3CatsStale = true;       // refresh columns so new boxart + titles show (Phase 3)
        mDisplayDirty = true;
        mEsdeNewMedia = true;
    }
    if (mEsdeNewMedia && !mScrapeRunning) {   // the focused system may have been shown as one without pictures
        mEsdeNewMedia = false;
        mEsdeLoadedSysIdx = -1;
        mDisplayDirty = true;
    }
    // Results arrive many times a second; write the whole index every few seconds and at the end.
    // On a thread of its own; one that failed (a full card) is tried again half a minute later.
    if (mScrapeIndexDirty && (done || (int64_t)uptimeMillis() - mScrapeIndexSavedMs >= 3000) &&
        (int64_t)uptimeMillis() >= mScrapeIndexRetryMs && (saveScrapeIndexSoon() || mScrapeIndexLoadErr)) {
        mScrapeIndexDirty = false;
        mScrapeIndexSavedMs = (int64_t)uptimeMillis();
    }
    if (indexWriter().failed.load(std::memory_order_relaxed)) {
        indexWriter().failed.store(false);
        mScrapeIndexDirty = !mScrapeIndexLoadErr;
        mScrapeIndexRetryMs = (int64_t)uptimeMillis() + 30000;
    }
    if (done) {
        // Worker finished: keep the summary on screen, the modal closes on B/enter.
        mDisplayDirty = true;
    }
}

void NanoMenu::scraperCancel() {
    if (!mBgScrapeRun.empty()) {
        property_set(nanoscraper::kCancelProp, mBgScrapeRun.c_str());
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapeStatus = trDyn("Cancelling...");
        mDisplayDirty = true;
        return;
    }
    std::lock_guard<std::mutex> lk(mScrapeMutex);
    mScrapeCancel = true;
}

std::string NanoMenu::scrapeStatusLabel() {
    if (!mScrapeRunning || mBgScrapeRun.empty()) return std::string();
    int done, total;
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        done = mScrapeDone; total = mScrapeTotal;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), trDyn("Scraping %d/%d"), done, total);
    return buf;
}

// Runs are numbered in order, so a home never applies an older run's results over newer ones.
static long long scrapeRunSeq(const std::string& run) {
    return strtoll(run.c_str(), nullptr, 10);
}

// For what cannot run beside a scrape (clearing art): while one runs its progress comes up again,
// with a note that this has to wait; while a folder copy or move runs, a banner says so.
bool NanoMenu::scraperRefuseWhileBusy() {
    scraperEnsureLoaded();   // the poll follows a run only once the manifest is loaded
    scraperBgPoll(true);
    if (!mScrapeRunning) return false;
    if (!mBgScrapeRun.empty()) {
        mScrapeProgActive = true;
        mScrapeBusyNote = true;
        mDisplayDirty = true;
    } else {
        photoShowBanner(trDyn("Another copy or scrape is running"));
    }
    return true;
}

// A folder copy or move runs: a banner says so. (A new scrape can wait for a running one; see
// scraperOfferQueue.)
bool NanoMenu::scraperCopyBusy() {
    scraperEnsureLoaded();   // the poll follows a run only once the manifest is loaded
    scraperBgPoll(true);
    if (!mScrapeRunning || !mBgScrapeRun.empty()) return false;
    photoShowBanner(trDyn("Another copy or scrape is running"));
    return true;
}

void NanoMenu::scraperOpenProgress(int total) {
    mScrapeMoveMode = false; mScrapeCopyMode = false;
    mScrapeProgActive = true;
    mScrapeDoneFlag = false;
    mScrapeCancel = false;
    mScrapeError.clear();
    mScrapeStatus.clear();
    mScrapeDone = 0; mScrapeHits = 0; mScrapeFail = 0; mScrapeSkip = 0;
    mScrapeTotal = total;
    mDisplayDirty = true;
}

// While a scrape runs, a new one can join its queue: asks first (theme key 62), or says in a banner
// why there is nothing to add. False when no scrape runs.
bool NanoMenu::scraperOfferQueue(std::vector<ScrapeJob>& jobs, bool wantBox, bool wantFan,
                                 const std::string& emptyMsg) {
    if (!mScrapeRunning || mBgScrapeRun.empty()) return false;
    char cancel[PROPERTY_VALUE_MAX] = {};
    property_get(nanoscraper::kCancelProp, cancel, "");
    if (mBgScrapeRun == cancel) {   // it would drop a queued one with the rest
        photoShowBanner(trDyn("The scrape is being cancelled. Try again when it stops."));
        return true;
    }
    if (!scraperDirAvailable() || mScrapeIndexLoadErr) {
        photoShowBanner(scraperDirAvailable() ? trDyn("The boxart index could not be read.")
                                              : trDyn("Boxart folder is not available. Insert the SD card or pick another folder."));
        return true;
    }
    if (jobs.empty()) {
        photoShowBanner(emptyMsg);
        return true;
    }
    mScrapeQueuedJobs = std::move(jobs);
    mScrapeQueuedBox = wantBox;
    mScrapeQueuedFan = wantFan;
    char body[200];
    snprintf(body, sizeof(body), trDyn("A scrape is in progress (%s). Add this scrape to the queue?"),
             scrapeStatusLabel().c_str());
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    // The centred confirm: the side chooser shows no body.
    mPs3DlgSlider = false; mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = 62; mPs3DlgBinding = nullptr;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgRomInfo = false; mPs3DlgAppInfo = false;
    mPs3DlgTitle = "Scrape in Progress"; mPs3DlgBody = body;
    mPs3DlgOptions.push_back("Cancel");       mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Add to Queue"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 1; mPs3DlgOrigSel = 1;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(22);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgBlurValid = false;
    return true;
}

// Adds the games to the running scrape's queue, or starts them when it ended in the meantime.
void NanoMenu::scraperQueueAdd(std::vector<ScrapeJob> jobs, bool wantBox, bool wantFan) {
    if (jobs.empty()) return;
    // Twice: when the other home started a newer run, the poll follows that one.
    for (int attempt = 0; attempt < 2; attempt++) {
        scraperBgPoll(true);
        if (!mScrapeRunning || mBgScrapeRun.empty()) break;
        const QueueAdd r = scraperQueueAddLocked(jobs, wantBox, wantFan);
        if (r == QueueAdd::Done) return;
        if (r == QueueAdd::Ended) break;
    }
    scraperBgPoll(true);   // notices the end
    if (mScrapeRunning) {
        photoShowBanner(trDyn("Another copy or scrape is running"));
        return;
    }
    scraperOpenProgress((int)jobs.size());
    scraperStartBackground(std::move(jobs), wantBox, wantFan);
}

NanoMenu::QueueAdd NanoMenu::scraperQueueAddLocked(std::vector<ScrapeJob>& jobs, bool wantBox, bool wantFan) {
    nanoscraper::QueueLock lock;
    char cancel[PROPERTY_VALUE_MAX] = {}, svc[PROPERTY_VALUE_MAX] = {};
    property_get(nanoscraper::kCancelProp, cancel, "");
    property_get(nanoscraper::kServiceProp, svc, "");
    nanoscraper::Progress p;
    const bool read = nanoscraper::readProgress(&p);
    const bool have = read && p.run == mBgScrapeRun;
    if (read && scrapeRunSeq(p.run) > scrapeRunSeq(mBgScrapeRun)) return QueueAdd::Newer;
    if (mBgScrapeRun == cancel) {   // it would drop this request with the rest
        photoShowBanner(trDyn("The scrape is being cancelled. Try again when it stops."));
        return QueueAdd::Done;
    }
    if (!lock.held() || (have && p.running && strcmp(svc, "running") != 0)) {   // or the service died
        photoShowBanner(trDyn("The scrape could not be added to the queue."));
        return QueueAdd::Done;
    }
    // The service writes its end with the lock held: until then it takes this request too.
    if (have && !p.running) return QueueAdd::Ended;
    const int asked = (int)jobs.size();
    nanoscraper::Queue q;
    q.run = mBgScrapeRun;
    q.cacheDir = mScrapeCacheDir;
    q.wantBox = wantBox;
    q.wantFan = wantFan;
    q.jobs = std::move(jobs);
    const bool ok = nanoscraper::addRequest(q);   // leaves out the games the scrape already has
    const int n = (int)q.jobs.size();
    char msg[200];
    if (!ok)
        snprintf(msg, sizeof(msg), "%s", trDyn("The scrape could not be added to the queue."));
    else if (n == 0)
        snprintf(msg, sizeof(msg), "%s", trDyn("Those games are already in this scrape"));
    else if (n < asked)
        snprintf(msg, sizeof(msg), n == 1 ? trDyn("Added %d game to the scrape queue (%d were already in this scrape)")
                                          : trDyn("Added %d games to the scrape queue (%d were already in this scrape)"),
                 n, asked - n);
    else
        snprintf(msg, sizeof(msg), n == 1 ? trDyn("Added %d game to the scrape queue")
                                          : trDyn("Added %d games to the scrape queue"), n);
    photoShowBanner(msg);
    ALOGI("scraper: queued %d games on run %s", n, mBgScrapeRun.c_str());
    return QueueAdd::Done;
}

void NanoMenu::scraperStartBackground(std::vector<ScrapeJob> jobs, bool wantBox, bool wantFan) {
    nanoscraper::Queue q;
    q.cacheDir = mScrapeCacheDir;
    q.wantBox = wantBox;
    q.wantFan = wantFan;
    q.jobs = std::move(jobs);
    // The last run's results not read yet: the new run starts its results file afresh.
    for (long long at = -1; at != mScrapeJournalOffset;) {
        at = mScrapeJournalOffset;
        scraperApplyResults();
    }
    mkdir(kScrapeDefaultDir, 0700);
    char run[32];
    bool queued;
    {
        nanoscraper::QueueLock lock;   // the other home numbers its runs under it too
        // Past the manifest's own record too: an index on the SD card outlives a factory reset.
        const long long seq = std::max((long long)property_get_int32("persist.gammaos.nano.scrape_seq", 0),
                                       scrapeRunSeq(mScrapeJournalRun)) + 1;
        snprintf(run, sizeof(run), "%lld", seq);
        property_set("persist.gammaos.nano.scrape_seq", run);
        q.run = run;
        // What an earlier run left waiting (it was cancelled, or Nano restarted) is dropped; the run
        // the service is on keeps its own.
        char svc[PROPERTY_VALUE_MAX] = {}, live[PROPERTY_VALUE_MAX] = {};
        property_get(nanoscraper::kServiceProp, svc, "");
        if (!strcmp(svc, "running")) property_get(nanoscraper::kRunProp, live, "");
        if (lock.held()) nanoscraper::clearOtherRequests(live);
        queued = lock.held() && nanoscraper::addRequest(q);
    }
    if (!queued) {
        mScrapeError = trDyn("The scrape could not be started.");
        mScrapeDoneFlag = true; FrameFlag::wake();
        mDisplayDirty = true;
        return;
    }
    property_set(nanoscraper::kCancelProp, "");
    mBgScrapeRun = run;
    mBgScrapeOwn = true;
    mBgScrapeStartMs = (int64_t)uptimeMillis();
    mScrapeBusyNote = false;
    mScrapeJournalRun = run;     // its results start from nothing
    mScrapeJournalOffset = 0;
    mScrapeWasCancelled = false;
    // Saved before the service starts: a home that starts again mid-run reads its results from
    // the start, and the other home, reading the manifest when it sees the run, gets what it lacks.
    if (mScrapeIndexLoaded && !mScrapeIndexLoadErr) {
        saveScrapeIndex();
        mScrapeIndexDirty = false;
        mScrapeIndexSavedMs = (int64_t)uptimeMillis();
    }
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapeWhat.clear();
        mScrapeBps = 0.0;
    }
    mScrapeRunning = true;
    // init ignores a start while the last service is still exiting: scraperBgPoll starts it then.
    char svc[PROPERTY_VALUE_MAX] = {};
    property_get(nanoscraper::kServiceProp, svc, "");
    mBgScrapeKick = !strcmp(svc, "running");
    if (!mBgScrapeKick) property_set(nanoscraper::kRunProp, run);
    ALOGI("scraper: run %s started (%zu games)", run, q.jobs.size());
}

// Follows the service: picks up a run another home started, mirrors its progress into the modal's
// counters, applies the games it finished and notices when it ends (or died).
void NanoMenu::scraperBgPoll(bool now) {
    const int64_t ms = (int64_t)uptimeMillis();
    if (!now && ms - mBgScrapePollMs < 250) return;
    mBgScrapePollMs = ms;
    if (mFileJobKind != 0 || !mScrapeMoveDst.empty()) return;   // a copy or move owns the modal

    char svc[PROPERTY_VALUE_MAX] = {};
    property_get(nanoscraper::kServiceProp, svc, "");
    const bool alive = !strcmp(svc, "running");
    // Ours waits for the last service to exit: init ignores a start while it still runs.
    if (mBgScrapeKick) {
        if (alive) return;
        mBgScrapeKick = false;
        mBgScrapeStartMs = ms;
        property_set(nanoscraper::kRunProp, mBgScrapeRun.c_str());
        return;
    }

    nanoscraper::Progress p;
    const bool have = nanoscraper::readProgress(&p);
    if (mBgScrapeRun.empty()) {
        // A run another home started (or this one before a restart): follow it while it lasts.
        if (!have || !p.running || !alive || p.run == mBgScrapeEnded) {
            scraperApplyResults();   // what it left that this manifest lacks
            if (alive) return;
            if (have && p.running && p.run != mBgScrapeEnded) {
                // It died with no home following it (killed for memory while a game ran).
                mBgScrapeEnded = p.run;
                {
                    nanoscraper::QueueLock lock;   // what it left waiting can hold an account
                    nanoscraper::clearRequests(p.run);
                    nanoscraper::endDeadRun(p.run);
                }
                char msg[200];
                snprintf(msg, sizeof(msg), trDyn("Scrape stopped: %d with art, %d not found"), p.hits, p.fail);
                photoShowBanner(msg);
            } else if (const std::string waiting = nanoscraper::newestWaitingRun();
                       !waiting.empty() && (!have || scrapeRunSeq(waiting) > scrapeRunSeq(p.run))) {
                // Its start was lost (the home that queued it exited before the last service did):
                // start it, once; when it still has not started 10 s on, drop it.
                if (waiting != mBgScrapeLostRun) {
                    mBgScrapeLostRun = waiting;
                    mBgScrapeLostMs = ms;
                    property_set(nanoscraper::kRunProp, waiting.c_str());
                } else if (ms - mBgScrapeLostMs > 10000) {
                    nanoscraper::QueueLock lock;
                    nanoscraper::clearRequests(waiting);
                }
            }
            return;
        }
        mBgScrapeRun = p.run;
        mBgScrapeOwn = false;
        mBgScrapeStartMs = ms;
        mScrapeRunning = true;
        mScrapeMoveMode = mScrapeCopyMode = false;
        mScrapeDoneFlag = false;
        mScrapeError.clear();
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapeStatus.clear();
    } else if (!have || p.run != mBgScrapeRun) {
        if (have && scrapeRunSeq(p.run) > scrapeRunSeq(mBgScrapeRun)) {
            // A newer run started, so ours ended unseen: follow that one now (a scrape started
            // here meanwhile would clear its queue).
            mBgScrapeEnded = mBgScrapeRun;
            mBgScrapeRun.clear();
            mScrapeRunning = false;
            mScrapeDoneFlag = true; FrameFlag::wake();
            mScrapeBusyNote = false;
            mDisplayDirty = true;
            scraperBgPoll(true);
            return;
        }
        // Ours has not written its progress yet: give init and the service a few seconds.
        if (alive || ms - mBgScrapeStartMs < 10000) return;
        if (mBgScrapeOwn) {
            nanoscraper::QueueLock lock;   // never picked up; it can hold the user's own account
            nanoscraper::clearRequests(mBgScrapeRun);
        }
        p = nanoscraper::Progress();
        p.run = mBgScrapeRun;
        p.error = "The scrape could not be started.";
    }

    scraperApplyResults();
    // Its service gone while the progress still says running: it died part-way.
    const bool died = p.running && !alive && ms - mBgScrapeStartMs > 3000;
    const bool ended = !p.running || died;
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        mScrapeDone = p.done; mScrapeTotal = p.total; mScrapeHits = p.hits;
        mScrapeFail = p.fail; mScrapeSkip = p.skip;
        mScrapeWhat = ended ? std::string() : p.what;
        mScrapeBps = ended ? 0.0 : p.bps;
        if (!p.status.empty() && mScrapeStatus != trDyn("Cancelling...")) mScrapeStatus = p.status;
        mScrapeError = p.error.empty() ? std::string() : scrapeErrorText(p.error);   // it can go again: ScrapeReason
        if (died) mScrapeError = trDyn("The scrape stopped before it finished.");
    }
    mScrapeWasCancelled = p.cancelled;
    mDisplayDirty = true;
    if (!ended) return;
    if (died) {   // what it left waiting; it can hold the user's own account
        nanoscraper::QueueLock lock;
        nanoscraper::clearRequests(mBgScrapeRun);
        nanoscraper::endDeadRun(mBgScrapeRun);
    }

    ALOGI("scraper: run %s ended (%d/%d, %d with art%s)", mBgScrapeRun.c_str(), p.done, p.total, p.hits,
          died ? ", service died" : p.cancelled ? ", cancelled" : "");
    mBgScrapeEnded = mBgScrapeRun;
    mBgScrapeRun.clear();
    mScrapeRunning = false;
    mScrapeDoneFlag = true; FrameFlag::wake();
    mScrapeBusyNote = false;
    if (!mScrapeProgActive) {   // carried on in the background: say how it ended
        char msg[512];   // a reason in Thai takes over 200 bytes
        if (died) snprintf(msg, sizeof(msg), trDyn("Scrape stopped: %d with art, %d not found"), p.hits, p.fail);
        else if (p.cancelled) snprintf(msg, sizeof(msg), trDyn("Scrape cancelled: %d with art"), p.hits);
        // Nothing came and the service says why (no connection, a used-up quota): the games are not
        // "not found". As the scraper's own window shows it (renderScrapeProgress).
        else if (p.hits == 0 && !p.error.empty()) snprintf(msg, sizeof(msg), "%s", scrapeErrorText(p.error).c_str());
        else if (p.total == 0) snprintf(msg, sizeof(msg), "%s", trDyn("Scrape finished"));
        else snprintf(msg, sizeof(msg), trDyn("Scrape finished: %d with art, %d not found"), p.hits, p.fail);
        photoShowBanner(msg);
    }
}

// A manifest that does not say how much of the service's results it holds (rewritten by the PC
// Boxart Tool, restored from a backup, or never saved) is taken to hold all of them: applying a
// whole run again would undo the user's changes since.
void NanoMenu::scraperJournalAtEnd() {
    nanoscraper::Progress p;
    struct stat st;
    if (!nanoscraper::readProgress(&p) || stat(nanoscraper::kResultsPath, &st) != 0) return;
    mScrapeJournalRun = p.run;
    mScrapeJournalOffset = st.st_size;
}

// The lines of the service's results file this home has not applied, as finished entries for
// scraperDrainResults to merge. A run this home did not start may follow a manifest the other home
// saved, so that is read first.
void NanoMenu::scraperApplyResults() {
    if (!mScrapeIndexLoaded) return;   // loading it later picks up from what it holds
    nanoscraper::Progress p;
    if (!nanoscraper::readProgress(&p)) return;
    if (p.run != mScrapeJournalRun) {
        if (scrapeRunSeq(p.run) < scrapeRunSeq(mScrapeJournalRun)) return;   // already in, or superseded
        if (!(mBgScrapeOwn && p.run == mBgScrapeRun)) scraperReloadFromDisk();
        if (p.run != mScrapeJournalRun) {   // the manifest on disk does not hold any of it either
            mScrapeJournalRun = p.run;
            mScrapeJournalOffset = 0;
        }
    }
    int fd = open(nanoscraper::kResultsPath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= mScrapeJournalOffset) { close(fd); return; }
    // A few MB per call at most; the rest follows on the next.
    const size_t want = (size_t)std::min<long long>(st.st_size - mScrapeJournalOffset, 4LL * 1024 * 1024);
    std::string buf(want, '\0');
    const ssize_t n = pread(fd, &buf[0], want, mScrapeJournalOffset);
    close(fd);
    if (n <= 0) return;
    buf.resize(n);
    const size_t end = buf.rfind('\n');
    if (end == std::string::npos) return;   // a line still being written
    std::vector<std::pair<std::string, ScrapeEntry>> got;
    for (size_t pos = 0; pos <= end;) {
        const size_t nl = buf.find('\n', pos);
        nanoscraper::Result r;
        if (nanoscraper::parseResultLine(buf.substr(pos, nl - pos), &r)) {
            ScrapeEntry e;
            e.box = r.box; e.fan = r.fan; e.title = r.title; e.scraper = r.scraper;
            e.synopsis = r.synopsis; e.genre = r.genre; e.players = r.players; e.rating = r.rating;
            e.releaseDate = r.releaseDate; e.developer = r.developer; e.publisher = r.publisher;
            e.when = r.when;
            e.extrasOnly = r.extrasOnly; e.extrasTried = r.extrasTried; e.extrasMissing = r.extrasMissing;
            e.extrasWritten = std::move(r.extrasWritten);
            e.artKept = r.kept;
            e.artLater = r.later;
            e.metaForce = r.force;
            e.artOnly = r.artOnly;
            e.matched = r.matched;
            e.search = r.query;
            if (r.notFound) {
                e.notFound.at = r.when > 0 ? r.when : 1;
                e.notFound.ask.by = r.scraper;
                e.notFound.ask.query = r.query;
                e.notFound.ask.plat = r.plat;
                e.notFound.ask.file = r.file;
            }
            got.emplace_back(r.rom, std::move(e));
        }
        pos = nl + 1;
    }
    mScrapeJournalOffset += (long long)end + 1;
    std::lock_guard<std::mutex> lk(mScrapeMutex);
    for (auto& g : got) mScrapePending.push_back(std::move(g));
}

// ---------------------------------------------------------------------------
// Progress / result modal. Centered panel over a dim backdrop. While running it
// shows the live count + current game; when done a summary. Dismissed by the
// input layer (B / enter) which clears mScrapeProgActive.
// ---------------------------------------------------------------------------
void NanoMenu::renderScrapeProgress() {
    if (!mScrapeProgActive) return;
    const float W = (float)mWidth, H = (float)mHeight;
    float sf = fminf(W / 1080.0f, H / 720.0f); if (sf < 0.5f) sf = 0.5f;

    int done, total, hits, fail, skip; bool running; std::string status, err, what; double bps;
    uint64_t bytesDone, bytesTotal;
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        done = mScrapeDone; total = mScrapeTotal; hits = mScrapeHits; fail = mScrapeFail; skip = mScrapeSkip;
        running = mScrapeRunning; status = mScrapeStatus; err = mScrapeError;
        what = mScrapeWhat; bps = mScrapeBps;
        bytesDone = mScrapeBytesDone; bytesTotal = mScrapeBytesTotal;
    }

    // Theme the modal chrome to match the active home instead of always showing the XMB-style
    // dark panel (user 2026-07-30): XMB = dark panel + blue accent; DSi = light message box +
    // favColour blue; Minima = flat dark card + the Colour accent. Layout is shared.
    float panR, panG, panB, panA;   // panel fill
    float accR, accG, accB;         // accent (top edge + progress fill + title)
    float t1R, t1G, t1B;            // primary text
    float t2R, t2G, t2B;            // secondary text
    float dimA, rad;                // backdrop dim, panel corner radius (0 = square)
    if (mNdsTheme) {
        panR = 0.97f; panG = 0.97f; panB = 0.98f; panA = 1.0f;
        accR = 0.16f; accG = 0.42f; accB = 0.85f;               // DSi favColour blue
        t1R = 0.20f; t1G = 0.20f; t1B = 0.22f;
        t2R = 0.40f; t2G = 0.42f; t2B = 0.48f;
        dimA = 0.42f; rad = 8.0f * sf;
    } else if (mMinimaTheme) {
        minimaAccent(accR, accG, accB);
        panR = 0.06f; panG = 0.07f; panB = 0.09f; panA = 0.97f;
        t1R = 1.0f; t1G = 1.0f; t1B = 1.0f;
        t2R = 0.72f; t2G = 0.75f; t2B = 0.80f;
        dimA = 0.55f; rad = 10.0f * sf;
    } else {
        panR = 0.07f; panG = 0.08f; panB = 0.10f; panA = 0.94f;
        accR = 0.47f; accG = 0.78f; accB = 1.0f;
        t1R = 1.0f; t1G = 1.0f; t1B = 1.0f;
        t2R = 0.75f; t2G = 0.78f; t2B = 0.82f;
        dimA = 0.55f; rad = 0.0f;
    }

    drawQuad(0, 0, W, H, 0.0f, 0.0f, 0.0f, dimA);           // dim backdrop
    float pw = W * 0.62f, ph = H * 0.30f;
    float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    if (rad > 0.0f) {
        drawRoundedRect(px, py + 3.0f * sf, pw, ph, rad, 0.0f, 0.0f, 0.0f, 0.35f);   // soft shadow
        drawRoundedRect(px, py, pw, ph, rad, panR, panG, panB, panA);                // panel
        drawRoundedRect(px, py, pw, 3.0f * sf, rad, accR, accG, accB, 0.95f);        // accent top edge
    } else {
        drawQuad(px, py, pw, ph, panR, panG, panB, panA);                            // panel
        drawQuad(px, py, pw, 3.0f * sf, accR, accG, accB, 0.9f);                     // accent top edge
    }

    float cx = W * 0.5f;
    auto centered = [&](const char* s, float y, float scale, float r, float g, float b, float a) {
        float w = measureText(s, scale);
        drawText(s, cx - w * 0.5f, y, scale, r, g, b, a);
    };
    // A text of any length: on one line with its top at y when the panel has room for it, else over more
    // lines around that one, and smaller when they don't fit from top to bot. All parts of the panel's height.
    auto wrapped = [&](const std::string& s, float y, float top, float bot, float scale, float r, float g, float b) {
        const float room = pw * 0.9f;
        if (measureText(s.c_str(), scale) <= room) {
            centered(s.c_str(), py + ph * y, scale, r, g, b, 1.0f);
            return;
        }
        float fs = scale, lineH = (float)FONT_CHAR_H * scale * 1.2f * fmaxf(1.0f, ps3::gFontScale);
        const std::vector<std::string> lines = wrapTextToFit(s, fs, lineH, room, ph * (bot - top), scale * 0.5f);
        const float h = (float)lines.size() * lineH;
        float ly = py + fmaxf(ph * top, fminf(ph * y - (h - lineH) * 0.5f, ph * bot - h));
        for (const std::string& ln : lines) {
            centered(ln.c_str(), ly, fs, r, g, b, 1.0f);
            ly += lineH;
        }
    };
    // Touch: nothing under the modal; its hint line presses the buttons it names.
    const bool touch = mRenderingPanel == 0;
    if (touch) mTouch.block({0.0f, 0.0f, W, H});
    auto hintZones = [&](const std::string& s, float y, float scale, std::initializer_list<uint16_t> codes) {
        if (touch) touchHintText(s, cx - measureText(s.c_str(), scale) * 0.5f, y, scale, codes);
    };

    // The same modal fronts a Boxart Folder relocation (files moved instead of games scraped).
    const bool moving = mScrapeMoveMode, copying = mScrapeCopyMode;
    const char* title = copying ? trDyn(mScrapeJobTitle.c_str()) : (moving ? trDyn("Boxart Folder") : trDyn("Boxart Scraper"));
    wrapped(title, 0.18f, 0.04f, 0.29f, 1.7f * sf, accR, accG, accB);   // title in the theme accent

    char line[256];
    if (!running && mScrapeDoneFlag) {
        // What it says: over the reason it stopped, when it has one, else down to the close line.
        const float saidBot = err.empty() ? 0.80f : 0.65f;
        auto say = [&](const char* s) { wrapped(s, 0.50f, 0.34f, saidBot, 1.15f * sf, t1R, t1G, t1B); };
        if (!err.empty() && hits == 0) {
            wrapped(err, 0.52f, 0.34f, 0.80f, 1.0f * sf, t1R, t1G, t1B);
        } else if (copying) {
            snprintf(line, sizeof(line), trDyn("Done. %d copied, %d already there, %d failed."), hits, skip, fail);
            say(line);
        } else if (moving) {
            snprintf(line, sizeof(line), trDyn("Done. %d files moved, %d failed."), hits, fail);
            say(line);
        } else if (mScrapeWasCancelled) {
            snprintf(line, sizeof(line), trDyn("Cancelled. %d with art, %d not found."), hits, fail);
            say(line);
        } else if (skip > 0 && hits == 0 && fail == 0) {
            say(trDyn("All games are up to date."));
        } else if (skip > 0) {
            snprintf(line, sizeof(line), trDyn("Done. %d updated, %d up to date, %d not found."), hits, skip, fail);
            say(line);
        } else {
            snprintf(line, sizeof(line),
                     hits == 1 ? trDyn("Done. %d game with art, %d not found.")
                               : trDyn("Done. %d games with art, %d not found."),
                     hits, fail);
            say(line);
        }
        if (!err.empty() && hits > 0)   // e.g. the service stopped part-way
            wrapped(err, 0.66f, 0.65f, 0.80f, 0.85f * sf, t2R, t2G, t2B);
        centered(themeButtonText(trDyn("Press Cross or Circle to close")).c_str(), py + ph * 0.82f, 0.95f * sf, t2R, t2G, t2B, 0.95f);
        hintZones(themeButtonText(trDyn("Press Cross or Circle to close")), py + ph * 0.82f, 0.95f * sf, {BTN_EAST});
    } else {
        if (copying) snprintf(line, sizeof(line), trDyn("%d / %d files"), done, total);
        else if (moving) snprintf(line, sizeof(line), trDyn("%d / %d files moved"), done, total);
        else snprintf(line, sizeof(line), trDyn("%d / %d   (%d found)"), done, total, hits);
        centered(line, py + ph * 0.42f, 1.3f * sf, t1R, t1G, t1B, 1.0f);
        // progress bar (accent fill on a dim track), in the theme accent
        const float barW = pw * 0.72f, barH = 6.0f * sf;
        const float barX = cx - barW * 0.5f, barY = py + ph * 0.56f;
        drawRoundedRect(barX, barY, barW, barH, barH * 0.5f, t2R, t2G, t2B, 0.28f);
        float frac = (total > 0) ? fminf((float)done / (float)total, 1.0f) : 0.0f;
        // A copy's bar by bytes: a big file (an emulator's hard disk) moves it too.
        if (copying && bytesTotal > 0) frac = (float)((double)std::min(bytesDone, bytesTotal) / (double)bytesTotal);
        if (frac > 0.0f) drawRoundedRect(barX, barY, barW * frac, barH, barH * 0.5f, accR, accG, accB, 1.0f);
        // current game (clipped), and under it the art downloading and its speed
        std::string s = status;
        if (measureText(s.c_str(), 0.95f * sf) > pw * 0.9f) {
            while (s.size() > 4 && measureText((s + "...").c_str(), 0.95f * sf) > pw * 0.9f) {
                while (s.size() > 1 && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();   // a whole letter
                s.pop_back();
            }
            s += "...";
        }
        centered(s.c_str(), py + ph * 0.68f, 0.95f * sf, t2R, t2G, t2B, 1.0f);
        if (!what.empty() && !moving && !copying) {
            std::string dl = trDyn(what.c_str());
            char sp[32] = "";
            if (bps >= 1024.0 * 1024.0) snprintf(sp, sizeof(sp), "%.1f MB/s", bps / (1024.0 * 1024.0));
            else if (bps >= 1024.0) snprintf(sp, sizeof(sp), "%.0f KB/s", bps / 1024.0);
            if (sp[0]) dl += std::string("  ·  ") + sp;
            centered(dl.c_str(), py + ph * 0.79f, 0.85f * sf, t2R, t2G, t2B, 0.85f);
        }
        if (mScrapeBusyNote)
            centered(trDyn("Clearing boxart has to wait until this scrape finishes."),
                     py + ph * 0.29f, 0.85f * sf, t2R, t2G, t2B, 1.0f);
        // The look after a game's move, shown because a launch waits on it or it is slow
        // (emuMoveWaitShow, emuMoveWaitTick): what starts after it, and the slow card.
        if (copying && !mEmuWaitNote.empty())
            centered(mEmuWaitNote.c_str(), py + ph * 0.79f, 0.85f * sf, t1R, t1G, t1B, 1.0f);
        if (copying && !mEmuSlowNote.empty())
            centered(mEmuSlowNote.c_str(), py + ph * 0.29f, 0.85f * sf, accR, accG, accB, 1.0f);
        const char* hint = mBgScrapeRun.empty() ? trDyn("Press Circle to cancel")
                                                : trDyn("Circle: keep scraping in the background   Square: cancel");
        centered(themeButtonText(hint).c_str(), py + ph * 0.91f, 0.9f * sf, t2R, t2G, t2B, 0.9f);
        if (mBgScrapeRun.empty()) hintZones(themeButtonText(hint), py + ph * 0.91f, 0.9f * sf, {BTN_EAST});
        else                      hintZones(themeButtonText(hint), py + ph * 0.91f, 0.9f * sf, {BTN_EAST, BTN_WEST});
    }
}

} // namespace android
