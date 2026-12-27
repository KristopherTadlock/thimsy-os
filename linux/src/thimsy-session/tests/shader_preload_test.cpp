// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The ShaderPreload module (modules/ShaderPreload.h; SHADER-PKG): the plane hook in a game's
// environment per ABI, none for a definition's "hook: none" or a linked hook, none in safe mode
// (sys.thimsy.safe_mode=1, S-26b), only when the copy is installed, one copy whatever an earlier
// module added, and the launch's rotation for whatever turns the picture, the hook in the game or not.
// The pure parts directly; the module through ModuleHost with a fake Services, a temporary root for
// the installed files and a temporary store.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/Launch.h"
#include "modules/ShaderPreload.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;
using namespace thimsy::session::shaderpreload;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-shader-preload-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    if (!mkdtemp(buf.data())) {
        perror("shader_preload_test: mkdtemp");
        abort();   // an empty root would point every fake path at the real one
    }
    return std::string(buf.data());
}

// mkdir -p of path's directory, then an empty file at path.
bool touch(const std::string& path) {
    for (size_t i = 1; i < path.size(); ++i) {
        if (path[i] != '/') continue;
        const std::string dir = path.substr(0, i);
        if (mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    std::ofstream f(path);
    return static_cast<bool>(f);
}

GameInfo game(const std::string& definition, const std::string& kind, const std::string& abi,
              const std::string& hookField) {
    GameInfo g;
    g.definition = definition;
    g.kind = kind;
    g.abi = abi;
    g.hook = hookField == "none" ? "off" : "on";   // as Launch's gameInfoOf fills it
    g.display = "kms";
    if (!hookField.empty()) g.extra["hook"] = hookField;
    return g;
}

// The launch as the session makes it from Nano's launch.json (Launch's own parser and gameInfoOf).
GameInfo launched(const std::string& json, const std::string& kind, bool safeMode) {
    launch::Spec s;
    std::string err;
    EXPECT_TRUE(launch::parseSpec(json, &s, &err));
    EXPECT_TRUE(launch::checkAgainstDefinition(&s, kind, false, safeMode, &err));
    return launch::gameInfoOf(s);
}

// Both copies installed.
bool both(const std::string& path) { return path == kHookLib || path == kHookLib32; }
// Only the aarch64 copy (today's images: no armhf userland yet).
bool only64(const std::string& path) { return path == kHookLib; }

// The session's side, faked as module_host_test's: a store in a temporary directory that is also
// the root the module's Sysfs reads under.
class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    // Installs a file under the root.
    bool install(const std::string& abs) { return touch(root_ + abs); }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return 10000; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec, ExitFn) override { return -1; }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string&) override {}
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo& g) override {
        Env env;
        env.set("GALLIUM_DRIVER", "softpipe");
        if (host) host->gameEnvironment(g, env);
        return env;
    }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    ModuleHost* host = nullptr;
    std::vector<std::string> logs;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

// Stands in for SESSION-LAUNCH's Launch module, which sorts before ShaderPreload and adds the hook
// for "hook: preload" (and Thimsy's SDL2 ahead of it for "sdl: preload") without looking at safe
// mode or the ABI's copy being installed. Here it adds the wrong ABI's copy too, to show that
// ShaderPreload leaves exactly one.
class FakeLaunch : public Module {
 public:
    const char* name() const override { return "Launch"; }
    void gameEnvironment(Context&, const GameInfo& g, Env& env) override {
        env.set("SDL_VIDEODRIVER", "kmsdrm");
        const auto it = g.extra.find("hook");
        if (it != g.extra.end() && it->second == "preload") {
            env.prepend("LD_PRELOAD", g.abi == "armhf" ? kHookLib32 : kHookLib);
            env.append("LD_PRELOAD", g.abi == "armhf" ? kHookLib : kHookLib32);   // the wrong copy
        }
        const auto sdl = g.extra.find("sdl");
        if (sdl != g.extra.end() && sdl->second == "preload") {
            env.prepend("LD_PRELOAD", g.abi == "armhf" ? "/usr/lib32/libSDL2-2.0.so.0" : "/usr/lib/libSDL2-2.0.so.0");
        }
    }
};

