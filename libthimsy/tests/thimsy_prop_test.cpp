// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-prop, run as a program (its path is in THIMSY_PROP).
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"

using thimsy::ConfigStore;
using thimsy_test::ScratchDir;

namespace {

class PropTool : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* p = getenv("THIMSY_PROP");
        // Not a skip: both builds set it, and a skipped suite still counts as passed.
        ASSERT_TRUE(p && *p) << "THIMSY_PROP is not set";
        tool = p;
        roots.persistFile = dir / "storage/.config/thimsy/persist.props";
        roots.runDir = dir / "run/thimsy/props";
        env = {"THIMSY_PERSIST_FILE=" + roots.persistFile, "THIMSY_RUN_DIR=" + roots.runDir,
               "THIMSY_DEVICE_JSON=" + (dir / "device.json"), "THIMSY_BUILD_PROPS=" + (dir / "build.props"),
               "THIMSY_INSTALL_JSON=" + (dir / "install.json"), "THIMSY_SERIAL_DT=" + (dir / "dt-serial-number"),
               "THIMSY_NVMEM_DIR=" + (dir / "nvmem")};
    }
    thimsy_test::ToolResult run(std::vector<std::string> args) {
        args.insert(args.begin(), tool);
        return thimsy_test::runTool(args, env);
    }
    std::unique_ptr<ConfigStore> store() { return ConfigStore::open(roots); }
    void writeBootFiles() {
        thimsy_test::spit(dir / "build.props", "# build facts\nro.thimsy.version=0.1.0\nro.build.id = T1\n\n");
        thimsy_test::spit(dir / "device.json", R"({
            "id": "anbernic-rg-arc-d", "family": "rk3566", "model": "Anbernic RG ARC-D", "ram_mb": 2048,
            "panel": {"width": 480, "height": 640, "rotation": 90},
            "audio": {"card": "rk817_ext", "card_index": 1, "playback": {"control": "Playback Mux"}},
            "bluetooth": true,
            "pad": {"face_buttons": 6, "hotkey": {"button": "BTN_MODE"}, "labels": {"BTN_MODE": "F"}},
            "modules": ["joypad", "rumble"],
            "product": {"manufacturer": "Anbernic", "model": "RG ARC-D"},
            "props": {"ro.gammaos.device": "arc-d"}
        })");
        thimsy_test::spit(dir / "install.json", R"({"profile": "small", "ro.product.model": "not me"})");
    }

    ScratchDir dir;
    std::string tool;
    ConfigStore::Roots roots;
    std::vector<std::string> env;
};

}  // namespace

TEST_F(PropTool, SetGetAndList) {
    EXPECT_EQ(run({"set", "sys.thimsy.a", "1"}).code(), 0);
    EXPECT_EQ(run({"get", "sys.thimsy.a"}).out, "1\n");
    EXPECT_EQ(run({"get", "sys.thimsy.none", "dflt"}).out, "dflt\n");
    EXPECT_EQ(run({"get", "sys.thimsy.none"}).out, "\n");
    EXPECT_EQ(run({"set", "persist.gammaos.scraper.sspass", "hunter2"}).code(), 0);
    EXPECT_EQ(run({"set", "persist.gammaos.lines", "a\nb"}).code(), 0);
    const auto list = run({"list"});
    EXPECT_EQ(list.code(), 0);
    EXPECT_EQ(list.out,
              "persist.gammaos.lines=a\\nb\n"
              "persist.gammaos.scraper.sspass=<redacted>\n"
              "sys.thimsy.a=1\n");
    EXPECT_EQ(run({"list", "sys."}).out, "sys.thimsy.a=1\n");
    // get is explicit: it prints the value, for scripts that need it.
    EXPECT_EQ(run({"get", "persist.gammaos.scraper.sspass"}).out, "hunter2\n");
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.gammaos.lines"), "a\nb");
}

TEST_F(PropTool, RefusalsAndUsage) {
    const auto tooLong = run({"set", "sys.x", std::string(92, 'v')});
    EXPECT_EQ(tooLong.code(), 1);
    EXPECT_NE(tooLong.err.find("91"), std::string::npos) << tooLong.err;
    EXPECT_EQ(run({"set", "bad..key", "1"}).code(), 1);
    EXPECT_EQ(run({}).code(), 64);
    EXPECT_EQ(run({"frob"}).code(), 64);
    EXPECT_EQ(run({"set", "only-key"}).code(), 64);
    EXPECT_EQ(run({"--help"}).code(), 0);
}

