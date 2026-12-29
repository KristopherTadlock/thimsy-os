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

// The host config's parser and the host platform's createPlatform(): the property store at the
// configured roots, property writes as events, the control channel, the display and devices.
// Linked like nano-headless (the compat layer, libthimsy, the shell and ioctl wraps), without Nano.

#include <sys/stat.h>

#include <chrono>
#include <thread>

#include <cutils/properties.h>
#include <gtest/gtest.h>

#include "NanoLaunchCommit.h"
#include "NanoPlatform.h"
#include "headless_test_util.h"
#include "platform/host/FakeLauncher.h"
#include "platform/host/HostConfig.h"
#include "platform/seams/TouchViz.h"

using namespace nanohost;
using headless_test::TmpDir;

namespace {

TEST(HostConfig, Defaults) {
    HostConfig c;
    std::string err;
    ASSERT_TRUE(parseHostConfig("{}", &c, &err)) << err;
    EXPECT_EQ(c.persistFile, "/storage/.config/thimsy/persist.props");
    EXPECT_EQ(c.runDir, "/run/thimsy/props");
    EXPECT_EQ(c.display.width, 1280);
    EXPECT_EQ(c.display.refreshHz, 60);
    EXPECT_EQ(c.shellDefaultStatus, 127);
    EXPECT_TRUE(c.nanoOwnsBootScreen);  // W6-boot
    EXPECT_TRUE(c.touchVizNanoDraws);   // parity-13: Linux's answer
    EXPECT_TRUE(c.overlayLayer);
    EXPECT_TRUE(c.caps.empty());  // W6-caps: every capability true
    EXPECT_TRUE(c.settings.unsupported.empty());
    EXPECT_TRUE(c.settings.values.empty());
    ASSERT_EQ(c.recordProps.size(), 1u);
    EXPECT_EQ(c.recordProps[0], "");
}

// W26-shaders: a scenario boots with Linux's shader answers ("caps": "linux" in nano_scenario.py).
TEST(HostConfig, CapsAsLinuxAnswersThem) {
    HostConfig c;
    std::string err;
    ASSERT_TRUE(parseHostConfig(R"({"caps": {"GlobalShaders": true, "ShaderStatusEveryCustomType": true,
                                             "CustomShaders": false}})",
                                &c, &err))
        << err;
    ASSERT_EQ(c.caps.size(), 3u);
    EXPECT_TRUE(c.caps[0].first == nanoplat::Cap::GlobalShaders);
    EXPECT_TRUE(c.caps[0].second);
    EXPECT_TRUE(c.caps[1].first == nanoplat::Cap::ShaderStatusEveryCustomType);
    EXPECT_TRUE(c.caps[1].second);
    EXPECT_TRUE(c.caps[2].first == nanoplat::Cap::CustomShaders);
    EXPECT_FALSE(c.caps[2].second);
    ASSERT_TRUE(parseHostConfig(R"({"caps": {"GlobalShaders": false}})", &c, &err)) << err;
    ASSERT_EQ(c.caps.size(), 1u);
    EXPECT_FALSE(c.caps[0].second);
}

