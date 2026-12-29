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

#include <errno.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstddef>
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

// An ES-DE imageType token Nano's single cover stands in for.
inline bool boxLikeType(const std::string& t) {
    return t == "cover" || t == "boxart" || t == "box" || t == "2dbox" || t == "box2d" || t == "image" ||
           t == "miximage";
}

// Whether Nano's own cover or fan art stands in for an ES-DE image type listed before this one (the types are
// separated by commas or spaces and tried in that order).
inline bool standsInBefore(const std::string& type, const std::string& imageTypes, bool haveBox, bool haveFanart) {
    for (size_t p = 0; p <= imageTypes.size();) {
        size_t q = imageTypes.find_first_of(", \t\r\n", p);
        if (q == std::string::npos) q = imageTypes.size();
        const std::string t = imageTypes.substr(p, q - p);
        p = q + 1;
        if (t == type) return false;
        if ((haveBox && boxLikeType(t)) || (haveFanart && t == "fanart")) return true;
    }
    return false;
}

// A game of the Android Games system: a ".app" file with the package of an installed app.
inline bool appFile(const std::string& rom) {
    return rom.size() > 4 && rom.compare(rom.size() - 4, 4, ".app") == 0;
}

// The package such a file names on its first line, read as the Android Games helper reads it
// (GameFiles.packageOf): without the byte order mark a Windows editor puts first, and without the activity
// that may follow the package after a slash.
inline std::string appFilePackage(const std::string& line) {
    size_t from = line.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    size_t to = std::min(line.find('/', from), line.size());
    while (from < to && (unsigned char)line[from] <= ' ') from++;
    while (to > from && (unsigned char)line[to - 1] <= ' ') to--;
    return line.substr(from, to - from);
}

// ".../androidgames/<name>.app": a file of the Android Games folder, on internal storage or a card.
inline bool androidGamesFile(const std::string& rom) {
    static const std::string kFolder = "/androidgames";
    const size_t name = rom.find_last_of('/');
    return appFile(rom) && name != std::string::npos && name >= kFolder.size() && rom.size() > name + 5 &&
           rom.compare(name - kFolder.size(), kFolder.size(), kFolder) == 0;
}

// The Android Games helper (tools/android-games) keeps the app icon of each game it lists in a folder of
// its own (dir; "" on a platform without the helper): "<name>.png" for ".../androidgames/<name>.app".
// "" for any other game. The icon is no picture of the game's: it is shown only by androidGamesIconTurn.
inline std::string androidGamesIconFile(const std::string& dir, const std::string& rom) {
    if (dir.empty() || !androidGamesFile(rom)) return std::string();
    const size_t name = rom.find_last_of('/');
    return dir + rom.substr(name, rom.size() - 4 - name) + ".png";
}

// Whether a game for which none of these ES-DE image types (separated by commas or spaces; none = the
// cover) has a file shows its app icon: only where box art would show, and only when Nano has neither a
// cover of it nor, where the list names it, fan art.
inline bool androidGamesIconTurn(const std::string& imageTypes, bool haveBox, bool haveFanart) {
    if (haveBox) return false;
    bool any = false, box = false;
    for (size_t p = 0; p <= imageTypes.size();) {
        size_t q = imageTypes.find_first_of(", \t\r\n", p);
        if (q == std::string::npos) q = imageTypes.size();
        const std::string type = imageTypes.substr(p, q - p);
        p = q + 1;
        if (type.empty()) continue;
        any = true;
        if (type == "fanart" && haveFanart) return false;
        box = box || boxLikeType(type);
    }
    return box || !any;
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

// A game's file is surely gone: no such file, in a folder that is there. With its card out, its share not
// mounted or the folder itself away, the game may come back, and what the user set for it stays. volumeRoot
// (isVolumeRoot) tells a card's own top folder, which can stay there empty while the card is out.
inline bool romGone(const std::string& path, bool (*volumeRoot)(const std::string&)) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0 || errno != ENOENT) return false;
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) return false;
    const std::string dir = path.substr(0, slash);
    return !volumeRoot(dir) && stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// A picture by its name: the only kind of file deleting art may take. An index on a card can name any file.
inline bool isPictureName(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || dot + 1 == path.size()) return false;
    std::string ext = path.substr(dot + 1);
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "bmp" || ext == "gif";
}

// The pictures (1 cover, 2 fan art) a scrape still fetches for a game that has art: those the service had
// when last asked but that did not arrive (later: the network, a full card, a cancel) and that no one has
// put there since. A picture the service did not have is not among them.
inline int artStillToGet(int later, bool hasBox, bool hasFan) {
    return (hasBox ? 0 : later & 1) | (hasFan ? 0 : later & 2);
}

