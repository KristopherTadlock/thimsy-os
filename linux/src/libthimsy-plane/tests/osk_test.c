/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Nano's keyboard over a game (make check): the bridge's client decisions (core/osk.c) and the
 * hook's API over a temporary store (shell/osk.c), with the test playing Nano's side of
 * overlayOskPoll (nano/NanoMenuOverlay.cpp): it takes a request by clearing osk_req and answers in
 * osk_done and the out file. libc only.
 */
#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/osk.h"
#include "shell/osk.h"
#include "thimsy/plane.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        s_tests++;                                               \
        if (!(cond)) {                                           \
            s_failed++;                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
        }                                                        \
    } while (0)

static char s_run[256], s_osk[256];
static long long s_now = 5000;

static long long fake_now(void) { return s_now; }

/* ---- Nano's side ------------------------------------------------------------------------------- */

static void path_of(char* out, size_t cap, const char* dir, const char* name) { snprintf(out, cap, "%s/%s", dir, name); }

static int read_text(const char* dir, const char* name, char* out, size_t cap) {
    char p[600];
    FILE* f;
    size_t n;
    path_of(p, sizeof(p), dir, name);
    out[0] = '\0';
    f = fopen(p, "rb");
    if (!f) return 0;
    n = fread(out, 1, cap - 1, f);
    out[n] = '\0';
    fclose(f);
    return 1;
}

static void write_text(const char* dir, const char* name, const char* text) {
    char p[600];
    FILE* f;
    path_of(p, sizeof(p), dir, name);
    f = fopen(p, "wb");
    if (!f) {
        perror(p);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static void remove_in(const char* dir, const char* name) {
    char p[600];
    path_of(p, sizeof(p), dir, name);
    unlink(p);
}

static int exists(const char* dir, const char* name) {
    char p[600];
    path_of(p, sizeof(p), dir, name);
    return access(p, F_OK) == 0;
}

static mode_t mode_of(const char* dir, const char* name) {
    char p[600];
    struct stat st;
    path_of(p, sizeof(p), dir, name);
    return stat(p, &st) == 0 ? (st.st_mode & 07777) : 0;
}

static int no_temps(const char* dir) {
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "ls -A '%s' | grep -q '\\.tmp\\.'", dir);
    return system(cmd) != 0;
}

/* Nano takes the request (overlayOskPoll's "consume the edge"): the id it took. */
static void nano_take(char* id, size_t cap) {
    read_text(s_osk, TP_OSK_KEY_REQ, id, cap);
    remove_in(s_osk, TP_OSK_KEY_REQ);
}

static void clean_store(void) {
    const char* keys[] = {TP_OSK_KEY_TYPE, TP_OSK_KEY_HINT, TP_OSK_KEY_REQ, TP_OSK_KEY_ABORT, TP_OSK_KEY_DONE};
    size_t i;
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) remove_in(s_osk, keys[i]);
    remove_in(s_osk, TP_OSK_IN_FILE);
    remove_in(s_osk, TP_OSK_OUT_FILE);
    remove_in(s_osk, TP_OSK_LIVE_FILE);
}

/* None of the bridge's three texts is left: each may be a password. */
static int no_texts(void) {
    return !exists(s_osk, TP_OSK_IN_FILE) && !exists(s_osk, TP_OSK_OUT_FILE) && !exists(s_osk, TP_OSK_LIVE_FILE);
}

/* ---- The core ---------------------------------------------------------------------------------- */

