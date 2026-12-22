/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Keep Running's re-target (parity item 19, docs/linux/design/parity-19-keep-running.md section 4;
 * DECISIONS KEEPRUN-3): a kept game draws on a display lease the session made it. While the game is
 * parked behind the home the session revokes that lease and gives the card to Nano; at the resume it
 * makes a new lease, which thimsy-stage serves on stage.sock (`lease`). The game's first call on its
 * old descriptor that fails after the thaw has the hook fetch the new lease, put it at the old
 * descriptor's number, import the game's framebuffers on it again, light the screen with the game's
 * last mode once, and repeat the call; framebuffer and mode-blob ids the game still holds are mapped
 * to the new ones from then on. The decisions here are pure; shell/retarget.c does the rest.
 */
#ifndef THIMSY_PLANE_CORE_RETARGET_H
#define THIMSY_PLANE_CORE_RETARGET_H

#include <stdint.h>

/* thimsy-stage's socket and its request (linux/src/thimsy-stage/README.md, stage.sock). */
#define TP_STAGE_SOCK_ENV "THIMSY_STAGE_SOCK"
#define TP_RETARGET_REQUEST "lease"
/* How long the game's thread waits for the stage's answer, once. */
#define TP_RETARGET_WAIT_MS 2000
/* A failed re-target is not tried again sooner (a game that keeps failing its flips). */
#define TP_RETARGET_RETRY_NS (1000LL * 1000 * 1000)

/* Old id -> new id, for the game's framebuffers and its mode blobs. */
#define TP_IDMAP_MAX 32
typedef struct {
    uint64_t from[TP_IDMAP_MAX];
    uint64_t to[TP_IDMAP_MAX];
    int n;
} tp_idmap;

void tp_idmap_clear(tp_idmap* m);
/* Adds or replaces from -> to. 0 when the map is full (nothing changes), 1 otherwise. */
int tp_idmap_put(tp_idmap* m, uint64_t from, uint64_t to);
/* The new id, or id itself when it is not mapped (0 stays 0). */
uint64_t tp_idmap_get(const tp_idmap* m, uint64_t id);
/* 1 when id is mapped. */
int tp_idmap_has(const tp_idmap* m, uint64_t id);
/* Forgets id (the game removed the object it names). */
void tp_idmap_drop(tp_idmap* m, uint64_t id);
/* Another re-target (the game kept running a second time): the kernel object `was` is now `now`. Every
 * id of old that named `was` names `now` in next; an object old does not name (made since) is known to
 * the game by its own id. */
void tp_idmap_moved(tp_idmap* next, const tp_idmap* old, uint64_t was, uint64_t now);
/* The id the game is given for a new object the kernel numbered `real`. The new lease numbers its
 * objects from the start again, so `real` can be an id the game still holds for an older object: the
 * object then gets a number of the hook's own (from TP_IDMAP_OWN on, *next_own the last one used), mapped
 * to it. `real` itself otherwise, and when the map is full. */
#define TP_IDMAP_OWN 0x70000000u
uint32_t tp_idmap_give(tp_idmap* m, uint32_t real, uint32_t* next_own);

/* 1 for the errno a lessee's KMS call fails with once its lease is revoked and its objects are gone
 * (EACCES, ENOENT, EINVAL, EPERM); 0 for every other (EBUSY: a flip still pending, EINTR, ...). */
int tp_retarget_lost(int err);

/* 1 when the stage's answer is the lease (`lease`, an optional newline); 0 for `error ...` or anything. */
int tp_retarget_answer_ok(const char* text, long len);

#endif /* THIMSY_PLANE_CORE_RETARGET_H */
