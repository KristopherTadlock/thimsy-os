/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * pcm.thimsy_route: an alsa-lib ioplug PCM that plays into the sound card thimsy-session chose and
 * moves an open stream to another card when the session's choice changes (AUDIO-ROUTE, the live
 * switch; docs/linux/DECISIONS.md CU-AUDIO-ROUTE). /etc/alsa/conf.d/20-route.conf puts it at the end
 * of "default" (plug -> thimsy_pre -> thimsy_out -> here -> the card's dmix) when the session sets
 * THIMSY_AUDIO_ROUTE=live.
 *
 *   pcm.NAME {
 *       type thimsy_route
 *       card N              # the card while the key names none (default 0)
 *       key STR             # the store key naming the card (default sys.thimsy.audio.card)
 *       run_dir STR         # where the store keeps sys.* keys (default $THIMSY_RUN_DIR, else
 *                           # /run/thimsy/props)
 *       slave_prefix STR    # the slave is "<slave_prefix><card>" (default "thimsy_card:CARD=")
 *       rate N              # what the slaves take (default 48000)
 *       channels N          # (default 2)
 *       format STR          # (default S16_LE)
 *       follow BOOL         # move to a new card while open (default true)
 *   }
 *
 * How it works. The slave is opened non-blocking with alsa-lib's own snd_pcm_open, so it is any
 * PCM the configuration defines. The application's frames go straight from its buffer into the
 * slave (snd_pcm_writei in the transfer callback: one copy into the dmix, as without the plugin).
 * The hardware pointer mirrors the slave: the application pointer less what the slave still holds,
 * so the application's avail, its blocking and its delay are the slave's. Waiting happens in
 * alsa-lib's generic write loop on the slave's poll descriptors (the PCM unlocked), never in a
 * callback, except in the one case documented at tr_transfer.
 *
 * Following the key. The key is a file in run_dir (libthimsy's store keeps a sys.* key as one
 * file, replaced atomically). An inotify watch on run_dir is read at most every TR_CHECK_MS while
 * the application writes (one read() that normally finds nothing); without the watch the file is
 * read every TR_POLL_MS. Nothing happens per audio period beyond a coarse clock read. When the
 * key names another card, the next write opens that card's slave, sets it up as the stream is set
 * up, and drops and closes the old one (what it still held, at most one buffer, is not played). If
 * the new card cannot be opened the stream stays where it is and the card is tried again a few
 * times (TR_RETRY_MS): the key may name an HDMI card before its monitor has a picture. A slave that
 * fails (a card gone) is replaced by the key's card, else by the conf's card.
 *
 * Underruns and suspends of the slave are recovered here (prepared again), not reported: the
 * application sees no xrun from a card change, and one that waits meanwhile is told to write
 * (tr_poll_revents), not that the stream failed. A slave that lost its frames while the stream runs is
 * started again once it holds tr_restart_level, as the stream's own start threshold would have it, not on
 * the first write. Pause falls back to dropping when the slave cannot pause.
 *
 * Known limits (DECISIONS.md CU-AUDIO-ROUTE): an application that keeps the poll descriptors it
 * read before a change polls the old slave's until it asks again (alsa-lib's snd_pcm_wait asks each
 * time); a slave whose buffer limits differ from the first one's is handled by a short blocking
 * wait in the transfer callback. Playback only. MIT, no code from Nano (I5).
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>

#include "route_core.h"

#ifndef CLOCK_MONOTONIC_COARSE
#define CLOCK_MONOTONIC_COARSE CLOCK_MONOTONIC
#endif

/* Waits in the transfer callback (the slave-limits case only): at most this many 1 s waits. */
#define TR_WAIT_TRIES 3

typedef struct {
    snd_pcm_ioplug_t io;

    snd_pcm_t* slave;
    int slave_card;                  /* the card the slave plays on */
    snd_pcm_uframes_t slave_buffer;  /* its buffer, once set up */
    snd_pcm_uframes_t slave_period;
    int slave_running;               /* started since it was last prepared */
    long long held_ms;               /* 0, or since when it holds frames below the restart level */

    /* from the conf */
    int default_card;
    int follow;
    char prefix[64];
    snd_pcm_format_t format;
    unsigned int channels;
    unsigned int rate;
    size_t frame_bytes;

    /* the key */
    char key_name[256];
    char key_path[PATH_MAX];
    int inotify_fd;  /* -1: no watch, poll the file */
    long long next_check_ms;
    tr_retry retry;  /* a card that could not be opened */

    /* what the application set */
    int configured;                /* hw_params done */
    snd_pcm_uframes_t avail_min;   /* its sw params */
    snd_pcm_uframes_t start_threshold;
    snd_pcm_uframes_t boundary;
} tr_route;