static void test_core(void) {
    tp_osk o;
    char id[TP_OSK_ID_MAX];
    memset(&o, 0, sizeof(o));

    CHECK(tp_osk_advance(&o, "", "", 0) == TP_OSK_WAIT && o.phase == TP_OSK_IDLE, "idle polls wait");
    tp_osk_begin(&o, 1234);
    CHECK(strcmp(o.id, "ime-1234") == 0, "id %s", o.id);
    CHECK(o.phase == TP_OSK_ASKED, "asked");
    tp_osk_withdraw(&o, NULL, 0);
    tp_osk_begin(&o, 1234);
    CHECK(strcmp(o.id, "ime-1235") == 0, "a second id in the same ms is later: %s", o.id);
    tp_osk_begin(&o, 1000);
    CHECK(strcmp(o.id, "ime-1236") == 0, "never earlier: %s", o.id);
    CHECK(o.asked_ms == 1000, "asked at the real time");

    /* Not taken: wait until 3 s, then give up. */
    CHECK(tp_osk_advance(&o, "ime-1236", "", 3999) == TP_OSK_WAIT, "waits under 3 s");
    CHECK(tp_osk_advance(&o, "ime-1236", "", 4000) == TP_OSK_GIVE_UP, "gives up at 3 s");
    CHECK(o.phase == TP_OSK_IDLE && o.id[0] == '\0', "idle after giving up");

    /* Taken, then answered. */
    tp_osk_begin(&o, 10000);
    CHECK(tp_osk_advance(&o, "", "", 10050) == TP_OSK_WAIT && o.phase == TP_OSK_OPEN, "taken");
    CHECK(tp_osk_advance(&o, "", "", 99999) == TP_OSK_WAIT, "no time limit once up");
    CHECK(tp_osk_advance(&o, "", "ok:ime-999", 99999) == TP_OSK_WAIT, "another id's answer is not ours");
    CHECK(tp_osk_advance(&o, "", "ok:ime-10000", 99999) == TP_OSK_COMMIT, "ok");
    CHECK(o.phase == TP_OSK_IDLE, "idle after ok");

    /* The overlay went away with its keyboard up for us: given up at the next poll. */
    tp_osk_begin(&o, 11000);
    CHECK(tp_osk_advance(&o, "", "", 11050) == TP_OSK_WAIT && o.phase == TP_OSK_OPEN, "taken");
    tp_osk_lost(&o);
    CHECK(tp_osk_advance(&o, "", "", 11100) == TP_OSK_GIVE_UP, "the overlay is gone: given up");
    CHECK(o.phase == TP_OSK_IDLE && o.id[0] == '\0' && !o.lost, "idle after the overlay went");
    /* Taken, and the overlay gone before the poll that would have seen it taken. */
    tp_osk_begin(&o, 12000);
    tp_osk_lost(&o);
    CHECK(tp_osk_advance(&o, "", "", 12050) == TP_OSK_GIVE_UP, "taken, then gone, between two polls");
    /* An answer written just before the overlay went still counts. */
    tp_osk_begin(&o, 13000);
    CHECK(tp_osk_advance(&o, "", "", 13050) == TP_OSK_WAIT, "taken");
    tp_osk_lost(&o);
    CHECK(tp_osk_advance(&o, "", "ok:ime-13000", 13100) == TP_OSK_COMMIT, "the last answer is read first");
    /* Gone before it took the request: still asked, for the overlay started in its place. */
    tp_osk_begin(&o, 14000);
    tp_osk_lost(&o);
    CHECK(tp_osk_advance(&o, "ime-14000", "", 14050) == TP_OSK_WAIT && o.phase == TP_OSK_ASKED && !o.lost,
          "not taken: the next overlay may take it");
    CHECK(tp_osk_advance(&o, "", "", 15000) == TP_OSK_WAIT && o.phase == TP_OSK_OPEN, "the next overlay took it");
    CHECK(tp_osk_advance(&o, "", "", 99999) == TP_OSK_WAIT, "and its keyboard has no time limit");
    CHECK(tp_osk_advance(&o, "", "cancel:ime-14000", 99999) == TP_OSK_CANCEL, "until it answers");
    tp_osk_begin(&o, 16000);
    tp_osk_lost(&o);
    CHECK(tp_osk_advance(&o, "ime-16000", "", 19000) == TP_OSK_GIVE_UP, "not taken by anyone in 3 s: given up as before");
    /* Nothing out: nothing to lose, and the next request starts clean. */
    tp_osk_lost(&o);
    CHECK(o.phase == TP_OSK_IDLE && !o.lost, "no request, nothing lost");
    tp_osk_begin(&o, 17000);
    CHECK(tp_osk_advance(&o, "", "", 17050) == TP_OSK_WAIT && o.phase == TP_OSK_OPEN, "a later request is not lost");
    tp_osk_withdraw(&o, NULL, 0);

    /* Answered before it was seen taken (a request Nano dropped as withdrawn or too old). */
    tp_osk_begin(&o, 20000);
    CHECK(tp_osk_advance(&o, "", "cancel:ime-20000", 20010) == TP_OSK_CANCEL, "cancel at once");

    /* Withdrawn. */
    tp_osk_begin(&o, 30000);
    CHECK(tp_osk_withdraw(&o, id, sizeof(id)) == 1 && strcmp(id, "ime-30000") == 0, "withdraw gives the id");
    CHECK(tp_osk_withdraw(&o, id, sizeof(id)) == 0 && id[0] == '\0', "nothing to withdraw");

    CHECK(tp_osk_done_is("ok:ime-1", "ok", "ime-1"), "done_is");
    CHECK(!tp_osk_done_is("ok:ime-12", "ok", "ime-1"), "done_is whole id");
    CHECK(!tp_osk_done_is("okk:ime-1", "ok", "ime-1"), "done_is verdict");
    CHECK(!tp_osk_done_is("cancel:", "cancel", ""), "done_is empty id");
    CHECK(strcmp(tp_osk_type_name(0), "text") == 0 && strcmp(tp_osk_type_name(1), "password") == 0, "types");

    /* UTF-8 cuts: "aé€" is 61 c3a9 e282ac. */
    {
        const char* s = "a\xc3\xa9\xe2\x82\xac";
        CHECK(tp_osk_fit(s, 6, 100) == 6, "fits");
        CHECK(tp_osk_fit(s, 6, 7) == 6, "exactly");
        CHECK(tp_osk_fit(s, 6, 6) == 3, "the euro sign is not cut: %zu", tp_osk_fit(s, 6, 6));
        CHECK(tp_osk_fit(s, 6, 4) == 3, "after the e acute");
        CHECK(tp_osk_fit(s, 6, 3) == 1, "the e acute is not cut");
        CHECK(tp_osk_fit(s, 6, 1) == 0, "room for the NUL only");
        CHECK(tp_osk_fit("ab\0cd", 5, 10) == 2, "stops at a NUL");
        CHECK(tp_osk_fit(s, 5, 100) == 3, "a sequence the reader cut short is left out");
        CHECK(tp_osk_fit(s, 2, 100) == 1, "a lone lead byte is left out");
        CHECK(tp_osk_fit("\xf0\x9f\x98\x80", 4, 100) == 4, "a four-byte character");
        CHECK(tp_osk_fit("\xf0\x9f\x98\x80", 4, 4) == 0, "a four-byte character cut");
    }
}

