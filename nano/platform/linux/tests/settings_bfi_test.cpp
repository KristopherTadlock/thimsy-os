/*
 * Copyright (C) 2026 The Thimsy OS Project
 * SPDX-License-Identifier: Apache-2.0
 */
// Black Frame Insertion (parity item 15): Enable, Mode and Black Floor are supported with the
// bfi marker alone, whatever the display reports; the other 23 BFI keys are not.
#include <algorithm>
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
const std::vector<std::string> kPorted = {
    "persist.gammaos.bfi.enable", "persist.gammaos.bfi.mode", "persist.gammaos.bfi.black_floor"};
const std::vector<std::string> kHidden = {
    "persist.gammaos.bfi.preset", "persist.gammaos.bfi.pattern",
    "persist.gammaos.bfi.polarity_period_ms", "persist.gammaos.bfi.subframe.enable",
    "persist.gammaos.bfi.subframe.phase_step", "persist.gammaos.bfi.subframe.cadence_min",
    "persist.gammaos.bfi.seam_brightness", "persist.gammaos.bfi.seam_follow_brightness",
    "persist.gammaos.bfi.flip.out_frames", "persist.gammaos.bfi.flip.in_frames",
    "persist.gammaos.bfi.flip.sat", "persist.gammaos.bfi.flip.gamma",
    "persist.gammaos.bfi.flip.use_auto", "persist.gammaos.bfi.flip.auto_dip",
    "persist.gammaos.bfi.flip.contrast.enable", "persist.gammaos.bfi.flip.contrast",
    "persist.gammaos.bfi.flip.contrast_pivot", "persist.gammaos.bfi.flip.contrast.hw",
    "persist.gammaos.bfi.flip.zero_eps", "persist.gammaos.bfi.flip.rgb.r",
    "persist.gammaos.bfi.flip.rgb.g", "persist.gammaos.bfi.flip.rgb.b"};
bool touch(const std::string& path) { FILE* f=fopen(path.c_str(),"w"); if(!f) return false; fclose(f); return true; }
class BfiSettingsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string err; ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    features = dir / "features"; ASSERT_EQ(mkdir(features.c_str(),0700),0);
    setenv("THIMSY_FEATURES_DIR", features.c_str(), 1);
  }
  void TearDown() override { unsetenv("THIMSY_FEATURES_DIR"); }
  ScratchDir dir; std::string features;
};
}  // namespace
TEST(BfiSettingsRows, OnlyThreeRows) {
  EXPECT_TRUE(nanolinux::settings::fragmentProblems().empty());
  auto rows = nanolinux::settings::fragmentSettings();
  for (auto& k:kPorted) EXPECT_TRUE(std::find(rows.begin(),rows.end(),"prop "+k)!=rows.end()) << k;
  for (auto& k:kHidden) EXPECT_TRUE(std::find(rows.begin(),rows.end(),"prop "+k)==rows.end()) << k;
}
TEST_F(BfiSettingsTest, MarkerAloneWhateverDisplay) {
  auto settings = nanolinux::settings::create(nullptr);
  for (auto& k:kPorted) EXPECT_FALSE(settings->supports(SettingSource::kProp,k)) << k;
  ASSERT_TRUE(touch(features+"/bfi"));
  property_set("sys.thimsy.display.colour","0");
  property_set("sys.thimsy.display.shown","HDMI-A-1");
  settings = nanolinux::settings::create(nullptr);
  for (auto& k:kPorted) EXPECT_TRUE(settings->supports(SettingSource::kProp,k)) << k;
  for (auto& k:kHidden) {
    EXPECT_FALSE(settings->supports(SettingSource::kProp,k)) << k;
    EXPECT_FALSE(settings->write(SettingSource::kProp,k,"1")) << k;
  }
  EXPECT_TRUE(settings->write(SettingSource::kProp,"persist.gammaos.bfi.enable","true"));
  EXPECT_TRUE(settings->write(SettingSource::kProp,"persist.gammaos.bfi.mode","layer"));
  EXPECT_TRUE(settings->write(SettingSource::kProp,"persist.gammaos.bfi.black_floor","0.2"));
  EXPECT_EQ(settings->read(SettingSource::kProp,"persist.gammaos.bfi.black_floor","0.0"),"0.2");
}
