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

// EQ's settings (settings.d/eq.inc; S-1/audio, S-15; docs/linux/DECISIONS.md CU-EQ-8) on a scratch
// property store and a scratch features folder: without thimsy-eq's marker no EQ key is supported
// (the rows hide); with it every one of the 51 is, kept under Android's name, where thimsy-eq's
// plugin reads it; and nothing else of the GammaEQ family is.

#include "Capabilities.h"
#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

// The keys nano/GammaEqDsp.h and the Settings > EQ pages name (NanoMenuPS3Menu.cpp's GammaEQ
// bindings and ps3BumpEqSeqs), sorted.
const std::vector<std::string> kEqKeys = {
    "persist.sys.gammaeq.enable",      "persist.sys.gammaeq.force",        "persist.sys.gammaeq.postgain_db",
    "persist.sys.gammaeq.preamp_db",   "persist.sys.gammaeq.spk_only",     "persist.sys.spk.cryst",
    "persist.sys.spk.cryst.amount",    "persist.sys.spk.cryst.hz",         "persist.sys.spk.cryst.limit",
    "persist.sys.spk.cryst.mix",       "persist.sys.spk.cryst.postgain_db", "persist.sys.spk.cryst.pregain_db",
    "persist.sys.spk.cryst.seq",       "persist.sys.spk.lbp",              "persist.sys.spk.lbp.atk",
    "persist.sys.spk.lbp.fc",          "persist.sys.spk.lbp.rel",          "persist.sys.spk.lbp.seq",
    "persist.sys.spk.lbp.thr",         "persist.sys.spk.mp",               "persist.sys.spk.mp.atk",
    "persist.sys.spk.mp.hpf",          "persist.sys.spk.mp.lpf",           "persist.sys.spk.mp.rel",
    "persist.sys.spk.mp.seq",          "persist.sys.spk.mp.thr",           "persist.sys.spk.peq",
    "persist.sys.spk.peq.a1",          "persist.sys.spk.peq.a2",           "persist.sys.spk.peq.b0",
    "persist.sys.spk.peq.b1",          "persist.sys.spk.peq.b2",           "persist.sys.spk.peq.keepheadroom",
    "persist.sys.spk.peq.limit",       "persist.sys.spk.peq.pregain",      "persist.sys.spk.peq.seq",
    "persist.sys.spk.peq2",            "persist.sys.spk.peq2.a1",          "persist.sys.spk.peq2.a2",
    "persist.sys.spk.peq2.b0",         "persist.sys.spk.peq2.b1",          "persist.sys.spk.peq2.b2",
    "persist.sys.spk.peq2.seq",        "persist.sys.spk.wide",             "persist.sys.spk.wide.amount",
    "persist.sys.spk.wide.fc",         "persist.sys.spk.wide.hpf",         "persist.sys.spk.wide.limit",
    "persist.sys.spk.wide.mix",        "persist.sys.spk.wide.pre",         "persist.sys.spk.wide.seq",
};

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

bool touch(const std::string& path) {
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    fclose(f);
    return true;
}

class EqSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
        setenv("THIMSY_PLANE_LIB", "/nonexistent/libthimsy-plane.so", 1);
        setenv("THIMSY_SHADERS_DIR", "/nonexistent/builtin", 1);
    }
    void TearDown() override {
        unsetenv("THIMSY_FEATURES_DIR");
        unsetenv("THIMSY_PLANE_LIB");
        unsetenv("THIMSY_SHADERS_DIR");
    }

    ScratchDir dir;
    std::string features;
};

}  // namespace

TEST(EqSettingsRows, FiftyOneRowsKeepTheRules) {
    EXPECT_EQ(kEqKeys.size(), 51u);
    for (const std::string& p : nanolinux::settings::fragmentProblems()) ADD_FAILURE() << p;
    std::vector<std::string> eqRows;
    for (const std::string& r : nanolinux::settings::fragmentSettings()) {
        if (r.rfind("prop persist.sys.gammaeq.", 0) == 0 || r.rfind("prop persist.sys.spk.", 0) == 0)
            eqRows.push_back(r.substr(5));
    }
    EXPECT_EQ(eqRows, kEqKeys);   // fragmentSettings lists the exact rows sorted by key
}

TEST_F(EqSettingsTest, HiddenWithoutThePlugin) {
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    for (const std::string& k : kEqKeys) EXPECT_FALSE(settings->supports(SettingSource::kProp, k)) << k;
    EXPECT_FALSE(settings->write(SettingSource::kProp, "persist.sys.gammaeq.enable", "1"));
    EXPECT_EQ(prop("persist.sys.gammaeq.enable"), "<unset>");
}

TEST_F(EqSettingsTest, EveryKeyWithThePlugin) {
    ASSERT_TRUE(touch(features + "/speaker-eq"));   // as thimsy-eq's package installs it
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    for (const std::string& k : kEqKeys) EXPECT_TRUE(settings->supports(SettingSource::kProp, k)) << k;
    // Defaults as the menu gives them; values kept as they are, under Android's names, where the
    // plugin reads them.
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.sys.gammaeq.spk_only", "1"), "1");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.sys.gammaeq.enable", "1"));
    EXPECT_EQ(prop("persist.sys.gammaeq.enable"), "1");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.sys.spk.wide.mix", "0.35"));
    EXPECT_EQ(settings->read(SettingSource::kProp, "persist.sys.spk.wide.mix", "1.0"), "0.35");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.sys.gammaeq.preamp_db", "-3"));
    EXPECT_EQ(prop("persist.sys.gammaeq.preamp_db"), "-3");
    // Nothing else of the family: AudioFlinger's route flag is not a setting, and an unknown key
    // under the prefixes is not one either.
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "sys.gammaeq.route.spk"));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.sys.spk.peq3"));
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.sys.gammaeq"));
}
