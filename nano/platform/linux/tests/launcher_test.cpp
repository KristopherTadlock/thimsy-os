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

// The Linux launcher (Launcher.h) on a scratch property store: the argv, the handshake's request,
// the writes, the queue until Nano's menu has ended, and real children (small sh scripts standing
// in for RetroArch): fork, setsid, execve after the display's release, waitpid polling, SIGTERM to
// the group, a failed execve, the handshake cleared at a launch's end; and the whole path from a
// commit through the control keys to a started child, with a ROM path too long for a property; the
// game's pid for the session (sys.thimsy.game.pid) and the exit path that leaves the game running
// (startAndLeave, leaveQueued). W37-arcade: the emulators that run (runningEmulators: the game that
// sys.thimsy.game.pid names, by its executable) and RetroArch's files (retroarchFiles).
//
// LAUNCH-NANO (CU-LAUNCH-NANO): each launch from the emulator definitions (planFor: RetroArch's
// cores, standalones, ScummVM's game ID, a port's folder, the entry by system, the ROM as a path,
// never a content URI), the multi-disc launch (a playlist to a core that opens it, with RetroArch's
// .ldci left as it is, and a disc's own file to an emulator that does not), the game's variables
// (pads, System Language, THIMSY_OUTPUT while docked; no ALSA_CARD), launch.json and the session's
// request (the hand-off), RetroArch's append config (the autoconfig folder, the BIOS folder, the
// players' devices in SDL's order, and no port of theirs) and the autoconfig links; the fork stays the test switch's.

#include "Launcher.h"
#include "Programs.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>

#include "ControlKeys.h"
#include "NanoEmuDefs.h"
#include "NanoJson.h"
#include "NanoKeepRule.h"
#include "NanoLaunchCommit.h"
#include "NanoPlatform.h"
#include "NanoPrompt.h"
#include "compat_test_util.h"

using android::LaunchTuple;
using nanolinux::launcher::EnvVar;
using nanolinux::launcher::LinuxLauncher;
using nanolinux::launcher::Options;
using nanoplat::LaunchRequest;
namespace emudefs = android::nanoemudefs;

namespace {

emudefs::Definition parseDef(const std::string& text) {
    emudefs::Definition d;
    std::string err;
    EXPECT_TRUE(emudefs::parse(text, emudefs::Origin::Image, &d, &err)) << err << "\n" << text;
    return d;
}

// RetroArch's definition as mods/emulators/retroarch.json has it, with its folders under `dir`
// ("" for the image's own: /usr/bin/retroarch, /usr/lib/libretro, /storage/.config/retroarch).
std::string retroarchDef(const std::string& dir) {
    const std::string bin = dir.empty() ? "/usr/bin/retroarch" : dir + "/retroarch";
    const std::string cores = dir.empty() ? "/usr/lib/libretro" : dir;
    const std::string info = dir.empty() ? "/usr/share/libretro/info" : dir + "/info";
    const std::string home = dir.empty() ? "/storage/.config/retroarch" : dir;
    return R"({"schema": 1, "id": "retroarch", "name": "RetroArch", "kind": "retroarch",
  "packages": ["com.retroarch.aarch64", "com.retroarch"], "systems": ["snes", "psx", "saturn"],
  "extensions": "core_info", "cores": {"dir": ")" + cores + R"(", "info_dir": ")" + info + R"("},
  "config": {"home": ")" + home + R"(", "main": ")" + home + R"(/retroarch.cfg"},
  "bios": [{"slot": "retroarch", "dir": "{card}/emulator_config/retroarch/system", "no_card_dir": ")" + home +
           R"(/system"}],
  "launch": {"linux": [{"id": "retroarch",
    "argv": [")" + bin + R"(", "-L", "{core.path}", "--config", "{config}", "--appendconfig", "{append}", "{file.path}"],
    "core_file": "{core}_libretro.so", "frontend": "libretro", "hook": "linked", "display": "kms", "sdl": false,
    "rotation": {"mode": "none"}, "first_frame_timeout_s": 20,
    "close": {"step": "retroarch_quit", "grace_ms": 5000}, "exit_key": "hotkey+start"}]}})";
}

// The shipped standalones' definitions (mods/emulators/), each program under `bin`.
std::string ppssppDef(const std::string& bin = "/usr/bin/ppsspp") {
    return R"({"schema": 1, "id": "ppsspp", "name": "PPSSPP", "kind": "standalone",
  "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"], "systems": ["psp"],
  "extensions": [".iso", ".cso", ".chd", ".pbp"],
  "config": {"home": "/storage/.config/ppsspp", "main": "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"},
  "launch": {"linux": [{"id": "ppsspp", "argv": [")" + bin + R"(", "--fullscreen", "{file.path}"],
    "env": {"HOME": "/storage"}, "hook": "preload", "sdl": true, "rotation": {"mode": "sdl"},
    "first_frame_timeout_s": 30, "close": {"step": "sigterm", "grace_ms": 4000}, "exit_key": "hotkey+start"}]}})";
}

std::string scummvmDef() {
    return R"({"schema": 1, "id": "scummvm", "name": "ScummVM", "kind": "standalone",
  "packages": ["org.scummvm.scummvm"], "systems": ["scummvm"], "extensions": [".scummvm", ".svm"],
  "config": {"home": "/storage/.config/scummvm", "main": "/storage/.config/scummvm/scummvm.ini"},
  "game_list": "scummvm_ini",
  "launch": {"linux": [{"id": "scummvm",
    "argv": ["/usr/bin/scummvm", "--fullscreen", "--config={config}", "{file.content}"],
    "env": {"HOME": "/storage"}, "sdl": true}]}})";
}

std::string portDef() {
    return R"({"schema": 1, "id": "portmaster", "name": "Ports", "kind": "port", "systems": ["ports"],
  "extensions": [".sh"],
  "launch": {"linux": [{"id": "port", "argv": ["/bin/bash", "{file.path}"], "cwd": "{file.dir}",
    "env": {"HOME": "/storage"}, "sdl": true, "first_frame_timeout_s": 60,
    "close": {"step": "key", "key": "KEY_ESC", "grace_ms": 5000}}]}})";
}

std::string wrappedDef() {
    return R"({"schema": 1, "id": "exampleds", "name": "Example DS", "kind": "standalone",
  "packages": ["com.example.exampleds"], "systems": ["nds"], "extensions": [".nds", ".zip"],
  "launch": {"linux": [{"id": "exampleds", "argv": ["/usr/share/exampleds/exampleds-run", "{file.path}"], "sdl": true}]}})";
}

std::vector<std::string> split(const std::string& text, char sep) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(sep, pos);
        if (end == std::string::npos) end = text.size();
        out.push_back(text.substr(pos, end - pos));
        pos = end + 1;
    }
    return out;
}

// A display that records the hand-off, and whether a child had already run when it was released.
class RecordingDisplay : public nanoplat::Display {
 public:
    int startScanout(int, bool, bool (*)()) override { return -1; }
    bool releaseForChild() override {
        calls.push_back("release");
        childRanBeforeRelease = childRanBeforeRelease || (!marker.empty() && access(marker.c_str(), F_OK) == 0);
        return releaseOk;
    }
    bool reacquire() override {
        calls.push_back("reacquire");
        return true;
    }
    bool panelAskedForNotice() override { return false; }
    void askPanelForNotice(bool) override {}
    std::string joined() const {
        std::string s;
        for (const std::string& c : calls) s += (s.empty() ? "" : " ") + c;
        return s;
    }
    std::vector<std::string> calls;
    std::string marker;  // a file the child writes
    bool releaseOk = true;
    bool childRanBeforeRelease = false;
};

// The installed platform's launcher: the current test's (install() runs once per process).
class ForwardingLauncher : public LinuxLauncher {
 public:
    bool nanoExitsOnLaunch() const override { return to->nanoExitsOnLaunch(); }
    void commit(const android::LaunchTuple& tuple) override { to->commit(tuple); }
    bool launch(const LaunchRequest& request, std::string* error) override { return to->launch(request, error); }
    bool childRunning() const override { return to->childRunning(); }
    std::optional<nanoplat::ChildExit> pollChild() override { return to->pollChild(); }
    void requestChildQuit() override { to->requestChildQuit(); }
    std::set<std::string> runningEmulators() const override { return to->runningEmulators(); }
    nanoplat::RetroArchFiles retroarchFiles() const override { return to->retroarchFiles(); }
    LaunchRequest requestFor(const nanolinux::controlkeys::LaunchRequest& h) const override { return to->requestFor(h); }
    bool inCommit() const override { return to->inCommit(); }
    bool queued() const override { return to->queued(); }
    bool startQueued(std::string* error) override { return to->startQueued(error); }
    void settleParked() override { to->settleParked(); }
    Leave startAndLeave(int* pid, std::string* error) override { return to->startAndLeave(pid, error); }
    bool queueAgain(const std::string& fromPid, std::string* error) override { return to->queueAgain(fromPid, error); }
    nanolinux::launcher::Start start() const override { return to->start(); }
    bool switchFromHandshake(std::string* error, bool parkOld) override { return to->switchFromHandshake(error, parkOld); }
    LinuxLauncher* to = nullptr;
};

bool writeExecutable(const std::string& path, const std::string& text, mode_t mode = 0755) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fputs(text.c_str(), f);
    fclose(f);
    return chmod(path.c_str(), mode) == 0;
}

class LauncherTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        out = dir_ / "out";
        display.marker = out;
        options.retroarch = dir_ / "retroarch";
        options.coreDir = dir_.path();
        options.retroarchConfig = dir_ / "retroarch.cfg";
        ASSERT_TRUE(writeExecutable(dir_ / "snes9x_libretro.so", "", 0644));
        // LAUNCH-NANO: the definitions (RetroArch's, its folders here), the launch's files in a
        // folder of the test's (the store's own run folder is dir_/run), no card, and the test
        // switch's fork unless a test hands off.
        defs = {parseDef(retroarchDef(dir_.path()))};
        options.definitions = &defs;
        options.facts = emudefs::DeviceFacts();
        options.start = nanolinux::launcher::Start::Fork;
        options.runDir = dir_ / "thimsy-run";
        options.inputDir = dir_ / "input";
        options.shippedAutoconfigDir = dir_ / "shipped";
        options.shippedSystemDir = dir_ / "shipped-system";
        options.cardRoot = [] { return std::string(); };
        options.sessionRequest = [this](const std::string& verb) { requests.push_back(verb); };
        options.quickResumeCap = [this] { return quickResumeCap; };
        options.autoStatesFile = dir_ / "autostates.txt";
        append = options.runDir + "/ra-append.cfg";
    }
    // What a RetroArch launch of `rom` on snes9x passes, after the program.
    std::string raArgs(const std::string& rom) const {
        return "-L " + (dir_ / "snes9x_libretro.so") + " --config " + (dir_ / "retroarch.cfg") + " --appendconfig " +
               append + (rom.empty() ? std::string() : " " + rom);
    }
    // The stand-in RetroArch: writes its arguments, then its process group and session, to `out`.
    void script(const std::string& tail) {
        ASSERT_TRUE(writeExecutable(options.retroarch, "#!/bin/sh\necho \"$@\" > '" + out +
                                                           "'\ncut -d' ' -f5,6 /proc/$$/stat >> '" + out + "'\n" +
                                                           tail));
    }
    void TearDown() override {
        nanolinux::controlkeys::uninstall();
        compat_test::StoreTest::TearDown();
    }
    std::unique_ptr<LinuxLauncher> make() { return nanolinux::launcher::create(&display, options); }
    // launch(), then startQueued() as main_linux.cpp's runQueued() does once the menu has ended.
    bool launchNow(LinuxLauncher& l, const LaunchRequest& r, std::string* err) {
        return l.launch(r, err) && l.startQueued(err);
    }
    // The platform as main_linux.cpp installs it, and the control keys with the launcher's handler.
    // install() runs once per process, so the installed launcher forwards to this test's.
    LinuxLauncher* installPlatform() {
        static ForwardingLauncher* forward = [] {
            std::unique_ptr<nanoplat::Platform> platform(new nanoplat::Platform);
            ForwardingLauncher* f = new ForwardingLauncher;
            platform->launcher.reset(f);
            nanoplat::install(std::move(platform));
            return f;
        }();
        installed = make();
        forward->to = installed.get();
        nanolinux::controlkeys::Handlers h;
        h.sessionRequest = [](const std::string&) {};
        h.runHook = [](const std::string&) {};
        nanolinux::controlkeys::install(h);
        nanolinux::controlkeys::setLaunchHandler(nanolinux::launcher::launchFromHandshake);
        return nanolinux::launcher::linuxLauncher();
    }

    LaunchRequest core(const std::string& rom = "/storage/1234-ABCD/ROMs/snes/a.sfc") {
        LaunchRequest r;
        r.kind = LaunchRequest::Kind::Core;
        r.package = nanolinux::launcher::kRetroarchPackage;
        r.core = "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so";
        r.rom = rom;
        r.trigger = "sys.gammaos.nano.do_launch";
        return r;
    }

    std::string out;
    Options options;
    RecordingDisplay display;
    std::unique_ptr<LinuxLauncher> installed;  // installPlatform()'s
    std::vector<emudefs::Definition> defs;
    std::vector<std::string> requests;  // the session requests sent
    std::string append;                 // the append config's path
    bool quickResumeCap = true;         // Cap::QuickResume as the launcher reads it (parity-07)
};

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// threadLoop's exit path after a launch (NanoMenu.cpp): both of its waits (the DRM boot path's and
// the "Loading..." one) are this loop around their drawing; it returns the frames waited.
// tools/nano-tree/tests/test_exit_path_linux.py checks that NanoMenu.cpp's waits still are.
// exit-path-wait: begin
int exitPathWaits() {
    char launched[PROPERTY_VALUE_MAX] = {};
    int wait = 0;
    for (; wait < 600; wait++) {
        property_get("sys.gammaos.nano.app_launched", launched, "0");
        if (!strcmp(launched, "1")) break;
        usleep(16666);
    }
    return wait;
}
// exit-path-wait: end

int64_t nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

TEST(LauncherArgv, GameEnvironmentReadsPadsByPositionThroughPadd) {
    using nanolinux::launcher::gameEnvironment;
    char a[] = "HOME=/storage";
    char b[] = "SDL_JOYSTICK_HIDAPI=1";  // Nano's own value is replaced, not kept twice
    char c[] = "SDL_JOYSTICK_HIDAPI_X=1";
    char* base[] = {a, b, c, nullptr};
    std::vector<std::string> env = gameEnvironment(base, "/run/x/db.txt");
    EXPECT_EQ(env, (std::vector<std::string>{"HOME=/storage", "SDL_JOYSTICK_HIDAPI_X=1", "SDL_JOYSTICK_HIDAPI=0",
                                             "SDL_JOYSTICK_DISABLE_UDEV=1",
                                             "SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0",
                                             "SDL_GAMECONTROLLERCONFIG_FILE=/run/x/db.txt"}));
    EXPECT_EQ(gameEnvironment(nullptr).size(), 4u);
    EXPECT_EQ(gameEnvironment(nullptr).back(), "SDL_GAMECONTROLLERCONFIG_FILE=/run/thimsy/input/gamecontrollerdb.txt");
}

TEST(LauncherArgv, CoreNames) {
    using nanolinux::launcher::coreName;
    EXPECT_EQ(coreName("/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so"), "snes9x");
    EXPECT_EQ(coreName("mupen64plus_next_gles3_libretro_android.so"), "mupen64plus_next_gles3");
    EXPECT_EQ(coreName("/usr/lib/libretro/mgba_libretro.so"), "mgba");
    EXPECT_EQ(coreName("fbneo.so"), "fbneo");
    EXPECT_EQ(coreName("genesis_plus_gx"), "genesis_plus_gx");
    EXPECT_EQ(coreName(""), "");
    EXPECT_EQ(coreName("/cores/"), "");
    EXPECT_EQ(coreName("/cores/_libretro_android.so"), "");
    EXPECT_EQ(coreName("/cores/..so"), "");
}

TEST(LauncherArgv, CorePackageAndRefusals) {
    const std::vector<emudefs::Definition> image = {parseDef(retroarchDef(""))};
    Options o;
    o.definitions = &image;
    o.facts = emudefs::DeviceFacts();
    LaunchRequest r;
    r.kind = LaunchRequest::Kind::Core;
    r.core = "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so";
    r.rom = "/storage/1234-ABCD/ROMs/snes/Test Game.sfc";
    std::vector<std::string> argv;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::argvFor(r, o, &argv, &err)) << err;
    EXPECT_EQ(argv, (std::vector<std::string>{"/usr/bin/retroarch", "-L", "/usr/lib/libretro/snes9x_libretro.so",
                                              "--config", "/storage/.config/retroarch/retroarch.cfg",
                                              "--appendconfig", "/run/thimsy/ra-append.cfg",
                                              "/storage/1234-ABCD/ROMs/snes/Test Game.sfc"}));
    r.rom = "";
    ASSERT_TRUE(nanolinux::launcher::argvFor(r, o, &argv, &err));
    EXPECT_EQ(argv.size(), 7u);  // no content: the core alone
    r.core = "/cores/";
    EXPECT_FALSE(nanolinux::launcher::argvFor(r, o, &argv, &err));
    EXPECT_NE(err.find("no core"), std::string::npos);
    EXPECT_TRUE(argv.empty());

    LaunchRequest p;
    p.kind = LaunchRequest::Kind::Package;
    p.package = "com.retroarch.aarch64";
    ASSERT_TRUE(nanolinux::launcher::argvFor(p, o, &argv, &err)) << err;
    // No core and no content: {core.path} goes with its "-L", {file.path} alone.
    EXPECT_EQ(argv, (std::vector<std::string>{"/usr/bin/retroarch", "--config",
                                              "/storage/.config/retroarch/retroarch.cfg", "--appendconfig",
                                              "/run/thimsy/ra-append.cfg"}));
    p.package = "";  // launch_app "": RetroArch, as Nano and the framework read it
    ASSERT_TRUE(nanolinux::launcher::argvFor(p, o, &argv, &err));
    EXPECT_EQ(argv.size(), 5u);
    p.package = "org.ppsspp.ppsspp";  // no definition names it
    EXPECT_FALSE(nanolinux::launcher::argvFor(p, o, &argv, &err));
    EXPECT_NE(err.find("org.ppsspp.ppsspp"), std::string::npos);

    // No definitions at all (an image without thimsy-emulators): nothing starts.
    const std::vector<emudefs::Definition> none;
    o.definitions = &none;
    r.core = "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so";
    EXPECT_FALSE(nanolinux::launcher::argvFor(r, o, &argv, &err));
}

TEST(LauncherArgv, RequestFromTheHandshake) {
    nanolinux::controlkeys::LaunchRequest h;
    h.trigger = "service.bootanim.nano_retroarch";
    h.keys["sys.gammaos.nano.launch_app"] = "com.retroarch.aarch64";
    h.keys["sys.gammaos.nano.launch_core"] = "/c/snes9x_libretro_android.so";
    h.keys["sys.gammaos.nano.launch_rom"] = "/r/a.sfc";
    h.keys["sys.gammaos.nano.launch_game"] = "/r/other.sfc";
    h.keys["sys.gammaos.nano.launch_system"] = "snes";
    h.keys["sys.gammaos.nano.launch_intent"] = "";
    LaunchRequest r = nanolinux::launcher::requestFromHandshake(h);
    EXPECT_TRUE(r.kind == LaunchRequest::Kind::Core);
    EXPECT_EQ(r.package, "com.retroarch.aarch64");
    EXPECT_EQ(r.core, "/c/snes9x_libretro_android.so");
    EXPECT_EQ(r.rom, "/r/a.sfc");
    EXPECT_EQ(r.system, "snes");
    EXPECT_EQ(r.trigger, "service.bootanim.nano_retroarch");
    // A standalone: no core, no launch_rom (setLaunchRomPath("")), the game in launch_game.
    h.keys["sys.gammaos.nano.launch_app"] = "org.ppsspp.ppsspp";
    h.keys["sys.gammaos.nano.launch_core"] = "";
    h.keys["sys.gammaos.nano.launch_rom"] = "";
    h.keys["sys.gammaos.nano.launch_game"] = "/r/b.iso";
    h.keys["sys.gammaos.nano.launch_intent"] = "file";
    r = nanolinux::launcher::requestFromHandshake(h);
    EXPECT_TRUE(r.kind == LaunchRequest::Kind::Package);
    EXPECT_EQ(r.rom, "/r/b.iso");
    EXPECT_EQ(r.intent, "file");
}

TEST_F(LauncherTest, CommitWritesTheHandshakeInOrder) {
    std::vector<std::string> seen;
    const int id = nanocompat::addPropertyObserver("", [&](std::string_view k, std::string_view v) {
        if (k == "sys.gammaos.nano.launch_time") v = "<time>";
        seen.push_back(std::string(k) + "=" + std::string(v));
    });
    std::unique_ptr<LinuxLauncher> l = make();
    EXPECT_TRUE(l->nanoExitsOnLaunch());
    l->commit(LaunchTuple()
                      .romPath("")
                      .game("snes", "/r/a.sfc", "/c/x.so")
                      .core("/c/x.so")
                      .app("com.retroarch.aarch64")
                      .intent("")
                      .doLaunch("1"));
    nanocompat::removePropertyObserver(id);
    std::string s;
    for (const std::string& x : seen) s += x + "\n";
    EXPECT_EQ(s, "sys.gammaos.nano.launch_rom=\n"
                 "sys.gammaos.nano.launch_system=\n"
                 "sys.gammaos.nano.launch_game=\n"
                 "sys.gammaos.nano.launch_game_core=\n"
                 "sys.gammaos.nano.launch_time=<time>\n"
                 "sys.gammaos.gamepad.dpad_axis_default=\n"
                 "sys.gammaos.nano.launch_system=snes\n"
                 "sys.gammaos.nano.launch_game=/r/a.sfc\n"
                 "sys.gammaos.nano.launch_game_core=/c/x.so\n"
                 "sys.gammaos.nano.launch_core=/c/x.so\n"
                 "sys.gammaos.nano.launch_app=com.retroarch.aarch64\n"
                 "sys.gammaos.nano.launch_intent=\n"
                 "sys.gammaos.nano.do_launch=1\n");
    EXPECT_FALSE(l->childRunning());  // no control keys here: a commit alone starts nothing
    EXPECT_FALSE(l->queued());
}

