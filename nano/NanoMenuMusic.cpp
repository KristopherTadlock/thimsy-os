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

// NanoMenu music glue: the nano_music.json library model + persist + scan, the
// "Media Folders" folder import (reusing the Game Systems folder
// picker), and the Music-column content (albums / playlists / tracks). The
// Now-Playing screen + control panel live further down (Phase 3). 1:1 source of
// truth: /work/ps3/xmb-app/index.html (mpPlaylists, the music DATA category).

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoAppFiles.h"     // sdOnShare
#include "NanoListMove.h"     // where a row's song is now
#include "NanoM3uFile.h"      // the player's .m3u playlists, read and changed
#include "NanoMenuAccent.h"   // menuaccent::kOriginal
#include "NanoMediaKeys.h"    // playOpensAgain: Play with nothing left to play; the worker's queue
#include "NanoPlatform.h"     // the card the playlists are on
#include "NanoPhotoRules.h"   // file times in JSON, ages on mEffectTime
#include "NanoScanRules.h"    // the folders a scan passes by
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoMenuPS3.h"
#include "NanoMenuPS3Bg.h"
#include "NanoMenuDrm.h"   // sDrmGlRotation / sDrmRotationDeg for the title clip scissor
#include "NanoMenuMusicCanyon.h"
#include "NanoMenuMusicGlobe.h"
#include "NanoMenuShaders.h"   // kEffectNames/kActiveEffects for the extra wallpaper-effect visualizers
#include "NanoJson.h"

#include <dirent.h>
#include <fcntl.h>
#include <cerrno>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <utils/SystemClock.h>   // android::uptimeMillis() for touch gesture timing
#include <linux/input.h>          // BTN_* codes for the touch button hints
#include <cutils/properties.h>   // property_get for the storage-ready gate
#include <sys/stat.h>
#include <string.h>
#include <strings.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <thread>
#include <utils/Log.h>

namespace android {

// DRM GL rotation matrix (NanoMenuDrm.cpp); the Canyon composite maps logical NDC
// to the physical panel through it, like the globe and wave composites.
extern float sDrmRotMat[4];

// Audio file extensions the scanner accepts (lowercased compare).
// The scanner stores these English placeholders in the library; show them localised.
static std::string musicMetaShown(const std::string& v) {
    if (v == "Unknown Artist" || v == "Unknown Album") return trDyn(v.c_str());
    return v;
}

static bool isAudioExt(const std::string& nameLower) {
    static const char* kExts[] = { ".mp3", ".flac", ".m4a", ".aac", ".ogg",
                                   ".oga", ".opus", ".wav", ".wma" };
    size_t dot = nameLower.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = nameLower.substr(dot);
    for (const char* e : kExts) if (ext == e) return true;
    return false;
}

static std::string baseName(const std::string& path) {
    size_t sl = path.rfind('/');
    return sl == std::string::npos ? path : path.substr(sl + 1);
}
static std::string parentName(const std::string& path) {
    size_t sl = path.rfind('/');
    if (sl == std::string::npos || sl == 0) return "";
    size_t sl2 = path.rfind('/', sl - 1);
    return path.substr(sl2 + 1, sl - sl2 - 1);
}
// Full parent-directory path of a file (unique folder key for folder view). "" for a bare name.
static std::string parentDir(const std::string& path) {
    size_t sl = path.rfind('/');
    return sl == std::string::npos ? std::string() : path.substr(0, sl);
}
static std::string stripExt(const std::string& name) {
    size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

// ---------------------------------------------------------------------------
// nano_music.json persistence (mirrors nano_systems.json: atomic write, mtime
// cross-process reload).
// ---------------------------------------------------------------------------
bool NanoMenu::loadMusicConfig() {
    mMusicCfgLoadErr = false;
    int fd = open(mMusicFile->path().c_str(), O_RDONLY);
    if (fd < 0) {   // absent: clean start, safe to save; there but not readable: never written over
        mMusicCfgLoadErr = errno != ENOENT;
        mMusicFile->wasRead(-1);
        return false;
    }
    std::string content;
    struct stat st;
    bool present = false;
    const bool looked = fstat(fd, &st) == 0;
    mMusicFile->wasRead(looked ? libraryfile::stampOf(st) : -1);
    if (looked && st.st_size > 0) {
        present = true;
        if (st.st_size < 64 * 1024 * 1024) {   // 64MB, not 8MB: a large music library would exceed 8MB and the whole list would silently fail to load
            content.resize(st.st_size);
            size_t got = 0;
            while (got < content.size()) {
                const ssize_t rd = read(fd, &content[got], content.size() - got);
                if (rd < 0 && errno == EINTR) continue;
                if (rd <= 0) break;
                got += (size_t)rd;
            }
            if (got < content.size()) { content.clear(); mMusicCfgLoadErr = true; }
        } else {
            mMusicCfgLoadErr = true;           // present but over the ceiling: never let a save clobber it
        }
    }
    close(fd);
    if (mMusicCfgLoadErr) {
        ALOGW("NanoMenu: nano_music.json present but unreadable; refusing to overwrite (no data loss)");
        return false;
    }
    if (content.empty()) return false;

    njson::Value root;
    if (!njson::parse(content, &root) || !root.isObject()) {
        if (present) {                         // corrupt/partial: keep the file, do not clobber
            mMusicCfgLoadErr = true;
            ALOGW("NanoMenu: nano_music.json parse failed; refusing to overwrite (no data loss)");
        }
        return false;
    }

    mMusicFolders.clear();
    mMusicTracks.clear();
    mMusicPlaylists.clear();
    mMusicDeleteUnsure.clear();

    mMusicCfgVersion = root.find("version") ? (int)root.find("version")->asNumber(0) : 0;

    if (const njson::Value* folders = root.find("folders"); folders && folders->isArray())
        for (const auto& f : folders->arr) if (f.isString()) mMusicFolders.push_back(f.str);

    if (const njson::Value* tracks = root.find("tracks"); tracks && tracks->isArray())
        for (const auto& t : tracks->arr) {
            if (!t.isObject()) continue;
            MusicTrack mt;
            mt.file = t.getString("file");
            if (mt.file.empty()) continue;
            mt.title = t.getString("n");
            mt.artist = t.getString("a");
            mt.album = t.getString("st");
            mt.codec = t.getString("codec");
            mt.durationSec = t.find("dur") ? t.find("dur")->asNumber(0) : 0;
            mt.trackNo = t.getInt("track", 0);
            mt.mtime = nanophoto::stampOf(t.find("mtime"));
            mt.albumHidden = t.getInt("ah", 0) != 0;
            mMusicTracks.push_back(std::move(mt));
        }

    if (const njson::Value* pls = root.find("playlists"); pls && pls->isArray())
        for (const auto& p : pls->arr) {
            if (!p.isObject()) continue;
            MusicPlaylist pl;
            pl.name = p.getString("name");
            if (pl.name.empty()) continue;
            if (const njson::Value* fs = p.find("files"); fs && fs->isArray())
                for (const auto& f : fs->arr) if (f.isString()) pl.files.push_back(f.str);
            pl.m3uPath = p.getString("m3u");
            if (const njson::Value* es = p.find("m3uChanges"); es && es->isArray() && !pl.m3uPath.empty())
                for (const auto& e : es->arr) {
                    const int kind = e.isObject() ? e.getInt("kind", -1) : -1;
                    if (kind < 0 || kind > (int)nanom3u::Edit::Kind::Make) continue;
                    nanom3u::Edit ed;
                    ed.kind = (nanom3u::Edit::Kind)kind;
                    ed.file = e.getString("file");
                    ed.other = e.getString("other");
                    ed.dir = e.getInt("dir", 0);
                    ed.seq = ++mMusicEditSeq;
                    pl.unsaved.push_back(std::move(ed));
                }
            pl.saveTold = p.getInt("m3uTold", 0) != 0;
            // Nano ended before it knew whether the file is gone. The playlist is back with its changes, and
            // the next scan tells. Not deleted again: the file may be a new one by now.
            if (p.getInt("m3uDeleting", 0) != 0) mMusicDeleteUnsure.insert(pl.m3uPath);
            mMusicPlaylists.push_back(std::move(pl));
        }
    ALOGI("NanoMenu: loaded music library (%zu folders, %zu tracks, %zu playlists)",
          mMusicFolders.size(), mMusicTracks.size(), mMusicPlaylists.size());
    musicRemapQueueAfterReload();   // keep a minimized-playing queue valid across the reload
    return true;
}

std::string NanoMenu::musicLibraryText(const MusicLibrary& lib) {
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(kMusicMetaVersion);
    njson::Value folders = njson::Value::makeArray();
    for (const auto& f : lib.folders) folders.arr.push_back(njson::Value::makeString(f));
    root.set("folders") = std::move(folders);
    njson::Value tracks = njson::Value::makeArray();
    for (const auto& t : lib.tracks) {
        njson::Value v = njson::Value::makeObject();
        v.set("file") = njson::Value::makeString(t.file);
        v.set("n") = njson::Value::makeString(t.title);
        v.set("a") = njson::Value::makeString(t.artist);
        v.set("st") = njson::Value::makeString(t.album);
        v.set("codec") = njson::Value::makeString(t.codec);
        v.set("dur") = njson::Value::makeNumber(t.durationSec);
        v.set("track") = njson::Value::makeNumber(t.trackNo);
        v.set("mtime") = nanophoto::stampValue(t.mtime);
        if (t.albumHidden) v.set("ah") = njson::Value::makeNumber(1);
        tracks.arr.push_back(std::move(v));
    }
    root.set("tracks") = std::move(tracks);
    njson::Value pls = njson::Value::makeArray();
    for (const auto& p : lib.playlists) {
        njson::Value v = njson::Value::makeObject();
        v.set("name") = njson::Value::makeString(p.name);
        njson::Value fs = njson::Value::makeArray();
        for (const auto& f : p.files) fs.arr.push_back(njson::Value::makeString(f));
        v.set("files") = std::move(fs);
        if (!p.m3uPath.empty()) v.set("m3u") = njson::Value::makeString(p.m3uPath);
        if (!p.unsaved.empty()) {
            njson::Value es = njson::Value::makeArray();
            for (const auto& e : p.unsaved) {
                njson::Value c = njson::Value::makeObject();
                c.set("kind") = njson::Value::makeNumber((int)e.kind);
                c.set("file") = njson::Value::makeString(e.file);
                if (e.kind == nanom3u::Edit::Kind::Move) {
                    c.set("other") = njson::Value::makeString(e.other);
                    c.set("dir") = njson::Value::makeNumber(e.dir);
                }
                es.arr.push_back(std::move(c));
            }
            v.set("m3uChanges") = std::move(es);
            if (p.saveTold) v.set("m3uTold") = njson::Value::makeNumber(1);
        }
        if (p.deleting) v.set("m3uDeleting") = njson::Value::makeNumber(1);
        pls.arr.push_back(std::move(v));
    }
    root.set("playlists") = std::move(pls);
    return njson::serialize(root, true);
}

void NanoMenu::mediaWorkerPost(std::unique_ptr<nanost::Worker<int>>& worker, nanost::Worker<int>::Change work,
                               nanost::Worker<int>::Then then) {
    if (!worker) {
        // It has nothing to read; after its work it wakes the frame that tells the outcome.
        worker = std::make_unique<nanost::Worker<int>>(
            [](int&, const std::function<bool()>&) { FrameFlag::wake(); },
            std::chrono::hours(24), [] {
                // Never the thread a SIGTERM lands on: the overlay's handler waits for this one's write.
                sigset_t ends;
                sigemptyset(&ends);
                sigaddset(&ends, SIGTERM);
                sigaddset(&ends, SIGINT);
                pthread_sigmask(SIG_BLOCK, &ends, nullptr);
                nanoThreadNormalPriority();
            });
    }
    worker->post(std::move(work), std::move(then));
}

// Writer's thread, right after put(): the log, and whether the library's change is in the file.
bool NanoMenu::libraryPut(libraryfile::Put did, const std::string& path) {
    switch (did) {
    case libraryfile::Put::Written:
        ALOGD("NanoMenu: wrote %s", path.c_str());
        return true;
    case libraryfile::Put::Nothing:
        return true;
    case libraryfile::Put::Changed:
        ALOGW("NanoMenu: %s has been written by the other Nano; it is read again", path.c_str());
        return false;
    case libraryfile::Put::Failed:
        break;
    }
    ALOGW("NanoMenu: cannot write %s (errno %d)", path.c_str(), errno);
    return false;
}

// Before this process or the device may stop: what was changed last is on the drive. The panel is dark
// or the game's start shown, never a menu in use.
void NanoMenu::libraryWriterFlush() {
    mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);   // the watchdog: this waits
    if (mLibraryWriter && !mLibraryWriter->waitMade(3000))
        ALOGW("NanoMenu: a media library is still being written; leaving it");
}

void NanoMenu::musicWriterTick() {
    while (mLibraryWriter && mLibraryWriter->deliver()) {}
    while (mMusicM3uWriter && mMusicM3uWriter->deliver()) {}
    if (mOverlayMode && !mOverlayShown) return;   // over a game with the menu closed: the rest is for the screen
    if (mMusicListStale) {
        mMusicListStale = false;
        // The video playlists' screen has the same title, not the same first row.
        if (!mPs3Stack.empty() && !mPs3Stack.back().items.empty()
            && mPs3Stack.back().items[0].kind == PS3_MUSIC_PL_NEW) {
            const int sel = mPs3Stack.back().sel;
            buildMusicPlaylistsScreen(mPs3Stack.back());
            mPs3Stack.back().sel = sel;   // the row that came back is the last one
            mDisplayDirty = true;
        }
    }
    if (mMusicTellUnsaved) musicTellUnsaved();
}

// Says once that a playlist's file did not take the player's changes. It waits for the player, a dialog or
// a running game to be out of the way: it is told when it can be read.
void NanoMenu::musicTellUnsaved() {
    if (ndsInModal() || mPs3DlgClosing || mPs3OptClosing || mSetupWizardActive || quickMenuOpen()
        || (mOverlayMode ? !(mOverlayShown && mOverlayWallpaper) : mLaunchFadeStart != 0)) return;
    for (auto& pl : mMusicPlaylists) {
        if (!pl.saveFailed || pl.saveTold) continue;
        pl.saveTold = true;
        feInfoDialog(pl.name, trDyn("The playlist file could not be changed. Nano keeps your changes."));
        mDisplayDirty = true;
        saveMusicConfig();
        return;   // another one has its turn after this dialog
    }
    mMusicTellUnsaved = false;
}

// The playlists first: the library then has what became of them, and the changes a file did not take or
// a share holds up are in it. The library's writer goes on: a playing video's Resume position is saved later.
void NanoMenu::musicWriterFinish() {
    if (mMusicM3uWriter) {
        mMusicM3uWriter->stop();
        if (!mMusicM3uWriter->waitEnded(3000)) ALOGW("NanoMenu: a music playlist is still being written; leaving it");
        while (mMusicM3uWriter->deliver()) {}
    }
    libraryWriterFlush();
}

// The library is copied here and made into text and written on the writer's thread: with thousands of
// tracks that takes long enough to be seen. Only the newest copy is written.
void NanoMenu::saveMusicConfig() {
    // Never clobber good on-disk data if the last load failed (see saveScrapeIndex).
    if (mMusicCfgLoadErr) {
        ALOGW("NanoMenu: NOT saving nano_music.json - prior load failed (avoiding data loss)");
        photoShowBanner(trDyn("Save failed"));
        return;
    }
    auto copy = std::make_unique<MusicLibrary>(MusicLibrary{mMusicFolders, mMusicTracks, mMusicPlaylists});
    copy->playlists.insert(copy->playlists.end(), mMusicDeleting.begin(), mMusicDeleting.end());
    mMusicCfgVersion = kMusicMetaVersion;   // the file will match the current parser
    mMusicFile->hand(std::move(copy));
    mediaWorkerPost(mLibraryWriter,
        [file = mMusicFile](std::string&) {
            return libraryPut(file->put(musicLibraryText), file->path());
        },
        [this](bool ok, const std::string&) {
            if (!ok) mpShowMsg(trDyn("Save failed"), 1600.0f, 0);
        });
}

// ---------------------------------------------------------------------------
// Lazy load: parse the config once, init the audio engine (no stream yet), and
// kick a scan if folders exist. Self-guarded; safe to call from every entry.
// ---------------------------------------------------------------------------
// Lazy-load the music library the first time the cursor lands on the Music
// category, so albums parsed from nano_music.json appear in the column without
// touching anything at boot (the lazy-load requirement). No-op off Music or once
// loaded.
void NanoMenu::musicOnCatFocus() {
    if (mMusicLoaded) return;
    if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
        && mPs3Cats[mPs3CatIdx].name == "Music") {
        musicEnsureLoaded();
    }
}

void NanoMenu::musicEnsureLoaded() {
    if (mMusicLoaded) return;
    mMusicLoaded = true;
    loadMusicConfig();
    mMusicPlayer.init();
    // Rebuild the Music column at the next settled root so the albums parsed from
    // nano_music.json appear immediately, independent of any rescan that follows.
    mMusicCatsStale = true;
    if (!mMusicScanRunning) musicScanAsync();   // always: default media dirs are scanned too
}

// ---------------------------------------------------------------------------
// Scanner: recurse every imported folder, collect audio files, probe metadata
// (mtime-cached against the current library), publish under a mutex.
// ---------------------------------------------------------------------------
static bool isM3uExt(const std::string& nameLower) {
    size_t dot = nameLower.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = nameLower.substr(dot);
    return ext == ".m3u" || ext == ".m3u8";
}

