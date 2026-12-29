// SPDX-License-Identifier: MIT
// A small libretro frontend for test_fake08_states.py: it saves and loads a state as RetroArch does and
// compares the pictures and the sound that follow.
//
//   host CORE CART save  STATE [FRAME]   plays to FRAME, saves, plays on, loads, plays the same again;
//                                        writes STATE and what followed it (STATE.trace)
//   host CORE CART fresh STATE [FRAME]   a new session: loads before the first frame, as an automatic load
//                                        does, and compares with STATE.trace
//   host CORE CART later STATE [FRAME]   the same after 92 frames
//   host CORE CART bad   STATE [FRAME]   states that must be refused, the running game unharmed, and memory
//   host CORE CART parts STATE [FRAME]   STATE is of b.p8 while CART, in the same folder, runs: no state may
//                                        name a cart that is missing or outside the folder
//
// FRAME: 600 times n plus 0 to 40 or 303 to 311, where no button is held (see script()).
#include <dlfcn.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <string>
#include <vector>

constexpr int kFollow = 500;  // frames compared after a load

static uint64_t gPicture, gSound;
static unsigned gButtons;
static int gFailed;

static uint64_t mix(uint64_t hash, const void* data, size_t size) {
    for (auto p = static_cast<const uint8_t*>(data); size--; p++) hash = (hash ^ *p) * 1099511628211ull;
    return hash;
}

static void onVideo(const void* data, unsigned, unsigned height, size_t pitch) {
    if (data) gPicture = mix(14695981039346656037ull, data, height * pitch);
}
static void onSample(int16_t, int16_t) {}
static size_t onSamples(const int16_t* data, size_t frames) {
    gSound = mix(gSound, data, frames * 2);
    return frames;
}
static void onPoll() {}
static int16_t onInput(unsigned port, unsigned device, unsigned, unsigned id) {
    return port == 0 && device == 1 && id < 16 ? (gButtons >> id) & 1 : 0;
}
static void onLog(int level, const char* format, ...) {
    if (level < 2) return;
    va_list args;
    va_start(args, format);
    printf("  core: ");
    vprintf(format, args);
    va_end(args);
}
static bool onEnvironment(unsigned command, void* data) {
    if (command == 27) {  // GET_LOG_INTERFACE
        *static_cast<void (**)(int, const char*, ...)>(data) = onLog;
        return true;
    }
    if (command == 9 || command == 31) {  // the system and the save folder
        *static_cast<const char**>(data) = ".";
        return true;
    }
    return false;
}

struct GameInfo {
    const char* path;
    const void* data;
    size_t size;
    const char* meta;
};

struct Core {
    void* library;
    void (*run)();
    size_t (*stateSize)();
    bool (*serialize)(void*, size_t);
    bool (*unserialize)(const void*, size_t);

    template <class T>
    T symbol(const char* name) {
        void* found = dlsym(library, name);
        if (!found) {
            printf("no %s\n", name);
            exit(2);
        }
        return reinterpret_cast<T>(found);
    }
    explicit Core(const char* path) : library(dlopen(path, RTLD_NOW | RTLD_LOCAL)) {
        if (!library) {
            puts(dlerror());
            exit(2);
        }
        run = symbol<void (*)()>("retro_run");
        stateSize = symbol<size_t (*)()>("retro_serialize_size");
        serialize = symbol<bool (*)(void*, size_t)>("retro_serialize");
        unserialize = symbol<bool (*)(const void*, size_t)>("retro_unserialize");
        symbol<void (*)(decltype(&onEnvironment))>("retro_set_environment")(onEnvironment);
        symbol<void (*)(decltype(&onVideo))>("retro_set_video_refresh")(onVideo);
        symbol<void (*)(decltype(&onSample))>("retro_set_audio_sample")(onSample);
        symbol<void (*)(decltype(&onSamples))>("retro_set_audio_sample_batch")(onSamples);
        symbol<void (*)(decltype(&onPoll))>("retro_set_input_poll")(onPoll);
        symbol<void (*)(decltype(&onInput))>("retro_set_input_state")(onInput);
        symbol<void (*)()>("retro_init")();
    }
};

