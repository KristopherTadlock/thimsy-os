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

// What a scrape asks a service for (NanoScrapeWorker.cpp), and which games a home leaves out of a
// scrape (NanoMenuScraper.cpp). Each lookup costs a request of the account's daily quota, so a game
// that already has what the scrape wants (its art and its metadata) is not looked up, and a game the
// service did not know waits before it is asked about again. The scrape service keeps the device
// awake while it runs (kScrapeWakeLock).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace android {
namespace nanoscraper {

// How long a game the service did not know, and extra media it did not have, wait: 24 hours
// (scrapewait-1). It was 30 days up to build 43.
constexpr long long kScrapeRecheckSecs = 24LL * 3600;

// Something the service answered at `at` (epoch seconds; 0 = never) still waits at `now`. A clock
// set back before the answer asks again.
inline bool recheckWaits(long long at, long long now) {
    if (at <= 0) return false;
    const long long age = now - at;
    return age >= 0 && age < kScrapeRecheckSecs;
}

// Extra media the service did not have when last asked (at checkedAt) is left out of a scrape while
// that answer still waits. Overwrite and Scrape This Game (recheck) ask again.
inline bool extrasMissingWaits(bool overwrite, bool recheck, long long checkedAt, long long now) {
    return !overwrite && !recheck && recheckWaits(checkedAt, now);
}

// The scrape service (NanoScrapeWorker.cpp) holds this kernel wakelock while it runs, so a scrape
// goes on when the screen goes off: by the power button or the lid (the screen timeout does not turn
// it off during a scrape: Nano holds the screen, screen_hold, while it follows one, and app_launched
// pins it over a game). The lock lapses on its own kScrapeWakeLockMs after it was last armed, so a crashed
// service does not keep the device awake. The service arms it again every kScrapeWakeRearmMs
// while it runs and lets it go at the end, as Nano does with nano_mtp.
constexpr const char* kScrapeWakeLock = "nano_scrape";
constexpr long long kScrapeWakeLockMs = 60000;
constexpr long long kScrapeWakeRearmMs = 15000;

// The Android Games helper (tools/android-games, Art.java) marks the icons it saves as a game's art
// with a PNG tEXt chunk, "Software" = its package, right after the PNG signature and IHDR (8 + 25
// bytes; the chunk's length comes first). They stand in for art a game has not got, so a scrape
// replaces them. The package, and so the mark, had another name until 2026-11-11.
constexpr size_t kAndroidGamesMarkAt = 8 + 25 + 4;
constexpr const char* kAndroidGamesPackages[] = {"org.thimsy.androidgames", "org.gammaosnextimproved.androidgames"};
constexpr size_t kAndroidGamesHead = 96;   // bytes from the start of the file that hold either mark

// Whether a PNG file that starts with these n bytes carries the helper's mark.
inline bool androidGamesMark(const char* head, size_t n) {
    for (const char* pkg : kAndroidGamesPackages) {
        const std::string mark = std::string("tEXtSoftware") + '\0' + pkg;
        if (n >= kAndroidGamesMarkAt + mark.size() && mark.compare(0, mark.size(), head + kAndroidGamesMarkAt, mark.size()) == 0)
            return true;
    }
    return false;
}

// The pictures of a game the ES-DE app shows only when it has no miximage (Art.java's ESDE_ORDER).
inline constexpr const char* kEsdeAfterMiximages[] = {"screenshots", "titlescreens", "covers"};

// The name of the helper's miximage of a game that has the picture art, which the ES-DE app would show
// before it: ".../androidgames/covers/G.jpg" gives ".../androidgames/miximages/G.png". "" for a file that
// is no such picture of an Android game in a media folder.
inline std::string androidGamesMiximage(const std::string& art) {
    const size_t name = art.find_last_of('/'), dot = art.find_last_of('.');
    if (name == std::string::npos || dot == std::string::npos || dot <= name + 1) return std::string();
    for (const char* folder : kEsdeAfterMiximages) {
        const std::string dir = std::string("/androidgames/") + folder;
        if (name < dir.size() || art.compare(name - dir.size(), dir.size(), dir) != 0) continue;
        return art.substr(0, name - dir.size()) + "/androidgames/miximages" + art.substr(name, dot - name) + ".png";
    }
    return std::string();
}

// When Nano looks for the helper's icons again after it asked the helper to run (NanoMenu::androidGamesSync):
// the helper works on its own and does not say when it is done, so a few times over the next minute.
class AndroidGamesLooks {
public:
    void start(int64_t nowMs) { mStartMs = nowMs; mNext = 0; }
    bool waiting() const { return mNext < kCount; }
    // True once for each time that has come (once for several that passed together).
    bool due(int64_t nowMs) {
        const int before = mNext;
        while (mNext < kCount && nowMs - mStartMs >= kAfterMs[mNext]) mNext++;
        return mNext > before;
    }

private:
    static constexpr int kCount = 6;
    static constexpr int64_t kAfterMs[kCount] = {2000, 5000, 10000, 20000, 40000, 60000};
    int64_t mStartMs = 0;
    int mNext = kCount;
};

// A game's picture as NanoMenu::esdeGameMediaPath remembers it: the file ("" = none), and whether it is
// a helper's icon, which stands in only until the game has a picture.
struct GameMediaHit {
    std::string path;
    bool icon = false;