TEST(HostConfig, Full) {
    const char* text = R"({
      "events": "/run/e.jsonl", "control": "/run/ctl", "persist_file": "/p/persist.props",
      "run_dir": "/p/run", "log_file": "", "barrier": true, "nano_owns_boot_screen": false,
      "touch_viz_nano_draws": false, "overlay_layer": false,
      "display": {"width": 640, "height": 480, "refresh_hz": 50, "count": 2, "rotation": 270, "pace": false, "late_ring": true},
      "devices": [{"path": "/dev/input/event0", "name": "Pad", "bus": 6, "vendor": 21576, "product": 1,
                   "keys": [304, 305], "abs": [{"code": 16, "min": -1, "max": 1}], "props": [0]}],
      "shell": {"rules": [{"match": "am ", "status": 0}, {"match": "id", "exact": true, "stdout": "uid=0\n"}],
                "default_status": 1},
      "record_props": ["sys.", "persist."],
      "caps": {"FactoryReset": false, "Mtp": true},
      "settings": {"unsupported": ["global", "secure:location_mode"], "values": {"system:font_scale": "1.15"}}})";
    HostConfig c;
    std::string err;
    ASSERT_TRUE(parseHostConfig(text, &c, &err)) << err;
    EXPECT_EQ(c.events, "/run/e.jsonl");
    EXPECT_EQ(c.control, "/run/ctl");
    EXPECT_EQ(c.persistFile, "/p/persist.props");
    EXPECT_EQ(c.logFile, "");
    EXPECT_TRUE(c.barrier);
    EXPECT_FALSE(c.nanoOwnsBootScreen);  // W6-boot
    EXPECT_FALSE(c.touchVizNanoDraws);   // parity-13
    EXPECT_FALSE(c.overlayLayer);
    ASSERT_EQ(c.caps.size(), 2u);  // W6-caps
    EXPECT_TRUE(c.caps[0].first == nanoplat::Cap::FactoryReset);
    EXPECT_FALSE(c.caps[0].second);
    EXPECT_TRUE(c.caps[1].first == nanoplat::Cap::Mtp);
    EXPECT_TRUE(c.caps[1].second);
    ASSERT_EQ(c.settings.unsupported.size(), 2u);
    EXPECT_EQ(c.settings.unsupported[1], "secure:location_mode");
    EXPECT_EQ(c.settings.values["system:font_scale"], "1.15");
    EXPECT_EQ(c.display.width, 640);
    EXPECT_EQ(c.display.count, 2);
    EXPECT_EQ(c.display.rotationDeg, 270);
    EXPECT_FALSE(c.display.pace);
    EXPECT_TRUE(c.display.lateRing);
    ASSERT_EQ(c.devices.size(), 1u);
    EXPECT_EQ(c.devices[0].name, "Pad");
    EXPECT_EQ(c.devices[0].vendor, 21576);
    ASSERT_EQ(c.devices[0].keys.size(), 2u);
    ASSERT_EQ(c.devices[0].abs.size(), 1u);
    EXPECT_EQ(c.devices[0].abs[0].code, 16);
    EXPECT_EQ(c.devices[0].abs[0].minimum, -1);
    ASSERT_EQ(c.shellRules.size(), 2u);
    EXPECT_TRUE(c.shellRules[1].exact);
    EXPECT_EQ(c.shellRules[1].out, "uid=0\n");
    EXPECT_EQ(c.shellDefaultStatus, 1);
    ASSERT_EQ(c.recordProps.size(), 2u);
}

TEST(HostConfig, Errors) {
    const char* bad[] = {
        "[]", "{\"nope\": 1}", "{\"display\": {\"width\": 0}}", "{\"display\": {\"rotation\": 45}}",
        "{\"display\": {\"wide\": 1}}", "{\"devices\": [{\"name\": \"no path\"}]}",
        "{\"devices\": [{\"path\": \"/x\", \"keys\": [99999]}]}", "{\"shell\": {\"rules\": [{\"status\": 1}]}}",
        "{\"shell\": {\"rules\": [{\"match\": \"a\", \"status\": 256}]}}", "{\"barrier\": 1}", "{\"events\": 3}",
        "{\"record_props\": [1]}", "{", "{\"nano_owns_boot_screen\": 0}",
        "{\"touch_viz_nano_draws\": 1}",   // parity-13
        "{\"overlay_layer\": \"no\"}",
        // W6-caps
        "{\"caps\": []}", "{\"caps\": {\"NoSuchCap\": false}}", "{\"caps\": {\"Mtp\": 0}}",
        "{\"caps\": {\"Count\": false}}", "{\"settings\": {\"unsupported\": [\"registry\"]}}",
        "{\"settings\": {\"unsupported\": [\"global:\"]}}", "{\"settings\": {\"values\": {\"prop:x\": \"1\"}}}",
        "{\"settings\": {\"values\": {\"global:x\": 1}}}", "{\"settings\": {\"other\": 1}}",
        // W26-shaders: the shader Caps by their enumerator names, as booleans
        "{\"caps\": {\"global_shaders\": true}}", "{\"caps\": {\"CustomShaders\": 1}}",
    };
    for (const char* t : bad) {
        HostConfig c;
        std::string err;
        EXPECT_FALSE(parseHostConfig(t, &c, &err)) << t;
        EXPECT_FALSE(err.empty()) << t;
    }
}

