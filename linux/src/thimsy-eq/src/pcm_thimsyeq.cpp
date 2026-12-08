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

/*
 * pcm.thimsyeq: GammaEQ, the speaker EQ, as an alsa-lib extplug (FEATURE-GAPS S-15; DECISIONS.md
 * CU-EQ). /etc/alsa/conf.d/30-eq.conf puts it at AUDIO-ROUTE's thimsy_pre, between "default"'s plug
 * and the card (plug -> thimsy_pre -> thimsy_out -> the card's dmix), for programs the session
 * starts with THIMSY_AUDIO_EQ=plugin.
 *
 *   pcm.NAME {
 *       type thimsyeq
 *       slave.pcm PCM       # where the frames go (30-eq.conf: "thimsy_out:CARD=$CARD")
 *       card CARD           # the card the stream opens on: an index or a card id (default 0)
 *       builtin_card N      # the built-in card (default: device.json's audio.card_index, else 0)
 *   }
 *
 * S16, two channels, any rate, on both sides: no conversion here ("default"'s plug converts, and
 * every Thimsy dmix is S16 stereo at 48 kHz). Each period the transfer callback:
 *   - reads EqWatch's generation (one atomic load); when it moved, takes the new snapshot (a
 *     try-lock, never a wait) and works out the gate (EqGate.h) and, when on, loads the chain;
 *   - with the EQ off (the default: persist.sys.gammaeq.enable unset), a stage-less chain, or not
 *     a playback stream: copies the frames (thimsy_pre's `empty` made no copy; this is the
 *     plugin's only cost while off);
 *   - else runs the chain (EqChain.h, nano/GammaEqDsp.h's stages) over them, 256 frames at a time.
 * No key or file is read on the audio thread, and nothing runs per video frame.
 *
 * Apache-2.0 (it compiles Nano's GammaEqDsp.h), linking libthimsy (MIT) and alsa-lib (LGPL-2.1):
 * a separate program from the MIT daemons, so they take no Apache code (I5).
 */

#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <mutex>
#include <new>
#include <string>

#include "EqChain.h"
#include "EqGate.h"
#include "EqProps.h"
#include "EqWatch.h"
#include "thimsy/json.h"

namespace {

using thimsyeq::EqChain;
using thimsyeq::EqWatch;
using thimsyeq::Snapshot;

constexpr const char kDeviceJson[] = "/usr/share/thimsy/device.json";

// device.json's audio.card_index (THIMSY_DEVICE_JSON names another file: tests), read once per
// process; 0 without one.
int builtinCardFromDevice() {
    static std::once_flag once;
    static int card = 0;
    std::call_once(once, [] {
        const char* env = getenv("THIMSY_DEVICE_JSON");
        const char* path = env && *env ? env : kDeviceJson;
        FILE* f = fopen(path, "re");
        if (f == nullptr) return;
        std::string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        fclose(f);
        thimsy::json::Value v;
        if (!thimsy::json::parse(text, &v)) return;
        const int64_t idx = v["audio"]["card_index"].asInt(0);
        if (idx >= 0 && idx < 32) card = static_cast<int>(idx);
    });
    return card;
}

struct EqPcm {
    snd_pcm_extplug_t ext;
    std::shared_ptr<EqWatch> watch;
    EqChain chain;
    uint32_t gen = 0;
    bool on = false;          // the gate is on and the chain has something to do
    bool playback = true;
    bool live = false;        // THIMSY_AUDIO_ROUTE=live: the stream follows the session's card
    int openCard = 0;
    int builtinCard = 0;
    unsigned rate = 48000;
    int16_t buf[2 * EqChain::kChunkFrames];

    // Works out the gate from snap and, when on, loads the chain.
    void apply(const Snapshot& snap) {
        const bool gate = playback && thimsyeq::eqOn(thimsyeq::gateFacts(snap, live, openCard, builtinCard));
        if (gate) {
            chain.load(snap, rate);
            on = chain.active();
        } else {
            on = false;
        }
    }

