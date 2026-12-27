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
// The boot screen's status lines on Linux: the key the init scripts, thimsy-splash and Nano pass on
// (/run/thimsy/boot/status, NanoPlatform.h Display::bootStatus) and the English text it stands for,
// which is also the key of its translation (ps3xmb/i18n). nano-bootpack draws them into the pack
// (NanoBootPack.h); Android's boot screen writes its own (NanoBootScreen.cpp bootScreenStatus), and
// the texts both show are the same words.
#pragma once

namespace nanoboot {

struct StatusText {
    const char* key;
    const char* english;
    bool translated;   // false: shown before the language is known, so only in English
};

constexpr const char kStatusStarting[] = "starting";
constexpr const char kStatusServices[] = "services";
constexpr const char kStatusMenu[] = "menu";
constexpr const char kStatusTheme[] = "theme";
constexpr const char kStatusFailed[] = "failed";

constexpr StatusText kStatusTexts[] = {
    {kStatusStarting, "Starting up", true},
    // S00base's two, before the settings on the data partition may be read (nano_owner).
    {"storage-check", "Checking the storage", false},
    {"reset", "Restoring default settings", false},
    // A start that tries a new system (thimsy.slot=next).
    {"update", "Finishing the update", true},
    {kStatusServices, "Starting system services", true},
    {kStatusMenu, "Getting the menu ready", true},
    {kStatusTheme, "Loading your theme", true},
    // thimsy-splash's: a minute after the services with no menu.
    {kStatusFailed, "Thimsy could not start. Hold Power to switch off.", true},
};

}  // namespace nanoboot
