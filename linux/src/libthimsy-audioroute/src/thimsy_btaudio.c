/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-btaudio: the Bluetooth output's forwarder (AUDIO-BT; FEATURE-GAPS N-5;
 * docs/linux/DECISIONS.md CU-AUDIO-BT; linux/docs/bluetooth.md, "Bluetooth audio").
 *
 * bluez-alsa (bluealsa, profile a2dp-source) plays to Bluetooth headphones, but lets one client
 * open a device's PCM at a time, and Nano and a game keep several streams open. So the Bluetooth
 * output is a sound card of its own: snd-aloop, which D35bluetooth loads as card 7, id ThimsyBt.
 * Every stream plays into that card's dmix (20-route.conf's thimsy_card, as for every card), and
 * this program is the one client of bluealsa: it reads the loopback's capture side and writes it to
 * the PCM of the sink connected last.
 *
 *   thimsy-btaudio [--capture PCM] [--sink PCM] [--ctl CTL] [--run-dir DIR] [--key KEY]
 *
 *   --capture  the loopback's capture side (default thimsy_bt_capture, 25-bluealsa.conf)
 *   --sink     bluealsa's PCM through plug (default thimsy_bt, 25-bluealsa.conf)
 *   --ctl      bluealsa's control device, every connected device (default bluealsa)
 *   --run-dir  where the store keeps sys.* keys (default $THIMSY_RUN_DIR, else /run/thimsy/props)
 *   --key      the key it sets (default sys.thimsy.audio.a2dp)
 *
 * What it does:
 *   - It watches bluez-alsa's control device: its controls come and go with the devices' PCMs, and
 *     an A2DP control means a sink is connected (btaudio_core.h, tb_is_a2dp_element). It is told of
 *     each change through the control device's events, and counts again then; nothing is read
 *     while nothing changes. A control device without events is counted every TB_RECHECK_MS.
 *   - Once a sink is connected it opens the loopback's capture side and the sink's PCM, and sets
 *     sys.thimsy.audio.a2dp to "1" once both are open. thimsy-session's AudioCard module then gives
 *     every stream the loopback card (core/AudioRoute.h); when the key goes, the card it had.
 *   - It copies each period of the capture side to the sink. While the dmix plays nothing (every
 *     sample 0) for TB_IDLE_CLOSE_MS it closes the sink, so bluealsa can suspend the link as
 *     Android's A2DP stream suspends; the first sound opens it again (the first period or two of
 *     that sound are lost while it opens). One frame per period at most is dropped or repeated to
 *     keep the two clocks together (tb_drift).
 *   - When the sink goes (its controls removed, or its PCM fails), the key is removed and the
 *     capture side closed, so no period is read while no sink is connected.
 *   - SIGTERM (D35bluetooth stop) or SIGINT: the key is removed, everything closed, exit 0.
 *
 * Cost: nothing while no sink is connected (it sleeps in poll() on the control device). While one
 * is, one period every 20 ms: a read, a scan for silence, a write, which plug converts to the
 * codec's rate; bluealsa encodes (SBC, aptX, LDAC) in its own process. Measured on the H700 in
 * Phase 0 (TODO.md, AUDIO-BT).
 *
 * C11, MIT, no code from Nano (I5); links alsa-lib only (bluez-alsa's plugins are alsa-lib's to
 * load). Written, uncompiled (OA-36).
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "btaudio_core.h"

#define TB_MAX_FDS 16

static volatile sig_atomic_t g_stop = 0;

static void tb_on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

typedef struct {
    const char* capture_name;
    const char* sink_name;
    const char* ctl_name;
    const char* run_dir;
    const char* key;

    snd_ctl_t* ctl;
    long long ctl_retry_at;   /* when to open the control device again */
    long long recheck_at;     /* a control device without events: when to count again */

    int connected;            /* bluez-alsa shows an A2DP control */
    int published;            /* the key says "1" */
    long long open_retry_at;  /* a capture side or sink that would not open */

    snd_pcm_t* cap;
    snd_pcm_uframes_t cap_period;
    snd_pcm_t* sink;
    snd_pcm_uframes_t sink_buffer;
    long long silent_since;   /* 0: the last period was sound */

    int16_t* buf;             /* one capture period and one frame more */
    size_t buf_frames;
} tb_state;

