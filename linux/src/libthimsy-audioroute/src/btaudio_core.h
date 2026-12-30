/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-btaudio's decisions without alsa-lib (AUDIO-BT; docs/linux/DECISIONS.md CU-AUDIO-BT), so
 * `make check` tests them on any host: which bluez-alsa controls mean "a sink is connected" and which
 * one is new, when a period is silence, when the sound goes to the sink and when back to the wired
 * card, how the forwarder keeps the two clocks together, and the store key it writes.
 * thimsy_btaudio.c is the alsa-lib side.
 */
#ifndef THIMSY_BTAUDIO_CORE_H
#define THIMSY_BTAUDIO_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The names /etc/alsa/conf.d/25-bluealsa.conf defines, and bluez-alsa's own control device (every
 * connected device, controls added and removed as profiles connect: its "dynamic" mode). */
#define TB_DEFAULT_CAPTURE "thimsy_bt_capture"
#define TB_DEFAULT_SINK "thimsy_bt"
#define TB_DEFAULT_CTL "bluealsa"
/* The key thimsy-session's AudioCard module watches (core/audio_route.rs, KEY_BT_AUDIO). */
#define TB_DEFAULT_KEY "sys.thimsy.audio.a2dp"
#define TB_DEFAULT_RUN_DIR "/run/thimsy/props"

/* What every card's dmix plays (20-route.conf's thimsy_card), so the loopback's capture side too. */
#define TB_RATE 48000
#define TB_CHANNELS 2
/* The capture side's latency: its period is a quarter of it (alsa-lib's snd_pcm_set_params), 20 ms,
 * so the forwarder wakes 50 times a second while a sink is connected, and never otherwise. */
#define TB_CAPTURE_LATENCY_US 80000
/* The buffer asked of bluez-alsa's PCM (through plug, which converts to the codec's rate). */
#define TB_SINK_LATENCY_US 100000
/* Silence this long closes the sink, so bluealsa can suspend the link, as Android's A2DP stream
 * suspends when nothing plays. The first sound after it opens the sink again. */
#define TB_IDLE_CLOSE_MS 3000
/* Retries: bluez-alsa's control device, a PCM that would not open, the key's file. */
#define TB_RETRY_MS 2000
/* A sink that failed is tried again this soon at first, for TB_LOST_MS; then every TB_RETRY_MS. */
#define TB_REOPEN_MS 250
/* A sink that would not open, or took no sound, for this long: the sound goes back to the wired
 * card, so a game is never silent for as long as bluez-alsa still lists the sink. */
#define TB_LOST_MS 3000
/* A sink that failed must take sound (or silence) this long before the sound goes to it again. */
#define TB_SETTLE_MS 1000
/* A control device that gives no poll descriptors (no events) is counted again this often. */
#define TB_RECHECK_MS 5000
/* A blocked write to the sink waits at most this long, this many times, before the period is
 * dropped (a link that stalls never holds the forwarder). */
#define TB_SINK_WAIT_MS 500
#define TB_SINK_WAIT_TRIES 2

/* 1 when a control element of bluez-alsa's control device belongs to an A2DP PCM: its name holds
 * "A2DP" (bluez-alsa names a device's controls "<alias> A2DP ..."; thimsy-btaudio's bluealsa runs
 * the a2dp-source profile only, so every one is a sink's). 0 otherwise, NULL included. */
int tb_is_a2dp_element(const char* name);

/* The sinks bluez-alsa shows, one entry for each device: its control's name up to the last "A2DP" and
 * the control's index, which tells two devices with one name apart. A device's volume and its switch
 * are one entry. */
#define TB_MAX_SINKS 16
#define TB_SINK_ID 64
typedef struct {
    int count;
    char id[TB_MAX_SINKS][TB_SINK_ID];
} tb_sinks;

/* Adds a control's device; not an A2DP control, or already there: nothing. */
void tb_sinks_add(tb_sinks* set, const char* name, unsigned int idx);

/* 1 when now has a sink that was has not: one was connected since. */
int tb_sinks_fresh(const tb_sinks* was, const tb_sinks* now);

/* 1 when a sink was connected or one went: the sound may be on another one, with a volume of its own. */
int tb_sinks_changed(const tb_sinks* was, const tb_sinks* now);

/* Where the sound goes. The key follows one rule: it says "1" while the sink is open and takes what
 * is written, or is closed only because nothing plays. A sink in trouble keeps the sound for
 * TB_LOST_MS (a short gap in the link moves nothing), then the wired card has it until the sink has
 * worked for TB_SETTLE_MS again. Times are monotonic milliseconds. */
typedef struct {
    int connected;            /* bluez-alsa shows a sink */
    int up;                   /* both PCMs are open, or the sink is closed because nothing plays */
    int routed;               /* what the key should say */
    long long up_since;       /* open, and taking sound, since */
    long long failing_since;  /* in trouble since; -1: not */
    long long retry_at;       /* while not up: when to open again */
} tb_link;

void tb_link_init(tb_link* l);
/* A sink was connected, the first or another one: open the one connected last, now. */
void tb_link_connected(tb_link* l, long long now);
/* No sink is connected. */
void tb_link_gone(tb_link* l);
/* Both PCMs are open. */
void tb_link_opened(tb_link* l, long long now);
/* A PCM would not open, or failed: it is closed now, and retry_at says when to try again. */
void tb_link_failed(tb_link* l, long long now);
/* The sink is open and took nothing for as long as a write waits (out of range, for example). */
void tb_link_stalled(tb_link* l, long long now);
/* 1 when the PCMs are to be opened now. */
int tb_link_open_due(const tb_link* l, long long now);
/* What the key should say now: 1 or 0. Keeps it in routed. */
int tb_link_route(tb_link* l, long long now);

/* 1 when every sample is 0: what the dmix plays while no stream writes. */
int tb_is_silent(const int16_t* samples, size_t count);

/* Keeps the two clocks together (the loopback's timer and bluez-alsa's link), one frame per period
 * at most: -1 drops a frame when the capture side has fallen behind (more than two periods wait to
 * be read); +1 repeats one when the sink runs low (under a quarter of its buffer queued); else 0.
 * Values under 0 mean "unknown" and count as nothing to do. */
int tb_drift(long capture_avail, long capture_period, long sink_queued, long sink_buffer);

/* A store key name the forwarder may write: not empty, under 128 bytes, no '/', not starting with
 * '.' (the store's temporary files). */
int tb_valid_key(const char* key);

/* "<dir>/<key>" and "<dir>/.<key>.tmp.<pid>" (the store's own temporary name, which watchers skip).
 * 0, or -1 when a name does not fit or the key is not valid (both are then ""). */
int tb_key_paths(char* path, size_t path_size, char* tmp, size_t tmp_size, const char* dir, const char* key,
                 long pid);

/* Writes value as the store writes a sys.* key: the value alone (no newline) into a temporary file,
 * mode 0644, renamed over the key's file; an empty value removes the file. 0, or -errno. */
int tb_write_key(const char* dir, const char* key, const char* value);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_BTAUDIO_CORE_H */
