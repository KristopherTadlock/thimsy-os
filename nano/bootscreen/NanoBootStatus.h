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

// What the start system says (linux/docs/update.md, "The start system"): it writes an update between two
// starts, or asks for help when a card cannot start. The pack of its own (nano-bootpack --start) holds
// these. Under the logo are kStartRows rows of text: a step has its name, the bar with its percent and
// from the third row the hint; the others are a text alone, and the name of a file stands in the last row.
struct StartText {
    const char* key;
    const char* english;
    int row;       // the first row it is written in
    int rows;      // it has room in as many
};

constexpr int kStartRows = 4;
constexpr const char kStartHint[] = "hint";

constexpr StartText kStartTexts[] = {
    {"check", "Checking the update", 0, 1},
    {"install", "Installing the update", 0, 1},
    {"verify", "Checking the system", 0, 1},
    {"back", "Putting the old version back", 0, 1},
    {kStartHint, "Do not switch off. If power is lost, it carries on at the next start.", 2, 2},
    {"battery", "Battery low. Connect the charger to go on.", 0, 3},
    {"card", "The card cannot be written. It may be failing. Hold Power to switch off.", 0, 3},
    {"other", "Remove the other card and switch on again.", 0, 3},
    {"file", "Thimsy cannot start. On a computer, copy this file to the card's THIMSY drive, then switch on again. "
             "Your games and saves are still there.", 0, 3},
};

// The characters of a file's name and of the percent, one strip each, drawn in the bar's row: keys "c.",
// "c0", "ca" and so on, in "en".
constexpr const char kStartChars[] = "0123456789%abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_+";
constexpr int kStartCharsRow = 1;

// From one row's baseline to the next, for a w x h screen: 1.4 times the text's size (NanoBootArt.cpp).
inline int startRowHeight(int w, int h) { return (int)((w < h ? w : h) * 0.036f * 1.4f + 0.5f); }

}  // namespace nanoboot