static void scanDirRecursive(const std::string& dir,
                             std::vector<std::string>& outFiles, int depth,
                             std::vector<std::string>* outM3u = nullptr) {
    if (depth > 8) return;   // sane recursion bound
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> subdirs;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        std::string child = dir + "/" + e->d_name;
        struct stat st;
        if (stat(child.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { if (!nanoscan::passedBy(child)) subdirs.push_back(child); continue; }
        if (!S_ISREG(st.st_mode) || st.st_size == 0) continue;
        std::string lower = e->d_name;
        for (auto& c : lower) if (c >= 'A' && c <= 'Z') c += 32;
        if (isAudioExt(lower)) outFiles.push_back(child);
        else if (outM3u && isM3uExt(lower)) outM3u->push_back(child);
    }
    closedir(d);
    std::sort(subdirs.begin(), subdirs.end(),
              [](const std::string& a, const std::string& b){ return strcasecmp(a.c_str(), b.c_str()) < 0; });
    for (const auto& s : subdirs) scanDirRecursive(s, outFiles, depth + 1, outM3u);
}

// Parse an .m3u/.m3u8 into a playlist, with the changes in out.unsaved that its file could not take.
// Keeps only entries that exist on disk and are audio. False for a list without any (a game's discs,
// streams), but not for an empty one: the player may have taken the last song out.
bool NanoMenu::parseM3u(const std::string& m3uPath, NanoMenu::MusicPlaylist& out) {
    std::string text, real;
    struct stat st = {};
    if (nanom3u::readFile(m3uPath, &text, &st, &real) != 0) return false;
    nanom3u::Playlist list(text, m3uPath);
    const std::vector<nanom3u::Edit> left = list.applyAll(out.unsaved);
    std::vector<std::string> entries = list.entries();
    nanom3u::layOver(&entries, left);
    for (const auto& path : entries) {
        std::string lower = path; for (auto& c : lower) if (c >= 'A' && c <= 'Z') c += 32;
        if (!isAudioExt(lower)) continue;
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        out.files.push_back(path);
    }
    out.m3uPath = m3uPath;
    out.name = stripExt(baseName(m3uPath));
    // In Nano's own folder on a card it is a playlist, though its songs may be on another device only.
    return !out.files.empty() || entries.empty() || nanom3u::inCardFolder(m3uPath);
}

// A track in the folder of an .m3u that lists it is shown by that playlist, not in its album too. Tracks
// the playlist leaves out stay in their album, or they could not be reached at all. True when one changed.
bool NanoMenu::musicHideInAlbums(std::vector<MusicTrack>& tracks, const std::vector<MusicPlaylist>& playlists) {
    std::set<std::string> dirs, listed;
    for (const auto& p : playlists) {
        if (p.m3uPath.empty()) continue;
        dirs.insert(parentDir(p.m3uPath));
        listed.insert(p.files.begin(), p.files.end());
    }
    bool changed = false;
    for (auto& t : tracks) {
        const bool hide = listed.count(t.file) > 0 && dirs.count(parentDir(t.file)) > 0;
        changed = changed || t.albumHidden != hide;
        t.albumHidden = hide;
    }
    return changed;
}

// True when the imported music folders are actually reachable. External storage
// (FUSE /storage/emulated/0) is not mounted at early boot, so a scan kicked before
// it is ready would see an empty tree and could wipe the saved library. We wait
// for boot completion AND at least one configured folder to be openable.
bool NanoMenu::musicStorageReady() const {
    // The last scan found nothing and a folder it could not read (a card that is out): not again at once.
    if (android::uptimeMillis() < mMusicScanRetryAt) return false;
    // Defaults live on storage that mounts at/after boot, so always wait for boot.
    char bc[PROPERTY_VALUE_MAX] = {0};
    property_get("sys.boot_completed", bc, "0");
    if (bc[0] != '1') return false;
    std::vector<std::string> dirs = nanoMediaScanDirs(2, mMusicFolders);
    if (dirs.empty()) return true;   // nothing to scan (worker guards against wiping)
    for (const auto& f : dirs) {
        // A scan folder on a network share counts as ready without being opened. This runs from the
        // main loop every frame while a scan is pending, so probing a share here is a round trip to
        // the server per frame - and the mount existing is already the answer the probe is after.
        if (f.rfind("/mnt/shares/", 0) == 0) return true;
        DIR* d = opendir(f.c_str());
        if (d) { closedir(d); return true; }
    }
    return false;
}

void NanoMenu::musicScanAsync() {
    if (mMusicScanRunning) { mMusicScanPending = true; return; }   // folders changed meanwhile: once more after it
    if (mMusicM3uWrites > 0) { mMusicScanPending = true; return; }   // it reads the playlists being written
    if (!musicStorageReady()) {   // defer until external storage mounts (retried each frame)
        mMusicScanPending = true;
        ALOGI("NanoMenu: music scan deferred (storage not ready yet)");
        return;
    }
    mMusicScanPending = mFeOp != nullptr;   // files that are being copied now: once more after it
    mMusicScanRunning = true;
    mMusicScanCard = musicPlaylistFolder();
    MusicM3uEdits unsaved;
    for (const auto& p : mMusicPlaylists) if (!p.unsaved.empty()) unsaved[p.m3uPath] = p.unsaved;
    // Copied here, not by the worker: the render thread replaces both lists meanwhile (a drain, a
    // folder added or removed), and the copy would read freed memory (CU-NANO-HEAP).
    std::thread([this, running = mWorkerExit.enter(), folders = nanoMediaScanDirs(2, mMusicFolders),
                 known = mMusicTracks, unsaved, seq = mMusicEditSeq, gone = mMediaGone.count(),
                 reprobe = mMusicCfgVersion < kMusicMetaVersion] {
        musicScanThreadFunc(folders, known, unsaved, seq, gone, reprobe);
    }).detach();
}

// User-triggered rescan (the Refresh row in the Music Folders screen).
void NanoMenu::musicRefresh() {
    musicEnsureLoaded();
    mMusicScanRetryAt = 0;
    musicScanAsync();
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == MUSIC_FOLDER)
        buildMusicFoldersScreen(mPs3Stack.back());
}

// folders: the user's and the default media dirs. cacheVec: the library as it was at the start.
void NanoMenu::musicScanThreadFunc(const std::vector<std::string>& folders, const std::vector<MusicTrack>& cacheVec,
                                   const MusicM3uEdits& unsaved, uint64_t editSeq, uint64_t gone,
                                   bool forceReprobe) {
    // mtime cache: path -> existing track (carry metadata over if unchanged). When
    // the on-disk library predates the current metadata-parser version, drop the
    // cache so every track re-probes once and picks up the real container tags.
    std::map<std::string, const MusicTrack*> cache;
    if (!forceReprobe) for (const auto& t : cacheVec) cache[t.file] = &t;

    std::vector<std::string> files;
    std::vector<std::string> m3uFiles;
    for (const auto& f : folders) scanDirRecursive(f, files, 0, &m3uFiles);
    // Storage-not-ready guard: never publish an empty result that would wipe the
    // saved library when a source is merely not mounted yet. Publish empty only when
    // every scan dir is openable (mounted + genuinely empty), or there are no scan
    // dirs and nothing was saved before.
    if (files.empty()) {
        bool safe;
        if (folders.empty()) safe = cacheVec.empty();
        else {
            safe = true;
            for (const auto& f : folders) {
                DIR* d = opendir(f.c_str());
                if (!d) safe = false; else closedir(d);
            }
        }
        if (!safe) {
            mMusicScanRetryAt = android::uptimeMillis() + 10000;
            mMusicScanPending = true;
            mMusicScanRunning = false;
            ALOGW("NanoMenu: music scan found no files and a source is unreadable; "
                  "deferring instead of wiping the library (storage not ready)");
            return;
        }
    }
    // Dedup absolute paths.
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    std::vector<MusicTrack> results;
    results.reserve(files.size());
    for (const auto& path : files) {
        if (mWorkerExit.quitting()) return;
        struct stat st;
        int64_t mt = (stat(path.c_str(), &st) == 0)
                         ? (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
        auto it = cache.find(path);
        if (it != cache.end() && it->second->mtime == mt && mt != 0) {
            results.push_back(*it->second);    // unchanged: reuse cached metadata (no re-probe)
            continue;
        }
        MusicTrack tr;
        tr.file = path;
        tr.mtime = mt;
        NanoAudioPlayer::Meta meta;
        if (NanoAudioPlayer::probe(path, meta)) {
            tr.title = meta.title;
            tr.artist = meta.artist;
            tr.album = meta.album;
            tr.codec = meta.codec;
            tr.durationSec = meta.durationSec;
        }
        if (tr.title.empty()) tr.title = stripExt(baseName(path));
        if (tr.artist.empty()) tr.artist = "Unknown Artist";
        if (tr.album.empty()) { tr.album = parentName(path); if (tr.album.empty()) tr.album = "Unknown Album"; }
        results.push_back(std::move(tr));
    }
    // Parse .m3u/.m3u8 into playlists (regenerated each scan). What their albums show is worked out anew,
    // as an .m3u may have been added or removed.
    std::sort(m3uFiles.begin(), m3uFiles.end());
    m3uFiles.erase(std::unique(m3uFiles.begin(), m3uFiles.end()), m3uFiles.end());
    std::vector<MusicPlaylist> m3uPlaylists;
    for (const auto& mp : m3uFiles) {
        MusicPlaylist pl;
        if (const auto it = unsaved.find(mp); it != unsaved.end()) pl.unsaved = it->second;
        if (parseM3u(mp, pl)) m3uPlaylists.push_back(std::move(pl));
    }
    musicHideInAlbums(results, m3uPlaylists);
    {
        std::lock_guard<std::mutex> lk(mMusicScanMutex);
        mMusicScanResults = std::move(results);
        mMusicScanPlaylists = std::move(m3uPlaylists);
        mMusicScanEditSeq = editSeq;
        mMusicScanGone = gone;
        mMusicScanReady = true;
    }
    mMusicScanRunning = false;
    ALOGI("NanoMenu: music scan finished (%zu files, %zu m3u playlists)", files.size(), m3uFiles.size());
}

void NanoMenu::musicDrainScanResults() {
    if (!mMusicScanReady) return;
    std::vector<MusicPlaylist> m3uPlaylists;
    uint64_t scanSeq = 0;
    {
        std::lock_guard<std::mutex> lk(mMusicScanMutex);
        scanSeq = mMusicScanEditSeq;
        mMusicTracks = std::move(mMusicScanResults);
        mMusicScanResults.clear();
        m3uPlaylists = std::move(mMusicScanPlaylists);
        mMusicScanPlaylists.clear();
        mMediaGone.takeOut(&mMusicTracks, mMusicScanGone);
        for (auto& p : m3uPlaylists) mMediaGone.takeOut(&p.files, mMusicScanGone);
        mMusicScanReady = false;
    }
    bool stillThere = false;   // a file whose deleting Nano did not see the end of
    for (const auto& p : m3uPlaylists) stillThere = mMusicDeleteUnsure.erase(p.m3uPath) > 0 || stillThere;
    if (stillThere) mpShowMsg(trDyn("Delete failed."), 1600.0f, 0);
    if (nanom3u::mergeScan(&mMusicPlaylists, std::move(m3uPlaylists), scanSeq, mMusicDeleted))
        musicHideInAlbums(mMusicTracks, mMusicPlaylists);
    musicPlaylistsToCard();
    for (auto it = mMusicDeleted.begin(); it != mMusicDeleted.end();)   // the next scan began after these
        it = it->second <= scanSeq ? mMusicDeleted.erase(it) : std::next(it);
    saveMusicConfig();
    for (const auto& p : mMusicPlaylists) musicWriteM3u(p);   // once more: the card may take them now
    // Drop the resolved album art along with the library it belonged to. The cache stores "tried
    // and found nothing" as 0 so a missing cover is not re-searched every frame, but on a network
    // share that 0 may only mean the server was unreachable at that moment; without this a single
    // blip would leave an album permanently art-less until nano restarted. A rescan is the natural
    // point to let it try again, and the albums are about to be rebuilt anyway.
    mpClearAlbumArt();
    mMusicCatsStale = true;   // rebuild the Music column at the settled root
    musicRemapQueueAfterReload();
}

// mMusicTracks is replaced wholesale by a finished rescan or an external reload (the other
// nano process editing nano_music.json); these run at the settled XMB root, which is exactly
// when a track can be playing minimized in the background. The play queue still holds indices
// into the OLD vector, so re-resolve them by file path: the right track keeps playing, the
// now-playing display and auto-advance stay correct, queued files that vanished are dropped,
// and mMpIdx follows the file that is currently playing. The live decoder is untouched (it
// already has its file open); this only repairs the queue bookkeeping.
void NanoMenu::musicRemapQueueAfterReload() {
    mpFreeArt();   // the cover shown is kept by index too
    if (mMpQueue.empty() || mMpQueueFiles.size() != mMpQueue.size()) return;
    std::map<std::string, int> idxByFile;
    for (int i = 0; i < (int)mMusicTracks.size(); i++) idxByFile[mMusicTracks[i].file] = i;
    std::vector<int> newQueue;
    std::vector<std::string> newFiles;
    int newIdx = -1, survivingBeforeCur = 0;
    for (int i = 0; i < (int)mMpQueueFiles.size(); i++) {
        auto it = idxByFile.find(mMpQueueFiles[i]);
        if (it == idxByFile.end()) continue;            // file gone from the library
        if (i == mMpIdx) newIdx = (int)newQueue.size();
        else if (i < mMpIdx) survivingBeforeCur++;
        newQueue.push_back(it->second);
        newFiles.push_back(mMpQueueFiles[i]);
    }
    if (newQueue.empty()) {                             // keep the queue's files + the live decoder
        std::fill(mMpQueue.begin(), mMpQueue.end(), -1);
        return;
    }
    bool sizeChanged = (newQueue.size() != mMpQueue.size());
    if (newIdx < 0) newIdx = survivingBeforeCur;        // the playing file was removed: next survivor
    if (newIdx >= (int)newQueue.size()) newIdx = (int)newQueue.size() - 1;
    mMpQueue = std::move(newQueue);
    mMpQueueFiles = std::move(newFiles);
    mMpIdx = newIdx;
    if (sizeChanged) mpRebuildOrder();                  // queue positions changed; rebuild the order
}

// ---------------------------------------------------------------------------
// Album grouping (derived from mMusicTracks).
// ---------------------------------------------------------------------------
// Every album shown, with its newest file's time and its number of tracks. In folder view the
// "album" is the track's full parent directory (unique across the library), so two folders with the
// same name never merge. musicAlbumTrackIndices matches on the same key.
std::map<std::string, std::pair<int64_t, size_t>> NanoMenu::musicAlbums() const {
    std::map<std::string, std::pair<int64_t, size_t>> out;
    for (const auto& t : mMusicTracks) {
        if (t.albumHidden) continue;
        std::string key = mMusicFolderView ? parentDir(t.file) : t.album;
        if (mMusicFolderView && key.empty()) key = "/";
        auto& a = out[key];
        a.first = std::max(a.first, t.mtime);
        a.second++;
    }
    return out;
}

std::vector<std::string> NanoMenu::musicAlbumNames() const {
    const auto albums = musicAlbums();
    std::vector<std::string> names;
    for (const auto& a : albums) names.push_back(a.first);
    auto nameLess = [](const std::string& a, const std::string& b){
        const int c = strcasecmp(a.c_str(), b.c_str());
        return c != 0 ? c < 0 : a < b;
    };
    if (mMusicSortField == 1) {            // date: by the album's newest track mtime
        std::sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b){
            const int64_t ma = albums.at(a).first, mb = albums.at(b).first;
            if (ma != mb) return mMusicSortDir == 0 ? (ma > mb) : (ma < mb);
            return nameLess(a, b);
        });
    } else if (mMusicSortField == 2) {     // track count
        std::sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b){
            const size_t ca = albums.at(a).second, cb = albums.at(b).second;
            if (ca != cb) return mMusicSortDir == 0 ? (ca > cb) : (ca < cb);
            return nameLess(a, b);
        });
    } else {                                // name: always ascending
        std::sort(names.begin(), names.end(), nameLess);
    }
    return names;
}

std::string NanoMenu::musicSortLabelCur() const {
    switch (mMusicSortField) {
        case 1:  return std::string(trDyn("Date")) + trDyn(mMusicSortDir == 0 ? " (newest)" : " (oldest)");
        case 2:  return std::string(trDyn("Tracks")) + trDyn(mMusicSortDir == 0 ? " (most)" : " (fewest)");
        default: return trDyn("Title");
    }
}

void NanoMenu::musicSortCycleY() {
    // 4 sort modes then Folder View as the terminal step (user request: "folder view toggled by Y").
    static const int kField[4] = {0, 1, 1, 2};
    static const int kDir[4]   = {1, 0, 1, 0};
    if (mMusicFolderView) {                   // leave folder view -> first sort order
        mMusicFolderView = false;
        property_set("persist.gammaos.nano.music.folderview", "0");
        mMusicSortField = kField[0]; mMusicSortDir = kDir[0];
        mMusicCatsStale = true;
        photoShowBanner(musicSortLabelCur());
        return;
    }
    int cur = 0;
    for (int i = 0; i < 4; i++)
        if (kField[i] == mMusicSortField && (mMusicSortField == 0 || kDir[i] == mMusicSortDir)) { cur = i; break; }
    if (cur == 3) { musicToggleFolderView(); return; }   // last sort order -> enter folder view
    int nx = cur + 1;
    mMusicSortField = kField[nx]; mMusicSortDir = kDir[nx];
    mMusicCatsStale = true;                 // rebuild the Music column in the new order
    photoShowBanner(musicSortLabelCur());   // reuse the shared sort banner overlay
}

// Y on the Music column: toggle folder view (group by parent directory vs by album), persist it,
// rebuild the column, and flash a banner. Sort stays reachable via the Triangle option menu.
void NanoMenu::musicToggleFolderView() {
    mMusicFolderView = !mMusicFolderView;
    property_set("persist.gammaos.nano.music.folderview", mMusicFolderView ? "1" : "0");
    mMusicCatsStale = true;
    photoShowBanner(trDyn(mMusicFolderView ? "Folder View" : "Album View"));
    mDisplayDirty = true;
}