bool waitFor(const std::function<bool()>& cond, int ms = 3000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return cond();
}

TEST(HostPlatform, CreateWiresTheChannel) {
    TmpDir dir;
    ASSERT_EQ(mkdir((dir / "run").c_str(), 0755), 0);
    const std::string events = dir / "events.jsonl";
    const std::string ctl = dir / "ctl";
    ASSERT_EQ(mkfifo(ctl.c_str(), 0600), 0);
    const std::string cfg = dir / "host.json";
    ASSERT_TRUE(headless_test::writeFile(
            cfg, "{\"events\": \"" + events + "\", \"control\": \"" + ctl + "\", \"persist_file\": \"" +
                         (dir / "persist.props") + "\", \"run_dir\": \"" + (dir / "run") +
                         "\", \"log_file\": \"" + (dir / "nano.log") +
                         "\", \"display\": {\"width\": 320, \"height\": 240, \"pace\": false},"
                         " \"record_props\": [\"sys.gammaos.\", \"persist.\"],"
                         " \"volumes\": [{\"id\": \"9602-C755\", \"boot_disk\": true}],"
                         " \"network\": {\"connected\": \"Home\", \"networks\": [{\"ssid\": \"Home\", \"saved_id\": 0}]},"
                         " \"emulators\": {\"cores\": [\"snes9x_libretro_android.so\"]}}"));
    char prog[] = "nano-headless";
    char flag[] = "--host-config";
    std::vector<char> path(cfg.begin(), cfg.end());
    path.push_back('\0');
    char* argv[] = {prog, flag, path.data(), nullptr};
    nanoplat::PlatformArgs args;
    args.argc = 3;
    args.argv = argv;
    // A line written before Nano is up waits in the FIFO and is the first one read.
    const int early = open(ctl.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(early, 0);
    ASSERT_EQ(write(early, "feed 1 304 1\n", 13), 13);
    std::unique_ptr<nanoplat::Platform> p = nanoplat::createPlatform(args);
    ASSERT_TRUE(p != nullptr);
    EXPECT_TRUE(waitFor([&] {
        return headless_test::readFile(events).find("\"type\":1,\"code\":304,\"value\":1") != std::string::npos;
    }));
    EXPECT_EQ(headless_test::readFile(events).find("control_error"), std::string::npos);
    close(early);
    EXPECT_TRUE(p->audio != nullptr);  // G7-audio: FakeAudio
    ASSERT_TRUE(p->volumes != nullptr);   // the config's drives (FakeVolumes.h)
    EXPECT_EQ(p->volumes->cardRoot(), "/storage/9602-C755");

    EXPECT_EQ(displayConfig().width, 320);
    // The services (G7): the fake display, here over host_drm_fake.cpp's HostDrm (no display).
    ASSERT_TRUE(p->display != nullptr);
    EXPECT_EQ(p->display->startScanout(-1, false, nullptr), -1);
    EXPECT_FALSE(p->display->releaseForChild());
    // G7-power: the fake power and system actions.
    ASSERT_TRUE(p->power != nullptr);
    ASSERT_TRUE(p->actions != nullptr);
    p->power->powerAction("reboot");
    EXPECT_TRUE(p->input != nullptr);  // G7-input: the fake input policy
    EXPECT_TRUE(p->pause != nullptr);  // W28-android-pause: the fake game pause
    EXPECT_TRUE(p->pads != nullptr);  // W31-external-controllers: the fake external controllers
    ASSERT_TRUE(p->net != nullptr);  // G7-net: the config's scripted networks
    EXPECT_EQ(p->net->wifiListRadio().connectedSsid, "Home");
    p->net->startWifiScan();
    ASSERT_TRUE(p->boot != nullptr);  // W6-boot: the config's default, Nano owns the boot screen
    EXPECT_TRUE(p->boot->nanoOwnsBootScreen());
    ASSERT_TRUE(p->caps != nullptr);  // W6-caps: the defaults, every capability and setting
    EXPECT_TRUE(p->has(nanoplat::Cap::FactoryReset));
    EXPECT_TRUE(p->has(nanoplat::Cap::GlobalShaders));  // W26-shaders: the firmware's answers
    EXPECT_FALSE(p->has(nanoplat::Cap::ShaderStatusEveryCustomType));
    EXPECT_TRUE(p->has(nanoplat::Cap::CustomShaders));
    ASSERT_TRUE(p->settings != nullptr);
    EXPECT_TRUE(p->settings->supports(nanoplat::SettingSource::kGlobal, "airplane_mode_on"));
    ASSERT_TRUE(p->emulators != nullptr);  // W8-EMU: the config's scripted emulators
    EXPECT_TRUE(p->emulators->coreInstalled("snes9x_libretro_android.so"));
    EXPECT_FALSE(p->emulators->appInstalled("org.ppsspp.ppsspp"));
    EXPECT_TRUE(nanoseam::touchviz::nanoDraws());   // parity-13: the config's default, Linux's answer
    EXPECT_EQ(property_set("sys.gammaos.nano.launch_app", "com.example"), 0);
    EXPECT_EQ(property_set("persist.gammaos.nano.theme", "xmb"), 0);
    EXPECT_EQ(property_set("debug.unrecorded", "1"), 0);
    std::string log = headless_test::readFile(events);
    EXPECT_NE(log.find("{\"ev\":\"start\""), std::string::npos);
    EXPECT_NE(log.find("{\"ev\":\"display\""), std::string::npos);
    EXPECT_NE(log.find("\"op\":\"start\",\"w\":0,\"h\":0"), std::string::npos);
    EXPECT_NE(log.find("\"op\":\"action\",\"action\":\"reboot\""), std::string::npos);
    EXPECT_NE(log.find("\"call\":\"wifi scan\""), std::string::npos);
    EXPECT_NE(log.find("\"key\":\"sys.gammaos.nano.launch_app\",\"value\":\"com.example\""), std::string::npos);
    EXPECT_NE(log.find("\"key\":\"persist.gammaos.nano.theme\",\"value\":\"xmb\""), std::string::npos);
    EXPECT_EQ(log.find("debug.unrecorded"), std::string::npos);
    // The store wrote where the config says.
    EXPECT_NE(headless_test::readFile(dir / "persist.props").find("persist.gammaos.nano.theme=xmb"), std::string::npos);
    EXPECT_EQ(headless_test::readFile(dir / "run/sys.gammaos.nano.launch_app"), "com.example");

    // The control channel answers.
    int w = open(ctl.c_str(), O_WRONLY | O_CLOEXEC);
    ASSERT_GE(w, 0);
    ASSERT_EQ(write(w, "ping p1\n", 8), 8);
    EXPECT_TRUE(waitFor([&] { return headless_test::readFile(events).find("\"token\":\"p1\"") != std::string::npos; }));
    close(w);

    // The fake launcher (G7-launch-b): installed, a call site's commit reaches it and a trigger is
    // a launch event.
    ASSERT_TRUE(p->launcher != nullptr);
    EXPECT_FALSE(p->launcher->childRunning());
    nanoplat::install(std::move(p));
    (void)nanoplat::get();
    android::commitLaunch(android::LaunchTuple()
                                  .core("/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so")
                                  .app("com.retroarch.aarch64")
                                  .doLaunch("1"));
    log = headless_test::readFile(events);
    EXPECT_NE(log.find("\"key\":\"sys.gammaos.nano.do_launch\",\"value\":\"1\""), std::string::npos);
    EXPECT_NE(log.find("{\"ev\":\"launch\""), std::string::npos) << log;
    EXPECT_NE(log.find("\"kind\":\"Core\""), std::string::npos);
    ASSERT_EQ(launchRecord().requests.size(), 1u);
}

TEST(HostPlatform, BadConfigFails) {
    TmpDir dir;
    const std::string cfg = dir / "host.json";
    ASSERT_TRUE(headless_test::writeFile(cfg, "{\"display\": {\"width\": -1}}"));
    setenv("THIMSY_HEADLESS_CONFIG", cfg.c_str(), 1);
    nanoplat::PlatformArgs args;
    EXPECT_TRUE(nanoplat::createPlatform(args) == nullptr);
    setenv("THIMSY_HEADLESS_CONFIG", (dir / "missing.json").c_str(), 1);
    EXPECT_TRUE(nanoplat::createPlatform(args) == nullptr);
    unsetenv("THIMSY_HEADLESS_CONFIG");
}

}  // namespace