    // Once per period: a new snapshot only when the generation moved, and only if it can be had
    // without waiting.
    void refresh() {
        const uint32_t g = watch->generation();
        if (g == gen) return;
        std::shared_ptr<const Snapshot> snap;
        uint32_t got = 0;
        if (!watch->tryLatest(&snap, &got) || !snap) return;
        apply(*snap);
        gen = got;
    }
};

// The address of channel area `a`'s sample at frame `frame` (alsa-lib's snd_pcm_channel_area_addr).
inline int16_t* sampleAt(const snd_pcm_channel_area_t& a, snd_pcm_uframes_t frame) {
    const size_t bits = a.first + frame * a.step;
    return reinterpret_cast<int16_t*>(static_cast<char*>(a.addr) + bits / 8);
}

snd_pcm_sframes_t eqTransfer(snd_pcm_extplug_t* ext, const snd_pcm_channel_area_t* dst, snd_pcm_uframes_t dstOffset,
                             const snd_pcm_channel_area_t* src, snd_pcm_uframes_t srcOffset,
                             snd_pcm_uframes_t size) {
    EqPcm* p = static_cast<EqPcm*>(ext->private_data);
    try {
        p->refresh();
    } catch (...) {
        // An allocation failed while loading: the stream plays on as it was.
    }
    if (!p->on || ext->channels != 2 || ext->format != SND_PCM_FORMAT_S16) {
        snd_pcm_areas_copy(dst, dstOffset, src, srcOffset, ext->channels, size, ext->format);
        return static_cast<snd_pcm_sframes_t>(size);
    }
    snd_pcm_uframes_t done = 0;
    while (done < size) {
        const snd_pcm_uframes_t left = size - done;
        const snd_pcm_uframes_t n = left < EqChain::kChunkFrames ? left : EqChain::kChunkFrames;
        for (snd_pcm_uframes_t i = 0; i < n; i++) {
            p->buf[2 * i] = *sampleAt(src[0], srcOffset + done + i);
            p->buf[2 * i + 1] = *sampleAt(src[1], srcOffset + done + i);
        }
        p->chain.process(p->buf, n);
        for (snd_pcm_uframes_t i = 0; i < n; i++) {
            *sampleAt(dst[0], dstOffset + done + i) = p->buf[2 * i];
            *sampleAt(dst[1], dstOffset + done + i) = p->buf[2 * i + 1];
        }
        done += n;
    }
    return static_cast<snd_pcm_sframes_t>(size);
}

// The rate is known now: load again for it, waiting for the lock (not the audio thread).
int eqHwParams(snd_pcm_extplug_t* ext, snd_pcm_hw_params_t* /*params*/) {
    EqPcm* p = static_cast<EqPcm*>(ext->private_data);
    try {
        p->rate = ext->rate > 0 ? ext->rate : 48000;
        uint32_t gen = 0;
        std::shared_ptr<const Snapshot> snap = p->watch->latest(&gen);
        if (snap) {
            p->apply(*snap);
            p->gen = gen;
        }
    } catch (...) {
        return -ENOMEM;
    }
    return 0;
}

int eqClose(snd_pcm_extplug_t* ext) {
    delete static_cast<EqPcm*>(ext->private_data);
    return 0;
}

snd_pcm_extplug_callback_t makeCallbacks() {
    snd_pcm_extplug_callback_t c;
    memset(&c, 0, sizeof(c));
    c.transfer = eqTransfer;
    c.close = eqClose;
    c.hw_params = eqHwParams;
    return c;
}

const snd_pcm_extplug_callback_t kCallbacks = makeCallbacks();

// A card given as an integer or a string ("1", or a card id such as "rk817ext").
int confCard(snd_config_t* n, int* out) {
    long v = 0;
    if (snd_config_get_integer(n, &v) >= 0) {
        if (v < 0 || v >= 32) return -EINVAL;
        *out = static_cast<int>(v);
        return 0;
    }
    const char* s = nullptr;
    if (snd_config_get_string(n, &s) < 0 || s == nullptr) return -EINVAL;
    const int idx = snd_card_get_index(s);
    if (idx < 0) return idx;
    *out = idx;
    return 0;
}

}  // namespace

