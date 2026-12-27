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

// gammaos-nano-scrape: the background scrape service (see NanoScrapeQueue.h). init starts it when a
// home sets sys.gammaos.nano.scrape_run; it scrapes the queued requests and exits. It links only the
// scraper, not the rest of Nano, so it costs little memory next to a running game. It keeps the
// device awake while it runs (kScrapeWakeLock), so a scrape goes on with the screen off.

#define LOG_TAG "GammaOSNanoScrape"

#include "NanoScrapeFetch.h"
#include "NanoScrapePlan.h"
#include "NanoScrapeQueue.h"
#include "NanoScraper.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

using namespace android::nanoscraper;

namespace {

// The kernel wakelock (kScrapeWakeLock): armed with a timeout, so it lapses on its own if the
// service dies, and let go at the end. init gives the service BLOCK_SUSPEND for it. A failure is
// logged once, not at every re-arm.
void writeWakeNode(const char* node, const std::string& line) {
    static std::atomic<bool> warned{false};
    const int fd = open(node, O_WRONLY | O_CLOEXEC);
    const bool ok = fd >= 0 && write(fd, line.data(), line.size()) == (ssize_t)line.size();
    if (!ok && !warned.exchange(true)) ALOGW("%s: %s", node, strerror(errno));
    if (fd >= 0) close(fd);
}

long long monoMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Called at the start and by the reporter a few times a second: arms the lock again when it is due.
void stayAwake(long long* lastMs) {
    const long long now = monoMs();
    if (!scrapeWakeRearm(*lastMs, now)) return;
    if (*lastMs <= 0) ALOGI("staying awake while the scrape runs (%s)", kScrapeWakeLock);
    *lastMs = now;
    writeWakeNode("/sys/power/wake_lock", scrapeWakeLockLine());
}

void sleepAllowed() {
    writeWakeNode("/sys/power/wake_unlock", kScrapeWakeLock);
    ALOGI("scrape over: sleep allowed again");
}

// How many games a device with about 1 GB of RAM looks up before it fetches their extra media: what is kept of
// each until then (its media's addresses, about 10 KB with every kind on) would otherwise grow with the library
// until the system ends the service, and every lookup would be made again at the next scrape.
constexpr size_t kLowRamBatch = 1000;

// The service refusing the account this often in a row is no hiccup: the rest is not asked for.
constexpr int kRefusals = 3;

// Why FILE could not be saved now (English, as Progress::error), or nullptr.
const char* notSavable(const std::string& file, uint64_t need) {
    switch (nanoscrapefetch::placeFor(file, need, isVolumeRoot)) {
        case nanoscrapefetch::Place::Ok: return nullptr;
        case nanoscrapefetch::Place::Full: return "There is not enough free space for more box art.";
        case nanoscrapefetch::Place::ReadOnly: return "Boxart folder: not writable";
        case nanoscrapefetch::Place::Away: break;
    }
    return "Boxart folder is not available. Insert the SD card or pick another folder.";
}

struct Run {
    std::string token;                // the run: the first request's
    Queue q;                          // the request scraping now
    std::vector<Credentials> creds;   // per job
    std::unordered_set<size_t> seen; // the jobs the run had and did not fail (jobKey)
    std::vector<size_t> keys;         // per job
    int before = 0;                   // the games of the earlier requests

    std::mutex m;
    Progress p;                       // under m
    ScrapeReason reason;              // why games failed, under m; p.error is what it shows
    bool changed = true;              // p changed since it was last written
    std::vector<std::pair<std::string, double>> slots;   // each thread's download and speed
    int resultsFd = -1;
    bool resultsLost = false;         // under m: a result could not be written, so no home learns of it
    int refusals = 0;                 // under m: how often in a row the service refused the account asked now
    std::string refusedBy;            // under m: what it said, once that is certain (kRefusals)
    std::atomic<bool> cancel{false};
    std::condition_variable wake;
    bool finished = false;
    long long awakeMs = 0;            // when the wakelock was last armed (stayAwake: by main, then the reporter)