std::vector<int> NanoMenu::musicAlbumTrackIndices(const std::string& album) const {
    std::vector<int> idx;
    // Folder view: the key is a full parent-directory path; match tracks by their folder.
    if (mMusicFolderView) {
        std::string want = (album == "/") ? std::string() : album;
        for (size_t i = 0; i < mMusicTracks.size(); i++)
            if (!mMusicTracks[i].albumHidden && parentDir(mMusicTracks[i].file) == want) idx.push_back((int)i);
    } else
    for (size_t i = 0; i < mMusicTracks.size(); i++)
        if (!mMusicTracks[i].albumHidden && mMusicTracks[i].album == album) idx.push_back((int)i);
    // Keep tracks in FILE order (sort by path, the order the files appear on disk -
    // e.g. "01 - ...", "02 - ...") rather than re-sorting by the parsed tag title.
    // The displayed text comes from the metadata tags; only the ordering stays
    // as-is on disk (user 2026-06-15).
    std::sort(idx.begin(), idx.end(), [this](int a, int b){
        return strcasecmp(mMusicTracks[a].file.c_str(), mMusicTracks[b].file.c_str()) < 0;
    });
    return idx;
}

// ---------------------------------------------------------------------------
// Music-column content: the album folders prepended ahead of the firmware items
// (mirrors how Game content is prepended in buildPs3Cats).
// ---------------------------------------------------------------------------
void NanoMenu::buildMusicColumnItems(std::vector<Ps3Item>& out) {
    GLuint folderNmap = nmapForIcon(62);
    std::vector<std::string> albums = musicAlbumNames();
    const auto stats = musicAlbums();
    for (size_t a = 0; a < albums.size(); a++) {
        Ps3Item it; it.kind = PS3_MUSIC_ALBUM; it.a = (int)a;
        it.label = mMusicFolderView ? baseName(albums[a]) : albums[a];   // folder view shows the folder name, not the full path
        if (it.label.empty()) it.label = "/";
        it.payloadStr = albums[a];   // the album's key, for its cover and the playing mark
        char v[32]; snprintf(v, sizeof(v), trDyn("%zu Tracks"), stats.at(albums[a]).second); it.value = v;
        it.iconTex = iconTexForIcon(62); it.nmapTex = folderNmap; it.iconR = it.iconG = it.iconB = 1.0f;
        out.push_back(it);
    }
}

void NanoMenu::buildMusicAlbumSubmenu(int albumIdx, Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = 0;
    std::vector<std::string> albums = musicAlbumNames();
    if (albumIdx < 0 || albumIdx >= (int)albums.size()) { out.title = "Album"; return; }
    out.title = mMusicFolderView ? baseName(albums[albumIdx]) : albums[albumIdx];
    if (out.title.empty()) out.title = "/";
    GLuint noteNmap = nmapForIcon(37);
    for (int ti : musicAlbumTrackIndices(albums[albumIdx])) {
        const MusicTrack& t = mMusicTracks[ti];
        Ps3Item it; it.label = t.title; it.kind = PS3_MUSIC_TRACK; it.a = ti; it.payloadStr = t.file;
        it.desc = musicMetaShown(t.artist) + " / " + musicMetaShown(t.album);
        it.iconTex = iconTexForIcon(37); it.nmapTex = noteNmap; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }
}

void NanoMenu::buildMusicPlaylistsScreen(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.title = "Playlists"; out.screenKind = 0;
    GLuint noteNmap = nmapForIcon(37);
    { Ps3Item it; it.label = "Create New Playlist"; it.kind = PS3_MUSIC_PL_NEW;
      it.iconTex = iconTexForIcon(50); it.nmapTex = nmapForIcon(50); it.iconR = it.iconG = it.iconB = 1.0f;
      out.items.push_back(it); }
    for (size_t p = 0; p < mMusicPlaylists.size(); p++) {
        Ps3Item it; it.label = mMusicPlaylists[p].name; it.kind = PS3_MUSIC_PLAYLIST; it.a = (int)p;
        char v[32]; snprintf(v, sizeof(v), trDyn("%zu Tracks"), mMusicPlaylists[p].files.size()); it.value = v;
        it.iconTex = iconTexForIcon(37); it.nmapTex = noteNmap; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }
}

void NanoMenu::buildMusicPlaylistSubmenu(int plIdx, Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = 0;
    out.playlistIdx = plIdx;   // marks these tracks as a playlist's contents (option menu offers Remove/Reorder)
    if (plIdx < 0 || plIdx >= (int)mMusicPlaylists.size()) { out.title = "Playlist"; return; }
    const MusicPlaylist& pl = mMusicPlaylists[plIdx];
    out.title = pl.name;
    GLuint noteNmap = nmapForIcon(37);
    std::map<std::string, int> idxByFile;
    for (int i = 0; i < (int)mMusicTracks.size(); i++) idxByFile[mMusicTracks[i].file] = i;
    for (const auto& file : pl.files) {
        const auto at = idxByFile.find(file);
        if (at == idxByFile.end()) continue;
        const int ti = at->second;
        const MusicTrack& t = mMusicTracks[ti];
        Ps3Item it; it.label = t.title; it.kind = PS3_MUSIC_TRACK; it.a = ti; it.payloadStr = file;
        it.desc = musicMetaShown(t.artist) + " / " + musicMetaShown(t.album);
        it.iconTex = iconTexForIcon(37); it.nmapTex = noteNmap; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }
}

// ---------------------------------------------------------------------------
// Folder import: the music folders screen + the picker reuse (mFolderPickTarget).
// ---------------------------------------------------------------------------
void NanoMenu::buildMusicFoldersScreen(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.title = "Music Folders"; out.screenKind = MUSIC_FOLDER;
    { Ps3Item it; it.label = "Add Folder..."; it.kind = PS3_GS_ADDFOLDER;
      it.iconTex = iconTexForIcon(50); it.nmapTex = nmapForIcon(50); it.iconR = it.iconG = it.iconB = 1.0f;
      out.items.push_back(it); }
    { Ps3Item it; it.label = mMusicScanRunning ? "Refreshing..." : "Refresh";
      it.kind = PS3_MUSIC_REFRESH;
      it.value = mMusicScanRunning ? "" : "Rescan music folders";
      it.iconTex = iconTexForIcon(8); it.nmapTex = nmapForIcon(8); it.iconR = it.iconG = it.iconB = 1.0f;
      out.items.push_back(it); }
    for (size_t i = 0; i < mMusicFolders.size(); i++) {
        int cnt = 0;
        for (const auto& t : mMusicTracks)
            if (nanophoto::inFolder(t.file, mMusicFolders[i])) cnt++;
        Ps3Item it; it.label = mMusicFolders[i]; it.kind = PS3_MUSIC_FOLDER_ROW; it.a = (int)i;
        char v[48]; snprintf(v, sizeof(v), trDyn("%d tracks"), cnt); it.value = v;
        it.iconTex = iconTexForIcon(62); it.nmapTex = nmapForIcon(62); it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }
    if (mMusicFolders.empty()) {
        Ps3Item it; it.label = mMusicScanRunning ? "Scanning..." : "No music folders added yet";
        it.kind = PS3_GS_FIELD; it.a = -1;
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.55f;
        out.items.push_back(it);
    }
}

void NanoMenu::musicOpenFolders() {
    musicEnsureLoaded();
    mFolderPickTarget = 1;   // route the folder browser's "Select" to the music library
    std::vector<Ps3Item> parentSnap = mPs3Stack.empty() ? std::vector<Ps3Item>() : mPs3Stack.back().items;
    int parentSel = mPs3Stack.empty() ? 0 : mPs3Stack.back().sel;
    Ps3Level lvl; buildMusicFoldersScreen(lvl);
    mPs3Stack.push_back(lvl);
    mPs3SubParentItems = std::move(parentSnap);
    mPs3SubParentIdx = parentSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

void NanoMenu::musicFolderSelect(const std::string& path) {
    if (path.empty()) return;
    for (const auto& f : mMusicFolders) if (f == path) {
        if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == GS_FOLDERBROWSE) mPs3Stack.pop_back();
        return;
    }
    mMusicFolders.push_back(path);
    ALOGI("NanoMenu: added music folder %s", path.c_str());
    saveMusicConfig();
    mMusicScanRetryAt = 0;
    musicScanAsync();
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == GS_FOLDERBROWSE) mPs3Stack.pop_back();
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == MUSIC_FOLDER)
        buildMusicFoldersScreen(mPs3Stack.back());
}

void NanoMenu::musicRemoveFolder(int idx) {
    if (idx < 0 || idx >= (int)mMusicFolders.size()) return;
    mMusicFolders.erase(mMusicFolders.begin() + idx);
    saveMusicConfig();
    mMusicScanRetryAt = 0;
    musicScanAsync();
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == MUSIC_FOLDER)
        buildMusicFoldersScreen(mPs3Stack.back());
}

// ---------------------------------------------------------------------------
// Playlists (mpCreatePlaylist / mpAddTracksToPlaylist).
// ---------------------------------------------------------------------------
// Where playlists made in Nano are kept (LIBRARY-FORMAT.md 4.22): on the card the emulators' files are on, so
// that they go with it to another device. "" with no card to write to, and on a device that keeps its files to
// itself (Android, until the user moves the emulators' files or ES-DE to a card): then in nano_music.json. The
// playlists a card has are shown either way.
std::string NanoMenu::musicPlaylistFolder() {
    const nanoplat::Volumes::EmulatorCard card = nanoplat::get().volumes->emulatorCard();
    if (card.path.empty() || card.readOnly || card.onItsWay) return std::string();
    if (nanoplat::get().has(nanoplat::Cap::EmulatorFilesMove) && !emuSdMode() &&
        esdeDataDir().compare(0, card.path.size() + 1, card.path + "/") != 0)
        return std::string();
    return card.path + "/" + nanom3u::kCardFolder;
}

// After a scan: the playlists that are only on the device go to the card's folder, if the scan has read it.
void NanoMenu::musicPlaylistsToCard() {
    if (mOverlayMode || mMusicCfgLoadErr) return;   // the home does it, and never without its own list
    const std::string folder = musicPlaylistFolder();
    if (folder.empty() || folder != mMusicScanCard) return;
    char model[PROPERTY_VALUE_MAX] = {};
    property_get("ro.product.model", model, "");
    if (nanom3u::moveToFolder(&mMusicPlaylists, folder, model, &mMusicEditSeq))
        musicHideInAlbums(mMusicTracks, mMusicPlaylists);
}

// The place of the playlist of that name in the list: one that is there, or a new one. -1 without a name.
int NanoMenu::musicCreatePlaylist(const std::string& name) {
    if (name.empty()) return -1;
    const std::string folder = musicPlaylistFolder(), file = nanom3u::fileNameFor(name);
    for (size_t i = 0; i < mMusicPlaylists.size(); i++) {
        const MusicPlaylist& p = mMusicPlaylists[i];
        if (p.name == name || (!folder.empty() && nanom3u::sameFileName(p.m3uPath, folder + file + ".m3u8")))
            return (int)i;
    }
    MusicPlaylist pl; pl.name = name;
    if (!folder.empty()) nanom3u::giveFile(&pl, folder, file, &mMusicEditSeq);
    mMusicPlaylists.push_back(std::move(pl));
    saveMusicConfig();
    musicWriteM3u(mMusicPlaylists.back());
    return (int)mMusicPlaylists.size() - 1;
}

void NanoMenu::musicAddTrackToPlaylist(int plIdx, const std::string& file) {
    if (plIdx < 0 || plIdx >= (int)mMusicPlaylists.size() || file.empty()) return;
    auto& files = mMusicPlaylists[plIdx].files;
    for (const auto& f : files) if (f == file) return;   // dedup
    files.push_back(file);
    nanom3u::Edit e;
    e.kind = nanom3u::Edit::Kind::Add;
    e.file = file;
    musicPlaylistEdited(plIdx, std::move(e));
}

// Saves a change just made to a playlist's files. One that comes from an .m3u is changed in that file too:
// the change is kept in nano_music.json first, until the file has it.
void NanoMenu::musicPlaylistEdited(int plIdx, nanom3u::Edit edit) {
    MusicPlaylist& pl = mMusicPlaylists[plIdx];
    if (!pl.m3uPath.empty()) {
        const bool moved = edit.kind == nanom3u::Edit::Kind::Move;
        edit.seq = pl.editSeq = ++mMusicEditSeq;
        pl.unsaved.push_back(std::move(edit));
        if (!moved && musicHideInAlbums(mMusicTracks, mMusicPlaylists)) mMusicCatsStale = true;
    }
    saveMusicConfig();
    musicWriteM3u(pl);
}

void NanoMenu::musicWriteM3u(const MusicPlaylist& pl) {
    if (pl.unsaved.empty()) return;
    const std::string path = pl.m3uPath;
    {
        std::lock_guard<std::mutex> lk(mMusicWrites->mu);
        mMusicWrites->m3u[path] = pl.unsaved;
    }
    mMusicM3uWrites++;
    mediaWorkerPost(mMusicM3uWriter,
        [writes = mMusicWrites, path](std::string&) {
            std::vector<nanom3u::Edit> edits;
            {
                std::lock_guard<std::mutex> lk(writes->mu);
                const auto it = writes->m3u.find(path);
                if (it == writes->m3u.end()) return true;   // the turn before took them all
                edits = std::move(it->second);
                writes->m3u.erase(it);
                writes->written[path].dropWritten(&edits);
            }
            if (edits.empty()) return true;
            std::vector<nanom3u::Edit> left;
            const int err = nanom3u::writeEdits(path, edits, &left);
            if (err != 0) ALOGW("NanoMenu: cannot change the playlist %s: %s", path.c_str(), strerror(err));
            else if (!left.empty()) ALOGW("NanoMenu: the playlist %s cannot hold %zu changes", path.c_str(), left.size());
            std::lock_guard<std::mutex> lk(writes->mu);
            writes->written[path].tried(edits, err, left);
            return err == 0;
        },
        [this, path](bool, const std::string&) {   // the turn may have had nothing to do: Written knows
            mMusicM3uWrites--;
            musicM3uWritten(path);
        });
}

// The writer is through with a playlist's file. What it has now is no longer kept here; what it could not
// take (a read-only card or share, a name the format cannot hold) stays, the player is told once
// (musicTellUnsaved), and the next change or scan tries again.
void NanoMenu::musicM3uWritten(const std::string& m3uPath) {
    nanom3u::Written now;
    {
        std::lock_guard<std::mutex> lk(mMusicWrites->mu);
        now = mMusicWrites->written[m3uPath];
    }
    bool save = false;
    for (auto& pl : mMusicPlaylists) {
        if (pl.m3uPath != m3uPath) continue;
        save = nanom3u::settle(&pl, now) || save;
        if (pl.saveFailed && !pl.saveTold) mMusicTellUnsaved = true;
    }
    for (auto& pl : mMusicDeleting) if (pl.m3uPath == m3uPath) save = nanom3u::settle(&pl, now) || save;
    if (save) saveMusicConfig();
}

void NanoMenu::musicDeletePlaylist(int plIdx) {
    if (plIdx < 0 || plIdx >= (int)mMusicPlaylists.size()) return;
    // A playlist kept on the device is only in nano_music.json. One that is an .m3u is read from it at
    // each scan, so the file goes too: on the playlists' writer, after a write that runs, which would make
    // the file again, and because a share may take long to answer. Until it has, the library keeps the
    // playlist, marked: if Nano ends first, it is not lost with the changes its file did not take.
    MusicPlaylist gone = std::move(mMusicPlaylists[plIdx]);
    mMusicPlaylists.erase(mMusicPlaylists.begin() + plIdx);
    const std::string m3u = gone.m3uPath;
    if (!m3u.empty()) {
        {
            std::lock_guard<std::mutex> lk(mMusicWrites->mu);
            mMusicWrites->m3u.erase(m3u);   // changes that wait to be written
        }
        const uint64_t seq = ++mMusicEditSeq;
        mMusicDeleted[m3u] = seq;   // a scan under way or finished may have read the file
        gone.editSeq = seq;
        gone.deleting = true;
        mMusicDeleting.push_back(std::move(gone));
        musicHideInAlbums(mMusicTracks, mMusicPlaylists);   // its songs are back in their albums
        mMusicM3uWrites++;
        mediaWorkerPost(mMusicM3uWriter,
            [m3u](std::string&) {
                const int err = nanom3u::removeFile(m3u);
                if (err != 0) ALOGW("NanoMenu: cannot delete the playlist %s: %s", m3u.c_str(), strerror(err));
                return err == 0;
            },
            [this, seq](bool ok, const std::string&) {
                mMusicM3uWrites--;
                musicM3uDeleted(seq, ok);
            });
    }
    saveMusicConfig();
    mMusicCatsStale = true;   // rebuild the Music column (Playlists count) at the settled root
}

void NanoMenu::musicM3uDeleted(uint64_t seq, bool ok) {
    const auto it = std::find_if(mMusicDeleting.begin(), mMusicDeleting.end(),
                                 [seq](const MusicPlaylist& p) { return p.editSeq == seq; });
    if (it == mMusicDeleting.end()) return;
    MusicPlaylist pl = std::move(*it);
    mMusicDeleting.erase(it);
    if (ok) {
        saveMusicConfig();
        return;
    }
    // Back with the changes its file does not have; at the end, as screens hold places in the list.
    pl.deleting = false;
    mMusicDeleted.erase(pl.m3uPath);
    mMusicPlaylists.push_back(std::move(pl));
    musicHideInAlbums(mMusicTracks, mMusicPlaylists);
    saveMusicConfig();
    musicWriteM3u(mMusicPlaylists.back());
    mMusicCatsStale = mMusicListStale = true;
    mpShowMsg(trDyn("Delete failed."), 1600.0f, 0);
}