    // Art that came since (a card mounted, a picture the user added) may take this one's place, so it
    // is looked up again when the misses are.
    bool provisional() const { return path.empty() || icon; }
};

// The files found for a game, offered in the order they are tried: the first picture wins, and the
// first icon only when no picture is offered, in any folder and of any type.
class GameMediaPick {
public:
    // skipIcons: an icon counts for nothing (androidGamesIconSkipped).
    explicit GameMediaPick(bool skipIcons = false) : mSkipIcons(skipIcons) {}
    // True when the file was a picture: the search is over.
    bool offer(const std::string& path, bool icon) {
        if (!mPicture.empty()) return true;
        if (!icon) mPicture = path;
        else if (!mSkipIcons && mIcon.empty()) mIcon = path;
        return !icon;
    }
    GameMediaHit result() const {
        GameMediaHit h;
        h.icon = mPicture.empty() && !mIcon.empty();
        h.path = h.icon ? mIcon : mPicture;
        return h;
    }

private:
    bool mSkipIcons;
    std::string mPicture, mIcon;
};

// Whether a list of ES-DE image types (separated by commas or spaces) names this one.
inline bool imageTypesName(const std::string& types, const std::string& type) {
    size_t p = 0;
    while (p <= types.size()) {
        size_t q = types.find_first_of(", \t\r\n", p);
        if (q == std::string::npos) q = types.size();
        if (q > p && types.compare(p, q - p, type) == 0) return true;
        p = q + 1;
    }
    return false;
}

// Nano's own art of a game shows before a helper's icon: its cover whatever is asked for, and its fan
// art where the theme's image types list it (esdeGameMediaTex draws them when no file is found).
inline bool androidGamesIconSkipped(const std::string& imageTypes, bool haveCover, bool haveFanart) {
    return haveCover || (haveFanart && imageTypesName(imageTypes, "fanart"));
}

// What the service writes to /sys/power/wake_lock: the name and the timeout in nanoseconds.
inline std::string scrapeWakeLockLine() {
    return std::string(kScrapeWakeLock) + " " + std::to_string(kScrapeWakeLockMs * 1000000LL);
}

// The lock is armed again when it was never armed (lastMs 0), when kScrapeWakeRearmMs passed since,
// or when the clock went back.
inline bool scrapeWakeRearm(long long lastMs, long long nowMs) {
    return lastMs <= 0 || nowMs < lastMs || nowMs - lastMs >= kScrapeWakeRearmMs;
}

struct ScrapePlan {
    bool box = false;      // fetch the cover
    bool fan = false;      // fetch the fan art
    bool meta = false;     // the lookup is for the title and metadata, with no art to fetch (scrapeRom's metaOnly)
    bool lookup = false;   // ask the service at all
};

// keep: Overwrite is off (ArtDest::keep), so a picture already at the game's ES-DE name is its own.
// wantBox / wantFan: the job asks for the cover / fan art; haveBox / haveFan: a picture is at its
// name (any image type). wantExtras: the job asks for extra media; extrasLeft: how many of those are
// not there yet. needMeta: the game has no metadata yet (QueueJob::needMeta, metadataMissing). A job
// with nothing left to fetch and its metadata there makes no request. One whose metadata is missing
// is looked up, also with all its art there: that art stays, nothing is downloaded for it. A job
// that asks for nothing goes on as before (scrapeRom answers that scraping is off, without a
// request). With Overwrite on, needMeta changes nothing.
inline ScrapePlan planScrape(bool keep, bool wantBox, bool haveBox, bool wantFan, bool haveFan,
                             bool wantExtras, size_t extrasLeft, bool needMeta) {
    ScrapePlan p;
    p.box = wantBox && !(keep && haveBox);
    p.fan = wantFan && !(keep && haveFan);
    const bool meta = keep && needMeta;
    p.meta = meta && !p.box && !p.fan;
    p.lookup = p.box || p.fan || extrasLeft > 0 || meta || !(wantBox || wantFan || wantExtras);
    return p;
}

// What counts as a game's metadata (scrape44-9). A value ES-DE writes for "not set" ("unknown", a
// rating of 0) is no value.
inline bool metaValue(const std::string& v) {
    if (v.empty()) return false;
    bool zero = true;
    for (char c : v) zero = zero && (c == '0' || c == '.');
    if (zero) return false;
    static const char kUnknown[] = "unknown";
    if (v.size() != sizeof(kUnknown) - 1) return true;
    for (size_t i = 0; i < v.size(); i++) {
        const char c = v[i] >= 'A' && v[i] <= 'Z' ? (char)(v[i] - 'A' + 'a') : v[i];
        if (c != kUnknown[i]) return true;
    }
    return false;
}

// The text a scrape writes besides the title, as one place holds it (Nano's index entry, or the
// game's entry in its ES-DE gamelist). Any one of them is metadata. The title alone is not: a
// Rename, or the play counts Nano and ES-DE keep, write a gamelist entry with a name and nothing
// a lookup would give.
inline bool hasMetadata(const std::string& desc, const std::string& genre, const std::string& players,
                        const std::string& rating, const std::string& date, const std::string& developer,
                        const std::string& publisher) {
    return metaValue(desc) || metaValue(genre) || metaValue(players) || metaValue(rating) ||
           metaValue(date) || metaValue(developer) || metaValue(publisher);
}

// An index entry a lookup wrote (its scraper is a service). The service described the game as far
// as it could, also when it had no text. Not an entry with only kept art or a "not found" (no
// scraper), nor a cover picked by hand ("manual").
inline bool lookedUp(const std::string& scraper) {
    return scraper == "screenscraper" || scraper == "thegamesdb";
}

// A home asks the service for a game's metadata (QueueJob::needMeta) when Overwrite is off, the
// scrape asks for something (Boxart, Fan Art or an extra medium), and no place describes the game:
// no lookup wrote its index entry, and neither that entry nor its ES-DE gamelist entry has metadata.
inline bool metadataMissing(bool overwrite, bool asksSomething, bool indexLookedUp, bool indexHasMeta,
                            bool gamelistHasMeta) {
    return !overwrite && asksSomething && !indexLookedUp && !indexHasMeta && !gamelistHasMeta;
}

// The answer to remember: the service said it does not know the game. Not a network, quota or
// server error, and not a lookup a cancel cut short.
inline bool rememberNotFound(bool notFound, bool networkFail, bool cancelled) {
    return notFound && !networkFail && !cancelled;
}

// What a lookup was asked with. A game the service did not know is asked again once any of it
// changes: another service, a search name typed since (Rename / Edit Title), the system's platform
// set again (a wrong one is a common reason for "not found"), or another file at the same name.
struct LookupAsk {
    std::string by;      // the service: "screenscraper" | "thegamesdb"
    std::string query;   // the search name ("" = the file name)
    int plat = 0;        // the platform id it went by (PlatformIds::ss or tgdb, as the system has it)
    std::string file;    // the ROM file's size and change time (romStamp; "" = not readable)
};

inline bool sameAsk(const LookupAsk& a, const LookupAsk& b) {
    return a.by == b.by && a.query == b.query && a.plat == b.plat && a.file == b.file;
}

// A game's "not found" as its index entry keeps it: when (epoch seconds; 0 = none) and what was
// asked.
struct NotFoundNote {
    long long at = 0;
    LookupAsk ask;
};

// A lookup's result joins the entry's note: a new "not found" replaces it, a service that knew the
// game (matched, with or without a title) clears it, and anything else (no lookup, a failure)
// leaves it as it is.
inline void noteLookup(NotFoundNote* note, const NotFoundNote& result, bool matched) {
    if (result.at > 0) *note = result;
    else if (matched) *note = NotFoundNote();
}

// A home leaves a game out of a scrape while the service, asked the same way (sameAsk), said it
// did not know the game less than 24 hours ago (recheckWaits). Overwrite and Scrape This Game
// (recheck) ask again. A clock set back asks again too.
inline bool notFoundWaits(bool overwrite, bool recheck, const NotFoundNote& note, const LookupAsk& ask,
                          long long now) {
    if (overwrite || recheck || note.at <= 0 || !sameAsk(note.ask, ask)) return false;
    return recheckWaits(note.at, now);
}

// A result with no lookup joins the entry: each picture it found replaces the entry's, with its
// kept bit (1 cover, 2 fan art: a picture the ES-DE folder had, never deleted by Nano). The rest
// of the entry stays.
inline void mergeKeptArt(std::string* box, std::string* fan, int* kept, const std::string& gotBox,
                         const std::string& gotFan, int gotKept) {
    if (!gotBox.empty()) { *box = gotBox; *kept = (*kept & ~1) | (gotKept & 1); }
    if (!gotFan.empty()) { *fan = gotFan; *kept = (*kept & ~2) | (gotKept & 2); }
}

// A lookup that failed (a "not found", an error) for a game whose wanted cover and fan art were all
// at their ES-DE names (fetchBox and fetchFan false: only the metadata or extra media were asked):
// that kept art joins the index, as it would with no lookup (the kept bits it adds). Not when a
// cover or fan art was still to fetch: listed in the index, the game would be left out and the
// missing one never fetched.
inline int keptArtAfterFailure(bool fetchBox, bool fetchFan, int kept) {
    return fetchBox || fetchFan ? 0 : kept & 3;
}

// The scraper a lookup's full result leaves in the game's entry. A cover picked by hand (Set
// Boxart: "manual") stays one when the result brought no cover, so it keeps its place in the ES-DE
// theme and over a PICO-8 cart: only the title and metadata join it.
inline std::string resultScraper(const std::string& oldScraper, bool oldHasBox, bool resultHasBox,
                                 const std::string& got) {
    return oldScraper == "manual" && oldHasBox && !resultHasBox ? oldScraper : got;
}

}  // namespace nanoscraper
}  // namespace android
