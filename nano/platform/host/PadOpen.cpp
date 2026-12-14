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

// The host's PadOpen (platform/seams/PadOpen.h; CU-W40-D5-9): Linux's sys.thimsy.padd.open rule,
// platform/linux/PadOpenKey.h, over the host's property store, for the headless scenarios.

#include "platform/seams/PadOpen.h"

#include <android-base/properties.h>

#include "platform/linux/PadOpenKey.h"

namespace nanoseam {
namespace padopen {

bool pending() {
    return nanolinux::padopen::pending([](const char* key) { return android::base::GetProperty(key, ""); });
}

std::optional<std::string> take() {
    return nanolinux::padopen::take(
        [](const char* key) { return android::base::GetProperty(key, ""); },
        [](const char* key, const char* value) { android::base::SetProperty(key, value); },
        nanolinux::padopen::monotonicMs());
}

}  // namespace padopen
}  // namespace nanoseam