// Deletes one file for good, never a folder. True when it is gone.
bool NanoMenu::musicRemoveFile(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    return !S_ISDIR(st.st_mode) && nanoRemovePath(path);
}

// Remove one track (matched by file path) from a playlist. Non-destructive: the audio file is
// untouched, only the playlist membership.
void NanoMenu::musicRemoveTrackFromPlaylist(int plIdx, const std::string& file) {
    if (plIdx < 0 || plIdx >= (int)mMusicPlaylists.size() || file.empty()) return;
    auto& files = mMusicPlaylists[plIdx].files;
    files.erase(std::remove(files.begin(), files.end(), file), files.end());
    nanom3u::Edit e;
    e.kind = nanom3u::Edit::Kind::Remove;
    e.file = file;
    musicPlaylistEdited(plIdx, std::move(e));
}

// Reorder a track within a playlist by swapping it with its neighbour (dir -1 = up, +1 = down).
// Matched by file path so it is robust to library entries that were skipped when the submenu was
// built (a stale path in the playlist stays put; the visible tracks still swap correctly).
void NanoMenu::musicMoveInPlaylist(int plIdx, const std::string& file, int dir) {
    if (plIdx < 0 || plIdx >= (int)mMusicPlaylists.size() || file.empty() || dir == 0) return;
    auto& files = mMusicPlaylists[plIdx].files;
    int i = -1;
    for (int k = 0; k < (int)files.size(); k++) if (files[k] == file) { i = k; break; }
    if (i < 0) return;
    int j = i + (dir < 0 ? -1 : 1);
    if (j < 0 || j >= (int)files.size()) return;
    if (files[i] == files[j]) return;
    nanom3u::Edit e;
    e.kind = nanom3u::Edit::Kind::Move;
    e.file = files[i];
    e.other = files[j];
    e.dir = j - i;
    std::swap(files[i], files[j]);
    musicPlaylistEdited(plIdx, std::move(e));
}

// ---------------------------------------------------------------------------
// Playback: open the player on a list of track items, repeat/shuffle/order, and
// the per-frame auto-advance. The Now-Playing UI (renderMusicPlayer, control
// panel) is added in Phase 3; this owns the audio + the queue.
// ---------------------------------------------------------------------------
void NanoMenu::openMusicPlayer(const std::vector<Ps3Item>& list, int listSel) {
    musicEnsureLoaded();
    // Each row's song where it is now. The chosen one has left the library: no other plays in its stead.
    listmove::FilePlaces<std::vector<MusicTrack>> places(mMusicTracks);
    if (listSel >= 0 && listSel < (int)list.size() && list[listSel].kind == PS3_MUSIC_TRACK
        && places.of(list[listSel].a, list[listSel].payloadStr) < 0) return;
    // Build the queue from every track row in the current list; remember where the
    // selected row lands so playback starts there.
    mMpQueue.clear();
    mMpQueueFiles.clear();
    int start = 0;
    for (int i = 0; i < (int)list.size(); i++) {
        if (list[i].kind != PS3_MUSIC_TRACK) continue;
        const int ti = places.of(list[i].a, list[i].payloadStr);   // mMusicTracks index
        if (ti < 0) continue;
        if (i == listSel) start = (int)mMpQueue.size();
        mMpQueue.push_back(ti);
        mMpQueueFiles.push_back(mMusicTracks[ti].file);
    }
    if (mMpQueue.empty()) return;
    mMpIsRadio = false;        // a local-track session (clears any prior radio session)
    mMpRadioQueue.clear();
    mMpIdx = (start >= 0 && start < (int)mMpQueue.size()) ? start : 0;
    mMpRepeat = 0;
    mMpShuffle = false;
    mMpBadRow = 0;
    mpRebuildOrder();
    mMpActive = true;
    mpPlayCurrent();
}

// Internet Radio: open the music player on a live-station queue (the audio analog of
// openIptvStream). The queue is every station row in the current list; playback starts at the
// selected row. mMpIsRadio routes mpPlayCurrent/render/step down the live-stream path (no seek
// bar, no auto-advance; L/R step stations). Background playback + visualizers come for free.
void NanoMenu::openRadioStation(const std::vector<Ps3Item>& list, int listSel) {
    std::vector<RadioStation> q;
    int start = 0;
    for (int i = 0; i < (int)list.size(); i++) {
        if (list[i].kind != PS3_RADIO_STATION) continue;
        if (i == listSel) start = (int)q.size();
        RadioStation s; s.name = list[i].label; s.url = list[i].payloadStr; s.group = list[i].desc;
        q.push_back(std::move(s));
    }
    if (q.empty()) return;
    mMpRadioQueue = std::move(q);
    mMpQueue.clear(); mMpQueueFiles.clear();   // the radio session does not use the track queue
    mMpIsRadio = true;
    mMpIdx = (start >= 0 && start < (int)mMpRadioQueue.size()) ? start : 0;
    mMpRepeat = 0;
    mMpShuffle = false;
    mMpBadRow = 0;
    mpRebuildOrder();
    mMpActive = true;
    mMpEnterT = 0.0f;          // play the presence fade-in like a fresh open
    mpPlayCurrent();
}

void NanoMenu::closeMusicPlayer() {
    mMpActive = false;
    mMpSeekPending = false;
    mMpOpening = false;   // cancel any in-flight open latch (Back during the loading spinner)
    mMpAdvancing = false;
    mpDropModals();
    // Tear the decoder down on the audio worker (serialized with any in-flight op so
    // they never race on the decode thread). Drop pending commands first so a stale
    // play/open can't fire after close.
    if (mMpAudioStarted) {
        { std::lock_guard<std::mutex> lk(mMpAudioMutex);
          mMpAudioQueue.clear();
          mMpAudioQueue.push_back({MpAudioCmd::Release, 0.0, std::string()}); }
        mMpAudioCv.notify_one();
    } else {
        mMusicPlayer.release();   // worker never started; safe to release directly
    }
    mMpQueue.clear(); mMpQueueFiles.clear(); mMpOrder.clear(); mMpIdx = 0;
    mMpIsRadio = false; mMpRadioQueue.clear();   // end any Internet Radio session
    mpFreeArt();              // free the cached album-art texture
    ps3canyon::shutdown();    // free the Canyon GL objects (lazy-reloaded next time)
    ps3mpglobe::shutdown();   // free the Globe GL objects
    mMpCanyonAlpha = 0.0f;
    mMpGlobeAlpha = 0.0f;
}

// Hide the Now-Playing screen but KEEP the audio playing in the background (the
// queue + track index persist), so the user can leave the player - and, in the
// overlay, resume their app - with the music still going. The clock-bar indicator
// shows it is playing and the Quick Menu "Resume Audio Player" reopens this screen.
// Only the visualizer GL is released (it re-inits on resume); the audio is untouched.
void NanoMenu::minimizeMusicPlayer() {
    mMpActive = false;
    mpDropModals();
    // Do NOT shut down the Canyon/Globe GL here: let musicTick ramp their alpha to 0 over
    // the ~1.0s leave fade (matching the bar) so the visualizer fades out instead of
    // cutting, then free the GL once faded (Guard A in musicTick). If the loop is occluded
    // by a foreground app mid-fade, the park point frees it (Guard B / freeMusicVisGl), so
    // the GL never lingers behind a running app.
}

// The screen goes: its panel, lists, question and message go too, or they would come back with
// another track under them.
void NanoMenu::mpDropModals() {
    mMpCpOpen = false; mMpCpClosing = false; mMpVolSub = false;
    mMpPlChooserActive = false; mMpPlChooserAnim = 0.0f;
    mMpDelConfirmActive = false; mMpDelConfirmAnim = 0.0f;
    mMpMsg.clear(); mMpMsgStart = -1.0f; mMpMsgThen = 0;
}

// Free the Canyon/Globe visualizer GL immediately (idempotent; ready()-gated). Called at
// the occlusion park point so a leave fade interrupted by a foreground app cannot leave
// the visualizer GL allocated while the app runs.
void NanoMenu::freeMusicVisGl() {
    if (ps3canyon::ready())  { ps3canyon::shutdown();  mMpCanyonAlpha = 0.0f; }
    if (ps3mpglobe::ready()) { ps3mpglobe::shutdown(); mMpGlobeAlpha  = 0.0f; }
}

// Reopen the Now-Playing screen on the live queue (Quick Menu "Resume Audio Player").
void NanoMenu::resumeMusicPlayer() {
    if (mMpQueue.empty() && !(mMpIsRadio && !mMpRadioQueue.empty())) return;
    if (!mMpIsRadio) musicEnsureLoaded();
    mMpActive = true;
    mMpEnterT = 0.0f;                 // replay the presence fade-in
    if (mMpVis == 1) ps3canyon::init();   // canyon was freed on minimize
    else if (mMpVis == 2) ps3mpglobe::init();
}

// Enqueue an audio-control command for the worker thread. Render-thread-safe and
// non-blocking: the worker runs the (possibly blocking) NanoAudio op so the render
// loop never stalls on the audio server / codec. Lazy-starts the worker.
void NanoMenu::mpAudioCmd(MpAudioCmd cmd, double arg, const std::string& path, bool radio) {
    // A station paused or stopped while it connects is not opening any more: it will not play by itself,
    // so nothing else would clear the latch, and Play has to open it.
    if (mMpIsRadio && (cmd == MpAudioCmd::Pause || cmd == MpAudioCmd::Stop)) mMpOpening = false;
    const bool opened = mpOpened();   // before the player is asked
    if (cmd == MpAudioCmd::Play
        && mediakeys::playOpensAgain(mMpIsRadio, mMpOpening, opened, mMusicPlayer.isPlaying(),
                                     opened && (mMusicPlayer.ended() || mMusicPlayer.openFailed()))) {
        mMpBadRow = 0;
        mpPlayCurrent();
        return;
    }
    if (!mMpAudioStarted) {
        mMpAudioStarted = true;
        std::thread([this, running = mWorkerExit.enter()] { mpAudioWorker(); }).detach();
    }
    {
        std::lock_guard<std::mutex> lk(mMpAudioMutex);
        // Rapid scrubbing or track-skipping does not pile up decoder restarts on the
        // worker (only the latest target matters).
        mediakeys::queueCommand(mMpAudioQueue, MpAudioReq{cmd, arg, path, radio, mMpOpenId},
                                cmd == MpAudioCmd::OpenPlay, cmd == MpAudioCmd::Seek);
    }
    mMpAudioCv.notify_one();
}

void NanoMenu::mpAudioWorker() {
    for (;;) {
        MpAudioReq req;
        {
            std::unique_lock<std::mutex> lk(mMpAudioMutex);
            mMpAudioCv.wait(lk, [this] { return mWorkerExit.quitting() || !mMpAudioQueue.empty(); });
            if (mWorkerExit.quitting()) return;
            req = mMpAudioQueue.front();
            mMpAudioQueue.pop_front();
        }
        switch (req.cmd) {
            case MpAudioCmd::Play:  mMusicPlayer.play();  break;
            case MpAudioCmd::Pause: mMusicPlayer.pause(); break;
            case MpAudioCmd::Stop:  mMusicPlayer.stop();  break;
            // The blocking one: seek() would go on beside the next command, an open among them.
            case MpAudioCmd::Seek:  mMusicPlayer.seekSync(req.arg); break;
            case MpAudioCmd::OpenPlay: {
                const bool ok = !req.path.empty() && mMusicPlayer.open(req.path, -1, req.radio);
                if (req.path.empty()) mMusicPlayer.markOpenFailed();
                bool wanted = true;   // not when paused, closed or skipped while it opened
                {
                    std::lock_guard<std::mutex> lk(mMpAudioMutex);
                    if (ok) mediakeys::takeSameOpen(mMpAudioQueue, req);
                    for (const auto& r : mMpAudioQueue)
                        if (r.cmd != MpAudioCmd::Play && r.cmd != MpAudioCmd::Seek) wanted = false;
                }
                if (ok && wanted) mMusicPlayer.play();
                else if (!ok && req.radio) mMusicPlayer.pause();   // no station: not "playing" silence
                mMpOpenedId = req.id;
                break;
            }
            case MpAudioCmd::Release: mMusicPlayer.release(); break;
        }
    }
}

void NanoMenu::mpPlayCurrent() {
    // Internet Radio opens the station's URL as a continuous stream; a track goes by its file, as its
    // place in the library can change.
    std::string path;
    if (mMpIsRadio) {
        if (mMpIdx < 0 || mMpIdx >= (int)mMpRadioQueue.size()) return;
        path = mMpRadioQueue[mMpIdx].url;
    } else {
        if (mMpIdx < 0 || mMpIdx >= (int)mMpQueueFiles.size()) return;
        path = mMpQueueFiles[mMpIdx];
    }
    mMpSeekPending = false;   // drop any in-flight scrub so it can't apply to the new track
    mMpAdvancing = true;      // a track is loading (async); no auto-advance until it is open
    mMpAtEnd = false;
    mMpOpening = true;        // loading latch (cleared in musicTick and mediaKeysTick on play/fail)
    mMpOpenId++;
    mMpOpenStartT = mEffectTime;  // for the loading spinner's delay-before-show + spin
    mMpRadioErrShown = false; // re-arm the radio open-error message for this station
    mpAudioCmd(MpAudioCmd::OpenPlay, 0.0, path, mMpIsRadio);   // open()+play() off the render thread
}

// A track/station is still opening when we have asked to play (mMpOpening, set in
// mpPlayCurrent) but the worker has not started producing audio yet and has not failed.
// Used to show a loading spinner for slow opens (radio / HLS); local files flip to
// playing within a frame so the spinner (delayed ~300ms) never flashes for them.
// mMpOpening - not mMpAdvancing - because the auto-advance gate clears mMpAdvancing the
// instant the open begins (ended() goes false), which is far sooner than the stream
// connects, so it could never represent "still connecting".
bool NanoMenu::mpIsOpening() const {
    return mMpActive && mMpOpening && !mpOpenDone();
}

// Whether the worker is through with the last open; until then the player's answers are about the
// one before it.
bool NanoMenu::mpOpened() const { return mMpOpenedId == mMpOpenId; }

// ...and it plays or failed. A track paused while it opened is done too; a station may connect on its
// own thread after that.
bool NanoMenu::mpOpenDone() const {
    return mpOpened() && (!mMpIsRadio || mMusicPlayer.isPlaying() || mMusicPlayer.openFailed());
}

void NanoMenu::mpRebuildOrder() {
    mMpOrder.clear();
    int n = mMpIsRadio ? (int)mMpRadioQueue.size() : (int)mMpQueue.size();
    for (int i = 0; i < n; i++) mMpOrder.push_back(i);
    if (mMpShuffle && n > 1) {
        for (int i = n - 1; i > 0; i--) { int j = rand() % (i + 1); std::swap(mMpOrder[i], mMpOrder[j]); }
        // Force the current track first so play continues from where you are.
        auto it = std::find(mMpOrder.begin(), mMpOrder.end(), mMpIdx);
        if (it != mMpOrder.end()) std::iter_swap(mMpOrder.begin(), it);
    }
}

void NanoMenu::mpStep(int dir, bool isAuto) {
    int n = (int)mMpOrder.size();
    if (n == 0) return;
    if (!isAuto) mMpBadRow = 0;
    int pos = 0;
    for (int i = 0; i < n; i++) if (mMpOrder[i] == mMpIdx) { pos = i; break; }
    pos += dir;
    if (pos < 0) pos = n - 1;                       // manual wrap backward
    else if (pos >= n) {
        if (isAuto) {
            if (mMpRepeat == 0) { mMpAtEnd = true; mpAudioCmd(MpAudioCmd::Pause); return; }   // off: stop at end
            pos = 0;                                                // all: loop (+ reshuffle)
            if (mMpShuffle && n > 1) {                              // another first track each time, not the last one again
                mMpIdx = mMpOrder[rand() % (n - 1)];
                mpRebuildOrder();
            }
        } else {
            pos = 0;                                                // manual wrap forward
        }
    }
    mMpIdx = mMpOrder[pos];
    mpPlayCurrent();
}

void NanoMenu::mpNext() { mpStep(1, false); }
void NanoMenu::mpPrev() {
    if (!mMpIsRadio && mMusicPlayer.position() > 3.0) { mpAudioCmd(MpAudioCmd::Seek, 0.0); return; }   // restart current
    mpStep(-1, false);
}

// Auto-advance at end of track (repeat-one replays), minimized or not, screen on or off. Nothing is
// decided while the worker loads the next track (mpOpened): ended() is about the last one until then.
// A track that does not open, or ends without a sound, is stepped over; once every track of the queue
// did that in a row, the player pauses.
void NanoMenu::mpAutoAdvance() {
    if (!mpOpened()) return;
    mMpAdvancing = false;
    if (mMpIsRadio) {   // a stream that ended: connect again, unless it hardly played
        if (mMpAtEnd || mMusicPlayer.openFailed() || !mMusicPlayer.ended()) return;
        if (mMusicPlayer.position() > 10.0) { mpPlayCurrent(); return; }
        mMpAtEnd = true;
        mpAudioCmd(MpAudioCmd::Pause);
        return;
    }
    if (mMpQueue.empty()) return;
    const bool failed = mMusicPlayer.openFailed();
    if (!failed && !mMusicPlayer.ended()) { mMpAtEnd = false; return; }
    if (mMpAtEnd) return;
    const bool bad = failed || mMusicPlayer.position() < 0.05;
    mMpBadRow = bad ? mMpBadRow + 1 : 0;
    if (mMpBadRow >= (int)mMpQueue.size()) {
        mMpAtEnd = true;
        mpAudioCmd(MpAudioCmd::Pause);
    } else if (mMpRepeat == 2 && !bad) {
        mpPlayCurrent();
    } else {
        mpStep(1, true);
    }
    requestFrame();   // the now-playing bar and Quick Menu show the new track
}