TEST_F(PropTool, BootWritesReadOnlyKeysAndSeals) {
    writeBootFiles();
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(r.err, "");
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->readOnlySealed());
    // build.props
    EXPECT_EQ(s->get("ro.thimsy.version"), "0.1.0");
    EXPECT_EQ(s->get("ro.build.id"), "T1");
    // The match keys NanoDeviceKeys and device-keys.json read (I24).
    for (const char* k : {"ro.product.model", "ro.product.vendor.model", "ro.product.odm.model"}) {
        EXPECT_EQ(s->get(k), "RG ARC-D") << k;
    }
    for (const char* k : {"ro.product.manufacturer", "ro.product.vendor.manufacturer", "ro.product.odm.manufacturer"}) {
        EXPECT_EQ(s->get(k), "Anbernic") << k;
    }
    EXPECT_EQ(s->get("ro.product.device"), "anbernic-rg-arc-d");
    EXPECT_EQ(s->get("ro.board.platform"), "rk3566");
    EXPECT_EQ(s->get("ro.product.brand"), "");  // not given, not invented
    EXPECT_EQ(s->get("ro.gammaos.device"), "arc-d");
    // The device's own facts.
    EXPECT_EQ(s->get("ro.thimsy.device.id"), "anbernic-rg-arc-d");
    EXPECT_EQ(s->get("ro.thimsy.device.model"), "Anbernic RG ARC-D");
    EXPECT_EQ(s->get("ro.thimsy.device.ram_mb"), "2048");
    EXPECT_EQ(s->get("ro.thimsy.device.panel.rotation"), "90");
    EXPECT_EQ(s->list("ro.thimsy.device.pad").size(), 0u);  // only top-level, panel, audio and touch scalars
    // The ARC-D's one function button, printed F, with no Back button.
    EXPECT_EQ(s->get("ro.thimsy.device.function_label"), "F");
    EXPECT_EQ(s->get("ro.thimsy.device.function_only"), "1");
    // D20sound's card (linux/docs/init.md) and D35bluetooth's switch.
    EXPECT_EQ(s->get("ro.thimsy.device.audio.card"), "rk817_ext");
    EXPECT_EQ(s->get("ro.thimsy.device.audio.card_index"), "1");
    EXPECT_EQ(s->list("ro.thimsy.device.audio.playback").size(), 0u);
    EXPECT_EQ(s->get("ro.thimsy.device.bluetooth"), "true");
    // The names the init scripts, thimsy-session and Nano's control keys read.
    EXPECT_EQ(s->get("ro.thimsy.family"), "rk3566");
    EXPECT_EQ(s->get("ro.thimsy.device.family"), "rk3566");
    EXPECT_EQ(s->get("ro.thimsy.modules"), "joypad rumble");
    // install.json may only add ro.thimsy.install.*.
    EXPECT_EQ(s->get("ro.thimsy.install.profile"), "small");
    EXPECT_EQ(s->get("ro.thimsy.install.ro_product_model"), "not me");

    const auto again = run({"boot"});
    EXPECT_EQ(again.code(), 1);
    EXPECT_NE(again.err.find("already sealed"), std::string::npos);
    EXPECT_EQ(run({"set", "ro.thimsy.late", "1"}).code(), 1);
    EXPECT_EQ(run({"get", "ro.product.model"}).out, "RG ARC-D\n");
}

TEST_F(PropTool, BootFunctionButtonFacts) {
    const struct {
        const char* pad;
        const char* label;
        const char* only;
    } cases[] = {
        {R"({"hotkey": {"button": "BTN_MODE", "back": "KEY_BACK"}, "labels": {"BTN_MODE": "M"}})", "M", ""},
        {R"({"hotkey": {"button": "BTN_MODE"}})", "", "1"},   // the QEMU machine: no printed name
        {R"({"hotkey": {"back": "KEY_BACK", "fallback": "back"}})", "", ""},
        {R"({"face_buttons": 4})", "", ""},
    };
    int n = 0;
    for (const auto& c : cases) {
        ScratchDir d;
        thimsy_test::spit(d / "device.json", std::string(R"({"id": "x", "pad": )") + c.pad + "}");
        const std::vector<std::string> env2 = {
            "THIMSY_PERSIST_FILE=" + (d / "persist.props"), "THIMSY_RUN_DIR=" + (d / "run"),
            "THIMSY_DEVICE_JSON=" + (d / "device.json"),    "THIMSY_BUILD_PROPS=" + (d / "build.props"),
            "THIMSY_INSTALL_JSON=" + (d / "install.json"),  "THIMSY_SERIAL_DT=" + (d / "dt-serial-number"),
            "THIMSY_NVMEM_DIR=" + (d / "nvmem")};
        thimsy_test::runTool({tool, "boot"}, env2);
        const auto get = [&](const char* k) { return thimsy_test::runTool({tool, "get", k}, env2).out; };
        EXPECT_EQ(get("ro.thimsy.device.function_label"), std::string(c.label) + "\n") << n;
        EXPECT_EQ(get("ro.thimsy.device.function_only"), std::string(c.only) + "\n") << n;
        ++n;
    }
}