static long long tr_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- The key -------------------------------------------------------------------------------- */

static int tr_read_key(const tr_route* r) {
    char buf[32];
    ssize_t n;
    int fd = open(r->key_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n <= 0) return -1;
    return tr_card_parse(buf, (size_t)n);
}

/* The card the stream should be on now: the key's, else the conf's. */
static int tr_wanted(const tr_route* r) {
    int card = tr_read_key(r);
    return card >= 0 ? card : r->default_card;
}

static void tr_watch_open(tr_route* r, const char* run_dir) {
    r->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (r->inotify_fd < 0) return;
    if (inotify_add_watch(r->inotify_fd, run_dir, IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE) < 0) {
        close(r->inotify_fd);
        r->inotify_fd = -1;
    }
}

/* 1 when the watch saw the key's file change (or overflowed), draining what it holds. */
static int tr_watch_changed(tr_route* r) {
    _Alignas(struct inotify_event) char buf[4096];
    int changed = 0;
    for (;;) {
        ssize_t n = read(r->inotify_fd, buf, sizeof(buf));
        size_t off = 0;
        if (n <= 0) break;
        while (off + sizeof(struct inotify_event) <= (size_t)n) {
            const struct inotify_event* ev = (const struct inotify_event*)(buf + off);
            if ((ev->mask & IN_Q_OVERFLOW) || (ev->len > 0 && strcmp(ev->name, r->key_name) == 0)) changed = 1;
            off += sizeof(struct inotify_event) + ev->len;
        }
    }
    return changed;
}

/* ---- The slave ------------------------------------------------------------------------------ */

