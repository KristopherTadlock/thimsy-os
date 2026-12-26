/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Reading the store's files into a ts_store (global-shaders.md 6.2). The hook reads them itself,
 * so a shader keeps running, and the toggle keeps turning it off, while nano --overlay is down.
 */
#ifndef THIMSY_SHADE_STORE_H
#define THIMSY_SHADE_STORE_H

#include "thimsy/shade_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The sys.* keys the runner reads, one file each under the run folder. */
extern const char* const ts_store_sys_keys[];

/* Clears st, then reads persist_file (the shader keys only) and each of ts_store_sys_keys from
 * run_dir. A missing file is no error (its keys are unset). Returns 0 only when persist_file
 * exists but cannot be read, or when the process has no file descriptor or memory left to read a
 * sys.* key: st is then not what the store says. */
int ts_store_load(ts_store* st, const char* persist_file, const char* run_dir);

/* GammaShader/.shader_params as text (NUL-terminated, at most 64 KiB), or NULL when absent. The
 * folder is Nano's /data/media/0/GammaShader, which the Linux root links (path-roots.json). Free
 * the result with free(). */
#define TS_SHADER_DIR "/data/media/0/GammaShader"
char* ts_read_param_file(const char* shader_dir, size_t* len_out);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_STORE_H */