// The names printed on the buttons, for the button map: a key each, and none for a label that is no text.
TEST_F(PropTool, BootButtonLabels) {
    thimsy_test::spit(dir / "device.json",
                      R"({"id": "x", "pad": {"labels": {"BTN_SOUTH": "B", "BTN_THUMBR": "C", "BTN_EAST": 1}}})");
    run({"boot"});
    EXPECT_EQ(run({"get", "ro.thimsy.device.button_label.BTN_SOUTH"}).out, "B\n");
    EXPECT_EQ(run({"get", "ro.thimsy.device.button_label.BTN_THUMBR"}).out, "C\n");
    EXPECT_EQ(run({"get", "ro.thimsy.device.button_label.BTN_EAST"}).out, "\n");
    EXPECT_EQ(run({"list", "ro.thimsy.device.button_label."}).out,
              "ro.thimsy.device.button_label.BTN_SOUTH=B\n"
              "ro.thimsy.device.button_label.BTN_THUMBR=C\n");
}

// Whether the handheld's own buttons have L3 and R3, which decides what Hotkey Combo offers.
TEST_F(PropTool, BootStickClicks) {
    const struct {
        const char* pad;
        const char* clicks;
    } cases[] = {
        {R"({"buttons": [{"to": "BTN_SOUTH"}, {"to": "BTN_THUMBL"}, {"to": "BTN_THUMBR"}]})", "1"},
        {R"({"buttons": [{"to": "BTN_SOUTH"}, {"to": "BTN_THUMBL"}]})", "0"},   // one of the two is not enough
        {R"({"buttons": [{"to": "BTN_SOUTH"}]})", "0"},
        {R"({"buttons": []})", ""},
        {R"({"face_buttons": 4})", ""},
    };
    int n = 0;
    for (const auto& c : cases) {
        ScratchDir d;
        thimsy_test::spit(d / "device.json", std::string(R"({"id": "x", "pad": )") + c.pad + "}");
        const std::vector<std::string> env2 = {
            "THIMSY_PERSIST_FILE=" + (d / "persist.props"), "THIMSY_RUN_DIR=" + (d / "run"),
            "THIMSY_DEVICE_JSON=" + (d / "device.json"),    "THIMSY_BUILD_PROPS=" + (d / "build.props"),
            "THIMSY_INSTALL_JSON=" + (d / "install.json"),  "THIMSY_SERIAL_DT=" + (d / "dt-serial-number"),
            "THIMSY_NVMEM_DIR=" + (d / "nvmem")};
        thimsy_test::runTool({tool, "boot"}, env2);
        EXPECT_EQ(thimsy_test::runTool({tool, "get", "ro.thimsy.device.stick_clicks"}, env2).out,
                  std::string(c.clicks) + "\n") << n;
        ++n;
    }
}

// How many sticks the handheld has: "0" is an answer, and a pad block that does not say writes nothing.
TEST_F(PropTool, BootStickCount) {
    const struct {
        const char* pad;
        const char* sticks;
    } cases[] = {
        {R"({"sticks": []})", "0"},   // the ARC-D, the ARC-S
        {R"({"sticks": [{"name": "left"}]})", "1"},
        {R"({"sticks": [{"name": "left"}, {"name": "right"}]})", "2"},
        {R"({"face_buttons": 4})", ""},
        {R"({"sticks": "none"})", ""},
    };
    int n = 0;
    for (const auto& c : cases) {
        ScratchDir d;
        thimsy_test::spit(d / "device.json", std::string(R"({"id": "x", "pad": )") + c.pad + "}");
        const std::vector<std::string> env2 = {
            "THIMSY_PERSIST_FILE=" + (d / "persist.props"), "THIMSY_RUN_DIR=" + (d / "run"),
            "THIMSY_DEVICE_JSON=" + (d / "device.json"),    "THIMSY_BUILD_PROPS=" + (d / "build.props"),
            "THIMSY_INSTALL_JSON=" + (d / "install.json"),  "THIMSY_SERIAL_DT=" + (d / "dt-serial-number"),
            "THIMSY_NVMEM_DIR=" + (d / "nvmem")};
        thimsy_test::runTool({tool, "boot"}, env2);
        EXPECT_EQ(thimsy_test::runTool({tool, "get", "ro.thimsy.device.sticks"}, env2).out,
                  std::string(c.sticks) + "\n") << n;
        // And which (D-pad Acts As, CU-DPAD-AXIS).
        const std::string names = !*c.sticks ? "" : *c.sticks == '0' ? "none" : *c.sticks == '1' ? "left" : "left,right";
        EXPECT_EQ(thimsy_test::runTool({tool, "get", "ro.thimsy.device.stick_names"}, env2).out, names + "\n") << n;
        ++n;
    }
}

// How the four letters lie, for the button map; a pad block that does not say writes nothing.
TEST_F(PropTool, BootFaceLayout) {
    thimsy_test::spit(dir / "device.json", R"({"id": "x", "pad": {"face_layout": "saturn"}})");
    run({"boot"});
    EXPECT_EQ(run({"get", "ro.thimsy.device.face_layout"}).out, "saturn\n");
}

