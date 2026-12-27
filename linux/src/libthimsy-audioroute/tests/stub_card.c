/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * pcm type "thimsy_stub_card" for tests/underrun_test.c only: a slave as the dmix looks to the routing
 * PCM, whose clock is the test. It plays when stub_play() says so, and in each wait what the script
 * says: a period, an underrun or its loss. It cannot pause (a dmix answers -EIO). One stream at a time.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>

#include <poll.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "stub_card.h"

typedef struct {
    snd_pcm_ioplug_t io;
    unsigned long queued, hw;
} stub_card;

static stub_card* s_card;
static stub_info s_info;
static enum stub_event s_next;

static void lose(snd_pcm_state_t state) {
    s_card->queued = 0;
    snd_pcm_ioplug_set_state(&s_card->io, state);
}

static void play(unsigned long frames) {
    int draining = s_card->io.state == SND_PCM_STATE_DRAINING;
    if (s_card->io.state != SND_PCM_STATE_RUNNING && !draining) return;
    if (draining && frames > s_card->queued) frames = s_card->queued; /* its end, not an underrun */
    if (frames >= s_card->queued && !draining) {
        lose(SND_PCM_STATE_XRUN);
        return;
    }
    s_card->queued -= frames;
    s_card->hw = (s_card->hw + frames) % s_card->io.buffer_size;
}

static int card_start(snd_pcm_ioplug_t* io) {
    (void)io;
    s_info.starts++;
    s_info.held_at_start = s_card->queued;
    return 0;
}

static int card_stop(snd_pcm_ioplug_t* io) {
    ((stub_card*)io->private_data)->queued = 0;
    return 0;
}

static int card_prepare(snd_pcm_ioplug_t* io) {
    stub_card* c = io->private_data;
    c->queued = c->hw = 0;
    return 0;
}

static int card_pause(snd_pcm_ioplug_t* io, int enable) {
    (void)io;
    (void)enable;
    return -EIO;
}

static snd_pcm_sframes_t card_pointer(snd_pcm_ioplug_t* io) {
    stub_card* c = io->private_data;
    return io->state == SND_PCM_STATE_XRUN ? -EPIPE : (snd_pcm_sframes_t)c->hw;
}

static snd_pcm_sframes_t card_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                       snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    (void)areas;
    (void)offset;
    ((stub_card*)io->private_data)->queued += size;
    s_info.written += size;
    return (snd_pcm_sframes_t)size;
}

static int card_revents(snd_pcm_ioplug_t* io, struct pollfd* pfd, unsigned int nfds, unsigned short* revents) {
    enum stub_event now = s_next;
    (void)pfd;
    (void)nfds;
    s_next = STUB_PLAYS;
    s_info.polls++;
    if (now == STUB_UNDERRUNS) lose(SND_PCM_STATE_XRUN);
    if (now == STUB_GOES) lose(SND_PCM_STATE_DISCONNECTED);
    if (now == STUB_PLAYS) play(io->period_size);
    *revents = POLLOUT;
    if (io->state == SND_PCM_STATE_XRUN || io->state == SND_PCM_STATE_DISCONNECTED) *revents |= POLLERR;
    return 0;
}

static int card_close(snd_pcm_ioplug_t* io) {
    stub_card* c = io->private_data;
    close(io->poll_fd);
    if (s_card == c) s_card = NULL;
    free(c);
    return 0;
}

static const snd_pcm_ioplug_callback_t s_callback = {
    .start = card_start,
    .stop = card_stop,
    .prepare = card_prepare,
    .pause = card_pause,
    .pointer = card_pointer,
    .transfer = card_transfer,
    .poll_revents = card_revents,
    .close = card_close,
};

#pragma GCC visibility push(default)

void stub_play(unsigned long frames) { play(frames); }
void stub_next(enum stub_event event) { s_next = event; }

stub_info stub_look(void) {
    s_info.queued = s_card ? s_card->queued : 0;
    s_info.running = s_card && s_card->io.state == SND_PCM_STATE_RUNNING;
    return s_info;
}

SND_PCM_PLUGIN_DEFINE_FUNC(thimsy_stub_card) {
    static const unsigned int access[] = {SND_PCM_ACCESS_RW_INTERLEAVED};
    static const unsigned int format[] = {SND_PCM_FORMAT_S16_LE};
    stub_card* c = calloc(1, sizeof(*c));
    int err;
    (void)root;
    (void)conf;
    if (!c) return -ENOMEM;
    c->io.version = SND_PCM_IOPLUG_VERSION;
    c->io.name = "stub card";
    c->io.callback = &s_callback;
    c->io.private_data = c;
    c->io.poll_fd = eventfd(1, EFD_CLOEXEC | EFD_NONBLOCK); /* always ready: card_revents decides */
    c->io.poll_events = POLLIN;
    err = snd_pcm_ioplug_create(&c->io, name, stream, mode);
    if (err < 0) {
        close(c->io.poll_fd);
        free(c);
        return err;
    }
    snd_pcm_ioplug_set_param_list(&c->io, SND_PCM_IOPLUG_HW_ACCESS, 1, access);
    snd_pcm_ioplug_set_param_list(&c->io, SND_PCM_IOPLUG_HW_FORMAT, 1, format);
    snd_pcm_ioplug_set_param_minmax(&c->io, SND_PCM_IOPLUG_HW_CHANNELS, 2, 2);
    snd_pcm_ioplug_set_param_minmax(&c->io, SND_PCM_IOPLUG_HW_RATE, 48000, 48000);
    /* The image's dmix: periods of 512 frames, a buffer of 2048. */
    snd_pcm_ioplug_set_param_minmax(&c->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES, 512 * 4, 512 * 4);
    snd_pcm_ioplug_set_param_minmax(&c->io, SND_PCM_IOPLUG_HW_BUFFER_BYTES, 2048 * 4, 2048 * 4);
    s_card = c;
    s_info.opens++;
    *pcmp = c->io.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(thimsy_stub_card);

#pragma GCC visibility pop
