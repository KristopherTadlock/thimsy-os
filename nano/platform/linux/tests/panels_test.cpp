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

// DUAL-PANEL (CU-DUAL-PANEL-2): Linux's built-in panels seam answers from device.json's panels.count
// (ro.thimsy.device.panels), so NanoMenu::hasSecondaryDisplay is true on a two-panel device such as
// the RG DS and false on a one-panel handheld, whatever the compositor stubs say.

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "platform/seams/Panels.h"

namespace {

class LinuxPanels : public compat_test::StoreTest {};

// ro. keys are written once, as thimsy-prop does at boot, so each value has its own store.
TEST_F(LinuxPanels, OneWithoutTheKey) { EXPECT_EQ(nanoseam::panels::builtIn(), 1); }

TEST_F(LinuxPanels, TwoWhenTheDeviceNamesTwo) {
    property_set("ro.thimsy.device.panels", "2");
    EXPECT_EQ(nanoseam::panels::builtIn(), 2);
}

TEST_F(LinuxPanels, OneBeyondWhatTheDrmPathLights) {
    property_set("ro.thimsy.device.panels", "7");
    EXPECT_EQ(nanoseam::panels::builtIn(), 1);
}

}  // namespace