    void append(const Result& r) {   // under m
        const std::string line = resultLine(r) + "\n";
        const ssize_t n = resultsFd >= 0 ? write(resultsFd, line.data(), line.size()) : -1;
        if (n != (ssize_t)line.size()) {
            ALOGW("results: write failed: %s", strerror(errno));
            if (n > 0) (void)!write(resultsFd, "\n", 1);   // end the torn line so the next one parses
            resultsLost = true;
        }
    }

    void setStatus(const QueueJob& j) {
        std::lock_guard<std::mutex> lk(m);
        p.status = j.sysName + " / " + j.displayName;
        changed = true;
    }

    // Takes the request's games (under m), without the ones the run already had, and works out
    // each game's account. A game asked for the same way again (the same system queued twice) is
    // scraped once; one that failed, or is asked for another way (runHasJob), is scraped again.
    void prepare() {
        const Credentials base = requestCredentials(q, globalCredentials());
        std::vector<QueueJob> jobs;
        creds.clear();
        keys.clear();
        for (auto& j : q.jobs) {
            Credentials c = jobCredentials(j, base);   // the system's own account, else the shared one
            const size_t key = jobKey(q, j, c, j.art.keep);
            if (q.jobs.size() > 1 && runHasJob(seen, key, q, j, c)) continue;   // one game is asked for on purpose
            jobs.push_back(std::move(j));
            creds.push_back(std::move(c));
            keys.push_back(key);
        }
        // Only against earlier requests: one game in two systems (one folder) is looked up for both.
        for (const auto& k : keys) seen.insert(k);
        if (jobs.size() != q.jobs.size()) ALOGI("%zu games already in this run", q.jobs.size() - jobs.size());
        q.jobs = std::move(jobs);
        mkdir(q.cacheDir.c_str(), 0700);
        updateTotal();
    }

    void updateTotal() {   // under m
        const int total = before + (int)q.jobs.size() + queuedJobCount(token);
        if (total != p.total) { p.total = total; changed = true; }
    }

    // Writes the progress when it changed, and notices a cancel and requests added, a few times a
    // second. It keeps the wakelock armed while the run goes on.
    void reporter() {
        std::unique_lock<std::mutex> lk(m);
        while (!finished) {
            wake.wait_for(lk, std::chrono::milliseconds(250));
            if (finished) break;
            stayAwake(&awakeMs);
            char c[PROPERTY_VALUE_MAX] = {};
            property_get(kCancelProp, c, "");
            if (token == c) cancel = true;
            updateTotal();
            if (changed) {
                Progress copy = p;
                changed = false;
                lk.unlock();
                writeProgress(copy);
                lk.lock();
            }
        }
    }