TEST_F(PropTool, BootWithoutAFaceLayout) {
    thimsy_test::spit(dir / "device.json", R"({"id": "x", "pad": {"face_buttons": 4}})");
    run({"boot"});
    EXPECT_EQ(run({"get", "ro.thimsy.device.face_layout"}).out, "\n");
}

// S-16 and S-12 (CU-REG-BUILD): the kernel's release and the unit's serial, from the running
// system. The device tree's serial-number comes first (NUL-terminated, as the kernel shows it).
TEST_F(PropTool, BootWritesTheKernelAndTheDeviceTreeSerial) {
    writeBootFiles();
    thimsy_test::spit(dir / "dt-serial-number", std::string("c3d9b8674f4b94f6\0", 17));
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(r.err, "");
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    struct utsname u;
    ASSERT_EQ(uname(&u), 0);
    EXPECT_EQ(s->get("ro.thimsy.kernel"), u.release);
    EXPECT_EQ(s->get("ro.thimsy.serial"), "c3d9b8674f4b94f6");
}

// Without serial-number, the CPU id in a Rockchip OTP through nvmem, mixed as U-Boot mixes it: the
// odd bytes and the even bytes, a CRC-32 (no inversion) of each, 16 hex digits.
TEST_F(PropTool, BootSerialFromTheRockchipOtp) {
    writeBootFiles();
    const std::string dev = dir / "nvmem/rockchip-otp0";
    ASSERT_TRUE(thimsy::makeDirs(dev + "/of_node"));
    thimsy_test::spit(dev + "/of_node/compatible", std::string("rockchip,rk3568-otp\0", 20));
    std::string otp(0x40, '\0');
    for (int i = 0; i < 16; ++i) otp[0x0a + i] = static_cast<char>(0x10 + i);
    thimsy_test::spit(dev + "/nvmem", otp);
    // An unprogrammed block of another kind, listed first, is passed over.
    ASSERT_TRUE(thimsy::makeDirs(dir / "nvmem/a-blank/of_node"));
    thimsy_test::spit(dir / "nvmem/a-blank/of_node/compatible", std::string("rockchip,rk3399-efuse\0", 22));
    thimsy_test::spit(dir / "nvmem/a-blank/nvmem", std::string(0x40, '\xff'));
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.serial"), "e8031c2b28fa5a31");
}

// The QEMU disk has neither: no serial, and no warning for it.
TEST_F(PropTool, BootWithoutASerialIsNoWarning) {
    writeBootFiles();
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(r.err, "");
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.serial"), "");
    EXPECT_NE(s->get("ro.thimsy.kernel"), "");
}

// S-7: Android's version properties pass through build.props unchanged (20-build-props.sh writes
// them; NanoSysInfo.h reads them), and device.json cannot stand in for the running system's.
TEST_F(PropTool, BootKeepsAndroidsVersionProperties) {
    thimsy_test::spit(dir / "build.props",
                      "ro.thimsy.version=0.1.0\nro.thimsy.release=test 48\nro.thimsy.commit=4bf96ed-dirty\n"
                      "ro.thimsy.build.date=2026-12-07T00:00:00Z\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "rk3566", "model": "M",
                                               "props": {"ro.thimsy.serial": "fake", "ro.thimsy.kernel": "fake"}})");
    thimsy_test::spit(dir / "dt-serial-number", std::string("0123456789abcdef\0", 17));
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 2) << r.err;  // device.json's two entries are ignored, with warnings
    EXPECT_NE(r.err.find("ro.thimsy.serial from"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.version"), "0.1.0");
    EXPECT_EQ(s->get("ro.thimsy.release"), "test 48");
    EXPECT_EQ(s->get("ro.thimsy.commit"), "4bf96ed-dirty");
    EXPECT_EQ(s->get("ro.thimsy.build.date"), "2026-12-07T00:00:00Z");
    EXPECT_EQ(s->get("ro.thimsy.serial"), "0123456789abcdef");
    EXPECT_NE(s->get("ro.thimsy.kernel"), "fake");
}

TEST_F(PropTool, BootPrecedenceAndFallbacks) {
    thimsy_test::spit(dir / "build.props", "ro.product.model=FROM-BUILD\nsys.not.ro=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "h700", "model": "DT Model",
                                               "props": {"sys.x": "no", "ro.ok": "yes"}})");
    const auto r = run({"boot", "--install", dir / "absent.json"});
    EXPECT_EQ(r.code(), 2);  // sealed, with warnings
    EXPECT_NE(r.err.find("sys.not.ro"), std::string::npos) << r.err;
    EXPECT_NE(r.err.find("props.sys.x ignored"), std::string::npos) << r.err;
    EXPECT_NE(r.err.find("ro.product.model from"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.product.model"), "FROM-BUILD");     // the build's identity wins
    EXPECT_EQ(s->get("ro.product.vendor.model"), "DT Model");  // falls back to the device-tree model
    EXPECT_EQ(s->get("ro.board.platform"), "h700");            // falls back to the family
    EXPECT_EQ(s->get("ro.ok"), "yes");
    EXPECT_EQ(s->get("ro.thimsy.family"), "h700");
    EXPECT_EQ(s->get("ro.thimsy.modules"), "");                // no "modules": none
    EXPECT_TRUE(s->readOnlySealed());
}

// The device keys Nano's capability rules read (IMPLEMENTATION.md B.9 "Device keys",
// CU-REG-NANO-16): derived from the blocks; an absent block, or the importer's raw "fans", writes
// nothing.
TEST_F(PropTool, BootDerivesTheCapabilityDeviceKeys) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "rk3566", "model": "M",
        "fan": {"pwm": "/sys/class/hwmon/hwmon0/pwm1"}, "leds": {"backend": "multicolor",
        "zones": [{"name": "all", "nodes": ["/sys/class/leds/l1"]}]},
        "touch": {"present": true}, "sensors": {"accel": {"name": "mxc4005"}}, "slide": {},
        "panels": {"count": 2}})");
    auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.device.fan"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.leds"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.touch"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.accelerometer"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.slide"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.panels"), "2");
}

