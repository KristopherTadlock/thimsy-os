/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Thimsy's names wrapper for the libretro MAME core (arcade_controls_plan.md §15, build 44).
//
// RetroArch's Quick Menu > Controls shows, next to each button, the name the running core gives it
// with RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS; nothing else (remap files, options, cfg) can name a
// button. libretro MAME sends one fixed list ("A", "B", "X" ... for every game) in retro_init. This
// library is installed under the core's own file name and loads the unmodified core from
// thimsy-real/<the same name> beside it, forwarding every libretro call unchanged. After the core
// has loaded a game, it sends the game's names once more (RetroArch replaces the whole list on each
// call): the same names the Button Map overlay shows, from the same table (Nano's
// NanoButtonMapArcade.cpp over /system/etc/nano_xmb/buttonmap/arcade/mame.tsv), for the core's
// button profile setting and MAME's own input settings (cfg/<set>.cfg) for player 1.
//
// It sends nothing of its own, leaving the core's list, when the table is missing or malformed, the
// game is not in it, the core is not the build the table was made for (its size is not #soSize), or
// the core's list is not the generic one (an upstream core that names buttons itself wins). A second
// copy of this library (RetroArch's run-ahead second instance loads a copy of the core) refuses to
// load a game while the core is loaded by another copy, so it never shares one core's state.
//
// Only libretro.h's types are declared here (the libretro API, MIT): no RetroArch or MAME code.

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "NanoButtonMapArcade.h"

namespace arc = android::bmap::arcade;

// ---- the libretro API (libretro.h), as much as the wrapper uses ----

extern "C" {
struct retro_system_info;
struct retro_system_av_info;
struct retro_game_info {
    const char* path;
    const void* data;
    size_t size;
    const char* meta;
};
struct retro_input_descriptor {
    unsigned port, device, index, id;
    const char* description;
};
struct retro_variable {
    const char* key;
    const char* value;
};
enum retro_log_level { RETRO_LOG_DEBUG = 0, RETRO_LOG_INFO, RETRO_LOG_WARN, RETRO_LOG_ERROR };
typedef void (*retro_log_printf_t)(enum retro_log_level level, const char* fmt, ...);
struct retro_log_callback {
    retro_log_printf_t log;
};
typedef bool (*retro_environment_t)(unsigned cmd, void* data);
typedef void (*retro_video_refresh_t)(const void* data, unsigned width, unsigned height, size_t pitch);
typedef void (*retro_audio_sample_t)(int16_t left, int16_t right);
typedef size_t (*retro_audio_sample_batch_t)(const int16_t* data, size_t frames);
typedef void (*retro_input_poll_t)(void);
typedef int16_t (*retro_input_state_t)(unsigned port, unsigned device, unsigned index, unsigned id);
}