void NanoMenu::musicTick() {
    // Drive the XMB Waves background morph: target the music visualizer only while the
    // player is open on the Waves visualizer (vis 0). ps3bg ramps the blend internally
    // (~1s) so the leave transition still plays after the player closes; setting it
    // every frame (here, before the !mMpActive early-out) covers enter AND leave.
    ps3bg::setMusicVisTarget(mpWavesShown() ? 1.0f : 0.0f);
    float dt = mFrameDt;
    if (dt < 0.0f || dt > 0.2f) dt = 0.016f;
    // Player ENTER/LEAVE cross-fade, 1:1 with the web (drawBG mpEnterRaw/mpChromeRaw):
    // the now-playing bar fades over ~1.0s (linear progress -> smoothstep) while the XMB
    // chrome fades over ~0.4s (mMpChromeT, scaled into the chrome reveal in
    // renderPs3Xmb). Enter: bar IN, chrome OUT. Leave via minimize (Circle keeps the
    // audio + queue, so the bar can fade out live): bar OUT, chrome IN. A full close
    // clears the queue and snaps to the instant branch (the bar cannot fade without the
    // track data).
    if (mMpActive) {
        mMpEnterRaw = fminf(1.0f, mMpEnterRaw + dt / 1.0f);   // bar IN  ~1.0s
        mMpChromeT  = fmaxf(0.0f, mMpChromeT  - dt / 0.4f);   // chrome OUT ~0.4s
    } else if (!mMpQueue.empty()) {
        mMpEnterRaw = fmaxf(0.0f, mMpEnterRaw - dt / 1.0f);   // bar OUT ~1.0s (minimize)
        mMpChromeT  = fminf(1.0f, mMpChromeT  + dt / 0.4f);   // chrome IN ~0.4s
    } else {
        mMpEnterRaw = 0.0f;                                   // closed (queue cleared): instant
        mMpChromeT  = 1.0f;
    }
    mMpEnterT = mMpEnterRaw * mMpEnterRaw * (3.0f - 2.0f * mMpEnterRaw);   // smoothstep
    float fi = mMpFullInfo ? 1.0f : 0.0f;
    mMpFullInfoT += (fi - mMpFullInfoT) * fminf(1.0f, dt * 8.0f);
    // Waves<->Canyon visualizer crossfade: ramp the Canyon alpha toward 1 while the
    // Canyon is the active visualizer, 0 otherwise, over ~0.5s. As it ramps up the
    // wave morph (above) ramps down (vis != 0), so they dissolve into each other.
    // 0.5s for the active Square-cycle crossfade (web mpVisXfade); 1.0s on leave so the
    // visualizer fades out over the same arc as the bar (mMpEnterT leave fade).
    float cStep = dt / (mMpActive ? 0.5f : 1.0f);
    float canyonTarget = (mMpActive && mMpVis == 1) ? 1.0f : 0.0f;
    if (mMpCanyonAlpha < canyonTarget) mMpCanyonAlpha = fminf(canyonTarget, mMpCanyonAlpha + cStep);
    else if (mMpCanyonAlpha > canyonTarget) mMpCanyonAlpha = fmaxf(canyonTarget, mMpCanyonAlpha - cStep);
    float globeTarget = (mMpActive && mMpVis == 2) ? 1.0f : 0.0f;
    if (mMpGlobeAlpha < globeTarget) mMpGlobeAlpha = fminf(globeTarget, mMpGlobeAlpha + cStep);
    else if (mMpGlobeAlpha > globeTarget) mMpGlobeAlpha = fmaxf(globeTarget, mMpGlobeAlpha - cStep);
    // Leave fade complete: free a faded visualizer's GL so nothing lingers in the
    // background (lazy - re-inits on the next Square cycle). ready()-gated => idempotent.
    if (!mMpActive) {
        if (mMpCanyonAlpha <= 0.0f && ps3canyon::ready()) ps3canyon::shutdown();
        if (mMpGlobeAlpha  <= 0.0f && ps3mpglobe::ready()) ps3mpglobe::shutdown();
    }

    // The following run whether or not the Now-Playing screen is shown, so playback
    // keeps going while the player is minimized into the background.
    // Quick Menu "Resume Audio Player" visibility: rebuild the categories when audio
    // starts or stops so the item appears/disappears.
    bool audioLoaded = (!mMpQueue.empty() || (mMpIsRadio && !mMpRadioQueue.empty()))
                       && (mMusicPlayer.isPlaying() || mMusicPlayer.isPaused());
    if (audioLoaded != mMusicResumeShown) { mMusicResumeShown = audioLoaded; mPs3CatsStale = true; }
    // Commit a debounced scrub seek once input has settled (~0.22s). The heavy seek
    // (it joins+restarts the decoder) runs on the audio worker, so the render thread
    // never blocks; debouncing also avoids per-press churn while scrubbing.
    if (mMpSeekPending && nanophoto::sinceS(mEffectTime, mMpSeekInputT) >= 0.22f) {
        mMpSeekPending = false;
        mpAudioCmd(MpAudioCmd::Seek, mMpSeekTarget);
    }
    // Clear the loading latch once the worker actually starts the stream or gives up; until then
    // mpIsOpening() drives the loading spinner.
    if (mMpOpening && mpOpenDone()) mMpOpening = false;
    if (mMpTransientIcon >= 0 && nanophoto::untilS(mEffectTime, mMpTransientUntil) <= 0.0f) mMpTransientIcon = -1;
    mpAutoAdvance();
    // Internet Radio: a station the platform extractor cannot open (some Ogg/FLAC/HE-AAC raw
    // streams) would otherwise sit at a silent 0:00 - surface a clear one-shot message so the
    // user knows to try another station (Left/Right) or back out.
    if (mMpIsRadio && mMpActive && !mMpAdvancing && !mMpRadioErrShown && mMusicPlayer.openFailed()) {
        mMpRadioErrShown = true;
        mpShowMsg(trDyn("Could not open this station."), 1800.0f, 0);
    }

    if (!mMpActive) return;
    // Full-screen message chain (Deleting... -> Delete completed. -> mpNext).
    if (mMpMsgStart >= 0.0f && nanophoto::sinceS(mEffectTime, mMpMsgStart) >= mMpMsgDur / 1000.0f) {
        int then = mMpMsgThen; mMpMsgStart = -1.0f; mMpMsg.clear(); mMpMsgThen = 0;
        if (then == 1) mpShowMsg(trDyn("Delete completed."), 900.0f, 2);
        else if (then == 2) mpNext();
    }
}

// ---------------------------------------------------------------------------
// Now-Playing render (1:1 web drawMusicPlayer) + the TRIANGLE control panel.
// Virtual VW/VH == the web V.W/V.H; map with ps3::devX/devY/devS + XCF, and
// ps3::fontScale/baselineToTopY for fonts at a web baseline. The wave background
// is already drawn by render() before renderPs3Xmb; this draws the bar over it.
// ---------------------------------------------------------------------------
static inline float DXP(float f) { return ps3::devX(ps3::XCF(ps3::VW * f)); }   // abs X (web XCF)
static inline float DXD(float f) { return ps3::devS(ps3::XCF(ps3::VW * f)); }   // X delta (web XCF)
static inline float DYP(float f) { return ps3::devY(ps3::VH * f); }            // abs Y
static inline float SZ(float f)  { return ps3::devS(ps3::VH * f); }            // size from VH frac
static inline float FSZ(float px){ return ps3::fontScale(px); }                // font scale for NNpx
static inline float TOPY(float baseFrac, float px) {
    return ps3::baselineToTopY(ps3::devY(ps3::VH * baseFrac), ps3::fontScale(px));
}
// Music-player UI scale: double every element on small panels (shorter side
// <=768px, i.e. the Brick and below) for readability; 1x on larger displays.
static inline float mpUiScale(int w, int h) { return ((w < h ? w : h) <= 768) ? 2.0f : 1.0f; }
// Baseline-Y drawText helper: position by device baseline-Y (not a normalized
// fraction) so the scaled bottom bar can lay text out relative to the jacket.


static std::string mpFmtTime(double sec) {
    sec = std::min(std::max(0.0, sec), 359999.0);   // a file can name any length
    int s = (int)sec; int h = s / 3600; int m = (s % 3600) / 60; int ss = s % 60;
    char b[16]; snprintf(b, sizeof(b), "%02d:%02d:%02d", h, m, ss); return b;
}

// MP_CP control-panel table (web index.html:12089). act + grid (gx,gy) + the
// normal/shadow/focus audioplayer icon indices.
struct MpCp { const char* act; const char* label; float gx; float gy; int n; int s; int f; };
static const MpCp kMpCp[] = {
    {"vol",     "Volume Control",  -2,  1, 35, 49, 63},
    {"vis",     "Visual Player",   -1,  1, 29, 43, 57},
    {"addpl",   "Add to Playlist",  0,  1, 31, 45, 59},
    {"del",     "Delete",           1,  1, 30, 44, 58},
    {"disp",    "Display",          2,  1, 34, 48, 62},
    {"prev",    "Previous",        -3,  0, 36, 50, 64},
    {"next",    "Next",            -2,  0, 37, 51, 65},
    {"rew",     "Fast Reverse",    -1,  0, 41, 55, 69},
    {"ff",      "Fast Forward",     0,  0, 42, 56, 70},
    {"play",    "Play",             1,  0, 38, 52, 66},
    {"pause",   "Pause",            2,  0, 39, 53, 67},
    {"stop",    "Stop",             3,  0, 40, 54, 68},
    {"repeat",  "Repeat",        -0.6f, -1, 32, 46, 60},
    {"shuffle", "Shuffle",         0.8f, -1, 33, 47, 61},
};
static const int kMpCpCount = (int)(sizeof(kMpCp) / sizeof(kMpCp[0]));
static int mpCpDefault() { for (int i = 0; i < kMpCpCount; i++) if (!strcmp(kMpCp[i].act, "play")) return i; return 0; }

void NanoMenu::mpShowMsg(const std::string& text, float durMs, int then) {
    if (!mMpActive) { photoShowBanner(text); return; }   // the playlist list over the Music column
    mMpMsg = text; mMpMsgStart = mEffectTime; mMpMsgDur = durMs; mMpMsgThen = then;
}

// The extra music visualizers are the full-screen procedural wallpaper effects:
// Plasma, Fire, Aurora, Ripple, Checkerboard, Spiral and the XMB ribbon. These are
// stateless shaders, so they switch cleanly with no particle-pool conflict against
// the home wallpaper. mMpVis 3.. select these in order, so Square cycles XMB Waves,
// Canyon, Globe, then each effect. (The particle effects 1..10 stay home wallpapers
// only - they would fight the shared particle pool with the home wallpaper.)
static const int kMpExtraVis[] = {11, 16, 17, 18, 19, 20, 21};
static const int kMpExtraVisCount = (int)(sizeof(kMpExtraVis) / sizeof(kMpExtraVis[0]));

int NanoMenu::mpVisCount() const { return 3 + kMpExtraVisCount; }

int NanoMenu::mpVisEffectId() const {
    int i = mMpVis - 3;
    if (i < 0 || i >= kMpExtraVisCount) return 0;
    return kMpExtraVis[i];
}

void NanoMenu::mpCycleVis() {
    mMpVis = (mMpVis + 1) % mpVisCount();   // 0 Waves, 1 Canyon, 2 Globe, 3.. wallpaper effects
    if (mMpVis == 0)    { mMpBanner = "XMB Waves"; mMpWavesChosen = true; }
    else if (mMpVis == 1) mMpBanner = "Canyon";
    else if (mMpVis == 2) mMpBanner = "Globe";
    else                  mMpBanner = kEffectNames[mpVisEffectId()];
    mMpBannerStart = mEffectTime;
    // Lazy-init the Canyon on first switch to it, and restart its flythrough.
    if (mMpVis == 1) { ps3canyon::init(); ps3canyon::reset(); }
    // Lazy-init the real Globe renderer and restart its scene cycle.
    else if (mMpVis == 2) { ps3mpglobe::init(); ps3mpglobe::reset(); }
    // Particle wallpaper effects (1..10) need their pool seeded when selected.
    else if (mMpVis >= 3) { int e = mpVisEffectId(); if (e >= 1 && e <= 10) initEffects(); }
}