static long long tb_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void tb_log(const char* fmt, ...) {
    va_list ap;
    fputs("thimsy-btaudio: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

/* ---- The key ------------------------------------------------------------------------------- */

static void tb_publish(tb_state* s, int on) {
    int err;
    if (s->published == on) return;
    err = tb_write_key(s->run_dir, s->key, on ? "1" : "");
    if (err < 0) {
        tb_log("cannot write %s/%s: %s", s->run_dir, s->key, strerror(-err));
        return;
    }
    s->published = on;
    tb_log("%s=%s", s->key, on ? "1" : "(removed)");
}

/* ---- The PCMs ------------------------------------------------------------------------------ */

static void tb_close_sink(tb_state* s, const char* why) {
    if (!s->sink) return;
    snd_pcm_drop(s->sink);
    snd_pcm_close(s->sink);
    s->sink = NULL;
    s->sink_buffer = 0;
    tb_log("sink closed (%s)", why);
}

static void tb_close_capture(tb_state* s) {
    if (!s->cap) return;
    snd_pcm_close(s->cap);
    s->cap = NULL;
    s->cap_period = 0;
}

static int tb_open_capture(tb_state* s) {
    snd_pcm_uframes_t buffer = 0, period = 0;
    int err = snd_pcm_open(&s->cap, s->capture_name, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
    if (err < 0) {
        s->cap = NULL;
        tb_log("capture %s: %s", s->capture_name, snd_strerror(err));
        return err;
    }
    err = snd_pcm_set_params(s->cap, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, TB_CHANNELS, TB_RATE, 0,
                             TB_CAPTURE_LATENCY_US);
    if (err >= 0) err = snd_pcm_get_params(s->cap, &buffer, &period);
    if (err >= 0 && period == 0) err = -EINVAL;
    if (err >= 0 && period + 1 > s->buf_frames) {
        int16_t* b = realloc(s->buf, (period + 1) * TB_CHANNELS * sizeof(int16_t));
        if (!b) {
            err = -ENOMEM;
        } else {
            s->buf = b;
            s->buf_frames = period + 1;
        }
    }
    if (err >= 0) err = snd_pcm_start(s->cap);
    if (err < 0) {
        tb_log("capture %s: set-up: %s", s->capture_name, snd_strerror(err));
        tb_close_capture(s);
        return err;
    }
    s->cap_period = period;
    s->silent_since = 0;
    return 0;
}

static int tb_open_sink(tb_state* s) {
    snd_pcm_uframes_t buffer = 0, period = 0;
    int err = snd_pcm_open(&s->sink, s->sink_name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
    if (err < 0) {
        s->sink = NULL;
        tb_log("sink %s: %s", s->sink_name, snd_strerror(err));
        return err;
    }
    err = snd_pcm_set_params(s->sink, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, TB_CHANNELS, TB_RATE,
                             1 /* plug resamples to the codec's rate */, TB_SINK_LATENCY_US);
    if (err >= 0) err = snd_pcm_get_params(s->sink, &buffer, &period);
    if (err < 0) {
        tb_log("sink %s: set-up: %s", s->sink_name, snd_strerror(err));
        snd_pcm_close(s->sink);
        s->sink = NULL;
        return err;
    }
    s->sink_buffer = buffer;
    tb_log("sink %s open (buffer %lu frames)", s->sink_name, (unsigned long)buffer);
    return 0;
}

/* A sink is connected: the capture side and the sink, then the key. Both must open; a failure is
 * tried again after TB_RETRY_MS. */
static void tb_start_forwarding(tb_state* s, long long now) {
    if (!s->cap && tb_open_capture(s) < 0) {
        s->open_retry_at = now + TB_RETRY_MS;
        return;
    }
    if (!s->published && !s->sink && tb_open_sink(s) < 0) {
        s->open_retry_at = now + TB_RETRY_MS;
        return;
    }
    tb_publish(s, 1);
}

static void tb_stop_forwarding(tb_state* s, const char* why) {
    tb_publish(s, 0);
    tb_close_sink(s, why);
    tb_close_capture(s);
}

/* Writes frames to the sink; waits at most TB_SINK_WAIT_TRIES times TB_SINK_WAIT_MS for room.
 * 0, or a negative error after which the sink is closed. */
static int tb_write_sink(tb_state* s, const int16_t* frames, snd_pcm_uframes_t count) {
    int waits = 0, recovers = 0;
    while (count > 0) {
        snd_pcm_sframes_t n = snd_pcm_writei(s->sink, frames, count);
        if (n > 0) {
            frames += (size_t)n * TB_CHANNELS;
            count -= (snd_pcm_uframes_t)n;
            continue;
        }
        if (n == 0 || n == -EAGAIN) {
            if (++waits > TB_SINK_WAIT_TRIES) return 0;   /* the link stalls: this period is dropped */
            snd_pcm_wait(s->sink, TB_SINK_WAIT_MS);
            continue;
        }
        if ((n == -EPIPE || n == -ESTRPIPE) && ++recovers <= 2 && snd_pcm_recover(s->sink, (int)n, 1) >= 0) continue;
        return (int)n;
    }
    return 0;
}

/* One capture period: read, skip or close on silence, keep the clocks, write. */
static void tb_forward(tb_state* s, long long now) {
    snd_pcm_sframes_t n, cap_avail, sink_avail;
    snd_pcm_uframes_t count;
    long queued = -1;
    int drift, err;

    n = snd_pcm_readi(s->cap, s->buf, s->cap_period);
    if (n == -EAGAIN || n == 0) return;
    if (n < 0) {
        if (snd_pcm_recover(s->cap, (int)n, 1) < 0 || snd_pcm_start(s->cap) < 0) {
            tb_log("capture %s: %s; opening it again", s->capture_name, snd_strerror((int)n));
            tb_close_capture(s);
            s->open_retry_at = now;
        }
        return;
    }
    count = (snd_pcm_uframes_t)n;

    if (tb_is_silent(s->buf, (size_t)count * TB_CHANNELS)) {
        if (s->silent_since == 0) s->silent_since = now;
        if (s->sink && now - s->silent_since >= TB_IDLE_CLOSE_MS) tb_close_sink(s, "nothing plays");
        if (!s->sink) return;
    } else {
        s->silent_since = 0;
        if (!s->sink) {
            if (now < s->open_retry_at || tb_open_sink(s) < 0) {
                if (now >= s->open_retry_at) s->open_retry_at = now + TB_RETRY_MS;
                return;   /* this sound is lost; the sink is tried again */
            }
        }
    }

    cap_avail = snd_pcm_avail(s->cap);
    sink_avail = snd_pcm_avail(s->sink);
    if (sink_avail >= 0 && (snd_pcm_uframes_t)sink_avail <= s->sink_buffer) {
        queued = (long)(s->sink_buffer - (snd_pcm_uframes_t)sink_avail);
    }
    drift = tb_drift(cap_avail >= 0 ? (long)cap_avail : -1, (long)s->cap_period, queued, (long)s->sink_buffer);
    if (drift < 0 && count > 1) {
        count--;   /* behind the capture side: one frame less */
    } else if (drift > 0 && count + 1 <= s->buf_frames) {
        /* the sink runs low: the last frame once more */
        memcpy(s->buf + (size_t)count * TB_CHANNELS, s->buf + (size_t)(count - 1) * TB_CHANNELS,
               TB_CHANNELS * sizeof(int16_t));
        count++;
    }

    err = tb_write_sink(s, s->buf, count);
    if (err < 0) {
        tb_log("sink %s: %s", s->sink_name, snd_strerror(err));
        tb_close_sink(s, "write failed");
        s->open_retry_at = now + TB_RETRY_MS;
    }
}

/* ---- bluez-alsa's control device ---------------------------------------------------------- */

/* The A2DP controls bluez-alsa shows now, or a negative error. */
static int tb_count_a2dp(snd_ctl_t* ctl) {
    snd_ctl_elem_list_t* list;
    unsigned int count, used, i;
    int err, found = 0;
    snd_ctl_elem_list_alloca(&list);
    if ((err = snd_ctl_elem_list(ctl, list)) < 0) return err;
    count = snd_ctl_elem_list_get_count(list);
    if (count == 0) return 0;
    if ((err = snd_ctl_elem_list_alloc_space(list, count)) < 0) return err;
    if ((err = snd_ctl_elem_list(ctl, list)) < 0) {
        snd_ctl_elem_list_free_space(list);
        return err;
    }
    used = snd_ctl_elem_list_get_used(list);
    for (i = 0; i < used; i++) {
        if (tb_is_a2dp_element(snd_ctl_elem_list_get_name(list, i))) found++;
    }
    snd_ctl_elem_list_free_space(list);
    return found;
}

static void tb_close_ctl(tb_state* s, long long now) {
    if (!s->ctl) return;
    snd_ctl_close(s->ctl);
    s->ctl = NULL;
    s->ctl_retry_at = now + TB_RETRY_MS;
}

static void tb_open_ctl(tb_state* s, long long now) {
    int err = snd_ctl_open(&s->ctl, s->ctl_name, SND_CTL_NONBLOCK);
    if (err < 0) {
        s->ctl = NULL;
        s->ctl_retry_at = now + TB_RETRY_MS;
        return;   /* bluealsa not on the bus yet: quietly, every TB_RETRY_MS */
    }
    if ((err = snd_ctl_subscribe_events(s->ctl, 1)) < 0) {
        tb_log("control %s: no events (%s): counting every %d ms", s->ctl_name, snd_strerror(err), TB_RECHECK_MS);
    }
    s->recheck_at = now + TB_RECHECK_MS;
    tb_log("control %s open", s->ctl_name);
}

/* Counts again and starts or stops forwarding. */
static void tb_recount(tb_state* s, long long now) {
    int n = s->ctl ? tb_count_a2dp(s->ctl) : 0;
    if (n < 0) {
        tb_log("control %s: %s; opening it again", s->ctl_name, snd_strerror(n));
        tb_close_ctl(s, now);
        n = 0;
    }
    if (n > 0 && !s->connected) {
        s->connected = 1;
        tb_log("an A2DP sink is connected");
        s->open_retry_at = now;
    } else if (n == 0 && s->connected) {
        s->connected = 0;
        tb_log("no A2DP sink is connected");
        tb_stop_forwarding(s, "the sink went");
    }
}

/* Reads every event waiting; 1 when there was one, -1 when the device failed. */
static int tb_drain_ctl(tb_state* s) {
    snd_ctl_event_t* ev;
    int err, any = 0;
    snd_ctl_event_alloca(&ev);
    while ((err = snd_ctl_read(s->ctl, ev)) > 0) any = 1;
    if (err < 0 && err != -EAGAIN) return -1;
    return any;
}

/* ---- The loop ------------------------------------------------------------------------------ */

static int tb_timeout(const tb_state* s, long long now, int ctl_has_fds) {
    long long due = -1;
    if (!s->ctl) due = s->ctl_retry_at;
    else if (!ctl_has_fds) due = s->recheck_at;
    if (s->connected && (!s->cap || !s->published) && (due < 0 || s->open_retry_at < due)) due = s->open_retry_at;
    if (due < 0) return -1;
    if (due <= now) return 0;
    return due - now > INT_MAX ? INT_MAX : (int)(due - now);
}

static int tb_run(tb_state* s) {
    struct pollfd fds[TB_MAX_FDS];
    while (!g_stop) {
        long long now = tb_now_ms();
        int nctl = 0, ncap = 0, ready;
        unsigned short revents = 0;

        if (!s->ctl && now >= s->ctl_retry_at) {
            tb_open_ctl(s, now);
            if (s->ctl) tb_recount(s, now);
        }
        if (s->connected && (!s->cap || !s->published) && now >= s->open_retry_at) tb_start_forwarding(s, now);

        if (s->ctl) {
            nctl = snd_ctl_poll_descriptors(s->ctl, fds, TB_MAX_FDS / 2);
            if (nctl < 0) nctl = 0;
        }
        if (s->cap) {
            ncap = snd_pcm_poll_descriptors(s->cap, fds + nctl, (unsigned int)(TB_MAX_FDS - nctl));
            if (ncap < 0) ncap = 0;
        }
        ready = poll(fds, (nfds_t)(nctl + ncap), tb_timeout(s, now, nctl > 0));
        if (g_stop) break;
        if (ready < 0 && errno != EINTR) {
            tb_log("poll: %s", strerror(errno));
            return 1;
        }
        now = tb_now_ms();

        if (s->ctl) {
            int changed = 0;
            if (nctl > 0 && ready > 0 && snd_ctl_poll_descriptors_revents(s->ctl, fds, (unsigned int)nctl, &revents) >= 0 &&
                revents) {
                int d = (revents & (POLLERR | POLLHUP | POLLNVAL)) ? -1 : tb_drain_ctl(s);
                if (d < 0) {
                    tb_log("control %s failed; opening it again", s->ctl_name);
                    tb_close_ctl(s, now);
                }
                changed = 1;
            } else if (nctl == 0 && now >= s->recheck_at) {
                s->recheck_at = now + TB_RECHECK_MS;
                changed = 1;
            }
            if (changed) tb_recount(s, now);
        }
        if (s->cap && ncap > 0 && ready > 0) {
            revents = 0;
            if (snd_pcm_poll_descriptors_revents(s->cap, fds + nctl, (unsigned int)ncap, &revents) >= 0 &&
                (revents & (POLLIN | POLLERR))) {
                if (s->published) {
                    tb_forward(s, now);
                } else {
                    /* Not routed here yet: keep the capture side drained. */
                    snd_pcm_sframes_t n = snd_pcm_readi(s->cap, s->buf, s->cap_period);
                    if (n < 0 && n != -EAGAIN) snd_pcm_recover(s->cap, (int)n, 1);
                }
            }
        }
    }
    return 0;
}

static void tb_usage(void) {
    fprintf(stderr,
            "usage: thimsy-btaudio [--capture PCM] [--sink PCM] [--ctl CTL] [--run-dir DIR] [--key KEY]\n");
}

int main(int argc, char** argv) {
    tb_state s;
    struct sigaction sa;
    const char* env_run = getenv("THIMSY_RUN_DIR");
    int i, rc;

    memset(&s, 0, sizeof(s));
    s.capture_name = TB_DEFAULT_CAPTURE;
    s.sink_name = TB_DEFAULT_SINK;
    s.ctl_name = TB_DEFAULT_CTL;
    s.run_dir = env_run && *env_run ? env_run : TB_DEFAULT_RUN_DIR;
    s.key = TB_DEFAULT_KEY;
    for (i = 1; i < argc; i++) {
        const char** slot = NULL;
        if (strcmp(argv[i], "--capture") == 0) slot = &s.capture_name;
        else if (strcmp(argv[i], "--sink") == 0) slot = &s.sink_name;
        else if (strcmp(argv[i], "--ctl") == 0) slot = &s.ctl_name;
        else if (strcmp(argv[i], "--run-dir") == 0) slot = &s.run_dir;
        else if (strcmp(argv[i], "--key") == 0) slot = &s.key;
        if (!slot || i + 1 >= argc || !argv[i + 1][0]) {
            tb_usage();
            return 2;
        }
        *slot = argv[++i];
    }
    if (!tb_valid_key(s.key)) {
        fprintf(stderr, "thimsy-btaudio: %s is not a store key\n", s.key);
        return 2;
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = tb_on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;   /* no SA_RESTART: poll() returns at once */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    /* A key a killed forwarder left says nothing about this one. */
    tb_write_key(s.run_dir, s.key, "");
    tb_log("started (capture %s, sink %s, control %s)", s.capture_name, s.sink_name, s.ctl_name);
    rc = tb_run(&s);
    tb_stop_forwarding(&s, "stopping");
    if (s.ctl) snd_ctl_close(s.ctl);
    free(s.buf);
    tb_log("stopped");
    return rc;
}