static std::vector<char> readFile(const std::string& path) {
    std::vector<char> data;
    if (FILE* file = fopen(path.c_str(), "rb")) {
        char part[65536];
        while (size_t n = fread(part, 1, sizeof(part), file)) data.insert(data.end(), part, part + n);
        fclose(file);
    }
    return data;
}

// The buttons of a frame: the directions and both buttons in turns, all let go around frame 600 times n.
// Once in 600 frames both buttons (states.p8 opens the pause menu then), down, and a button: the cart's
// own line of that menu.
static unsigned script(int frame) {
    enum { B = 1 << 0, Up = 1 << 4, Down = 1 << 5, Left = 1 << 6, Right = 1 << 7, A = 1 << 8 };
    static const unsigned kTurns[] = {A, Right, B, Right | A, Up, Left, Down, Left | B};
    int at = frame % 600;
    if (at < 40 || at >= 560) return 0;
    if (at >= 296 && at < 340) {
        if (at == 300 || at == 301) return A | B;
        if (at == 312 || at == 313) return Down;
        if (at == 320 || at == 321) return B;
        return 0;
    }
    return (frame / 7) % 3 ? kTurns[(frame / 23) % 8] : 0;
}

struct Trace {
    std::vector<uint64_t> pictures;
    uint64_t sound = 0;
};

static Trace play(Core& core, int from, int frames) {
    Trace trace;
    gSound = 1;
    srand(1);  // the noise of the sound comes from rand()
    for (int i = 0; i < frames; i++) {
        gButtons = script(from + i);
        core.run();
        trace.pictures.push_back(gPicture);
    }
    trace.sound = gSound;
    return trace;
}

static void check(const char* what, bool ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) gFailed = 1;
}

static void same(const char* what, const Trace& a, const Trace& b) {
    size_t alike = 0, changes = 0;
    while (alike < a.pictures.size() && a.pictures[alike] == b.pictures[alike]) alike++;
    for (size_t i = 1; i < a.pictures.size(); i++) changes += a.pictures[i] != a.pictures[i - 1];
    check(what, alike == a.pictures.size() && a.sound == b.sound);
    printf("  %zu of %zu pictures alike (%zu changes), sound %s\n", alike, a.pictures.size(), changes,
           a.sound == b.sound ? "alike" : "different");
}

static double since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

static void save(Core& core, const std::string& path, int at) {
    std::vector<char> state(core.stateSize());
    play(core, 0, at);
    auto start = std::chrono::steady_clock::now();
    check("save", core.serialize(state.data(), state.size()));
    size_t lua;
    memcpy(&lua, state.data() + 4, sizeof(lua));
    printf("  %.1f ms, %zu bytes of Lua state\n", since(start), lua);

    Trace first = play(core, at, kFollow);
    play(core, at + kFollow, 138);
    start = std::chrono::steady_clock::now();
    check("load", core.unserialize(state.data(), state.size()));
    printf("  %.1f ms\n", since(start));
    same("the game after a load in the same session", first, play(core, at, kFollow));

    FILE* file = fopen(path.c_str(), "wb");
    fwrite(state.data(), 1, state.size(), file);
    fclose(file);
    file = fopen((path + ".trace").c_str(), "wb");
    fwrite(&first.sound, sizeof(uint64_t), 1, file);
    fwrite(first.pictures.data(), sizeof(uint64_t), first.pictures.size(), file);
    fclose(file);
}

static void loadInNewSession(Core& core, const std::string& path, int at, int before) {
    std::vector<char> state = readFile(path), trace = readFile(path + ".trace");
    if (trace.size() != sizeof(uint64_t) * (kFollow + 1)) {
        check("the trace of the save", false);
        return;
    }
    Trace first;
    first.pictures.resize(kFollow);
    memcpy(&first.sound, trace.data(), sizeof(uint64_t));
    memcpy(first.pictures.data(), trace.data() + sizeof(uint64_t), sizeof(uint64_t) * kFollow);
    play(core, 0, before);
    check("load", core.unserialize(state.data(), state.size()));
    same("the game after a load in a new session", first, play(core, at, kFollow));
}