// DUAL-PANEL (CU-DUAL-PANEL-1): the main panel's port and a panel mounted turned, by port; a port
// out of range writes nothing.
TEST_F(PropTool, BootWritesTheTwoPanelKeys) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "rk3566", "model": "M",
        "panels": {"count": 2, "main": 1, "mount_rotation": {"1": 180, "7": 180},
                   "backlight": {"0": "backlight", "1": "backlight-dsi2", "2": "../../etc", "3": ".x"},
                   "touch": {"0": "Goodix Capacitive TouchScreen", "1": " lead", "2": "tab\there"}}})");
    auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.device.panels"), "2");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.main"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.mount_rotation.1"), "180");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.mount_rotation.7"), "");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.backlight.0"), "backlight");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.backlight.1"), "backlight-dsi2");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.backlight.2"), "");   // would leave /sys/class/backlight
    EXPECT_EQ(s->get("ro.thimsy.device.panels.backlight.3"), "");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.touch.0"), "Goodix Capacitive TouchScreen");
    EXPECT_EQ(s->get("ro.thimsy.device.panels.touch.1"), "");   // a leading space
    EXPECT_EQ(s->get("ro.thimsy.device.panels.touch.2"), "");   // not printable
}

// The touch block's scalars, for Nano's mounting of the touchscreen (W40-C10, nanotouch::
// mountFromDevice): written as they are, false included, since a written flag means the block
// states the whole calibration; the match object is not a scalar and writes nothing.
TEST_F(PropTool, BootWritesTheTouchBlocksScalars) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "rk3566", "model": "M",
        "touch": {"present": true, "match": {"name": "Goodix Capacitive TouchScreen"},
                  "size_x": 640, "size_y": 480, "swap_xy": true, "invert_x": false}})");
    auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.device.touch"), "1");
    EXPECT_EQ(s->get("ro.thimsy.device.touch.swap_xy"), "true");
    EXPECT_EQ(s->get("ro.thimsy.device.touch.invert_x"), "false");
    EXPECT_EQ(s->get("ro.thimsy.device.touch.invert_y"), "");
    EXPECT_EQ(s->get("ro.thimsy.device.touch.size_x"), "640");
    EXPECT_EQ(s->list("ro.thimsy.device.touch.match").size(), 0u);
}

TEST_F(PropTool, BootDerivesNoDeviceKeyFromAbsentBlocks) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "rk3566", "model": "M",
        "fans": [{"pwm": "pwm1"}], "leds": [], "touch": {"present": false}, "sensors": {}})");
    auto r = run({"boot"});
    EXPECT_EQ(r.code(), 0) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    for (const char* k : {"ro.thimsy.device.fan", "ro.thimsy.device.fans", "ro.thimsy.device.leds",
                          "ro.thimsy.device.touch", "ro.thimsy.device.accelerometer",
                          "ro.thimsy.device.slide", "ro.thimsy.device.panels"}) {
        EXPECT_EQ(s->get(k), "") << k;
    }
}

// Only an RGB block the Leds module drives turns Cap::Leds on (RGB-LED, CU-RGB-LED-2): not the
// importer's list of plain LED nodes, nor a pending block, nor one without zones. One boot per test:
// boot seals ro.* for the rest of the boot.
class PropToolLeds : public PropTool {
 protected:
    std::string ledsKeyAfterBoot(const std::string& leds) {
        thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
        thimsy_test::spit(dir / "device.json",
                          R"({"id": "dev", "family": "h700", "model": "M", "leds": )" + leds + "}");
        auto r = run({"boot"});
        EXPECT_EQ(r.code(), 0) << r.err;
        auto s = store();
        return s ? s->get("ro.thimsy.device.leds") : std::string("<no store>");
    }
};