void NanoMenu::renderMusicPlayer() {
    // Resolve the current item's display data: a made-up track for the Internet Radio session
    // (synthesized from the station + the live stream's codec), else the real library track.
    MusicTrack radioT;
    const MusicTrack* tp = nullptr;
    int ti = -1;
    const bool live = mMpIsRadio;
    if (live) {
        if (mMpRadioQueue.empty()) { mMpActive = false; return; }
        if (mMpIdx < 0 || mMpIdx >= (int)mMpRadioQueue.size()) return;
        const RadioStation& s = mMpRadioQueue[mMpIdx];
        radioT.title = s.name;
        radioT.artist = s.group.empty() ? std::string(trDyn("Internet Radio")) : s.group;
        NanoAudioPlayer::Meta m = mMusicPlayer.meta();
        radioT.codec = m.codec;
        tp = &radioT;
    } else {
        if (mMpQueue.empty()) { mMpActive = false; return; }
        ti = (mMpIdx >= 0 && mMpIdx < (int)mMpQueue.size()) ? mMpQueue[mMpIdx] : -1;
        if (ti >= 0 && ti < (int)mMusicTracks.size()) {
            tp = &mMusicTracks[ti];
        } else {   // gone from the library, but still playing
            ti = -1;
            radioT.title = mMpIdx >= 0 && mMpIdx < (int)mMpQueueFiles.size()
                    ? stripExt(baseName(mMpQueueFiles[mMpIdx])) : std::string();
            tp = &radioT;
        }
    }
    const MusicTrack& t = *tp;
    float enter = mMpEnterT;
    bool panelUp = mMpCpOpen || mMpCpClosing;
    // Touch: a tap shows the control panel, and with it up, a tap off its controls hides it.
    if (mMpActive) {
        const bool panel = mMpCpOpen;
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this, panel]() {
            if (!mMpActive || mMpCpOpen != panel || mMpPlChooserActive || mMpDelConfirmActive || mpIsOpening()) return;
            if (panel) closeMpOpt(); else openMpOpt(true);
            mDisplayDirty = true;
        });
    }

    // Canyon visualizer: drawn over the (wave) background and under the Now-Playing
    // bar, cross-faded in by mMpCanyonAlpha. The wave morph fades out as this fades
    // in (musicTick), so the two visualizers dissolve into each other. Audio-reactive
    // via the live FFT bands (bass -> camera speed, mid -> tonemap exposure).
    if (mMpCanyonAlpha > 0.001f) {
        NanoAudioPlayer::Bands ab; mMusicPlayer.getBands(ab);
        nanoaudio::Bands cb; cb.bass = ab.bass; cb.mid = ab.mid; cb.treble = ab.treble;
        ps3canyon::render(mWidth, mHeight, sDrmRotMat, mMpCanyonAlpha, mFrameDt, cb);
    }
    // Globe visualizer: the real XMB web globe (NanoMenuMusicGlobe / ps3mpglobe) - a
    // ray-marched earth + atmosphere + sun + bloom, replaying the real firmware scene
    // camera paths. Drawn over the (faded) background / Canyon and under the bar,
    // cross-faded by mMpGlobeAlpha. Audio-reactive bands feed the renderer.
    if (mMpGlobeAlpha > 0.001f) {
        NanoAudioPlayer::Bands gb; mMusicPlayer.getBands(gb);
        nanoaudio::Bands cb; cb.bass = gb.bass; cb.mid = gb.mid; cb.treble = gb.treble;
        ps3mpglobe::render(mWidth, mHeight, sDrmRotMat, mMpGlobeAlpha, mFrameDt, cb);
    }

    // Scrim: darken a busy custom wallpaper so the Now-Playing art / text / controls read clearly
    // (music players conventionally dim the background). Only over a custom wallpaper - the default
    // wave keeps the clean 1:1 web look - and faded out as a full-screen visualizer takes over. Also over
    // a look's own light background (the DSi field), which the white text would be lost on.
    const bool lightLook = ps3bg::still() && mMpVis < 3 && !overAppScrim() && ps3bg::backgroundLuma() >= 0.4f;
    if (wallpaperActive(mRenderingPanel) || lightLook) {
        float visCov = fmaxf(mMpCanyonAlpha, mMpGlobeAlpha);
        float scrimA = 0.5f * (1.0f - 0.8f * fminf(1.0f, visCov)) * enter;
        if (scrimA > 0.01f) drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, scrimA);
    }

    mTextOutlineMode = 1;

    // The Now-Playing bar (jacket / title / artist / seek cluster) renders at 1.5x on
    // small panels (<=768) for readability; the control-panel icon grid keeps the 2x
    // bump (user request). The info-cluster left edge (clX below) widens at 1.5x so the
    // bigger elapsed/total time strings do not overlap on the seek line.
    float mpUi = ((mWidth < mHeight ? mWidth : mHeight) <= 768) ? 1.5f : 1.0f;

    // PORTRAIT (tall) panels get a vertical, phone-style Now-Playing layout: a large centred
    // album jacket in the upper area, the title + artist centred beneath it, then the seek /
    // time cluster stacked full-width below. The PS3 web layout is a landscape BOTTOM BAR that
    // crams into a strip and overlaps the elapsed/total time strings on a narrow 480-wide panel;
    // landscape and square panels keep the exact 1:1 web bottom-bar layout (else branch).
    const bool mpPortrait = (mHeight >= (int)(mWidth * 1.2f));

    float jsz, ax, ay, tx, titleBaseY, artistBaseY, clX, clEnd, titleRight;
    float lineTop, lineTime, seekY;
    bool  mpCenter;                              // centre title/artist (portrait) vs left of jacket
    if (mpPortrait) {
        // The now-playing layout EASES between two forms as the control grid animates in/out (so it
        // never jumps): SPREAD (large centred jacket, info down the panel) when no panel, and COMPACT
        // (jacket + info compressed into the top) when the panel is up, freeing the lower half for the
        // grid. panelT tracks the same 0.2s open/close animation drawMpOpt uses.
        float panelT;
        if (mMpCpOpen)         panelT = (mMpCpAnimStart >= 0.0f) ? fminf(1.0f, nanophoto::sinceS(mEffectTime, mMpCpAnimStart) / 0.2f) : 1.0f;
        else if (mMpCpClosing) panelT = fmaxf(0.0f, 1.0f - nanophoto::sinceS(mEffectTime, mMpCpCloseStart) / 0.2f);
        else                   panelT = 0.0f;
        if (panelT > 0.001f && panelT < 0.999f) mDisplayDirty = true;   // keep animating the transition
        const float pe = panelT * panelT * (3.0f - 2.0f * panelT);      // smoothstep ease
        auto lp = [&](float spread, float compact) { return spread + (compact - spread) * pe; };
        const float Hf = (float)mHeight;
        jsz = lp(fminf((float)mWidth * 0.62f, Hf * 0.34f), fminf((float)mWidth * 0.38f, Hf * 0.19f));
        ay  = lp(Hf * 0.150f, Hf * 0.090f);
        titleBaseY  = ay + jsz     + lp(Hf * 0.060f, Hf * 0.045f);
        artistBaseY = titleBaseY   + lp(Hf * 0.040f, Hf * 0.032f);
        lineTop     = artistBaseY  + lp(Hf * 0.058f, Hf * 0.045f);   // codec (left) + counter (right)
        seekY       = lineTop      + lp(Hf * 0.030f, Hf * 0.026f);   // full-width seek bar
        lineTime    = seekY        + lp(Hf * 0.044f, Hf * 0.036f);   // elapsed / total under the bar
        ax  = ((float)mWidth - jsz) * 0.5f;     // centred jacket
        mpCenter = true;
        tx = (float)mWidth * 0.5f;              // centre anchor for the centred text lines
        clX = (float)mWidth * 0.10f; clEnd = (float)mWidth * 0.90f;   // full-width info band
        titleRight = clEnd;
    } else {
        // jacket cover: bottom edge fixed at 0.912 (the 1x web position) so the bar grows
        // UPWARD when scaled. Title/artist baselines are taken relative to the jacket so
        // their spacing scales too (exactly 0.866 / 0.900 at 1x).
        jsz = SZ(0.085f * mpUi); ax = DXP(0.066f); ay = DYP(0.912f) - jsz;
        mpCenter = false;
        tx = ax + jsz + DXD(0.013f * mpUi);
        titleBaseY = ay + jsz * 0.46f;     // == devY(0.866) at 1x
        artistBaseY = ay + jsz * 0.86f;    // == devY(0.900) at 1x
        // Right info cluster geometry (used to clip the title): wider at the 1.5x bar so
        // the larger elapsed/total time strings fit without overlapping.
        clX = DXP(mpUi > 1.2f ? 0.62f : 0.738f); clEnd = DXP(0.940f);
        titleRight = mMpFullInfo ? (clX - DXD(0.015f)) : DXP(0.955f);
        lineTop  = ay + jsz * 0.22f;   // counter + codec
        lineTime = ay + jsz * 0.60f;   // elapsed / total
        seekY    = ay + jsz * 0.88f;   // seek bar
    }

    // Album art: per-track image, else per-folder cover, else the note placeholder.
    // Internet Radio has no local file - always the note placeholder.
    GLuint jac = (ti >= 0) ? mpTrackArt(ti) : 0; if (!jac) jac = mpJacket();
    if (jac) drawIconTex(jac, ax, ay, jsz, jsz, 1.0f, 1.0f, 1.0f, enter);

    // Text band: portrait centres each line in the full-width content band and marquees when
    // too wide; landscape clips to the band LEFT of the right info-cluster (1:1 web marquee) so
    // neither line spills into the time/codec/seek cluster.
    float bandW = mpCenter ? (clEnd - clX) : (titleRight - tx);
    // Smooth ping-pong offset for text wider than maxW (web HOLD/SPEED easing).
    auto marqueeOff = [&](float w, float maxW) -> float {
        if (w <= maxW || maxW <= 0) return 0.0f;
        float over = w - maxW;
        const float HOLD = 1100.0f, SPEED = 55.0f;   // ms hold at each end, virtual px/s
        float scrollT = fmaxf(350.0f, over / fmaxf(1.0f, ps3::devS(SPEED * mpUi)) * 1000.0f);
        float cyc = HOLD + scrollT + HOLD + scrollT;
        float tt = fmodf(mEffectTime * 1000.0f, cyc);
        float p;
        if (tt < HOLD) p = 0.0f;
        else if (tt < HOLD + scrollT) { float u = (tt - HOLD) / scrollT; p = u * u * (3 - 2 * u); }
        else if (tt < HOLD + scrollT + HOLD) p = 1.0f;
        else { float u = (tt - HOLD - scrollT - HOLD) / scrollT; p = 1.0f - u * u * (3 - 2 * u); }
        return over * p;
    };
    // Rotation+flip-aware horizontal clip band [bx, bx+bw] over the full screen
    // height (the web ctx.clip), so a marquee's hold-at-start never spills past
    // the band. Mapped through the composed matrix (see scissorLogicalRect).
    auto clipBand = [&](float bx, float bw) {
        scissorLogicalRect(bx, 0.0f, fmaxf(0.0f, bw), (float)mHeight);
    };

    // Draw one info line either LEFT-aligned at tx (landscape, beside the jacket) or CENTRED in
    // the content band (portrait, under the jacket); either way clipped to the band and
    // marquee-bounced when wider than it, so it never spills into the time/codec/seek cluster.
    const float mpBandL = mpCenter ? clX : tx;
    auto drawMpLine = [&](const char* s, float baseY, float fscale, float alpha) {
        float w = measureText(s, fscale);
        float off = marqueeOff(w, bandW);
        clipBand(mpBandL, bandW);
        float drawX = (w > bandW) ? (mpBandL - off)                     // too wide: marquee from band left
                                  : (mpCenter ? tx - w * 0.5f : tx);    // fits: centre (portrait) / left (landscape)
        drawText(s, drawX, ps3::baselineToTopY(baseY, fscale), fscale, 1.0f, 1.0f, 1.0f, alpha);
        glDisable(GL_SCISSOR_TEST);
    };

    // title (marquee bounce when too wide)
    float titleScale = FSZ(32.0f * mpUi);
    drawMpLine(t.title.c_str(), titleBaseY, titleScale, 0.95f * enter);

    // artist / album (70%). Internet Radio shows just the station group (no "/ album").
    std::string sub = live ? (t.artist.empty() ? std::string(trDyn("Internet Radio")) : t.artist)
                           : (t.artist.empty() ? "-" : musicMetaShown(t.artist)) + " / " + (t.album.empty() ? "-" : musicMetaShown(t.album));
    float subScale = FSZ(19.0f * mpUi);
    drawMpLine(sub.c_str(), artistBaseY, subScale, 0.70f * enter);

    // full-info cluster: counter + codec on a top line, elapsed (left) and total
    // (right) flanking a full-width seek bar - the HH:MM:SS strings never collide
    // with the codec badge and the whole thing fits when doubled.
    if (mMpFullInfoT > 0.001f) {
        float fa = enter * mMpFullInfoT;
        double dur = mMusicPlayer.duration();
        // While scrubbing, preview the pending target so the time + bar track the
        // press instantly (the real seek commits after input settles).
        double cur = mMpSeekPending ? mMpSeekTarget : mMusicPlayer.position();
        // lineTop (counter + codec), seekY (bar) and lineTime (elapsed / total) were positioned
        // above per orientation: relative to the jacket in landscape, stacked under the art in portrait.
        // counter N/M right-aligned at clEnd
        int qn = live ? (int)mMpRadioQueue.size() : (int)mMpQueue.size();
        char cnt[24]; snprintf(cnt, sizeof(cnt), "%d / %d", mMpIdx + 1, qn);
        float cs = FSZ(17.0f * mpUi); float cnw = measureText(cnt, cs);
        drawText(cnt, clEnd - cnw, ps3::baselineToTopY(lineTop, cs), cs, 1.0f, 1.0f, 1.0f, 0.70f * fa);
        // codec badge left-aligned at clX (top line, off the time row, never overlaps it)
        static const struct { const char* c; int i; } kCodec[] = {
            {"MP3",24},{"ATRAC",22},{"AAC",23},{"PCM",25},{"CD",26},{"WMA",27},{"FLAC",25},{"OGG",23},{"OPUS",23}};
        int cIdx = 24; for (auto& e : kCodec) if (t.codec == e.c) { cIdx = e.i; break; }
        GLuint cIc = mpIcon(cIdx);
        if (cIc) { float ch = SZ(0.024f * mpUi); float cbw = ch * mpIconAR(cIdx);
                   drawIconTex(cIc, clX, lineTop - ch, cbw, ch, 1, 1, 1, fa); }
        if (live) {
            // Internet Radio is a live stream: no elapsed/total and no seek bar. Show how long
            // we have been listening (left) and a "LIVE" badge (right), with a static full-width
            // bar so the layout matches the local-track player.
            float ts = FSZ(22.0f * mpUi);
            std::string el = mpFmtTime(cur);
            drawText(el.c_str(), clX, ps3::baselineToTopY(lineTime, ts), ts, 1.0f, 1.0f, 1.0f, 0.80f * fa);
            const char* liveStr = trDyn("LIVE");
            float lw = measureText(liveStr, ts);
            drawText(liveStr, clEnd - lw, ps3::baselineToTopY(lineTime, ts), ts, 1.0f, 0.45f, 0.45f, 0.90f * fa);
            float sx = clX, sw = clEnd - clX, shh = SZ(0.012f * mpUi);
            drawQuad(sx, seekY, sw, shh, 70/255.0f, 70/255.0f, 70/255.0f, 0.95f * fa);
            drawQuad(sx, seekY, sw, shh, 245/255.0f, 90/255.0f, 90/255.0f, 0.35f * fa);   // live tint
        } else {
            // elapsed (left) / total (right) on the time line
            float ts = FSZ(22.0f * mpUi);
            std::string el = mpFmtTime(cur);
            std::string tot = (dur > 0 ? mpFmtTime(dur) : "--:--:--");
            drawText(el.c_str(), clX, ps3::baselineToTopY(lineTime, ts), ts, 1.0f, 1.0f, 1.0f, 0.80f * fa);
            float totw = measureText(tot.c_str(), ts);
            drawText(tot.c_str(), clEnd - totw, ps3::baselineToTopY(lineTime, ts), ts, 1.0f, 1.0f, 1.0f, 0.80f * fa);
            // full-width seek bar
            float sx = clX, sw = clEnd - clX, shh = SZ(0.012f * mpUi);
            drawQuad(sx, seekY, sw, shh, 70/255.0f, 70/255.0f, 70/255.0f, 0.95f * fa);
            drawQuad(sx, seekY, sw, fmaxf(1.0f, SZ(0.0015f * mpUi)), 150/255.0f, 150/255.0f, 150/255.0f, 0.85f * fa);
            float frac = dur > 0 ? (float)(cur / dur) : 0.0f; if (frac < 0) frac = 0; if (frac > 1) frac = 1;
            if (frac > 0) drawQuad(sx, seekY, fmaxf(2.0f, sw * frac), shh, 245/255.0f, 245/255.0f, 245/255.0f, 0.95f * fa);
            // Touch: a tap or a drag on the bar previews that spot; musicTick seeks once it settles.
            if (dur > 0.0 && fa > 0.5f && mMpActive)
                touchSeekBarZone({sx, seekY, sw, shh}, [this](float f) {
                    if (!mMpActive || mMpIsRadio || mMpPlChooserActive || mMpDelConfirmActive) return;
                    const double d = mMusicPlayer.duration();
                    if (d <= 0.0) return;
                    mMpSeekTarget = f * d; mMpSeekPending = true; mMpSeekInputT = mEffectTime;
                    mDisplayDirty = true;
                });
        }
    }

    if (panelUp) drawMpStatusRow(ax, enter);

    // visualizer-name banner (1500ms, fade 150 in / 300 out, top-left)
    if (mMpBannerStart >= 0.0f) {
        float el = nanophoto::sinceS(mEffectTime, mMpBannerStart) * 1000.0f;
        if (el > 1500.0f) mMpBannerStart = -1.0f;
        else {
            float a = el < 150.0f ? el / 150.0f : (el > 1200.0f ? (1500.0f - el) / 300.0f : 1.0f);
            if (a < 0) a = 0;
            drawText(trDyn(mMpBanner.c_str()), DXP(0.045f), TOPY(0.11f, 24.0f * mpUi), FSZ(24.0f * mpUi), 1.0f, 1.0f, 1.0f, a);
        }
    }

    // Touch exit chevron (top-left), shown with the control panel; tapping it leaves
    // the Now Playing view. Styled like the photo/video viewer chevrons.
    if (mMpCpOpen || mMpCpClosing) {
        float ca = enter * (mMpCpOpen ? 1.0f : fmaxf(0.0f, 1.0f - nanophoto::sinceS(mEffectTime, mMpCpCloseStart) / 0.2f));
        const char* arrow = "\xE2\x80\xB9";   // U+2039
        // Full-panel placement, sized to the short side.
        float shortSide = (float)(mWidth < mHeight ? mWidth : mHeight);
        float afs = (shortSide * 0.11f) / 16.0f;
        float aw = measureText(arrow, afs);
        float acx = mWidth * 0.07f, acy = mHeight * 0.075f;
        float ax = acx - aw * 0.5f, ay = ps3::baselineToTopY(acy + 16.0f * afs * 0.30f, afs);
        float so = shortSide * 0.003f;
        drawText(arrow, ax + so, ay + so, afs, 0.0f, 0.0f, 0.0f, 0.55f * ca);
        drawText(arrow, ax, ay, afs, 0.86f, 0.92f, 1.0f, 0.96f * ca);
        if (mMpActive) {
            const float r = fmaxf(mWidth, mHeight) * 0.11f;   // a comfortable finger target
            mTouch.press(TouchRect{ax, ay, aw, afs * 16.0f}.grownTo(r, r), [this]() {
                if (!mMpActive || mMpPlChooserActive || mMpDelConfirmActive) return;
                minimizeMusicPlayer();
                mDisplayDirty = true;
            });
        }
    }

    // control panel
    if (mMpCpOpen) drawMpOpt(-1.0f);
    else if (mMpCpClosing) {
        float p = nanophoto::sinceS(mEffectTime, mMpCpCloseStart) / 0.2f;
        if (p >= 1.0f) mMpCpClosing = false; else drawMpOpt(1.0f - p);
    }

    // full-screen message (Deleting... / Delete completed.)
    if (mMpMsgStart >= 0.0f) {
        float el = nanophoto::sinceS(mEffectTime, mMpMsgStart) * 1000.0f;
        float fade = fminf(1.0f, el / 150.0f) * fminf(1.0f, fmaxf(0.0f, (mMpMsgDur - el)) / 200.0f);
        drawQuad(0, 0, (float)mWidth, (float)mHeight, 0, 0, 0, 0.45f * fade);
        float ms = FSZ(28.0f * mpUi); float mw = measureText(mMpMsg.c_str(), ms);
        drawText(mMpMsg.c_str(), (mWidth - mw) * 0.5f, TOPY(0.5f, 28.0f * mpUi), ms, 1.0f, 1.0f, 1.0f, fade);
    }
    // Add-to-Playlist chooser modal (drawn on top of everything in the player).
    if (mMpPlChooserActive || mMpPlChooserAnim > 0.004f) drawMpPlChooser();
    // Delete confirm modal (in-player; keeps the player alive on delete).
    if (mMpDelConfirmActive || mMpDelConfirmAnim > 0.004f) drawMpDelConfirm();

    // Loading spinner while a slow open is in flight (radio / HLS streams). Local files
    // start playing within a frame, and the ~300ms delay-before-show keeps the spinner
    // from flashing for them. Audio open is already off the render thread, so this is
    // purely a visible "is it loading" indicator + a cancel affordance (Back aborts).
    const float openFor = nanophoto::sinceS(mEffectTime, mMpOpenStartT);
    if (mpIsOpening() && openFor > 0.3f) {
        float a = fminf(1.0f, (openFor - 0.3f) / 0.25f);
        drawQuad(0, 0, (float)mWidth, (float)mHeight, 0, 0, 0, 0.35f * a);   // dim scrim
        drawLoadingSpinner(mWidth * 0.5f, mHeight * 0.5f, mHeight * 0.06f, 0.9f * a);
        float fs = ps3::fontScale(24.0f);
        const char* lt = trDyn(mMpIsRadio ? "Connecting..." : "Loading...");
        drawText(lt, (mWidth - measureText(lt, fs)) * 0.5f,
                 ps3::baselineToTopY(mHeight * 0.5f + mHeight * 0.07f, fs), fs, 1.0f, 1.0f, 1.0f, 0.9f * a);
        float cfs = ps3::fontScale(18.0f);
        const char* ct = trDyn("Back: Cancel");
        const float cw = measureText(ct, cfs), cy = ps3::baselineToTopY(mHeight * 0.5f + mHeight * 0.12f, cfs);
        drawText(ct, (mWidth - cw) * 0.5f, cy, cfs, 1.0f, 1.0f, 1.0f, 0.7f * a);
        if (mMpActive) {
            mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight});
            touchButtonZone(BTN_EAST, {(mWidth - cw) * 0.5f, cy, cw, cfs * 16.0f});
        }
    }
    mTextOutlineMode = 0;
}