class ShaderPreloadModuleTest : public testing::Test {
 protected:
    void start(bool withLaunch) {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeShaderPreloadModule());
        if (withLaunch) mods.emplace_back(new FakeLaunch());
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        host->start(services);
    }
    void TearDown() override {
        if (host) host->stop();
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// ---- The pure parts ----------------------------------------------------------------------------

TEST(ShaderPreload, HookModeFromTheLaunch) {
    EXPECT_EQ(hookMode(game("ppsspp", "standalone", "aarch64", "preload")), HookMode::Preload);
    EXPECT_EQ(hookMode(game("retroarch", "retroarch", "aarch64", "linked")), HookMode::Linked);
    EXPECT_EQ(hookMode(game("static-port", "port", "aarch64", "none")), HookMode::None);
    // No raw field: Launch's own defaults from the kind.
    EXPECT_EQ(hookMode(game("retroarch", "retroarch", "", "")), HookMode::Linked);
    EXPECT_EQ(hookMode(game("ppsspp", "standalone", "", "")), HookMode::Preload);
    // "off" wins over a field that says otherwise.
    GameInfo g = game("x", "port", "aarch64", "preload");
    g.hook = "off";
    EXPECT_EQ(hookMode(g), HookMode::None);
    // An unknown raw value falls back to the kind's default.
    g = game("x", "port", "aarch64", "maybe");
    EXPECT_EQ(hookMode(g), HookMode::Preload);
    EXPECT_STREQ(toString(HookMode::Linked), "linked");
    EXPECT_STREQ(toString(HookMode::Preload), "preload");
    EXPECT_STREQ(toString(HookMode::None), "none");
}

TEST(ShaderPreload, OneCopyPerAbi) {
    EXPECT_STREQ(hookLibFor("aarch64"), "/usr/lib/thimsy/libthimsy-plane.so");
    EXPECT_STREQ(hookLibFor(""), "/usr/lib/thimsy/libthimsy-plane.so");
    EXPECT_STREQ(hookLibFor("armhf"), "/usr/lib32/thimsy/libthimsy-plane.so");
    EXPECT_TRUE(isHookLib(kHookLib));
    EXPECT_TRUE(isHookLib(kHookLib32));
    EXPECT_TRUE(isHookLib("libthimsy-plane.so"));
    EXPECT_TRUE(isHookLib("/opt/x/libthimsy-plane.so"));
    EXPECT_FALSE(isHookLib("/usr/lib/thimsy/libthimsy-plane.so.1"));
    EXPECT_FALSE(isHookLib("/usr/lib/notlibthimsy-plane.so"));
    EXPECT_FALSE(isHookLib("/usr/lib/libSDL2-2.0.so.0"));
    EXPECT_FALSE(isHookLib(""));
}

TEST(ShaderPreload, WithHookKeepsOneCopyAndTheOrder) {
    const std::string sdl = "/usr/lib/libSDL2-2.0.so.0";
    EXPECT_EQ(withHook("", kHookLib), kHookLib);
    EXPECT_EQ(withHook("", ""), "");
    EXPECT_EQ(withHook(sdl, kHookLib), sdl + ":" + kHookLib);
    // Already there: left where it was.
    EXPECT_EQ(withHook(sdl + ":" + kHookLib + ":/x.so", kHookLib), sdl + ":" + kHookLib + ":/x.so");
    // The other ABI's copy and a second copy go.
    EXPECT_EQ(withHook(std::string(kHookLib) + ":" + sdl + ":" + kHookLib32 + ":" + kHookLib, kHookLib),
              std::string(kHookLib) + ":" + sdl);
    EXPECT_EQ(withHook(std::string(kHookLib) + ":" + sdl, kHookLib32), sdl + ":" + kHookLib32);
    // None kept: every copy goes, the rest stays.
    EXPECT_EQ(withHook(sdl + " " + kHookLib + "::/x.so", ""), sdl + ":/x.so");
    EXPECT_EQ(withHook(kHookLib, ""), "");
    // ld.so's separators: spaces and colons, empty entries dropped.
    EXPECT_EQ(withHook(" /a.so  /b.so: :", ""), "/a.so:/b.so");
}

TEST(ShaderPreload, PlanPerAbiAndDefinition) {
    Plan p = plan(game("ppsspp", "standalone", "aarch64", "preload"), false, both);
    EXPECT_EQ(p.preload, kHookLib);
    EXPECT_TRUE(p.runs);
    EXPECT_TRUE(p.rotation);
    p = plan(game("port32", "port", "armhf", "preload"), false, both);
    EXPECT_EQ(p.preload, kHookLib32);
    // An armhf port on an image without the armhf copy: no hook, said why.
    p = plan(game("port32", "port", "armhf", "preload"), false, only64);
    EXPECT_EQ(p.preload, "");
    EXPECT_EQ(p.why, std::string("not installed: ") + kHookLib32);
    EXPECT_FALSE(p.runs);
    EXPECT_TRUE(p.rotation);   // its SDL turns the picture without the hook
    // Nothing installed at all.
    p = plan(game("ppsspp", "standalone", "aarch64", "preload"), false, [](const std::string&) { return false; });
    EXPECT_EQ(p.preload, "");
    p = plan(game("ppsspp", "standalone", "aarch64", "preload"), false, nullptr);
    EXPECT_EQ(p.preload, "");
    // The definition's "hook: none".
    p = plan(game("static-port", "port", "aarch64", "none"), false, both);
    EXPECT_EQ(p.preload, "");
    EXPECT_EQ(p.why, "hook off");
    EXPECT_FALSE(p.runs);
    EXPECT_FALSE(p.rotation);
    // Linked: no preload, but the hook is in the program and gets the rotation, whatever is installed.
    p = plan(game("retroarch", "retroarch", "aarch64", "linked"), false, nullptr);
    EXPECT_EQ(p.preload, "");
    EXPECT_TRUE(p.runs);
    EXPECT_TRUE(p.rotation);
    // A Wayland launch gets nothing.
    GameInfo w = game("dolphin", "standalone", "aarch64", "preload");
    w.display = "wayland";
    p = plan(w, false, both);
    EXPECT_EQ(p.preload, "");
    EXPECT_FALSE(p.runs);
    EXPECT_FALSE(p.rotation);
}

TEST(ShaderPreload, SafeModePreloadsNothing) {
    Plan p = plan(game("ppsspp", "standalone", "aarch64", "preload"), true, both);
    EXPECT_EQ(p.preload, "");
    EXPECT_EQ(p.why, "safe mode");
    EXPECT_FALSE(p.runs);
    EXPECT_TRUE(p.rotation);   // the panel is still mounted turned
    p = plan(game("port32", "port", "armhf", "preload"), true, both);
    EXPECT_EQ(p.preload, "");
    // The linked hook is part of the program and stays, told to stay unused (THIMSY_HOOK=none).
    p = plan(game("retroarch", "retroarch", "aarch64", "linked"), true, both);
    EXPECT_EQ(p.preload, "");
    EXPECT_FALSE(p.runs);
    EXPECT_TRUE(p.rotation);
    EXPECT_TRUE(p.hookOff);
}

// THIMSY_HOOK=none for "hook: none" and safe mode, so a program that links the hook (Thimsy's SDL)
// leaves it unused (CU-SDL-PATCH-13); never otherwise.
TEST(ShaderPreload, HookOffForLinkedCopies) {
    EXPECT_FALSE(plan(game("ppsspp", "standalone", "aarch64", "preload"), false, both).hookOff);
    EXPECT_FALSE(plan(game("retroarch", "retroarch", "aarch64", "linked"), false, both).hookOff);
    EXPECT_TRUE(plan(game("static-port", "port", "aarch64", "none"), false, both).hookOff);
    EXPECT_TRUE(plan(game("ppsspp", "standalone", "aarch64", "preload"), true, both).hookOff);
    GameInfo w = game("dolphin", "standalone", "aarch64", "preload");
    w.display = "wayland";
    EXPECT_FALSE(plan(w, true, both).hookOff);

    Env on;
    GameInfo g = game("ppsspp", "standalone", "aarch64", "preload");
    contribute(g, plan(g, false, both), &on);
    EXPECT_FALSE(on.has(kHookVar));
    Env safe;
    contribute(g, plan(g, true, both), &safe);
    EXPECT_EQ(safe.get(kHookVar), "none");
    EXPECT_FALSE(safe.has("LD_PRELOAD"));
    Env none;
    GameInfo n = game("static-port", "port", "aarch64", "none");
    contribute(n, plan(n, false, both), &none);
    EXPECT_EQ(none.get("THIMSY_HOOK"), "none");
}

TEST(ShaderPreload, RotationOnlyFromTheLaunch) {
    GameInfo g = game("ppsspp", "standalone", "aarch64", "preload");
    EXPECT_EQ(rotationOf(g), "");
    for (const char* r : {"0", "90", "180", "270"}) {
        g.extra["rotation"] = r;
        EXPECT_EQ(rotationOf(g), r);
    }
    g.extra["rotation"] = "45";
    EXPECT_EQ(rotationOf(g), "");

    Env env;
    g.extra["rotation"] = "90";
    contribute(g, plan(g, false, both), &env);
    EXPECT_EQ(env.get("THIMSY_PANEL_ROTATION"), "90");
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib);
    // "hook: none" and no turn asked of SDL: no rotation, and no LD_PRELOAD left behind.
    Env off;
    off.set("LD_PRELOAD", kHookLib);
    GameInfo n = game("static-port", "port", "aarch64", "none");
    n.extra["rotation"] = "90";
    contribute(n, plan(n, false, both), &off);
    EXPECT_FALSE(off.has("THIMSY_PANEL_ROTATION"));
    EXPECT_FALSE(off.has("LD_PRELOAD"));
    // The same definition with rotation mode "sdl": Thimsy's SDL turns it, so it is told by how much.
    n.extra["rotation_mode"] = "sdl";
    contribute(n, plan(n, false, both), &off);
    EXPECT_EQ(off.get("THIMSY_PANEL_ROTATION"), "90");
    EXPECT_EQ(off.get("THIMSY_HOOK"), "none");
    EXPECT_FALSE(off.has("LD_PRELOAD"));
}

