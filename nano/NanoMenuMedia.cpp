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

// NanoMenuMedia - Bluetooth AVRCP media-control bridge endpoints (nano side).
//
// nano is a native launcher with no Java MediaSession, so a companion in
// system_server (NanoMediaBridge) owns an AVRCP-eligible MediaSession and talks
// to nano through system properties:
//   - the bridge writes a one-shot transport command to sys.gammaos.nano.media
//     on a headphone/car button press; nanoMediaDispatch() runs it on the active
//     player (mediaKeysTick() takes it and clears the property);
//   - nano publishes its now-playing state (and metadata) via nanoPublishMediaState()
//     so the bridge keeps the session active + carries the right PlaybackState (which
//     is what makes AVRCP route to it) and shows the track on the headphone/car.

#define LOG_TAG "GammaOSNano"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <log/log.h>
#include <utils/SystemClock.h>   // uptimeMillis

// Exported by libc but declared only in the internal <sys/_system_properties.h>.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);

#include "NanoMenu.h"
#include "NanoAtomicFile.h"
#include "NanoAudio.h"
#include "NanoMediaKeys.h"
#include "NanoVideo.h"

namespace android {

namespace {
// Write a property only when its value actually changed, so an idle/steady player
// performs zero property writes per frame (the project's lazy-cost requirement).
inline void setPropIfChanged(std::string& cache, const char* name, const char* value) {
    if (cache != value) {
        cache = value;
        property_set(name, value);
    }
}
}  // namespace

// The remote's side of one pass: takes the button it left, runs it, and publishes the player's state.
// Called by pollInput and by the loops that stand still before it while music can play: the sleep loop
// (enterDrmSleep) and those parked behind an app. A press nobody took stayed in the property and was
// carried out at the next pollInput, minutes later. `run` false only drops it. One serial compare when
// idle, no GL. True: a button came; whether that is the player's activity is the caller's business.
bool NanoMenu::mediaKeysTick(bool run) {
    static const prop_info* sPi = nullptr;
    static uint32_t sSerial = 0;
    if (!sPi) sPi = __system_property_find("sys.gammaos.nano.media");
    std::string cmd;
    if (sPi) {
        cmd = mediakeys::takeCommand(sSerial,
            [] { return __system_property_serial(sPi); },
            [] {
                char buf[PROPERTY_VALUE_MAX];
                property_get("sys.gammaos.nano.media", buf, "");
                return std::string(buf);
            },
            [] { property_set("sys.gammaos.nano.media", ""); });
    }
    // As musicTick, which does not run behind an app: left set after a Next, it kept a Play from opening
    // the stopped station again.
    if (mMpOpening && mpOpenDone()) mMpOpening = false;
    if (run && !cmd.empty()) nanoMediaDispatch(cmd.c_str());
    nanoPublishMediaState();
    return !cmd.empty();
}

// Whether the music keeps the device up where the framework put the screen off (threadLoop: the resident
// overlay, and a home without a sleep loop of its own), as enterDrmSleep does: while something plays,
// and after it as long as SleepHold says, so that the remote's Play still works after its Pause. Takes
// and releases the nano_music kernel wakelock (CAP_BLOCK_SUSPEND); asked on every pass, screen on too.
bool NanoMenu::musicKeepsAwake(bool screenOff) {
    static bool sHeld = false;
    static mediakeys::SleepHold sHold;
    // Between two tracks (mMpAdvancing) nothing plays for a moment; paused at the queue's end is no such gap.
    const bool playing = mMusicPlayer.isPlaying() || (mMpAdvancing && !mMusicPlayer.isPaused());
    if (mMediaKeyMs > 0) sHold.button(mMediaKeyMs);
    const bool keep = screenOff && (sHeld ? !sHold.over(android::uptimeMillis(), playing) : playing);
    if (keep == sHeld) return keep;
    sHeld = keep;
    sHold = mediakeys::SleepHold();   // its quiet time starts anew
    int wl = open(keep ? "/sys/power/wake_lock" : "/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
    if (wl >= 0) { ssize_t n = write(wl, "nano_music", 10); (void)n; close(wl); }
    return keep;
}

// One transport command on the film or channel that is up: the remote's, and START's "playpause".
void NanoMenu::vidMediaButton(const char* cmd) {
    const mediakeys::Film film = mVidOpenInProgress.load(std::memory_order_relaxed) ? mediakeys::Film::Opening
                               : mVidResumeAsk ? mediakeys::Film::Asking : mediakeys::Film::Open;
    switch (mediakeys::filmButton(film, mVidPlaying, cmd)) {
    case mediakeys::FilmAct::None:   break;
    case mediakeys::FilmAct::Toggle: vidTogglePlay(); break;
    case mediakeys::FilmAct::Answer: vidResumeConfirm(); break;
    case mediakeys::FilmAct::Stop:   vidStop(); break;
    case mediakeys::FilmAct::Next:   vidStepTitle(+1); break;
    case mediakeys::FilmAct::Prev:   vidStepTitle(-1); break;
    }
}

// Run one AVRCP transport command on whichever player is the foreground transport.
// Video takes priority over music; music is driven even when minimized (the
// Now-Playing screen is closed but the queue is still loaded / playing). Radio and
// IPTV next/prev step the station/channel (no per-track scrub), which nano's
// mpStep/vidStepTitle already handle.
void NanoMenu::nanoMediaDispatch(const char* cmd) {
    if (!cmd || !cmd[0]) return;

    // ---- Video player (incl. IPTV streams) has priority when it is up ----
    if (mVidActive && mVideoTest) {
        vidMediaButton(cmd);
        return;
    }

    // ---- Music / radio: active OR minimized-but-loaded ----
    if (mpLoaded()) {
        if      (!strcmp(cmd, "play"))      { mpAudioCmd(MpAudioCmd::Play); }
        else if (!strcmp(cmd, "pause"))     { mpAudioCmd(MpAudioCmd::Pause); }
        else if (!strcmp(cmd, "playpause")) {
            if (mMusicPlayer.isPlaying()) mpAudioCmd(MpAudioCmd::Pause);
            else                          mpAudioCmd(MpAudioCmd::Play);
        }
        else if (!strcmp(cmd, "stop"))      { mpAudioCmd(MpAudioCmd::Stop); }
        else if (!strcmp(cmd, "next"))      { mpNext(); }
        else if (!strcmp(cmd, "prev"))      { mpPrev(); }
        return;
    }
    // Nothing playing: ignore (the bridge keeps its session inactive anyway).
}

// Write the current track's metadata to a small JSON the bridge reads when the
// generation prop bumps (title/artist/album routinely exceed PROPERTY_VALUE_MAX,
// so they cannot ride in a property). Atomic temp+rename, world-readable, same
// pattern as nano_music.json.
void NanoMenu::writeMediaMetaJson(const std::string& title, const std::string& artist,
                                  const std::string& album, const char* kind, double dur) {
    const std::string text = mediakeys::metaJson(title, artist, album, kind, dur);

    const char* path = "/data/system/nano_media_meta.json";
    if (!mediakeys::replaceMeta([&] { return atomicfile::writeFile(path, text); }, [&] { unlink(path); })) {
        ALOGW("NanoMenu: cannot write %s (errno %d)", path, errno);
        return;
    }
    (void)chown(path, 0, 0);
    (void)chmod(path, 0644);
}

// Detached writer thread for the metadata JSON. The render thread must never block
// on the file write (open/write/fsync/rename on /data): under heavy I/O (a video or
// stream playing) plus memory pressure that rename stalled ~8s and tripped the render
// watchdog, aborting nano. Here, off the render thread, the blocking write is safe.
// Writes the file FIRST then bumps the generation prop, so the bridge (which reads the
// file when the prop changes) never sees the last track's; none when it cannot be written.
void NanoMenu::mediaMetaWriter() {
    for (;;) {
        MediaMetaReq req;
        {
            std::unique_lock<std::mutex> lk(mMediaWriteMutex);
            mMediaWriteCv.wait(lk, [this] { return mWorkerExit.quitting() || mMediaWriteHasPending; });
            if (mWorkerExit.quitting()) return;
            req = mMediaWritePending;
            mMediaWriteHasPending = false;
        }
        writeMediaMetaJson(req.title, req.artist, req.album, req.kind.c_str(), req.dur);
        char buf[24];
        snprintf(buf, sizeof buf, "%u", req.gen);
        property_set("sys.gammaos.nano.media.meta", buf);
    }
}

// Hand a metadata snapshot to the writer thread (lazy-started). Coalesces to a single
// pending slot - only the most recent track/title matters - and never blocks the caller.
void NanoMenu::queueMediaMetaWrite(const std::string& title, const std::string& artist,
                                   const std::string& album, const char* kind, double dur, unsigned gen) {
    if (!mMediaWriteStarted) {
        mMediaWriteStarted = true;
        std::thread([this, running = mWorkerExit.enter()] { mediaMetaWriter(); }).detach();
    }
    {
        std::lock_guard<std::mutex> lk(mMediaWriteMutex);
        mMediaWritePending = MediaMetaReq{title, artist, album, kind, dur, gen};
        mMediaWriteHasPending = true;
    }
    mMediaWriteCv.notify_one();
}

// Publish the now-playing state for NanoMediaBridge. Called once per frame from
// mediaKeysTick(); change-gated so a steady or idle player writes nothing.
void NanoMenu::nanoPublishMediaState() {
    const char* state = "stopped";
    const char* kind  = "none";
    double pos = 0.0, dur = 0.0;
    std::string title, artist, album;
    bool trackKnown = true;   // false: a song is opening; its length and title come together after that

    if (mVidActive && mVideoTest) {
        state = mVidStopped ? "stopped" : (mVidPlaying ? "playing" : "paused");
        kind  = mVidIsStream ? "stream" : "video";
        pos = mVideoTest->position();
        dur = vidDuration();
        if (mVidIsStream) {
            if (mVidIdx >= 0 && mVidIdx < (int)mVidStreamList.size())
                title = mVidStreamList[mVidIdx].name;
        } else {
            int vi = (mVidIdx >= 0 && mVidIdx < (int)mVidList.size()) ? mVidList[mVidIdx] : -1;
            if (vi >= 0 && vi < (int)mVideos.size()) title = mVideos[vi].name;
        }
    } else {
        if (mpLoaded()) {
            state = mMusicPlayer.isPlaying() ? "playing"
                  : (mMusicPlayer.isStopped() ? "stopped" : "paused");
            kind  = mMpIsRadio ? "radio" : "music";
            pos = mMusicPlayer.position();
            // As Now Playing shows it: a station by its name, a song without tags by its file's.
            mediakeys::Track t;
            if (mMpIsRadio) {
                if (mMpIdx >= 0 && mMpIdx < (int)mMpRadioQueue.size())
                    t = mediakeys::stationTrack(mMpRadioQueue[mMpIdx].name, mMpRadioQueue[mMpIdx].group);
            } else {
                const bool opened = mpOpened();   // before meta(), which the audio worker fills first
                NanoAudioPlayer::Meta m = mMusicPlayer.meta();
                t.title = std::move(m.title); t.artist = std::move(m.artist); t.album = std::move(m.album);
                t.dur = m.durationSec;
                static const std::string kNone;
                const bool inQueue = mMpIdx >= 0 && mMpIdx < (int)mMpQueueFiles.size();
                const int ti = mMpIdx >= 0 && mMpIdx < (int)mMpQueue.size() ? mMpQueue[mMpIdx] : -1;
                trackKnown = mediakeys::songTrack(t, opened, mMusicPlayer.openFailed(),
                        ti >= 0 && ti < (int)mMusicTracks.size() ? mMusicTracks[ti].title : kNone,
                        inQueue ? mMpQueueFiles[mMpIdx] : kNone);
            }
            title = std::move(t.title); artist = std::move(t.artist); album = std::move(t.album);
            dur = t.dur;
        }
    }

    setPropIfChanged(mMediaLastState, "sys.gammaos.nano.media.state", state);
    setPropIfChanged(mMediaLastKind,  "sys.gammaos.nano.media.kind",  kind);
    // GammaOS Nano: pin the display on while the in-process video / stream player is
    // actively playing. The player has no framework window and gets no input during a
    // clip, so without this the home would idle off mid-video (PowerManagerService
    // .isNanoDisplayForcedOn reads this flag, GammaosNanoScreenPin). Music is audio-only and is deliberately
    // allowed to keep playing with the screen off, so it does NOT set the flag.
    bool videoPlaying = mVidActive && mVideoTest && mVidPlaying && !mVidStopped;
    setPropIfChanged(mMediaLastPlaying, "sys.gammaos.nano.media_playing",
                     videoPlaying ? "1" : "0");
    char buf[24];
    snprintf(buf, sizeof buf, "%d", (int)(pos + 0.5));
    setPropIfChanged(mMediaLastPos, "sys.gammaos.nano.media.pos", buf);
    if (!trackKnown) return;
    snprintf(buf, sizeof buf, "%d", (int)(dur + 0.5));
    setPropIfChanged(mMediaLastDur, "sys.gammaos.nano.media.dur", buf);

    // Metadata file + generation bump only on a track/title change. The file write is
    // handed to the writer thread - it must NEVER run on the render thread, where a
    // stalled rename under I/O+memory pressure tripped the render watchdog (SIGABRT).
    std::string sig = title + "\x1f" + artist + "\x1f" + album + "\x1f" + kind;
    if (sig != mMediaMetaSig) {
        mMediaMetaSig = sig;
        queueMediaMetaWrite(title, artist, album, kind, dur, (unsigned)(++mMediaMetaGen));
    }
}

} // namespace android
