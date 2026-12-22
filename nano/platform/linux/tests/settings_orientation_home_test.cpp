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

// ORIENT's home rows (settings.d/orientation-home.inc, W40-D4b) on a scratch property store: the
// Screen Orientation row is Nano's own preference, and a write that changes the home's turn while
// Nano shows on the panel starts Nano again; Force Orientation is supported behind the
// app-orientation marker (parity item 20).

#include "Settings.h"

#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "compat_test_util.h"

using compat_test::ScratchDir;
using nanoplat::SettingSource;

namespace {

constexpr const char kOrientation[] = "persist.gammaos.nano.orientation";

int gRestarts = 0;
void countRestart() { gRestarts++; }

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "<unset>");
    return v;
}

class OrientationHomeTest : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        gRestarts = 0;
        settings = nanolinux::settings::create(nullptr, countRestart);
        ASSERT_TRUE(settings != nullptr);
    }

    ScratchDir dir;
    std::unique_ptr<nanoplat::Settings> settings;
};

TEST(OrientationHomeRows, TheRowIsAFragmentRow) {
    const std::vector<std::string> rows = nanolinux::settings::fragmentSettings();
    bool found = false;
    for (const std::string& r : rows) found = found || r == std::string("prop ") + kOrientation;
    EXPECT_TRUE(found);
    EXPECT_FALSE(nanolinux::settings::isNanoPreference(kOrientation));   // in the fragment, not the base table
    EXPECT_TRUE(nanolinux::settings::fragmentProblems().empty());
}

TEST_F(OrientationHomeTest, KeptUnderItsOwnName) {
    EXPECT_TRUE(settings->supports(SettingSource::kProp, kOrientation));
    EXPECT_EQ(settings->read(SettingSource::kProp, kOrientation, "landscape"), "landscape");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(prop(kOrientation), "portrait");
    EXPECT_EQ(settings->read(SettingSource::kProp, kOrientation, "landscape"), "portrait");
}

TEST_F(OrientationHomeTest, ForceOrientationNeedsTheMarker) {
    // No marker in this test's features dir (unset: the host's, which has none): unsupported.
    const char* features = getenv("THIMSY_FEATURES_DIR");
    if (features && *features) GTEST_SKIP() << "features dir set by the runner";
    EXPECT_FALSE(settings->supports(SettingSource::kProp, "persist.gammaos.nano.orient_mode"));
    // With the marker thimsy-nano installs, the row is supported and kept under its own name.
    const std::string dirPath = dir / "features";
    ASSERT_EQ(mkdir(dirPath.c_str(), 0700), 0);
    FILE* f = fopen((dirPath + "/app-orientation").c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    setenv("THIMSY_FEATURES_DIR", dirPath.c_str(), 1);
    auto withMarker = nanolinux::settings::create(nullptr, countRestart);
    unsetenv("THIMSY_FEATURES_DIR");
    ASSERT_TRUE(withMarker != nullptr);
    EXPECT_TRUE(withMarker->supports(SettingSource::kProp, "persist.gammaos.nano.orient_mode"));
    EXPECT_TRUE(withMarker->write(SettingSource::kProp, "persist.gammaos.nano.orient_mode",
                                  "force_portrait"));
    EXPECT_EQ(prop("persist.gammaos.nano.orient_mode"), "force_portrait");
}

TEST_F(OrientationHomeTest, ANewTurnOnThePanelStartsNanoAgain) {
    property_set("sys.thimsy.display.shown", "panel");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 1);
    // The same turn again, and Auto (no Accel turn published: Landscape's) after Landscape.
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 1);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "landscape"));
    EXPECT_EQ(gRestarts, 2);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 2);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "rev_portrait"));
    EXPECT_EQ(gRestarts, 3);
}

// IIO-ACCEL: Auto's turn is the Accel module's last stable reading, so choosing Auto in
// Portrait starts Nano again, and leaving Auto for that same fixed turn does not.
TEST_F(OrientationHomeTest, AutoTurnsByTheAccelerometer) {
    property_set("sys.thimsy.display.shown", "panel");
    property_set("sys.thimsy.accel.turn", "270");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 1);   // Landscape's home, Portrait's turn
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 1);   // the same turn, fixed
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 1);
    property_set("sys.thimsy.accel.turn", "90");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "landscape"));
    EXPECT_EQ(gRestarts, 2);   // Auto's 90 to Landscape
    // No turn published (the sensor went away): Auto is Landscape's turn, as Display reads it.
    property_set("sys.thimsy.accel.turn", "");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 2);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 3);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 4);   // Portrait's home, Auto's unpublished Landscape
}

// The restart is owed against the turn the home shows (home_turn), not the
// old row's turn: under Auto the Accel turn can have moved while its restart
// was held back (cooldown, game, sleep), and picking that turn fixed must
// still restart, or nothing turns the home once the row leaves Auto.
TEST_F(OrientationHomeTest, TheShownTurnIsWhatTheWriteIsComparedAgainst) {
    property_set("sys.thimsy.display.shown", "panel");
    property_set("sys.thimsy.display.home_turn", "0");
    property_set("sys.thimsy.accel.turn", "270");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "auto"));
    EXPECT_EQ(gRestarts, 1);   // shown Landscape, Auto's Portrait
    // The home has not restarted yet (shown still 0): leaving Auto for the
    // Accel turn fixed restarts too, where the old row's turn would not.
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 2);
    // Once the home shows Portrait, that same fixed choice is no change,
    // whatever the Accel turn has since done.
    property_set("sys.thimsy.display.home_turn", "270");
    property_set("sys.thimsy.accel.turn", "90");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 2);
    // A fixed row changed behind Nano's back: shown Landscape, row Portrait,
    // choosing Portrait again is the restart that applies it.
    property_set("sys.thimsy.display.home_turn", "0");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 3);
    // No turn published (no splash yet): the old row's turn stands in.
    property_set("sys.thimsy.display.home_turn", "");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 3);
}

TEST_F(OrientationHomeTest, OnAMonitorTheTurnWaitsForThePanel) {
    property_set("sys.thimsy.display.shown", "HDMI-A-1");
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "portrait"));
    EXPECT_EQ(gRestarts, 0);
    EXPECT_EQ(prop(kOrientation), "portrait");   // kept, for the next start on the panel
}

TEST_F(OrientationHomeTest, AnotherKeyStartsNothing) {
    property_set("sys.thimsy.display.shown", "panel");
    EXPECT_TRUE(settings->write(SettingSource::kProp, "persist.gammaos.nano.battpct", "1"));
    EXPECT_EQ(gRestarts, 0);
}

TEST(OrientationHomeNoRestart, WithoutTheHookTheWriteStillKeeps) {
    ScratchDir dir;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    property_set("sys.thimsy.display.shown", "panel");
    std::unique_ptr<nanoplat::Settings> settings = nanolinux::settings::create(nullptr);
    EXPECT_TRUE(settings->write(SettingSource::kProp, kOrientation, "rev_landscape"));
    EXPECT_EQ(prop(kOrientation), "rev_landscape");
}

}  // namespace