TEST_F(LauncherTest, TheLaunchWaitsForTheMenusEnd) {
    script("exit 3\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    // Queued: nothing runs and the panel stays Nano's while Nano finishes its launch site.
    EXPECT_TRUE(l->queued());
    EXPECT_FALSE(l->childRunning());
    EXPECT_EQ(display.joined(), "");
    EXPECT_FALSE(l->launch(core(), &err));  // one launch at a time
    EXPECT_NE(err.find("already queued"), std::string::npos) << err;
    usleep(50 * 1000);
    EXPECT_NE(access(out.c_str(), F_OK), 0);

    ASSERT_TRUE(l->startQueued(&err)) << err;
    EXPECT_FALSE(l->queued());
    EXPECT_TRUE(l->childRunning());
    std::optional<nanoplat::ChildExit> e = nanolinux::launcher::waitForChild(*l, 5);
    ASSERT_TRUE(e.has_value());
    EXPECT_FALSE(e->signaled);
    EXPECT_EQ(e->status, 3);
    EXPECT_GT(e->pid, 0);
    EXPECT_FALSE(l->childRunning());
    EXPECT_FALSE(l->pollChild().has_value());  // reported once
    EXPECT_EQ(display.joined(), "release");    // the panel goes back by Nano's restart, not here
    EXPECT_FALSE(display.childRanBeforeRelease);
    const std::string text = compat_test::readFile(out);
    EXPECT_EQ(text, raArgs("/storage/1234-ABCD/ROMs/snes/a.sfc") + "\n" + std::to_string(e->pid) + " " +
                            std::to_string(e->pid) + "\n");  // its own process group and session
    EXPECT_TRUE(requests.empty());  // the test switch asks the session for nothing
    // Nothing queued: nothing starts.
    EXPECT_FALSE(l->startQueued(&err));
    EXPECT_EQ(err, "");
}

// linux-host-impls-2: the session sees the game through sys.thimsy.game.pid, set when the child
// starts and cleared when pollChild reports its end.
TEST_F(LauncherTest, TheGamesPidIsTheSessions) {
    script("sleep 30 & wait\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    EXPECT_EQ(get(nanolinux::launcher::kGamePidKey), "");
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
    const std::string pid = get(nanolinux::launcher::kGamePidKey);
    ASSERT_FALSE(pid.empty());
    EXPECT_EQ(getpgid(atoi(pid.c_str())), atoi(pid.c_str()));  // the group the session signals
    l->requestChildQuit();
    std::optional<nanoplat::ChildExit> e = nanolinux::launcher::waitForChild(*l, 5);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(std::to_string(e->pid), pid);
    EXPECT_EQ(get(nanolinux::launcher::kGamePidKey), "");
    // A launch that does not start leaves the key alone.
    ASSERT_TRUE(writeExecutable(options.retroarch, std::string("\x7f" "garbage", 8)));
    EXPECT_FALSE(launchNow(*l, core(), &err));
    EXPECT_EQ(get(nanolinux::launcher::kGamePidKey), "");
}

// linux-host-impls-1 and -6: main_linux.cpp's leaveQueued(): the game is left running for the
// session, the launch is over for Nano (the handshake cleared) and the result says what happened.
TEST_F(LauncherTest, StartAndLeaveLeavesTheGameRunning) {
    using Leave = LinuxLauncher::Leave;
    script("sleep 30 & echo $! > '" + (dir_ / "sleep.pid") + "'\nwait\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err = "x";
    int pid = 0;
    EXPECT_EQ(l->startAndLeave(&pid, &err), Leave::NoLaunch);  // nothing asked for
    EXPECT_EQ(pid, -1);
    EXPECT_EQ(err, "");

    l->commit(LaunchTuple().core("/c/snes9x_libretro_android.so").app("com.retroarch.aarch64"));
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    ASSERT_EQ(l->startAndLeave(&pid, &err), Leave::Started) << err;
    ASSERT_GT(pid, 0);
    EXPECT_EQ(get(nanolinux::launcher::kGamePidKey), std::to_string(pid));  // stays for the session
    EXPECT_EQ(get("sys.gammaos.nano.launch_core"), "");                      // over for Nano
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "");
    EXPECT_FALSE(l->childRunning());            // no longer this launcher's to poll
    EXPECT_FALSE(l->pollChild().has_value());
    EXPECT_EQ(display.joined(), "release");
    EXPECT_TRUE(requests.empty());              // started here: the session is not asked to start it too
    EXPECT_EQ(kill(pid, 0), 0);                 // still running
    EXPECT_TRUE(l->launch(core(), &err)) << err;  // the next Nano's launch is not refused here
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::Started) << err;
    // The test reaps what it left running: SIGTERM to both groups.
    const std::string second = get(nanolinux::launcher::kGamePidKey);
    kill(-pid, SIGTERM);
    kill(-atoi(second.c_str()), SIGTERM);
    int status = 0;
    EXPECT_EQ(waitpid(pid, &status, 0), pid);
    EXPECT_EQ(waitpid(atoi(second.c_str()), &status, 0), atoi(second.c_str()));

    // Refused (a package with no Linux emulator) or not started (a failed execve): NotStarted.
    LaunchRequest p;
    p.kind = LaunchRequest::Kind::Package;
    p.package = "org.ppsspp.ppsspp";
    EXPECT_FALSE(l->launch(p, &err));
    EXPECT_EQ(l->startAndLeave(&pid, &err), Leave::NotStarted);
    EXPECT_EQ(pid, -1);
    ASSERT_TRUE(writeExecutable(options.retroarch, std::string("\x7f" "garbage", 8)));
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    EXPECT_EQ(l->startAndLeave(&pid, &err), Leave::NotStarted);
    EXPECT_NE(err.find("execve"), std::string::npos) << err;
    EXPECT_EQ(l->startAndLeave(&pid, &err), Leave::NoLaunch);  // and that launch is over
}

TEST_F(LauncherTest, AChildOnlyAfterTheLastOneEnded) {
    script("sleep 30 & echo $! > '" + (dir_ / "sleep.pid") + "'\nwait\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
    EXPECT_FALSE(l->launch(core(), &err));
    EXPECT_NE(err.find("already running"), std::string::npos);
    EXPECT_FALSE(l->pollChild().has_value());
    ASSERT_TRUE(compat_test::eventually([&] { return !compat_test::readFile(dir_ / "sleep.pid").empty(); }));
    const int sleepPid = atoi(compat_test::readFile(dir_ / "sleep.pid").c_str());
    ASSERT_GT(sleepPid, 0);

    // SIGTERM to the group: the script and the sleep it started both end.
    l->requestChildQuit();
    std::optional<nanoplat::ChildExit> e = nanolinux::launcher::waitForChild(*l, 5);
    ASSERT_TRUE(e.has_value());
    EXPECT_TRUE(e->signaled);
    EXPECT_EQ(e->status, SIGTERM);
    EXPECT_TRUE(compat_test::eventually([&] {
        const std::string stat = compat_test::readFile("/proc/" + std::to_string(sleepPid) + "/stat");
        return stat.empty() || stat.find(") Z ") != std::string::npos;
    }));
    l->requestChildQuit();  // no child: nothing
    script("exit 0\n");
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
    e = nanolinux::launcher::waitForChild(*l, 5);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->status, 0);
}

TEST_F(LauncherTest, AFailedExecveGivesThePanelBack) {
    // Executable but no format execve knows (no #! line): ENOEXEC from the child, through the pipe.
    ASSERT_TRUE(writeExecutable(options.retroarch, std::string("\x7f" "garbage", 8)));
    std::unique_ptr<LinuxLauncher> l = make();
    l->commit(LaunchTuple().core("/c/snes9x_libretro_android.so").app("com.retroarch.aarch64"));
    std::string err;
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    EXPECT_FALSE(l->startQueued(&err));
    EXPECT_NE(err.find("execve " + options.retroarch), std::string::npos) << err;
    EXPECT_FALSE(l->childRunning());
    EXPECT_FALSE(l->queued());
    EXPECT_EQ(display.joined(), "release reacquire");
    // The launch is over: the handshake is cleared, as the framework clears it.
    EXPECT_EQ(get("sys.gammaos.nano.launch_core"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "");
}

TEST_F(LauncherTest, NothingStartsWithoutTheProgramOrTheCore) {
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    EXPECT_FALSE(l->launch(core(), &err));  // no retroarch yet
    EXPECT_NE(err.find(options.retroarch), std::string::npos);
    script("exit 0\n");
    LaunchRequest r = core();
    r.core = "/cores/missing_libretro_android.so";
    EXPECT_FALSE(l->launch(r, &err));
    EXPECT_NE(err.find("missing_libretro.so"), std::string::npos);
    LaunchRequest p;
    p.kind = LaunchRequest::Kind::Package;
    p.package = "org.ppsspp.ppsspp";
    l->commit(LaunchTuple().app("org.ppsspp.ppsspp").intent("file"));
    EXPECT_FALSE(l->launch(p, &err));
    EXPECT_FALSE(l->queued());
    // At the menu's end: nothing to start, and the refused launch is over (its handshake cleared).
    EXPECT_FALSE(l->startQueued(&err));
    EXPECT_EQ(err, "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_intent"), "");
    EXPECT_EQ(display.joined(), "");  // the panel never left
    EXPECT_FALSE(l->childRunning());
}

TEST_F(LauncherTest, APanelThatWasNotNanosIsNotTakenBack) {
    display.releaseOk = false;
    ASSERT_TRUE(writeExecutable(options.retroarch, std::string("\x7f" "garbage", 8)));
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    EXPECT_FALSE(launchNow(*l, core(), &err));
    EXPECT_EQ(display.joined(), "release");
}

TEST_F(LauncherTest, RequestForPrefersTheFullValuesItWrote) {
    std::unique_ptr<LinuxLauncher> l = make();
    const std::string longRom = "/storage/1234-ABCD/ROMs/snes/" + std::string(100, 'x') + ".sfc";
    l->commit(LaunchTuple().romPath("/r/short.sfc").core("/c/snes9x_libretro_android.so"));
    l->commit(LaunchTuple().romPath(longRom).game("snes", longRom, "/c/snes9x_libretro_android.so"));
    // The store refused the long value: both are empty, never the older path.
    ASSERT_EQ(get("sys.gammaos.nano.launch_rom"), "");
    ASSERT_EQ(get("sys.gammaos.nano.launch_game"), "");
    nanolinux::controlkeys::LaunchRequest h;
    h.trigger = "sys.gammaos.nano.do_launch";
    h.keys["sys.gammaos.nano.launch_rom"] = get("sys.gammaos.nano.launch_rom");
    h.keys["sys.gammaos.nano.launch_game"] = "";
    h.keys["sys.gammaos.nano.launch_core"] = get("sys.gammaos.nano.launch_core");
    h.keys["sys.gammaos.nano.launch_system"] = get("sys.gammaos.nano.launch_system");
    LaunchRequest r = l->requestFor(h);
    EXPECT_EQ(r.rom, longRom);
    EXPECT_EQ(r.system, "snes");
    EXPECT_EQ(r.core, "/c/snes9x_libretro_android.so");
    // Another process changed a key since: its value, not the launcher's.
    h.keys["sys.gammaos.nano.launch_rom"] = "/r/other.sfc";
    h.keys["sys.gammaos.nano.launch_core"] = "/c/mgba_libretro_android.so";
    r = l->requestFor(h);
    EXPECT_EQ(r.rom, "/r/other.sfc");
    EXPECT_EQ(r.core, "/c/mgba_libretro_android.so");
}

// The whole Linux path, as thimsy-nano wires it: the call site's commits reach the installed
// platform's launcher, the control keys see the trigger (one launch for do_launch and then
// nano_retroarch), launchFromHandshake queues it, and runQueued starts the child at the menu's end.
TEST_F(LauncherTest, FromACommitThroughTheControlKeysToAChild) {
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);

    android::commitLaunch(LaunchTuple()
                                  .romPath("/storage/1234-ABCD/ROMs/snes/b.sfc")
                                  .game("snes", "/storage/1234-ABCD/ROMs/snes/b.sfc", "/c/snes9x_libretro_android.so")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64")
                                  .intent(""));
    EXPECT_FALSE(launcher->queued());
    android::commitLaunch(LaunchTuple().handoffFired("1").pendingExit("0").dropInput("1"));
    android::commitLaunch(LaunchTuple().doLaunch("1"));
    EXPECT_TRUE(launcher->queued());
    EXPECT_FALSE(launcher->childRunning());
    android::commitLaunch(LaunchTuple().retroarch("1"));   // the same launch: no second request
    std::optional<nanoplat::ChildExit> e = nanolinux::launcher::runQueued(5);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->status, 0);
    EXPECT_EQ(display.joined(), "release");
    EXPECT_NE(compat_test::readFile(out).find("/storage/1234-ABCD/ROMs/snes/b.sfc"), std::string::npos);
    // The launch is over: the keys the framework clears are cleared; the rest stays in the store.
    EXPECT_EQ(get("sys.gammaos.nano.launch_rom"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_core"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_game"), "/storage/1234-ABCD/ROMs/snes/b.sfc");
    EXPECT_EQ(get("sys.gammaos.nano.do_launch"), "1");
    EXPECT_FALSE(nanolinux::launcher::runQueued(5).has_value());  // nothing more
}

// A ROM on a long card path (over a property's 91 bytes) after a launch on a short one: the child
// gets the long path, not the store's older value.
TEST_F(LauncherTest, ALongRomPathAfterAShortOne) {
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    const std::string shortRom = "/storage/1234-ABCD/ROMs/snes/a.sfc";
    const std::string longRom =
            "/storage/1234-ABCD/ROMs/snes/Super Long Game Name - " + std::string(70, 'x') + ".sfc";
    ASSERT_GT(longRom.size(), 115u);
    const std::string core = "/c/snes9x_libretro_android.so";
    android::commitLaunch(LaunchTuple().romPath(shortRom).game("snes", shortRom, core).core(core).doLaunch("1"));
    ASSERT_TRUE(nanolinux::launcher::runQueued(5).has_value());
    EXPECT_NE(compat_test::readFile(out).find(shortRom), std::string::npos);

    // Nano commits the short path again without a trigger (the store keeps it), then the long one.
    android::commitLaunch(LaunchTuple().romPath(shortRom));
    android::commitLaunch(LaunchTuple().romPath(longRom).game("snes", longRom, core).core(core));
    EXPECT_EQ(get("sys.gammaos.nano.launch_rom"), "");  // the store refused the long path; the short one is gone
    android::commitLaunch(LaunchTuple().doLaunch("1"));
    ASSERT_TRUE(launcher->queued());
    ASSERT_TRUE(nanolinux::launcher::runQueued(5).has_value());
    const std::string text = compat_test::readFile(out);
    EXPECT_NE(text.find(" " + longRom + "\n"), std::string::npos) << text;
    EXPECT_EQ(text.find(shortRom), std::string::npos) << text;
}

// A game with a long path picked over one with a short path, as the overlay writes it: the store does not
// go on naming the old game, and the switch starts the new one.
TEST_F(LauncherTest, SwitchToALongRomPathDropsTheOldGamesRecord) {
    using nanolinux::launcher::kLaunchNextKindKey;
    options.start = nanolinux::launcher::Start::HandOff;
    options.stageVerb = [](const std::string&) { return true; };
    defs.push_back(parseDef(ppssppDef(dir_ / "ppsspp")));
    ASSERT_TRUE(writeExecutable(dir_ / "ppsspp", "#!/bin/sh\nexit 0\n"));
    std::unique_ptr<LinuxLauncher> l = make();
    const std::string longRom = "/storage/1234-ABCD/ROMs/psp/" + std::string(100, 'x') + ".iso";
    l->commit(LaunchTuple().romPath("").core("").game("psp", "/r/a.iso").app("org.ppsspp.ppsspp"));
    ASSERT_EQ(get("sys.gammaos.nano.launch_game"), "/r/a.iso");
    // Alone, with no romPath before it: the refused path takes the old one away too.
    l->commit(LaunchTuple().game("psp", longRom));
    EXPECT_EQ(get("sys.gammaos.nano.launch_game"), "");
    l->commit(LaunchTuple().romPath("").core("").game("psp", longRom).app("org.ppsspp.ppsspp"));
    EXPECT_EQ(get("sys.gammaos.nano.launch_game"), "");
    std::string err;
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    EXPECT_EQ(get(kLaunchNextKindKey), "game");   // a failed switch: "The game did not start"
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("rom"), longRom);
    // The signals of a launch that is over cleared, then an app with no record of its own: no game.
    l->commit(LaunchTuple().romPath(""));
    l->commit(LaunchTuple().app("org.ppsspp.ppsspp"));
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    EXPECT_EQ(get(kLaunchNextKindKey), "app");
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("rom"), "");
}

// After a core launch, the main menu's RetroArch item writes only the trigger
// (armAppLaunchTrigger): plain RetroArch, not the last game's core.
TEST_F(LauncherTest, ATriggerAloneAfterACoreLaunchStartsRetroArch) {
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    const std::string core = "/c/snes9x_libretro_android.so";
    android::commitLaunch(LaunchTuple()
                                  .romPath("/r/a.sfc")
                                  .game("snes", "/r/a.sfc", core)
                                  .core(core)
                                  .app("com.retroarch.aarch64")
                                  .doLaunch("1"));
    ASSERT_TRUE(nanolinux::launcher::runQueued(5).has_value());
    EXPECT_NE(compat_test::readFile(out).find("-L "), std::string::npos);

    android::commitLaunch(LaunchTuple().retroarch("1"));
    ASSERT_TRUE(launcher->queued());
    ASSERT_TRUE(nanolinux::launcher::runQueued(5).has_value());
    const std::string text = compat_test::readFile(out);
    EXPECT_EQ(text.substr(0, text.find('\n')), "--config " + (dir_ / "retroarch.cfg") + " --appendconfig " + append)
            << text;
}

// main_linux.cpp's path: a commit through the control keys, then leaveQueued() at the menu's end.
TEST_F(LauncherTest, LeaveQueuedFromACommit) {
    using Leave = LinuxLauncher::Leave;
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    int pid = 0;
    EXPECT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::NoLaunch);
    EXPECT_EQ(pid, -1);
    android::commitLaunch(LaunchTuple()
                                  .romPath("/r/a.sfc")
                                  .game("snes", "/r/a.sfc", "/c/snes9x_libretro_android.so")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64")
                                  .doLaunch("1"));
    ASSERT_TRUE(launcher->queued());
    ASSERT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::Started);
    ASSERT_GT(pid, 0);
    int status = 0;
    EXPECT_EQ(waitpid(pid, &status, 0), pid);  // the test stands in for the session's reaper
    EXPECT_EQ(get("sys.gammaos.nano.launch_rom"), "");
    EXPECT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::NoLaunch);
}

// A trigger another process writes is not a launch while Nano runs.
TEST_F(LauncherTest, ATriggerFromOutsideCommitLaunchIsRefused) {
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    property_set("sys.gammaos.nano.launch_app", "com.retroarch.aarch64");
    property_set("sys.gammaos.nano.do_launch", "1");
    EXPECT_FALSE(launcher->queued());
    EXPECT_FALSE(nanolinux::launcher::runQueued(5).has_value());
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "com.retroarch.aarch64");  // not Nano's launch: untouched
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "");                // and no app in front of Nano
}

// The launch delay: Android's framework sets app_launched while the home finishes its launch site,
// and threadLoop's exit path waits for it (600 frames, ~10 s of "Loading..."). On Linux the game
// starts only after the menu has ended, so the launcher sets it when it takes the launch: by the
// time the launch site ends the menu, the exit path's wait ends on its first look.
TEST_F(LauncherTest, TheMenusExitPathEndsAtOnceAfterNanosLaunch) {
    using Leave = LinuxLauncher::Leave;
    script("exit 0\n");
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "");
    std::vector<std::string> seen;
    const int id = nanocompat::addPropertyObserver(nanolinux::launcher::kAppLaunchedKey,
                                                   [&](std::string_view, std::string_view v) {
                                                       seen.push_back(std::string(v) + (launcher->queued() ? " queued" : ""));
                                                   });
    android::commitLaunch(LaunchTuple()
                                  .romPath("/r/a.sfc")
                                  .game("snes", "/r/a.sfc", "/c/snes9x_libretro_android.so")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64"));
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "");  // the keys alone are no launch
    android::commitLaunch(LaunchTuple().handoffFired("1").pendingExit("0").dropInput("1").doLaunch("1"));
    android::commitLaunch(LaunchTuple().retroarch("1"));  // the same launch: written once
    nanocompat::removePropertyObserver(id);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], "1 queued");  // set once the launch is queued, inside the launch site's commit
    const int64_t t0 = nowMs();
    EXPECT_EQ(exitPathWaits(), 0);
    EXPECT_LT(nowMs() - t0, 100);
    int pid = 0;
    ASSERT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::Started);
    ASSERT_GT(pid, 0);
    int status = 0;
    EXPECT_EQ(waitpid(pid, &status, 0), pid);
    // The launcher leaves it set: the game is in front until thimsy-session clears it at its end.
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "1");
}

// A launch that cannot start (here: no RetroArch) still ends Nano's menu (the launch site exits and
// Nano exits for the session to restart it), so the exit path does not wait for it either.
TEST_F(LauncherTest, ARefusedLaunchDoesNotHoldTheExitPath) {
    using Leave = LinuxLauncher::Leave;
    LinuxLauncher* launcher = installPlatform();  // no script(): options.retroarch does not exist
    ASSERT_TRUE(launcher != nullptr);
    android::commitLaunch(LaunchTuple()
                                  .romPath("/r/a.sfc")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64")
                                  .doLaunch("1"));
    EXPECT_FALSE(launcher->queued());
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "1");
    EXPECT_EQ(exitPathWaits(), 0);
    int pid = 0;
    EXPECT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::NotStarted);
    EXPECT_EQ(pid, -1);
}

// W37-arcade: Nano's id for a game's executable, through the launcher's table (RetroArch only).
TEST(LauncherEmulators, IdFromTheExecutable) {
    using nanolinux::launcher::emulatorIdFor;
    Options o;  // /usr/bin/retroarch
    // No definitions: the build host's definition folders are never read (emulatorDefinitions()).
    const std::vector<emudefs::Definition> none;
    o.definitions = &none;
    EXPECT_EQ(emulatorIdFor("/usr/bin/retroarch", o), "com.retroarch.aarch64");
    EXPECT_EQ(emulatorIdFor("/usr/bin/retroarch (deleted)", o), "com.retroarch.aarch64");  // replaced by an update
    EXPECT_EQ(emulatorIdFor("retroarch", o), "com.retroarch.aarch64");  // a first argument
    EXPECT_EQ(emulatorIdFor("/usr/bin/ppsspp", o), "");
    EXPECT_EQ(emulatorIdFor("", o), "");
    o.retroarch = "";
    EXPECT_EQ(emulatorIdFor("/usr/bin/retroarch", o), "");
}

void putFile(const std::string& path, const std::string& bytes) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
}

// The game sys.thimsy.game.pid names while /proc has it: by its exe link, else its first argument.
// Nothing for a process that has gone, a zombie (neither is there), a key that is no pid, or a
// program the table does not know.
TEST(LauncherEmulators, RunningFromTheGamePid) {
    compat_test::ScratchDir proc;
    ASSERT_FALSE(proc.path().empty());
    Options o;
    const std::vector<emudefs::Definition> none;  // not the build host's definition folders
    o.definitions = &none;
    auto running = [&](const std::string& pid) {
        return nanolinux::launcher::runningEmulatorsAt(proc.path(), pid, o);
    };
    const std::set<std::string> ra = {"com.retroarch.aarch64"};
    ASSERT_EQ(mkdir((proc / "100").c_str(), 0755), 0);
    ASSERT_EQ(symlink("/usr/bin/retroarch", (proc / "100/exe").c_str()), 0);
    EXPECT_EQ(running("100"), ra);
    ASSERT_EQ(mkdir((proc / "101").c_str(), 0755), 0);  // its exe can't be read: its first argument
    const char cmdline[] = "/usr/bin/retroarch\0-L\0/usr/lib/libretro/fbneo_libretro.so";
    putFile(proc / "101/cmdline", std::string(cmdline, sizeof cmdline));  // NUL-separated, NUL-ended
    EXPECT_EQ(running("101"), ra);
    ASSERT_EQ(mkdir((proc / "102").c_str(), 0755), 0);  // a zombie: no exe, an empty cmdline
    putFile(proc / "102/cmdline", "");
    EXPECT_TRUE(running("102").empty());
    ASSERT_EQ(mkdir((proc / "103").c_str(), 0755), 0);
    ASSERT_EQ(symlink("/usr/bin/ppsspp", (proc / "103/exe").c_str()), 0);
    EXPECT_TRUE(running("103").empty());
    EXPECT_TRUE(running("104").empty());  // gone
    for (const char* bad : {"", "0", "00", "10x", "-100", "../100", "12345678901"})
        EXPECT_TRUE(running(bad).empty()) << bad;
}

// The platform's launcher reads the session's key, not its own child: this test's process stands in
// for RetroArch (options.retroarch is its executable).
TEST_F(LauncherTest, RunningEmulatorsReadTheSessionsGame) {
    char self[PATH_MAX] = {};
    ASSERT_GT(readlink("/proc/self/exe", self, sizeof self - 1), 0);
    options.retroarch = self;
    std::unique_ptr<LinuxLauncher> l = make();
    EXPECT_TRUE(l->runningEmulators().empty());  // no game
    property_set(nanolinux::launcher::kGamePidKey, std::to_string(getpid()).c_str());
    EXPECT_EQ(l->runningEmulators(), (std::set<std::string>{"com.retroarch.aarch64"}));
    property_set(nanolinux::launcher::kGamePidKey, "");
    EXPECT_TRUE(l->runningEmulators().empty());
}

// RetroArch's files: the config every launch passes, its folder's config/ for "default", ready
// while that folder is there; "~/" (how RetroArch on Linux saves a path under its HOME) is the
// game's HOME, and every other path is as it is (no FUSE).
TEST(LauncherEmulators, RetroArchFiles) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    Options o;
    o.retroarchConfig = d / "ra/retroarch.cfg";
    o.home = d.path() + "/";
    nanoplat::RetroArchFiles f = nanolinux::launcher::retroarchFilesFor(o);
    EXPECT_FALSE(f.ready);  // no folder yet
    EXPECT_EQ(f.defaultConfig, d / "ra/retroarch.cfg");
    EXPECT_EQ(f.launchConfig, f.defaultConfig);
    EXPECT_EQ(f.defaultConfigDir, d / "ra/config");
    ASSERT_EQ(mkdir((d / "ra").c_str(), 0755), 0);
    f = nanolinux::launcher::retroarchFilesFor(o);
    EXPECT_TRUE(f.ready);
    ASSERT_TRUE(static_cast<bool>(f.raw));
    EXPECT_EQ(f.raw("~/.config/retroarch/config"), d / ".config/retroarch/config");
    EXPECT_EQ(f.raw("~"), d.path());
    EXPECT_EQ(f.raw("~user/x"), "~user/x");
    EXPECT_EQ(f.raw("/storage/emulated/0/RetroArch"), "/storage/emulated/0/RetroArch");

    // No HOME at all: the folder that holds the config's .config.
    const char* env = getenv("HOME");
    const std::string saved = env ? env : "";
    unsetenv("HOME");
    const nanoplat::RetroArchFiles image = nanolinux::launcher::retroarchFilesFor(Options());
    if (env) setenv("HOME", saved.c_str(), 1);
    EXPECT_EQ(image.defaultConfig, "/storage/.config/retroarch/retroarch.cfg");
    EXPECT_EQ(image.defaultConfigDir, "/storage/.config/retroarch/config");
    EXPECT_EQ(image.raw("~/.config/retroarch/config/remaps"), "/storage/.config/retroarch/config/remaps");
}

// ---- LAUNCH-NANO (CU-LAUNCH-NANO) ----

using nanolinux::launcher::GameFacts;
using nanolinux::launcher::LaunchPlan;
using nanolinux::launcher::PlanContext;

PlanContext context(const std::string& card = std::string()) {
    PlanContext c;
    c.appendPath = "/run/thimsy/ra-append.cfg";
    c.cardRoot = card;
    return c;
}

LaunchRequest packageRequest(const std::string& package, const std::string& rom, const std::string& system = "") {
    LaunchRequest r;
    r.kind = LaunchRequest::Kind::Package;
    r.package = package;
    r.rom = rom;
    r.system = system;
    r.trigger = "sys.gammaos.nano.do_launch";
    return r;
}

LaunchRequest coreRequest(const std::string& core, const std::string& rom) {
    LaunchRequest r;
    r.kind = LaunchRequest::Kind::Core;
    r.package = nanolinux::launcher::kRetroarchPackage;
    r.core = "/data/data/com.retroarch.aarch64/cores/" + core + "_libretro_android.so";
    r.rom = rom;
    r.trigger = "sys.gammaos.nano.do_launch";
    return r;
}

// RetroArch's launch: the frontend entry's fields, the core's file, the BIOS folder with and without
// a card (CU-EMU-DEFS-6's targets).
TEST(LauncherPlan, RetroArchFromItsDefinition) {
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(ppssppDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("snes9x", "/storage/9602-C755/snes/a.sfc"), defs, context(),
                                             &plan, &err))
            << err;
    EXPECT_EQ(plan.definition, "retroarch");
    EXPECT_EQ(plan.kind, "retroarch");
    EXPECT_EQ(plan.package, "com.retroarch.aarch64");
    EXPECT_EQ(plan.entry, "retroarch");
    EXPECT_EQ(plan.hook, "linked");
    EXPECT_EQ(plan.display, "kms");
    EXPECT_EQ(plan.close, "retroarch");
    EXPECT_EQ(plan.closeGraceMs, 5000);
    EXPECT_EQ(plan.exitKey, "hotkey+start");
    EXPECT_EQ(plan.rotationMode, "none");   // RetroArch turns itself (video_rotation, CU-W40-D2-4)
    EXPECT_TRUE(plan.retroarch);
    EXPECT_EQ(plan.core, "snes9x");
    EXPECT_EQ(plan.corePath, "/usr/lib/libretro/snes9x_libretro.so");
    EXPECT_EQ(plan.rom, "/storage/9602-C755/snes/a.sfc");
    EXPECT_EQ(plan.systemDirectory, "/storage/.config/retroarch/system");
    EXPECT_TRUE(plan.env.empty());
    ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("snes9x", ""), defs, context("/storage/9602-C755"), &plan,
                                             &err));
    EXPECT_EQ(plan.systemDirectory, "/storage/9602-C755/emulator_config/retroarch/system");
    EXPECT_EQ(plan.argv.back(), "/run/thimsy/ra-append.cfg");   // no content
}