// ---- The module --------------------------------------------------------------------------------

TEST_F(ShaderPreloadModuleTest, PreloadsTheInstalledCopyPerAbi) {
    ASSERT_TRUE(services.install(kHookLib));
    start(false);
    EXPECT_EQ(host->names(), (std::vector<std::string>{"ShaderPreload"}));
    EXPECT_TRUE(services.logged("(not installed)"));   // the armhf copy

    Env env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib);
    EXPECT_EQ(env.get("GALLIUM_DRIVER"), "softpipe");
    EXPECT_TRUE(services.logged("ppsspp (aarch64): LD_PRELOAD /usr/lib/thimsy/libthimsy-plane.so"));

    // The armhf copy is not installed: an armhf port runs without the hook.
    env = services.gameEnvironment(game("port32", "port", "armhf", "preload"));
    EXPECT_FALSE(env.has("LD_PRELOAD"));
    EXPECT_TRUE(services.logged("port32 (armhf): no hook preload: not installed"));

    ASSERT_TRUE(services.install(kHookLib32));   // checked at each launch, not cached
    env = services.gameEnvironment(game("port32", "port", "armhf", "preload"));
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib32);

    // The definition's "hook: none" and a linked hook.
    EXPECT_FALSE(services.gameEnvironment(game("static-port", "port", "aarch64", "none")).has("LD_PRELOAD"));
    EXPECT_FALSE(services.gameEnvironment(game("retroarch", "retroarch", "aarch64", "linked")).has("LD_PRELOAD"));
}