static void refuseOtherCarts(Core& core, const std::string& path, const std::string& folder) {
    const std::vector<char> good = readFile(path);
    std::vector<char> own(core.stateSize());
    play(core, 0, 92);
    check("save", core.serialize(own.data(), own.size()));
    Trace first = play(core, 92, 60);
    check("load", core.unserialize(own.data(), own.size()));

    // The name is in the last part, 256 bytes long.
    size_t name = 4;
    for (int part = 0; part < 3; part++) {
        size_t size;
        memcpy(&size, good.data() + name, sizeof(size));
        name += sizeof(size) + size;
    }
    while (name + 256 < good.size() && memcmp(good.data() + name, "b.p8", 5) != 0) name++;
    check("the state names its cart", name + 256 < good.size());
    if (gFailed) return;
    const std::string outside = folder.substr(folder.rfind('/') + 1) + "/b.p8";
    const std::vector<std::string> badNames = {
        "../" + outside, "x/../../" + outside, folder + "/b.p8", "..\\b.p8", "folder.p8", "text.p8", "nolua.p8",
        std::string(256, 'b')};
    for (const std::string& bad : badNames) {
        std::vector<char> state = good;
        memset(state.data() + name, 0, 256);
        memcpy(state.data() + name, bad.data(), bad.size());
        check(("refused: a state of " + bad).c_str(), !core.unserialize(state.data(), state.size()));
    }
    const std::string cart = folder + "/b.p8", away = folder + "/away";
    check("b.p8 goes away", rename(cart.c_str(), away.c_str()) == 0);
    check("refused: a state whose cart is missing", !core.unserialize(good.data(), good.size()));
    check("b.p8 comes back", rename(away.c_str(), cart.c_str()) == 0);
    same("the game goes on after them", first, play(core, 92, 60));
    check("the state loads with its cart there", core.unserialize(good.data(), good.size()));
}

static void refuse(Core& core, const std::string& path) {
    const std::vector<char> good = readFile(path);
    std::vector<char> own(core.stateSize());
    play(core, 0, 92);
    check("save", core.serialize(own.data(), own.size()));
    Trace first = play(core, 92, 60);
    check("load", core.unserialize(own.data(), own.size()));

    std::vector<char> state = good;
    state[3] = 1;
    check("a state of version 1 is refused", !core.unserialize(state.data(), state.size()));
    check("a cut state is refused", !core.unserialize(good.data(), 1000));
    check("an empty state is refused", !core.unserialize(good.data(), 0));
    state = good;
    memset(state.data() + 4, 0xff, sizeof(size_t));
    check("a size past the end is refused", !core.unserialize(state.data(), state.size()));
    state = good;
    memset(state.data() + 12, 0x5a, 4000);
    check("a damaged Lua part is refused", !core.unserialize(state.data(), state.size()));
    same("the game goes on after them", first, play(core, 92, 60));

    size_t early = 0;
    bool loaded = true;
    for (int i = 0; i < 300; i++) {
        loaded = loaded && core.unserialize(good.data(), good.size());
        core.run();
        if (i == 20) early = mallinfo2().uordblks;
    }
    check("300 loads", loaded);
    check("and no more memory in use than after 20", mallinfo2().uordblks <= early * 3 / 2);
}

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string mode = argv[3], state = argv[4];
    const int at = argc > 5 ? atoi(argv[5]) : 600;
    std::vector<char> cart = readFile(argv[2]);
    Core core(argv[1]);
    GameInfo info{argv[2], cart.data(), cart.size(), nullptr};
    check("the cart loads", core.symbol<bool (*)(const GameInfo*)>("retro_load_game")(&info));
    // RetroArch frees the cart's data here. (The core without the patch, played with "save", still needs it.)
    if (mode != "save") std::vector<char>(cart.size(), 'x').swap(cart);
    const std::string path = argv[2];
    if (mode == "save") save(core, state, at);
    else if (mode == "parts") refuseOtherCarts(core, state, path.substr(0, path.rfind('/')));
    else if (mode == "bad") refuse(core, state);
    else loadInNewSession(core, state, at, mode == "fresh" ? 0 : 92);
    core.symbol<void (*)()>("retro_unload_game")();
    core.symbol<void (*)()>("retro_deinit")();
    return gFailed;
}