// A standalone from its definition (Q-14): the ROM as a path, never a content URI (ffcbd5e1), the
// entry's environment, its id or emu:<id> as the package, and the refusals.
TEST(LauncherPlan, StandaloneFromItsDefinition) {
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(ppssppDef())};
    LaunchPlan plan;
    std::string err;
    const std::string rom = "/storage/1234-ABCD/ROMs/PSP/Game (USA) [v1.01].iso";
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom, "psp"), defs, context(), &plan,
                                             &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen", rom}));
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}}));
    EXPECT_EQ(plan.kind, "standalone");
    EXPECT_EQ(plan.hook, "preload");
    EXPECT_EQ(plan.close, "sigterm");
    EXPECT_EQ(plan.firstFrameTimeoutS, 30);
    EXPECT_TRUE(plan.sdl);
    EXPECT_FALSE(plan.retroarch);
    EXPECT_TRUE(plan.corePath.empty());
    EXPECT_EQ(plan.package, "org.ppsspp.ppsspp");
    for (const std::string& a : plan.argv) EXPECT_EQ(a.find("content://"), std::string::npos) << a;
    // The other package, the id (Launch App's) and emu:<id> name the same definition, and the launch goes
    // by the one name its settings are kept under (Applications').
    for (const char* p : {"org.ppsspp.ppssppgold", "ppsspp", "emu:ppsspp"}) {
        ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest(p, rom), defs, context(), &plan, &err)) << p << err;
        EXPECT_EQ(plan.definition, "ppsspp") << p;
        EXPECT_EQ(plan.package, "org.ppsspp.ppsspp") << p;
    }
    // The app alone (the Apps list): no {file.path}.
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", ""), defs, context(), &plan, &err));
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen"}));
    // No definition names it.
    EXPECT_FALSE(nanolinux::launcher::planFor(packageRequest("org.vita3k.emulator", rom), defs, context(), &plan, &err));
    EXPECT_NE(err.find("org.vita3k.emulator"), std::string::npos) << err;
    // Not shown on this device (OA-22).
    std::string text = ppssppDef();
    text.insert(text.rfind('}'), R"(, "devices": {"families": ["h700"]})");
    const std::vector<emudefs::Definition> h700 = {parseDef(text)};
    PlanContext arc = context();
    arc.facts.family = "rk3566";
    EXPECT_FALSE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom), h700, arc, &plan, &err));
    EXPECT_NE(err.find("not shown"), std::string::npos) << err;
}

// SeedlessDS's Linux frontend (parity-17; mods/emulators/seedlessds.json as shipped): the game by
// its path under Android's package, HOME=/storage, the plane hook linked (built against
// thimsy-sdl2), Thimsy SDL's rotation, and SIGTERM with 5 s so it saves backup memory first.
std::string seedlessDef() {
    return R"({"schema": 1, "id": "seedlessds", "name": "SeedlessDS", "kind": "standalone",
  "packages": ["com.seedlessds.app"], "systems": ["nds"], "defaults": [{"system": "nds"}],
  "extensions": [".nds", ".zip"],
  "config": {"home": "/storage/.config/seedlessds",
             "main": "/storage/.config/seedlessds/shared_prefs/seedless_config.xml"},
  "bios": [{"slot": "seedlessds", "dir": "{home}/system"}],
  "launch": {"linux": [{"id": "seedlessds", "argv": ["/usr/bin/seedlessds", "{file.path}"],
    "env": {"HOME": "/storage", "SDL_TOUCH_MOUSE_EVENTS": "0"}, "hook": "linked", "display": "kms",
    "sdl": true, "rotation": {"mode": "sdl"}, "first_frame_timeout_s": 20,
    "close": {"step": "sigterm", "grace_ms": 5000}, "exit_key": "hotkey+start"}]}})";
}

// A program Close Game asks to end itself (Flycast's close.clean, CU-CLOSE58-1): the stage reads it.
TEST(LauncherPlan, ACleanCloseReachesLaunchJson) {
    std::string def = seedlessDef();
    const std::string plain = R"("grace_ms": 5000})";
    ASSERT_NE(def.find(plain), std::string::npos);
    def.replace(def.find(plain), plain.size(), R"("grace_ms": 5000, "clean": true})");
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(def)};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.seedlessds.app", "/r/nds/a.nds", "nds"), defs,
                                             context(), &plan, &err))
            << err;
    EXPECT_TRUE(plan.closeClean);
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(plan, GameFacts(), {}), &v));
    ASSERT_NE(v.find("close_clean"), nullptr);
    EXPECT_TRUE(v.find("close_clean")->asBool());
    EXPECT_EQ(v.getString("close"), "sigterm");
}

TEST(LauncherPlan, SeedlessDsFromItsDefinition) {
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(seedlessDef())};
    LaunchPlan plan;
    std::string err;
    const std::string rom = "/storage/1234-ABCD/roms/nds/Game (USA).nds";
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.seedlessds.app", rom, "nds"), defs, context(), &plan,
                                             &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/seedlessds", rom}));
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}, {"SDL_TOUCH_MOUSE_EVENTS", "0"}}));
    EXPECT_EQ(plan.kind, "standalone");
    EXPECT_EQ(plan.definition, "seedlessds");
    EXPECT_EQ(plan.package, "com.seedlessds.app");
    EXPECT_EQ(plan.hook, "linked");
    EXPECT_EQ(plan.display, "kms");
    EXPECT_EQ(plan.close, "sigterm");
    EXPECT_EQ(plan.closeGraceMs, 5000);
    EXPECT_EQ(plan.exitKey, "hotkey+start");
    EXPECT_EQ(plan.rotationMode, "sdl");
    EXPECT_EQ(plan.firstFrameTimeoutS, 20);
    EXPECT_TRUE(plan.sdl);
    EXPECT_FALSE(plan.retroarch);
    EXPECT_TRUE(plan.corePath.empty());
}

// Parity item 19 (Q6): a start with no content (Applications) takes a standalone's "app" entry; content
// never does, so the "app" entry's own argv and options run only for the program alone.
TEST(LauncherPlan, AnApplicationsStartTakesTheAppEntry) {
    std::string text = ppssppDef();
    const std::string app = R"(, {"id": "app", "argv": ["/usr/bin/ppsspp", "--fullscreen", "--app"],
    "env": {"HOME": "/storage"}, "hook": "preload", "sdl": true, "rotation": {"mode": "sdl"},
    "first_frame_timeout_s": 30, "close": {"step": "sigterm", "grace_ms": 4000}, "exit_key": "hotkey+start"})";
    const size_t entriesEnd = text.rfind("]}}");
    ASSERT_NE(entriesEnd, std::string::npos);
    text.insert(entriesEnd, app);
    const std::vector<emudefs::Definition> defs = {parseDef(text)};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen", "--app"}));
    const std::string rom = "/storage/1234-ABCD/ROMs/PSP/a.iso";
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom, "psp"), defs, context(), &plan,
                                             &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen", rom}));
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom), defs, context(), &plan, &err))
            << err;   // no system named: still the content entry, never "app"
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen", rom}));
}

// CU-ARCD-RA-MENU: RetroArch from Applications. It has no "app" entry: its own one starts without the core
// and the game, so RetroArch opens its menu, closed as every RetroArch is and with a game's BIOS folder.
TEST(LauncherPlan, RetroArchFromApplicationsOpensItsMenu) {
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(ppssppDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.retroarch.aarch64", ""), defs,
                                             context("/storage/9602-C755"), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/retroarch", "--config",
                                                   "/storage/.config/retroarch/retroarch.cfg", "--appendconfig",
                                                   "/run/thimsy/ra-append.cfg"}));
    EXPECT_EQ(plan.definition, "retroarch");
    EXPECT_EQ(plan.kind, "retroarch");
    EXPECT_EQ(plan.package, "com.retroarch.aarch64");
    EXPECT_EQ(plan.hook, "linked");
    EXPECT_EQ(plan.close, "retroarch");
    EXPECT_TRUE(plan.retroarch);
    EXPECT_EQ(plan.core, "");
    EXPECT_EQ(plan.corePath, "");
    EXPECT_EQ(plan.rom, "");
    EXPECT_EQ(plan.systemDirectory, "/storage/9602-C755/emulator_config/retroarch/system");
}

// ScummVM's {file.content}: the game's ID on its file's first line (nanolaunch::readLaunchFileId).
TEST(LauncherPlan, ScummvmTakesTheGamesId) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::vector<emudefs::Definition> defs = {parseDef(scummvmDef())};
    FILE* f = fopen((d / "Beneath a Steel Sky.scummvm").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs("sky\n", f);
    fclose(f);
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", d / "Beneath a Steel Sky.scummvm"),
                                             defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/scummvm", "--fullscreen",
                                                   "--config=/storage/.config/scummvm/scummvm.ini", "sky"}));
    // A file with no ID is refused, as the menu refuses it.
    f = fopen((d / "empty.scummvm").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    EXPECT_FALSE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", d / "empty.scummvm"), defs,
                                              context(), &plan, &err));
    EXPECT_NE(err.find("no game ID"), std::string::npos) << err;
}

// Review fix for #17 and #28: RetroArch is turned once. The launcher writes its video_rotation at every
// launch (CU-W40-D2-4), so a retroarch-kind definition that asks for another turn (the shipped ones said
// "hook" until this fix, and thimsy-session then set THIMSY_TURN_COPY=1 as well) is planned as "none":
// launch.json carries no rotation_mode the session would turn by, and nothing is told to Thimsy's SDL.
TEST(LauncherPlan, ARetroArchLaunchIsNeverTurnedByAnythingElse) {
    for (const char* mode : {"hook", "sdl", "none"}) {
        std::string def = retroarchDef("");
        const std::string was = "\"rotation\": {\"mode\": \"none\"}";
        ASSERT_NE(def.find(was), std::string::npos);
        def.replace(def.find(was), was.size(), std::string("\"rotation\": {\"mode\": \"") + mode + "\"}");
        LaunchPlan plan;
        std::string err;
        ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("snes9x", "/storage/9602-C755/snes/a.sfc"),
                                                 {parseDef(def)}, context(), &plan, &err))
                << mode << ": " << err;
        EXPECT_TRUE(plan.retroarch);
        EXPECT_EQ(plan.rotationMode, "none") << mode;
        EXPECT_TRUE(plan.env.empty()) << mode;
        GameFacts facts;
        facts.panelRotation = 90;
        const std::string json = nanolinux::launcher::launchJson(plan, facts, {});
        EXPECT_NE(json.find("\"rotation_mode\": \"none\""), std::string::npos) << json;
        EXPECT_EQ(json.find("\"rotation_mode\": \"hook\""), std::string::npos) << json;
        // The one turn: RetroArch's own.
        EXPECT_NE(nanolinux::launcher::retroarchAppend(plan, facts, "/run/thimsy/autoconfig")
                          .find("video_rotation = \"3\""),
                  std::string::npos);
    }
}

// ORIENT D4d (CU-W40-D4-4): a hook rotation. The plane hook turns the game's frames (the session sets
// THIMSY_TURN_COPY from launch.json's rotation_mode), so an SDL program is told not to turn them too.
TEST(LauncherPlan, AHookRotationTellsThimsysSdlNotToTurn) {
    const std::string def = R"({"schema": 1, "id": "scummvm", "name": "ScummVM", "kind": "standalone",
  "packages": ["org.scummvm.scummvm"], "systems": ["scummvm"], "extensions": [".scummvm", ".svm"],
  "config": {"home": "/storage/.config/scummvm", "main": "/storage/.config/scummvm/scummvm.ini"},
  "launch": {"linux": [{"id": "scummvm", "argv": ["/usr/bin/scummvm", "--fullscreen"],
    "env": {"HOME": "/storage"}, "sdl": true, "rotation": {"mode": "hook"}}]}})";
    const std::vector<emudefs::Definition> defs = {parseDef(def)};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.rotationMode, "hook");
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}, {"THIMSY_SDL_ROTATE", "0"}}));
    EXPECT_NE(nanolinux::launcher::launchJson(plan, GameFacts{}, {}).find("\"rotation_mode\": \"hook\""),
              std::string::npos);
    // W40-D15c (CU-W40-D15-3): no hook named, so none in launch.json: the session's default for the kind.
    EXPECT_EQ(plan.hook, "");
    EXPECT_EQ(nanolinux::launcher::launchJson(plan, GameFacts{}, {}).find("\"hook\":"), std::string::npos);
    // Not an SDL program: nothing to tell.
    std::string other = def;
    other.replace(other.find("\"sdl\": true"), strlen("\"sdl\": true"), "\"sdl\": false");
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", ""), {parseDef(other)}, context(),
                                             &plan, &err))
            << err;
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}}));
}

// W40-D2e: a config rotation. ScummVM turns its own picture from scummvm.ini's rotation_mode (clockwise
// degrees), so Thimsy's SDL is told not to turn it, and the setting for the launch's rotation is
// written before the start: every time, whatever it was, and only that key.
std::string scummvmConfigRotationDef(const std::string& home) {
    return R"({"schema": 1, "id": "scummvm", "name": "ScummVM", "kind": "standalone",
  "packages": ["org.scummvm.scummvm"], "systems": ["scummvm"], "extensions": [".scummvm", ".svm"],
  "config": {"home": ")" + home + R"(", "main": ")" + home + R"(/scummvm.ini"},
  "launch": {"linux": [{"id": "scummvm",
    "argv": ["/usr/bin/scummvm", "--fullscreen", "--config={config}"],
    "env": {"HOME": "/storage"}, "sdl": true,
    "rotation": {"mode": "config", "values": {
      "0": {"scummvm": {"rotation_mode": "0"}}, "90": {"scummvm": {"rotation_mode": "270"}},
      "180": {"scummvm": {"rotation_mode": "180"}}, "270": {"scummvm": {"rotation_mode": "90"}, "x": {"k": "v"}}}}}]}})";
}

TEST(LauncherPlan, AConfigRotationWritesTheEmulatorsOwnSetting) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::string home = d / "scummvm";   // not made yet: the emulator's first start
    const std::vector<emudefs::Definition> defs = {parseDef(scummvmConfigRotationDef(home))};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.rotationMode, "config");
    EXPECT_EQ(plan.rotationFile, home + "/scummvm.ini");   // "{config}", the default
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}, {"THIMSY_SDL_ROTATE", "0"}}));
    // One rule a section, in the definition's order.
    const std::vector<android::njson::Value> rules = nanolinux::launcher::rotationRules(plan, 270);
    ASSERT_EQ(rules.size(), 2u);
    EXPECT_EQ(rules[0].getString("section"), "scummvm");
    EXPECT_EQ(rules[0].getString("mode"), "set");
    EXPECT_EQ(rules[1].getString("section"), "x");
    EXPECT_TRUE(nanolinux::launcher::rotationRules(plan, 45).empty());

    const std::string lock = d / "provision.lock";
    ASSERT_TRUE(nanolinux::launcher::applyRotationSettings(plan, 270, lock, &err)) << err;
    EXPECT_EQ(compat_test::readFile(home + "/scummvm.ini"), "[scummvm]\nrotation_mode = 90\n[x]\nk = v\n");
    // ScummVM rewrites its file; the user's other settings stay, the turn follows the launch (docked: 0).
    FILE* f = fopen((home + "/scummvm.ini").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs("[scummvm]\ngfx_mode=opengl\nrotation_mode=90\n\n[sky]\nrotation_mode=180\n", f);
    fclose(f);
    ASSERT_TRUE(nanolinux::launcher::applyRotationSettings(plan, 0, lock, &err)) << err;
    EXPECT_EQ(compat_test::readFile(home + "/scummvm.ini"),
              "[scummvm]\ngfx_mode=opengl\nrotation_mode = 0\n\n[sky]\nrotation_mode=180\n");
    // Review fix for #20: a settings file that could not be written is a failure, not "written".
    // Here the file is a link (never followed: the emulator's folder is the emulator's), so it keeps
    // the old turn and the launcher says so.
    ASSERT_EQ(0, rename((home + "/scummvm.ini").c_str(), (home + "/real.ini").c_str()));
    ASSERT_EQ(0, symlink((home + "/real.ini").c_str(), (home + "/scummvm.ini").c_str()));
    err.clear();
    EXPECT_FALSE(nanolinux::launcher::applyRotationSettings(plan, 270, lock, &err));
    EXPECT_NE(err.find("scummvm.ini could not be written"), std::string::npos) << err;
    EXPECT_EQ(compat_test::readFile(home + "/real.ini"),
              "[scummvm]\ngfx_mode=opengl\nrotation_mode = 0\n\n[sky]\nrotation_mode=180\n");
    ASSERT_EQ(0, unlink((home + "/scummvm.ini").c_str()));
    // And the lock that cannot be taken keeps its own message.
    err.clear();
    EXPECT_FALSE(nanolinux::launcher::applyRotationSettings(plan, 270, d / "none/provision.lock", &err));
    EXPECT_NE(err.find("lock"), std::string::npos) << err;
    // Any other mode writes nothing and keeps the SDL contract.
    LaunchPlan sdl;
    const std::vector<emudefs::Definition> ppsspp = {parseDef(ppssppDef())};
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", ""), ppsspp, context(), &sdl, &err))
            << err;
    EXPECT_TRUE(sdl.rotationFile.empty());
    EXPECT_EQ(sdl.env, (std::vector<EnvVar>{{"HOME", "/storage"}}));
    EXPECT_FALSE(nanolinux::launcher::applyRotationSettings(sdl, 270, lock, &err));
}

// CU-APPS-TURN-5: the image's own ScummVM definition. Thimsy's SDL turns the window (no THIMSY_SDL_ROTATE=0),
// and a turn an earlier image left in scummvm.ini is taken out at every launch, so nothing turns it twice.
TEST(LauncherPlan, ScummvmIsTurnedBySdlAloneAndItsOwnTurnIsTakenOut) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::string home = d / ".config/scummvm";
    ASSERT_EQ(0, mkdir((d / ".config").c_str(), 0755));
    ASSERT_EQ(0, mkdir(home.c_str(), 0755));
    std::string def = compat_test::readFile(THIMSY_EMULATORS_DIR "/scummvm.json");
    ASSERT_FALSE(def.empty());
    const std::string real = "/storage/.config/scummvm";
    for (size_t at; (at = def.find(real)) != std::string::npos;) def.replace(at, real.size(), home);
    const std::vector<emudefs::Definition> defs = {parseDef(def)};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.rotationMode, "sdl");
    for (const EnvVar& e : plan.env) EXPECT_NE(e.first, "THIMSY_SDL_ROTATE");
    for (int rotation : {270, 0, 90, 180}) {
        FILE* f = fopen((home + "/scummvm.ini").c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs("[scummvm]\ngfx_mode=opengl\nrotation_mode=90\n", f);
        fclose(f);
        ASSERT_TRUE(nanolinux::launcher::applyRotationSettings(plan, rotation, d / "provision.lock", &err)) << err;
        EXPECT_EQ(compat_test::readFile(home + "/scummvm.ini"), "[scummvm]\ngfx_mode=opengl\nrotation_mode = 0\n")
                << rotation;
    }
}

// A port: bash on its script, in the script's folder; a close by key goes to the stage as sigterm
// with the key beside it (STAGE-2).
TEST(LauncherPlan, PortRunsInItsFolder) {
    const std::vector<emudefs::Definition> defs = {parseDef(portDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:portmaster", "/storage/ports/Cave Story.sh", "ports"),
                                             defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/bin/bash", "/storage/ports/Cave Story.sh"}));
    EXPECT_EQ(plan.cwd, "/storage/ports");
    EXPECT_EQ(plan.kind, "port");
    EXPECT_EQ(plan.package, "emu:portmaster");
    EXPECT_EQ(plan.close, "sigterm");
    EXPECT_EQ(plan.closeKey, "KEY_ESC");
    EXPECT_EQ(plan.firstFrameTimeoutS, 60);
}

// W40-D10 (CU-W40-D10-1): PortMaster's own browser is an app with no game; Applications commits
// emu:portmaster-gui, and the plan runs its start script with nothing after it.
TEST(LauncherPlan, PortMasterOpensAsAnApp) {
    const std::vector<emudefs::Definition> defs = {parseDef(R"({"schema": 1, "id": "portmaster-gui",
  "name": "PortMaster", "kind": "app",
  "launch": {"linux": [{"id": "gui", "argv": ["/usr/share/thimsy/portmaster/start"],
    "env": {"HOME": "/storage"}, "sdl": true, "close": {"step": "sigterm", "grace_ms": 5000}}]}})")};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:portmaster-gui", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/share/thimsy/portmaster/start"}));
    EXPECT_EQ(plan.kind, "app");
    EXPECT_EQ(plan.package, "emu:portmaster-gui");
    EXPECT_TRUE(plan.rom.empty());
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}}));
}

// Joey64 (CU-JOEY64-LINUX-2, CU-GROUP-PARITY-B-3): mods/emulators/joey64.json's shape. A game from Nano and
// Joey64's own library both start joey64-run (its first-run answers, then /usr/bin/joey64) with Joey64's root,
// the linked hook, a JVM's 60 s first frame and a 15 s SIGTERM grace for its recovery-state write.
TEST(LauncherPlan, Joey64GameAndLibrary) {
    const char* entry = R"("env": {"HOME": "/storage", "JOEY64_HOME": "/storage/.local/share/joey64"}, "hook": "linked",
      "display": "kms", "sdl": true, "rotation": {"mode": "none"}, "first_frame_timeout_s": 60,
      "close": {"step": "sigterm", "grace_ms": 15000}, "exit_key": "hotkey+start")";
    const std::vector<emudefs::Definition> defs = {
        parseDef(std::string(R"({"schema": 1, "id": "joey64", "name": "Joey64", "kind": "standalone",
  "packages": ["com.joeysretro.joey64"], "systems": ["n64", "n64dd"], "extensions": [".z64", ".ndd"],
  "config": {"home": "/storage/.local/share/joey64"},
  "launch": {"linux": [{"id": "joey64", "argv": ["/usr/share/thimsy/joey64/joey64-run", "{file.path}"], )") +
                 entry + R"(}, {"id": "app", "argv": ["/usr/share/thimsy/joey64/joey64-run"], )" + entry + "}]}}")};
    LaunchPlan plan;
    std::string err;
    const std::string rom = "/storage/9602-C755/ROMs/n64dd/F-Zero X Expansion Kit (Japan).ndd";
    for (const char* sys : {"n64", "n64dd"}) {
        ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.joeysretro.joey64", rom, sys), defs, context(),
                                                 &plan, &err))
                << err;
        EXPECT_EQ(plan.definition, "joey64");
        EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/share/thimsy/joey64/joey64-run", rom}));
        EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"}, {"JOEY64_HOME", "/storage/.local/share/joey64"}}));
        EXPECT_EQ(plan.kind, "standalone");
        EXPECT_EQ(plan.hook, "linked");
        EXPECT_EQ(plan.display, "kms");
        EXPECT_EQ(plan.rotationMode, "none");   // joey64-run gives Joey64 the turn (CU-JOEY64-LINUX-12)
        EXPECT_EQ(plan.firstFrameTimeoutS, 60);
        EXPECT_EQ(plan.close, "sigterm");
        EXPECT_EQ(plan.closeGraceMs, 15000);
        EXPECT_EQ(plan.exitKey, "hotkey+start");
        EXPECT_TRUE(plan.sdl);
        EXPECT_EQ(plan.package, "com.joeysretro.joey64");
    }
    // Its library from Applications: the same app by its package, with no game, as on Android, so Keep
    // Running and Screen Orientation know it by the one name.
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.joeysretro.joey64", ""), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.definition, "joey64");
    EXPECT_EQ(plan.entry, "app");
    EXPECT_EQ(plan.package, "com.joeysretro.joey64");
    EXPECT_TRUE(plan.rom.empty());
    EXPECT_EQ(plan.hook, "linked");
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/share/thimsy/joey64/joey64-run"}));
    EXPECT_EQ(plan.closeGraceMs, 15000);
    EXPECT_EQ(plan.firstFrameTimeoutS, 60);
}

// The entry for the request's system, else the one with no systems of its own.
TEST(LauncherPlan, TheEntryForTheSystem) {
    const std::vector<emudefs::Definition> defs = {parseDef(R"({"schema": 1, "id": "mgba-sa", "name": "mGBA",
  "kind": "standalone", "packages": ["io.mgba.mgba"], "systems": ["gb", "gba"],
  "launch": {"linux": [
    {"id": "any", "argv": ["/usr/bin/mgba", "{file.path}"]},
    {"id": "gb", "systems": ["gb"], "argv": ["/usr/bin/mgba", "--gb", "{file.path}"]}]}})")};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("io.mgba.mgba", "/r/a.gb", "GB"), defs, context(), &plan,
                                             &err));
    EXPECT_EQ(plan.entry, "gb");
    EXPECT_EQ(plan.argv[1], "--gb");
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("io.mgba.mgba", "/r/a.gba", "gba"), defs, context(), &plan,
                                             &err));
    EXPECT_EQ(plan.entry, "any");
}

