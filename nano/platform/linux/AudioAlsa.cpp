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

// The Linux platform's Audio sink (docs/linux/IMPLEMENTATION.md B.6, G7-audio): ALSA's "default"
// PCM through alsa-lib, blocking, S16 interleaved, one PCM per stream; PullAudio (AudioPull.cpp)
// runs the stream's thread. "default" has to mix, as Nano keeps the music and the UI sounds open at
// once and the game opens it beside them: the image's /etc/alsa/conf.d makes it plug over a dmix on
// the card the session chose (10-thimsy-default.conf, 20-route.conf). alsa-lib resamples when the
// device can't take the rate, so the stream reports the rate asked for. Needs alsa-lib's headers
// (nano::alsa, C.2): not built by platform.mk's tests.
//
// Following the card (AUDIO-ROUTE, docs/linux/DECISIONS.md CU-AUDIO-ROUTE). thimsy-session publishes
// the card it chose as sys.thimsy.audio.card on every change (External Display > Audio Output, the
// dock, an HDMI plug) and says in THIMSY_AUDIO_ROUTE how the image follows it:
//   - "live": "default" ends in the routing PCM (libthimsy-audioroute), which moves an open stream
//     to the new card itself. Nothing to do here: the streams stay open.
//   - "launch" (the fallback, persist.thimsy.audio.route): "default" stays on the card it opened. So
//     each stream opens "default:CARD=<the key's card>", and once the key names another card its
//     next write reports the device gone: PullStream calls OnDisconnect, and the player opens the
//     stream again on the new card (NanoAudio.cpp's route-change recovery, as for a headphone on
//     Android).
//   - unset (a session without the AudioCard module): "default" as before, no following.
// The key is read only when it changes (a property observer); a write costs one atomic load.

#define LOG_TAG "GammaOSNano"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <alsa/asoundlib.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include <cutils/properties.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "AudioPull.h"

namespace nanolinux {

namespace {

constexpr const char* kDevice = "default";
// The session's chosen card and how the image follows it (thimsy-session's core/audio_route.rs names
// the same key and variable; passed as data, I5).
constexpr const char* kCardKey = "sys.thimsy.audio.card";
constexpr const char* kRouteEnv = "THIMSY_AUDIO_ROUTE";
// Latency asked of alsa-lib (snd_pcm_set_params): the UI sounds want short, music steady.
constexpr unsigned kLowLatencyUs = 20000;
constexpr unsigned kLatencyUs = 100000;

// A card 20-route.conf serves ("0" to "7", surrounding blanks ignored), else "".
std::string routableCard(std::string_view v) {
    while (!v.empty() && static_cast<unsigned char>(v.front()) <= ' ') v.remove_prefix(1);
    while (!v.empty() && static_cast<unsigned char>(v.back()) <= ' ') v.remove_suffix(1);
    if (v.size() != 1 || v[0] < '0' || v[0] > '7') return {};
    return std::string(v);
}

// The card as Nano follows it in "launch" mode, shared by every stream.
struct CardFollow {
    bool launch = false;                  // set once, by makeAudio, before any stream opens
    std::mutex mu;
    std::string card;                     // the key's card, or "" (then plain "default"); under mu
    std::atomic<unsigned> generation{0};  // bumped, under mu, at each change of card
};

CardFollow& follow() {
    static CardFollow* f = new CardFollow();  // never destroyed: a stream's thread may outlive exit()
    return *f;
}

void startFollowing() {
    CardFollow& f = follow();
    const char* mode = getenv(kRouteEnv);
    f.launch = mode != nullptr && strcmp(mode, "launch") == 0;
    if (!f.launch) return;
    // The observer first, then the current value: a write between the two is then seen by one of
    // them (both apply it the same way), never lost.
    nanocompat::addPropertyObserver(kCardKey, [](std::string_view, std::string_view v) {
        CardFollow& ff = follow();
        const std::string card = routableCard(v);
        std::lock_guard<std::mutex> lk(ff.mu);
        if (card == ff.card) return;
        ff.card = card;
        ff.generation.fetch_add(1, std::memory_order_release);
    });
    char value[PROPERTY_VALUE_MAX];
    property_get(kCardKey, value, "");
    {
        const std::string card = routableCard(value);
        std::lock_guard<std::mutex> lk(f.mu);
        if (card != f.card) {
            f.card = card;
            f.generation.fetch_add(1, std::memory_order_release);
        }
    }
    ALOGI("ALSA: following %s at each stream's open (%s=launch)", kCardKey, kRouteEnv);
}

class AlsaSink : public PcmSink {
 public:
    ~AlsaSink() override {
        if (mPcm) snd_pcm_close(mPcm);
    }