static int tr_open_slave(tr_route* r, int card, snd_pcm_t** out) {
    char name[128];
    if (tr_slave_name(name, sizeof(name), r->prefix, card) < 0) return -EINVAL;
    return snd_pcm_open(out, name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
}

/* The slave's sw params: we start it ourselves (start threshold at its boundary), it wakes us at
 * the application's avail_min (at most its buffer), and it stops at an underrun, which the
 * transfer callback recovers. */
static int tr_slave_sw(tr_route* r, snd_pcm_t* slave) {
    snd_pcm_sw_params_t* sw;
    snd_pcm_uframes_t boundary = 0, avail_min;
    int err;
    snd_pcm_sw_params_alloca(&sw);
    if ((err = snd_pcm_sw_params_current(slave, sw)) < 0) return err;
    if ((err = snd_pcm_sw_params_get_boundary(sw, &boundary)) < 0) return err;
    if ((err = snd_pcm_sw_params_set_start_threshold(slave, sw, boundary)) < 0) return err;
    avail_min = r->avail_min ? r->avail_min : r->slave_period;
    if (avail_min > r->slave_buffer) avail_min = r->slave_buffer;
    if (avail_min == 0) avail_min = 1;
    if ((err = snd_pcm_sw_params_set_avail_min(slave, sw, avail_min)) < 0) return err;
    return snd_pcm_sw_params(slave, sw);
}

/* Sets a slave up as the application set the stream up: our format, rate and channels (the conf's,
 * which every slave takes), and its period and buffer as near the stream's (want_period,
 * want_buffer) as it allows. Leaves it PREPARED. */
static int tr_slave_setup(tr_route* r, snd_pcm_t* slave, snd_pcm_uframes_t want_period, snd_pcm_uframes_t want_buffer,
                          snd_pcm_uframes_t* buffer_out, snd_pcm_uframes_t* period_out) {
    snd_pcm_hw_params_t* hw;
    snd_pcm_uframes_t period = want_period, buffer = want_buffer;
    int err;
    snd_pcm_hw_params_alloca(&hw);
    if ((err = snd_pcm_hw_params_any(slave, hw)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_access(slave, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_format(slave, hw, r->format)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_channels(slave, hw, r->channels)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_rate(slave, hw, r->rate, 0)) < 0) return err;
    snd_pcm_hw_params_set_period_size_near(slave, hw, &period, NULL);
    snd_pcm_hw_params_set_buffer_size_near(slave, hw, &buffer);
    if ((err = snd_pcm_hw_params(slave, hw)) < 0) return err;
    if ((err = snd_pcm_hw_params_get_buffer_size(hw, &buffer)) < 0) return err;
    if ((err = snd_pcm_hw_params_get_period_size(hw, &period, NULL)) < 0) return err;
    *buffer_out = buffer;
    *period_out = period;
    return 0;
}

/* Moves the stream to card: opens and sets up the new slave first, so a card that cannot be
 * opened leaves the stream where it is. A card's failures in a row are logged once. */
static int tr_switch(tr_route* r, int card) {
    const int logged = r->retry.failures > 0 && r->retry.card == card;
    snd_pcm_t* next = NULL;
    snd_pcm_t* old = r->slave;
    snd_pcm_uframes_t buffer = 0, period = 0;
    int err = tr_open_slave(r, card, &next);
    if (err < 0) {
        if (!logged) {
            SNDERR("thimsy_route: card %d: %s; staying on card %d", card, snd_strerror(err), r->slave_card);
        }
        return err;
    }
    if (r->configured) {
        snd_pcm_uframes_t keep_buffer = r->slave_buffer, keep_period = r->slave_period;
        err = tr_slave_setup(r, next, r->io.period_size, r->io.buffer_size, &buffer, &period);
        if (err >= 0) {
            r->slave_buffer = buffer;
            r->slave_period = period;
            err = tr_slave_sw(r, next);
        }
        if (err < 0) {
            if (!logged) {
                SNDERR("thimsy_route: card %d: set-up: %s; staying on card %d", card, snd_strerror(err),
                       r->slave_card);
            }
            r->slave_buffer = keep_buffer;
            r->slave_period = keep_period;
            snd_pcm_close(next);
            return err;
        }
    }
    r->slave = next;
    r->slave_card = card;
    r->slave_running = 0;
    r->held_ms = 0;
    r->retry.failures = 0;
    if (old) {
        snd_pcm_drop(old);
        snd_pcm_close(old);
    }
    return 0;
}

/* Called while the application writes, and at prepare (force): moves to the key's card when it
 * names another one, or when a card that could not be opened is due again. */
static void tr_follow(tr_route* r, int force) {
    long long now;
    int want;
    if (!r->follow) return;
    now = tr_now_ms();
    if (!force && !tr_due(now, &r->next_check_ms, r->inotify_fd >= 0 ? TR_CHECK_MS : TR_POLL_MS)) return;
    if (r->inotify_fd >= 0) {
        /* Drained first: the read below sees the latest value. */
        if (tr_watch_changed(r)) {
            r->retry.failures = 0;  /* the session chose again: a fresh start */
        } else if (!force && !tr_retry_due(&r->retry, now)) {
            return;
        }
    }
    want = tr_wanted(r);
    if (want == r->slave_card) {
        r->retry.failures = 0;
    } else if ((force || tr_retry_may(&r->retry, want, now)) && tr_switch(r, want) < 0) {
        tr_retry_failed(&r->retry, want, now);
    }
}

/* Starts the slave if the stream runs and the slave holds frames but is not started. */
static void tr_kick(tr_route* r) {
    snd_pcm_state_t st;
    if (r->slave_running) return;
    st = snd_pcm_state(r->slave);
    if (st != SND_PCM_STATE_PREPARED) return;
    if (snd_pcm_start(r->slave) >= 0) {
        r->slave_running = 1;
        r->held_ms = 0;
    }
}

/* The stream runs and the slave was stopped under it: starts the slave once it holds
 * tr_restart_level, or after TR_RESTART_MS with less. */
static void tr_restart(tr_route* r, unsigned long queued) {
    long long now;
    if (r->slave_running) return;
    if (queued < tr_restart_level(r->start_threshold, r->avail_min, r->slave_buffer)) {
        now = tr_now_ms();
        if (r->held_ms == 0) r->held_ms = now;
        if (now - r->held_ms < TR_RESTART_MS) return;
    }
    tr_kick(r);
}

/* The slave ran dry or was suspended: make it ready again. */
static int tr_recover(tr_route* r, int err) {
    r->slave_running = 0;
    r->held_ms = 0;
    if (err == -ESTRPIPE) {
        int e;
        while ((e = snd_pcm_resume(r->slave)) == -EAGAIN) usleep(1000);
        if (e >= 0) return 0;
    }
    return snd_pcm_prepare(r->slave);
}

/* ---- The callbacks -------------------------------------------------------------------------- */

static int tr_start(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    snd_pcm_sframes_t avail = snd_pcm_avail_update(r->slave);
    /* Started on an empty slave the slave would run dry at once: it starts with the first write. */
    if (avail >= 0 && tr_queued(r->slave_buffer, avail) > 0) tr_kick(r);
    return 0;
}

static int tr_stop(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    r->slave_running = 0;
    r->held_ms = 0;
    snd_pcm_drop(r->slave);
    return 0;
}

static snd_pcm_sframes_t tr_pointer(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    unsigned long queued = 0;
    unsigned long wrap;
    switch (snd_pcm_state(r->slave)) {
        case SND_PCM_STATE_PREPARED:
        case SND_PCM_STATE_RUNNING:
        case SND_PCM_STATE_DRAINING:
        case SND_PCM_STATE_PAUSED: {
            snd_pcm_sframes_t avail = snd_pcm_avail_update(r->slave);
            if (avail >= 0) queued = tr_queued(r->slave_buffer, avail);
            /* Only frames held back by tr_transfer: a program that writes no more, but looks. */
            if (r->held_ms && io->state == SND_PCM_STATE_RUNNING) tr_restart(r, queued);
            break;
        }
        default:
            /* SETUP after a drain, XRUN until the next write recovers it, a slave that is gone (the
             * next write replaces it): it holds nothing the application waits for. */
            break;
    }
#ifdef SND_PCM_IOPLUG_FLAG_BOUNDARY_WA
    wrap = r->boundary ? r->boundary : tr_boundary(io->buffer_size);
#else
    wrap = io->buffer_size;
#endif
    return (snd_pcm_sframes_t)tr_hw_pointer(io->appl_ptr, queued, io->buffer_size, wrap);
}

/* Writes what the slave takes now, without waiting: the generic write loop only asks for as much
 * as the mirrored pointer says is free. A slave with a smaller buffer than the first one (a card
 * change) can take less: then a blocking stream waits on it here, at most TR_WAIT_TRIES seconds. */
static snd_pcm_sframes_t tr_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                     snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    tr_route* r = io->private_data;
    const char* buf = (const char*)areas[0].addr + (areas[0].first + areas[0].step * offset) / 8;
    snd_pcm_uframes_t done = 0;
    int failures = 0, waits = 0;
    tr_follow(r, 0);
    while (done < size) {
        snd_pcm_sframes_t n = snd_pcm_writei(r->slave, buf + done * r->frame_bytes, size - done);
        if (n > 0) {
            done += (snd_pcm_uframes_t)n;
            if (io->state == SND_PCM_STATE_RUNNING && !r->slave_running) {
                snd_pcm_sframes_t avail = snd_pcm_avail_update(r->slave);
                tr_restart(r, avail >= 0 ? tr_queued(r->slave_buffer, avail) : 0);
            } else if (io->state == SND_PCM_STATE_DRAINING) {
                tr_kick(r);
            }
            continue;
        }
        if (n == 0 || n == -EAGAIN) {
            if (done > 0 || io->nonblock) break;
            /* Not started and full: start it rather than wait for the application's threshold. */
            if (!r->slave_running && snd_pcm_state(r->slave) == SND_PCM_STATE_PREPARED) {
                tr_kick(r);
                if (r->slave_running) continue;
            }
            if (++waits > TR_WAIT_TRIES) return -EIO;
            snd_pcm_wait(r->slave, 1000);
            continue;
        }
        if (n == -EPIPE || n == -ESTRPIPE) {
            if (++failures > 3 || tr_recover(r, (int)n) < 0) return done > 0 ? (snd_pcm_sframes_t)done : n;
            continue;
        }
        /* -ENODEV, -EBADFD, -EIO: the card is gone (an HDMI unplug before the key moved). */
        if (++failures > 1 || tr_switch(r, tr_wanted(r) != r->slave_card ? tr_wanted(r) : r->default_card) < 0) {
            return done > 0 ? (snd_pcm_sframes_t)done : n;
        }
    }
    if (done == 0 && io->nonblock) return -EAGAIN;
    return (snd_pcm_sframes_t)done;
}

static int tr_close(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    if (r->slave) snd_pcm_close(r->slave);
    if (r->inotify_fd >= 0) close(r->inotify_fd);
    free(r);
    return 0;
}

static int tr_hw_params(snd_pcm_ioplug_t* io, snd_pcm_hw_params_t* params) {
    tr_route* r = io->private_data;
    snd_pcm_uframes_t want_period = 0, want_buffer = 0, buffer = 0, period = 0;
    int err;
    if ((err = snd_pcm_hw_params_get_period_size(params, &want_period, NULL)) < 0) return err;
    if ((err = snd_pcm_hw_params_get_buffer_size(params, &want_buffer)) < 0) return err;
    err = tr_slave_setup(r, r->slave, want_period, want_buffer, &buffer, &period);
    if (err < 0) return err;
    r->slave_buffer = buffer;
    r->slave_period = period;
    r->slave_running = 0;
    r->configured = 1;
    r->boundary = tr_boundary(want_buffer);  /* alsa-lib's, until the sw params say */
    return tr_slave_sw(r, r->slave);
}

static int tr_hw_free(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    r->configured = 0;
    r->slave_running = 0;
    return snd_pcm_hw_free(r->slave);
}

static int tr_sw_params(snd_pcm_ioplug_t* io, snd_pcm_sw_params_t* params) {
    tr_route* r = io->private_data;
    snd_pcm_uframes_t avail_min = 0, boundary = 0, threshold = 0;
    if (snd_pcm_sw_params_get_avail_min(params, &avail_min) >= 0) r->avail_min = avail_min;
    if (snd_pcm_sw_params_get_start_threshold(params, &threshold) >= 0) r->start_threshold = threshold;
    if (snd_pcm_sw_params_get_boundary(params, &boundary) >= 0 && boundary) r->boundary = boundary;
    return r->configured ? tr_slave_sw(r, r->slave) : 0;
}

static int tr_prepare(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    snd_pcm_state_t st;
    tr_follow(r, 1);
    r->slave_running = 0;
    r->held_ms = 0;
    st = snd_pcm_state(r->slave);
    if (st == SND_PCM_STATE_RUNNING || st == SND_PCM_STATE_DRAINING || st == SND_PCM_STATE_PAUSED) {
        snd_pcm_drop(r->slave);
    }
    return snd_pcm_prepare(r->slave);
}

/* Plays out what the slave holds, blocking (alsa-lib unlocks the PCM around this callback), then
 * leaves the stream stopped as a drained card is. alsa-lib versions that poll after this callback
 * see the slave empty (the pointer reaches the application's) and stop it too. */
static int tr_drain(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    snd_pcm_sframes_t avail = snd_pcm_avail_update(r->slave);
    if (avail >= 0 && tr_queued(r->slave_buffer, avail) > 0) tr_kick(r);
    if (r->slave_running) {
        snd_pcm_nonblock(r->slave, 0);
        snd_pcm_drain(r->slave);
        snd_pcm_nonblock(r->slave, 1);
        r->slave_running = 0;
    }
    snd_pcm_ioplug_set_state(io, SND_PCM_STATE_SETUP);
    return 0;
}

static int tr_pause(snd_pcm_ioplug_t* io, int enable) {
    tr_route* r = io->private_data;
    if (snd_pcm_pause(r->slave, enable) >= 0) return 0;
    if (enable) {
        /* A slave that cannot pause (a dmix): what it holds is dropped, and the writes after the
         * pause start it again (tr_restart). */
        snd_pcm_drop(r->slave);
        snd_pcm_prepare(r->slave);
        r->slave_running = 0;
        r->held_ms = 0;
    }
    return 0;
}

static int tr_resume(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    return tr_recover(r, -ESTRPIPE);
}

static int tr_poll_count(snd_pcm_ioplug_t* io) {
    tr_route* r = io->private_data;
    return snd_pcm_poll_descriptors_count(r->slave);
}

static int tr_poll_descriptors(snd_pcm_ioplug_t* io, struct pollfd* pfd, unsigned int space) {
    tr_route* r = io->private_data;
    return snd_pcm_poll_descriptors(r->slave, pfd, space);
}

static int tr_poll_revents(snd_pcm_ioplug_t* io, struct pollfd* pfd, unsigned int nfds, unsigned short* revents) {
    tr_route* r = io->private_data;
    int err = snd_pcm_poll_descriptors_revents(r->slave, pfd, nfds, revents);
    int lost = 0;
    if (err < 0) return err;
    /* The states in which tr_pointer says that the slave holds nothing: the write that follows finds
     * the whole buffer free and tr_transfer makes the slave good, or returns its error. */
    switch (snd_pcm_state(r->slave)) {
        case SND_PCM_STATE_XRUN:
        case SND_PCM_STATE_SUSPENDED:
        case SND_PCM_STATE_SETUP:
        case SND_PCM_STATE_DISCONNECTED:
            lost = 1;
            break;
        default:
            break;
    }
    *revents = tr_poll_events(*revents, lost);
    return err;
}

static int tr_delay(snd_pcm_ioplug_t* io, snd_pcm_sframes_t* delayp) {
    tr_route* r = io->private_data;
    snd_pcm_sframes_t d = 0;
    if (snd_pcm_delay(r->slave, &d) < 0 || d < 0) d = 0;
    if (r->held_ms && io->state == SND_PCM_STATE_RUNNING) tr_restart(r, (unsigned long)d);
    *delayp = d;
    return 0;
}

static void tr_dump(snd_pcm_ioplug_t* io, snd_output_t* out) {
    tr_route* r = io->private_data;
    snd_output_printf(out, "Thimsy route: card %d (key %s, conf card %d, %s)\n", r->slave_card, r->key_path,
                      r->default_card, r->follow ? "follows the key" : "fixed at open");
    snd_output_printf(out, "Slave: ");
    snd_pcm_dump(r->slave, out);
}

static const snd_pcm_ioplug_callback_t tr_callback = {
    .start = tr_start,
    .stop = tr_stop,
    .pointer = tr_pointer,
    .transfer = tr_transfer,
    .close = tr_close,
    .hw_params = tr_hw_params,
    .hw_free = tr_hw_free,
    .sw_params = tr_sw_params,
    .prepare = tr_prepare,
    .drain = tr_drain,
    .pause = tr_pause,
    .resume = tr_resume,
    .poll_descriptors_count = tr_poll_count,
    .poll_descriptors = tr_poll_descriptors,
    .poll_revents = tr_poll_revents,
    .dump = tr_dump,
    .delay = tr_delay,
};

/* ---- Constraints and the open --------------------------------------------------------------- */

/* Our format, rate and channels are the conf's; period and buffer stay within what the first
 * slave takes, so the generic write loop never offers it more than it holds.
 *
 * MMAP_INTERLEAVED is what makes "default" open at all: alsa-lib's own plugins (plug's rate and
 * format conversions, and every extplug, GammaEQ among them) write into their slave only through
 * mmap. With RW_INTERLEAVED alone they found no usable set-up ("Slave PCM not usable") and nothing
 * played. alsa-lib keeps the mmap buffer itself and hands it to tr_transfer at each commit. */
static int tr_constraints(tr_route* r) {
    static const unsigned int accesses[] = {SND_PCM_ACCESS_MMAP_INTERLEAVED, SND_PCM_ACCESS_RW_INTERLEAVED};
    unsigned int formats[1];
    snd_pcm_hw_params_t* hw;
    snd_pcm_uframes_t pmin = 64, pmax = 16384, bmin = 128, bmax = 65536;
    int err;
    formats[0] = (unsigned int)r->format;
    snd_pcm_hw_params_alloca(&hw);
    if (snd_pcm_hw_params_any(r->slave, hw) >= 0 && snd_pcm_hw_params_set_format(r->slave, hw, r->format) >= 0 &&
        snd_pcm_hw_params_set_channels(r->slave, hw, r->channels) >= 0 &&
        snd_pcm_hw_params_set_rate(r->slave, hw, r->rate, 0) >= 0) {
        snd_pcm_uframes_t v;
        int dir = 0;
        if (snd_pcm_hw_params_get_period_size_min(hw, &v, &dir) >= 0 && v > pmin) pmin = v;
        dir = 0;
        if (snd_pcm_hw_params_get_period_size_max(hw, &v, &dir) >= 0 && v < pmax) pmax = v;
        if (snd_pcm_hw_params_get_buffer_size_min(hw, &v) >= 0 && v > bmin) bmin = v;
        if (snd_pcm_hw_params_get_buffer_size_max(hw, &v) >= 0 && v < bmax) bmax = v;
    }
    if (pmax < pmin) pmax = pmin;
    if (bmax < bmin) bmax = bmin;
    if ((err = snd_pcm_ioplug_set_param_list(&r->io, SND_PCM_IOPLUG_HW_ACCESS, 2, accesses)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_list(&r->io, SND_PCM_IOPLUG_HW_FORMAT, 1, formats)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&r->io, SND_PCM_IOPLUG_HW_CHANNELS, r->channels, r->channels)) < 0)
        return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&r->io, SND_PCM_IOPLUG_HW_RATE, r->rate, r->rate)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&r->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES,
                                               (unsigned int)(pmin * r->frame_bytes),
                                               (unsigned int)(pmax * r->frame_bytes))) < 0)
        return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&r->io, SND_PCM_IOPLUG_HW_BUFFER_BYTES,
                                               (unsigned int)(bmin * r->frame_bytes),
                                               (unsigned int)(bmax * r->frame_bytes))) < 0)
        return err;
    return snd_pcm_ioplug_set_param_minmax(&r->io, SND_PCM_IOPLUG_HW_PERIODS, 2, 1024);
}