// C-7d/launch (nano-144 e78560cd): the shared disc rule hands a playlist to a core that opens .m3u
// and the chosen disc's own file to any other; the argv takes either as it is, and acceptsContent
// reads the same lists (the core's info file, a standalone's extensions).
TEST(LauncherPlan, MultiDiscArgv) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    ASSERT_EQ(mkdir((d / "info").c_str(), 0755), 0);
    FILE* f = fopen((d / "info/pcsx_rearmed_libretro.info").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs("display_name = \"Sony - PlayStation (PCSX ReARMed)\"\nsupported_extensions = \"bin|cue|img|m3u|pbp|chd\"\n", f);
    fclose(f);
    f = fopen((d / "info/yabasanshiro_libretro.info").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs("supported_extensions = \"bin|cue|iso|chd\"\n", f);
    fclose(f);
    const std::vector<emudefs::Definition> defs = {
            parseDef(retroarchDef(d.path())),
            parseDef(R"({"schema": 1, "id": "psx-sa", "name": "PSX", "kind": "standalone", "packages": ["com.psx.sa"],
  "systems": ["psx"], "extensions": [".cue", ".chd"],
  "launch": {"linux": [{"id": "psx", "argv": ["/usr/bin/psx", "-fullscreen", "{file.path}"]}]}})")};
    const emudefs::Definition& ra = defs[0];
    const emudefs::Definition& sa = defs[1];

    const std::string m3u = "/storage/9602-C755/psx/Final Fantasy VII (USA).m3u";
    const std::string disc2 = "/storage/9602-C755/psx/Final Fantasy VII (USA) (Disc 2).cue";
    LaunchPlan plan;
    std::string err;
    // pcsx_rearmed opens .m3u: the playlist (RetroArch starts on the disc its .ldci beside names).
    EXPECT_TRUE(nanolinux::launcher::acceptsContent(ra, ra.launch[0], "pcsx_rearmed", m3u));
    ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("pcsx_rearmed", m3u), defs, context(), &plan, &err)) << err;
    EXPECT_EQ(plan.argv.back(), m3u);
    // yabasanshiro does not: the chosen disc's own file, as the shared rule hands it.
    EXPECT_FALSE(nanolinux::launcher::acceptsContent(ra, ra.launch[0], "yabasanshiro", m3u));
    EXPECT_TRUE(nanolinux::launcher::acceptsContent(ra, ra.launch[0], "yabasanshiro", disc2));
    ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("yabasanshiro", disc2), defs, context(), &plan, &err)) << err;
    EXPECT_EQ(plan.argv.back(), disc2);
    // A standalone whose extensions leave .m3u out: the disc's own file.
    EXPECT_FALSE(nanolinux::launcher::acceptsContent(sa, sa.launch[0], "", m3u));
    EXPECT_TRUE(nanolinux::launcher::acceptsContent(sa, sa.launch[0], "", disc2));
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.psx.sa", disc2, "psx"), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/psx", "-fullscreen", disc2}));
    // A core with no info file: nothing to check against.
    EXPECT_TRUE(nanolinux::launcher::acceptsContent(ra, ra.launch[0], "snes9x", m3u));
}

// The same through a launch, with RetroArch's disc index file beside the playlist: the core gets the
// playlist, and the .ldci (NanoDiscs' writer's, or RetroArch's own) is not touched by the launcher.
TEST_F(LauncherTest, APlaylistLaunchLeavesTheLdciAlone) {
    script("exit 0\n");
    ASSERT_TRUE(writeExecutable(dir_ / "pcsx_rearmed_libretro.so", "", 0644));
    ASSERT_EQ(mkdir((dir_ / "info").c_str(), 0755), 0);
    ASSERT_TRUE(writeExecutable(dir_ / "info/pcsx_rearmed_libretro.info", "supported_extensions = \"cue|m3u\"\n", 0644));
    ASSERT_EQ(mkdir((dir_ / "psx").c_str(), 0755), 0);
    const std::string m3u = dir_ / "psx/Game.m3u";
    const std::string ldci = dir_ / "psx/Game.ldci";
    const std::string ldciText = "{\"image_index\": 1, \"image_path\": \"" + (dir_ / "psx/Game (Disc 2).cue") + "\"}";
    ASSERT_TRUE(writeExecutable(m3u, "Game (Disc 1).cue\nGame (Disc 2).cue\n", 0644));
    ASSERT_TRUE(writeExecutable(ldci, ldciText, 0644));
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(launchNow(*l, coreRequest("pcsx_rearmed", m3u), &err)) << err;
    std::optional<nanoplat::ChildExit> e = nanolinux::launcher::waitForChild(*l, 5);
    ASSERT_TRUE(e.has_value());
    const std::string text = compat_test::readFile(out);
    EXPECT_EQ(text.substr(0, text.find('\n')), "-L " + (dir_ / "pcsx_rearmed_libretro.so") + " --config " +
                                                       (dir_ / "retroarch.cfg") + " --appendconfig " + append + " " + m3u);
    EXPECT_EQ(compat_test::readFile(ldci), ldciText);
}

// S-17: System Language as the image's locales.
TEST(LauncherEnvironment, SystemLanguageAsALocale) {
    using nanolinux::launcher::posixLocale;
    EXPECT_EQ(posixLocale(""), "en_US.UTF-8");   // Nano's default
    EXPECT_EQ(posixLocale("en-US"), "en_US.UTF-8");
    EXPECT_EQ(posixLocale("de-DE"), "de_DE.UTF-8");
    EXPECT_EQ(posixLocale("pt-BR"), "pt_BR.UTF-8");
    EXPECT_EQ(posixLocale("pt-PT"), "pt_BR.UTF-8");   // the language's own region in System Language
    EXPECT_EQ(posixLocale("fr-CA"), "fr_FR.UTF-8");
    EXPECT_EQ(posixLocale("es"), "es_ES.UTF-8");
    EXPECT_EQ(posixLocale("zh-CN"), "zh_CN.UTF-8");
    EXPECT_EQ(posixLocale("zh-TW"), "zh_TW.UTF-8");
    EXPECT_EQ(posixLocale("zh-HK"), "zh_TW.UTF-8");   // as nanoInitLocaleFromSystem reads it
    EXPECT_EQ(posixLocale("zh-Hant-TW"), "zh_TW.UTF-8");
    EXPECT_EQ(posixLocale("zh-Hans-CN"), "zh_CN.UTF-8");
    EXPECT_EQ(posixLocale("zh-Hans-HK"), "zh_CN.UTF-8");   // the script wins over the region
    EXPECT_EQ(posixLocale("zh-Hans-MO"), "zh_CN.UTF-8");
    EXPECT_EQ(posixLocale("zh-Hant-HK"), "zh_TW.UTF-8");
    EXPECT_EQ(posixLocale("zh-MO"), "zh_TW.UTF-8");
    EXPECT_EQ(posixLocale("sr-Latn-RS"), "");
    EXPECT_EQ(posixLocale("iw-IL"), "he_IL.UTF-8");
    EXPECT_EQ(posixLocale("no-NO"), "nb_NO.UTF-8");
    EXPECT_EQ(posixLocale("nb_NO"), "nb_NO.UTF-8");
    EXPECT_EQ(posixLocale("ar-SA"), "ar_SA.UTF-8");
    EXPECT_EQ(posixLocale("id-ID"), "");   // System Language has no Indonesian
    const std::vector<std::string>& all = nanolinux::launcher::imageLocales();
    EXPECT_EQ(all.size(), 22u);
    EXPECT_EQ(std::set<std::string>(all.begin(), all.end()).size(), all.size());
    for (const std::string& loc : all) EXPECT_EQ(posixLocale(loc.substr(0, loc.find('.'))), loc);
}

// The game's variables: the pads, the language, the docked output (D-2c); never ALSA_CARD
// (AUDIO-ROUTE's, through the session).
TEST(LauncherEnvironment, TheGamesVariables) {
    GameFacts facts;
    facts.locale = "de-DE";
    facts.docked = true;
    facts.output = "HDMI-A-1";
    const std::vector<EnvVar> v = nanolinux::launcher::gameVariables(facts, "/run/x/db.txt");
    EXPECT_EQ(v, (std::vector<EnvVar>{{"SDL_JOYSTICK_HIDAPI", "0"},
                                      {"SDL_JOYSTICK_DISABLE_UDEV", "1"},
                                      {"SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0"},
                                      {"SDL_GAMECONTROLLERCONFIG_FILE", "/run/x/db.txt"},
                                      {"LANG", "de_DE.UTF-8"},
                                      {"LANGUAGE", "de_DE:de"},
                                      {"LC_MESSAGES", "de_DE.UTF-8"},
                                      {"THIMSY_OUTPUT", "HDMI-A-1"}}));
    for (const EnvVar& e : v) EXPECT_NE(e.first, "ALSA_CARD");
    facts.docked = false;
    facts.locale = "id-ID";
    EXPECT_EQ(nanolinux::launcher::gameVariables(facts).size(), 4u);   // no language, no output, no stick count
    // Later values win, in first-seen order.
    EXPECT_EQ(nanolinux::launcher::mergeVariables({{"HOME", "/storage"}, {"LANG", "C"}}, {{"LANG", "fr_FR.UTF-8"}}),
              (std::vector<EnvVar>{{"HOME", "/storage"}, {"LANG", "fr_FR.UTF-8"}}));
}

// How many sticks the handheld has, told to every program: ScummVM's D-pad moves its pointer with 0
// (gpl/patches/scummvm 0001), and PortMaster picks its ports' files by it. Not known: nothing is said.
TEST_F(LauncherTest, TheStickCountReachesTheProgram) {
    const auto said = []() {
        std::string out;
        for (const EnvVar& e : nanolinux::launcher::gameVariables(nanolinux::launcher::gameFactsNow()))
            if (e.first == "THIMSY_PAD_STICKS") out += "=" + e.second;
        return out;
    };
    EXPECT_EQ(said(), "");
    // An ro.* key is set once: a fresh store for each value.
    const auto saidWith = [&said](const char* value) -> std::string {
        compat_test::ScratchDir store;
        std::string err;
        if (!nanocompat::init(compat_test::storeOptions(store, false), &err)) return err;
        if (property_set("ro.thimsy.device.sticks", value) != 0) return "not set";
        return said();
    };
    for (const char* n : {"0", "1", "2"}) EXPECT_EQ(saidWith(n), std::string("=") + n);
    for (const char* bad : {"3", "-1", "none"}) EXPECT_EQ(saidWith(bad), "") << bad;
}

// The facts come from the store: the docked keys (DISP-OUT), the panel's rotation, padd's players.
TEST_F(LauncherTest, TheFactsFromTheStore) {
    GameFacts f = nanolinux::launcher::gameFactsNow();
    EXPECT_FALSE(f.docked);
    EXPECT_EQ(f.panelRotation, 0);
    EXPECT_EQ(f.players.size(), (size_t)nanolinux::launcher::kPlayers);
    property_set("persist.sys.locale", "fr-FR");
    property_set("sys.thimsy.display.docked", "1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("ro.thimsy.device.panel.rotation", "270");
    property_set("sys.thimsy.padd.player.2", "/dev/input/event9 045e:028e Xbox 360 Controller");
    EXPECT_TRUE(f.dualStack.empty());
    property_set("persist.gammaos.dualstack.pkgs", "com.example.exampleds,emu:melonds");
    property_set("persist.gammaos.dualstack.pkgs_1", "org.ppsspp.ppsspp");
    f = nanolinux::launcher::gameFactsNow();
    EXPECT_EQ(f.dualStack, (std::vector<std::string>{"com.example.exampleds", "emu:melonds", "org.ppsspp.ppsspp"}));
    EXPECT_EQ(f.locale, "fr-FR");
    EXPECT_TRUE(f.docked);
    EXPECT_EQ(f.output, "HDMI-A-1");
    EXPECT_EQ(f.panelRotation, 270);
    EXPECT_EQ(f.players[1], "/dev/input/event9 045e:028e Xbox 360 Controller");
    property_set("sys.thimsy.display.output", "panel");   // docked, but a dock notice holds the panel
    EXPECT_FALSE(nanolinux::launcher::gameFactsNow().docked);
}

// Dual Screen (review round 2, M5 and M6): the session never calls it docked, but with the monitor as
// the main screen it leases the game that monitor, so the launch is the monitor's: its connector, no
// turn. With the built-in screen as the main one the launch is the panel's, as on one screen.
TEST_F(LauncherTest, DualScreenFactsFollowTheMainScreen) {
    property_set("ro.thimsy.device.panel.rotation", "90");
    property_set("sys.thimsy.display.docked", "0");
    // The monitor is the main screen (session core/DisplayRoute.h: the output is its connector).
    property_set("sys.gammaos.display.main_now", "monitor");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    GameFacts f = nanolinux::launcher::gameFactsNow();
    EXPECT_FALSE(f.docked);
    EXPECT_TRUE(f.dualMonitor);
    EXPECT_EQ(f.output, "HDMI-A-1");
    EXPECT_TRUE(nanolinux::launcher::onMonitor(f));
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 0);
    // The built-in screen is the main one: the output is the panel, and so is the launch.
    property_set("sys.gammaos.display.main_now", "panel");
    property_set("sys.thimsy.display.output", "panel");
    f = nanolinux::launcher::gameFactsNow();
    EXPECT_FALSE(f.docked);
    EXPECT_FALSE(f.dualMonitor);
    EXPECT_EQ(f.output, "");
    EXPECT_FALSE(nanolinux::launcher::onMonitor(f));
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 270);
    // The two keys are two modules' and can disagree for a moment: a connector with no Dual Screen
    // arranged, or with the panel as the main screen, is not the game's monitor.
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_FALSE(nanolinux::launcher::onMonitor(nanolinux::launcher::gameFactsNow()));
    property_set("sys.gammaos.display.main_now", "");
    EXPECT_FALSE(nanolinux::launcher::onMonitor(nanolinux::launcher::gameFactsNow()));
    EXPECT_EQ(nanolinux::launcher::launchRotation(nanolinux::launcher::gameFactsNow()), 270);
    // Docked stays docked, whatever the Dual Screen key holds.
    property_set("sys.thimsy.display.docked", "1");
    f = nanolinux::launcher::gameFactsNow();
    EXPECT_TRUE(f.docked);
    EXPECT_FALSE(f.dualMonitor);
    EXPECT_EQ(f.output, "HDMI-A-1");
}

// A launch while a Main Screen trial is open: main_now reads "panel" and the output is the
// panel, but the trial was never kept (persist.gammaos.display.main is not "panel"), so the
// session leases the game the monitor -- the second screen -- and the launch is the monitor's.
TEST_F(LauncherTest, ALaunchDuringAMainScreenTrialIsTheMonitors) {
    property_set("ro.thimsy.device.panel.rotation", "90");
    property_set("sys.thimsy.display.docked", "0");
    property_set("sys.gammaos.display.main_now", "panel");
    property_set("sys.thimsy.display.output", "panel");
    property_set("sys.thimsy.display.second", "HDMI-A-1");
    property_set("persist.gammaos.display.main", "");
    GameFacts f = nanolinux::launcher::gameFactsNow();
    EXPECT_TRUE(f.dualMonitor);
    EXPECT_EQ(f.output, "HDMI-A-1");
    EXPECT_TRUE(nanolinux::launcher::onMonitor(f));
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 0);
    // Kept: the panel really is the main screen, and the launch is its.
    property_set("persist.gammaos.display.main", "panel");
    f = nanolinux::launcher::gameFactsNow();
    EXPECT_FALSE(f.dualMonitor);
    EXPECT_EQ(f.output, "");
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 270);
    // A trial with no second screen named is no monitor to launch on.
    property_set("persist.gammaos.display.main", "");
    property_set("sys.thimsy.display.second", "");
    f = nanolinux::launcher::gameFactsNow();
    EXPECT_FALSE(f.dualMonitor);
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 270);
}

// SDL's list starts with the players' devices, player 1 first, whatever their event numbers (OA-86): Flycast
// numbers its players by SDL's list and ScummVM takes its first pad. A player with no node is left out.
TEST(LauncherPads, SdlSeesThePlayersInOrder) {
    using nanolinux::launcher::sdlDeviceOrder;
    const std::vector<std::string> players = {
            "event7 5448:0001 Thimsy Gamepad", "event21 5448:0001 Thimsy Player 2", "",
            "event9 5448:0001 Thimsy Player 4", "- 5448:0001 Thimsy Player 5", "eventx 5448:0001 Thimsy Player 6"};
    EXPECT_EQ(sdlDeviceOrder(players), "/dev/input/event7:/dev/input/event21:/dev/input/event9");
    EXPECT_EQ(sdlDeviceOrder({}), "");
    EXPECT_EQ(sdlDeviceOrder({"", "- 5448:0001 Thimsy Player 2"}), "");
    GameFacts facts;
    facts.locale = "id-ID";   // no language variables
    facts.players = players;
    const std::vector<EnvVar> v = nanolinux::launcher::gameVariables(facts);
    ASSERT_EQ(v.size(), 5u);
    EXPECT_EQ(v.back(), (EnvVar{"SDL_JOYSTICK_DEVICE", "/dev/input/event7:/dev/input/event21:/dev/input/event9"}));
}

// The append config (LIBRARY-FORMAT.md 4.17; controls.md 11.3 items 1 and 2).
TEST(LauncherPads, TheAppendConfig) {
    LaunchPlan plan;
    plan.systemDirectory = "/storage/9602-C755/emulator_config/retroarch/system";
    GameFacts facts;
    facts.players = {"event5 5448:0001 Thimsy Gamepad", "event9 5448:0001 Thimsy Player 2"};
    const std::string text = nanolinux::launcher::retroarchAppend(plan, facts, "/run/thimsy/ra-autoconfig");
    const std::vector<std::string> lines = split(text, '\n');
    auto has = [&](const std::string& line) { return std::find(lines.begin(), lines.end(), line) != lines.end(); };
    EXPECT_TRUE(has("input_joypad_driver = \"udev\""));
    EXPECT_TRUE(has("input_autodetect_enable = \"true\""));
    EXPECT_TRUE(has("joypad_autoconfig_dir = \"/run/thimsy/ra-autoconfig\""));
    EXPECT_TRUE(has("system_directory = \"/storage/9602-C755/emulator_config/retroarch/system\""));
    // The ports are retroarch.cfg's own, bound once by name (OA-86): a launch says nothing of the players,
    // so a port the user binds to something else stays.
    for (const std::string& l : lines) EXPECT_EQ(l.find("input_player"), std::string::npos) << l;
    for (const std::string& l : lines) EXPECT_EQ(l.find("ALSA"), std::string::npos) << l;
    plan.systemDirectory.clear();
    EXPECT_EQ(nanolinux::launcher::retroarchAppend(plan, facts, "/x").find("system_directory"), std::string::npos);
}

// CU-ARCD-7: the RG ARC-D's own retroarch.cfg, saved by an image whose games had HOME=/. With HOME=/storage its
// "~/usr/share/libretro/info" is /storage/usr/share/libretro/info: no core information, and RetroArch crashed at
// the first GET_STATUS.
TEST(LauncherPads, FoldersSavedWithTheOldHomeAreGivenAgain) {
    const std::string append = "joypad_autoconfig_dir = \"/run/thimsy/ra-autoconfig\"\n";
    const std::string cfg =
            "assets_directory = \"~/usr/share/retroarch/assets\"\n"
            "content_history_path = \"~/.config/retroarch/playlists/builtin/content_history.lpl\"\n"
            "joypad_autoconfig_dir = \"~/run/thimsy/ra-autoconfig\"\n"
            "libretro_directory = \"~/usr/lib/libretro\"\n"
            "libretro_info_path = \"~/usr/share/libretro/info\"\n"
            "rgui_browser_directory = \"~/storage/7DF7-E3A0/ROMs\"\n"
            "# video_shader_dir = \"~/usr/share/x\"\n"
            "savefile_directory = \"~/7DF7-E3A0/saves\"\n"   // saved with HOME=/storage: right as it is
            "video_shader_dir = \"~/usr/share/retroarch/shaders\"";
    EXPECT_EQ(nanolinux::launcher::retroarchOldHomeFolders(cfg, append),
              "assets_directory = \"/usr/share/retroarch/assets\"\n"
              "libretro_directory = \"/usr/lib/libretro\"\n"
              "libretro_info_path = \"/usr/share/libretro/info\"\n"
              "rgui_browser_directory = \"/storage/7DF7-E3A0/ROMs\"\n"
              "video_shader_dir = \"/usr/share/retroarch/shaders\"\n");
    // A file of now, and none.
    EXPECT_EQ(nanolinux::launcher::retroarchOldHomeFolders(
                      "libretro_info_path = \"/usr/share/libretro/info\"\nsystem_directory = \"~/.config/x\"\n", append),
              "");
    EXPECT_EQ(nanolinux::launcher::retroarchOldHomeFolders("", append), "");
}

// W40-D2b (CU-W40-D2-4): the keys the image's RetroArch relies on, and the turned panel's. RetroArch's
// widgets, messages and input overlays are never written, turned or not: RetroArch leaves them out itself where
// it turns the picture and no plane does (CU-TURN-5), so a user's own setting stands.
TEST(LauncherPads, TheAppendConfigTurnsThePictureWithThePanel) {
    nanolinux::launcher::LaunchPlan plan;
    plan.retroarch = true;
    GameFacts facts;
    auto lines = [&] { return split(nanolinux::launcher::retroarchAppend(plan, facts, "/x"), '\n'); };
    auto has = [&](const std::string& line) {
        const std::vector<std::string> l = lines();
        return std::find(l.begin(), l.end(), line) != l.end();
    };
    auto usersOwn = [&] {
        for (const std::string& l : lines())
            for (const char* key : {"menu_enable_widgets", "video_font_enable", "input_overlay_enable"})
                EXPECT_EQ(l.find(key), std::string::npos) << l;
    };
    EXPECT_TRUE(has("stdin_cmd_enable = \"true\""));
    EXPECT_TRUE(has("video_driver = \"gl\""));
    EXPECT_TRUE(has("video_rotation = \"0\""));
    usersOwn();
    facts.panelRotation = 270;   // clockwise in device.json; video_rotation turns the other way (PanelTurn.h)
    EXPECT_TRUE(has("video_rotation = \"1\""));
    usersOwn();
    facts.panelRotation = 90;
    EXPECT_TRUE(has("video_rotation = \"3\""));
    usersOwn();
    facts.panelRotation = 180;
    EXPECT_TRUE(has("video_rotation = \"2\""));
    usersOwn();
    facts.panelRotation = 45;   // not a quarter turn: none
    EXPECT_TRUE(has("video_rotation = \"0\""));
    usersOwn();
    facts.panelRotation = 90;
    facts.docked = true;
    facts.output = "HDMI-A-1";   // a monitor is never turned
    EXPECT_TRUE(has("video_rotation = \"0\""));
    usersOwn();
    EXPECT_EQ(nanolinux::launcher::launchRotation(facts), 0);
    facts.output.clear();   // docked with no connector named: the panel
    EXPECT_EQ(nanolinux::launcher::launchRotation(facts), 270);
    EXPECT_TRUE(has("video_rotation = \"3\""));
    usersOwn();
    facts.docked = false;
    facts.panelRotation = -90;   // not a quarter turn the launcher knows: none
    EXPECT_TRUE(has("video_rotation = \"0\""));
    usersOwn();
    // Dual Screen with the monitor as the main screen (review round 2, M5): the monitor's, not the
    // panel's 90 degrees. With the built-in screen as the main one (no fact set): the panel's.
    facts.panelRotation = 90;
    facts.docked = false;
    facts.dualMonitor = true;
    facts.output = "HDMI-A-1";
    EXPECT_TRUE(has("video_rotation = \"0\""));
    usersOwn();
    EXPECT_EQ(nanolinux::launcher::launchRotation(facts), 0);
    facts.dualMonitor = false;
    facts.output.clear();
    EXPECT_TRUE(has("video_rotation = \"3\""));
    usersOwn();
}

// P-56: one autoconfig folder with the shipped set and padd's Thimsy Gamepad profile.

// CU-AUTOSAVE-OFF-1: the user's own Auto Save and Auto Load; Quick Resume adds only the resume launch's load
// (NanoAutoState_test.cpp has the rules).
TEST(LauncherPads, TheAppendConfigQuickResume) {
    nanolinux::launcher::LaunchPlan plan;
    plan.retroarch = true;
    GameFacts facts;
    auto has = [&](const std::string& line) {
        return nanolinux::launcher::retroarchAppend(plan, facts, "/x").find(line) != std::string::npos;
    };
    // Both keys at every launch, "false" too: config_save_on_exit may have kept a "true" in
    // retroarch.cfg (LIBRARY-FORMAT.md 4.17), and a kept auto load would load an older state.
    for (const bool quickResume : {false, true}) {
        plan.quickResume = quickResume;
        plan.resumeLoad = false;
        facts.userAutoState = {};
        EXPECT_TRUE(has("savestate_auto_save = \"false\""));
        EXPECT_TRUE(has("savestate_auto_load = \"false\""));
        facts.userAutoState = {true, false};
        EXPECT_TRUE(has("savestate_auto_save = \"true\""));
        EXPECT_TRUE(has("savestate_auto_load = \"false\""));
        facts.userAutoState = {false, true};
        EXPECT_TRUE(has("savestate_auto_save = \"false\""));
        EXPECT_TRUE(has("savestate_auto_load = \"true\""));
    }
    facts.userAutoState = {};
    plan.resumeLoad = true;
    EXPECT_TRUE(has("savestate_auto_save = \"false\""));
    EXPECT_TRUE(has("savestate_auto_load = \"true\""));
}