TEST_F(PropToolLeds, NoneForThePlainLedList) {
    EXPECT_EQ(ledsKeyAfterBoot(R"([{"name": "power", "path": "/sys/class/leds/power"}])"), "");
}

TEST_F(PropToolLeds, NoneForAPendingBlock) {
    EXPECT_EQ(ledsKeyAfterBoot(R"({"backend": "pending", "power": "/sys/class/leds/rgb:kbd_backlight"})"), "");
}

TEST_F(PropToolLeds, NoneForABlockWithoutZones) {
    EXPECT_EQ(ledsKeyAfterBoot(R"({"backend": "serial"})"), "");
}

TEST_F(PropToolLeds, OneForASerialBlock) {
    EXPECT_EQ(ledsKeyAfterBoot(R"({"backend": "serial", "zones": [{"name": "all", "count": 8}],
        "serial": {"device": "/dev/ttyS5", "baud": 115200}})"), "1");
}

TEST_F(PropTool, BootRefusesBadModuleNames) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", R"({"id": "dev", "family": "h700", "model": "M",
                                               "modules": ["ok_1", "bad name", 3, "dash-ok"]})");
    const auto r = run({"boot"});
    EXPECT_EQ(r.code(), 2) << r.err;
    EXPECT_NE(r.err.find("module name is ignored"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("ro.thimsy.modules"), "ok_1 dash-ok");
}

TEST_F(PropTool, BootWithBrokenOrMissingFiles) {
    thimsy_test::spit(dir / "build.props", "ro.thimsy.version=1\n");
    thimsy_test::spit(dir / "device.json", "{\"id\": \"x\",}");
    auto r = run({"boot"});
    EXPECT_EQ(r.code(), 2);
    EXPECT_NE(r.err.find("line 1"), std::string::npos) << r.err;
    auto s = store();
    EXPECT_EQ(s->get("ro.thimsy.version"), "1");
    EXPECT_TRUE(s->readOnlySealed());

    ScratchDir other;
    std::vector<std::string> env2 = {"THIMSY_PERSIST_FILE=" + (other / "p"), "THIMSY_RUN_DIR=" + (other / "run")};
    r = thimsy_test::runTool({tool, "boot", "--device", other / "no.json", "--build", other / "no.props", "--install",
                              other / "no.json"},
                             env2);
    EXPECT_EQ(r.code(), 2);
    EXPECT_NE(r.err.find("missing"), std::string::npos);
}

// OA-35: --defaults (S02props passes thimsy-data's copy of mods/nano-theme.props) stores each
// persist.* default persist.props lacks, as a choice made in Settings is stored.
TEST_F(PropTool, BootStoresTheDefaultsPersistPropsLacks) {
    writeBootFiles();
    {
        auto s = store();
        ASSERT_TRUE(s != nullptr);
        ASSERT_TRUE(s->set("persist.gammaos.nano.esde.themeset", "slate-es-de"));  // the user's choice
    }
    thimsy_test::spit(dir / "defaults.props",
                      "# the theme\n\n"
                      "persist.gammaos.nano.ndstheme=3\n"
                      "persist.gammaos.nano.esde.themeset=colorful-simplified-es-de\n"
                      "  persist.gammaos.nano.minima.bg = 1a1a2e \r\n"
                      "persist.gammaos.nano.empty=\n"
                      "persist.gammaos.nano.nav_sounds=0");  // no newline at the end
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(r.err, "");
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->readOnlySealed());
    EXPECT_EQ(s->get("ro.thimsy.version"), "0.1.0");
    EXPECT_EQ(s->get("persist.gammaos.nano.ndstheme"), "3");
    EXPECT_EQ(s->get("persist.gammaos.nano.esde.themeset"), "slate-es-de");  // never replaced
    EXPECT_EQ(s->get("persist.gammaos.nano.minima.bg"), "1a1a2e");
    EXPECT_EQ(s->get("persist.gammaos.nano.nav_sounds"), "0");
    EXPECT_EQ(s->list("persist.").size(), 4u);  // an empty default stores nothing
    const std::string text = thimsy_test::slurp(roots.persistFile);
    EXPECT_NE(text.find("persist.gammaos.nano.ndstheme=3\n"), std::string::npos) << text;
}

