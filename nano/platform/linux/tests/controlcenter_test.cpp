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


// DUAL-PANEL-b2 (CU-DUAL-PANEL-6): Linux's Control Center seam. The volume is thimsy-session's: read
// from its mirror for Nano's volume bar, set through its volume request; no volume per panel; the
// backlights are device.json's panels.backlight by video port; the Screenshot tile (parity-09)
// asks the overlay's plane connection, stood in for below.

#include <gtest/gtest.h>

#include <string>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "display/DisplayOverlayPlane.h"
#include "platform/seams/ControlCenter.h"

// The plane's requestShot (parity-09), stood in for: the first tap is taken, a second while one
// is pending is refused, as the plane does.
namespace nanolinux {
namespace overlayplane {
int gShotRequests = 0;
bool requestShot() { return ++gShotRequests == 1; }
}  // namespace overlayplane
}  // namespace nanolinux

namespace cc = nanoseam::controlcenter;

namespace {

class LinuxControlCenter : public compat_test::StoreTest {
 protected:
    static std::string request() {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get("sys.thimsy.session.request", v, "");
        return v;
    }
};

TEST_F(LinuxControlCenter, TheVolumeIsTheSessionsMirror) {
    cc::Volume v;
    v.cur = 7;
    EXPECT_FALSE(cc::readVolume(&v));   // no mirror yet: the slider keeps what it had
    EXPECT_EQ(v.cur, 7);
    property_set("persist.gammaos.nano.volmax", "20");
    property_set("persist.gammaos.nano.volume", "13");
    ASSERT_TRUE(cc::readVolume(&v));
    EXPECT_EQ(v.cur, 13);
    EXPECT_EQ(v.min, 0);
    EXPECT_EQ(v.max, 20);
    property_set("persist.gammaos.nano.volume", "25");   // past the range: the top of it
    ASSERT_TRUE(cc::readVolume(&v));
    EXPECT_EQ(v.cur, 20);
    property_set("persist.gammaos.nano.volume", "loud");
    EXPECT_FALSE(cc::readVolume(&v));
}

TEST_F(LinuxControlCenter, SettingTheVolumeAsksTheSession) {
    property_set("persist.gammaos.nano.volmax", "20");
    cc::setVolume(8);
    EXPECT_EQ(request(), "1:volume:40");
    cc::setVolume(25);   // clamped to the range
    EXPECT_EQ(request(), "2:volume:100");
    cc::setVolume(-3);
    EXPECT_EQ(request(), "3:volume:0");
    property_set("persist.gammaos.nano.volmax", "15");   // another range: the nearest level
    cc::setVolume(7);
    EXPECT_EQ(request(), "4:volume:47");
}

TEST_F(LinuxControlCenter, NoVolumePerPanelAndTheScreenshotTile) {
    int bottom = -1, top = -1;
    EXPECT_FALSE(cc::readPanelVolumes(10, 20, &bottom, &top));
    cc::setPanelVolumes(3, 4);
    EXPECT_EQ(request(), "");
    EXPECT_TRUE(cc::canScreenshot());   // as Android's seam answers (parity-09)
    nanolinux::overlayplane::gShotRequests = 0;
    cc::screenshot();
    cc::screenshot();   // while one is pending: ignored by the plane
    EXPECT_EQ(nanolinux::overlayplane::gShotRequests, 2);
    EXPECT_EQ(request(), "");   // no session request, no sound, no banner
}

TEST_F(LinuxControlCenter, NoBacklightsWithoutTheDevicesNames) {
    EXPECT_EQ(cc::backlightName(false), "");
    EXPECT_EQ(cc::backlightName(true), "");
    EXPECT_EQ(cc::touchName(false), "");
    EXPECT_EQ(cc::touchName(true), "");
}

// ro. keys are written once, as thimsy-prop does at boot, so each layout has its own store.
TEST_F(LinuxControlCenter, TheMainPanelIsTheTopOne) {
    property_set("ro.thimsy.device.panels.main", "1");
    property_set("ro.thimsy.device.panels.backlight.0", "backlight");
    property_set("ro.thimsy.device.panels.backlight.1", "backlight-dsi2");
    EXPECT_EQ(cc::backlightName(false), "backlight-dsi2");
    EXPECT_EQ(cc::backlightName(true), "backlight");
}

TEST_F(LinuxControlCenter, PortZeroWithoutAMain) {
    property_set("ro.thimsy.device.panels.backlight.0", "top");
    property_set("ro.thimsy.device.panels.backlight.2", "bottom");
    EXPECT_EQ(cc::backlightName(false), "top");
    EXPECT_EQ(cc::backlightName(true), "bottom");
}

TEST_F(LinuxControlCenter, ANameThatWouldLeaveTheFolderIsNone) {
    property_set("ro.thimsy.device.panels.backlight.0", "../top");
    property_set("ro.thimsy.device.panels.backlight.1", ".hidden");
    EXPECT_EQ(cc::backlightName(false), "");
    EXPECT_EQ(cc::backlightName(true), "");
}

// DUAL-PANEL-b3 (CU-DUAL-PANEL-7): the touch screens are chosen as the backlights are.
TEST_F(LinuxControlCenter, TheTouchScreensFollowTheMainPanel) {
    property_set("ro.thimsy.device.panels.main", "1");
    property_set("ro.thimsy.device.panels.touch.0", "Goodix Capacitive TouchScreen");
    property_set("ro.thimsy.device.panels.touch.1", "gt9xx top");
    EXPECT_EQ(cc::touchName(false), "gt9xx top");
    EXPECT_EQ(cc::touchName(true), "Goodix Capacitive TouchScreen");
}

}  // namespace