/* ---- The hook's API ---------------------------------------------------------------------------- */

static void test_commit(void) {
    char v[128], id[64], text[64];
    clean_store();
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "nothing asked");
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    CHECK(read_text(s_osk, TP_OSK_IN_FILE, v, sizeof(v)) && v[0] == '\0', "the in file is empty: SDL has no field text");
    CHECK(!exists(s_osk, "sys.gammaos.nano.osk_dir"), "the folder is not named: Nano knows it");
    CHECK(mode_of(s_osk, TP_OSK_IN_FILE) == 0660, "the prefill is the group's: %o", (unsigned)mode_of(s_osk, TP_OSK_IN_FILE));
    CHECK(read_text(s_osk, TP_OSK_KEY_TYPE, v, sizeof(v)) && strcmp(v, "text") == 0, "osk_type %s", v);
    CHECK(read_text(s_osk, TP_OSK_KEY_REQ, v, sizeof(v)) && strncmp(v, "ime-", 4) == 0, "osk_req %s", v);
    CHECK(!exists(s_osk, TP_OSK_KEY_HINT), "no hint");
    CHECK(mode_of(s_osk, TP_OSK_KEY_REQ) == 0660, "a run key's mode %o", (unsigned)mode_of(s_osk, TP_OSK_KEY_REQ));
    CHECK(no_temps(s_osk), "no temporary files left");

    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 0, "a second request waits for the first to end");
    CHECK(read_text(s_osk, TP_OSK_KEY_REQ, id, sizeof(id)) && strcmp(id, v) == 0, "same id");
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "waiting");

    nano_take(id, sizeof(id));
    s_now += 60000; /* the user takes a minute */
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "up");

    write_text(s_osk, TP_OSK_OUT_FILE, "h\xc3\xa9llo world");
    snprintf(v, sizeof(v), "ok:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_COMMIT, "committed");
    CHECK(strcmp(text, "h\xc3\xa9llo world") == 0, "text %s", text);
    CHECK(no_texts(), "the texts are removed");
    CHECK(!exists(s_osk, TP_OSK_KEY_DONE), "osk_done is cleared");
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "down");

    /* A commit longer than the caller's buffer is cut on a character. */
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD) == 1, "asked for a password");
    CHECK(read_text(s_osk, TP_OSK_KEY_TYPE, v, sizeof(v)) && strcmp(v, "password") == 0, "osk_type %s", v);
    nano_take(id, sizeof(id));
    write_text(s_osk, TP_OSK_OUT_FILE, "ab\xc3\xa9");
    snprintf(v, sizeof(v), "ok:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, 4) == THIMSY_PLANE_OSK_COMMIT && strcmp(text, "ab") == 0, "cut to %s", text);
}