    // 0, or a negative errno from alsa-lib.
    int open(const nanoplat::AudioFormat& format) {
        CardFollow& f = follow();
        std::string card;
        if (f.launch) {
            std::lock_guard<std::mutex> lk(f.mu);
            card = f.card;
            mGeneration = f.generation.load(std::memory_order_relaxed);
            mFollow = true;
        }
        int err = -ENOENT;
        if (!card.empty()) {
            mDevice = std::string(kDevice) + ":CARD=" + card;
            err = snd_pcm_open(&mPcm, mDevice.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
            if (err < 0) {
                // An image whose "default" takes no CARD argument (no 20-route.conf): plain "default".
                ALOGW("ALSA %s: %s; using %s", mDevice.c_str(), snd_strerror(err), kDevice);
                mPcm = nullptr;
            }
        }
        if (!mPcm) {
            mDevice = kDevice;
            err = snd_pcm_open(&mPcm, kDevice, SND_PCM_STREAM_PLAYBACK, 0);
            if (err < 0) {
                mPcm = nullptr;
                return err;
            }
        }
        err = snd_pcm_set_params(mPcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED,
                                 (unsigned)format.channels, (unsigned)format.rate, 1 /* soft resample */,
                                 format.lowLatency ? kLowLatencyUs : kLatencyUs);
        if (err < 0) return err;
        snd_pcm_uframes_t buffer = 0, period = 0;
        if (snd_pcm_get_params(mPcm, &buffer, &period) == 0 && period > 0) mPeriod = (int)period;
        mChannels = format.channels;
        return 0;
    }

    int periodFrames() const override { return mPeriod; }

    bool write(const int16_t* frames, int count) override {
        if (mFollow && follow().generation.load(std::memory_order_acquire) != mGeneration) {
            // The session chose another card: this stream ends, and the player opens it again there.
            ALOGI("ALSA %s: the sound card changed (%s); reopening", mDevice.c_str(), kCardKey);
            return false;
        }
        while (count > 0) {
            snd_pcm_sframes_t n = snd_pcm_writei(mPcm, frames, (snd_pcm_uframes_t)count);
            if (n < 0) {
                // An underrun (-EPIPE), a suspend (-ESTRPIPE) or a signal (-EINTR) is recovered; what
                // snd_pcm_recover hands back (-ENODEV, -EBADFD, -EIO) means the device is gone.
                if (snd_pcm_recover(mPcm, (int)n, 1 /* silent */) < 0) {
                    ALOGW("ALSA %s: write: %s", mDevice.c_str(), snd_strerror((int)n));
                    return false;
                }
                continue;
            }
            frames += (size_t)n * (size_t)mChannels;
            count -= (int)n;
        }
        return true;
    }

    void stop() override {
        snd_pcm_drop(mPcm);
        snd_pcm_prepare(mPcm);
    }

 private:
    snd_pcm_t* mPcm = nullptr;
    std::string mDevice = kDevice;
    int mPeriod = 1024;
    int mChannels = 2;
    bool mFollow = false;      // "launch" mode: reopen when the card changes
    unsigned mGeneration = 0;  // follow().generation when this stream opened
};

}  // namespace

std::unique_ptr<nanoplat::Audio> makeAudio() {
    static std::once_flag once;
    std::call_once(once, startFollowing);
    return std::unique_ptr<nanoplat::Audio>(new PullAudio(
        [](const nanoplat::AudioFormat& format, int* error) -> std::unique_ptr<PcmSink> {
            std::unique_ptr<AlsaSink> sink(new AlsaSink);
            const int err = sink->open(format);
            if (err < 0) {
                ALOGW("%s: ALSA %s: %s", format.name ? format.name : "", kDevice, snd_strerror(err));
                if (error) *error = err;
                return nullptr;
            }
            return std::unique_ptr<PcmSink>(sink.release());
        }));
}

}  // namespace nanolinux
