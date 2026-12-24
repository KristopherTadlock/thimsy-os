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

// SystemLocale: the platform's own list of languages after a pick of System Language
// (nanoApplyLocaleToSystem: the settings row and the setup wizard). persist.sys.locale, which Nano has
// stored by then, is what Nano reads; the platform's programs may read something else.
//
//   firmware  Android's apps get Settings.System system_locales at the start, and persist.sys.locale only
//             while that is empty. It is empty on a new device; Android writes it with the first change of the
//             language in its own Settings, or of the font size anywhere (Nano's row too). From then on
//             persist.sys.locale alone does not reach the apps, so the picked language is put first in the
//             list (nanolocale::localeListFor). An empty list stays empty. The apps follow after a restart,
//             as they do with persist.sys.locale.
//   linux     nothing: a game's language comes from persist.sys.locale (platform/linux/Launcher.cpp).
//   host      recorded (platform/host/FakeSys.h).
//
// The render thread; does not block (the firmware's `settings` runs on a worker; the latest pick counts).
#pragma once

#include <string>

namespace nanoseam {
namespace syslocale {

// `locale` is the system's locale now ("de-DE", "en-GB"). A failure is logged and changes nothing else.
void languagePicked(const std::string& locale);

}  // namespace syslocale
}  // namespace nanoseam