static void test_prefill(void) {
    char v[128], id[64], text[64];
    char big[9000];
    clean_store();
    /* The field's text goes in the in file, as Android's apps write it for Nano. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "https://example.com/\xc3\xa9") == 1, "asked");
    CHECK(read_text(s_osk, TP_OSK_IN_FILE, v, sizeof(v)) && strcmp(v, "https://example.com/\xc3\xa9") == 0,
          "prefill %s", v);
    /* Asked again while out: refused, and the request's text is unchanged. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "other") == 0, "not asked again");
    CHECK(read_text(s_osk, TP_OSK_IN_FILE, v, sizeof(v)) && strcmp(v, "https://example.com/\xc3\xa9") == 0,
          "unchanged %s", v);
    nano_take(id, sizeof(id));
    snprintf(v, sizeof(v), "cancel:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "cancelled");
    /* NULL opens it empty, as thimsy_plane_osk_open does. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, NULL) == 1, "asked empty");
    CHECK(read_text(s_osk, TP_OSK_IN_FILE, v, sizeof(v)) && v[0] == '\0', "empty prefill");
    nano_take(id, sizeof(id));
    snprintf(v, sizeof(v), "cancel:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "cancelled");
    /* Past 8 KB the text is cut on a character. */
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    big[8191] = '\xc3';
    big[8192] = '\xa9';
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, big) == 1, "asked long");
    {
        char path[600];
        struct stat st;
        path_of(path, sizeof(path), s_osk, TP_OSK_IN_FILE);
        CHECK(stat(path, &st) == 0 && st.st_size == 8191, "cut to %lld bytes", (long long)st.st_size);
    }
    nano_take(id, sizeof(id));
    snprintf(v, sizeof(v), "cancel:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "cancelled");
}

static void test_cancel_and_close(void) {
    char v[128], id[64], text[64];
    clean_store();

    /* The user backs out. */
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    nano_take(id, sizeof(id));
    snprintf(v, sizeof(v), "cancel:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "cancelled");
    CHECK(text[0] == '\0', "no text");
    CHECK(!exists(s_osk, TP_OSK_KEY_DONE), "osk_done is cleared");

    /* The game stops its text input while the keyboard is up: osk_abort names the request. */
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    nano_take(id, sizeof(id));
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "up");
    thimsy_plane_osk_close();
    CHECK(read_text(s_osk, TP_OSK_KEY_ABORT, v, sizeof(v)) && strcmp(v, id) == 0, "osk_abort %s", v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "down");
    thimsy_plane_osk_close(); /* nothing to withdraw */

    /* Stopped before Nano took it: the request is cleared too. */
    remove_in(s_osk, TP_OSK_KEY_ABORT);
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    read_text(s_osk, TP_OSK_KEY_REQ, id, sizeof(id));
    thimsy_plane_osk_close();
    CHECK(!exists(s_osk, TP_OSK_KEY_REQ), "osk_req cleared");
    CHECK(read_text(s_osk, TP_OSK_KEY_ABORT, v, sizeof(v)) && strcmp(v, id) == 0, "osk_abort %s", v);
}