namespace {

constexpr unsigned kApiVersion = 1;                       // RETRO_API_VERSION
constexpr unsigned kEnvGetVariable = 15;                  // RETRO_ENVIRONMENT_GET_VARIABLE
constexpr unsigned kEnvSetInputDescriptors = 11;          // RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS
constexpr unsigned kEnvGetLogInterface = 27;              // RETRO_ENVIRONMENT_GET_LOG_INTERFACE
constexpr unsigned kEnvGetSaveDirectory = 31;             // RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY
constexpr unsigned kDeviceJoypad = 1, kDeviceAnalog = 5;  // RETRO_DEVICE_JOYPAD, RETRO_DEVICE_ANALOG
constexpr unsigned kMaxPorts = 8;                         // the ports libretro MAME describes
constexpr size_t kMaxDescriptors = 1024;                  // a longer list is not read

// RETRO_DEVICE_ID_JOYPAD_* -> retroPadNames' names.
const char* const kJoypadNames[16] = {"b", "y", "select", "start", "up", "down", "left", "right",
                                      "a", "x", "l", "r", "l2", "r2", "l3", "r3"};
// libretro MAME 5f5a0774's own list (libretro.cpp retro_init, input_descriptor_macro): the generic one.
const char* const kGeneric[] = {"Joy Left", "Joy Right", "Joy Up", "Joy Down", "A", "B", "X", "Y", "L", "R",
                                "Select", "Start", "L2", "L3", "R2", "R3", "Left Stick X", "Left Stick Y",
                                "Right Stick X", "Right Stick Y"};

#ifndef THIMSY_ARCADE_TABLE_DIR
#define THIMSY_ARCADE_TABLE_DIR "/system/etc/nano_xmb/buttonmap/arcade"
#endif

struct Fn {
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*init)(void);
    void (*deinit)(void);
    unsigned (*api_version)(void);
    void (*get_system_info)(struct retro_system_info*);
    void (*get_system_av_info)(struct retro_system_av_info*);
    void (*set_controller_port_device)(unsigned, unsigned);
    void (*reset)(void);
    void (*run)(void);
    size_t (*serialize_size)(void);
    bool (*serialize)(void*, size_t);
    bool (*unserialize)(const void*, size_t);
    void (*cheat_reset)(void);
    void (*cheat_set)(unsigned, bool, const char*);
    bool (*load_game)(const struct retro_game_info*);
    bool (*load_game_special)(unsigned, const struct retro_game_info*, size_t);
    void (*unload_game)(void);
    unsigned (*get_region)(void);
    void* (*get_memory_data)(unsigned);
    size_t (*get_memory_size)(unsigned);
};

// A descriptor list with its own copies of the strings: what RetroArch is given keeps its pointers
// (runloop.c stores them, copies nothing), so a list lives until another one has replaced it.
struct List {
    std::vector<std::string> text;
    std::vector<retro_input_descriptor> desc;   // ends with an all-zero entry
    void finish() {
        for (size_t i = 0; i < text.size(); i++) desc[i].description = text[i].c_str();
        desc.push_back(retro_input_descriptor{0, 0, 0, 0, nullptr});
    }
};

std::once_flag g_once;
void* g_real = nullptr;        // the core's handle, once loaded
bool g_refused = false;        // another copy of this library has the core: load no game
Fn g_fn = {};
std::string g_realPath, g_core;
retro_environment_t g_env = nullptr;
retro_log_printf_t g_log = nullptr;
std::unique_ptr<List> g_base;  // the core's own last list (copied)
std::unique_ptr<List> g_sent;  // the last list this library sent (RetroArch may hold its pointers)
std::unique_ptr<List> g_old;   // the list before it, until RetroArch has the new one
bool g_named = false;          // g_sent is the game's names (not a copy of the core's list)

void say(retro_log_level level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_log) g_log(level, "[Thimsy names] %s\n", buf);
}

std::string dirOf(const std::string& p) {
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? std::string(".") : p.substr(0, s);
}

std::string baseOf(const std::string& p) { return p.substr(p.find_last_of('/') + 1); }

// "mamearcade_libretro_android.so" -> "mamearcade" (also "_libretro.so", the Linux name).
std::string coreOf(const std::string& file) {
    for (const char* suffix : {"_libretro_android.so", "_libretro.so"}) {
        const size_t n = strlen(suffix);
        if (file.size() > n && file.compare(file.size() - n, n, suffix) == 0) return file.substr(0, file.size() - n);
    }
    return std::string();
}

template <typename T>
bool sym(const char* name, T* out) {
    *out = reinterpret_cast<T>(dlsym(g_real, name));
    return *out != nullptr;
}