// parity-07: what a launch reads and writes of Quick Resume. The boot resume's one-shot flag gives
// that launch alone the auto load and is cleared; the session's record of a saved close is cleared
// at every launch, a refused one too; no launch turns RetroArch's auto save on, and each tells the session
// whether a power off saves it: Game Settings > Quick Resume and the Cap.
TEST_F(LauncherTest, QuickResumeAtEachLaunch) {
    using nanolinux::launcher::kLaunchAutosaveKey;
    using nanolinux::launcher::kLaunchResumeKey;
    using nanolinux::launcher::kQrClosedKey;
    script("exit 0\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    auto launchOnce = [&]() {
        return launchNow(*l, core(), &err) && nanolinux::launcher::waitForChild(*l, 5).has_value();
    };
    auto appendHas = [&](const std::string& line) {
        return compat_test::readFile(append).find(line) != std::string::npos;
    };

    // The resume launch.
    property_set(kQrClosedKey, "saved");
    property_set(kLaunchResumeKey, "1");
    ASSERT_TRUE(launchOnce()) << err;
    EXPECT_TRUE(appendHas("savestate_auto_load = \"true\""));
    EXPECT_TRUE(appendHas("savestate_auto_save = \"false\""));
    EXPECT_EQ(get(kLaunchResumeKey), "");
    EXPECT_EQ(get(kQrClosedKey), "");
    EXPECT_EQ(get(kLaunchAutosaveKey), "1");

    // The next launch: no auto load.
    property_set(kQrClosedKey, "graceful");   // an older image's record goes the same way
    ASSERT_TRUE(launchOnce()) << err;
    EXPECT_TRUE(appendHas("savestate_auto_load = \"false\""));
    EXPECT_TRUE(appendHas("savestate_auto_save = \"false\""));
    EXPECT_EQ(get(kLaunchAutosaveKey), "1");
    EXPECT_EQ(get(kQrClosedKey), "");

    // Quick Resume off: the session is told.
    property_set("persist.gammaos.nano.quick_resume", "0");
    ASSERT_TRUE(launchOnce()) << err;
    EXPECT_TRUE(appendHas("savestate_auto_save = \"false\""));
    EXPECT_EQ(get(kLaunchAutosaveKey), "0");

    // On, but the platform cannot (no RetroArch marker): the same.
    property_set("persist.gammaos.nano.quick_resume", "1");
    quickResumeCap = false;
    ASSERT_TRUE(launchOnce()) << err;
    EXPECT_TRUE(appendHas("savestate_auto_save = \"false\""));
    EXPECT_EQ(get(kLaunchAutosaveKey), "0");
    quickResumeCap = true;

    // A refused launch still clears the record.
    property_set(kQrClosedKey, "saved");
    EXPECT_FALSE(l->launch(packageRequest("org.ppsspp.ppsspp", "/r/a.iso"), &err));
    EXPECT_EQ(get(kQrClosedKey), "");
}

// CU-GROUP-PARITY-A-2: RetroArch's own Auto Save and Auto Load across launches, with a RetroArch that
// saves the running values into retroarch.cfg as it quits (config_save_on_exit).
TEST_F(LauncherTest, TheUsersAutoSaveAndLoadHoldAcrossLaunches) {
    using nanolinux::launcher::kLaunchAutosaveKey;
    using nanolinux::launcher::kLaunchResumeKey;
    script("exit 0\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    auto cfg = [&](const char* save, const char* load) {
        ASSERT_TRUE(writeExecutable(options.retroarchConfig,
                                    std::string("savestate_auto_save = \"") + save + "\"\nsavestate_auto_load = \"" +
                                        load + "\"\n", 0644));
    };
    auto launchOnce = [&](const char* save, const char* load) {
        ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
        ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
        const std::string text = compat_test::readFile(append);
        EXPECT_NE(text.find(std::string("savestate_auto_save = \"") + save + "\""), std::string::npos) << text;
        EXPECT_NE(text.find(std::string("savestate_auto_load = \"") + load + "\""), std::string::npos) << text;
    };
    // The boot's resume launch turns auto load on over the user's off, and RetroArch saves that.
    property_set(kLaunchResumeKey, "1");
    launchOnce("false", "true");
    cfg("false", "true");
    // It is not the user's: the next launch loads nothing by itself, with Quick Resume on or off.
    launchOnce("false", "false");
    cfg("false", "false");
    property_set("persist.gammaos.nano.quick_resume", "0");
    launchOnce("false", "false");
    // The user turns both on in RetroArch: they hold, and the session's record stays Quick Resume's.
    cfg("true", "true");
    launchOnce("true", "true");
    EXPECT_EQ(get(kLaunchAutosaveKey), "0");
    cfg("true", "true");
    launchOnce("true", "true");
    property_set("persist.gammaos.nano.quick_resume", "1");
    cfg("true", "true");
    launchOnce("true", "true");
    EXPECT_EQ(get(kLaunchAutosaveKey), "1");
    // And off again.
    cfg("false", "false");
    launchOnce("false", "false");
}

// CU-ARCD-7: a launch gives RetroArch the folders its settings file names wrongly, and leaves the file alone.
TEST_F(LauncherTest, FoldersOfTheOldHomeAreInTheLaunchsConfig) {
    script("exit 0\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    const std::string cfg = "libretro_info_path = \"~/usr/share/libretro/info\"\n";
    ASSERT_TRUE(writeExecutable(options.retroarchConfig, cfg, 0644));
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    const std::string text = compat_test::readFile(append);
    EXPECT_NE(text.find("\nlibretro_info_path = \"/usr/share/libretro/info\"\n"), std::string::npos) << text;
    EXPECT_EQ(compat_test::readFile(options.retroarchConfig), cfg);
}

// CU-AUTOSAVE-OFF-1: an older image turned auto save on at every launch for Quick Resume, and RetroArch wrote
// it into retroarch.cfg. After the update it is off; one the user had turned on stays on.
TEST_F(LauncherTest, AnOlderImagesAutoSaveIsNotTakenForTheUsers) {
    using nanolinux::launcher::kRetroarchAutoStateKey;
    script("exit 0\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    for (const bool users : {false, true}) {
        SCOPED_TRACE(users);
        property_set(kRetroarchAutoStateKey, users ? "1010 1.0 5" : "0010 1.0 5");
        ASSERT_TRUE(writeExecutable(options.retroarchConfig, "savestate_auto_save = \"true\"\n", 0644));
        for (int launch = 0; launch < 2; ++launch) {   // the second reads the new image's own record
            ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
            ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
            EXPECT_NE(compat_test::readFile(append).find(std::string("savestate_auto_save = \"") +
                                                         (users ? "true" : "false") + "\""),
                      std::string::npos);
        }
    }
}

// CU-AUTOSAVE-OFF-4: with Auto Load on and Auto Save off, the state a power off made loads at the resume and
// not at every launch after it. It is renamed beside the game with its picture, never deleted, and a state of
// the user's own is never touched.
TEST_F(LauncherTest, QuickResumesStateLoadsOnceForAutoLoadAlone) {
    using nanolinux::launcher::kLaunchResumeKey;
    using nanolinux::launcher::kQrClosedKey;
    script("exit 0\n");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    const std::string rom = dir_ / "a.sfc", state = dir_ / "a.state.auto", aside = dir_ / "a.nano-resume.state.auto";
    auto there = [](const std::string& path) { return access(path.c_str(), F_OK) == 0; };
    auto write = [&](const std::string& path, const std::string& text) {
        ASSERT_TRUE(writeExecutable(path, text, 0644));
    };
    auto launchOnce = [&]() {
        ASSERT_TRUE(launchNow(*l, core(rom), &err)) << err;
        ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    };
    write(options.retroarchConfig, "savestate_auto_load = \"true\"\nsavestates_in_content_dir = \"true\"\n");
    write(rom, "rom");

    // The game runs, and the power off writes its state; the next boot resumes it.
    launchOnce();
    write(state, "made by Quick Resume");
    write(state + ".png", "its picture");
    property_set(kQrClosedKey, "saved");
    property_set(kLaunchResumeKey, "1");
    launchOnce();
    EXPECT_TRUE(there(state));
    // Launched again: from its start.
    launchOnce();
    EXPECT_FALSE(there(state));
    EXPECT_EQ(compat_test::readFile(aside), "made by Quick Resume");
    EXPECT_EQ(compat_test::readFile(aside + ".png"), "its picture");

    // A state of the user's (made while Auto Save was on, or copied there): it loads as they asked.
    write(state, "the user's");
    launchOnce();
    launchOnce();
    EXPECT_EQ(compat_test::readFile(state), "the user's");
    EXPECT_EQ(compat_test::readFile(aside), "made by Quick Resume");

    // A power off that saved nothing leaves no trace: the file there is still the user's.
    property_set(kQrClosedKey, "");
    launchOnce();
    EXPECT_TRUE(there(state));
}

namespace {

// The user has retroarch.cfg as `cfg`; the games' states lie beside them.
class QuickResumesState : public LauncherTest {
 protected:
    void start(const std::string& cfg) {
        script("exit 0\n");
        l_ = make();
        ASSERT_TRUE(writeExecutable(options.retroarchConfig, cfg + "savestates_in_content_dir = \"true\"\n", 0644));
    }
    void launchOnce(const char* rom, bool resume = false) {
        std::string err;
        if (resume) property_set(nanolinux::launcher::kLaunchResumeKey, "1");
        ASSERT_TRUE(launchNow(*l_, core(dir_ / rom), &err)) << err;
        ASSERT_TRUE(nanolinux::launcher::waitForChild(*l_, 5).has_value());
    }
    // A power off after the last launch: the session recorded it as saved, and `rom`'s state is this one
    // ("" for a state that went elsewhere).
    void powerOff(const std::string& state, const std::string& text) {
        if (!state.empty()) {
            ASSERT_TRUE(writeExecutable(state, text, 0644));
        }
        property_set(nanolinux::launcher::kQrClosedKey, "saved");
    }
    static bool there(const std::string& path) { return access(path.c_str(), F_OK) == 0; }
    std::unique_ptr<LinuxLauncher> l_;
};

}  // namespace

// Another game is started after the boot, or the resume is turned off: the state is noted all the same. The
// player's place then loads once by their own Auto Load, and is put aside only after that.
TEST_F(QuickResumesState, IsNotedByWhateverLaunchComesNextAndLoadsOnce) {
    start("savestate_auto_load = \"true\"\n");
    const std::string state = dir_ / "a.state.auto";
    launchOnce("a.sfc");
    powerOff(state, "made by Quick Resume");
    launchOnce("b.sfc");
    launchOnce("a.sfc");
    EXPECT_EQ(compat_test::readFile(state), "made by Quick Resume");
    launchOnce("a.sfc");
    EXPECT_FALSE(there(state));
    EXPECT_TRUE(there(dir_ / "a.nano-resume.state.auto"));
}

// States beside the game and sorted by its folder's name: RetroArch keeps them one folder below, so that is the
// state that loads once.
TEST_F(QuickResumesState, IsFoundWhereRetroArchSortsByTheGamesFolder) {
    start("savestate_auto_load = \"true\"\nsort_savestates_by_content_enable = \"true\"\n");
    const std::string folder = dir_.path().substr(dir_.path().find_last_of('/') + 1);
    ASSERT_EQ(mkdir((dir_ / folder).c_str(), 0755), 0);
    const std::string state = dir_ / (folder + "/a.state.auto"), beside = dir_ / "a.state.auto";
    ASSERT_TRUE(writeExecutable(beside, "the user's, from before the sorting", 0644));
    launchOnce("a.sfc");
    powerOff(state, "made by Quick Resume");
    launchOnce("a.sfc", true);
    EXPECT_TRUE(there(state));
    launchOnce("a.sfc");
    EXPECT_FALSE(there(state));
    EXPECT_TRUE(there(dir_ / (folder + "/a.nano-resume.state.auto")));
    EXPECT_TRUE(there(beside));
}

// The power off's state went elsewhere (an override of the state folder): the user's own file at the usual
// place is not taken for Quick Resume's.
TEST_F(QuickResumesState, AFileThePowerOffDidNotWriteStaysTheUsers) {
    start("savestate_auto_load = \"true\"\n");
    const std::string state = dir_ / "a.state.auto";
    ASSERT_TRUE(writeExecutable(state, "the user's", 0644));
    launchOnce("a.sfc");
    powerOff("", "");
    launchOnce("a.sfc", true);
    launchOnce("a.sfc");
    launchOnce("a.sfc");
    EXPECT_EQ(compat_test::readFile(state), "the user's");
    EXPECT_FALSE(there(dir_ / "a.nano-resume.state.auto"));
}

// Auto Load on for this game alone, by its override file in a core's folder.
TEST_F(QuickResumesState, AnOverrideThatLoadsItCountsAsAutoLoad) {
    start("rgui_config_directory = \"" + (dir_ / "ra-config") + "\"\n");
    const std::string state = dir_ / "a.state.auto", other = dir_ / "b.state.auto";
    ASSERT_EQ(mkdir((dir_ / "ra-config").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir_ / "ra-config/Snes9x").c_str(), 0755), 0);
    ASSERT_TRUE(writeExecutable(dir_ / "ra-config/Snes9x/a.cfg", "savestate_auto_load = \"true\"\n", 0644));
    launchOnce("a.sfc");
    powerOff(state, "a's");
    launchOnce("a.sfc", true);
    EXPECT_TRUE(there(state));
    launchOnce("a.sfc");
    EXPECT_FALSE(there(state));
    EXPECT_EQ(compat_test::readFile(dir_ / "a.nano-resume.state.auto"), "a's");
    // Another game has no such override: nothing loads its state, and it stays.
    launchOnce("b.sfc");
    powerOff(other, "b's");
    launchOnce("b.sfc", true);
    launchOnce("b.sfc");
    EXPECT_EQ(compat_test::readFile(other), "b's");
    // Overrides turned off in RetroArch: the file is not read.
    ASSERT_TRUE(writeExecutable(dir_ / "ra-config/Snes9x/b.cfg", "savestate_auto_load = \"true\"\n", 0644));
    ASSERT_TRUE(writeExecutable(options.retroarchConfig,
                                "rgui_config_directory = \"" + (dir_ / "ra-config") +
                                        "\"\nauto_overrides_enable = \"false\"\nsavestates_in_content_dir = \"true\"\n",
                                0644));
    launchOnce("b.sfc");
    EXPECT_TRUE(there(other));
}

TEST(LauncherPads, TheAutoconfigFolder) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    ASSERT_EQ(mkdir((d / "shipped").c_str(), 0755), 0);
    for (const char* n : {"Xbox 360 Controller.cfg", "Sony DualSense.cfg", "README.md"}) {
        FILE* f = fopen((d / "shipped/" + n).c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fclose(f);
    }
    const std::string padd = d / "input/autoconfig/udev";
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::prepareAutoconfig(d / "ra", d / "shipped", padd, &err)) << err;
    char target[PATH_MAX] = {};
    ASSERT_GT(readlink((d / "ra/udev/Xbox 360 Controller.cfg").c_str(), target, sizeof target - 1), 0);
    EXPECT_EQ(std::string(target), d / "shipped/Xbox 360 Controller.cfg");
    EXPECT_EQ(access((d / "ra/udev/Sony DualSense.cfg").c_str(), F_OK), 0);
    struct stat st;
    EXPECT_NE(lstat((d / "ra/udev/README.md").c_str(), &st), 0);   // .cfg files only
    memset(target, 0, sizeof target);
    ASSERT_GT(readlink((d / "ra/udev/Thimsy Gamepad.cfg").c_str(), target, sizeof target - 1), 0);
    EXPECT_EQ(std::string(target), padd + "/Thimsy Gamepad.cfg");   // dangling until padd writes it, which is fine
    for (int n = 2; n <= 16; n++) {   // every player's: RetroArch matches the profile by the device's name
        const std::string name = "Thimsy Player " + std::to_string(n) + ".cfg";
        memset(target, 0, sizeof target);
        ASSERT_GT(readlink((d / "ra/udev/" + name).c_str(), target, sizeof target - 1), 0) << name;
        EXPECT_EQ(std::string(target), padd + "/" + name);
        EXPECT_EQ(nanolinux::launcher::playerDeviceName(n) + ".cfg", name);
    }
    EXPECT_NE(lstat((d / "ra/udev/Thimsy Player 1.cfg").c_str(), &st), 0);
    // Once per boot for the shipped set (the marker); padd's link every time.
    FILE* f = fopen((d / "shipped/Later.cfg").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    ASSERT_EQ(unlink((d / "ra/udev/Thimsy Gamepad.cfg").c_str()), 0);
    ASSERT_TRUE(nanolinux::launcher::prepareAutoconfig(d / "ra", d / "shipped", padd, &err)) << err;
    EXPECT_NE(lstat((d / "ra/udev/Later.cfg").c_str(), &st), 0);
    EXPECT_EQ(lstat((d / "ra/udev/Thimsy Gamepad.cfg").c_str(), &st), 0);
    // A link under the marker's temporary name is not written through.
    f = fopen((d / "settings").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fputs("keep", f);
    fclose(f);
    ASSERT_EQ(unlink((d / "ra/udev/.thimsy-linked").c_str()), 0);
    ASSERT_EQ(symlink((d / "settings").c_str(), (d / "ra/udev/.thimsy-linked.tmp").c_str()), 0);
    ASSERT_TRUE(nanolinux::launcher::prepareAutoconfig(d / "ra", d / "shipped", padd, &err)) << err;
    EXPECT_EQ(compat_test::readFile(d / "settings"), "keep");
    ASSERT_EQ(lstat((d / "ra/udev/.thimsy-linked").c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    // No shipped set (a tier without the package): only padd's.
    ASSERT_TRUE(nanolinux::launcher::prepareAutoconfig(d / "ra2", d / "none", padd, &err)) << err;
    EXPECT_EQ(lstat((d / "ra2/udev/Thimsy Gamepad.cfg").c_str(), &st), 0);
}

// CU-IMAGE-APPS-2: C-BIOS for bluemsx, as linux/package/cbios installs it.
TEST(LauncherPads, SystemFilesAreCopiedWhereTheyAreMissing) {
    using nanolinux::launcher::copySystemFiles;
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::string rom("\0\1C-BIOS\n\r\0\xff", 12), big(32768, '\xc9');
    for (const char* n : {"from", "from/Machines", "from/Machines/MSX - C-BIOS", "from/Machines/MSX2+ - C-BIOS"})
        ASSERT_EQ(mkdir((d / n).c_str(), 0755), 0);
    const std::string msx = "/Machines/MSX - C-BIOS/", msx2p = "/Machines/MSX2+ - C-BIOS/";
    putFile(d / "from" + msx + "config.ini", "shipped");
    putFile(d / "from" + msx + "cbios_main_msx1.rom", big);
    putFile(d / "from" + msx2p + "config.ini", "shipped");
    putFile(d / "from" + msx2p + "cbios_sub.rom", rom);

    // Nothing there, the system folder itself included: all of it, byte for byte.
    std::string err;
    ASSERT_TRUE(copySystemFiles(d / "from", d / "card/system", &err)) << err;
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx + "config.ini"), "shipped");
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx + "cbios_main_msx1.rom"), big);
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx2p + "cbios_sub.rom"), rom);

    // The user's own config.ini, a file of theirs beside it and an entry of any other kind stay; the
    // missing one comes back.
    putFile(d / "card/system" + msx + "config.ini", "mine");
    putFile(d / "card/system" + msx + "MSX.rom", "mine too");
    ASSERT_EQ(unlink((d / "card/system" + msx + "cbios_main_msx1.rom").c_str()), 0);
    ASSERT_EQ(unlink((d / "card/system" + msx2p + "cbios_sub.rom").c_str()), 0);
    ASSERT_EQ(symlink("/nowhere/sub.rom", (d / "card/system" + msx2p + "cbios_sub.rom").c_str()), 0);
    ASSERT_TRUE(copySystemFiles(d / "from", d / "card/system", &err)) << err;
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx + "config.ini"), "mine");
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx + "MSX.rom"), "mine too");
    EXPECT_EQ(compat_test::readFile(d / "card/system" + msx + "cbios_main_msx1.rom"), big);
    struct stat st;
    ASSERT_EQ(lstat((d / "card/system" + msx2p + "cbios_sub.rom").c_str(), &st), 0);
    EXPECT_TRUE(S_ISLNK(st.st_mode));

    // The image has nothing for the core: no error, and no folder made.
    EXPECT_TRUE(copySystemFiles(d / "none", d / "card2/system", &err));
    EXPECT_NE(access((d / "card2").c_str(), F_OK), 0);

    // One folder that cannot be made is reported; the rest is still copied.
    ASSERT_EQ(mkdir((d / "card3").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((d / "card3/Machines").c_str(), 0755), 0);
    putFile(d / "card3/Machines/MSX - C-BIOS", "a file");
    err.clear();
    EXPECT_FALSE(copySystemFiles(d / "from", d / "card3", &err));
    EXPECT_NE(err.find("MSX - C-BIOS"), std::string::npos) << err;
    EXPECT_EQ(compat_test::readFile(d / "card3" + msx2p + "cbios_sub.rom"), rom);
}

TEST_F(LauncherTest, ACoresSystemFilesArePutInItsFolderAtItsLaunch) {
    script("exit 0\n");
    for (const char* n : {"shipped-system", "shipped-system/bluemsx", "shipped-system/bluemsx/Machines"})
        ASSERT_EQ(mkdir((dir_ / n).c_str(), 0755), 0);
    putFile(dir_ / "shipped-system/bluemsx/Machines/config.ini", "shipped");
    ASSERT_TRUE(writeExecutable(dir_ / "bluemsx_libretro.so", "", 0644));
    const std::string copied = dir_ / "system/Machines/config.ini";   // the definition's no_card_dir
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;   // snes9x
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    EXPECT_NE(access((dir_ / "system").c_str(), F_OK), 0);

    LaunchRequest r = core("/storage/1234-ABCD/ROMs/msx/a.rom");
    r.core = "/data/data/com.retroarch.aarch64/cores/bluemsx_libretro_android.so";
    ASSERT_TRUE(launchNow(*l, r, &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    EXPECT_EQ(compat_test::readFile(copied), "shipped");
}

// CU-ARCD-RA-MENU: RetroArch started from Applications names no core, and its menu can load any.
TEST_F(LauncherTest, EveryCoresSystemFilesAreThereForRetroArchsOwnMenu) {
    script("exit 0\n");
    for (const char* n : {"shipped-system", "shipped-system/bluemsx", "shipped-system/bluemsx/Machines",
                          "shipped-system/other", "system"})
        ASSERT_EQ(mkdir((dir_ / n).c_str(), 0755), 0);
    putFile(dir_ / "shipped-system/bluemsx/Machines/config.ini", "shipped");
    putFile(dir_ / "shipped-system/other/bios.bin", "shipped too");
    putFile(dir_ / "shipped-system/README", "no core's");
    putFile(dir_ / "system/bios.bin", "mine");
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(launchNow(*l, packageRequest("com.retroarch.aarch64", ""), &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    EXPECT_EQ(compat_test::readFile(dir_ / "system/Machines/config.ini"), "shipped");
    EXPECT_EQ(compat_test::readFile(dir_ / "system/bios.bin"), "mine");
    EXPECT_NE(access((dir_ / "system/README").c_str(), F_OK), 0);
}

// launch.json as linux/docs/session.md "Launches" reads it.
TEST(LauncherHandOff, LaunchJsonFields) {
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(ppssppDef())};
    LaunchPlan plan;
    std::string err;
    const std::string rom = "/storage/1234-ABCD/ROMs/PSP/a \"quoted\" game.iso";
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom, "psp"), defs, context(), &plan,
                                             &err));
    GameFacts facts;
    facts.locale = "ja-JP";
    facts.panelRotation = 270;
    std::vector<EnvVar> vars = nanolinux::launcher::gameVariables(facts);
    vars.emplace_back("HOME", "/storage/nano");   // Nano's value wins over the definition's
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(plan, facts, vars), &v));
    EXPECT_EQ(v.getInt("version"), 1);
    EXPECT_EQ(v.getString("definition"), "ppsspp");
    EXPECT_EQ(v.getString("definition_from"), "image");
    EXPECT_EQ(v.getString("kind"), "standalone");
    const android::njson::Value* argv = v.find("argv");
    ASSERT_TRUE(argv != nullptr && argv->isArray());
    ASSERT_EQ(argv->arr.size(), 3u);
    EXPECT_EQ(argv->arr[2].asString(), rom);
    const android::njson::Value* env = v.find("env");
    ASSERT_TRUE(env != nullptr && env->isObject());
    EXPECT_EQ(env->getString("HOME"), "/storage/nano");
    EXPECT_EQ(env->getString("LANG"), "ja_JP.UTF-8");
    EXPECT_EQ(env->getString("SDL_JOYSTICK_HIDAPI"), "0");
    EXPECT_EQ(env->getString("SDL_JOYSTICK_DISABLE_UDEV"), "1");
    EXPECT_EQ(env->find("ALSA_CARD"), nullptr);
    EXPECT_EQ(env->find("THIMSY_OUTPUT"), nullptr);
    EXPECT_EQ(v.find("output"), nullptr);   // the stage's default connector
    EXPECT_EQ(v.getInt("rotation", -1), 90);   // counter-clockwise for programs (PanelTurn.h)
    EXPECT_EQ(v.getString("hook"), "preload");
    EXPECT_EQ(v.getString("display"), "kms");
    EXPECT_EQ(v.getString("rom"), rom);
    EXPECT_EQ(v.getString("close"), "sigterm");
    EXPECT_EQ(v.find("close_clean"), nullptr);   // Close Game stops it at once
    EXPECT_EQ(v.getInt("first_frame_timeout_s"), 30);
    EXPECT_EQ(v.getString("system"), "psp");
    EXPECT_EQ(v.getString("package"), "org.ppsspp.ppsspp");
    EXPECT_EQ(v.find("sdl"), nullptr);   // the session's default, system: the definition's sdl is no preload
    // The same emulator from a definition of the user's.
    std::vector<emudefs::Definition> own = defs;
    own[1].origin = emudefs::Origin::User;
    LaunchPlan ownPlan;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom, "psp"), own, context(), &ownPlan,
                                             &err));
    android::njson::Value ownJson;
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(ownPlan, facts, vars), &ownJson));
    EXPECT_EQ(ownJson.getString("definition_from"), "user");
    EXPECT_EQ(v.find("dual_stack"), nullptr);   // not on Dual-Stack Display's list
    // On the list (CU-DUAL-PANEL-8): the session leases it both panels.
    facts.dualStack = {"com.example.exampleds", "org.ppsspp.ppsspp"};
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(plan, facts, vars), &v));
    EXPECT_EQ(v.getString("dual_stack"), "1");
    // Docked (D-2c): the connector, rotation 0, THIMSY_OUTPUT.
    facts.docked = true;
    facts.output = "HDMI-A-1";
    ASSERT_TRUE(android::njson::parse(
            nanolinux::launcher::launchJson(plan, facts, nanolinux::launcher::gameVariables(facts)), &v));
    EXPECT_EQ(v.getString("output"), "HDMI-A-1");
    EXPECT_EQ(v.getInt("rotation", -1), 0);
    EXPECT_EQ(v.find("env")->getString("THIMSY_OUTPUT"), "HDMI-A-1");
    EXPECT_EQ(v.find("dual_stack"), nullptr);   // docked: the TV, not the two panels
    // Dual Screen with the monitor as the main screen (review round 2, M5 and M6): as docked, the
    // connector (thimsy-stage watches it for an unplug), rotation 0 and THIMSY_OUTPUT.
    facts.docked = false;
    facts.dualStack.clear();
    facts.dualMonitor = true;
    ASSERT_TRUE(android::njson::parse(
            nanolinux::launcher::launchJson(plan, facts, nanolinux::launcher::gameVariables(facts)), &v));
    EXPECT_EQ(v.getString("output"), "HDMI-A-1");
    EXPECT_EQ(v.getInt("rotation", -1), 0);
    EXPECT_EQ(v.find("env")->getString("THIMSY_OUTPUT"), "HDMI-A-1");
    // Dual Screen with the built-in screen as the main one: the panel's launch, no output named.
    facts.dualMonitor = false;
    facts.output.clear();
    ASSERT_TRUE(android::njson::parse(
            nanolinux::launcher::launchJson(plan, facts, nanolinux::launcher::gameVariables(facts)), &v));
    EXPECT_EQ(v.find("output"), nullptr);
    EXPECT_EQ(v.getInt("rotation", -1), 90);   // counter-clockwise for programs (PanelTurn.h)
    EXPECT_EQ(v.find("env")->find("THIMSY_OUTPUT"), nullptr);
    facts.docked = true;   // the RetroArch launch below is the docked one, as before
    facts.output = "HDMI-A-1";
    // RetroArch's: linked, closed by its QUIT command.
    ASSERT_TRUE(nanolinux::launcher::planFor(coreRequest("snes9x", "/r/a.sfc"), defs, context(), &plan, &err));
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(plan, facts, {}), &v));
    EXPECT_EQ(v.getString("kind"), "retroarch");
    EXPECT_EQ(v.getString("hook"), "linked");
    EXPECT_EQ(v.getString("close"), "retroarch");
    EXPECT_EQ(v.getString("core"), "snes9x");
}

