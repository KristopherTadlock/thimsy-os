/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-btaudio's decisions without alsa-lib (AUDIO-BT; docs/linux/DECISIONS.md CU-AUDIO-BT), so
 * `make check` tests them on any host: which bluez-alsa controls mean "a sink is connected", when a
 * period is silence, how the forwarder keeps the two clocks together, and the store key it writes.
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
/* The key thimsy-session's AudioCard module watches (core/AudioRoute.h, kKeyBtAudio). */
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
/* Retries: bluez-alsa's control device or a PCM that would not open. */
#define TB_RETRY_MS 2000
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