TEST_F(ShaderPreloadModuleTest, SafeModeKeepsTheHookOut) {
    ASSERT_TRUE(services.install(kHookLib));
    ASSERT_TRUE(services.install(kHookLib32));
    start(true);
    EXPECT_EQ(host->names(), (std::vector<std::string>{"Launch", "ShaderPreload"}));
    ASSERT_TRUE(services.store().set(kKeySafeMode, "1"));

    // Launch added both copies; in safe mode none is left, and Launch's other variables stay.
    Env env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_FALSE(env.has("LD_PRELOAD"));
    EXPECT_EQ(env.get("SDL_VIDEODRIVER"), "kmsdrm");
    EXPECT_TRUE(services.logged("ppsspp (aarch64): no hook preload: safe mode"));
    EXPECT_EQ(env.get("THIMSY_HOOK"), "none");   // Thimsy's SDL leaves its linked copy unused

    // Thimsy's SDL2 stays; only the hook goes.
    GameInfo g = game("port32", "port", "armhf", "preload");
    g.extra["sdl"] = "preload";
    env = services.gameEnvironment(g);
    EXPECT_EQ(env.get("LD_PRELOAD"), "/usr/lib32/libSDL2-2.0.so.0");

    // Safe mode over (the next boot): the hook again, read at the launch.
    ASSERT_TRUE(services.store().set(kKeySafeMode, ""));
    env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib);
    EXPECT_FALSE(env.has("THIMSY_HOOK"));
    ASSERT_TRUE(services.store().set(kKeySafeMode, "0"));
    env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib);
}