TEST_F(PropTool, DefaultsOnALaterBootKeepTheUsersChoices) {
    writeBootFiles();
    thimsy_test::spit(dir / "defaults.props", "persist.gammaos.nano.nav_sounds=0\npersist.gammaos.nano.ndstheme=3\n");
    ASSERT_EQ(run({"boot", "--defaults", dir / "defaults.props"}).code(), 0);
    ASSERT_EQ(run({"set", "persist.gammaos.nano.nav_sounds", "1"}).code(), 0);  // chosen in Settings
    struct stat before;
    ASSERT_EQ(stat(roots.persistFile.c_str(), &before), 0);
    // The next boot: a fresh run dir (tmpfs on a device), the same persist.props.
    ScratchDir nextBoot;
    for (auto& e : env) {
        if (e.rfind("THIMSY_RUN_DIR=", 0) == 0) e = "THIMSY_RUN_DIR=" + (nextBoot / "props");
    }
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(run({"get", "persist.gammaos.nano.nav_sounds"}).out, "1\n");
    EXPECT_EQ(run({"get", "persist.gammaos.nano.ndstheme"}).out, "3\n");
    struct stat after;
    ASSERT_EQ(stat(roots.persistFile.c_str(), &after), 0);
    EXPECT_EQ(after.st_ino, before.st_ino);  // every key had a value: persist.props was not rewritten
}

TEST_F(PropTool, BadDefaultsLinesAreWarnings) {
    writeBootFiles();
    thimsy_test::spit(dir / "defaults.props",
                      "persist.gammaos.nano.ndstheme=3\n"
                      "ro.not.persist=1\n"
                      "sys.thimsy.x=1\n"
                      "not a line\n"
                      "persist..bad=1\n"
                      "persist.gammaos.nano.long=" + std::string(92, 'v') + "\n"
                      "persist.gammaos.nano.nav_sounds=0\n");
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    EXPECT_EQ(r.code(), 2) << r.err;  // sealed and seeded, with warnings
    for (const char* want : {"\"ro.not.persist=1\" ignored", "\"sys.thimsy.x=1\" ignored", "\"not a line\" ignored",
                             "\"persist..bad=1\" ignored", "persist.gammaos.nano.long ignored"}) {
        EXPECT_NE(r.err.find(want), std::string::npos) << want << "\n" << r.err;
    }
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->readOnlySealed());
    EXPECT_EQ(s->get("persist.gammaos.nano.ndstheme"), "3");
    EXPECT_EQ(s->get("persist.gammaos.nano.nav_sounds"), "0");
    EXPECT_EQ(s->get("persist.gammaos.nano.long"), "");
    EXPECT_EQ(s->get("ro.not.persist"), "");
    EXPECT_EQ(s->get("sys.thimsy.x"), "");
}