void loadReal() {
    Dl_info info;
    if (!dladdr(reinterpret_cast<void*>(&loadReal), &info) || !info.dli_fname) return;
    const std::string self = info.dli_fname;
    g_realPath = dirOf(self) + "/thimsy-real/" + baseOf(self);
    g_core = coreOf(baseOf(self));
    // Another copy of this library already has the core (the same file, by any path): a second
    // dlopen would share its state. Refuse, so RetroArch runs one instance.
    if (void* other = dlopen(g_realPath.c_str(), RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD)) {
        dlclose(other);
        g_refused = true;
        return;
    }
    g_real = dlopen(g_realPath.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (!g_real) return;
    bool ok = sym("retro_set_environment", &g_fn.set_environment) &&
              sym("retro_set_video_refresh", &g_fn.set_video_refresh) &&
              sym("retro_set_audio_sample", &g_fn.set_audio_sample) &&
              sym("retro_set_audio_sample_batch", &g_fn.set_audio_sample_batch) &&
              sym("retro_set_input_poll", &g_fn.set_input_poll) && sym("retro_set_input_state", &g_fn.set_input_state) &&
              sym("retro_init", &g_fn.init) && sym("retro_deinit", &g_fn.deinit) &&
              sym("retro_api_version", &g_fn.api_version) && sym("retro_get_system_info", &g_fn.get_system_info) &&
              sym("retro_get_system_av_info", &g_fn.get_system_av_info) &&
              sym("retro_set_controller_port_device", &g_fn.set_controller_port_device) &&
              sym("retro_reset", &g_fn.reset) && sym("retro_run", &g_fn.run) &&
              sym("retro_serialize_size", &g_fn.serialize_size) && sym("retro_serialize", &g_fn.serialize) &&
              sym("retro_unserialize", &g_fn.unserialize) && sym("retro_cheat_reset", &g_fn.cheat_reset) &&
              sym("retro_cheat_set", &g_fn.cheat_set) && sym("retro_load_game", &g_fn.load_game) &&
              sym("retro_load_game_special", &g_fn.load_game_special) &&
              sym("retro_unload_game", &g_fn.unload_game) && sym("retro_get_region", &g_fn.get_region) &&
              sym("retro_get_memory_data", &g_fn.get_memory_data) &&
              sym("retro_get_memory_size", &g_fn.get_memory_size);
    if (!ok) {
        dlclose(g_real);
        g_real = nullptr;
        g_fn = Fn();
    }
}

bool real() {
    std::call_once(g_once, loadReal);
    return g_real != nullptr;
}

std::unique_ptr<List> copyList(const retro_input_descriptor* d) {
    std::unique_ptr<List> l(new List);
    for (size_t i = 0; d && d[i].description && i < kMaxDescriptors; i++) {
        l->desc.push_back(d[i]);
        l->text.push_back(d[i].description);
    }
    l->finish();
    return l;
}

bool isGeneric(const List& l) {
    if (l.text.empty()) return false;
    for (const std::string& t : l.text) {
        bool known = false;
        for (const char* g : kGeneric) known = known || t == g;
        if (!known) return false;
    }
    return true;
}

// Gives RetroArch a list: the new one first, then the one it replaced may go.
void send(std::unique_ptr<List> l) {
    if (!g_env || !l) return;
    g_env(kEnvSetInputDescriptors, l->desc.data());
    g_old = std::move(g_sent);
    g_sent = std::move(l);
    g_old.reset();
}

std::string variable(const char* key) {
    retro_variable v = {key, nullptr};
    if (g_env && g_env(kEnvGetVariable, &v) && v.value) return v.value;
    return std::string();
}

bool readSmall(const std::string& path, size_t max, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= max;
    if (ok) {
        out->resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out->size()) {
            const ssize_t r = read(fd, &(*out)[got], out->size() - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok;
}

std::string tableDir() {
#ifdef THIMSY_WRAP_TEST
    if (const char* d = getenv("THIMSY_ARCADE_TABLES")) return d;
#endif
    return THIMSY_ARCADE_TABLE_DIR;
}

// The game's names over the core's list, or nullptr (and why) when this library leaves the list alone.
std::unique_ptr<List> namesFor(const retro_game_info* info, std::string* why) {
    if (!g_base) return *why = "the core sent no list", nullptr;
    if (!isGeneric(*g_base)) return *why = "the core names its buttons itself", nullptr;
    const std::string key = info && info->path ? arc::arcadeKey(info->path) : std::string();
    const std::string table = arc::tableFor(g_core);
    if (key.empty() || table.empty()) return *why = "no set name", nullptr;
    arc::ArcadeHeader hdr;
    arc::ArcadeGame game;
    const arc::Lookup found = arc::lookupArcadeGame(tableDir() + "/" + table, key, &game, &hdr);
    if (found != arc::Lookup::kFound) return *why = key + " is not in " + table, nullptr;
    if (hdr.core != g_core) return *why = table + " is another core's", nullptr;
    struct stat st;
    if (stat(g_realPath.c_str(), &st) != 0 || hdr.soSize == 0 || (uint64_t)st.st_size != hdr.soSize)
        return *why = table + " was made for another build of the core", nullptr;
    const bool profilesOn = variable("mame_buttons_profiles") == "enabled";
    const arc::ArcadeLayout lay = arc::layoutFor(game, hdr, g_core, 1, profilesOn);
    if (!lay.ok) return *why = "no layout for " + key, nullptr;
    // Player 1's buttons as MAME's own input settings move them (default.cfg, then <set>.cfg).
    arc::ArcadeLayout p1 = lay;
    const char* save = nullptr;
    if (game.buttonsKnown && g_env && g_env(kEnvGetSaveDirectory, &save) && save && *save) {
        const std::string folder = std::string(save) + "/mame/cfg/";
        for (const std::string& system : {std::string("default"), key}) {
            std::string text;
            arc::MameCfgButtons buttons;
            if (readSmall(folder + system + ".cfg", arc::kMaxMameCfg, &text) && arc::parseMameCfg(text, system, &buttons))
                arc::applyMameCfg(buttons, &p1);
        }
    }
    const std::map<std::string, std::string> names1 = arc::retroPadNames(game, p1);
    const std::map<std::string, std::string> names = arc::retroPadNames(game, lay);
    const unsigned players = (unsigned)std::max(1, std::min(game.players, (int)kMaxPorts));
    std::unique_ptr<List> out(new List);
    for (size_t i = 0; i < g_base->desc.size() && g_base->desc[i].description; i++) {
        retro_input_descriptor d = g_base->desc[i];
        std::string text = g_base->text[i];
        const std::map<std::string, std::string>& n = d.port == 0 ? names1 : names;
        std::string pad;
        if (d.device == kDeviceJoypad && d.id < 16) pad = kJoypadNames[d.id];
        else if (d.device == kDeviceAnalog && d.index < 2 && d.id < 2) pad = std::string(d.index ? "r_" : "l_") + (d.id ? "y" : "x");
        auto it = pad.empty() ? n.end() : n.find(pad);
        if (d.port < players && it != n.end() && !it->second.empty()) text = it->second;
        out->desc.push_back(d);
        out->text.push_back(text);
    }
    out->finish();
    return out;
}

// The core's environment calls pass through; its own list is kept (and, while this library's names
// are RetroArch's, followed by them again).
bool envTrampoline(unsigned cmd, void* data) {
    if (!g_env) return false;
    if (cmd != kEnvSetInputDescriptors || !data) return g_env(cmd, data);
    g_base = copyList(static_cast<const retro_input_descriptor*>(data));
    const bool r = g_env(cmd, data);
    if (g_named) {
        std::unique_ptr<List> again(new List(*g_sent));
        again->desc.pop_back();
        again->finish();
        send(std::move(again));
    }
    return r;
}

struct Unload {
    ~Unload() {
        if (g_real) dlclose(g_real);
    }
} g_unload;

}  // namespace

#define EXPORT extern "C" __attribute__((visibility("default")))

EXPORT void retro_set_environment(retro_environment_t cb) {
    g_env = cb;
    retro_log_callback log = {nullptr};
    if (cb && cb(kEnvGetLogInterface, &log)) g_log = log.log;
    if (real()) g_fn.set_environment(envTrampoline);
}
EXPORT void retro_set_video_refresh(retro_video_refresh_t cb) {
    if (real()) g_fn.set_video_refresh(cb);
}
EXPORT void retro_set_audio_sample(retro_audio_sample_t cb) {
    if (real()) g_fn.set_audio_sample(cb);
}
EXPORT void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
    if (real()) g_fn.set_audio_sample_batch(cb);
}
EXPORT void retro_set_input_poll(retro_input_poll_t cb) {
    if (real()) g_fn.set_input_poll(cb);
}
EXPORT void retro_set_input_state(retro_input_state_t cb) {
    if (real()) g_fn.set_input_state(cb);
}
EXPORT void retro_init(void) {
    if (real()) g_fn.init();
}
EXPORT void retro_deinit(void) {
    if (real()) g_fn.deinit();
}
EXPORT unsigned retro_api_version(void) { return real() ? g_fn.api_version() : kApiVersion; }
EXPORT void retro_get_system_info(struct retro_system_info* info) {
    if (real()) {
        g_fn.get_system_info(info);
        return;
    }
    // No core to forward to: a name RetroArch can show, and no content it would load.
    struct Info {
        const char *library_name, *library_version, *valid_extensions;
        bool need_fullpath, block_extract;
    };
    Info* i = reinterpret_cast<Info*>(info);
    if (!i) return;
    memset(i, 0, sizeof(*i));
    i->library_name = "MAME";
    i->library_version = g_refused ? "(Thimsy: core in use)" : "(Thimsy: core missing)";
    i->valid_extensions = "";
    i->need_fullpath = true;
}
EXPORT void retro_get_system_av_info(struct retro_system_av_info* info) {
    if (real()) g_fn.get_system_av_info(info);
}
EXPORT void retro_set_controller_port_device(unsigned port, unsigned device) {
    if (!real()) return;
    g_fn.set_controller_port_device(port, device);
    if (g_named) {   // RetroArch may have taken another list meanwhile: say the names again
        std::unique_ptr<List> again(new List(*g_sent));
        again->desc.pop_back();
        again->finish();
        send(std::move(again));
    }
}
EXPORT void retro_reset(void) {
    if (real()) g_fn.reset();
}
EXPORT void retro_run(void) {
    if (real()) g_fn.run();
}
EXPORT size_t retro_serialize_size(void) { return real() ? g_fn.serialize_size() : 0; }
EXPORT bool retro_serialize(void* data, size_t size) { return real() && g_fn.serialize(data, size); }
EXPORT bool retro_unserialize(const void* data, size_t size) { return real() && g_fn.unserialize(data, size); }
EXPORT void retro_cheat_reset(void) {
    if (real()) g_fn.cheat_reset();
}
EXPORT void retro_cheat_set(unsigned index, bool enabled, const char* code) {
    if (real()) g_fn.cheat_set(index, enabled, code);
}
EXPORT bool retro_load_game(const struct retro_game_info* game) {
    if (!real()) {
        say(RETRO_LOG_ERROR, g_refused ? "the core is in use by another instance" : "no core at %s", g_realPath.c_str());
        return false;
    }
    if (!g_fn.load_game(game)) return false;
    std::string why;
    std::unique_ptr<List> names = namesFor(game, &why);
    if (names) {
        send(std::move(names));
        g_named = true;
        say(RETRO_LOG_INFO, "button names for %s", game && game->path ? baseOf(game->path).c_str() : "?");
    } else {
        say(RETRO_LOG_INFO, "the core's own button names: %s", why.c_str());
        if (g_named && g_base) {   // an earlier game's names are RetroArch's: give back the core's list
            std::unique_ptr<List> base(new List(*g_base));
            base->desc.pop_back();
            base->finish();
            send(std::move(base));
        }
        g_named = false;
    }
    return true;
}
EXPORT bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
    return real() && g_fn.load_game_special(type, info, num);
}
EXPORT void retro_unload_game(void) {
    if (real()) g_fn.unload_game();
}
EXPORT unsigned retro_get_region(void) { return real() ? g_fn.get_region() : 0; }
EXPORT void* retro_get_memory_data(unsigned id) { return real() ? g_fn.get_memory_data(id) : nullptr; }
EXPORT size_t retro_get_memory_size(unsigned id) { return real() ? g_fn.get_memory_size(id) : 0; }