static void test_give_up(void) {
    char v[128], id[64], text[64];
    clean_store();
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    read_text(s_osk, TP_OSK_KEY_REQ, id, sizeof(id));
    s_now += 2999;
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "waits");
    s_now += 1;
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "Nano never took it: given up");
    CHECK(read_text(s_osk, TP_OSK_KEY_ABORT, v, sizeof(v)) && strcmp(v, id) == 0, "osk_abort %s", v);
    CHECK(!exists(s_osk, TP_OSK_KEY_REQ), "osk_req cleared");
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "down");
}

/* The overlay exits, or is restarted by the stage, with its keyboard up: no answer will come, so
 * the hook's link (overlay.sock closing) ends the request and the game can ask again. */
static void test_overlay_lost(void) {
    char v[128], id[64], id2[64], text[64];
    clean_store();
    tp_osk_overlay_lost(); /* nothing asked: nothing happens */
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "nothing asked");

    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    nano_take(id, sizeof(id));
    s_now += 60000;
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "up, for as long as the user types");
    tp_osk_overlay_lost();
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL, "the overlay went: cancelled");
    CHECK(text[0] == '\0', "no text");
    CHECK(read_text(s_osk, TP_OSK_KEY_ABORT, v, sizeof(v)) && strcmp(v, id) == 0, "osk_abort %s", v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_NONE, "down");

    /* The game asks again, and the overlay started in its place answers. */
    s_now += 1000;
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked again");
    nano_take(id2, sizeof(id2));
    CHECK(strcmp(id, id2) != 0, "a new request");
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "up again");
    write_text(s_osk, TP_OSK_OUT_FILE, "again");
    snprintf(v, sizeof(v), "ok:%s", id2);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_COMMIT && strcmp(text, "again") == 0, "committed");

    /* Gone before it took the request: the request stays for the next overlay, within the 3 s. */
    remove_in(s_osk, TP_OSK_KEY_ABORT);
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "asked");
    tp_osk_overlay_lost();
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "not taken yet: still asked");
    CHECK(exists(s_osk, TP_OSK_KEY_REQ) && !exists(s_osk, TP_OSK_KEY_ABORT), "the request stands");
    nano_take(id, sizeof(id));
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "the next overlay took it");
    thimsy_plane_osk_close();
}

static void test_unwritable_folder(void) {
    char bad[300];
    snprintf(bad, sizeof(bad), "%s/missing/osk", s_run);
    setenv("THIMSY_OSK_DIR", bad, 1);
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 0, "no folder: not asked");
    CHECK(thimsy_plane_osk_poll(NULL, 0) == THIMSY_PLANE_OSK_NONE, "nothing up");
    setenv("THIMSY_OSK_DIR", s_osk, 1);
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_TEXT) == 1, "a failed request does not stop the next");
    thimsy_plane_osk_close();
}

/* The browser's address prompt is up when a page puts the focus in its password field: the field is
 * told no, so it neither polls the prompt's request nor closes it, and the prompt gets its answer. */
static void test_one_asker_at_a_time(void) {
    char v[128], id[64], text[64];
    clean_store();
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "https://example.com/") == 1, "the prompt asked");
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD) == 0, "not while it is asked");
    nano_take(id, sizeof(id));
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN, "up");
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD) == 0, "nor while it is up");
    CHECK(read_text(s_osk, TP_OSK_KEY_TYPE, v, sizeof(v)) && strcmp(v, "text") == 0, "osk_type %s", v);
    CHECK(!exists(s_osk, TP_OSK_KEY_REQ) && !exists(s_osk, TP_OSK_KEY_ABORT), "Nano is asked nothing new");
    write_text(s_osk, TP_OSK_OUT_FILE, "example.org");
    snprintf(v, sizeof(v), "ok:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_COMMIT && strcmp(text, "example.org") == 0,
          "the prompt's answer: %s", text);
    CHECK(thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD) == 1, "the field may ask now");
    CHECK(read_text(s_osk, TP_OSK_KEY_TYPE, v, sizeof(v)) && strcmp(v, "password") == 0, "osk_type %s", v);
    thimsy_plane_osk_close();
}

/* A game that was killed with the keyboard up leaves its answer, its label and its texts: the next
 * request is not answered by them, and no text outlives its request, however that ends. */
