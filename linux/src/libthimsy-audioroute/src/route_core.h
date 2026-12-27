/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The routing PCM's pure decisions (no alsa-lib), so `make check` tests them on any host: the card
 * the key names, the slave's name, the hardware pointer the plugin reports, when it looks at the key
 * again, when it tries a card again that could not be opened, and what the application's poll is
 * told. pcm_thimsy_route.c is the alsa-lib side.
 */
#ifndef THIMSY_ROUTE_CORE_H
#define THIMSY_ROUTE_CORE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The highest card 20-route.conf gives a dmix ipc_key (thimsy.dmix_ipc_key.0 to .7). */
#define TR_CARD_MAX 7
/* How often a stream that writes looks at the key's directory watch (an inotify read that
 * normally finds nothing), and how often it reads the key itself when there is no watch. */
#define TR_CHECK_MS 100
#define TR_POLL_MS 1000
/* A card the stream could not move to is tried again after 1, 2, 4, 8 and 16 s, then no more until
 * the key changes or the application prepares the stream. */
#define TR_RETRY_MS 1000
#define TR_RETRY_MAX 5
/* The key thimsy-session's AudioCard module writes, and where the store keeps sys.* keys. */
#define TR_DEFAULT_KEY "sys.thimsy.audio.card"
#define TR_DEFAULT_RUN_DIR "/run/thimsy/props"
/* The slave a card gets: 20-route.conf's per-card dmix. */
#define TR_DEFAULT_PREFIX "thimsy_card:CARD="

/* The card a key's value names: one digit from 0 to TR_CARD_MAX, blanks (bytes <= ' ') around it
 * ignored. -1 for anything else: empty (the key unset), a card id, a card out of range. */
int tr_card_parse(const char* text, size_t len);

/* "<prefix><card>" into out. 0, or -1 when it does not fit (out is then ""). */
int tr_slave_name(char* out, size_t size, const char* prefix, int card);

/* The frames the slave still holds: its buffer less what it can take. 0 when it reports more room
 * than its buffer (or an error, which the caller handles first). */
unsigned long tr_queued(unsigned long slave_buffer, long slave_avail);

/* The plugin's hardware pointer: the application pointer less what the slave still holds (at most
 * the plugin's own buffer), in [0, wrap). wrap is the PCM's boundary when the plugin reports
 * positions up to it (SND_PCM_IOPLUG_FLAG_BOUNDARY_WA), else its buffer size. */
unsigned long tr_hw_pointer(unsigned long appl, unsigned long queued, unsigned long buffer, unsigned long wrap);

/* alsa-lib's boundary for a buffer size: the buffer doubled while twice it stays at or under
 * LONG_MAX less the buffer (pcm.c's snd_pcm_hw_params). For a plugin that never saw its sw params. */
unsigned long tr_boundary(unsigned long buffer);

/* What an application that waits on the slave is told. slave_lost: the slave underran, was suspended
 * or is gone, so it reports POLLERR and holds nothing. The next write makes it good again, so that
 * is told as room to write (POLLOUT). alsa-lib would make POLLERR an I/O error, as the stream itself
 * still runs, and a player ends its sound on one. Any other events pass unchanged. */
unsigned short tr_poll_events(unsigned short revents, int slave_lost);

/* How many frames a slave that lost what it held (an underrun, a pause, a card change) gets before it
 * is started again while the stream runs. Started on the first write it would hold one write only,
 * and a program that writes once a video frame underran again at the next late one. The program's own
 * start threshold, but at most half the buffer (as it may be "never" or a full buffer), and never so
 * many that a program could wait for avail_min frames of room with the slave still stopped. */
unsigned long tr_restart_level(unsigned long start_threshold, unsigned long avail_min, unsigned long buffer);

/* A slave below that level is started anyway after this: the last short piece of a sound. */
#define TR_RESTART_MS 50

/* Rate limit: 1 when now has reached *next, which then moves interval ms on; else 0. */
int tr_due(long long now_ms, long long* next_ms, long long interval_ms);

/* The card the stream could not move to. All zero: none. */
typedef struct {
    int card;
    int failures;      /* in a row, for this card; 0: none waits */
    long long next_ms; /* when it is tried again; -1: not by itself */
} tr_retry;

/* Moving to card failed at now_ms. */
void tr_retry_failed(tr_retry* t, int card, long long now_ms);
/* 1 when the card that failed is to be tried again now. */
int tr_retry_due(const tr_retry* t, long long now_ms);
/* 1 when moving to card may be tried now: it did not just fail, or its time has come. */
int tr_retry_may(const tr_retry* t, int card, long long now_ms);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_ROUTE_CORE_H */
