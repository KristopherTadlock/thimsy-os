/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * pcm.thimsy_test_sleeper: a sound card that sleeps once, for ioplug_test. It takes frames up to its
 * buffer and plays none, so the writer waits; the first poll of that wait finds it suspended, as a
 * dmix is after the device slept (its poll says POLLERR, its state is SUSPENDED, a write is
 * -ESTRPIPE). Resumed or prepared, it plays all it is given at once.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <unistd.h>

typedef struct {
    snd_pcm_ioplug_t io;
    int slept;
} sleeper;

static int sl_start(snd_pcm_ioplug_t* io) {
    (void)io;
    return 0;
}

static int sl_stop(snd_pcm_ioplug_t* io) {
    (void)io;
    return 0;
}

static snd_pcm_sframes_t sl_pointer(snd_pcm_ioplug_t* io) {
    const sleeper* s = io->private_data;
    return s->slept ? (snd_pcm_sframes_t)io->appl_ptr : 0; /* all played, or nothing */
}

static snd_pcm_sframes_t sl_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                     snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    (void)io;
    (void)areas;
    (void)offset;
    return (snd_pcm_sframes_t)size;
}

static int sl_close(snd_pcm_ioplug_t* io) {
    sleeper* s = io->private_data;
    close(s->io.poll_fd);
    free(s);
    return 0;
}

static int sl_resume(snd_pcm_ioplug_t* io) {
    snd_pcm_ioplug_set_state(io, SND_PCM_STATE_PREPARED);
    return 0;
}

static int sl_poll_revents(snd_pcm_ioplug_t* io, struct pollfd* pfd, unsigned int nfds, unsigned short* revents) {
    sleeper* s = io->private_data;
    (void)pfd;
    (void)nfds;
    *revents = POLLOUT;
    if (!s->slept) {
        s->slept = 1;
        snd_pcm_ioplug_set_state(io, SND_PCM_STATE_SUSPENDED);
        *revents = POLLERR;
    }
    return 0;
}

static const snd_pcm_ioplug_callback_t sl_callback = {
    .start = sl_start,
    .stop = sl_stop,
    .pointer = sl_pointer,
    .transfer = sl_transfer,
    .close = sl_close,
    .resume = sl_resume,
    .poll_revents = sl_poll_revents,
};

SND_PCM_PLUGIN_DEFINE_FUNC(thimsy_test_sleeper) {
    static const unsigned int accesses[] = {SND_PCM_ACCESS_RW_INTERLEAVED};
    static const unsigned int formats[] = {SND_PCM_FORMAT_S16_LE};
    sleeper* s;
    int err;
    (void)root;
    (void)conf;
    s = calloc(1, sizeof(*s));
    if (!s) return -ENOMEM;
    s->io.version = SND_PCM_IOPLUG_VERSION;
    s->io.name = "Thimsy test sleeper";
    s->io.callback = &sl_callback;
    s->io.private_data = s;
    s->io.flags = SND_PCM_IOPLUG_FLAG_BOUNDARY_WA;
    s->io.poll_fd = eventfd(1, EFD_CLOEXEC); /* always readable */
    s->io.poll_events = POLLIN;
    if (s->io.poll_fd < 0) {
        err = -errno;
        free(s);
        return err;
    }
    err = snd_pcm_ioplug_create(&s->io, name, stream, mode);
    if (err < 0) {
        close(s->io.poll_fd);
        free(s);
        return err;
    }
    if ((err = snd_pcm_ioplug_set_param_list(&s->io, SND_PCM_IOPLUG_HW_ACCESS, 1, accesses)) < 0 ||
        (err = snd_pcm_ioplug_set_param_list(&s->io, SND_PCM_IOPLUG_HW_FORMAT, 1, formats)) < 0 ||
        (err = snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_CHANNELS, 2, 2)) < 0 ||
        (err = snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_RATE, 48000, 48000)) < 0 ||
        (err = snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES, 256, 65536)) < 0 ||
        (err = snd_pcm_ioplug_set_param_minmax(&s->io, SND_PCM_IOPLUG_HW_BUFFER_BYTES, 512, 262144)) < 0) {
        snd_pcm_ioplug_delete(&s->io); /* calls sl_close */
        return err;
    }
    *pcmp = s->io.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(thimsy_test_sleeper);