static void test_leftovers(void) {
    char v[128], id[64], text[64];
    clean_store();
    write_text(s_osk, TP_OSK_KEY_DONE, "ok:ime-1");
    write_text(s_osk, TP_OSK_KEY_ABORT, "ime-1");
    write_text(s_osk, TP_OSK_KEY_HINT, "Old label");
    write_text(s_osk, TP_OSK_OUT_FILE, "old password");
    write_text(s_osk, TP_OSK_LIVE_FILE, "old passw");
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "new") == 1, "asked");
    CHECK(!exists(s_osk, TP_OSK_OUT_FILE) && !exists(s_osk, TP_OSK_LIVE_FILE), "the old texts are gone");
    CHECK(!exists(s_osk, TP_OSK_KEY_HINT), "the old label is gone");
    CHECK(read_text(s_osk, TP_OSK_IN_FILE, v, sizeof(v)) && strcmp(v, "new") == 0, "prefill %s", v);
    nano_take(id, sizeof(id));
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_SHOWN && text[0] == '\0',
          "the old answer is not this request's");

    /* Cancelled. */
    snprintf(v, sizeof(v), "cancel:%s", id);
    write_text(s_osk, TP_OSK_KEY_DONE, v);
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL && no_texts(),
          "cancelled: no text left");
    /* Withdrawn. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "field") == 1, "asked");
    thimsy_plane_osk_close();
    CHECK(no_texts(), "withdrawn: no text left");
    /* Never taken. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "field") == 1, "asked");
    s_now += 3000;
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL && no_texts(), "given up: no text left");
    /* The overlay killed in the middle of typing. */
    CHECK(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "field") == 1, "asked");
    nano_take(id, sizeof(id));
    write_text(s_osk, TP_OSK_LIVE_FILE, "field and mo");
    tp_osk_overlay_lost();
    CHECK(thimsy_plane_osk_poll(text, sizeof(text)) == THIMSY_PLANE_OSK_CANCEL && no_texts(),
          "overlay gone: no text left");
}

/* The game quits with the keyboard up: the library's destructor withdraws the request. */
static void test_exit_with_it_up(void) {
    char v[128];
    int st = -1;
    pid_t pid;
    clean_store();
    fflush(NULL);
    pid = fork();
    if (pid == 0) exit(thimsy_plane_osk_open_text(THIMSY_PLANE_OSK_TEXT, "field") == 1 ? 0 : 1);
    CHECK(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0, "the game asked and quit");
    CHECK(!exists(s_osk, TP_OSK_KEY_REQ), "osk_req cleared");
    CHECK(read_text(s_osk, TP_OSK_KEY_ABORT, v, sizeof(v)) && strncmp(v, "ime-", 4) == 0, "osk_abort %s", v);
    CHECK(no_texts(), "no text left");
}

/* The property store is not the game's to write (ROOT-ORDERS-4): nothing of the bridge lands there. */
static void test_the_store_is_left_alone(void) {
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "test -z \"$(ls -A '%s')\"", s_run);
    CHECK(system(cmd) == 0, "the store's folder is empty");
}

int main(void) {
    char base[] = "/tmp/tp-osk-XXXXXX";
    char cmd[300];
    if (!mkdtemp(base)) {
        perror("mkdtemp");
        return 2;
    }
    snprintf(s_run, sizeof(s_run), "%s/props", base);
    snprintf(s_osk, sizeof(s_osk), "%s/osk", base); /* made by the first open */
    mkdir(s_run, 0770);
    setenv("THIMSY_RUN_DIR", s_run, 1);
    setenv("THIMSY_OSK_DIR", s_osk, 1);
    tp_osk_set_clock(fake_now);

    test_core();
    test_commit();
    test_prefill();
    test_cancel_and_close();
    test_give_up();
    test_overlay_lost();
    test_unwritable_folder();
    test_one_asker_at_a_time();
    test_leftovers();
    test_exit_with_it_up();
    test_the_store_is_left_alone();

    CHECK(mode_of(base, "osk") == 0700, "the bridge's folder is the game's own: %o", (unsigned)mode_of(base, "osk"));
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", base);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", base);
    printf("osk_test: %d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