// Both RG ARCs' panels are mounted turned. Safe mode takes the hook out of a game, not the turn: PPSSPP,
// Flycast and the browser lay on their side there. From Nano's launch.json through Launch's own parser,
// with the key written out as SafeMode writes it.
TEST_F(ShaderPreloadModuleTest, AGameIsUprightOnATurnedPanelInSafeModeToo) {
    ASSERT_TRUE(services.install(kHookLib));
    start(true);
    const std::string ppsspp = R"({"definition": "ppsspp", "argv": ["/usr/bin/ppsspp"], "rotation": 90,
        "hook": "preload", "rotation_mode": "sdl"})";
    const std::string retroarch = R"({"definition": "retroarch", "argv": ["/usr/bin/retroarch"], "rotation": 90,
        "rotation_mode": "none"})";
    for (const bool safe : {false, true}) {
        ASSERT_TRUE(services.store().set("sys.thimsy.safe_mode", safe ? "1" : ""));
        Env env = services.gameEnvironment(launched(ppsspp, "standalone", safe));
        EXPECT_EQ(env.get("THIMSY_PANEL_ROTATION"), "90");
        EXPECT_EQ(env.get("LD_PRELOAD"), safe ? "" : kHookLib);
        EXPECT_EQ(env.get("THIMSY_HOOK"), safe ? "none" : "");
        env = services.gameEnvironment(launched(retroarch, "retroarch", safe));   // the hook is linked in
        EXPECT_EQ(env.get("THIMSY_PANEL_ROTATION"), "90");
        EXPECT_FALSE(env.has("LD_PRELOAD"));
        EXPECT_EQ(env.get("THIMSY_HOOK"), safe ? "none" : "");
    }
}

TEST_F(ShaderPreloadModuleTest, OneCopyAfterLaunchAndSdlStaysAhead) {
    ASSERT_TRUE(services.install(kHookLib));
    ASSERT_TRUE(services.install(kHookLib32));
    start(true);

    // Launch prepended the right copy and (here) appended the wrong one: one right copy is left.
    Env env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_EQ(env.get("LD_PRELOAD"), kHookLib);

    // With Thimsy's SDL2 preloaded it stays ahead of the hook.
    GameInfo g = game("port32", "port", "armhf", "preload");
    g.extra["sdl"] = "preload";
    g.extra["rotation"] = "270";
    env = services.gameEnvironment(g);
    EXPECT_EQ(env.get("LD_PRELOAD"), std::string("/usr/lib32/libSDL2-2.0.so.0:") + kHookLib32);
    EXPECT_EQ(env.get("THIMSY_PANEL_ROTATION"), "270");

    // "hook: none" takes out nothing but the hook, and Launch added none.
    g = game("static-port", "port", "aarch64", "none");
    g.extra["sdl"] = "preload";
    env = services.gameEnvironment(g);
    EXPECT_EQ(env.get("LD_PRELOAD"), "/usr/lib/libSDL2-2.0.so.0");
    EXPECT_FALSE(env.has("THIMSY_PANEL_ROTATION"));
}

TEST_F(ShaderPreloadModuleTest, AnImageWithoutTheHookChangesNothing) {
    start(false);
    EXPECT_TRUE(services.logged("hook /usr/lib/thimsy/libthimsy-plane.so (not installed)"));
    Env env = services.gameEnvironment(game("ppsspp", "standalone", "aarch64", "preload"));
    EXPECT_EQ(env.entries(), (std::vector<std::string>{"GALLIUM_DRIVER=softpipe"}));
}
