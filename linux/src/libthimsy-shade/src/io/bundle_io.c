/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Reading a bundle folder (shade_gl.h): the manifest, each pass's source and each LUT. No GL.
 */
#define _POSIX_C_SOURCE 200809L

#include "thimsy/shade_gl.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/text.h"
#include "io/bundle_internal.h"

char* ts_read_file(const char* path, long max_bytes, size_t* len_out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    char* buf;
    size_t got = 0;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > max_bytes) {
        close(fd);
        errno = EFBIG; /* not ENOENT: the file is there but unusable */
        return NULL;
    }
    buf = (char*)malloc((size_t)st.st_size + 1);
    if (buf == NULL) {
        close(fd);
        errno = ENOMEM;
        return NULL;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { /* a card pulled out, or a file cut short meanwhile: never half a file */
            const int e = r < 0 ? errno : EIO;
            free(buf);
            close(fd);
            errno = e;
            return NULL;
        }
        got += (size_t)r;
    }
    close(fd);
    buf[got] = '\0';
    if (len_out) *len_out = got;
    return buf;
}

static int join_path(char* out, size_t cap, const char* dir, const char* name) {
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

/* Reads pass i's source for one slot from file into b. 1 when read. */
static int load_source(ts_bundle* b, const char* dir, int pass, int slot, const char* file) {
    char path[1024];
    if (!join_path(path, sizeof(path), dir, file)) return 0;
    b->sources[pass * TS_SOURCE_SLOTS + slot] = ts_read_file(path, SB_MAX_SOURCE_BYTES, NULL);
    return b->sources[pass * TS_SOURCE_SLOTS + slot] != NULL;
}

ts_bundle* ts_bundle_load_ex(const char* dir, gs_status* status, char* err, size_t err_len) {
    ts_bundle* b;
    char path[1024];
    char* text;
    size_t len = 0, lut_bytes = 0;
    int i;
    gs_status local;
    const sb_manifest* m;
    if (status == NULL) status = &local;
    *status = GS_STATUS_PARSE_FAIL;
    if (err && err_len) err[0] = '\0';
    b = (ts_bundle*)calloc(1, sizeof(*b));
    if (b == NULL) {
        if (err) snprintf(err, err_len, "out of memory");
        return NULL;
    }
    if (!ts_text_copy(b->dir, sizeof(b->dir), dir) || !join_path(path, sizeof(path), dir, "manifest")) {
        if (err) snprintf(err, err_len, "bundle path too long");
        free(b);
        return NULL;
    }
    text = ts_read_file(path, SB_MAX_SOURCE_BYTES, &len);
    if (text == NULL) {
        if (err) snprintf(err, err_len, "cannot read %s", path);
        free(b);
        return NULL;
    }
    if (!ts_manifest_parse_ex(text, len, &b->manifest, status, err, err_len)) {
        free(text);
        free(b);
        return NULL;
    }
    free(text);
    m = &b->manifest.sb;
    for (i = 0; i < m->pass_count; i++) {
        const sb_pass* p = &m->passes[i];
        if (m->format < 2) {
            if (!load_source(b, dir, i, 0, p->file)) {
                if (err) snprintf(err, err_len, "cannot read pass %d's %s", i, p->file);
                ts_bundle_free(b);
                *status = GS_STATUS_PARSE_FAIL;
                return NULL;
            }
            continue;
        }
        {
            /* Format 2: <stem>.es100.glsl, .es300.glsl, .es310.glsl, as the pass line lists them. */
            static const unsigned kBits[TS_SOURCE_SLOTS] = {SB_VARIANT_ES100, SB_VARIANT_ES300, SB_VARIANT_ES310};
            int slot;
            for (slot = 0; slot < TS_SOURCE_SLOTS; slot++) {
                char file[SB_FILE_MAX + 16];
                if (!(p->variants & kBits[slot])) continue;
                if (sb_variant_file(p->file, kBits[slot], 0, file, sizeof(file)) >= (int)sizeof(file) ||
                    !load_source(b, dir, i, slot, file)) {
                    if (err) snprintf(err, err_len, "cannot read pass %d's %s variant", i, sb_variant_name(kBits[slot]));
                    ts_bundle_free(b);
                    *status = GS_STATUS_PARSE_FAIL;
                    return NULL;
                }
            }
        }
    }
    for (i = 0; i < m->lut_count; i++) {
        const sb_lut* l = &m->luts[i];
        size_t want = (size_t)l->width * (size_t)l->height * 4;
        size_t got = 0;
        lut_bytes += want;
        if (lut_bytes > SB_MAX_BUNDLE_BYTES) { /* refused before it is read into the game's memory */
            if (err) snprintf(err, err_len, "the textures are over %u MB", SB_MAX_BUNDLE_BYTES >> 20);
            ts_bundle_free(b);
            *status = GS_STATUS_PARSE_FAIL;
            return NULL;
        }
        if (!join_path(path, sizeof(path), dir, l->file) ||
            (b->luts[i] = (unsigned char*)ts_read_file(path, (long)want, &got)) == NULL || got != want) {
            if (err) snprintf(err, err_len, "lut %s: %s is not %dx%d RGBA8", l->name, l->file, l->width, l->height);
            ts_bundle_free(b);
            *status = GS_STATUS_PARSE_FAIL;
            return NULL;
        }
    }
    *status = GS_STATUS_OK;
    return b;
}

ts_bundle* ts_bundle_load(const char* dir, char* err, size_t err_len) { return ts_bundle_load_ex(dir, NULL, err, err_len); }

void ts_bundle_free(ts_bundle* b) {
    int i;
    if (b == NULL) return;
    for (i = 0; i < TS_MAX_PASSES * TS_SOURCE_SLOTS; i++) free(b->sources[i]);
    for (i = 0; i < TS_MAX_LUTS; i++) free(b->luts[i]);
    free(b);
}

const ts_manifest* ts_bundle_manifest(const ts_bundle* b) { return &b->manifest; }

const char* ts_bundle_loaded_dir(const ts_bundle* b) { return b->dir; }