    void go();
};

// Each game's lookup, cover and fan art first (each result written as soon as it is saved), then
// its extra media, images before manuals and videos. Games that share an account run together on
// as many threads as the account allows.
void Run::go() {
    const bool wantBox = q.wantBox, wantFan = q.wantFan;
    const std::vector<QueueJob>& jobs = q.jobs;
    std::function<bool()> cancelled = [this] { return cancel.load(); };

    // Runs fn(0..n-1) on up to `threads` threads, this one included.
    auto pool = [&](int threads, size_t n, const std::function<void(size_t)>& fn) {
        std::atomic<size_t> next{0};
        auto runSlot = [&](int slot) {
            setDownloadReporter([this, slot](const std::string& what, double bps) {
                std::lock_guard<std::mutex> lk(m);
                if ((int)slots.size() <= slot) slots.resize(slot + 1);
                auto& s = slots[slot];
                s.second = (what != s.first || bps <= 0.0 || s.second <= 0.0) ? bps : s.second * 0.5 + bps * 0.5;
                s.first = what;
                if (!what.empty()) p.what = what;
                double total = 0.0;
                bool busy = false;
                for (const auto& o : slots) { busy |= !o.first.empty(); total += o.second > 0.0 ? o.second : 0.0; }
                if (!busy) p.what.clear();
                p.bps = total;
                changed = true;
            });
            for (size_t i; !cancelled() && (i = next++) < n;) fn(i);
            setDownloadReporter(nullptr);
        };
        std::vector<std::thread> helpers;
        for (int s = 1; s < threads && (size_t)s < n; s++) helpers.emplace_back(runSlot, s);
        runSlot(0);
        for (auto& t : helpers) t.join();
    };

    struct Work {
        std::vector<ExtraMediaJob> extras;   // the job's extra media not already there
        ScrapeOutcome r;
        bool box = false, fan = false, extrasOnly = false;
        int tried = 0, missing = 0;    // extra media asked about / the service did not have
        bool published = false;        // its cover / fan art went out after the lookup
        int downloads = 0;             // extra media still to fetch (under m)
    };
    std::vector<Work> work(jobs.size());

    auto resultFor = [&](size_t i, const Work& w) {
        Result e;
        e.rom = jobs[i].romPath;
        e.box = w.r.boxFile; e.fan = w.r.fanFile; e.title = w.r.title;
        e.synopsis = w.r.synopsis; e.genre = w.r.genre; e.players = w.r.players;
        e.rating = w.r.rating; e.releaseDate = w.r.releaseDate;
        e.developer = w.r.developer; e.publisher = w.r.publisher;
        e.scraper = (jobs[i].engine == (int)ENGINE_THEGAMESDB) ? "thegamesdb" : "screenscraper";
        e.when = (long long)time(nullptr);
        e.extrasOnly = w.extrasOnly; e.extrasTried = w.tried; e.extrasMissing = w.missing;
        e.kept = w.r.kept;
        e.later = w.r.later;
        e.force = !jobs[i].art.keep;
        e.matched = w.r.matched;
        e.query = jobs[i].queryName;
        // A game the service did not know waits before it is asked about again, until it would be
        // asked another way (notFoundWaits, LookupAsk).
        e.notFound = rememberNotFound(w.r.notFound, w.r.networkFail, cancelled());
        if (e.notFound) {
            e.plat = jobs[i].engine == (int)ENGINE_THEGAMESDB ? jobs[i].plat.tgdb : jobs[i].plat.ss;
            e.file = romStamp(jobs[i].romPath);
        }
        return e;
    };

    // Counts a game once all its work is done and writes what it got.
    auto finish = [&](size_t i) {
        Work& w = work[i];
        const ScrapeOutcome& r = w.r;
        bool extraFailed = r.later != 0;   // the service had it, but the download or save failed (retried next time)
        int unusable = 0;           // what the service had was not a usable file: as good as missing
        std::vector<std::string> written;
        for (const auto& x : w.extras) {
            if (!x.written.empty()) written.push_back(x.written);
            else if (x.offered) extraFailed = true;
            else if (!x.url.empty()) unusable |= 1 << x.type;
        }
        if (w.tried) { w.tried |= unusable; w.missing |= unusable; }
        const bool anyExtra = !written.empty();
        const bool ok = r.ok || anyExtra;
        const bool stopped = cancelled();   // a lookup or download the cancel cut short is no failure
        if (stopped) extraFailed = false;
        std::lock_guard<std::mutex> lk(m);
        const int failedBefore = p.fail;
        p.done++;
        changed = true;
        if (w.published) {
            // Its cover is already in: only what the extra media added.
            if (extraFailed) p.fail++; else p.hits++;
            if (anyExtra || unusable) {
                Result e;
                e.rom = jobs[i].romPath;
                e.when = (long long)time(nullptr);
                e.extrasOnly = true; e.extrasTried = unusable; e.extrasMissing = unusable;
                e.extrasWritten = std::move(written);
                append(e);
            }
        } else if (w.extrasOnly && !r.networkFail && !stopped) {
            // A game that has its art: failed when the service did not know it or media it should
            // get did not save, a hit when new media came, else up to date.
            if (!r.matched || extraFailed) p.fail++;
            else if (anyExtra) p.hits++;
            else p.skip++;
            Result e = resultFor(i, w);
            e.extrasWritten = std::move(written);
            append(e);
        } else if (ok) {
            // The art saved; media it should have got and did not still counts as a failure.
            if (extraFailed) p.fail++; else p.hits++;
            Result e = resultFor(i, w);
            e.extrasWritten = std::move(written);
            append(e);
        } else if (r.matched) {
            // The service knew the game, but no picture came: its title and text are kept. The game stays
            // without art in the index, so the next scrape asks for that again.
            if (!stopped) p.fail++;
            append(resultFor(i, w));
        } else {
            if (!stopped) p.fail++;
            // A service that did not know the game is remembered: every home notes it in the game's
            // entry. The art kept above joins it only when no cover or fan art was left to fetch
            // (keptArtAfterFailure), as it would with no lookup.
            const Result e = resultFor(i, w);
            const int kept = keptArtAfterFailure(w.box, w.fan, r.kept);
            if (e.notFound || kept) {
                Result a;
                a.rom = e.rom; a.when = e.when;
                if (e.notFound) {
                    a.scraper = e.scraper; a.notFound = true;
                    a.query = e.query; a.plat = e.plat; a.file = e.file;
                    a.extrasTried = e.extrasTried; a.extrasMissing = e.extrasMissing;
                }
                if (kept & 1) a.box = r.boxFile;
                if (kept & 2) a.fan = r.fanFile;
                a.kept = kept;
                a.artOnly = true;
                append(a);
            }
        }
        p.error = reason.shown(p.hits);
        if (p.fail != failedBefore) {   // queued again, it is tried again
            seen.erase(keys[i]);
            ledgerForget(token, keys[i]);
        }
        // Only the counts are needed from here on: a large library keeps nothing per game.
        w.r = ScrapeOutcome();
        std::vector<ExtraMediaJob>().swap(w.extras);
    };

    // Why nothing a lookup of this game would bring could be saved now, or nullptr.
    auto noPlace = [&](const QueueJob& j, const Work& w, bool meta) -> const char* {
        using nanoscrapefetch::kPictureRoom;
        if (const char* why = notSavable(kResultsPath, kPictureRoom)) return why;
        const std::string cached = q.cacheDir + "/";
        if (w.box)
            if (const char* why = notSavable(j.art.box.empty() ? cached : j.art.box, kPictureRoom)) return why;
        if (w.fan)
            if (const char* why = notSavable(j.art.fan.empty() ? cached : j.art.fan, kPictureRoom)) return why;
        if (w.box || w.fan || meta) return nullptr;
        const char* none = nullptr;
        for (const auto& x : w.extras) {   // one of them is enough to ask
            none = notSavable(x.stem, kExtraMedia[x.type].kind == EXTRA_IMAGE ? kPictureRoom
                                                                              : nanoscrapefetch::kKeepFreeBytes);
            if (!none) return nullptr;
        }
        return none;
    };

    // Pass 1: identify the game and fetch its cover and fan art.
    auto identify = [&](size_t i) {
        const QueueJob& j = jobs[i];
        Work& w = work[i];
        setStatus(j);
        for (const auto& x : j.extras)
            if (!extraMediaPresent(j, x.type)) w.extras.push_back(x);
        const bool box = wantBox && j.wantBox, fan = wantFan && j.wantFan;
        // A game without metadata (needMeta) gets the title and metadata too: not an extras-only result.
        w.extrasOnly = !box && !fan && !j.extras.empty() && !j.needMeta;
        // With Overwrite off, a cover or fan art already at its ES-DE name (ES-DE's own, or one the
        // index does not list) is the game's: checked before the lookup, as scrapeRom would after it.
        const std::string haveBox = box ? existingArt(j.art.box, j.art.keep) : std::string();
        const std::string haveFan = fan ? existingArt(j.art.fan, j.art.keep) : std::string();
        const ScrapePlan plan = planScrape(j.art.keep, box, !haveBox.empty(), fan, !haveFan.empty(),
                                           !j.extras.empty(), w.extras.size(), j.needMeta);
        w.box = plan.box; w.fan = plan.fan;
        if (!plan.lookup) {   // it has its art, extra media and metadata: no request
            std::lock_guard<std::mutex> lk(m);
            p.done++; p.skip++;
            changed = true;
            // Every home adds the art it found to its index, so the game is left out next time.
            if (!haveBox.empty() || !haveFan.empty()) {
                Result e;
                e.rom = j.romPath;
                e.box = haveBox; e.fan = haveFan;
                e.kept = (haveBox.empty() ? 0 : 1) | (haveFan.empty() ? 0 : 2);
                e.when = (long long)time(nullptr);
                e.artOnly = true;
                append(e);
            }
            return;
        }
        // Not asked for when the answer is known to be no, or nothing of it could be kept: each lookup is one
        // of the account's requests for the day. The game counts as failed and the scrape says why.
        std::string stop;
        {
            std::lock_guard<std::mutex> lk(m);
            stop = !refusedBy.empty() ? refusedBy : resultsLost ? std::string("Save failed") : std::string();
        }
        if (stop.empty())
            if (const char* why = noPlace(j, w, plan.meta)) stop = why;
        if (stop.empty()) {
            w.r = scrapeRom((Engine)j.engine, creds[i], j.romPath, j.displayName, j.plat, w.box, w.fan,
                            q.cacheDir, std::to_string(i), j.queryName, &w.extras, cancelled, j.art, plan.meta);
        } else {
            w.r.networkFail = true;
            w.r.error = stop;
        }
        {
            std::lock_guard<std::mutex> lk(m);
            if (w.r.refused && ++refusals >= kRefusals) stop = refusedBy = w.r.error;
            else if (w.r.matched || w.r.notFound) refusals = 0;
            if (!stop.empty()) {   // over an earlier reason: this one is why the rest is missing
                reason.stopped(stop);
                p.error = reason.shown(p.hits);
                changed = true;
            }
        }
        // The pictures found above count as scrapeRom counts one it finds there (ScrapeOutcome::kept).
        if (!haveBox.empty()) { w.r.boxFile = haveBox; w.r.kept |= 1; }
        if (!haveFan.empty()) { w.r.fanFile = haveFan; w.r.kept |= 2; }
        // A lookup for the metadata alone is done once the service knew the game.
        if (w.r.matched) w.r.ok = !w.r.boxFile.empty() || !w.r.fanFile.empty() || plan.meta;
        if (!cancelled()) {   // a request the cancel cut short is no failure
            std::lock_guard<std::mutex> lk(m);
            if (w.r.networkFail || w.r.offline) {
                // The lookup was answered, also when a picture then failed at its own host.
                if (w.r.matched && !w.r.offline) reason.connected();
                reason.failed(w.r.error, w.r.unanswered, w.r.offline);
            } else if (w.r.matched || w.r.notFound) {
                reason.reached();
            }
        }
        // What the service did not have, to not ask again for a while (a quota or server error
        // page tells nothing, nor does a cancelled lookup).
        if ((w.r.matched || w.r.notFound) && !w.r.networkFail && !cancelled())
            for (const auto& x : w.extras) {
                w.tried |= 1 << x.type;
                if (!x.offered) w.missing |= 1 << x.type;
            }
        for (const auto& x : w.extras) w.downloads += x.offered ? 1 : 0;
        if (w.downloads == 0) { finish(i); return; }
        if (w.r.ok) {   // show the cover now; the extra media follow
            std::lock_guard<std::mutex> lk(m);
            append(resultFor(i, w));
            w.published = true;
            std::string().swap(w.r.synopsis);   // the longest text, not needed again
        }
    };

    // Groups of jobs sharing an account, in the order they were listed.
    std::vector<std::vector<size_t>> groups;
    {
        std::vector<std::string> keys;
        for (size_t i = 0; i < jobs.size(); i++) {
            const Credentials& c = creds[i];
            const std::string key = std::to_string(jobs[i].engine) + '\x1f' + c.ssDevId + '\x1f' +
                                    c.ssUser + '\x1f' + c.ssPass + '\x1f' + c.tgdbKey;
            const size_t g = std::find(keys.begin(), keys.end(), key) - keys.begin();
            if (g == keys.size()) { keys.push_back(key); groups.emplace_back(); }
            groups[g].push_back(i);
        }
    }
    const int cap = scrapeThreadCap();
    for (const auto& group : groups) {
        if (cancelled()) break;
        // ScreenScraper limits how many requests an account makes at once; TheGamesDB states no
        // limit, so it gets one thread, as does an account whose limit cannot be read. A device
        // with about 1 GB of RAM always uses one.
        const size_t first = group[0];
        const int threads = cap > 1 && jobs[first].engine == (int)ENGINE_SCREENSCRAPER
                ? std::min(screenScraperMaxThreads(creds[first], q.cacheDir, cancelled), cap) : 1;
        ALOGI("%zu games on %d thread(s)", group.size(), threads);
        {
            std::lock_guard<std::mutex> lk(m);
            refusals = 0;   // another account
            refusedBy.clear();
        }
        const size_t batch = cap > 1 ? group.size() : kLowRamBatch;
        for (size_t from = 0; from < group.size() && !cancelled(); from += batch) {
            const size_t n = std::min(batch, group.size() - from);
            pool(threads, n, [&](size_t k) { identify(group[from + k]); });

            // Pass 2: each extra medium separately, the lighter kinds first.
            std::vector<std::pair<size_t, size_t>> items;   // (job, extra)
            for (size_t g = from; g < from + n; g++) {
                const size_t i = group[g];
                if (work[i].downloads > 0)
                    for (size_t x = 0; x < work[i].extras.size(); x++)
                        if (work[i].extras[x].offered) items.emplace_back(i, x);
            }
            std::stable_sort(items.begin(), items.end(), [&](const auto& a, const auto& b) {
                return kExtraMedia[work[a.first].extras[a.second].type].kind <
                       kExtraMedia[work[b.first].extras[b.second].type].kind;
            });
            pool(threads, items.size(), [&](size_t k) {
                const size_t i = items[k].first;
                ExtraMediaJob& x = work[i].extras[items[k].second];
                setStatus(jobs[i]);
                const bool got = fetchExtraMedia(x, std::to_string(i) + "-" + std::to_string(x.type), cancelled);
                bool last;
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (got) reason.reached();
                    else if (x.offline && !cancelled()) reason.failed("", true, true);
                    last = --work[i].downloads == 0;
                }
                if (last) finish(i);
            });
        }
    }
    if (cancelled()) {   // games whose cover is in, but not all of their extra media: they have art
        std::lock_guard<std::mutex> lk(m);
        for (const Work& w : work)
            if (w.published && w.downloads > 0) p.hits++;
        changed = true;
    }
    freeTgdbResources();
}

} // namespace