TEST_F(PropTool, MissingDefaultsFileIsAWarning) {
    writeBootFiles();
    EXPECT_EQ(run({"boot", "--defaults"}).code(), 64);
    const auto r = run({"boot", "--defaults", dir / "absent.props"});
    EXPECT_EQ(r.code(), 2);
    EXPECT_NE(r.err.find("absent.props: missing"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->readOnlySealed());
    EXPECT_EQ(s->get("ro.thimsy.version"), "0.1.0");
    EXPECT_EQ(s->list("persist.").size(), 0u);
}

// W8-DEFAULTS-10: the defaults do not depend on the seal. A second boot run in the same boot still
// exits 1 at "already sealed", and seeds the defaults first.
TEST_F(PropTool, AlreadySealedStillSeedsTheDefaults) {
    writeBootFiles();
    ASSERT_EQ(run({"boot"}).code(), 0);
    thimsy_test::spit(dir / "defaults.props", "persist.gammaos.nano.ndstheme=3\nro.not.persist=1\n");
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    EXPECT_EQ(r.code(), 1);
    EXPECT_NE(r.err.find("already sealed"), std::string::npos) << r.err;
    EXPECT_NE(r.err.find("\"ro.not.persist=1\" ignored"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_EQ(s->get("persist.gammaos.nano.ndstheme"), "3");
    EXPECT_EQ(s->get("ro.not.persist"), "");
    EXPECT_EQ(s->get("ro.thimsy.version"), "0.1.0");
}

// W8-DEFAULTS-10: when ro.* can't be sealed (here its directory is not writable) the run fails
// (exit 1), and the defaults are stored all the same.
TEST_F(PropTool, FailedSealStillSeedsTheDefaults) {
    if (geteuid() == 0) GTEST_SKIP() << "root writes into a read-only directory";
    writeBootFiles();
    thimsy_test::spit(dir / "defaults.props", "persist.gammaos.nano.ndstheme=3\n");
    {
        auto s = store();  // creates the run dir's ro/
        ASSERT_TRUE(s != nullptr);
    }
    const std::string roDir = roots.runDir + "/ro";
    ASSERT_EQ(chmod(roDir.c_str(), 0555), 0);
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    chmod(roDir.c_str(), 0755);
    EXPECT_EQ(r.code(), 1);
    EXPECT_NE(r.err.find("can't seal ro.*"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_FALSE(s->readOnlySealed());
    EXPECT_EQ(s->get("persist.gammaos.nano.ndstheme"), "3");
}

TEST_F(PropTool, WatchPrintsAChange) {
    auto r = run({"watch", "--timeout", "100", "sys.never"});
    EXPECT_EQ(r.code(), 1);  // nothing changed in time
    EXPECT_EQ(r.out, "");

    // A writer that keeps changing the key until it is stopped; watch --once exits on the first.
    fflush(stdout);
    fflush(stderr);
    const pid_t writer = fork();
    ASSERT_GE(writer, 0);  // kill(-1) below would end every process of this user
    if (writer == 0) {
        auto s = ConfigStore::open(roots);
        for (int i = 0; s && i < 400; ++i) {
            s->set("sys.thimsy.w", std::to_string(i));
            s->set("sys.thimsy.wpass", "hunter2-" + std::to_string(i));
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        _exit(0);
    }
    r = run({"watch", "--once", "--timeout", "8000", "sys.thimsy.w"});
    const auto secret = run({"watch", "--once", "--timeout", "8000", "sys.thimsy.wpass"});
    kill(writer, SIGKILL);
    waitpid(writer, nullptr, 0);
    EXPECT_EQ(r.code(), 0) << r.err;
    EXPECT_EQ(r.out.rfind("sys.thimsy.w=", 0), 0u) << r.out;
    EXPECT_EQ(std::count(r.out.begin(), r.out.end(), '\n'), 1);
    EXPECT_EQ(secret.out, "sys.thimsy.wpass=<redacted>\n");
}

// install.json is on the card: whatever is under its name, the boot goes on and the device's own
// keys are written. A FIFO held it for good, and a huge file was read whole.
TEST_F(PropTool, ABadInstallJsonIsLeftOut) {
    const std::string install = dir / "install.json";
    struct Case {
        const char* name;
        std::function<void()> make;
        const char* error;
    };
    const std::vector<Case> cases = {
        {"empty", [&] { thimsy_test::spit(install, ""); }, "install.json: "},
        {"cut short", [&] { thimsy_test::spit(install, "{\"device\": \"x\", \"prof"); }, "install.json: "},
        {"a FIFO", [&] { ASSERT_EQ(mkfifo(install.c_str(), 0644), 0); }, "install.json: ignored"},
        {"a folder", [&] { ASSERT_EQ(mkdir(install.c_str(), 0755), 0); }, "install.json: ignored"},
        {"too big",
         [&] { thimsy_test::spit(install, "{\"profile\": \"small\"}" + std::string(64u << 10, ' ')); },
         "install.json: ignored"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        writeBootFiles();
        ASSERT_EQ(unlink(install.c_str()), 0);
        c.make();
        // A boot of its own: ro.* is sealed once per run dir.
        ScratchDir boot;
        ConfigStore::Roots own = roots;
        own.runDir = boot / "props";
        for (auto& e : env) {
            if (e.rfind("THIMSY_RUN_DIR=", 0) == 0) e = "THIMSY_RUN_DIR=" + own.runDir;
        }
        const auto r = run({"boot"});
        EXPECT_EQ(r.code(), 2) << r.err;
        EXPECT_NE(r.err.find(c.error), std::string::npos) << r.err;
        auto s = ConfigStore::open(own);
        ASSERT_TRUE(s != nullptr);
        EXPECT_TRUE(s->readOnlySealed());
        EXPECT_EQ(s->get("ro.thimsy.family"), "rk3566");
        EXPECT_EQ(s->get("ro.thimsy.modules"), "joypad rumble");
        EXPECT_EQ(s->list("ro.thimsy.install.").size(), 0u);
        thimsy_test::removeTree(install);
    }
}

// A worn card that only reads: the defaults can't be stored, but the device is still known, with its
// modules, so the menu comes up as usual.
TEST_F(PropTool, AReadOnlyDataPartitionStillGetsTheDevicesKeys) {
    if (geteuid() == 0) GTEST_SKIP() << "root writes into a read-only directory";
    writeBootFiles();
    thimsy_test::spit(dir / "defaults.props", "persist.gammaos.nano.ndstheme=3\n");
    const std::string config = dir / "storage/.config/thimsy";
    ASSERT_TRUE(thimsy::makeDirs(config));
    ASSERT_EQ(chmod(config.c_str(), 0555), 0);
    const auto r = run({"boot", "--defaults", dir / "defaults.props"});
    chmod(config.c_str(), 0755);
    EXPECT_EQ(r.code(), 1);
    EXPECT_NE(r.err.find("the defaults were not stored"), std::string::npos) << r.err;
    auto s = store();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->readOnlySealed());
    EXPECT_EQ(s->get("ro.thimsy.family"), "rk3566");
    EXPECT_EQ(s->get("ro.thimsy.modules"), "joypad rumble");
    EXPECT_EQ(s->get("persist.gammaos.nano.ndstheme"), "");
}