// O1's hand-off, the whole path: a commit through the control keys, then leaveQueued(): launch.json,
// the append config and the session's "launch" request; Nano starts nothing, sets no pid, and the
// handshake is cleared.
TEST_F(LauncherTest, TheLaunchIsHandedToTheSession) {
    using Leave = LinuxLauncher::Leave;
    script("exit 0\n");
    options.start = nanolinux::launcher::Start::HandOff;
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    EXPECT_EQ(launcher->start(), nanolinux::launcher::Start::HandOff);
    property_set("persist.sys.locale", "es-ES");
    property_set("sys.thimsy.padd.player.1", "/dev/input/event4 5448:0001 Thimsy Gamepad");
    const std::string rom = "/storage/1234-ABCD/ROMs/snes/a.sfc";
    android::commitLaunch(LaunchTuple()
                                  .romPath(rom)
                                  .game("snes", rom, "/c/snes9x_libretro_android.so")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64")
                                  .doLaunch("1"));
    ASSERT_TRUE(launcher->queued());
    EXPECT_TRUE(requests.empty());   // nothing is asked while the menu runs
    int pid = 0;
    ASSERT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::HandedOff);
    EXPECT_EQ(pid, -1);
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_EQ(get(nanolinux::launcher::kGamePidKey), "");   // the session's to write
    EXPECT_EQ(get("sys.gammaos.nano.launch_rom"), "");      // over for Nano
    EXPECT_EQ(display.joined(), "");                        // Nano's exit frees the card
    usleep(50 * 1000);
    EXPECT_NE(access(out.c_str(), F_OK), 0);                // no child
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("definition"), "retroarch");
    EXPECT_EQ(v.getString("rom"), rom);
    const android::njson::Value* argv = v.find("argv");
    ASSERT_TRUE(argv != nullptr);
    std::string joined;
    for (const android::njson::Value& a : argv->arr) joined += (joined.empty() ? "" : " ") + a.asString();
    EXPECT_EQ(joined, options.retroarch + " " + raArgs(rom));
    EXPECT_EQ(v.find("env")->getString("LANG"), "es_ES.UTF-8");
    const std::string appendText = compat_test::readFile(append);
    EXPECT_EQ(appendText.find("input_player"), std::string::npos) << appendText;   // the ports are not a launch's
    EXPECT_EQ(v.find("env")->getString("SDL_JOYSTICK_DEVICE"), "/dev/input/event4");
    EXPECT_NE(appendText.find("joypad_autoconfig_dir = \"" + options.runDir + "/ra-autoconfig\""), std::string::npos);
    EXPECT_EQ(access((options.runDir + "/launch.json.tmp").c_str(), F_OK), -1);   // renamed into place
    EXPECT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::NoLaunch);
    EXPECT_EQ(requests.size(), 1u);
}

// CU-BROWSER: a browser definition, and the intent file its {url} comes from.
std::string cogDef() {
    return R"({"schema": 1, "id": "cog", "name": "Cog", "kind": "app", "browser": true,
  "launch": {"linux": [{"id": "browser", "argv": ["/usr/libexec/thimsy/cog-start", "{url}"],
    "env": {"HOME": "/storage"}, "hook": "preload", "display": "kms", "sdl": false,
    "rotation": {"mode": "none"}, "first_frame_timeout_s": 30,
    "close": {"step": "sigterm", "grace_ms": 5000}, "exit_key": "hotkey+start"}]}})";
}
bool writeIntent(const std::string& path, const std::string& url) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const std::string intent = "-n\temu:cog/browser\t-a\tandroid.intent.action.VIEW\t-d\t" + url;
    const bool ok = fwrite(intent.data(), 1, intent.size(), f) == intent.size();
    return fclose(f) == 0 && ok;
}

// KEEPRUN (parity item 19): the hand-off with a launch of the same package parked behind the home. The
// request is "launch" whatever is parked: whether that copy comes back or makes way is the session's to say
// (its launch_test.cpp), never Nano's on a copy of the list, which an eviction may have changed. Nano has a
// copy that would make way closed first, for the settings it writes. launch.json is written in every case.
// One hand-off per test: Nano exits after it, so the launcher takes no second one.
class LauncherParkedTest : public LauncherTest {
 protected:
    const std::string rom = "/storage/1234-ABCD/ROMs/snes/a.sfc";

    void SetUp() override {
        LauncherTest::SetUp();
        nanolinux::launcher::setParkedProvision([this](const std::string& package) {
            // The writers stand down for an emulator that runs: it must be gone by now.
            provisioned.push_back(package + (installed->runningEmulators().count(package) ? " (running)" : ""));
            requests.push_back("provision");
        });
    }
    void TearDown() override {
        if (ending.joinable()) ending.join();
        nanolinux::launcher::setParkedProvision(nullptr);
        LauncherTest::TearDown();
    }

    std::string list() const { return options.runDir + "/parked.json"; }
    std::string other(int n, bool closing) const {
        return R"([{"n": )" + std::to_string(n) +
               R"(, "definition": "retroarch", "package": "com.retroarch.aarch64", "rom": "/other.sfc")" +
               (closing ? R"(, "closing": true}])" : "}]");
    }
    // thimsy-session's part: the parked launch named closes (listed as closing), and has ended after a
    // moment. launch.json is not there yet: nothing was written for the new game before the close.
    void sessionCloses(int n) {
        options.sessionRequest = [this, n](const std::string& verb) {
            requests.push_back(verb);
            if (verb != "launch:close:" + std::to_string(n)) return;
            EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);
            putFile(list(), other(n, true));
            endSoon();
        };
    }
    void endSoon() {
        ending = std::thread([this] {
            usleep(120 * 1000);
            putFile(list(), "[]");
        });
    }

    std::vector<std::string> provisioned;
    std::vector<emudefs::Definition> moreDefs;   // beside handOffFrom's own
    std::thread ending;
    std::function<void()> listed;   // run once parked.json is written, before the hand-off
    std::function<void()> settled;  // set: settleParked() goes first, as main_linux.cpp has it, then this

    // RetroArch's launch of rom handed off with parked.json holding PARKED.
    void handOff(const std::string& parked) {
        using Leave = LinuxLauncher::Leave;
        script("exit 0\n");
        options.start = nanolinux::launcher::Start::HandOff;
        LinuxLauncher* launcher = installPlatform();
        ASSERT_TRUE(launcher != nullptr);
        ASSERT_TRUE(mkdir(options.runDir.c_str(), 0755) == 0 || errno == EEXIST);
        FILE* f = fopen((options.runDir + "/parked.json").c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(parked.c_str(), f);
        fclose(f);
        if (listed) listed();
        android::commitLaunch(LaunchTuple()
                                      .romPath(rom)
                                      .game("snes", rom, "/c/snes9x_libretro_android.so")
                                      .core("/c/snes9x_libretro_android.so")
                                      .app("com.retroarch.aarch64")
                                      .doLaunch("1"));
        ASSERT_TRUE(launcher->queued());
        if (settled) {
            nanolinux::launcher::settleParked();
            settled();
        }
        int pid = 0;
        ASSERT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::HandedOff);
        android::njson::Value v;   // written first, always, with what the session compares
        ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
        EXPECT_EQ(v.getString("package"), "com.retroarch.aarch64");
        EXPECT_EQ(v.getString("rom"), rom);
    }

    // The hand-off of a request for definition DEF, whose program is made under the test's folder.
    void handOffFrom(const std::string& def, const std::string& program, const LaunchRequest& request,
                     const std::string& parked) {
        defs = {parseDef(def)};
        defs.insert(defs.end(), moreDefs.begin(), moreDefs.end());
        options.definitionsRoot = dir_.path();
        for (size_t i = 1, j; (j = program.find('/', i)) != std::string::npos; i = j + 1)
            mkdir((dir_.path() + program.substr(0, j)).c_str(), 0755);
        ASSERT_TRUE(writeExecutable(dir_.path() + program, "#!/bin/sh\n"));
        options.start = nanolinux::launcher::Start::HandOff;
        ASSERT_TRUE(mkdir(options.runDir.c_str(), 0755) == 0 || errno == EEXIST);
        putFile(list(), parked);
        installed = make();
        std::string err;
        ASSERT_TRUE(installed->launch(request, &err)) << err;
        int pid = 0;
        ASSERT_EQ(installed->startAndLeave(&pid, &err), LinuxLauncher::Leave::HandedOff) << err;
    }
};

// The same package and content: the session brings it back, and its files are its own.
TEST_F(LauncherParkedTest, TheSamePackageAndContentIsResumed) {
    handOff(R"([{"n": 4, "definition": "retroarch", "package": "com.retroarch.aarch64", "rom": ")" + rom +
            R"(", "parked_at": 1}])");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// The same package with another game: the parked one is closed by its ladder first, and once it has
// ended the new game's settings are written, then the launch is asked for. Written while it was there,
// they were skipped, and a DS layout picked meanwhile never reached the new game.
TEST_F(LauncherParkedTest, TheSamePackageWithAnotherGameIsClosedThenProvisionedThenLaunched) {
    sessionCloses(5);
    handOff(other(5, false));
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:5", "provision", "launch"}));
    EXPECT_EQ(provisioned, (std::vector<std::string>{"com.retroarch.aarch64"}));   // and it ran no more
}

// main_linux.cpp's way: all of the wait comes before the menu is freed (the threads it leaves behind read
// it), and the hand-off after it neither waits nor closes nor writes the settings again.
TEST_F(LauncherParkedTest, TheWaitIsOverBeforeTheMenuGoes) {
    sessionCloses(5);
    settled = [this] {
        EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:5", "provision"}));
        EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);   // nothing is handed over yet
        if (ending.joinable()) ending.join();
        putFile(list(), other(7, false));   // were it looked at again, this one would be closed
    };
    handOff(other(5, false));
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:5", "provision", "launch"}));
    EXPECT_EQ(provisioned, (std::vector<std::string>{"com.retroarch.aarch64"}));
}

// "Its files are not free" is kept too: the launch goes on, and nothing is written.
TEST_F(LauncherParkedTest, AWaitThatRanOutIsNotRepeated) {
    options.parkedCloseWaitMs = 100;
    settled = [this] {
        EXPECT_TRUE(requests.empty());
        putFile(list(), "[]");   // it ends just after: not looked at again
    };
    property_set("persist.gammaos.nano.background_pkgs", "com.retroarch.aarch64");
    handOff(other(5, true));
    property_set("persist.gammaos.nano.background_pkgs", "");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// No launch was asked for: nothing is waited for, whatever is parked.
TEST_F(LauncherParkedTest, WithNoLaunchQueuedNothingIsSettled) {
    options.start = nanolinux::launcher::Start::HandOff;
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    ASSERT_TRUE(mkdir(options.runDir.c_str(), 0755) == 0 || errno == EEXIST);
    putFile(list(), other(5, false));
    nanolinux::launcher::settleParked();
    EXPECT_TRUE(requests.empty());
    int pid = 0;
    EXPECT_EQ(nanolinux::launcher::leaveQueued(&pid), LinuxLauncher::Leave::NoLaunch);
}

// One the session closes already (or ends for its memory) is waited for, not asked again.
TEST_F(LauncherParkedTest, OneThatClosesAlreadyIsWaitedFor) {
    listed = [this] { endSoon(); };
    handOff(other(6, true));
    EXPECT_EQ(requests, (std::vector<std::string>{"provision", "launch"}));
    EXPECT_EQ(provisioned, (std::vector<std::string>{"com.retroarch.aarch64"}));
}

// One that was there when the menu wrote the settings, and has ended since (evicted for its memory): the
// new program reads the files, so they are written now. Only a package on the Keep Running list can.
TEST_F(LauncherParkedTest, OneThatEndedMeanwhileIsProvisionedAfterAll) {
    property_set("persist.gammaos.nano.background_pkgs", "com.seedlessds.app,com.retroarch.aarch64");
    handOff("[]");
    property_set("persist.gammaos.nano.background_pkgs", "");
    EXPECT_EQ(requests, (std::vector<std::string>{"provision", "launch"}));
}

TEST_F(LauncherParkedTest, WithNothingParkedAndNoListTheMenusRunIsEnough) {
    handOff("[]");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// The session does not close it: the launch is asked for all the same, nothing is written, and the session
// closes the parked copy itself before it starts the new one.
TEST_F(LauncherParkedTest, WithNoAnswerToTheCloseTheSessionReplacesIt) {
    options.parkedAskWaitMs = 100;
    handOff(other(5, false));
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:5", "launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// It does not end in time: the launch goes on (the session waits for the end itself), and the files of a
// program that may still write them are left alone.
TEST_F(LauncherParkedTest, OneThatDoesNotEndInTimeKeepsItsFiles) {
    options.parkedCloseWaitMs = 100;
    handOff(other(5, true));
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// A page for a parked browser makes it way as another game does, by the session's rule, so it is closed and
// provisioned for the same way; its own start brings it back.
TEST_F(LauncherParkedTest, APageHasAParkedBrowserClosedFirst) {
    options.intentFile = dir_ / "intent.txt";
    ASSERT_TRUE(writeIntent(options.intentFile, "https://example.org/"));
    const std::string entry = R"([{"n": 5, "definition": "cog", "package": "emu:cog", "rom": "")";
    options.sessionRequest = [this, entry](const std::string& verb) {
        requests.push_back(verb);
        if (verb != "launch:close:5") return;
        putFile(list(), entry + R"(, "closing": true}])");
        endSoon();
    };
    LaunchRequest page = packageRequest("emu:cog", "");
    page.intent = "file";
    handOffFrom(cogDef(), "/usr/libexec/thimsy/cog-start", page, entry + "}]");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:5", "provision", "launch"}));
    EXPECT_EQ(provisioned, (std::vector<std::string>{"emu:cog"}));
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("url"), "https://example.org/");

    ending.join();
    requests.clear();
    provisioned.clear();
    handOffFrom(cogDef(), "/usr/libexec/thimsy/cog-start", packageRequest("emu:cog", ""), entry + "}]");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// The setting that turns a program's picture is a file of its own too (a config rotation): it is written
// for a launch whose app has no copy left, and left alone under one that comes back or still closes.
TEST_F(LauncherParkedTest, AConfigRotationIsNotWrittenUnderAParkedCopy) {
    const std::string home = dir_ / "scummvm";
    const std::string mine = "[scummvm]\nrotation_mode=90\n";
    ASSERT_EQ(mkdir(home.c_str(), 0755), 0);
    options.provisionLock = dir_ / "provision.lock";
    options.parkedCloseWaitMs = 100;
    const auto rotationAfter = [&](const std::string& parked) {
        putFile(home + "/scummvm.ini", mine);
        requests.clear();
        handOffFrom(scummvmConfigRotationDef(home), "/usr/bin/scummvm", packageRequest("org.scummvm.scummvm", ""), parked);
        EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
        return compat_test::readFile(home + "/scummvm.ini");
    };
    const std::string entry = R"([{"n": 2, "definition": "scummvm", "package": "org.scummvm.scummvm", "rom": "")";
    EXPECT_EQ(rotationAfter(entry + "}]"), mine);                       // it comes back
    EXPECT_EQ(rotationAfter(entry + R"(, "closing": true}])"), mine);   // it has not ended in time
    EXPECT_NE(rotationAfter("[]"), mine);
}

// A user's emulator that starts in its own settings folder, as mods/emulators/README.md's sample does: the
// folder is made for its first game. Any other folder a definition names is left to whoever has it.
TEST_F(LauncherParkedTest, AnEmulatorsOwnFolderIsThereForItsFirstGame) {
    const auto def = [this](const std::string& cwd) {
        return R"({"schema": 1, "id": "exampleds", "name": "Example DS", "kind": "standalone", "systems": ["nds"],
  "config": {"home": ")" + (dir_ / "config/exampleds") + R"("},
  "launch": {"linux": [{"id": "exampleds", "argv": ["/usr/bin/exampleds", "{file.path}"], "cwd": ")" + cwd +
               R"("}]}})";
    };
    const LaunchRequest game = packageRequest("emu:exampleds", rom, "nds");
    handOffFrom(def(dir_ / "elsewhere"), "/usr/bin/exampleds", game, "[]");
    EXPECT_NE(access((dir_ / "elsewhere").c_str(), F_OK), 0);
    EXPECT_NE(access((dir_ / "config/exampleds").c_str(), F_OK), 0);
    handOffFrom(def("{home}"), "/usr/bin/exampleds", game, "[]");
    struct stat st;
    ASSERT_EQ(stat((dir_ / "config/exampleds").c_str(), &st), 0);
    EXPECT_TRUE(S_ISDIR(st.st_mode));
}

// CU-CARD-FILES: before an emulator starts, its saves are moved to the card and its folder links there; the
// program is told the card's folder. While a copy of it is still open nothing is touched.
class LauncherCardFilesTest : public LauncherParkedTest {
 protected:
    void SetUp() override {
        LauncherParkedTest::SetUp();
        card = dir_ / "storage/1234-ABCD";
        local = dir_ / "storage/.config/exampleds/saves";
        mkdirs(card);
        mkdirs(local);
        putFile(local + "/game.sav", "save");
        options.cardRoot = [this] { return card; };
        options.cardFiles.storageDir = dir_ / "storage";
        options.cardFiles.recordFile = dir_ / "storage/.config/thimsy/card_files.json";
        options.toastFile = dir_ / "prompt/toast.json";
        mkdirs(dir_ / "prompt");
        mkdirs(dir_ / "storage/.config/thimsy");
        unsetenv(nanolinux::cardfiles::kFolderVar);
    }
    static void mkdirs(const std::string& path) {
        for (size_t i = 1; i <= path.size(); i++)
            if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
    void start(const std::string& parked = "[]") {
        handOffFrom(R"({"schema": 1, "id": "exampleds", "name": "Example DS", "kind": "standalone", "systems": ["nds"],
  "config": {"home": "/storage/.config/exampleds"}, "storage": {"card_folder": "exampleds"},
  "files": {"shared": [{"base": "config", "rel": "saves", "class": "saves"}]},
  "launch": {"linux": [{"id": "exampleds", "argv": ["/usr/bin/exampleds", "{file.path}"]}]}})",
                    "/usr/bin/exampleds", packageRequest("emu:exampleds", rom, "nds"), parked);
    }
    bool linked() const {
        struct stat st;
        return lstat(local.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
    }
    // THIMSY_CARD_FILES in launch.json, "" for none.
    std::string told() const {
        android::njson::Value v;
        if (!android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v)) return "(no launch.json)";
        const android::njson::Value* env = v.find("env");
        return env ? env->getString("THIMSY_CARD_FILES") : std::string();
    }
    std::string card, local;
};

TEST_F(LauncherCardFilesTest, TheSavesAreOnTheCardBeforeTheGameStarts) {
    start();
    EXPECT_EQ(compat_test::readFile(card + "/emulator_config/exampleds/saves/game.sav"), "save");
    EXPECT_TRUE(linked());
    EXPECT_EQ(told(), card + "/emulator_config/exampleds");
    EXPECT_NE(access(options.toastFile.c_str(), F_OK), 0);   // nothing to tell
    EXPECT_NE(compat_test::readFile(options.cardFiles.recordFile).find("exampleds"), std::string::npos);
}

// A core with a definition of its own (gpSP) is still the one RetroArch: its saves are RetroArch's.
TEST_F(LauncherCardFilesTest, ACoresOwnDefinitionTakesRetroarchsFolders) {
    const std::string saves = dir_ / "storage/.config/retroarch/saves";
    mkdirs(saves);
    putFile(saves + "/game.srm", "sram");
    moreDefs = {parseDef(compat_test::readFile(THIMSY_EMULATORS_DIR "/retroarch.json"))};
    mkdirs(dir_ / "usr/lib/libretro");
    putFile(dir_ / "usr/lib/libretro/gpsp_libretro.so", "core");
    handOffFrom(compat_test::readFile(THIMSY_EMULATORS_DIR "/gpsp.json"), "/usr/bin/retroarch",
                packageRequest("emu:gpsp", rom, "gba"), "[]");
    struct stat st;
    ASSERT_EQ(0, lstat(saves.c_str(), &st));
    EXPECT_TRUE(S_ISLNK(st.st_mode));
    EXPECT_EQ(compat_test::readFile(card + "/emulator_config/retroarch/saves/game.srm"), "sram");
}

TEST_F(LauncherCardFilesTest, WithNoCardTheyStay) {
    card.clear();
    start();
    EXPECT_FALSE(linked());
    EXPECT_EQ(compat_test::readFile(local + "/game.sav"), "save");
    EXPECT_EQ(told(), "");
}

// The user is told in the home's notice, with the emulator's name, and the home sees it is a new one.
TEST_F(LauncherCardFilesTest, TwoDifferentSavesAreBothKeptAndSaid) {
    mkdirs(card + "/emulator_config/exampleds/saves");
    putFile(card + "/emulator_config/exampleds/saves/game.sav", "another");
    property_set(android::nanoprompt::kToastProp, "6|hide");
    start();
    android::njson::Value b;   // as NanoPrompt.cpp parseToast reads it
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.toastFile), &b));
    EXPECT_EQ(b.getString("kind"), "notice");
    EXPECT_EQ(b.getString("key"), android::nanoprompt::kFilesTwoCopiesKey);
    EXPECT_EQ(b.getString("arg"), "Example DS");
    EXPECT_NE(compat_test::readFile(options.toastFile).find("\"gen\": 7"), std::string::npos);
    EXPECT_EQ(get(android::nanoprompt::kToastProp), "7");
}

TEST_F(LauncherCardFilesTest, NothingIsTouchedWhileACopyIsStillOpen) {
    options.parkedCloseWaitMs = 100;   // it does not end
    start(R"([{"n": 5, "definition": "exampleds", "package": "emu:exampleds", "rom": "/other.nds"}])");
    EXPECT_FALSE(linked());
    EXPECT_EQ(compat_test::readFile(local + "/game.sav"), "save");
    EXPECT_EQ(told(), "");
}

// The overlay's switch takes the same way, between two games and over a kept app.
TEST_F(LauncherParkedTest, ASwitchClosesTheParkedCopyFirstToo) {
    script("exit 0\n");
    options.start = nanolinux::launcher::Start::HandOff;
    ASSERT_TRUE(mkdir(options.runDir.c_str(), 0755) == 0 || errno == EEXIST);
    for (const bool parkOld : {false, true}) {
        SCOPED_TRACE(parkOld);
        unlink((options.runDir + "/launch.json").c_str());
        requests.clear();
        provisioned.clear();
        sessionCloses(8);
        putFile(list(), other(8, false));
        installed = make();
        installed->commit(LaunchTuple().romPath(rom)
                                  .game("snes", rom, "/c/snes9x_libretro_android.so")
                                  .core("/c/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64"));
        std::string err;
        ASSERT_TRUE(installed->switchFromHandshake(&err, parkOld)) << err;
        ending.join();
        EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:8", "provision", parkOld ? "next:park" : "next"}));
        EXPECT_EQ(provisioned, (std::vector<std::string>{"com.retroarch.aarch64"}));
    }
}

// Another package's parked launch stays parked: a plain launch.
TEST_F(LauncherParkedTest, AnotherPackagesParkedLaunchIsLeftAlone) {
    handOff(R"([{"n": 6, "definition": "ppsspp", "package": "org.ppsspp.ppsspp", "rom": ""}])");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());   // written before the menu ended, as at any launch
}

// The same emulator by another of its packages is no other app: its parked copy makes way as for any game,
// where a second PPSSPP would have run beside it over the same settings.
TEST_F(LauncherParkedTest, TheSameEmulatorByAnotherPackageClosesItsParkedCopy) {
    const std::string entry = R"([{"n": 6, "definition": "ppsspp", "package": "org.ppsspp.ppsspp", "rom": "/a.iso")";
    options.sessionRequest = [this, entry](const std::string& verb) {
        requests.push_back(verb);
        if (verb != "launch:close:6") return;
        putFile(list(), entry + R"(, "closing": true}])");
        endSoon();
    };
    handOffFrom(ppssppDef(), "/usr/bin/ppsspp", packageRequest("org.ppsspp.ppssppgold", "/b.iso", "psp"), entry + "}]");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:close:6", "provision", "launch"}));
    EXPECT_EQ(provisioned, (std::vector<std::string>{"org.ppsspp.ppsspp"}));
}

