/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Nano's keyboard over a game (KEYBOARD; docs/linux/DECISIONS.md CU-KEYBOARD): the client side of
 * nano-144's keyboard bridge, the one Nano Keyboard uses on Android (nano/NanoMenuOverlay.cpp,
 * overlayOskPoll). Pure: the shell (shell/osk.c) reads and writes the store's keys and the files,
 * and passes their values and the time in here. Internal.
 *
 * The bridge, as Nano runs it on both builds:
 *   the client writes the field's text to <dir>/nano_osk_in.txt and sets the run keys
 *     sys.gammaos.nano.osk_type text|password, then
 *     sys.gammaos.nano.osk_req <id>, which Nano takes (clears) when it opens its keyboard;
 *   sys.gammaos.nano.osk_abort <id> withdraws it (Nano closes and answers cancel);
 *   Nano answers sys.gammaos.nano.osk_done ok:<id> with the text in <dir>/nano_osk_out.txt, or
 *     cancel:<id>. While its keyboard is up it also streams a text field (never a password) to
 *     <dir>/nano_osk_live.txt, which this client does not read.
 * Nano never opens a request while its own menu is up or a launch is pending, and it answers a
 * request whose id is "ime-" and a CLOCK_MONOTONIC time in ms older than 2.5 s with a cancel. Nano
 * Keyboard stops waiting for one that Nano has not taken after 3 s; this client does the same.
 *
 * Once Nano took a request its keyboard is up for as long as the user types, so that phase has no
 * time limit. What ends it without an answer is the overlay itself going away (killed, or
 * restarted by the stage): the new overlay knows nothing of the request and never answers it. The
 * hook sees that as overlay.sock closing and says so with tp_osk_lost; the next poll then gives
 * the request up. Without that link (no THIMSY_OVERLAY_SOCK) the open phase still waits for the
 * game to withdraw it.
 */
#ifndef THIMSY_PLANE_CORE_OSK_H
#define THIMSY_PLANE_CORE_OSK_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TP_OSK_KEY_TYPE "sys.gammaos.nano.osk_type"
#define TP_OSK_KEY_HINT "sys.gammaos.nano.osk_hint"
#define TP_OSK_KEY_REQ "sys.gammaos.nano.osk_req"
#define TP_OSK_KEY_ABORT "sys.gammaos.nano.osk_abort"
#define TP_OSK_KEY_DONE "sys.gammaos.nano.osk_done"
#define TP_OSK_IN_FILE "nano_osk_in.txt"
#define TP_OSK_OUT_FILE "nano_osk_out.txt"
#define TP_OSK_LIVE_FILE "nano_osk_live.txt"

/* How long a request may wait for Nano to take it: Nano Keyboard's 3 s. */
#define TP_OSK_TAKE_MS 3000
/* An id: "ime-" and up to 20 digits. */
#define TP_OSK_ID_MAX 32

typedef enum {
    TP_OSK_IDLE = 0, /* nothing asked */
    TP_OSK_ASKED,    /* osk_req set, Nano has not taken it */
    TP_OSK_OPEN      /* Nano took it: its keyboard is up for us */
} tp_osk_phase;

typedef struct {
    tp_osk_phase phase;
    char id[TP_OSK_ID_MAX];
    long long asked_ms;
    long long last_id_ms; /* the time in the last id, so the next is later */
    int lost;             /* the overlay went away with this request out (tp_osk_lost) */
} tp_osk;

/* What a poll found. */
typedef enum {
    TP_OSK_WAIT = 0, /* still up (or still asked) */
    TP_OSK_COMMIT,   /* Nano answered ok: read the out file */
    TP_OSK_CANCEL,   /* Nano answered cancel */
    TP_OSK_GIVE_UP   /* Nano did not take it in TP_OSK_TAKE_MS, or the overlay that took it went
                        away: withdraw it */
} tp_osk_step;

/* The request id for a request made at now_ms (CLOCK_MONOTONIC, ms): "ime-<now_ms>", as Nano
 * Keyboard's, so Nano drops one that waited too long. A later request in the same millisecond gets
 * a later time, so two ids are never equal. */
void tp_osk_begin(tp_osk* o, long long now_ms);

/* One poll while a request is out: req is osk_req's value, done osk_done's (empty when unset).
 * Moves ASKED to OPEN once Nano took the request. COMMIT, CANCEL and GIVE_UP end the request (the
 * phase is IDLE after them); WAIT in the IDLE phase too, when nothing was asked. */
tp_osk_step tp_osk_advance(tp_osk* o, const char* req, const char* done, long long now_ms);

/* The overlay went away (the hook's overlay.sock closed) while a request is out. If Nano had taken
 * the request, its keyboard went with it and no answer will come: the next tp_osk_advance gives it
 * up (after one last look at osk_done, for an answer written just before). A request Nano had not
 * taken stays asked: the overlay the stage starts again may take it within TP_OSK_TAKE_MS. Nothing
 * when no request is out. */
void tp_osk_lost(tp_osk* o);

/* The request withdrawn (the game's text input stopped): IDLE again. 1 when one was out, so the
 * shell writes osk_abort with the id it had. */
int tp_osk_withdraw(tp_osk* o, char* id_out, size_t id_cap);

/* 1 when done is "<verdict>:<id>". */
int tp_osk_done_is(const char* done, const char* verdict, const char* id);

/* "text" or "password" for Nano's osk_type. */
const char* tp_osk_type_name(int password);

/* The length of the longest prefix of s[0, len) that stops at a NUL, fits in cap - 1 bytes and
 * ends with a whole UTF-8 character (a sequence cut short at the end, here or by the reader, is
 * left out). */
size_t tp_osk_fit(const char* s, size_t len, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_CORE_OSK_H */
