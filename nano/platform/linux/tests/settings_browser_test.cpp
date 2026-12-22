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

// BROWSER's settings fragment (settings.d/browser.inc, CU-BROWSER) on a scratch property store:
// Default Browser's pick is supported only on an image carrying a browser (Cap::WebBrowser, the
// web-browser marker thimsy-cog installs), and kept under its own name, where launchUrl reads it.

#include "Capabilities.h"
#include "Settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <string>

#include <cutils/properties.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

constexpr const char kBrowserPkg[] = "persist.gammaos.nano.browser_pkg";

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

class BrowserSettingsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        features = dir / "features";
        ASSERT_EQ(mkdir(features.c_str(), 0700), 0);
        setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
    }
    void TearDown() override { unsetenv("THIMSY_FEATURES_DIR"); }

    ScratchDir dir;
    std::string features;
};

}  // namespace

TEST(BrowserSettingsRows, TheRowKeepsTheRules) {
    for (const std::string& p : nanolinux::settings::fragmentProblems()) ADD_FAILURE() << p;
    bool found = false;
    for (const std::string& r : nanolinux::settings::fragmentSettings())
        if (r == std::string("prop ") + kBrowserPkg) found = true;
    EXPECT_TRUE(found);
    // A gated row of the fragment, not one of Nano's own preferences (the audit's Android keys).
    EXPECT_FALSE(nanolinux::settings::isNanoPreference(kBrowserPkg));
}

TEST_F(BrowserSettingsTest, HiddenWithoutABrowser) {
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_FALSE(settings->supports(SettingSource::kProp, kBrowserPkg));
    EXPECT_FALSE(settings->write(SettingSource::kProp, kBrowserPkg, "emu:cog"));
    EXPECT_EQ(prop(kBrowserPkg), "<unset>");
}

TEST_F(BrowserSettingsTest, KeptWhereTheImageHasTheBrowser) {
    ASSERT_TRUE(touch(features + "/web-browser"));   // as thimsy-cog installs it
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    ASSERT_TRUE(settings != nullptr);
    EXPECT_TRUE(settings->supports(SettingSource::kProp, kBrowserPkg));
    EXPECT_EQ(settings->read(SettingSource::kProp, kBrowserPkg, ""), "");   // unset: the first listed
    EXPECT_TRUE(settings->write(SettingSource::kProp, kBrowserPkg, "emu:cog"));
    EXPECT_EQ(prop(kBrowserPkg), "emu:cog");
    EXPECT_EQ(settings->read(SettingSource::kProp, kBrowserPkg, ""), "emu:cog");
}