static int tr_conf_string(snd_config_t* n, const char* id, char* out, size_t size) {
    const char* s;
    if (snd_config_get_string(n, &s) < 0 || strlen(s) >= size) {
        SNDERR("thimsy_route: %s must be a string shorter than %zu bytes", id, size);
        return -EINVAL;
    }
    strcpy(out, s);
    return 0;
}

static int tr_conf_card(snd_config_t* n, int* card) {
    long v;
    const char* s;
    if (snd_config_get_integer(n, &v) >= 0) {
        if (v < 0 || v > TR_CARD_MAX) goto bad;
        *card = (int)v;
        return 0;
    }
    if (snd_config_get_string(n, &s) >= 0) {
        int c = tr_card_parse(s, strlen(s));
        if (c < 0) goto bad;
        *card = c;
        return 0;
    }
bad:
    SNDERR("thimsy_route: card must be a card index from 0 to %d", TR_CARD_MAX);
    return -EINVAL;
}

/* The library is built with -fvisibility=hidden: only the open function and alsa-lib's version
 * symbol for it are exported. */
#pragma GCC visibility push(default)

SND_PCM_PLUGIN_DEFINE_FUNC(thimsy_route) {
    snd_config_iterator_t i, next;
    tr_route* r;
    char run_dir[PATH_MAX];
    const char* env_run = getenv("THIMSY_RUN_DIR");
    int card, err;

    (void)root;  /* slaves are opened through the global configuration (snd_pcm_open) */
    if (stream != SND_PCM_STREAM_PLAYBACK) {
        SNDERR("thimsy_route: playback only");
        return -EINVAL;
    }
    r = calloc(1, sizeof(*r));
    if (!r) return -ENOMEM;
    r->inotify_fd = -1;
    r->slave_card = -1;
    r->default_card = 0;
    r->follow = 1;
    r->format = SND_PCM_FORMAT_S16_LE;
    r->channels = 2;
    r->rate = 48000;
    strcpy(r->prefix, TR_DEFAULT_PREFIX);
    strcpy(r->key_name, TR_DEFAULT_KEY);
    snprintf(run_dir, sizeof(run_dir), "%s", env_run && *env_run ? env_run : TR_DEFAULT_RUN_DIR);

    err = 0;
    snd_config_for_each(i, next, conf) {
        snd_config_t* n = snd_config_iterator_entry(i);
        const char* id;
        long v;
        if (snd_config_get_id(n, &id) < 0) continue;
        if (strcmp(id, "comment") == 0 || strcmp(id, "type") == 0 || strcmp(id, "hint") == 0) continue;
        if (strcmp(id, "card") == 0) {
            err = tr_conf_card(n, &r->default_card);
        } else if (strcmp(id, "key") == 0) {
            err = tr_conf_string(n, id, r->key_name, sizeof(r->key_name));
            if (err >= 0 && (r->key_name[0] == '\0' || strchr(r->key_name, '/'))) {
                SNDERR("thimsy_route: key must be a store key name");
                err = -EINVAL;
            }
        } else if (strcmp(id, "run_dir") == 0) {
            err = tr_conf_string(n, id, run_dir, sizeof(run_dir));
        } else if (strcmp(id, "slave_prefix") == 0) {
            err = tr_conf_string(n, id, r->prefix, sizeof(r->prefix));
        } else if (strcmp(id, "rate") == 0) {
            if (snd_config_get_integer(n, &v) < 0 || v <= 0) {
                SNDERR("thimsy_route: rate must be a positive integer");
                err = -EINVAL;
            } else {
                r->rate = (unsigned int)v;
            }
        } else if (strcmp(id, "channels") == 0) {
            if (snd_config_get_integer(n, &v) < 0 || v <= 0 || v > 32) {
                SNDERR("thimsy_route: channels must be from 1 to 32");
                err = -EINVAL;
            } else {
                r->channels = (unsigned int)v;
            }
        } else if (strcmp(id, "format") == 0) {
            const char* s;
            if (snd_config_get_string(n, &s) < 0 || (r->format = snd_pcm_format_value(s)) == SND_PCM_FORMAT_UNKNOWN) {
                SNDERR("thimsy_route: unknown format");
                err = -EINVAL;
            }
        } else if (strcmp(id, "follow") == 0) {
            int b = snd_config_get_bool(n);
            if (b < 0) {
                SNDERR("thimsy_route: follow must be a boolean");
                err = -EINVAL;
            } else {
                r->follow = b;
            }
        } else {
            SNDERR("thimsy_route: unknown field %s", id);
            err = -EINVAL;
        }
        if (err < 0) goto fail;
    }
    if (snd_pcm_format_physical_width(r->format) <= 0) {
        err = -EINVAL;
        goto fail;
    }
    r->frame_bytes = (size_t)snd_pcm_format_physical_width(r->format) / 8 * r->channels;
    if ((size_t)snprintf(r->key_path, sizeof(r->key_path), "%s/%s", run_dir, r->key_name) >= sizeof(r->key_path)) {
        err = -ENAMETOOLONG;
        goto fail;
    }
    if (r->follow) tr_watch_open(r, run_dir);

    /* The key's card, else the conf's; the conf's when the key's cannot be opened. */
    card = tr_wanted(r);
    err = tr_open_slave(r, card, &r->slave);
    if (err < 0 && card != r->default_card) {
        SNDERR("thimsy_route: card %d: %s; using card %d", card, snd_strerror(err), r->default_card);
        tr_retry_failed(&r->retry, card, tr_now_ms());
        card = r->default_card;
        err = tr_open_slave(r, card, &r->slave);
    }
    if (err < 0) {
        r->slave = NULL;
        goto fail;
    }
    r->slave_card = card;
    r->next_check_ms = tr_now_ms() + (r->inotify_fd >= 0 ? TR_CHECK_MS : TR_POLL_MS);

    r->io.version = SND_PCM_IOPLUG_VERSION;
    r->io.name = "Thimsy route";
    r->io.callback = &tr_callback;
    r->io.private_data = r;
    r->io.mmap_rw = 0;
    r->io.poll_fd = -1;
    r->io.poll_events = POLLOUT;
#ifdef SND_PCM_IOPLUG_FLAG_BOUNDARY_WA
    r->io.flags = SND_PCM_IOPLUG_FLAG_BOUNDARY_WA;
#endif
    {
        struct pollfd pfd;
        if (snd_pcm_poll_descriptors(r->slave, &pfd, 1) == 1) {
            r->io.poll_fd = pfd.fd;
            r->io.poll_events = pfd.events;
        }
    }
    err = snd_pcm_ioplug_create(&r->io, name, stream, mode);
    if (err < 0) goto fail;
    err = tr_constraints(r);
    if (err < 0) {
        snd_pcm_ioplug_delete(&r->io); /* calls tr_close, which frees r */
        return err;
    }
    *pcmp = r->io.pcm;
    return 0;

fail:
    if (r->slave) snd_pcm_close(r->slave);
    if (r->inotify_fd >= 0) close(r->inotify_fd);
    free(r);
    return err;
}

SND_PCM_PLUGIN_SYMBOL(thimsy_route);

#pragma GCC visibility pop