// A button action's Launch App names the definition: the launch, and the key the Quick Menu's Screen
// Orientation is kept by, name it as Applications does. A game's launch leaves that key alone.
TEST_F(LauncherParkedTest, LaunchAppGoesByTheNameApplicationsHas) {
    property_set("sys.gammaos.nano.launched_pkg", "ppsspp");
    handOffFrom(ppssppDef(), "/usr/bin/ppsspp", packageRequest("ppsspp", ""), "[]");
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("package"), "org.ppsspp.ppsspp");
    EXPECT_EQ(get("sys.gammaos.nano.launched_pkg"), "org.ppsspp.ppsspp");

    property_set("sys.gammaos.nano.launched_pkg", "");
    handOffFrom(ppssppDef(), "/usr/bin/ppsspp", packageRequest("org.ppsspp.ppssppgold", "/b.iso", "psp"), "[]");
    EXPECT_EQ(get("sys.gammaos.nano.launched_pkg"), "");
}

// Nor is it waited for while it closes.
TEST_F(LauncherParkedTest, AnotherPackagesCloseIsNotWaitedFor) {
    handOff(R"([{"n": 6, "definition": "ppsspp", "package": "org.ppsspp.ppsspp", "rom": "", "closing": true}])");
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(provisioned.empty());
}

// A parked emulator still runs for every writer of its files (hotkeys, DS layouts, ROM folders), with
// no game in front and beside one; the list gone, nothing runs.
TEST_F(LauncherParkedTest, AParkedEmulatorIsRunning) {
    const std::vector<emudefs::Definition> defs = {parseDef(ppssppDef())};
    options.definitions = &defs;
    std::unique_ptr<LinuxLauncher> l = make();
    property_set(nanolinux::launcher::kGamePidKey, "");
    ASSERT_TRUE(mkdir(options.runDir.c_str(), 0755) == 0 || errno == EEXIST);
    const std::string list = options.runDir + "/parked.json";
    unlink(list.c_str());
    EXPECT_TRUE(l->runningEmulators().empty());
    putFile(list, R"([{"n": 3, "definition": "seedlessds", "package": "com.seedlessds.app", "rom": "/a.nds"}])");
    EXPECT_EQ(l->runningEmulators(), (std::set<std::string>{"com.seedlessds.app"}));
    char self[PATH_MAX] = {};
    ASSERT_GT(readlink("/proc/self/exe", self, sizeof self - 1), 0);
    options.retroarch = self;
    l = make();
    property_set(nanolinux::launcher::kGamePidKey, std::to_string(getpid()).c_str());
    EXPECT_EQ(l->runningEmulators(), (std::set<std::string>{"com.retroarch.aarch64", "com.seedlessds.app"}));
    property_set(nanolinux::launcher::kGamePidKey, "");
    unlink(list.c_str());
}

// The ids of parked.json's entries: the package, and the definition's own (one whose first package differs).
TEST(LauncherParked, TheEmulatorsFromParkedJson) {
    using nanolinux::launcher::parkedEmulators;
    emudefs::Definition d;
    d.id = "joey64";
    d.packages = {"com.joeysretro.joey64"};
    const std::vector<emudefs::Definition> defs = {d};
    Options o;
    o.definitions = &defs;
    EXPECT_EQ(parkedEmulators(R"([{"n": 1, "definition": "seedlessds", "package": "com.seedlessds.app"},
                                  {"n": 2, "definition": "ppsspp", "package": "org.ppsspp.ppsspp"}])", o),
              (std::set<std::string>{"com.seedlessds.app", "org.ppsspp.ppsspp"}));
    EXPECT_EQ(parkedEmulators(R"([{"n": 1, "definition": "joey64", "package": "emu:joey64"}])", o),
              (std::set<std::string>{"com.joeysretro.joey64", "emu:joey64"}));
    // One that closes writes its settings as it does: it runs until it has ended.
    EXPECT_EQ(parkedEmulators(R"([{"n": 1, "definition": "seedlessds", "package": "com.seedlessds.app", "closing": true}])", o),
              (std::set<std::string>{"com.seedlessds.app"}));
    for (const char* none : {"", "[", "{}", "[]", "[3]", R"([{"n": 1}])"})
        EXPECT_TRUE(parkedEmulators(none, o).empty()) << none;
}

// The list as Nano reads it, under the rule it shares with the session (NanoKeepRule.h, whose own cases are in
// NanoKeepRule_test).
TEST(LauncherParked, TheChoiceFromParkedJson) {
    using nanolinux::launcher::parkedLaunches;
    using android::keeprule::ParkedUse;
    const auto choice = [](const std::string& json, const char* package, const char* rom, const char* url = "") {
        const android::keeprule::ParkedChoice c = android::keeprule::parkedChoice(parkedLaunches(json), package, rom, url);
        return std::string(c.use == ParkedUse::Launch ? "launch" : c.use == ParkedUse::Resume ? "resume " : "replace ") +
               (c.n > 0 ? std::to_string(c.n) : "");
    };
    const std::string list = R"([
      {"n": 2, "definition": "ppsspp", "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso", "parked_at": 10},
      {"n": 3, "definition": "cog", "package": "emu:cog", "rom": "", "parked_at": 20}])";
    EXPECT_EQ(parkedLaunches(list).size(), 2u);
    EXPECT_EQ(parkedLaunches(list)[0].definition, "ppsspp");
    EXPECT_EQ(choice(list, "org.ppsspp.ppsspp", "/r/a.iso"), "resume 2");
    EXPECT_EQ(choice(list, "org.ppsspp.ppsspp", "/r/b.iso"), "replace 2");
    EXPECT_EQ(choice(list, "emu:cog", ""), "resume 3");
    EXPECT_EQ(choice(list, "emu:cog", "", "https://example.org/"), "replace 3");
    // Another package, nothing parked, a list that does not parse, entries without a number.
    EXPECT_EQ(choice(list, "com.flycast.emulator", "/r/a.iso"), "launch");
    for (const char* none : {"", "[", "{}", "[3]", R"([{"package": "org.ppsspp.ppsspp"}])",
                             R"([{"n": "2", "package": "org.ppsspp.ppsspp"}])", R"([{"n": 0, "package": "org.ppsspp.ppsspp"}])"})
        EXPECT_EQ(choice(none, "org.ppsspp.ppsspp", "/r/a.iso"), "launch") << none;
    // Each entry is read as a whole: a package from one and a ROM from the next are never paired.
    EXPECT_EQ(choice(R"([{"n": 7, "package": "a.b", "rom": "/x"}, {"n": 8, "package": "c.d", "rom": "/y"}])", "a.b", "/y"),
              "replace 7");
    // One that closes is no choice, and is told apart from one that is gone.
    const std::string closing = R"([{"n": 7, "package": "a.b", "rom": "/x", "closing": true}])";
    EXPECT_EQ(choice(closing, "a.b", "/x"), "launch");
    EXPECT_TRUE(android::keeprule::parkedCloses(parkedLaunches(closing), "a.b"));
    EXPECT_FALSE(android::keeprule::parkedCloses(parkedLaunches("[]"), "a.b"));
    EXPECT_EQ(nanolinux::launcher::parkedCloseVerb(7), "launch:close:7");
}

// A refused launch is not handed over: no launch.json, and the session is asked only for the notice the
// next home shows, by what was picked (PR 160: the home came back without a word).
TEST_F(LauncherTest, ARefusedLaunchIsNotHandedOver) {
    using Leave = LinuxLauncher::Leave;
    options.start = nanolinux::launcher::Start::HandOff;
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    EXPECT_FALSE(l->launch(packageRequest("org.ppsspp.ppsspp", "/r/a.iso"), &err));
    property_set("sys.gammaos.nano.launch_app", "org.ppsspp.ppsspp");
    property_set("sys.gammaos.nano.launch_game", "/r/a.iso");
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:failed"}));
    EXPECT_EQ(get(nanolinux::launcher::kLaunchNextKindKey), "game");
    EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);
    // The home's launch of a game whose path is too long for launch_game.
    requests.clear();
    const std::string longRom = "/storage/1234-ABCD/ROMs/psp/" + std::string(100, 'x') + ".iso";
    l->commit(LaunchTuple().romPath("").core("").game("psp", longRom).app("org.ppsspp.ppsspp"));
    EXPECT_FALSE(l->launch(packageRequest("org.ppsspp.ppsspp", longRom), &err));
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_EQ(get(nanolinux::launcher::kLaunchNextKindKey), "game");
    l->commit(LaunchTuple().romPath(""));   // the next launch's
    // An app is called one, and a Nano that ends with no launch asked for says nothing.
    requests.clear();
    EXPECT_FALSE(l->launch(packageRequest("org.nosuch.app", ""), &err));
    property_set("sys.gammaos.nano.launch_app", "org.nosuch.app");
    property_set("sys.gammaos.nano.launch_game", "");
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_EQ(get(nanolinux::launcher::kLaunchNextKindKey), "app");
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NoLaunch);
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:failed"}));
}

// A program on the games drive (CU-PROGRAMS): one that is not in the system is handed over, for the session to
// mount; one that is known not to be on the drive is not, and the notice names it. A drive that is only late is
// the session's to judge.
TEST_F(LauncherTest, AProgramOnTheGamesDriveIsHandedOverUnlessItIsMissing) {
    using Leave = LinuxLauncher::Leave;
    options.start = nanolinux::launcher::Start::HandOff;
    options.toastFile = dir_ / "prompt/toast.json";
    options.stageVerb = [](const std::string&) { return true; };
    unlink(options.retroarch.c_str());
    const std::string list = dir_ / "programs.json", look = dir_ / "look.json";
    ASSERT_TRUE(writeExecutable(list, R"({"format": 1, "programs": [{"id": "retroarch", "group": "retroarch", "name":
        "RetroArch", "size": 1, "provides": [")" + options.retroarch + R"("]}]})", 0644));
    auto drive = [&](const std::string& state, const std::string& program) {
        ASSERT_TRUE(writeExecutable(look, "{\"format\": 1, \"state\": \"" + state + "\", \"programs\": {" + program + "}}", 0644));
        nanolinux::programs::useFilesForTest(list, look);
    };
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    const auto request = coreRequest("snes9x", "/storage/roms/snes/a.sfc");
    ASSERT_TRUE(writeExecutable(options.coreDir + "/snes9x_libretro.so", "x", 0644));   // a core in the system
    drive("ready", "\"retroarch\": \"missing\"");
    EXPECT_FALSE(l->launch(request, &err));
    EXPECT_EQ(err, "program:missing:retroarch");
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_TRUE(requests.empty()) << "the notice is written here";
    EXPECT_NE(compat_test::readFile(options.toastFile).find("program:missing:retroarch"), std::string::npos);
    EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);
    for (const char* state : {"nodrive", "preparing", "ready"}) {
        drive(state, "");
        EXPECT_TRUE(make()->launch(request, &err)) << state << ": " << err;
    }
    nanolinux::programs::useFilesForTest("", "");
}

// A launch survives a crash of Nano on its way out (CU-NANO-HEAP-2): noted as it is queued, handed over by
// the next Nano, once.
class LauncherAgainTest : public LauncherTest {
 protected:
    using Leave = LinuxLauncher::Leave;
    void SetUp() override {
        LauncherTest::SetUp();
        script("exit 0\n");
        options.start = nanolinux::launcher::Start::HandOff;
        note = options.runDir + "/launch-pending.json";
    }
    void commit(const std::string& rom) {
        android::commitLaunch(LaunchTuple()
                                      .romPath(rom)
                                      .game("snes", rom, "/c/snes9x_libretro_android.so")
                                      .core("/c/snes9x_libretro_android.so")
                                      .app("com.retroarch.aarch64")
                                      .doLaunch("1"));
    }
    // A Nano that queues a launch of `rom` and is killed before it has handed it over. Its pid.
    std::string nanoThatDies(const std::string& rom, int sig = SIGKILL) {
        const pid_t pid = fork();
        if (pid == 0) {
            signal(sig, SIG_DFL);
            if (installPlatform() != nullptr) commit(rom);
            kill(getpid(), sig);
            _exit(0);
        }
        int status = 0;
        EXPECT_EQ(waitpid(pid, &status, 0), pid);
        EXPECT_TRUE(WIFSIGNALED(status));
        return std::to_string(pid);
    }
    bool noted() const { return access(note.c_str(), F_OK) == 0; }
    android::njson::Value json(const std::string& path) const {
        android::njson::Value v;
        EXPECT_TRUE(android::njson::parse(compat_test::readFile(path), &v)) << path;
        return v;
    }
    std::string note;
};

TEST_F(LauncherAgainTest, TheNoteStandsUntilTheSessionHasTheRequest) {
    bool notedAtRequest = false, writtenAtRequest = false;
    options.sessionRequest = [&](const std::string& verb) {
        requests.push_back(verb);
        notedAtRequest = noted();
        writtenAtRequest = access((options.runDir + "/launch.json").c_str(), F_OK) == 0;
    };
    ASSERT_TRUE(installPlatform() != nullptr);
    EXPECT_FALSE(noted());
    commit("/r/a.sfc");
    ASSERT_TRUE(noted());
    const android::njson::Value v = json(note);
    EXPECT_EQ(v.getInt("version"), 1);
    EXPECT_EQ(v.getInt("pid"), (int)getpid());
    EXPECT_EQ(v.getString("rom"), "/r/a.sfc");
    // The session reads it as a whole number, on this clock.
    const std::string text = compat_test::readFile(note);
    const size_t at = text.find("\"queued_ms\": ");
    ASSERT_NE(at, std::string::npos) << text;
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    const long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    char* end = nullptr;
    const long long queued = strtoll(text.c_str() + at + 13, &end, 10);
    EXPECT_TRUE(*end == ',' || *end == '\n') << text;
    EXPECT_LE(queued, now);
    EXPECT_GT(queued, now - 10000);
    int pid = 0;
    ASSERT_EQ(nanolinux::launcher::leaveQueued(&pid), Leave::HandedOff);
    EXPECT_EQ(requests, (std::vector<std::string>{"launch"}));
    EXPECT_TRUE(notedAtRequest);
    EXPECT_TRUE(writtenAtRequest);
    EXPECT_FALSE(noted());
}

TEST_F(LauncherAgainTest, AKilledNanosLaunchIsHandedOverOnce) {
    // Too long for a property, and not UTF-8: the note has the name whole.
    const std::string rom = "/storage/1234-ABCD/ROMs/snes/" + std::string(100, 'x') + " \xe9.sfc";
    const std::string dead = nanoThatDies(rom);
    ASSERT_TRUE(noted());
    EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);
    property_set("sys.gammaos.nano.drm_active", "1");   // it died with the card
    property_set("persist.gammaos.performance_mode", "powersave");
    ASSERT_TRUE(installPlatform() != nullptr);
    EXPECT_EQ(nanolinux::launcher::launchAgain(dead), Leave::HandedOff);
    EXPECT_EQ(requests, (std::vector<std::string>{"perf:powersave", "launch"}));
    const android::njson::Value v = json(options.runDir + "/launch.json");
    EXPECT_EQ(v.getString("rom"), rom);
    EXPECT_EQ(v.getString("definition"), "retroarch");
    EXPECT_EQ(access(append.c_str(), F_OK), 0);
    // As after a clean exit.
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "1");
    EXPECT_EQ(get("sys.gammaos.nano.drm_active"), "0");
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "");
    EXPECT_EQ(get("sys.gammaos.nano.launch_rom"), "");
    // Never twice.
    EXPECT_FALSE(noted());
    EXPECT_EQ(nanolinux::launcher::launchAgain(dead), Leave::NoLaunch);
    EXPECT_EQ(requests.size(), 2u);
}

// The Nano that hands it over crashes too: nothing is left for a third.
TEST_F(LauncherAgainTest, TheSecondTryLeavesNoNote) {
    const std::string dead = nanoThatDies("/r/a.sfc", SIGSEGV);
    ASSERT_TRUE(noted());
    LinuxLauncher* launcher = installPlatform();
    ASSERT_TRUE(launcher != nullptr);
    std::string err;
    ASSERT_TRUE(launcher->queueAgain(dead, &err)) << err;
    EXPECT_TRUE(launcher->queued());
    EXPECT_FALSE(noted());
}

TEST_F(LauncherAgainTest, AnotherNanosNoteIsNotUsed) {
    const std::string dead = nanoThatDies("/r/a.sfc");
    ASSERT_TRUE(noted());
    property_set(nanolinux::launcher::kAppLaunchedKey, "0");   // the dead one had set it
    ASSERT_TRUE(installPlatform() != nullptr);
    EXPECT_EQ(nanolinux::launcher::launchAgain(std::to_string(atoi(dead.c_str()) + 1)), Leave::NoLaunch);
    EXPECT_FALSE(noted());
    putFile(note, "{\"version\": 1, \"pid\": ");
    EXPECT_EQ(nanolinux::launcher::launchAgain(dead), Leave::NoLaunch);
    EXPECT_FALSE(noted());
    EXPECT_TRUE(requests.empty());
    EXPECT_EQ(get(nanolinux::launcher::kAppLaunchedKey), "0");
}

// What Nano refused is refused for good, whether at the queue or at the hand-off.
TEST_F(LauncherAgainTest, ARefusedLaunchIsNotNoted) {
    ASSERT_TRUE(installPlatform() != nullptr);
    android::commitLaunch(LaunchTuple().romPath("/r/a.sfc").core("/c/nosuch_libretro_android.so")
                                  .app("com.retroarch.aarch64").doLaunch("1"));
    EXPECT_FALSE(noted());
    EXPECT_EQ(nanolinux::launcher::leaveQueued(nullptr), Leave::NotStarted);
}

TEST_F(LauncherAgainTest, ALaunchThatFailedAtTheHandOffLeavesNoNote) {
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    ASSERT_TRUE(noted());
    ASSERT_EQ(mkdir(append.c_str(), 0755), 0);   // the append config cannot be written
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_FALSE(noted());
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:failed"}));
}

// The game went away between the two: said as for any launch that did not start.
TEST_F(LauncherAgainTest, RefusedByTheNextNanoIsSaid) {
    const std::string dead = nanoThatDies("/r/a.sfc");
    ASSERT_EQ(unlink((dir_ / "snes9x_libretro.so").c_str()), 0);
    ASSERT_TRUE(installPlatform() != nullptr);
    EXPECT_EQ(nanolinux::launcher::launchAgain(dead), Leave::NotStarted);
    EXPECT_EQ(requests.back(), "launch:failed");
    EXPECT_FALSE(noted());
    EXPECT_NE(access((options.runDir + "/launch.json").c_str(), F_OK), 0);
}

// A switch over a game is the overlay's, and its end the stage's: no home starts it again.
TEST_F(LauncherAgainTest, ASwitchIsNotNoted) {
    bool notedAtNext = false;
    options.sessionRequestAndWait = [&](const std::string&, std::string*) {
        notedAtNext = noted();
        return true;
    };
    std::unique_ptr<LinuxLauncher> l = make();
    l->commit(LaunchTuple().romPath("/r/a.sfc").core("/c/snes9x_libretro_android.so").app("com.retroarch.aarch64"));
    std::string err;
    EXPECT_TRUE(l->switchFromHandshake(&err, false)) << err;
    EXPECT_FALSE(notedAtNext);
    EXPECT_FALSE(noted());
}

// The boot's Quick Resume launch loads its state in the second try too: the flag is taken at the queue.
TEST_F(LauncherAgainTest, TheResumeLaunchStaysOne) {
    property_set(nanolinux::launcher::kLaunchResumeKey, "1");
    std::string err;
    {
        std::unique_ptr<LinuxLauncher> l = make();
        ASSERT_TRUE(l->launch(core(), &err)) << err;
    }
    EXPECT_EQ(get(nanolinux::launcher::kLaunchResumeKey), "");
    ASSERT_TRUE(json(note).getBool("resume"));
    std::unique_ptr<LinuxLauncher> next = make();
    ASSERT_TRUE(next->queueAgain(std::to_string(getpid()), &err)) << err;
    EXPECT_EQ(next->startAndLeave(nullptr, &err), Leave::HandedOff);
    EXPECT_NE(compat_test::readFile(append).find("savestate_auto_load = \"true\""), std::string::npos);
    EXPECT_EQ(get(nanolinux::launcher::kLaunchResumeKey), "");
}

// The user's Auto Load State loads Quick Resume's state once. A Nano that dies after it has counted that load,
// here as it writes the append config, must not have the next one take the state for one a launch had, and put
// it aside.
TEST_F(LauncherAgainTest, AStateTheDeadNanoCountedStaysInPlace) {
    const std::string rom = dir_ / "a.sfc", state = dir_ / "a.state.auto";
    putFile(rom, "x");
    putFile(options.retroarchConfig, "savestate_auto_load = \"true\"\nsavestates_in_content_dir = \"true\"\n");
    std::string err;
    std::unique_ptr<LinuxLauncher> game = make();
    ASSERT_TRUE(game->launch(core(rom), &err)) << err;
    const rlim_t limit = compat_test::readFile(note).size() + 60;
    ASSERT_EQ(game->startAndLeave(nullptr, &err), Leave::HandedOff);
    ASSERT_GT(compat_test::readFile(append).size(), limit);   // the first file past it
    putFile(state, "state");   // the power off that saved the game
    property_set(nanolinux::launcher::kQrClosedKey, "saved");
    const pid_t dead = fork();
    if (dead == 0) {
        const int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        dup2(null, 2);
        signal(SIGXFSZ, SIG_DFL);
        const struct rlimit files = {limit, limit};
        setrlimit(RLIMIT_FSIZE, &files);
        std::unique_ptr<LinuxLauncher> l = make();
        if (l->launch(core(rom), &err)) l->startAndLeave(nullptr, &err);
        _exit(0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(dead, &status, 0), dead);
    ASSERT_TRUE(WIFSIGNALED(status));
    ASSERT_TRUE(noted());
    EXPECT_TRUE(json(note).getBool("state_settled"));
    EXPECT_EQ(access(state.c_str(), F_OK), 0);
    property_set(nanolinux::launcher::kQrClosedKey, "");   // that Nano took it
    std::unique_ptr<LinuxLauncher> next = make();
    ASSERT_TRUE(next->queueAgain(std::to_string(dead), &err)) << err;
    EXPECT_EQ(next->startAndLeave(nullptr, &err), Leave::HandedOff);
    EXPECT_EQ(access(state.c_str(), F_OK), 0);
    // It was counted all the same: the launch after this one starts the game from its beginning.
    std::unique_ptr<LinuxLauncher> later = make();
    ASSERT_TRUE(later->launch(core(rom), &err)) << err;
    EXPECT_EQ(later->startAndLeave(nullptr, &err), Leave::HandedOff);
    EXPECT_NE(access(state.c_str(), F_OK), 0);
}

// The test switch's fork gives the child the definition's environment, the game's variables and
// the definition's folder.
TEST_F(LauncherTest, TheForkPassesTheGamesVariablesAndFolder) {
    const std::string program = dir_ / "standalone";
    ASSERT_TRUE(writeExecutable(program, "#!/bin/sh\npwd > '" + out + "'\necho \"$1|$FOO|$LANG|$THIMSY_OUTPUT|$SDL_JOYSTICK_HIDAPI\" >> '" +
                                                 out + "'\n"));
    ASSERT_EQ(mkdir((dir_ / "games").c_str(), 0755), 0);
    defs.push_back(parseDef(R"({"schema": 1, "id": "sa", "name": "SA", "kind": "standalone", "packages": ["com.sa"],
  "systems": ["sa"], "launch": {"linux": [{"id": "sa", "argv": [")" + program + R"(", "{file.name}"],
    "cwd": "{file.dir}", "env": {"FOO": "bar"}}]}})"));
    property_set("persist.sys.locale", "it-IT");
    property_set("sys.thimsy.display.docked", "1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    std::unique_ptr<LinuxLauncher> l = make();
    EXPECT_EQ(l->start(), nanolinux::launcher::Start::Fork);
    std::string err;
    ASSERT_TRUE(launchNow(*l, packageRequest("com.sa", dir_ / "games/x.bin"), &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    char real[PATH_MAX] = {};
    ASSERT_TRUE(realpath((dir_ / "games").c_str(), real) != nullptr);
    EXPECT_EQ(compat_test::readFile(out), std::string(real) + "\nx.bin|bar|it_IT.UTF-8|HDMI-A-1|0\n");
    EXPECT_NE(access(append.c_str(), F_OK), 0);   // only RetroArch's launches write the append config
}

// Start::Auto: the hand-off, unless THIMSY_LAUNCH_FORK=1.
TEST_F(LauncherTest, TheTestSwitch) {
    options.start = nanolinux::launcher::Start::Auto;
    unsetenv(nanolinux::launcher::kForkSwitchEnv);
    EXPECT_EQ(make()->start(), nanolinux::launcher::Start::HandOff);
    setenv(nanolinux::launcher::kForkSwitchEnv, "1", 1);
    EXPECT_EQ(make()->start(), nanolinux::launcher::Start::Fork);
    setenv(nanolinux::launcher::kForkSwitchEnv, "0", 1);
    EXPECT_EQ(make()->start(), nanolinux::launcher::Start::HandOff);
    unsetenv(nanolinux::launcher::kForkSwitchEnv);
}

// The emulator that runs: the session's definition key first (a wrapper such as exampleds-run is not
// its own executable), else the executable through the definitions.
TEST(LauncherEmulators, RunningByTheSessionsDefinition) {
    compat_test::ScratchDir proc;
    ASSERT_FALSE(proc.path().empty());
    const std::vector<emudefs::Definition> defs = {parseDef(retroarchDef("")), parseDef(ppssppDef()),
                                                   parseDef(wrappedDef()), parseDef(portDef())};
    Options o;
    o.definitions = &defs;
    ASSERT_EQ(mkdir((proc / "200").c_str(), 0755), 0);
    ASSERT_EQ(symlink("/storage/.config/exampleds/exampleds", (proc / "200/exe").c_str()), 0);
    EXPECT_EQ(nanolinux::launcher::runningEmulatorsAt(proc.path(), "200", o, "exampleds"),
              (std::set<std::string>{"com.example.exampleds"}));
    EXPECT_TRUE(nanolinux::launcher::runningEmulatorsAt(proc.path(), "200", o).empty());   // its copy: unknown
    ASSERT_EQ(mkdir((proc / "201").c_str(), 0755), 0);
    ASSERT_EQ(symlink("/usr/bin/ppsspp", (proc / "201/exe").c_str()), 0);
    EXPECT_EQ(nanolinux::launcher::runningEmulatorsAt(proc.path(), "201", o),
              (std::set<std::string>{"org.ppsspp.ppsspp"}));
    EXPECT_EQ(nanolinux::launcher::runningEmulatorsAt(proc.path(), "201", o, "portmaster"),
              (std::set<std::string>{"emu:portmaster"}));
    EXPECT_TRUE(nanolinux::launcher::runningEmulatorsAt(proc.path(), "202", o, "exampleds").empty());   // gone
    EXPECT_EQ(nanolinux::launcher::definitionId(nullptr), "");
}

// Joey64 runs through a Java runtime: its definition says what it is, a game or its own library, so its
// settings are not written under it (NanoMenuRomSeed.cpp's emulatorRunning asks for the package).
TEST(LauncherEmulators, AWrappedEmulatorIsRunningByItsPackage) {
    compat_test::ScratchDir proc;
    ASSERT_EQ(mkdir((proc / "300").c_str(), 0755), 0);
    ASSERT_EQ(symlink("/usr/lib/jvm/bin/java", (proc / "300/exe").c_str()), 0);
    emudefs::Definition d;
    d.id = "joey64";
    d.packages = {"com.joeysretro.joey64"};
    d.launch.push_back(emudefs::LinuxLaunch());
    d.launch[0].argv = {"/usr/share/thimsy/joey64/joey64-run"};
    const std::vector<emudefs::Definition> defs = {d};
    Options o;
    o.definitions = &defs;
    EXPECT_EQ(nanolinux::launcher::runningEmulatorsAt(proc.path(), "300", o, "joey64"),
              (std::set<std::string>{"com.joeysretro.joey64"}));
}


// CU-BROWSER: a browser definition's {url} from the intent file (cogDef, writeIntent, above).
TEST(LauncherPlan, UrlLaunchFillsTheUrlArgument) {
    compat_test::ScratchDir dir;
    const std::vector<emudefs::Definition> defs = {parseDef(cogDef())};
    PlanContext c = context();
    c.intentFile = dir / "intent.txt";
    c.searchEngine = "duckduckgo";
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/a b?x=1&y=2"));
    LaunchRequest r = packageRequest("emu:cog", "");
    r.intent = "file";
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start",
                                                   "https://example.com/a b?x=1&y=2"}));   // one argument
    EXPECT_TRUE(plan.browser);
    // No THIMSY_PANEL_ROTATION: the session passes launch.json's rotation (0 on a monitor).
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"},
                                             {"THIMSY_SEARCH_URL", "https://duckduckgo.com/?q=%s"},
                                             {"THIMSY_HOME_URL", "https://duckduckgo.com"}}));
    // The setting never touched: Google, as Nano's row shows it.
    c.searchEngine.clear();
    ASSERT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.env, (std::vector<EnvVar>{{"HOME", "/storage"},
                                             {"THIMSY_SEARCH_URL", "https://www.google.com/search?q=%s"},
                                             {"THIMSY_HOME_URL", "https://www.google.com"}}));
}

