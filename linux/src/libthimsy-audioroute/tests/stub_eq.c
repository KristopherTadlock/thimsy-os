/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * pcm type "thimsyeq" for tests/chain_test.c only: an extplug with the shape of thimsy-eq's plugin
 * (S16 stereo on both sides, 30-eq.conf's fields) that copies. The EQ's own plugin needs C++ and
 * libthimsy; `make check EQ_PLUGIN=<libasound_module_pcm_thimsyeq.so>` runs the test with it.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>

#include <stdlib.h>
#include <string.h>

static snd_pcm_sframes_t stub_transfer(snd_pcm_extplug_t* ext, const snd_pcm_channel_area_t* dst,
                                       snd_pcm_uframes_t dst_offset, const snd_pcm_channel_area_t* src,
                                       snd_pcm_uframes_t src_offset, snd_pcm_uframes_t size) {
    snd_pcm_areas_copy(dst, dst_offset, src, src_offset, ext->channels, size, ext->format);
    return (snd_pcm_sframes_t)size;
}

static int stub_close(snd_pcm_extplug_t* ext) {
    free(ext->private_data);
    return 0;
}

static const snd_pcm_extplug_callback_t stub_callback = {.transfer = stub_transfer, .close = stub_close};

#pragma GCC visibility push(default)

SND_PCM_PLUGIN_DEFINE_FUNC(thimsyeq) {
    snd_config_iterator_t i, next;
    snd_config_t* slave = NULL;
    snd_pcm_extplug_t* ext;
    int err;
    snd_config_for_each(i, next, conf) {
        snd_config_t* n = snd_config_iterator_entry(i);
        const char* id;
        if (snd_config_get_id(n, &id) >= 0 && strcmp(id, "slave") == 0) slave = n;
    }
    if (!slave) return -EINVAL;
    ext = calloc(1, sizeof(*ext));
    if (!ext) return -ENOMEM;
    ext->version = SND_PCM_EXTPLUG_VERSION;
    ext->name = "stub EQ";
    ext->callback = &stub_callback;
    ext->private_data = ext;
    err = snd_pcm_extplug_create(ext, name, root, slave, stream, mode);
    if (err < 0) {
        free(ext);
        return err;
    }
    snd_pcm_extplug_set_param(ext, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16);
    snd_pcm_extplug_set_slave_param(ext, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16);
    snd_pcm_extplug_set_param(ext, SND_PCM_EXTPLUG_HW_CHANNELS, 2);
    snd_pcm_extplug_set_slave_param(ext, SND_PCM_EXTPLUG_HW_CHANNELS, 2);
    *pcmp = ext->pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(thimsyeq);

#pragma GCC visibility pop
