/*
 * Copyright (C) 2026 The Thimsy OS Project
 * SPDX-License-Identifier: Apache-2.0
 */

/* A stand-in for libretro MAME in wrap_test: the 25 libretro exports, each counting its calls
 * (fake_calls), returning values the test knows, and in retro_init the descriptor list libretro MAME
 * 5f5a0774 sends (libretro.cpp input_descriptor_macro, ports 0-7). FAKE_CORE_NAMES=1 in the
 * environment makes it send a list with its own names, as an upstream core that names buttons would. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

struct retro_input_descriptor {
    unsigned port, device, index, id;
    const char* description;
};
struct retro_game_info {
    const char* path;
    const void* data;
    size_t size;
    const char* meta;
};
struct retro_system_info {
    const char *library_name, *library_version, *valid_extensions;
    bool need_fullpath, block_extract;
};
typedef bool (*retro_environment_t)(unsigned cmd, void* data);

enum { F_SET_ENV, F_VIDEO, F_SAMPLE, F_BATCH, F_POLL, F_STATE, F_INIT, F_DEINIT, F_API, F_INFO, F_AV, F_PORT,
       F_RESET, F_RUN, F_SSIZE, F_SER, F_UNSER, F_CHEAT_RESET, F_CHEAT_SET, F_LOAD, F_LOAD_SPECIAL, F_UNLOAD,
       F_REGION, F_MEM_DATA, F_MEM_SIZE, F_COUNT };
static int calls[F_COUNT];
static retro_environment_t env;
static char memory[16];

EXPORT const int* fake_calls(void) { return calls; }

#define D(c, dev, idx, id, s) {c, dev, idx, id, s}
#define PORT(c) \
    D(c, 1, 0, 6, "Joy Left"), D(c, 1, 0, 7, "Joy Right"), D(c, 1, 0, 4, "Joy Up"), D(c, 1, 0, 5, "Joy Down"), \
    D(c, 1, 0, 8, "A"), D(c, 1, 0, 0, "B"), D(c, 1, 0, 9, "X"), D(c, 1, 0, 1, "Y"), D(c, 1, 0, 10, "L"), \
    D(c, 1, 0, 11, "R"), D(c, 1, 0, 2, "Select"), D(c, 1, 0, 3, "Start"), D(c, 1, 0, 12, "L2"), \
    D(c, 1, 0, 14, "L3"), D(c, 1, 0, 13, "R2"), D(c, 1, 0, 15, "R3"), D(c, 5, 0, 0, "Left Stick X"), \
    D(c, 5, 0, 1, "Left Stick Y"), D(c, 5, 1, 0, "Right Stick X"), D(c, 5, 1, 1, "Right Stick Y"),

EXPORT void retro_set_environment(retro_environment_t cb) { calls[F_SET_ENV]++; env = cb; }
EXPORT void retro_set_video_refresh(void* cb) { (void)cb; calls[F_VIDEO]++; }
EXPORT void retro_set_audio_sample(void* cb) { (void)cb; calls[F_SAMPLE]++; }
EXPORT void retro_set_audio_sample_batch(void* cb) { (void)cb; calls[F_BATCH]++; }
EXPORT void retro_set_input_poll(void* cb) { (void)cb; calls[F_POLL]++; }
EXPORT void retro_set_input_state(void* cb) { (void)cb; calls[F_STATE]++; }
EXPORT void retro_init(void) {
    calls[F_INIT]++;
    struct retro_input_descriptor generic[] = {PORT(0) PORT(1) PORT(2) PORT(3) PORT(4) PORT(5) PORT(6) PORT(7) {0, 0, 0, 0, NULL}};
    struct retro_input_descriptor named[] = {D(0, 1, 0, 0, "Kick"), D(0, 1, 0, 8, "Punch"), {0, 0, 0, 0, NULL}};
    const char* n = getenv("FAKE_CORE_NAMES");
    if (env) env(11, n && *n == '1' ? named : generic);   /* RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS */
}
EXPORT void retro_deinit(void) { calls[F_DEINIT]++; }
EXPORT unsigned retro_api_version(void) { calls[F_API]++; return 1; }
EXPORT void retro_get_system_info(struct retro_system_info* info) {
    calls[F_INFO]++;
    memset(info, 0, sizeof(*info));
    info->library_name = "MAME";
    info->library_version = "0.289 (fake)";
    info->valid_extensions = "zip|7z";
    info->need_fullpath = true;
}
EXPORT void retro_get_system_av_info(void* info) { (void)info; calls[F_AV]++; }
EXPORT void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; calls[F_PORT]++; }
EXPORT void retro_reset(void) { calls[F_RESET]++; }
EXPORT void retro_run(void) { calls[F_RUN]++; }
EXPORT size_t retro_serialize_size(void) { calls[F_SSIZE]++; return 1234; }
EXPORT bool retro_serialize(void* data, size_t size) { (void)data; calls[F_SER]++; return size == 1234; }
EXPORT bool retro_unserialize(const void* data, size_t size) { (void)data; calls[F_UNSER]++; return size == 1234; }
EXPORT void retro_cheat_reset(void) { calls[F_CHEAT_RESET]++; }
EXPORT void retro_cheat_set(unsigned i, bool on, const char* code) { (void)i; (void)on; (void)code; calls[F_CHEAT_SET]++; }
EXPORT bool retro_load_game(const struct retro_game_info* game) {
    calls[F_LOAD]++;
    return game && game->path && !strstr(game->path, "fail");
}
EXPORT bool retro_load_game_special(unsigned t, const struct retro_game_info* g, size_t n) {
    (void)t; (void)g; (void)n;
    calls[F_LOAD_SPECIAL]++;
    return false;
}
EXPORT void retro_unload_game(void) { calls[F_UNLOAD]++; }
EXPORT unsigned retro_get_region(void) { calls[F_REGION]++; return 7; }
EXPORT void* retro_get_memory_data(unsigned id) { (void)id; calls[F_MEM_DATA]++; return memory; }
EXPORT size_t retro_get_memory_size(unsigned id) { (void)id; calls[F_MEM_SIZE]++; return sizeof(memory); }
