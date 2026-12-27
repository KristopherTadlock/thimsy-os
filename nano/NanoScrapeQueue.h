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

// How a Nano home and the background scrape service (gammaos-nano-scrape) talk. A scrape runs in
// the service so it outlives the home (which exits when it starts a game) and is the same scrape
// whichever home (the DRM home or the overlay) is on screen. A home puts the games in a request file
// in kQueueDir, named with a new run token, and sets kRunProp to the token, which starts the
// service; the service takes only that run's requests. While it runs, more
// requests can be added; it takes them one at a time, oldest first, and exits when none is left. It
// writes its progress to kProgressPath a few times a second and appends each finished game to
// kResultsPath as a line of JSON; every home applies the lines it has not seen to its manifest.
// Setting kCancelProp to the run token stops the run and drops the waiting requests. Taking the
// last request and the final progress happen under QueueLock, as does a home adding a request, so
// a request added as the run ends is never lost: the home sees it ended and starts a new one.

#ifndef GAMMAOS_NANO_SCRAPE_QUEUE_H
#define GAMMAOS_NANO_SCRAPE_QUEUE_H

#include "NanoScraper.h"

#include <functional>
#include <string>
#include <vector>

namespace android {
namespace nanoscraper {

constexpr const char* kQueueDir     = "/data/system/nano_scrape/queue.d";
constexpr const char* kQueueLock    = "/data/system/nano_scrape/queue.lock";
constexpr const char* kProgressPath = "/data/system/nano_scrape/progress";
constexpr const char* kResultsPath  = "/data/system/nano_scrape/results.jsonl";
constexpr const char* kRunProp      = "sys.gammaos.nano.scrape_run";
constexpr const char* kCancelProp   = "sys.gammaos.nano.scrape_cancel";
constexpr const char* kServiceProp  = "init.svc.gammaos-nano-scrape";

struct QueueJob {
    std::string romPath;
    std::string displayName;
    std::string sysName;
    std::string queryName;             // user title override as the search query ("" = filename)
    int engine = 0;                    // Engine
    // The system's own account, over the global one ("" = the global one). The rest of the
    // credentials the service reads itself (globalCredentials), but for the region (Queue::region).
    std::string ssUser, ssPass, tgdbKey;
    PlatformIds plat;
    bool wantBox = true, wantFan = true;   // false: the game has art; fetch only missing extras
    // Overwrite off and no metadata for the game in Nano's index or its ES-DE gamelist
    // (metadataMissing): it is looked up even when its art and extra media are all there.
    bool needMeta = false;
    std::vector<ExtraMediaJob> extras;     // type and stem
    // A copy of an extra already counts under haveDirs[i] + <subdir>/ + haveNames[k] (none: overwrite).
    std::vector<std::string> haveDirs, haveNames;
    ArtDest art;                           // where the cover and fan art go ("" = the cache folder)
};

struct Queue {
    std::string run;
    std::string cacheDir;              // where covers and fan art go
    // The Scrape Region as it was when the games were queued (addRequest sets it): a request can wait
    // for hours, and the setting may be another by then.
    std::string region;
    bool wantBox = true, wantFan = true;
    std::vector<QueueJob> jobs;
};

// Holds the queue lock (flock) while it lives.
class QueueLock {
public:
    QueueLock();
    ~QueueLock();
    QueueLock(const QueueLock&) = delete;
    QueueLock& operator=(const QueueLock&) = delete;
    bool held() const { return mHeld; }
private:
    int mFd;
    bool mHeld = false;
};

// With the lock held: add a request (to run q.run), claim the run's oldest (set aside so nothing
// else takes it; "" when none is left), drop the run's, drop every other run's.
// addRequest leaves out the jobs the run already has (waiting, being scraped or done and not
// failed: the same game, asked for the same way, runHasJob), so q.jobs is what was added
// (none: no request). A request of one game always goes in: one game is asked for on purpose.
bool addRequest(Queue& q);
// A run token as the home makes it (a decimal sequence number, or "none"): it names files in
// kQueueDir, so anything else (a property any root process can set) is refused.
bool validRunToken(const std::string& run);
// A job's account (the system's own, else the shared one).
Credentials jobCredentials(const QueueJob& j, const Credentials& base);
// The shared credentials for request q: base, with the region the games were queued with.
inline Credentials requestCredentials(const Queue& q, Credentials base) {
    if (!q.region.empty()) base.region = q.region;
    return base;
}
// What makes two jobs of a run the same scrape: all that changes what is asked for or where it goes.
// So a system queued again after its platform, the region or Overwrite was changed goes in, as does a
// folder's second system. Not the system's name, nor needMeta: a lookup for the art brings the
// metadata too. keep: the job's own art.keep (Overwrite off), or false for the job that would do all
// of this one's work and more (runHasJob).
inline std::string jobKeyText(const Queue& q, const QueueJob& j, const Credentials& c, bool keep) {
    constexpr char kSep = '\x1f';
    const size_t account = std::hash<std::string>{}(c.ssUser + kSep + c.ssPass + kSep + c.tgdbKey);
    std::string k = j.romPath + kSep + j.queryName + kSep + std::to_string(j.engine) + kSep + std::to_string(account) +
                    kSep + c.region + kSep + std::to_string(j.plat.ss) + kSep + std::to_string(j.plat.tgdb) + kSep +
                    j.art.box + kSep + j.art.fan + kSep;
    k += q.wantBox && j.wantBox ? '1' : '0';
    k += q.wantFan && j.wantFan ? '1' : '0';
    k += keep ? '1' : '0';
    for (const auto& x : j.extras) k += kSep + std::to_string(x.type) + kSep + x.stem;
    return k;
}
inline size_t jobKey(const Queue& q, const QueueJob& j, const Credentials& c, bool keep) {
    return std::hash<std::string>{}(jobKeyText(q, j, c, keep));   // a large library keeps 8 bytes a game
}
// The run already has job j (key: its own jobKey) among keys, the jobs it was given and that did not
// fail: the same one, or with Overwrite off the same one with Overwrite on, which fetches all that j
// would. The other way round is a new job: Overwrite turned on asks again.
template <class Keys>
bool runHasJob(const Keys& keys, size_t key, const Queue& q, const QueueJob& j, const Credentials& c) {
    if (keys.empty()) return false;
    return keys.count(key) > 0 || (j.art.keep && keys.count(jobKey(q, j, c, false)) > 0);
}
// The worker, for a job that failed: queued again, it is tried again.
void ledgerForget(const std::string& run, size_t key);
std::string claimRequest(const std::string& run);
void clearRequests(const std::string& run);
void clearOtherRequests(const std::string& keep);
// Without the lock (a large one takes a while to parse): read a claimed request. The caller
// removes it (it can hold an account).
bool readClaimed(const std::string& path, Queue* q);
// The games in the run's requests still waiting or claimed (from the file names; no lock needed).
int queuedJobCount(const std::string& run);
// The newest run with a request waiting ("" = none).
std::string newestWaitingRun();
// With the lock held: when the progress still says run runs but the service is gone, says it
// stopped, so no home reports it again.
void endDeadRun(const std::string& run);

struct Progress {
    std::string run;
    bool running = false;
    bool cancelled = false;
    int done = 0, total = 0, hits = 0, fail = 0, skip = 0;   // total counts the waiting requests too
    double bps = 0.0;
    std::string what;                  // the art downloading now ("Manual"), "" between files
    std::string status;                // "System / Game"
    std::string error;                 // English; the home translates it
};

bool writeProgress(const Progress& p);
bool readProgress(Progress* p);

// One finished game. extrasOnly: the job fetched only extra media, keeping the entry's art.
// artOnly: no lookup (the game had what the scrape wants: only the art already at its ES-DE names,
// kept), or a lookup the service answered "not found" (notFound). A home adds that to the game's
// entry and keeps the rest of it.
struct Result {
    std::string rom;
    std::string box, fan, title, scraper;
    std::string synopsis, genre, players, rating, releaseDate, developer, publisher;
    long long when = 0;
    bool extrasOnly = false;
    int extrasTried = 0, extrasMissing = 0;
    std::vector<std::string> extrasWritten;
    int kept = 0;          // ScrapeOutcome::kept
    int later = 0;         // ScrapeOutcome::later
    bool force = false;    // the job replaced what was there (Overwrite, or one game on request)
    bool artOnly = false;
    bool matched = false;    // the service knew the game (ScrapeOutcome::matched), title or not
    bool notFound = false;   // the service (scraper) said it does not know the game (rememberNotFound)
    std::string query;       // the search name the lookup was asked with ("" = the file name)
    // With notFound, the rest of what it was asked with (LookupAsk): the platform id, and the ROM
    // file's romStamp.
    int plat = 0;
    std::string file;
};

std::string resultLine(const Result& r);   // no newline
bool parseResultLine(const std::string& line, Result* r);

// The credentials every system shares: the persist.gammaos.scraper.* props, with the built-in
// developer credentials when those are unset.
Credentials globalCredentials();

// True when a copy of extra medium type is already under one of the job's folders.
bool extraMediaPresent(const QueueJob& j, int type);

// tools/android-games marks its icons, which are not scraped media.
bool isAndroidGamesIcon(const std::string& path);

// A ROM file's size and change time ("<bytes>-<mtime>"; "" = not readable): another file at the
// same name asks a service again about a game it did not know (LookupAsk::file).
std::string romStamp(const std::string& path);

// 1 on a device with about 1 GB of RAM or less, else kMaxScrapeThreads.
int scrapeThreadCap();

} // namespace nanoscraper
} // namespace android

#endif // GAMMAOS_NANO_SCRAPE_QUEUE_H