TEST(LauncherPlan, ThePageOpenedOverAGameReachesTheBrowser) {
    // overlayLaunchUrl's keys as the overlay's switch reads them (switchFromHandshake): the game's ROM and
    // core cleared, the browser's package, the intent "file" (parity item 4 with CU-BROWSER).
    compat_test::ScratchDir dir;
    nanolinux::controlkeys::LaunchRequest h;
    h.trigger = "overlay-switch";
    h.keys["sys.gammaos.nano.launch_app"] = "emu:cog";
    h.keys["sys.gammaos.nano.launch_core"] = "";
    h.keys["sys.gammaos.nano.launch_rom"] = "";
    h.keys["sys.gammaos.nano.launch_game"] = "";
    h.keys["sys.gammaos.nano.launch_system"] = "snes";   // the game's, left there
    h.keys["sys.gammaos.nano.launch_intent"] = "file";
    PlanContext c = context();
    c.intentFile = dir / "intent.txt";
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/"));
    const std::vector<emudefs::Definition> defs = {parseDef(cogDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(nanolinux::launcher::requestFromHandshake(h), defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start", "https://example.com/"}));
    // Started from Applications (the intent cleared): no page, its own tabs.
    h.keys["sys.gammaos.nano.launch_intent"] = "";
    ASSERT_TRUE(nanolinux::launcher::planFor(nanolinux::launcher::requestFromHandshake(h), defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start"}));
}

TEST(LauncherPlan, AppLaunchWithoutUrlDropsThePlaceholder) {
    const std::vector<emudefs::Definition> defs = {parseDef(cogDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:cog", ""), defs, context(), &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start"}));
}

// A user's browser with an entry of its own for a start with no page, as the shipped standalones have.
TEST(LauncherPlan, APageGoesToTheEntryThatTakesOne) {
    compat_test::ScratchDir dir;
    const std::vector<emudefs::Definition> defs = {parseDef(
            R"({"schema": 1, "id": "mine", "name": "Mine", "kind": "app", "browser": true, "launch": {"linux": [
  {"id": "app", "argv": ["/usr/bin/mine", "--restore"]}, {"id": "page", "argv": ["/usr/bin/mine", "{url}"]}]}})")};
    PlanContext c = context();
    c.intentFile = dir / "intent.txt";
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/"));
    LaunchRequest r = packageRequest("emu:mine", "");
    r.intent = "file";
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/mine", "https://example.com/"}));
    EXPECT_EQ(plan.entry, "page");
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:mine", ""), defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/mine", "--restore"}));   // its own start
}

TEST(LauncherPlan, UrlLaunchRefusesOtherSchemes) {
    compat_test::ScratchDir dir;
    const std::vector<emudefs::Definition> defs = {parseDef(cogDef())};
    PlanContext c = context();
    c.intentFile = dir / "intent.txt";
    LaunchRequest r = packageRequest("emu:cog", "");
    r.intent = "file";
    LaunchPlan plan;
    std::string err;
    for (const char* url : {"file:///etc/passwd", "javascript:alert(1)", "intent://x", "",
                            "https://example.com/\x01", "https://example.com/\nhttps://other.example/"}) {
        ASSERT_TRUE(writeIntent(c.intentFile, url)) << url;
        EXPECT_FALSE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << url;
    }
    // A line break that only ends the file is the file's, not the URL's.
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/\r\n"));
    ASSERT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.argv.back(), "https://example.com/");
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/" + std::string(9000, 'a')));
    EXPECT_FALSE(nanolinux::launcher::planFor(r, defs, c, &plan, &err));   // over 8 KB
    ASSERT_TRUE(writeIntent(c.intentFile, "about:blank"));
    EXPECT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    c.intentFile = dir / "missing.txt";
    EXPECT_FALSE(nanolinux::launcher::planFor(r, defs, c, &plan, &err));
}

TEST(LauncherPlan, UrlLaunchWritesBrowserIntoLaunchJson) {
    const std::vector<emudefs::Definition> defs = {parseDef(cogDef())};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:cog", ""), defs, context(), &plan, &err)) << err;
    std::string text = nanolinux::launcher::launchJson(plan, GameFacts{}, {});
    EXPECT_NE(text.find("\"browser\": \"1\""), std::string::npos);
    EXPECT_EQ(text.find("\"url\""), std::string::npos);   // its own start: a parked browser comes back
    // A page: named, so the session closes a parked browser for it rather than bring it back elsewhere.
    compat_test::ScratchDir dir;
    PlanContext c = context();
    c.intentFile = dir / "intent.txt";
    ASSERT_TRUE(writeIntent(c.intentFile, "https://example.com/"));
    LaunchRequest r = packageRequest("emu:cog", "");
    r.intent = "file";
    ASSERT_TRUE(nanolinux::launcher::planFor(r, defs, c, &plan, &err)) << err;
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(nanolinux::launcher::launchJson(plan, GameFacts{}, {}), &v));
    EXPECT_EQ(v.getString("url"), "https://example.com/");
    // The next plan of the same object is a plain start again.
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("emu:cog", ""), defs, c, &plan, &err)) << err;
    EXPECT_EQ(plan.url, "");
}

}  // namespace


// Parity item 4: switchFromHandshake writes launch.json as handOff does and sends "next";
// a plan refusal sends stage "close".
TEST_F(LauncherTest, SwitchFromHandshakeSendsNext) {
    script("exit 0\n");
    options.start = nanolinux::launcher::Start::HandOff;
    std::vector<std::string> stageVerbs;
    options.stageVerb = [&](const std::string& v) { stageVerbs.push_back(v); return true; };
    std::unique_ptr<LinuxLauncher> l = make();
    // Commit a RetroArch core launch (as overlayLaunchGame does), without the trigger handler.
    l->commit(LaunchTuple().romPath("/storage/roms/snes/a.sfc")
                  .game("snes", "/storage/roms/snes/a.sfc", "/c/snes9x_libretro_android.so")
                  .core("/c/snes9x_libretro_android.so")
                  .app("com.retroarch.aarch64"));
    std::string err;
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    EXPECT_EQ(requests, (std::vector<std::string>{"next"}));
    EXPECT_TRUE(stageVerbs.empty());
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("definition"), "retroarch");
    EXPECT_EQ(v.getString("rom"), "/storage/roms/snes/a.sfc");
    // Standalone app pick.
    defs.push_back(parseDef(ppssppDef(dir_ / "ppsspp")));
    ASSERT_TRUE(writeExecutable(dir_ / "ppsspp", "#!/bin/sh\nexit 0\n"));
    options.definitions = &defs;
    l = make();
    // A commit writes only the keys it names (the property store is the process's): the RetroArch
    // core above is cleared as overlayLaunchGame's standalone tuple and overlayLaunchPackage do.
    l->commit(LaunchTuple().romPath("/r/a.iso").core("").app("org.ppsspp.ppsspp"));
    requests.clear();
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    EXPECT_EQ(requests, (std::vector<std::string>{"next"}));
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("definition"), "ppsspp");
    // Plan refusal: stage close, no next.
    l->commit(LaunchTuple().romPath("").core("").app("org.nosuch.app"));
    requests.clear();
    EXPECT_FALSE(l->switchFromHandshake(&err));
    EXPECT_TRUE(requests.empty());
    EXPECT_EQ(stageVerbs, (std::vector<std::string>{"close"}));
    // Over a kept app (Keep Running): the session is asked to start it after the park; a refusal leaves
    // the app alone.
    EXPECT_FALSE(l->switchFromHandshake(&err, true));
    EXPECT_EQ(stageVerbs, (std::vector<std::string>{"close"}));
    l->commit(LaunchTuple().romPath("/r/a.iso").core("").app("org.ppsspp.ppsspp"));
    ASSERT_TRUE(l->switchFromHandshake(&err, true)) << err;
    EXPECT_EQ(requests, (std::vector<std::string>{"next:park"}));
}

// The switch's own request, with no hook in the way: "next" goes out on the session's request key, and
// the answer to its sequence number is waited for on the done key (sysseams::requestAndWait). The
// answer written within the request's write is seen too.
TEST_F(LauncherTest, TheSwitchWaitsForTheSessionsOwnAnswer) {
    using nanolinux::launcher::kLaunchNextKindKey;
    script("exit 0\n");
    options.start = nanolinux::launcher::Start::HandOff;
    options.sessionRequest = nullptr;
    // The control keys' own request writer: an earlier test's installPlatform() left one that writes nothing.
    nanolinux::controlkeys::Handlers handlers;
    handlers.launch = [](const nanolinux::controlkeys::LaunchRequest&) {};
    handlers.runHook = [](const std::string&) {};
    nanolinux::controlkeys::install(handlers);
    std::vector<std::string> stageVerbs;
    options.stageVerb = [&](const std::string& v) { stageVerbs.push_back(v); return true; };
    std::unique_ptr<LinuxLauncher> l = make();
    std::string answer;
    std::vector<std::string> verbs;
    const int id = nanocompat::addPropertyObserver(
        "sys.thimsy.session.request", [&](std::string_view, std::string_view v) {
            const std::string request(v);
            const size_t colon = request.find(':');
            ASSERT_NE(colon, std::string::npos);
            verbs.push_back(request.substr(colon + 1));
            // Another request's answer first: not this one's.
            property_set("sys.thimsy.session.done", "999999:ok");
            property_set("sys.thimsy.session.done", (request.substr(0, colon) + ":" + answer).c_str());
        });
    l->commit(LaunchTuple().romPath("/storage/roms/snes/a.sfc")
                  .game("snes", "/storage/roms/snes/a.sfc", "/c/snes9x_libretro_android.so")
                  .core("/c/snes9x_libretro_android.so")
                  .app("com.retroarch.aarch64"));
    std::string err;
    answer = "ok";
    EXPECT_TRUE(l->switchFromHandshake(&err)) << err;
    EXPECT_EQ(verbs, (std::vector<std::string>{"next"}));
    EXPECT_TRUE(stageVerbs.empty());
    EXPECT_EQ(get(kLaunchNextKindKey), "game");
    // The session's own words come back, and the stage is closed.
    answer = "error:no launch in between";
    EXPECT_FALSE(l->switchFromHandshake(&err));
    EXPECT_EQ(err, "no launch in between");
    EXPECT_EQ(stageVerbs, (std::vector<std::string>{"close"}));
    nanocompat::removePropertyObserver(id);
}

// A RetroArch game picked over a running one, with the keys as the overlay writes them: the game's record
// (its core in launch_game_core) and the package, and no launch_core. The core still reaches RetroArch.
TEST_F(LauncherTest, SwitchFromHandshakeTakesTheOverlaysCore) {
    script("exit 0\n");
    options.start = nanolinux::launcher::Start::HandOff;
    std::unique_ptr<LinuxLauncher> l = make();
    l->commit(LaunchTuple().romPath("").core("").app(""));   // as the home's hand-off left them
    l->commit(LaunchTuple().game("snes", "/storage/roms/snes/b.sfc",
                                 "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so"));
    l->commit(LaunchTuple().app("com.retroarch.aarch64"));
    std::string err;
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    android::njson::Value v;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("core"), "snes9x");
    EXPECT_EQ(v.getString("rom"), "/storage/roms/snes/b.sfc");
    // RetroArch from Applications next: no game and no core left over.
    l->commit(LaunchTuple().romPath("").core(""));
    l->commit(LaunchTuple().app("com.retroarch.aarch64"));
    ASSERT_TRUE(l->switchFromHandshake(&err)) << err;
    ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
    EXPECT_EQ(v.getString("core"), "");
    EXPECT_EQ(v.getString("rom"), "");
}

// A game switched to by another of its emulator's packages: launch_app stays set over the game, and the
// Quick Menu keeps its Screen Orientation under it, so it holds the name the next launch looks that up by.
// A switch that is refused leaves the key to the overlay, which clears it.
TEST_F(LauncherTest, SwitchFromHandshakeLeavesTheNameTheNextLaunchReads) {
    options.start = nanolinux::launcher::Start::HandOff;
    options.stageVerb = [](const std::string&) { return true; };
    bool answer = true;
    options.sessionRequestAndWait = [&answer](const std::string&, std::string* error) {
        if (!answer && error) *error = "no launch in between";
        return answer;
    };
    defs.push_back(parseDef(ppssppDef(dir_ / "ppsspp")));
    ASSERT_TRUE(writeExecutable(dir_ / "ppsspp", "#!/bin/sh\nexit 0\n"));
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    for (const bool parkOld : {false, true}) {
        SCOPED_TRACE(parkOld);
        l->commit(LaunchTuple().romPath("").game("psp", "/r/a.iso", "").core("").app("org.ppsspp.ppssppgold"));
        ASSERT_TRUE(l->switchFromHandshake(&err, parkOld)) << err;
        android::njson::Value v;
        ASSERT_TRUE(android::njson::parse(compat_test::readFile(options.runDir + "/launch.json"), &v));
        EXPECT_EQ(v.getString("package"), "org.ppsspp.ppsspp");
        EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "org.ppsspp.ppsspp");
    }
    answer = false;
    l->commit(LaunchTuple().app("org.ppsspp.ppssppgold"));
    EXPECT_FALSE(l->switchFromHandshake(&err));
    EXPECT_EQ(get("sys.gammaos.nano.launch_app"), "org.ppsspp.ppssppgold");
}

// A switch that fails after the old game closed is named for what was being started: the kind is
// written first, so a plan refused here (nothing is sent to the session) has it too.
TEST_F(LauncherTest, SwitchFromHandshakeNamesTheKindBeforeItCanFail) {
    using nanolinux::launcher::kLaunchNextKindKey;
    options.start = nanolinux::launcher::Start::HandOff;
    options.stageVerb = [](const std::string&) { return true; };
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    l->commit(LaunchTuple().romPath("").game("", "", "").core("").app("org.nosuch.app"));
    EXPECT_FALSE(l->switchFromHandshake(&err));
    EXPECT_EQ(get(kLaunchNextKindKey), "app");
    l->commit(LaunchTuple().romPath("/r/a.iso").game("psp", "/r/a.iso", "").core("").app("org.nosuch.emulator"));
    EXPECT_FALSE(l->switchFromHandshake(&err));
    EXPECT_EQ(get(kLaunchNextKindKey), "game");
}

// Parity item 20: launchRotation adds the orient token's turn to the panel's; a monitor never
// turns; orientTokenFor resolves a ROM launch by its emulator package and an app by its own.
TEST_F(LauncherTest, OrientTokenTurnsTheLaunch) {
    GameFacts f;
    f.panelRotation = 90;
    const struct { const char* token; int deg; } cases[] = {
        {"", 270}, {"landscape", 270}, {"none", 270}, {"auto", 270},
        {"rev_landscape", 90}, {"portrait", 0}, {"rev_portrait", 180},
    };
    for (const auto& c : cases) {
        f.orientToken = c.token;
        EXPECT_EQ(nanolinux::launcher::launchRotation(f), c.deg) << c.token;
    }
    // Auto takes the accelerometer's turn at the launch (IIO-ACCEL's sys.thimsy.accel.turn); with
    // none published it reads as Landscape.
    f.orientToken = "auto";
    f.accelTurn = 90;
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 180);
    f.accelTurn = 270;
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 0);
    f.accelTurn = 0;
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 270);
    f.orientToken = "portrait";
    f.accelTurn = 90;   // only Auto reads it
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 0);
    property_set("sys.thimsy.accel.turn", "180");
    EXPECT_EQ(nanolinux::launcher::gameFactsNow().accelTurn, 180);
    property_set("sys.thimsy.accel.turn", "");
    EXPECT_EQ(nanolinux::launcher::gameFactsNow().accelTurn, 0);
    f.docked = true;
    f.output = "HDMI-A-1";
    EXPECT_EQ(nanolinux::launcher::launchRotation(f), 0);  // a monitor is never turned

    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::string file = d / "nano_app_orient.json";
    FILE* fp = fopen(file.c_str(), "w");
    ASSERT_TRUE(fp != nullptr);
    fputs(R"({"version":1,"apps":{"com.retroarch.aarch64":"portrait","app.a":"rev_landscape"}})", fp);
    fclose(fp);
    setenv("THIMSY_APP_ORIENT_FILE", file.c_str(), 1);
    property_set("persist.gammaos.nano.orientation", "landscape");
    property_set("persist.gammaos.nano.orient_mode", "normal");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("com.retroarch.aarch64", false), "portrait");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("org.ppsspp.ppsspp", false), "landscape");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("app.a", true), "rev_landscape");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("app.b", true), "none");
    property_set("persist.gammaos.nano.orientation", "portrait");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("org.ppsspp.ppsspp", false), "portrait");
    property_set("persist.gammaos.nano.orient_mode", "force_rev_portrait");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("com.retroarch.aarch64", false), "rev_portrait");
    EXPECT_EQ(nanolinux::launcher::orientTokenFor("app.a", true), "rev_portrait");
    unsetenv("THIMSY_APP_ORIENT_FILE");
    property_set("persist.gammaos.nano.orient_mode", "");
    property_set("persist.gammaos.nano.orientation", "");
}

// The game's file reaches the program as one argument, spaces and all, and the program under its own name.
TEST_F(LauncherTest, TheChildsArgumentsAreNotSplit) {
    ASSERT_TRUE(writeExecutable(options.retroarch, "#!/bin/sh\nprintf '%s\\n' \"$#\" \"$0\" \"$@\" > '" + out + "'\n"));
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    const std::string rom = "/storage/1234-ABCD/ROMs/snes/A Game's  Name (USA) $1.sfc";
    ASSERT_TRUE(launchNow(*l, core(rom), &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    EXPECT_EQ(compat_test::readFile(out), "7\n" + options.retroarch + "\n-L\n" + (dir_ / "snes9x_libretro.so") +
                                                  "\n--config\n" + (dir_ / "retroarch.cfg") + "\n--appendconfig\n" + append +
                                                  "\n" + rom + "\n");
}

// The panel was not Nano's any more (threadLoop's exit path gave it up first, the usual case): the
// game starts all the same, and nothing is taken back.
TEST_F(LauncherTest, APanelAlreadyGivenUpIsNoReasonNotToStart) {
    script("exit 0\n");
    display.releaseOk = false;
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(launchNow(*l, core(), &err)) << err;
    ASSERT_TRUE(nanolinux::launcher::waitForChild(*l, 5).has_value());
    EXPECT_EQ(display.joined(), "release");
}

// RetroArch's append config cannot be written: nothing starts, here or in the session, as the pads
// and the picture's turn would be another launch's.
TEST_F(LauncherTest, NoLaunchWithoutItsAppendConfig) {
    using Leave = LinuxLauncher::Leave;
    script("exit 0\n");
    options.runDir = dir_ / "a-file";
    ASSERT_TRUE(writeExecutable(options.runDir, "", 0644));
    std::unique_ptr<LinuxLauncher> l = make();
    std::string err;
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    EXPECT_FALSE(l->startQueued(&err));
    EXPECT_NE(err, "");
    EXPECT_FALSE(l->childRunning());
    EXPECT_EQ(display.joined(), "");
    options.start = nanolinux::launcher::Start::HandOff;
    l = make();
    ASSERT_TRUE(l->launch(core(), &err)) << err;
    EXPECT_EQ(l->startAndLeave(nullptr, &err), Leave::NotStarted);
    EXPECT_EQ(requests, (std::vector<std::string>{"launch:failed"}));
    EXPECT_NE(access(out.c_str(), F_OK), 0);
}

// Cards written on a PC have GAME.ISO: the type is read in any case.
TEST(LauncherPlan, AFilesTypeInCapitals) {
    const emudefs::Definition ppsspp = parseDef(ppssppDef());
    EXPECT_TRUE(nanolinux::launcher::acceptsContent(ppsspp, ppsspp.launch[0], "", "/storage/A/PSP/GAME.ISO"));
    EXPECT_FALSE(nanolinux::launcher::acceptsContent(ppsspp, ppsspp.launch[0], "", "/storage/A/PSP/GAME.M3U"));
}

// PR 160: a game's name may begin with "-". The emulator gets the whole path, one argument that begins
// with "/", so the name is never read as an option.
TEST(LauncherPlan, ANameThatBeginsWithADash) {
    const std::vector<emudefs::Definition> defs = {parseDef(ppssppDef("/usr/bin/ppsspp"))};
    const std::string rom = "/storage/A/PSP/--fullscreen=0 -Game-.iso";
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.ppsspp.ppsspp", rom, "psp"), defs, context(), &plan,
                                             &err)) << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/ppsspp", "--fullscreen", rom}));
}

// {home} is the definition's config folder (Mupen64Plus takes it as an argument).
TEST(LauncherPlan, HomeIsTheDefinitionsFolder) {
    const std::vector<emudefs::Definition> defs = {parseDef(R"({"schema": 1, "id": "n64", "name": "N64",
  "kind": "standalone", "packages": ["com.n64"], "systems": ["n64"], "extensions": [".z64"],
  "config": {"home": "/storage/.config/n64", "main": "/storage/.config/n64/n64.cfg"},
  "launch": {"linux": [{"id": "n64", "argv": ["/usr/bin/n64", "--configdir", "{home}", "{file.path}"]}]}})")};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("com.n64", "/r/a.z64", "n64"), defs, context(), &plan, &err))
            << err;
    EXPECT_EQ(plan.argv, (std::vector<std::string>{"/usr/bin/n64", "--configdir", "/storage/.config/n64", "/r/a.z64"}));
}

// Every turn a panel can have: ScummVM's own setting for a quarter turn left and a half turn too.
TEST(LauncherPlan, AConfigRotationHasEveryTurn) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    const std::string home = d / "scummvm";
    const std::vector<emudefs::Definition> defs = {parseDef(scummvmConfigRotationDef(home))};
    LaunchPlan plan;
    std::string err;
    ASSERT_TRUE(nanolinux::launcher::planFor(packageRequest("org.scummvm.scummvm", ""), defs, context(), &plan, &err))
            << err;
    const std::string lock = d / "provision.lock";
    ASSERT_TRUE(nanolinux::launcher::applyRotationSettings(plan, 90, lock, &err)) << err;
    EXPECT_EQ(compat_test::readFile(home + "/scummvm.ini"), "[scummvm]\nrotation_mode = 270\n");
    ASSERT_TRUE(nanolinux::launcher::applyRotationSettings(plan, 180, lock, &err)) << err;
    EXPECT_EQ(compat_test::readFile(home + "/scummvm.ini"), "[scummvm]\nrotation_mode = 180\n");
}

// A definition's program may be a link (/usr/bin/ppsspp to PPSSPPSDL): /proc names the file it leads
// to, and the emulator still counts as running, so its settings are not written under it.
TEST(RunningEmulators, AProgramThatIsALink) {
    compat_test::ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    ASSERT_TRUE(writeExecutable(d / "PPSSPPSDL", ""));
    ASSERT_EQ(symlink((d / "PPSSPPSDL").c_str(), (d / "ppsspp").c_str()), 0);
    char real[PATH_MAX] = {};
    ASSERT_TRUE(realpath((d / "PPSSPPSDL").c_str(), real) != nullptr);
    const std::vector<emudefs::Definition> defs = {parseDef(ppssppDef(d / "ppsspp"))};
    Options o;
    o.definitions = &defs;
    EXPECT_EQ(nanolinux::launcher::emulatorIdFor(real, o), "org.ppsspp.ppsspp");
    // Only the whole name is RetroArch's.
    EXPECT_EQ(nanolinux::launcher::emulatorIdFor("/usr/bin/notretroarch", o), "");
    EXPECT_EQ(nanolinux::launcher::emulatorIdFor("/usr/bin/retroarch-backup", o), "");
}