// Exported: the open function and alsa-lib's version symbol (the library is built with
// -fvisibility=hidden).
#pragma GCC visibility push(default)
extern "C" {

SND_PCM_PLUGIN_DEFINE_FUNC(thimsyeq) {
    snd_config_iterator_t i, next;
    snd_config_t* slave = nullptr;
    int card = 0;
    int builtin = -1;
    snd_config_for_each(i, next, conf) {
        snd_config_t* n = snd_config_iterator_entry(i);
        const char* id = nullptr;
        if (snd_config_get_id(n, &id) < 0 || id == nullptr) continue;
        if (strcmp(id, "comment") == 0 || strcmp(id, "type") == 0 || strcmp(id, "hint") == 0) continue;
        if (strcmp(id, "slave") == 0) {
            slave = n;
            continue;
        }
        if (strcmp(id, "card") == 0) {
            const int err = confCard(n, &card);
            if (err < 0) {
                // A card that is not there: the gate counts the stream as not on the speaker.
                card = -1;
            }
            continue;
        }
        if (strcmp(id, "builtin_card") == 0) {
            long v = 0;
            if (snd_config_get_integer(n, &v) < 0 || v < 0 || v >= 32) {
                SNDERR("thimsyeq: builtin_card must be a card index");
                return -EINVAL;
            }
            builtin = static_cast<int>(v);
            continue;
        }
        SNDERR("thimsyeq: unknown field %s", id);
        return -EINVAL;
    }
    if (slave == nullptr) {
        SNDERR("thimsyeq: no slave PCM");
        return -EINVAL;
    }

    EqPcm* p = new (std::nothrow) EqPcm();
    if (p == nullptr) return -ENOMEM;
    try {
        p->watch = EqWatch::acquire();
        p->builtinCard = builtin >= 0 ? builtin : builtinCardFromDevice();
    } catch (...) {
        delete p;
        return -ENOMEM;
    }
    const char* route = getenv("THIMSY_AUDIO_ROUTE");
    p->live = route != nullptr && strcmp(route, "live") == 0;
    p->openCard = card;
    p->playback = stream == SND_PCM_STREAM_PLAYBACK;

    memset(&p->ext, 0, sizeof(p->ext));
    p->ext.version = SND_PCM_EXTPLUG_VERSION;
    p->ext.name = "Thimsy GammaEQ";
    p->ext.callback = &kCallbacks;
    p->ext.private_data = p;
    int err = snd_pcm_extplug_create(&p->ext, name, root, slave, stream, mode);
    if (err < 0) {
        delete p;
        return err;
    }
    // From here on snd_pcm_extplug_delete closes the PCM, and eqClose deletes p.
    if ((err = snd_pcm_extplug_set_param(&p->ext, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16)) < 0 ||
        (err = snd_pcm_extplug_set_slave_param(&p->ext, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16)) < 0 ||
        (err = snd_pcm_extplug_set_param(&p->ext, SND_PCM_EXTPLUG_HW_CHANNELS, 2)) < 0 ||
        (err = snd_pcm_extplug_set_slave_param(&p->ext, SND_PCM_EXTPLUG_HW_CHANNELS, 2)) < 0) {
        snd_pcm_extplug_delete(&p->ext);
        return err;
    }
    // The state at the open, so the first period has it without a lock.
    try {
        uint32_t gen = 0;
        std::shared_ptr<const Snapshot> snap = p->watch->latest(&gen);
        if (snap) {
            p->apply(*snap);
            p->gen = gen;
        }
    } catch (...) {
        snd_pcm_extplug_delete(&p->ext);
        return -ENOMEM;
    }
    *pcmp = p->ext.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(thimsyeq);

}  // extern "C"
#pragma GCC visibility pop
