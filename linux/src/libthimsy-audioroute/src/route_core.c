/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "route_core.h"

#include <limits.h>
#include <poll.h>
#include <stdio.h>

int tr_card_parse(const char* text, size_t len) {
    size_t b = 0, e = len;
    if (!text) return -1;
    while (b < e && (unsigned char)text[b] <= ' ') b++;
    while (e > b && (unsigned char)text[e - 1] <= ' ') e--;
    if (e - b != 1) return -1;
    if (text[b] < '0' || text[b] > '0' + TR_CARD_MAX) return -1;
    return text[b] - '0';
}

int tr_slave_name(char* out, size_t size, const char* prefix, int card) {
    int n;
    if (!out || size == 0) return -1;
    out[0] = '\0';
    if (!prefix || card < 0) return -1;
    n = snprintf(out, size, "%s%d", prefix, card);
    if (n < 0 || (size_t)n >= size) {
        out[0] = '\0';
        return -1;
    }
    return 0;
}

unsigned long tr_queued(unsigned long slave_buffer, long slave_avail) {
    if (slave_avail < 0 || (unsigned long)slave_avail >= slave_buffer) return 0;
    return slave_buffer - (unsigned long)slave_avail;
}

unsigned long tr_hw_pointer(unsigned long appl, unsigned long queued, unsigned long buffer, unsigned long wrap) {
    if (wrap == 0) return 0;
    if (queued > buffer) queued = buffer;
    if (queued > wrap) queued = wrap;
    appl %= wrap;
    return appl >= queued ? appl - queued : appl + wrap - queued;
}

unsigned long tr_boundary(unsigned long buffer) {
    unsigned long b = buffer;
    if (b == 0) return 0;
    while (b * 2 <= (unsigned long)LONG_MAX - buffer) b *= 2;
    return b;
}

unsigned short tr_poll_events(unsigned short revents, int slave_lost) {
    if (!slave_lost || !(revents & (POLLERR | POLLNVAL | POLLHUP))) return revents;
    return POLLOUT;
}

unsigned long tr_restart_level(unsigned long start_threshold, unsigned long avail_min, unsigned long buffer) {
    unsigned long level = buffer / 2;
    if (start_threshold < level) level = start_threshold;
    if (avail_min >= buffer) return 1;
    if (buffer - avail_min < level) level = buffer - avail_min;
    return level ? level : 1;
}

int tr_due(long long now_ms, long long* next_ms, long long interval_ms) {
    if (now_ms < *next_ms) return 0;
    *next_ms = now_ms + interval_ms;
    return 1;
}

void tr_retry_failed(tr_retry* t, int card, long long now_ms) {
    if (t->card != card) t->failures = 0;
    t->card = card;
    if (t->failures <= TR_RETRY_MAX) t->failures++;
    t->next_ms = t->failures > TR_RETRY_MAX ? -1 : now_ms + ((long long)TR_RETRY_MS << (t->failures - 1));
}

int tr_retry_due(const tr_retry* t, long long now_ms) {
    return t->failures > 0 && t->next_ms >= 0 && now_ms >= t->next_ms;
}

int tr_retry_may(const tr_retry* t, int card, long long now_ms) {
    return t->failures == 0 || t->card != card || tr_retry_due(t, now_ms);
}
