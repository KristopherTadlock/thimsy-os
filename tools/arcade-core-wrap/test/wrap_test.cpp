/*
 * Copyright (C) 2026 The Thimsy OS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// The names wrapper (wrap.cpp) on the host, against fake_core.c, with a fake frontend that keeps
// the descriptor list as RetroArch 1.22.2 does (runloop.c: the pointers, the whole list replaced on
// each call). Each case installs its own copy of the wrapper and of the core, as
// <dir>/mamearcade_libretro_android.so and <dir>/thimsy-real/mamearcade_libretro_android.so.
//
//   wrap_test WRAPPER.so FAKE_CORE.so MAME_TSV
//
// MAME_TSV is the shipped table (mods/buttonmap-arcade/mame.tsv); the test writes copies of it with
// #soSize set to the fake core's size (and a wrong one). Exits 1 when a check fails.

#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>

namespace {

int g_failures = 0, g_checks = 0;

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_EQ(want, got) checkEq((want), (got), __LINE__)

void check(bool ok, const char* what, int line) {
    g_checks++;
    if (!ok) {
        g_failures++;
        fprintf(stderr, "wrap_test.cpp:%d: check failed: %s\n", line, what);
    }
}

void checkEq(const std::string& want, const std::string& got, int line) {
    g_checks++;
    if (want != got) {
        g_failures++;
        fprintf(stderr, "wrap_test.cpp:%d: want \"%s\", got \"%s\"\n", line, want.c_str(), got.c_str());
    }
}

struct Desc {
    unsigned port, device, index, id;
    const char* description;
};
struct GameInfo {
    const char* path;
    const void* data;
    size_t size;
    const char* meta;
};
struct SysInfo {
    const char *library_name, *library_version, *valid_extensions;
    bool need_fullpath, block_extract;
};
struct Var {
    const char* key;
    const char* value;
};
typedef bool (*Env)(unsigned, void*);

// ---- the frontend ----

using Key = std::tuple<unsigned, unsigned, unsigned, unsigned>;   // port, device, index, id
std::map<Key, const char*> g_desc;   // RetroArch keeps the core's pointers
int g_descCalls = 0;
std::string g_profiles = "disabled", g_saveDir;

void frontendLog(int, const char* fmt, ...) {
    if (!getenv("VERBOSE")) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

bool frontendEnv(unsigned cmd, void* data) {
    switch (cmd) {
        case 11: {   // SET_INPUT_DESCRIPTORS
            g_descCalls++;
            g_desc.clear();
            for (const Desc* d = static_cast<const Desc*>(data); d->description; d++)
                g_desc[Key(d->port, d->device, d->index, d->id)] = d->description;
            return true;
        }
        case 15: {   // GET_VARIABLE
            Var* v = static_cast<Var*>(data);
            if (strcmp(v->key, "mame_buttons_profiles") != 0) return false;
            v->value = g_profiles.c_str();
            return true;
        }
        case 27:   // GET_LOG_INTERFACE
            *static_cast<void**>(data) = reinterpret_cast<void*>(&frontendLog);
            return true;
        case 31:   // GET_SAVE_DIRECTORY
            *static_cast<const char**>(data) = g_saveDir.c_str();
            return true;
        default:
            return false;
    }
}

// RetroPad ids (libretro.h RETRO_DEVICE_ID_JOYPAD_*).
enum { B = 0, Y = 1, SELECT = 2, START = 3, UP = 4, DOWN = 5, LEFT = 6, RIGHT = 7, A = 8, X = 9, L = 10, R = 11,
       L2 = 12, R2 = 13, L3 = 14, R3 = 15 };

std::string pad(unsigned port, unsigned id) {
    auto it = g_desc.find(Key(port, 1, 0, id));
    return it == g_desc.end() ? std::string("<none>") : std::string(it->second);
}

// ---- installing and loading a copy ----

std::string g_tmp, g_wrapper, g_fake, g_table;

std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void spit(const std::string& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }

constexpr const char* kName = "mamearcade_libretro_android.so";

// dir/<name> = the wrapper; dir/thimsy-real/<name> = a copy of the fake core.
std::string install(const std::string& name, bool withCore = true) {
    const std::string dir = g_tmp + "/" + name;
    mkdir(dir.c_str(), 0700);
    spit(dir + "/" + kName, slurp(g_wrapper));
    if (withCore) {
        mkdir((dir + "/thimsy-real").c_str(), 0700);
        spit(dir + "/thimsy-real/" + kName, slurp(g_fake));
    }
    return dir;
}

// The table at tables/mame.tsv with #soSize as given.
std::string tables(const std::string& name, long long soSize) {
    std::string text = slurp(g_table);
    const size_t at = text.find("#soSize\t");
    const size_t end = text.find('\n', at);
    text = text.substr(0, at) + "#soSize\t" + std::to_string(soSize) + text.substr(end);
    const std::string dir = g_tmp + "/" + name;
    mkdir(dir.c_str(), 0700);
    spit(dir + "/mame.tsv", text);
    return dir;
}

struct Core {
    void* h = nullptr;
    template <typename T>
    T fn(const char* name) {
        void* p = dlsym(h, name);
        if (!p) {
            fprintf(stderr, "no %s\n", name);
            exit(2);
        }
        return reinterpret_cast<T>(p);
    }
    // set_environment, init, load_game(path): what RetroArch does to start a game.
    bool start(const std::string& path) {
        fn<void (*)(Env)>("retro_set_environment")(&frontendEnv);
        fn<void (*)()>("retro_init")();
        GameInfo g = {path.c_str(), nullptr, 0, nullptr};
        return fn<bool (*)(const GameInfo*)>("retro_load_game")(&g);
    }
};

Core open(const std::string& dir) {
    Core c;
    c.h = dlopen((dir + "/" + kName).c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!c.h) {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        exit(2);
    }
    return c;
}

long long fakeSize() {
    struct stat st;
    return stat(g_fake.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}

// ---- the cases ----

void allCallsPassThrough() {
    const std::string dir = install("passthrough");
    setenv("THIMSY_ARCADE_TABLES", tables("passthrough-tables", fakeSize()).c_str(), 1);
    Core c = open(dir);
    CHECK_EQ("1", std::to_string(c.fn<unsigned (*)()>("retro_api_version")()));
    SysInfo info = {};
    c.fn<void (*)(SysInfo*)>("retro_get_system_info")(&info);
    CHECK_EQ("MAME", info.library_name);   // the core's: RetroArch's folders for MAME stay the same
    CHECK_EQ("0.289 (fake)", info.library_version);
    CHECK(c.start("/roms/arcade/sf2.zip"));
    c.fn<void (*)(void*)>("retro_set_video_refresh")(nullptr);
    c.fn<void (*)(void*)>("retro_set_audio_sample")(nullptr);
    c.fn<void (*)(void*)>("retro_set_audio_sample_batch")(nullptr);
    c.fn<void (*)(void*)>("retro_set_input_poll")(nullptr);
    c.fn<void (*)(void*)>("retro_set_input_state")(nullptr);
    c.fn<void (*)(void*)>("retro_get_system_av_info")(nullptr);
    c.fn<void (*)(unsigned, unsigned)>("retro_set_controller_port_device")(0, 1);
    c.fn<void (*)()>("retro_reset")();
    c.fn<void (*)()>("retro_run")();
    CHECK_EQ("1234", std::to_string(c.fn<size_t (*)()>("retro_serialize_size")()));
    char buf[4];
    CHECK(c.fn<bool (*)(void*, size_t)>("retro_serialize")(buf, 1234));
    CHECK(c.fn<bool (*)(const void*, size_t)>("retro_unserialize")(buf, 1234));
    c.fn<void (*)()>("retro_cheat_reset")();
    c.fn<void (*)(unsigned, bool, const char*)>("retro_cheat_set")(0, true, "x");
    CHECK(!c.fn<bool (*)(unsigned, const GameInfo*, size_t)>("retro_load_game_special")(1, nullptr, 0));
    CHECK_EQ("7", std::to_string(c.fn<unsigned (*)()>("retro_get_region")()));
    CHECK(c.fn<void* (*)(unsigned)>("retro_get_memory_data")(0) != nullptr);
    CHECK_EQ("16", std::to_string(c.fn<size_t (*)(unsigned)>("retro_get_memory_size")(0)));
    c.fn<void (*)()>("retro_unload_game")();
    c.fn<void (*)()>("retro_deinit")();
    // Every libretro call reached the core exactly once.
    void* core = dlopen((dir + "/thimsy-real/" + kName).c_str(), RTLD_LAZY | RTLD_NOLOAD);
    CHECK(core != nullptr);
    if (core) {
        const int* calls = reinterpret_cast<const int* (*)()>(dlsym(core, "fake_calls"))();
        for (int i = 0; i < 25; i++) {
            if (calls[i] != 1) fprintf(stderr, "libretro function %d reached the core %d times\n", i, calls[i]);
            CHECK(calls[i] == 1);
        }
        dlclose(core);
    }
    // The names stayed RetroArch's after the port device change.
    CHECK_EQ("Weak Punch", pad(0, B));
}

void streetFighterProfilesOff() {
    const std::string dir = install("sf2-off");
    setenv("THIMSY_ARCADE_TABLES", tables("tables", fakeSize()).c_str(), 1);
    g_profiles = "disabled";
    Core c = open(dir);
    CHECK(c.start("/roms/arcade/SF2.zip"));
    // libretro MAME's numbered layout B A Y X L R (input_retro.cpp button_mapping).
    CHECK_EQ("Weak Punch", pad(0, B));
    CHECK_EQ("Medium Punch", pad(0, A));
    CHECK_EQ("Strong Punch", pad(0, Y));
    CHECK_EQ("Weak Kick", pad(0, X));
    CHECK_EQ("Medium Kick", pad(0, L));
    CHECK_EQ("Strong Kick", pad(0, R));
    CHECK_EQ("Coin", pad(0, SELECT));
    CHECK_EQ("Start", pad(0, START));
    CHECK_EQ("Up", pad(0, UP));
    CHECK_EQ("Left", pad(0, LEFT));
    CHECK_EQ("L2", pad(0, L2));        // not one of the game's: the core's letters stay
    CHECK_EQ("Weak Punch", pad(1, B)); // player 2
    CHECK_EQ("A", pad(2, A));          // a two-player game: ports 3-8 keep the core's list
    CHECK_EQ("Left Stick X", std::string(g_desc[Key(0, 5, 0, 0)]));
    CHECK(g_desc.size() == 160);       // every entry of the core's list is still there
}

void streetFighterProfilesOn() {
    const std::string dir = install("sf2-on");
    g_profiles = "enabled";
    Core c = open(dir);
    CHECK(c.start("/roms/arcade/sf2ua.7z"));   // a clone: its parent's names
    CHECK_EQ("Weak Punch", pad(0, Y));
    CHECK_EQ("Medium Punch", pad(0, X));
    CHECK_EQ("Strong Punch", pad(0, L));
    CHECK_EQ("Weak Kick", pad(0, B));
    CHECK_EQ("Medium Kick", pad(0, A));
    CHECK_EQ("Strong Kick", pad(0, R));
    g_profiles = "disabled";
}

void outRunPedals() {
    const std::string dir = install("outrun");
    Core c = open(dir);
    CHECK(c.start("/roms/arcade/outrun.zip"));
    CHECK_EQ("Gear Shift", pad(0, Y));
    CHECK_EQ("Accelerate", pad(0, R2));
    CHECK_EQ("Brake", pad(0, L2));
    CHECK_EQ("Steering wheel", pad(0, LEFT));
    CHECK_EQ("Joy Up", pad(0, UP));    // the wheel has no up: the core's
    CHECK_EQ("R2", pad(1, R2));        // a one-player game
}

void mameCfgMovesPlayerOne() {
    const std::string dir = install("cfg");
    g_saveDir = g_tmp + "/saves";
    mkdir(g_saveDir.c_str(), 0700);
    mkdir((g_saveDir + "/mame").c_str(), 0700);
    mkdir((g_saveDir + "/mame/cfg").c_str(), 0700);
    auto port = [](int k, int j) {
        return "<port tag=\":IN1\" type=\"P1_BUTTON" + std::to_string(k) + "\" mask=\"16\" defvalue=\"0\">\n"
               "<newseq type=\"standard\">JOYCODE_1_BUTTON" + std::to_string(j) + "</newseq>\n</port>\n";
    };
    spit(g_saveDir + "/mame/cfg/sf2.cfg", "<?xml version=\"1.0\"?>\n<mameconfig version=\"10\">\n<system name=\"sf2\">\n"
                                           "<input>\n" + port(1, 3) + port(3, 1) + "</input>\n</system>\n</mameconfig>\n");
    Core c = open(dir);
    CHECK(c.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("Weak Punch", pad(0, Y));     // button 1 on joystick button 3
    CHECK_EQ("Strong Punch", pad(0, B));
    CHECK_EQ("Weak Punch", pad(1, B));     // player 2: MAME's default
    g_saveDir.clear();
}

void leavesTheCoresList() {
    // No table.
    setenv("THIMSY_ARCADE_TABLES", (g_tmp + "/none").c_str(), 1);
    Core a = open(install("notable"));
    CHECK(a.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("B", pad(0, B));
    // A game the table lacks, and a ROM that is no set name.
    setenv("THIMSY_ARCADE_TABLES", tables("tables", fakeSize()).c_str(), 1);
    Core b = open(install("unknown"));
    CHECK(b.start("/roms/arcade/notagame.zip"));
    CHECK_EQ("B", pad(0, B));
    // The table was made for another build of the core.
    setenv("THIMSY_ARCADE_TABLES", tables("wrongsize", fakeSize() + 1).c_str(), 1);
    Core d = open(install("wrongsize"));
    CHECK(d.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("B", pad(0, B));
    // A core that names its buttons itself.
    setenv("THIMSY_ARCADE_TABLES", tables("tables", fakeSize()).c_str(), 1);
    setenv("FAKE_CORE_NAMES", "1", 1);
    Core e = open(install("named"));
    CHECK(e.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("Kick", pad(0, B));
    CHECK_EQ("Punch", pad(0, A));
    unsetenv("FAKE_CORE_NAMES");
    // A game the core refuses: no names, and false.
    Core f = open(install("refused"));
    CHECK(!f.start("/roms/arcade/fail.zip"));
}

void namesOutliveTheGame() {
    // RetroArch keeps the pointers: after the game is unloaded they still read, and a second game's
    // list replaces them only once RetroArch has it.
    Core c = open(install("lifetime"));
    CHECK(c.start("/roms/arcade/sf2.zip"));
    const char* weak = g_desc[Key(0, 1, 0, B)];
    c.fn<void (*)()>("retro_unload_game")();
    CHECK_EQ("Weak Punch", weak);
    GameInfo g = {"/roms/arcade/outrun.zip", nullptr, 0, nullptr};
    CHECK(c.fn<bool (*)(const GameInfo*)>("retro_load_game")(&g));
    CHECK_EQ("Accelerate", pad(0, R2));
    // Then a game without names: the core's own list again, not the last game's names.
    g.path = "/roms/arcade/notagame.zip";
    CHECK(c.fn<bool (*)(const GameInfo*)>("retro_load_game")(&g));
    CHECK_EQ("R2", pad(0, R2));
    CHECK_EQ("B", pad(0, B));
}

void runAheadAndReopen() {
    setenv("THIMSY_ARCADE_TABLES", tables("instance-tables", fakeSize()).c_str(), 1);
    g_profiles = "disabled";
    const std::string first = install("first");
    Core a = open(first);
    CHECK(a.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("Weak Punch", pad(0, B));
    // RetroArch's run-ahead second instance (runahead.c, copy_core_to_temp_file, v1.22.2 on Android):
    // a copy of the wrapper in <cores>/retroarch_temp/ under the same name, no thimsy-real/ beside it.
    const std::string temp = first + "/retroarch_temp";
    mkdir(temp.c_str(), 0700);
    spit(temp + "/" + kName, slurp(g_wrapper));
    Core b = open(temp);
    CHECK(!b.start("/roms/arcade/sf2.zip"));
    SysInfo info = {};
    b.fn<void (*)(SysInfo*)>("retro_get_system_info")(&info);
    CHECK_EQ("MAME", info.library_name);
    CHECK(strstr(info.library_version, "core missing") != nullptr);
    CHECK_EQ("Weak Punch", pad(0, B));   // the first instance's names are untouched
    // RetroArch closes the wrapper after every core (and after reading its system info) and opens it
    // again for the next game. The core may outlive it (here the test's own handle keeps it): the next
    // wrapper still loads games, reusing it as RetroArch would reuse a bare core.
    const std::string real = first + "/thimsy-real/" + kName;
    void* keep = dlopen(real.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    CHECK(keep != nullptr);
    a.fn<void (*)()>("retro_unload_game")();
    a.fn<void (*)()>("retro_deinit")();
    dlclose(a.h);
    void* gone = dlopen((first + "/" + kName).c_str(), RTLD_NOW | RTLD_NOLOAD);
    CHECK(gone == nullptr);   // the wrapper itself was unloaded (built with -fno-gnu-unique)
    if (gone) dlclose(gone);
    g_desc.clear();
    Core again = open(first);
    CHECK(again.start("/roms/arcade/sf2.zip"));
    CHECK_EQ("Weak Punch", pad(0, B));
    if (keep) dlclose(keep);
    // No core beside the wrapper: no game, and RetroArch still gets an API version.
    Core m = open(install("missing", false));
    CHECK_EQ("1", std::to_string(m.fn<unsigned (*)()>("retro_api_version")()));
    CHECK(!m.start("/roms/arcade/sf2.zip"));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: wrap_test WRAPPER.so FAKE_CORE.so MAME_TSV\n");
        return 2;
    }
    g_wrapper = argv[1];
    g_fake = argv[2];
    g_table = argv[3];
    char tmpl[] = "/tmp/wrap_test.XXXXXX";
    if (!mkdtemp(tmpl)) return 2;
    g_tmp = tmpl;
    allCallsPassThrough();
    streetFighterProfilesOff();
    streetFighterProfilesOn();
    outRunPedals();
    mameCfgMovesPlayerOne();
    leavesTheCoresList();
    namesOutliveTheGame();
    runAheadAndReopen();
    std::string rm = "rm -rf '" + g_tmp + "'";
    if (system(rm.c_str()) != 0) fprintf(stderr, "could not remove %s\n", g_tmp.c_str());
    printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