// The search name a scrape with Overwrite off asks for a game under ("" = its file name). title: the one the
// user typed (Rename / Edit Title). search: what the lookup that wrote the game's entry was asked under, which
// may be a name typed for that scrape only (Scrape with Custom Name). What the game still lacks is asked for
// under it, as another name may be another game; a title typed after it has cleared it (forgetSearch). later
// with no search: the file name found the game. An entry of an older build has neither, so the title counts.
inline std::string searchName(bool hasArt, int later, const std::string& search, const std::string& title) {
    return !search.empty() || (hasArt && later) ? search : title;
}

// The user typed or cleared the game's title, or reset its cover: the next scrape goes by the title or the
// file name again. Not while the game has art, which is only added to under the name that found it.
inline void forgetSearch(bool hasArt, std::string* search, int* later) {
    if (hasArt) return;
    search->clear();
    *later = 0;
}

// Joins what a lookup said about extra media (tried: those it asked for, gotMissing: those the service did not
// have) to the entry's note: media it did not ask for keep waiting.
inline void noteExtras(int* missing, long long* checkedAt, int tried, int gotMissing, long long when) {
    *missing = (*missing & ~tried) | gotMissing;
    if (tried) *checkedAt = when;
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

// curl's codes noConnection reads. NanoScraper.cpp checks them against curl's own header; this one
// needs no curl.
constexpr int kCurlNoProxyHost = 5;   // CURLE_COULDNT_RESOLVE_PROXY
constexpr int kCurlNoHost = 6;        // CURLE_COULDNT_RESOLVE_HOST
constexpr int kCurlNoConnect = 7;     // CURLE_COULDNT_CONNECT
constexpr int kCurlTimedOut = 28;     // CURLE_OPERATION_TIMEDOUT

// A request that failed because the device has no way out (Wi-Fi off or not connected), so the user
// is told that and not that the service failed: no name could be looked up (the service's, or the
// proxy's that Linux takes from the Wi-Fi network), or the kernel had no route (osErrno:
// CURLINFO_OS_ERRNO). nameFound: the lookup came to an end; a time-out before that is no name too.
// A server that refuses or does not answer is not that, nor is EHOSTUNREACH: it is also what a router
// says of a service that is switched off or behind a firewall. Where Wi-Fi was lost and the interface
// kept its address (Linux), the lookup itself fails (NanoScraper.cpp looks the name up again after a
// failure).
inline bool noConnection(int curlCode, long osErrno, bool nameFound) {
    if (curlCode == kCurlNoHost || curlCode == kCurlNoProxyHost) return true;
    if (curlCode == kCurlTimedOut) return !nameFound;
    return curlCode == kCurlNoConnect && (osErrno == ENETUNREACH || osErrno == ENETDOWN);
}

// The scrape's words for it, in English: the home translates them.
constexpr const char* kNoConnectionText = "No network connection. Connect to the Internet and try again.";

// Why games of a scrape failed, as its window and its notice say it. With no game that got art they
// show the reason in place of the counts.
struct ScrapeReason {
    bool service = false;    // text stays: what the service itself said (a bad login, a used-up quota), or stopped()
    bool offline = false;    // the device had no connection when last seen
    bool answered = false;   // the service has answered since the last request that got no answer
    int lost = 0;            // requests that got no answer
    int got = 0;             // requests that were answered
    std::string text;

    // A game failed. A lookup gives its own words (why); a cover or extra medium that did not download
    // has none. unanswered: the request got no answer; missing: as noConnection says. The first thing
    // the service itself said stays for good, and takes the place of a request that got no answer.
    // Else a missing connection counts before one: the request under way when Wi-Fi goes only times
    // out, the next ones find no way out.
    void failed(const std::string& why, bool unanswered, bool missing) {
        if (service) return;
        if (!unanswered && !missing) {
            service = true;
            offline = false;
            text = why;
            return;
        }
        offline = offline || missing;
        answered = false;
        lost++;
        if (text.empty()) text = why;
    }

    // No more games are asked for (why: the service refuses the account, the art cannot be saved). It takes
    // the place of anything before it, since it is why the rest is missing.
    void stopped(const std::string& why) {
        service = true;
        offline = false;
        text = why;
    }

    // The service answered about a game that then failed for its picture: the connection is there.
    void connected() { offline = false; }

    // The service knew a game or said it does not, or a download came.
    void reached() {
        connected();
        answered = true;
        got++;
    }

    // What to show ("" = nothing). Once the service answered again, a few requests that got no answer
    // do not hide that the other games were not found (hits: games that got art). Where most got none,
    // as with one of two services down, the games are not "not found" and the reason stays.
    std::string shown(int hits) const {
        if (offline) return kNoConnectionText;
        return !service && answered && got >= lost && hits == 0 ? std::string() : text;
    }
};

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

// The entry's note of missing extra media (noteExtras) is about the game a lookup under the name asked found:
// not when the entry was found under another name, or its last lookup found no game.
inline bool sameGameAsked(const std::string& search, const NotFoundNote& notFound, const std::string& asked) {
    return notFound.at <= 0 && search == asked;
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
