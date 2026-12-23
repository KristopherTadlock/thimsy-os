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

// The Linux nanoplat::Capabilities (NanoPlatform.h; docs/linux/ARCHITECTURE-AUDIT.md step 3, R3).
// A capability is true only once Linux implements it natively, and the menus hide the rest. Never an
// Android action attempted on Linux: the hidden entries are the ones that would have been refused by
// the shell gate or stored with no effect.
//
// Each capability has one rule in Capabilities.cpp's table (CU-REG-NANO; docs/linux/IMPLEMENTATION.md
// "Catch-up registries"): one or two conditions, both needed. A condition is
//   - never or always;
//   - a feature define (NANO_FEATURE_*, set by nano/cmake/features.d when a feature is built);
//   - a marker file, /usr/share/thimsy/features/<name>, installed by the package that implements it;
//   - a device key, ro.thimsy.device.<name>, which thimsy-prop boot derives from a device.json block
//     (docs/linux/IMPLEMENTATION.md B.9 "Device keys"): a flag ("true", "1", "yes" or "on") or a
//     count of at least 2;
//   - a runtime key (sys.thimsy.*), "1" while the system offers the feature, or, for the Wi-Fi rows,
//     anything but "0" (unset: not known yet, so shown);
//   - the family hook offering an action (its "# thimsy-hook-actions:" line);
//   - the global shaders shipped (W26-shaders);
//   - MemTotal above a cutoff (memAbove: the low-memory rule, NanoLowMem.h; THIMSY_MEMINFO
//     points at another meminfo for tests, as THIMSY_PLANE_LIB does for the hook).
// Defines, markers, device keys, the hook and the shaders are read once, when create() makes the
// object: what the image ships does not change while Nano runs. A runtime key is read then and kept
// up to date by a property observer, so has() never reads a key or a file.
#pragma once

#include <stddef.h>

#include <memory>
#include <string>
#include <string_view>

#include "NanoPlatform.h"

namespace nanolinux {
namespace caps {

std::unique_ptr<nanoplat::Capabilities> create();

// Whether the image ships the global shaders' plane hook and built-in bundles (docs/linux/
// global-shaders.md 5.1, 12), which Cap::GlobalShaders and the settings dispatcher's shader keys
// follow (W26-shaders). THIMSY_PLANE_LIB and THIMSY_SHADERS_DIR point elsewhere for tests. Touches
// the filesystem: callers read it once.
bool globalShadersShipped();

// The rules (CU-REG-NANO), for tests and docs.
enum class Source {
    None,          // no condition (a rule's unused second condition): true
    Never,         // Linux has no counterpart
    Always,
    Define,        // a feature define, NANO_FEATURE_<name>
    Marker,        // the marker file <features dir>/<name>
    DeviceFlag,    // ro.thimsy.device.<name> is "true", "1", "yes" or "on"
    DeviceCount,   // ro.thimsy.device.<name> is a number of at least 2
    RuntimeKey,    // the key <name> is "1" (or "true")
    RuntimeKeyNotOff,  // the key <name> is not "0" (or "false"): unset counts as on
    AnyRadio,      // RuntimeKeyNotOff on the Wi-Fi key <name>, or the device has Bluetooth
    HookAction,    // the family hook's "# thimsy-hook-actions:" line lists <name>
    Shaders,       // globalShadersShipped()
    MemAbove,      // /proc/meminfo's MemTotal is above `threshold` kB (NanoLowMem.h)
};
struct Condition {
    Source source;
    const char* name;   // the define, marker, device key part, runtime key or hook action; "" otherwise
    bool defined;       // Source::Define: whether this build defines it
    long threshold = 0; // Source::MemAbove: the cutoff in kB, exclusive
};
struct Rule {
    nanoplat::Cap cap;
    Condition first;
    Condition second;   // Source::None when the rule has one condition
    const char* owner;  // what turns it on: the catch-up package, or why it never does
};
// The rule of `cap`; nullptr for Count or a value outside the enum. Rules are in Cap order.
const Rule* ruleFor(nanoplat::Cap cap);
// How many rules the table has (Cap::Count once every capability has one).
size_t ruleCount();
// Whether the source is one a runtime key answers, followed while Nano runs.
bool followsKey(Source source);
// What such a source answers for its key's value ("" for unset). `bluetooth`: the device has Bluetooth
// (ro.thimsy.device.bluetooth), which only AnyRadio asks. False for every other source.
bool keyAnswer(Source source, std::string_view value, bool bluetooth);
// "marker", "runtime key", ...: a Source's name in the docs' table.
const char* sourceName(Source source);
// Where the marker `name` is looked for: THIMSY_FEATURES_DIR (tests), else
// /usr/share/thimsy/features. "" for a name that is not [a-z0-9_-]+.
std::string markerPath(const std::string& name);
// Whether the family hook lists `action` on its "# thimsy-hook-actions:" line. The family is
// /run/thimsy/family's, else ro.thimsy.family; the hooks are under THIMSY_FAMILY_DIR (tests), else
// /usr/share/thimsy/family. Reads the hook: callers read it once.
bool familyHookOffers(const std::string& action);

}  // namespace caps
}  // namespace nanolinux