// play-state / transport / repeat / shuffle row above the jacket (panel open).
void NanoMenu::drawMpStatusRow(float ax, float fade) {
    float mpUi = ((mWidth < mHeight ? mWidth : mHeight) <= 768) ? 1.5f : 1.0f;  // match the 1.5x bar jacket
    // Match renderMusicPlayer's jacket geometry (portrait = big centred art, else the web bottom bar)
    // and place the status strip just above the jacket.
    const bool mpPortrait = (mHeight >= (int)(mWidth * 1.2f));
    float jsz, ay, h, y;
    if (mpPortrait) {
        // Match renderMusicPlayer's panel-open compact art (drawMpStatusRow only runs with the panel
        // open) and sit the play-state strip in the top margin above it.
        jsz = fminf((float)mWidth * 0.38f, (float)mHeight * 0.19f);
        ay  = (float)mHeight * 0.090f;
        h   = jsz * 0.24f;
        y   = ay - h * 0.75f;   // top strip, just above the compact art
    } else {
        jsz = SZ(0.085f * mpUi); ay = DYP(0.912f) - jsz;   // match the scaled jacket
        h   = SZ(0.030f * mpUi);
        y   = ay - jsz * 0.53f;   // centred just above the jacket (== 0.782 at 1x)
    }
    float x = ax + jsz * 0.5f - h * 0.5f;
    float a = 0.95f * fade;
    // native aspect (the repeat/shuffle/one glyphs are non-square pills) + a subtle
    // drop-shadow (offset dark copy; no shadowBlur on GLES2), per web drawMpStatusRow.
    auto ico = [&](int idx, float scale) {
        GLuint ic = mpIcon(idx); if (!ic) return;
        float hh = h * scale, ww = hh * mpIconAR(idx);
        drawIconTex(ic, x + SZ(0.0012f * mpUi), y - hh * 0.5f + SZ(0.0012f * mpUi), ww, hh, 0, 0, 0, 0.6f * a);
        drawIconTex(ic, x, y - hh * 0.5f, ww, hh, 1, 1, 1, a);
        x += ww + DXD(0.008f * mpUi);
    };
    bool paused = mMusicPlayer.isPaused(), stopped = mMusicPlayer.isStopped();
    // base play-state glyph; a transient transport action briefly overrides it
    if (mMpTransientIcon >= 0 && nanophoto::untilS(mEffectTime, mMpTransientUntil) > 0.0f) ico(mMpTransientIcon, 1.0f);
    else ico(stopped ? 4 : (paused ? 3 : 0), 1.0f);
    x += DXD(0.004f * mpUi);
    if (mMpRepeat == 1) ico(7, 1.0f);                       // repeat ALL = loop
    else if (mMpRepeat == 2) { ico(7, 1.0f); ico(8, 0.75f); }   // repeat ONE = loop + "1"
    if (mMpShuffle) ico(9, 1.0f);                           // shuffle pill
}

// Full-panel control-grid layout, shared by the draws (drawMpOpt/drawMpVolMeter), which also
// register their controls as touch zones. The grid spans the whole panel width and is
// sized to the panel's short side (see ps3::mediaGrid), so it adapts to any size/aspect (square
// 720x720, portrait, ultrawide) instead of being squeezed into the letterboxed XMB frame and then
// bloated by a 2x-3x UI/touch multiplier. Music's cy = oy - gy*cellY (gy grows upward), so oy is
// the vertical centre of the row block (its gy==0 row).
struct MpLayout { float ox, oy, cellX, cellY, ih, cx, labBaseY; };
static MpLayout mpLayout(int W, int H) {
    float gxLo = 1e9f, gxHi = -1e9f, gyLo = 1e9f, gyHi = -1e9f;
    for (int i = 0; i < kMpCpCount; i++) {
        const MpCp& b = kMpCp[i];
        if (b.gx < gxLo) gxLo = b.gx; if (b.gx > gxHi) gxHi = b.gx;
        if (b.gy < gyLo) gyLo = b.gy; if (b.gy > gyHi) gyHi = b.gy;
    }
    ps3::MediaGrid g = ps3::mediaGrid(W, H, gxLo, gxHi, gyLo, gyHi);
    MpLayout m;
    m.ox = g.ox; m.oy = g.centerY; m.cellX = g.cellX; m.cellY = g.cellY; m.ih = g.icon;
    // Portrait: the now-playing view compresses into the top half (renderMusicPlayer), so drop the
    // grid into the lower half's free space instead of centring it over the album art.
    if (H >= (int)(W * 1.2f)) m.oy = (float)H * 0.70f;
    m.cx = (float)W * 0.5f;                          // grid is centred horizontally
    m.labBaseY = m.oy + m.cellY + m.ih * 0.9f;       // below the bottom (gy==gyLo) row
    return m;
}

void NanoMenu::drawMpOpt(float closeT) {
    float t = (closeT >= 0.0f) ? closeT
            : (mMpCpAnimStart >= 0.0f ? fminf(1.0f, nanophoto::sinceS(mEffectTime, mMpCpAnimStart) / 0.2f) : 1.0f);
    if (t < 0) t = 0;
    MpLayout m = mpLayout(mWidth, mHeight);
    float ox = m.ox - (1.0f - t) * m.cellX * 0.5f;   // slide in from the left
    float oy = m.oy;
    float cellX = m.cellX, cellY = m.cellY, ih = m.ih;
    float pulse = 0.5f + 0.5f * cosf(mEffectTime * 2.0f * 3.14159f / 1.5f);   // ~1.5s breathe
    const bool touch = mMpActive && mMpCpOpen && closeT < 0.0f;
    for (int i = 0; i < kMpCpCount; i++) {
        const MpCp& b = kMpCp[i];
        bool focus = (i == mMpCpSel);
        float cx = ox + b.gx * cellX, cy = oy - b.gy * cellY;
        if (touch)
            mTouch.tap({cx - cellX * 0.5f, cy - cellY * 0.5f, cellX, cellY}, [this, i]() {
                if (!mMpActive || !mMpCpOpen || mMpVolSub || mMpPlChooserActive || mMpDelConfirmActive) return;
                mMpCpSelPrev = mMpCpSel; mMpCpFocusStart = mEffectTime; mMpCpSel = i;
                mpOptActivate();
                mDisplayDirty = true;
            });
        // focus grow-in / shrink-back (~140ms cubic ease-out), web drawMpOpt
        float baseScale = focus ? 1.18f : 1.0f;
        if (mMpCpFocusStart >= 0.0f) {
            float fe = fminf(1.0f, nanophoto::sinceS(mEffectTime, mMpCpFocusStart) / 0.14f);
            float fk = 1.0f - powf(1.0f - fe, 3.0f);
            if (focus) baseScale = 1.0f + 0.18f * fk;
            else if (i == mMpCpSelPrev) baseScale = 1.18f - 0.18f * fk;
        }
        // press dip + brightness flash on the activated control (240ms)
        float ps = baseScale, flash = 0.0f;
        if (mMpCpPressSel == i && mMpCpPressStart >= 0.0f) {
            float e = nanophoto::sinceS(mEffectTime, mMpCpPressStart) / 0.24f;
            if (e < 1.0f) { float s = sinf(e * 3.14159265f); ps *= 1.0f - 0.18f * s; flash = s * 0.55f; }
        }
        // The web SKIPS the firmware "shadow" plate (b.s, a near-opaque dark square that
        // muddies the visualizer) and draws clean glyphs with a subtle drop-shadow / halo.
        GLuint gN = mpIcon(b.n), gF = mpIcon(b.f);   // also populates the aspect cache
        auto glyph = [&](GLuint tex, int arIdx, float dx, float dy, float r, float g, float bl, float al) {
            if (!tex) return;
            float hh = ih * ps, ww = hh * mpIconAR(arIdx);
            drawIconTex(tex, cx - ww * 0.5f + dx, cy - hh * 0.5f + dy, ww, hh, r, g, bl, t * al);
        };
        // Soft semi-transparent dark stroke (8-direction outline) so the silvery glyphs read on
        // ANY backdrop - a bright video/photo frame as well as the dark wave. On a dark backdrop
        // it is nearly invisible; on a light one it draws a soft contrasting edge. Plus a slightly
        // offset drop shadow for depth.
        auto stroke = [&](GLuint tex, int arIdx, float al) {
            float r = ih * 0.045f, d = r * 0.7071f;
            glyph(tex, arIdx,  r, 0, 0, 0, 0, al); glyph(tex, arIdx, -r, 0, 0, 0, 0, al);
            glyph(tex, arIdx, 0,  r, 0, 0, 0, al); glyph(tex, arIdx, 0, -r, 0, 0, 0, al);
            glyph(tex, arIdx,  d, d, 0, 0, 0, al); glyph(tex, arIdx, -d, d, 0, 0, 0, al);
            glyph(tex, arIdx,  d,-d, 0, 0, 0, al); glyph(tex, arIdx, -d,-d, 0, 0, 0, al);
        };
        // Layered soft drop shadow so the glyphs lift off bright content (near dark cast +
        // wider low-alpha falloff), drawn under the stroke and glyph.
        auto shadow = [&](GLuint tex, int arIdx, float m) {
            glyph(tex, arIdx, ih * 0.05f, ih * 0.075f, 0, 0, 0, 0.55f * m);   // near, dark
            glyph(tex, arIdx, ih * 0.09f, ih * 0.130f, 0, 0, 0, 0.30f * m);   // wider soft falloff
        };
        if (focus) {
            shadow(gF, b.f, 1.0f);
            stroke(gF, b.f, 0.55f);
            // breathing halo (faint enlarged focus glyph; no shadowBlur on GLES2) + crisp glyph
            if (gF) {
                float hh = ih * ps * 1.18f, ww = hh * mpIconAR(b.f);
                drawIconTex(gF, cx - ww * 0.5f, cy - hh * 0.5f, ww, hh, 0.86f, 0.92f, 1.0f, t * (0.18f + 0.16f * pulse));
            }
            glyph(gF, b.f, 0, 0, 1, 1, 1, 1.0f);
        } else {
            // Unfocused icons render at half opacity so the focused one stands out.
            shadow(gN, b.n, 0.5f);
            stroke(gN, b.n, 0.28f);
            glyph(gN, b.n, 0, 0, 1, 1, 1, 0.5f);                       // dimmed glyph (half opacity)
        }
        if (flash > 0.0f) glyph(gF, b.f, 0, 0, 1, 1, 1, flash);        // activate brightness pop
    }
    // focused-item label, centred under the grid. (The firmware "SELECT" button-hint pill was
    // dropped per user request - it is meaningless on a touch panel.) Suppressed while the Volume
    // submeter is open (it draws its own "Volume Control" title at the same spot). Icon-relative.
    if (mMpCpSel >= 0 && mMpCpSel < kMpCpCount && !mMpVolSub) {
        const char* lab = trDyn(kMpCp[mMpCpSel].label);
        float ls = (ih * 0.42f) / 16.0f, lw = measureText(lab, ls);
        drawText(lab, m.cx - lw * 0.5f, ps3::baselineToTopY(m.labBaseY, ls), ls, 1.0f, 1.0f, 1.0f, 0.95f * t);
    }
    if (mMpVolSub) drawMpVolMeter(t);
}

void NanoMenu::drawMpVolMeter(float t) {
    MpLayout m = mpLayout(mWidth, mHeight);
    float ih = m.ih, cx = m.cx;
    // Stack below the panel grid so it never overlaps it.
    float titleBaseY = m.labBaseY;
    float vts = (ih * 0.46f) / 16.0f;
    const char* volTitle = trDyn("Volume Control");
    drawText(volTitle, cx - measureText(volTitle, vts) * 0.5f,
             ps3::baselineToTopY(titleBaseY, vts), vts, 1, 1, 1, t);
    int lvl = mMpVolLevel;
    char nm[48]; if (lvl == 0) snprintf(nm, sizeof(nm), "%s", trDyn("Normal")); else snprintf(nm, sizeof(nm), "%+d", lvl);
    float nts = (ih * 0.38f) / 16.0f, nameBaseY = titleBaseY + ih * 0.5f;
    drawText(nm, cx - measureText(nm, nts) * 0.5f, ps3::baselineToTopY(nameBaseY, nts), nts, 1, 1, 1, 0.85f * t);
    int segN = 9; float segW = ih * 0.42f, gap = ih * 0.14f, hh = ih * 0.5f;
    float my = nameBaseY + ih * 0.25f;
    float totalW = segN * segW + (segN - 1) * gap, x0 = cx - totalW * 0.5f;
    int filled = lvl + 5;
    // Touch: tap a segment for that level, or drag along the bar; a tap off it closes it.
    if (mMpActive && mMpCpOpen && mMpVolSub) {
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this]() {
            if (mMpActive && mMpVolSub) { mMpVolSub = false; mDisplayDirty = true; }
        });
        mTouch.scroll({x0 - segW, my - hh * 0.5f, totalW + segW * 2.0f, hh * 2.0f}, TouchZones::kAcross, segW + gap,
                      [this](int dir) {
            const int l = mMpVolLevel - dir;   // a drag to the right is louder
            if (!mMpActive || !mMpVolSub || l < -4 || l > 4) return false;
            mMpVolLevel = l;
            mMusicPlayer.setVolume((l + 4) / 8.0f);
            mDisplayDirty = true;
            return true;
        });
        for (int i = 0; i < segN; i++) {
            const float sx = x0 + i * (segW + gap) - (i == 0 ? segW : gap * 0.5f);
            const float sw = segW + gap + (i == 0 || i == segN - 1 ? segW - gap * 0.5f : 0.0f);
            mTouch.tap({sx, my - hh * 0.5f, sw, hh * 2.0f}, [this, i]() {
                if (!mMpActive || !mMpVolSub) return;
                mMpVolLevel = i - 4;
                mMusicPlayer.setVolume(i / 8.0f);
                mDisplayDirty = true;
            });
        }
    }
    for (int i = 0; i < segN; i++) {
        float x = x0 + i * (segW + gap);
        if (i < filled) drawQuad(x, my, segW, hh, 120/255.0f, 225/255.0f, 255/255.0f, 0.95f * t);
        else drawQuad(x, my, segW, hh, 1, 1, 1, 0.20f * t);
    }
    // "-" / "+" end glyphs flanking the bar
    float es = (ih * 0.38f) / 16.0f, ey = ps3::baselineToTopY(my + hh * 0.9f, es), em = ih * 0.2f;
    drawText("-", x0 - em - measureText("-", es), ey, es, 1, 1, 1, t);
    drawText("+", x0 + totalW + em, ey, es, 1, 1, 1, t);
}

// ---- control panel input ----
// Enlarge the control panel ~1.55x when it was summoned by a screen tap so the
// controller-sized glyphs become finger targets (controller keeps the original size).
static const float MP_TOUCH_PANEL_SCALE = 1.55f;
float NanoMenu::mpPanelUi() {
    float ui = mpUiScale(mWidth, mHeight);
    if (mMpCpTouch) ui *= MP_TOUCH_PANEL_SCALE;
    return ui;
}
void NanoMenu::openMpOpt(bool byTouch) {
    if (mMpCpOpen || mMpPlChooserActive || mMpDelConfirmActive) return;
    mMpCpTouch = byTouch;
    mMpCpOpen = true; mMpCpClosing = false; mMpVolSub = false;
    mMpCpSel = mpCpDefault(); mMpCpAnimStart = mEffectTime; mMpCpFocusStart = mEffectTime;
}
void NanoMenu::closeMpOpt() {
    if (!mMpCpOpen || mMpDelConfirmActive) return;
    if (mMpVolSub) { mMpVolSub = false; return; }
    mMpCpOpen = false; mMpCpClosing = true; mMpCpCloseStart = mEffectTime;
}
void NanoMenu::mpOptBack() {
    if (mMpVolSub) { mMpVolSub = false; return; }
    closeMpOpt();
}

void NanoMenu::mpOptMove(int dx, int dy) {
    if (!mMpCpOpen || mMpDelConfirmActive) return;
    if (mMpVolSub) {
        if (dx) { mMpVolLevel += (dx > 0 ? 1 : -1); if (mMpVolLevel < -4) mMpVolLevel = -4; if (mMpVolLevel > 4) mMpVolLevel = 4;
                  mMusicPlayer.setVolume((mMpVolLevel + 4) / 8.0f); }
        return;
    }
    const MpCp& cur = kMpCp[mMpCpSel]; int best = -1; float bestd = 1e9f;
    for (int i = 0; i < kMpCpCount; i++) {
        if (i == mMpCpSel) continue; const MpCp& b = kMpCp[i];
        float ddx = b.gx - cur.gx, ddy = b.gy - cur.gy;
        if (dx > 0 && ddx <= 0) continue; if (dx < 0 && ddx >= 0) continue;
        if (dy > 0 && ddy <= 0) continue; if (dy < 0 && ddy >= 0) continue;
        float along = dx != 0 ? fabsf(ddx) : fabsf(ddy);
        float perp = dx != 0 ? fabsf(ddy) : fabsf(ddx);
        float d = along + perp * 3.0f;
        if (d < bestd) { bestd = d; best = i; }
    }
    if (best >= 0) { mMpCpSelPrev = mMpCpSel; mMpCpFocusStart = mEffectTime; mMpCpSel = best; }
}
void NanoMenu::mpOptActivate() {
    if (!mMpCpOpen) return;
    if (mMpVolSub) { mMpVolSub = false; return; }   // X confirms + closes volume submenu
    mMpCpPressStart = mEffectTime; mMpCpPressSel = mMpCpSel;
    const char* a = kMpCp[mMpCpSel].act;
    if (!strcmp(a, "vol")) { mMpVolSub = true; }
    else if (!strcmp(a, "play")) { mpAudioCmd(MpAudioCmd::Play); }
    else if (!strcmp(a, "pause")) { mpAudioCmd(MpAudioCmd::Pause); }
    else if (!strcmp(a, "stop")) { mpAudioCmd(MpAudioCmd::Stop); }
    else if (!strcmp(a, "next")) { mMpTransientIcon = 2; mMpTransientUntil = mEffectTime + 0.9f; mpNext(); }
    else if (!strcmp(a, "prev")) { mMpTransientIcon = 1; mMpTransientUntil = mEffectTime + 0.9f; mpPrev(); }
    else if (!strcmp(a, "rew")) { if (mMpIsRadio) return;   // live stream: no seek
        mMpTransientIcon = 5; mMpTransientUntil = mEffectTime + 0.9f;
        double base = mMpSeekPending ? mMpSeekTarget : mMusicPlayer.position();
        double p = base - 10.0; if (p < 0.0) p = 0.0;
        mMpSeekTarget = p; mMpSeekPending = true; mMpSeekInputT = mEffectTime; }
    else if (!strcmp(a, "ff")) { if (mMpIsRadio) return;   // live stream: no seek
        mMpTransientIcon = 6; mMpTransientUntil = mEffectTime + 0.9f;
        double base = mMpSeekPending ? mMpSeekTarget : mMusicPlayer.position();
        double d = mMusicPlayer.duration(); double np = base + 10.0; if (d > 0.0 && np > d) np = d;
        mMpSeekTarget = np; mMpSeekPending = true; mMpSeekInputT = mEffectTime; }
    else if (!strcmp(a, "repeat")) { mMpRepeat = (mMpRepeat + 1) % 3; }
    else if (!strcmp(a, "shuffle")) { mMpShuffle = !mMpShuffle; mpRebuildOrder(); }
    else if (!strcmp(a, "vis")) { mpCycleVis(); }
    else if (!strcmp(a, "disp")) { mMpFullInfo = !mMpFullInfo; }
    else if (!strcmp(a, "del")) {
        if (mMpIsRadio) return;   // nothing to delete for a live station
        // Deleting keeps the player alive: open an in-player Delete/Cancel confirm that, on Delete,
        // unlinks the file, drops it from the queue and advances to the next track (mpDeleteFile),
        // instead of tearing the player down and dropping back to the XMB.
        mpDelConfirmOpen();
    }
    else if (!strcmp(a, "addpl")) {
        // Web mpOpenAddChooser: present an XMB-style chooser to add to an existing
        // playlist or create a new one (rather than jumping straight to the OSK).
        mpOpenAddChooser();
    }
}