// Under the queue lock: the cancel as it stands now, not as the reporter last saw it.
static bool cancelRequested(Run& run) {
    char c[PROPERTY_VALUE_MAX] = {};
    property_get(kCancelProp, c, "");
    if (run.token == c) run.cancel = true;
    return run.cancel;
}

int main() {
    Run run;
    stayAwake(&run.awakeMs);   // before anything else: the screen may go off at any time
    char token[PROPERTY_VALUE_MAX] = {};
    property_get(kRunProp, token, "");
    run.token = token[0] && validRunToken(token) ? token : "none";
    std::string claimed;
    {
        // Said to run from the start, under the lock: a home starting a scrape while the first
        // request is read adds to this run rather than clearing its queue. The results go first:
        // a home reads them only once the progress names this run.
        QueueLock lock;
        claimed = claimRequest(run.token);
        if (claimed.empty()) {
            // Started once more for a run that is over (two homes can both start one that waits). The results
            // and the progress stay as they are: a home may still have to read them. A home whose own start
            // this was says so itself when no progress names its run.
            ALOGE("no queue to scrape");
            sleepAllowed();
            return 1;
        }
        run.resultsFd = open(kResultsPath, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
        if (run.resultsFd < 0) {
            ALOGE("cannot write %s: %s", kResultsPath, strerror(errno));
            run.resultsLost = true;
        }
        run.p.run = run.token;
        run.p.running = true;
        run.p.total = queuedJobCount(run.token);   // from the names: the parse takes a while
        writeProgress(run.p);
    }
    for (;;) {
        const bool read = readClaimed(claimed, &run.q);
        unlink(claimed.c_str());   // before the total counts the waiting requests
        if (read) break;
        run.reason.failed("A scrape request could not be read.", false, false);
        run.p.error = run.reason.shown(0);
        QueueLock lock;
        claimed = claimRequest(run.token);
        if (claimed.empty()) {
            if (run.resultsFd >= 0) close(run.resultsFd);
            run.p.running = false;
            run.reason.stopped("The scrape could not be started.");
            run.p.error = run.reason.shown(0);
            writeProgress(run.p);
            sleepAllowed();
            return 1;
        }
    }
    run.prepare();
    cancelRequested(run);   // a cancel while it started
    writeProgress(run.p);

    std::thread reporter(&Run::reporter, &run);
    for (bool more = true; more;) {
        ALOGI("run %s: %zu games", run.token.c_str(), run.q.jobs.size());
        run.go();
        // The next request, or the end. The end is written before the lock is let go: a home
        // adding a request after that sees the run ended and starts a new one.
        for (;;) {
            {
                QueueLock lock;
                // Under m too: the reporter's count never sees a request between its two names.
                std::unique_lock<std::mutex> lk(run.m);
                claimed = cancelRequested(run) ? std::string() : claimRequest(run.token);
                if (claimed.empty()) {
                    run.updateTotal();
                    run.p.cancelled = run.cancel && run.p.done < run.p.total;   // not when it was all done
                    if (run.cancel) clearRequests(run.token);
                    run.updateTotal();
                    run.finished = true;
                    run.p.running = false;
                    // A cancel can come before the last game's finish(): what stands now.
                    run.p.error = run.reason.shown(run.p.hits);
                    run.p.what.clear();
                    run.p.bps = 0.0;
                    lk.unlock();
                    run.wake.notify_all();
                    reporter.join();
                    if (run.resultsFd >= 0) close(run.resultsFd);
                    writeProgress(run.p);
                    more = false;
                    break;
                }
            }
            Queue next;
            if (!readClaimed(claimed, &next)) {
                std::lock_guard<std::mutex> lk(run.m);
                unlink(claimed.c_str());
                run.reason = ScrapeReason();
                run.reason.failed("A scrape request could not be read.", false, false);
                run.p.error = run.reason.shown(run.p.hits);
                run.changed = true;
                continue;
            }
            {
                std::lock_guard<std::mutex> lk(run.m);   // the total never counts it twice, or not at all
                unlink(claimed.c_str());
                run.before += (int)run.q.jobs.size();
                run.q = std::move(next);
                run.prepare();
                break;
            }
        }
    }
    ALOGI("run %s done (%d/%d hits, %d fail)", run.token.c_str(), run.p.hits, run.p.total, run.p.fail);
    sleepAllowed();   // after the last progress: the home has seen the run end
    return 0;
}
