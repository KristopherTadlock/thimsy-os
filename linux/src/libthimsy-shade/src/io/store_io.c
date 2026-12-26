/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#define _POSIX_C_SOURCE 200809L

#include "thimsy/shade_store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/bundle_internal.h"

const char* const ts_store_sys_keys[] = {"sys.thimsy.shader.bundle", "sys.thimsy.game.package",
                                         "sys.gammaos.nano.app_launched", NULL};

/* persist.props is small (a few KiB); 1 MiB is far above any real one. */
#define PERSIST_MAX (1L << 20)

int ts_store_load(ts_store* st, const char* persist_file, const char* run_dir) {
    size_t len = 0;
    char* text;
    int ok = 1;
    int i;
    ts_store_clear(st);
    text = ts_read_file(persist_file, PERSIST_MAX, &len);
    if (text) {
        ts_store_parse_persist(st, text, len);
        /* The file also holds keys that are not the runner's (the scraper account among them):
         * wipe the copy before freeing it. */
        memset(text, 0, len);
        free(text);
    } else if (errno != ENOENT) {
        ok = 0;
    }
    for (i = 0; ts_store_sys_keys[i]; i++) {
        char path[1024];
        char* v;
        int n = snprintf(path, sizeof(path), "%s/%s", run_dir, ts_store_sys_keys[i]);
        if (n <= 0 || (size_t)n >= sizeof(path)) continue;
        v = ts_read_file(path, TS_STORE_VALUE_MAX - 1, NULL);
        if (v) {
            ts_store_set(st, ts_store_sys_keys[i], v);
            free(v);
        } else if (errno == EMFILE || errno == ENFILE || errno == ENOMEM) {
            ok = 0; /* it may be there: not the same as a key that is not set */
        }
    }
    return ok;
}

char* ts_read_param_file(const char* shader_dir, size_t* len_out) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/.shader_params", shader_dir ? shader_dir : TS_SHADER_DIR);
    if (n <= 0 || (size_t)n >= sizeof(path)) return NULL;
    return ts_read_file(path, 64L << 10, len_out);
}
