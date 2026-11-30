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

/* Files a bundle may hold: a source is at most 1 MiB, a LUT at most 64 MiB. */
#define SOURCE_MAX (1L << 20)
#define LUT_MAX (64L << 20)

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
        if (r <= 0) break;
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

ts_bundle* ts_bundle_load(const char* dir, char* err, size_t err_len) {
    ts_bundle* b;
    char path[1024];
    char* text;
    size_t len = 0;
    int i;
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
    text = ts_read_file(path, SOURCE_MAX, &len);
    if (text == NULL) {
        if (err) snprintf(err, err_len, "cannot read %s", path);
        free(b);
        return NULL;
    }
    if (!ts_manifest_parse(text, len, &b->manifest, err, err_len)) {
        free(text);
        free(b);
        return NULL;
    }
    free(text);
    for (i = 0; i < b->manifest.pass_count; i++) {
        if (!join_path(path, sizeof(path), dir, b->manifest.passes[i].file) ||
            (b->sources[i] = ts_read_file(path, SOURCE_MAX, NULL)) == NULL) {
            if (err) snprintf(err, err_len, "cannot read pass %d's %s", i, b->manifest.passes[i].file);
            ts_bundle_free(b);
            return NULL;
        }
    }
    for (i = 0; i < b->manifest.lut_count; i++) {
        const ts_lut* l = &b->manifest.luts[i];
        size_t want = (size_t)l->width * (size_t)l->height * 4;
        size_t got = 0;
        if (!join_path(path, sizeof(path), dir, l->file) || (b->luts[i] = ts_read_file(path, LUT_MAX, &got)) == NULL ||
            got != want) {
            if (err) snprintf(err, err_len, "lut %s: %s is not %dx%d RGBA8", l->name, l->file, l->width, l->height);
            ts_bundle_free(b);
            return NULL;
        }
    }
    return b;
}

void ts_bundle_free(ts_bundle* b) {
    int i;
    if (b == NULL) return;
    for (i = 0; i < TS_MAX_PASSES; i++) free(b->sources[i]);
    for (i = 0; i < TS_MAX_LUTS; i++) free(b->luts[i]);
    free(b);
}

const ts_manifest* ts_bundle_manifest(const ts_bundle* b) { return &b->manifest; }

const char* ts_bundle_dir(const ts_bundle* b) { return b->dir; }
