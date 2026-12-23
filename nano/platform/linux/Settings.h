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

// The Linux nanoplat::Settings (NanoPlatform.h; docs/linux/ARCHITECTURE-AUDIT.md step 3, the
// settings-dispatcher seam). A keyed table, fail closed:
//
// - kProp: a key in the table of Nano's own preferences (Settings.cpp's kNanoPreferences: settings
//   whose only reader is Nano, docs/linux/audit-2026-11-26/inv_props.md class 1a) is kept in the
//   property store (persist.props), read and written as is. So is a key of the controls settings
//   thimsy-padd acts on (Settings.cpp's kPaddSettings: ABXY Swap, Devices to Capture, the hotkeys,
//   Controller Bindings; docs/linux/controls.md), which gammapad and PhoneWindowManager read on
//   Android. So is a key thimsy-session acts on (Settings.cpp's kSessionSettings: External Display >
//   Audio Output, the sound card the session gives Nano; FEATURE-GAPS D-8), which system_server reads
//   on Android. So are the global shader settings (persist.gammaos.shader.*, the shared model's
//   GS_KEY_PREFIX; docs/linux/global-shaders.md 6), which SurfaceFlinger reads on Android and the
//   shader runner in libthimsy-plane on Linux, once the image ships it (caps::globalShadersShipped,
//   read when create() makes the settings; W26-shaders). Every other property is unsupported:
//   the ones another Android process acts on (class 1b: SurfaceFlinger, WindowManager, the gammapad
//   daemon, LiveDisplay, the Rockchip composer), the read-only system ones (ro.*), and any key not
//   in the table, a new upstream row included. The exception: the read-only system state a row shows
//   and Linux provides (Settings.cpp's kReadOnly: ro.product.model, About Device's Device Name; and
//   the fragments' read-only rows) is supported for reading; a write to it is refused.
// - kGlobal, kSecure, kSystem: Android's settings tables. Unsupported, except the system settings
//   Linux implements itself, each kept as a property Nano reads (Settings.cpp's kNative): Font Size
//   (system font_scale, kept as the persist.gammaos.nano.fontscale Nano's render loop applies) and
//   Screen Timeout (system screen_off_timeout, kept as persist.thimsy.system.screen_off_timeout, the
//   value Nano's own idle sleep reads through this dispatcher); and the radio switches the Quick
//   Menu's Wi-Fi and Bluetooth rows are bound to (Settings.cpp's kRadios: global wifi_on and
//   bluetooth_on). A radio read is its switch's key (persist.thimsy.wifi.enabled or
//   persist.thimsy.bluetooth.enabled: "1", else "0"); a write of 1 or true, 0 or false is the system
//   actions' setWifiEnabled or setBluetoothEnabled, the action Nano's own switches take, and nothing
//   when the switch is already there. Bluetooth is supported only when ro.thimsy.device.bluetooth is
//   true, Wi-Fi only with Cap::Wifi, and neither radio without the system actions.
// - The fragment tables (CU-REG-NANO; docs/linux/IMPLEMENTATION.md "Catch-up registries"): rows each
//   work package adds in settings.d/<package>.inc (settings.d/README.md), for any of the four stores.
//   A row names the property the setting is kept in (the key itself by default), how the stored
//   value reads (as is; Android's time_12_24 over Nano's clock12; the image's build number), whether
//   it is read-only, and optionally a capability it needs (supported only while Platform::has()
//   answers true for it). A prefix row supports every property under it. The rows are sorted once,
//   at first use; a row that breaks the rules or repeats a setting is left out and logged
//   (fragmentProblems). This package's own rows are settings.d/reg-nano.inc: Neo Geo Layout, the
//   QS Blacklist keys, Use 24-Hour Format (system time_12_24 over persist.gammaos.nano.clock12) and
//   About Device's Build Number and Kernel Version (ro.thimsy.build.version and .commit,
//   ro.thimsy.kernel).
// - BP Grace Frames (persist.gammaos.shader.bp_grace_frames) is unsupported even with the global
//   shaders shipped: it is SurfaceFlinger's back-pressure window (global-shaders.md 6.1).
// - kNone and an empty key are unsupported.
//
// An unsupported setting reads as its default. A write to it changes nothing, returns false and is
// logged once per setting. A write the store refuses (a value over its 91-byte limit) returns false.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "NanoPlatform.h"

namespace nanolinux {
namespace settings {

// The home's Screen Orientation row (persist.gammaos.nano.orientation; ORIENT W40-D4b, D-6a) is
// Nano's own preference: Display.cpp turns the home on the panel by it when Nano starts (Auto by
// the session Accel module's turn, sys.thimsy.accel.turn; IIO-ACCEL). A write whose turn
// (canvasturn::homeTurnFor, or Auto's current turn) differs from the turn the home shows
// (the Display's sys.thimsy.display.home_turn, which under Auto can lag the Accel turn while
// its restart is held back) while Nano shows on the panel calls
// `restartHome` (LinuxPlatform.cpp: the session's restart-nano), since the home's size is fixed
// at readyToRun.
using RestartHome = void (*)();

// `radios`: the platform's system actions, which turn the Wi-Fi and Bluetooth switches (they must
// outlive the settings); nullptr leaves both radios unsupported. `restartHome`: see above; nullptr:
// a change of the Screen Orientation takes effect at Nano's next start.
std::unique_ptr<nanoplat::Settings> create(nanoplat::SystemActions* radios, RestartHome restartHome = nullptr);

// The table, for tests and the menus' audits.
// Whether the property `key` is one of Nano's own preferences.
bool isNanoPreference(const std::string& key);
// Nano's own preferences, in the table's (strcmp) order.
std::vector<std::string> nanoPreferences();
// Whether the property `key` is a controls setting thimsy-padd acts on.
bool isPaddSetting(const std::string& key);
// Those settings, in the table's (strcmp) order.
std::vector<std::string> paddSettings();
// Whether the property `key` is a setting thimsy-session acts on.
bool isSessionSetting(const std::string& key);
// Those settings, in the table's (strcmp) order.
std::vector<std::string> sessionSettings();
// Whether (source, key) is read-only system state Linux provides (read, never written).
bool isReadOnlySetting(nanoplat::SettingSource source, const std::string& key);
// The property a system setting Linux implements is kept in, or "" when Linux does not implement it
// (always "" for kProp and kNone). A fragment row's property is given whatever its capability says.
std::string nativeStoreKey(nanoplat::SettingSource source, const std::string& key);
// The fragment tables' settings, "<source> <key>" in lookup order (a prefix row as "prop <prefix>*").
std::vector<std::string> fragmentSettings();
// The fragment rows left out, each with why (empty when every row keeps the rules).
std::vector<std::string> fragmentProblems();

}  // namespace settings
}  // namespace nanolinux