// ---------------------------------------------------------------------------
// Add-to-Playlist chooser (player) - mirrors web mpOpenAddChooser (index.html
// 10865): a modal list of "New Playlist..." + the existing playlists, over the
// Now-Playing screen. Select 0 opens the name OSK + creates; select i adds to the
// existing playlist i-1.
// ---------------------------------------------------------------------------
void NanoMenu::mpOpenAddChooser(int trackIdx) {
    // trackIdx < 0 = the now-playing track (from the control panel); >=0 = a specific track picked
    // from a browse list (X on the item), so the user never has to open+play it first.
    int ti = trackIdx;
    if (ti < 0) ti = (mMpIdx >= 0 && mMpIdx < (int)mMpQueue.size()) ? mMpQueue[mMpIdx] : -1;
    if (ti < 0 || ti >= (int)mMusicTracks.size()) return;
    mMpPlChooserFile = mMusicTracks[ti].file;
    mMpPlChooserOpts.clear();
    mMpPlChooserOpts.push_back(trDyn("New Playlist..."));
    for (const auto& pl : mMusicPlaylists) mMpPlChooserOpts.push_back(pl.name);
    mMpPlChooserSel = mMusicPlaylists.empty() ? 0 : 1;   // default to the first existing (web)
    mMpPlChooserAnim = 0.0f;
    mMpPlChooserActive = true;
    if (trackIdx < 0) closeMpOpt();   // close the Now-Playing control panel behind the chooser (web pv.panel=false)
}

void NanoMenu::mpPlChooserMove(int dir) {
    int n = (int)mMpPlChooserOpts.size();
    if (n <= 0) return;
    mMpPlChooserSel = (mMpPlChooserSel + dir % n + n) % n;
}

void NanoMenu::mpPlChooserCancel() { mMpPlChooserActive = false; }

void NanoMenu::mpPlChooserSelect() {
    const int sel = mMpPlChooserSel;
    const std::string file = mMpPlChooserFile;
    mMpPlChooserActive = false;
    if (file.empty()) return;
    if (sel == 0) {
        openOskForPassword("Enter a name for the playlist",
            // The one of that name, which may have been there before.
            [this, file](const std::string& nm){ musicAddTrackToPlaylist(musicCreatePlaylist(nm), file); });
        mOskPasswordMode = false; mOskPlaintext = true;   // a playlist name is plain text, not masked
    } else {
        int pl = sel - 1;
        if (pl >= 0 && pl < (int)mMusicPlaylists.size()) {
            musicAddTrackToPlaylist(pl, file);
            mpShowMsg(trDyn("Added to playlist"), 800.0f, 0);
        }
    }
}

// Centered modal list over the Now-Playing screen: title + "New Playlist..." + the
// existing playlists, the highlighted one with a blue bar.
void NanoMenu::drawMpPlChooser() {
    float target = mMpPlChooserActive ? 1.0f : 0.0f;
    float dt = (mFrameDt > 0.0f && mFrameDt < 0.2f) ? mFrameDt : 0.016f;
    mMpPlChooserAnim += (target - mMpPlChooserAnim) * fminf(1.0f, dt * 12.0f);
    float a = mMpPlChooserAnim;
    if (a <= 0.004f) return;
    int n = (int)mMpPlChooserOpts.size();
    if (n <= 0) return;
    float ui = ((mWidth < mHeight ? mWidth : mHeight) <= 768) ? 1.5f : 1.0f;
    mTextOutlineMode = 1;
    // dim backdrop
    drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, 0.55f * a);
    float rowH   = SZ(0.052f * ui);
    float titleH = SZ(0.072f * ui);
    float padX   = DXD(0.018f);
    float panelW = DXD(0.44f);
    // As many rows as fit the screen, around the chosen one.
    const int rows = std::max(1, std::min(n, (int)((mHeight * 0.92f - titleH - SZ(0.026f)) / rowH)));
    const int first = nanophoto::firstRow(n, rows, mMpPlChooserSel);
    float panelH = titleH + (float)rows * rowH + SZ(0.026f);
    float px = DXP(0.5f) - panelW * 0.5f;
    float py = DYP(0.5f) - panelH * 0.5f;
    drawQuad(px, py, panelW, panelH, 0.10f, 0.12f, 0.16f, 0.92f * a);
    // Touch: a row is chosen as X chooses it; a tap outside the panel cancels, as O does.
    const bool touch = mRenderingPanel == 0 && mMpPlChooserActive;
    if (touch) {
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this]() {
            if (mMpPlChooserActive) { mpPlChooserCancel(); mDisplayDirty = true; }
        });
        mTouch.block({px, py, panelW, panelH});
        if (rows < n)
            mTouch.scroll({px, py, panelW, panelH}, TouchZones::kUpDown, rowH, [this](int dir) {
                const int s = mMpPlChooserSel + dir;
                if (!mMpPlChooserActive || s < 0 || s >= (int)mMpPlChooserOpts.size()) return false;
                mMpPlChooserSel = s;
                mDisplayDirty = true;
                return true;
            });
    }
    float ts = FSZ(24.0f * ui);
    drawText(trDyn("Add to Playlist"), px + padX, ps3::baselineToTopY(py + titleH * 0.62f, ts),
             ts, 1.0f, 1.0f, 1.0f, 0.95f * a);
    drawQuad(px + padX, py + titleH - SZ(0.004f), panelW - 2.0f * padX,
             fmaxf(1.0f, SZ(0.0015f)), 1.0f, 1.0f, 1.0f, 0.25f * a);
    float os = FSZ(19.0f * ui);
    float ry = py + titleH + SZ(0.006f);
    float ar, ag, ab; minimaAccent(ar, ag, ab);   // the highlight, in the menus' own red or the chosen Colour
    for (int i = first; i < first + rows; i++) {
        bool seld = (i == mMpPlChooserSel);
        if (touch)
            mTouch.tap({px, ry, panelW, rowH}, [this, i]() {
                if (!mMpPlChooserActive || i >= (int)mMpPlChooserOpts.size()) return;
                mMpPlChooserSel = i;
                mpPlChooserSelect();
                mDisplayDirty = true;
            });
        if (seld)
            drawQuad(px + SZ(0.006f), ry, panelW - SZ(0.012f), rowH,
                     ar, ag, ab, 0.90f * a);
        float c = seld ? 1.0f : 0.85f;
        std::string name = mMpPlChooserOpts[i];
        const float nameW = panelW - 2.0f * padX;
        if (measureText(name.c_str(), os) > nameW) {
            while (!name.empty() && measureText((name + "...").c_str(), os) > nameW) nanophoto::dropLastChar(&name);
            name += "...";
        }
        drawText(name.c_str(), px + padX,
                 ps3::baselineToTopY(ry + rowH * 0.64f, os), os,
                 c, c, c, (seld ? 1.0f : 0.80f) * a);
        ry += rowH;
    }
    mTextOutlineMode = 0;
}

// ---------------------------------------------------------------------------
// In-player Delete confirm - deleting a track keeps the Now-Playing screen up.
// ---------------------------------------------------------------------------
void NanoMenu::mpDelConfirmOpen() {
    if (mMpIsRadio || mMpQueue.empty()) return;
    if (mMpIdx < 0 || mMpIdx >= (int)mMpQueue.size()) return;
    int ti = mMpQueue[mMpIdx];
    mMpDelConfirmName = (ti >= 0 && ti < (int)mMusicTracks.size()) ? mMusicTracks[ti].title : std::string();
    mMpDelConfirmFile = mMpIdx < (int)mMpQueueFiles.size() ? mMpQueueFiles[mMpIdx] : std::string();
    mMpDelConfirmSel = 0;             // default to Cancel (this is destructive)
    mMpDelConfirmActive = true;
    mDisplayDirty = true;
}

void NanoMenu::mpDelConfirmMove(int dir) {
    if (!mMpDelConfirmActive) return;
    mMpDelConfirmSel = (mMpDelConfirmSel + dir) & 1;   // toggle Cancel(0) / Delete(1)
    mDisplayDirty = true;
}

void NanoMenu::mpDelConfirmCancel() { mMpDelConfirmActive = false; mDisplayDirty = true; }

void NanoMenu::mpDelConfirmSelect() {
    if (!mMpDelConfirmActive) return;
    bool doDelete = (mMpDelConfirmSel == 1);
    mMpDelConfirmActive = false;
    if (doDelete) mpDeleteFile(mMpDelConfirmFile);   // the one asked about: the queue may have gone on
    mDisplayDirty = true;
}

// Deletes a track's file, drops it from the live queue, the playlists AND the in-memory library
// (fixing up the remaining track indices), then goes on with the next track if it was playing - so the
// player stays alive. Deleting from the library in place avoids a rescan that would reindex
// mMusicTracks under the still-open player.
void NanoMenu::mpDeleteFile(const std::string& f) {
    if (mMpIsRadio || f.empty()) return;
    if (sdOnShare(f, mountedShareNames())) {   // on a worker; feRemoteDelTick goes on once it is gone
        if (!mMpShareDel.insert(f).second) return;   // being deleted already
        mpShowMsg(trDyn("Deleting..."), 1600.0f, 0);
        mediaRemove({f});
        return;
    }
    if (!musicRemoveFile(f)) {   // permanent delete from storage
        mpShowMsg(trDyn("Delete failed."), 1600.0f, 0);
        return;
    }
    mpDeletedFile(f);
}

// Of a file on a share this comes some time after the question: the player may be closed, or on another queue.
void NanoMenu::mpDeletedFile(const std::string& f) {
    const bool queued = !mMpQueue.empty();
    // drop from the live queue (keep mMpQueue / mMpQueueFiles parallel)
    const bool playing = mMpIdx >= 0 && mMpIdx < (int)mMpQueueFiles.size() && mMpQueueFiles[mMpIdx] == f;
    int before = 0;   // what is left of the queue before the current track
    for (int i = (int)mMpQueueFiles.size() - 1; i >= 0; i--) {
        if (mMpQueueFiles[i] == f) {
            mMpQueueFiles.erase(mMpQueueFiles.begin() + i);
            if (i < (int)mMpQueue.size()) mMpQueue.erase(mMpQueue.begin() + i);
        } else if (i < mMpIdx) {
            before++;
        }
    }
    // drop from the playlists, and from the in-memory library, so no rescan is needed. An .m3u keeps its
    // entry: a scan passes over a file that is missing, and shows it again when the song is copied back.
    for (auto& p : mMusicPlaylists) p.files.erase(std::remove(p.files.begin(), p.files.end(), f), p.files.end());
    int ti = -1;
    for (int i = 0; i < (int)mMusicTracks.size() && ti < 0; i++) if (mMusicTracks[i].file == f) ti = i;
    if (ti >= 0) {
        mMusicTracks.erase(mMusicTracks.begin() + ti);
        for (auto& q : mMpQueue) if (q > ti) --q;
        mediaRowsFollow(PS3_MUSIC_TRACK);   // the lists behind the player name tracks by index too
        mpFreeArt();                 // the cover is kept by index
        mMusicCatsStale = true;      // rebuild the Music column (behind the player) on the next settle
    }
    if (mMpPlChooserActive && mMpPlChooserFile == f) mpPlChooserCancel();
    // A scan under way, or whose result waits, had the song in its folder (mediaFileGone): once more.
    if (mMusicScanRunning || mMusicScanReady) mMusicScanPending = true;
    saveMusicConfig();               // persist the updated library (drops it from nano_music.json)
    int n = (int)mMpQueue.size();
    if (!queued) { mpShowMsg(trDyn("Track deleted"), 900.0f, 0); return; }   // closed, or on a radio station
    if (n == 0) { closeMusicPlayer(); return; }   // nothing left -> leave the player
    // the next track shifted into its place; wrap to the first if we deleted the last
    mMpIdx = before < n ? before : 0;
    mpRebuildOrder();
    if (playing) mpPlayCurrent();
    mMpMsg.clear(); mMpMsgStart = -1.0f; mMpMsgThen = 0;   // no leftover Deleting.../Delete-completed chain
    mpShowMsg(trDyn("Track deleted"), 900.0f, 0);
}

// Centered Delete / Cancel confirm over the Now-Playing screen (vertical, like the playlist chooser).
void NanoMenu::drawMpDelConfirm() {
    float target = mMpDelConfirmActive ? 1.0f : 0.0f;
    float dt = (mFrameDt > 0.0f && mFrameDt < 0.2f) ? mFrameDt : 0.016f;
    mMpDelConfirmAnim += (target - mMpDelConfirmAnim) * fminf(1.0f, dt * 12.0f);
    float a = mMpDelConfirmAnim;
    if (a <= 0.004f) return;
    float ui = ((mWidth < mHeight ? mWidth : mHeight) <= 768) ? 1.5f : 1.0f;
    mTextOutlineMode = 1;
    drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, 0.55f * a);   // dim backdrop
    const char* opts[2] = { "Cancel", "Delete" };
    float rowH   = SZ(0.052f * ui);
    float titleH = SZ(0.072f * ui);
    float msgH   = SZ(0.050f * ui);
    float padX   = DXD(0.018f);
    float panelW = DXD(0.50f);
    float panelH = titleH + msgH + 2.0f * rowH + SZ(0.026f);
    float px = DXP(0.5f) - panelW * 0.5f;
    float py = DYP(0.5f) - panelH * 0.5f;
    drawQuad(px, py, panelW, panelH, 0.10f, 0.12f, 0.16f, 0.92f * a);
    // Touch: Cancel / Delete are chosen as X chooses them; a tap outside the panel cancels.
    const bool touch = mMpActive && mMpDelConfirmActive;
    if (touch) {
        mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight}, [this]() {
            if (mMpDelConfirmActive) mpDelConfirmCancel();
        });
        mTouch.block({px, py, panelW, panelH});
    }
    float ts = FSZ(24.0f * ui);
    drawText(trDyn("Delete track?"), px + padX, ps3::baselineToTopY(py + titleH * 0.62f, ts),
             ts, 1.0f, 1.0f, 1.0f, 0.95f * a);
    drawQuad(px + padX, py + titleH - SZ(0.004f), panelW - 2.0f * padX,
             fmaxf(1.0f, SZ(0.0015f)), 1.0f, 1.0f, 1.0f, 0.25f * a);
    // track name (clipped to the panel width)
    float ms = FSZ(17.0f * ui);
    std::string nm = mMpDelConfirmName.empty() ? std::string(trDyn("This track")) : mMpDelConfirmName;
    scissorLogicalRect(px + padX, py + titleH, panelW - 2.0f * padX, msgH);
    drawText(nm.c_str(), px + padX, ps3::baselineToTopY(py + titleH + msgH * 0.58f, ms),
             ms, 1.0f, 1.0f, 1.0f, 0.70f * a);
    glDisable(GL_SCISSOR_TEST);
    float os = FSZ(19.0f * ui);
    float ry = py + titleH + msgH;
    for (int i = 0; i < 2; i++) {
        bool seld = (i == mMpDelConfirmSel);
        // Delete is always on the red, Cancel on the menus' accent.
        float ar = menuaccent::kOriginal.r, ag = menuaccent::kOriginal.g, ab = menuaccent::kOriginal.b;
        if (i != 1) minimaAccent(ar, ag, ab);
        if (touch)
            mTouch.tap({px, ry, panelW, rowH}, [this, i]() {
                if (!mMpDelConfirmActive) return;
                mMpDelConfirmSel = i;
                mpDelConfirmSelect();
            });
        if (seld) drawQuad(px + SZ(0.006f), ry, panelW - SZ(0.012f), rowH, ar, ag, ab, 0.90f * a);
        float c = seld ? 1.0f : 0.85f;
        drawText(trDyn(opts[i]), px + padX, ps3::baselineToTopY(ry + rowH * 0.64f, os), os,
                 c, c, c, (seld ? 1.0f : 0.80f) * a);
        ry += rowH;
    }
    mTextOutlineMode = 0;
}

} // namespace android
