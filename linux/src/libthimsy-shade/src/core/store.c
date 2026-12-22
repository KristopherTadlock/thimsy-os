/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The store reader (shade_core.h, global-shaders.md 6.2). Parsing only: reading the files is the
 * shell's (shade_store_io.c), so this part runs on the host with no files.
 */
#include "thimsy/shade_core.h"

#include <stdlib.h>
#include <string.h>

#include "core/text.h"

static int starts_with(const char* s, const char* prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

int ts_store_key_kept(const char* key) {
    if (key == NULL) return 0;
    return starts_with(key, "persist.gammaos.shader.") || starts_with(key, "sys.thimsy.shader.") ||
           strcmp(key, "persist.gammaos.bfi.enable") == 0 || strcmp(key, "persist.gammaos.bfi.mode") == 0 ||
           strcmp(key, "persist.gammaos.bfi.black_floor") == 0 ||
           strcmp(key, "sys.gammaos.nano.launch_app") == 0 || strcmp(key, "sys.gammaos.nano.app_launched") == 0;
}

void ts_store_clear(ts_store* st) {
    st->count = 0;
    st->dropped = 0;
}

static int find(const ts_store* st, const char* key) {
    int i;
    for (i = 0; i < st->count; i++)
        if (strcmp(st->items[i].key, key) == 0) return i;
    return -1;
}

void ts_store_set(ts_store* st, const char* key, const char* value) {
    int i;
    if (!ts_store_key_kept(key)) return;
    i = find(st, key);
    if (value == NULL || value[0] == '\0') {
        if (i >= 0) {
            st->items[i] = st->items[st->count - 1];
            st->count--;
        }
        return;
    }
    if (strlen(key) >= TS_STORE_KEY_MAX || strlen(value) >= TS_STORE_VALUE_MAX) {
        st->dropped++;
        return;
    }
    if (i < 0) {
        if (st->count >= TS_STORE_MAX) {
            st->dropped++;
            return;
        }
        i = st->count++;
        ts_text_copy(st->items[i].key, TS_STORE_KEY_MAX, key);
    }
    ts_text_copy(st->items[i].value, TS_STORE_VALUE_MAX, value);
}

const char* ts_store_get(const ts_store* st, const char* key) {
    int i = find(st, key);
    return i < 0 ? NULL : st->items[i].value;
}

/* libthimsy's unescapeValue: "\\n" is a newline, "\\r" a carriage return, and a backslash before any
 * other character is that character. Returns 0 when the result does not fit. */
static int unescape(const char* s, size_t n, char* out, size_t cap) {
    size_t i, o = 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < n) {
            c = s[++i];
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
        }
        if (o + 1 >= cap) return 0;
        out[o++] = c;
    }
    out[o] = '\0';
    return 1;
}

int ts_store_parse_persist(ts_store* st, const char* text, size_t len) {
    size_t pos = 0;
    int kept = 0;
    while (pos < len) {
        const char* line = text + pos;
        size_t end = pos;
        size_t n, eq;
        while (end < len && text[end] != '\n') end++;
        n = end - pos;
        pos = end + 1;
        if (n == 0 || line[0] == '#') continue;
        for (eq = 0; eq < n && line[eq] != '='; eq++) {
        }
        if (eq == n || eq == 0) continue;
        {
            char key[TS_STORE_KEY_MAX];
            char value[TS_STORE_VALUE_MAX];
            if (eq >= sizeof(key)) continue; /* too long to be a kept key */
            memcpy(key, line, eq);
            key[eq] = '\0';
            /* Never look at a line that is not a shader key: its value is never copied. */
            if (!ts_store_key_kept(key) || strncmp(key, "persist.", 8) != 0) continue;
            if (!unescape(line + eq + 1, n - eq - 1, value, sizeof(value))) {
                st->dropped++;
                continue;
            }
            ts_store_set(st, key, value);
            kept++;
        }
    }
    return kept;
}

/* getenv returns char*, so it is not a ts_getenv_fn itself. */
static const char* env_getenv(const char* name) { return getenv(name); }

void ts_store_roots(ts_getenv_fn getenv_fn, const char** persist_file, const char** run_dir) {
    const char* p;
    const char* d;
    if (getenv_fn == NULL) getenv_fn = env_getenv;
    p = getenv_fn("THIMSY_PERSIST_FILE");
    d = getenv_fn("THIMSY_RUN_DIR");
    *persist_file = (p && *p) ? p : "/storage/.config/thimsy/persist.props";
    *run_dir = (d && *d) ? d : "/run/thimsy/props";
}
