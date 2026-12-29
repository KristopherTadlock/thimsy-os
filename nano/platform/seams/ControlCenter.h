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


// The Control Center's platform calls (DUAL-PANEL-b2, CU-DUAL-PANEL-6): what the bottom panel's
// dashboard (NanoControlCenter.cpp) asked Android for directly, behind one seam, so its drawing, its
// gestures and its tiles stay shared code.
//
// - The media volume: the firmware's `cmd media_session volume --stream 3` (get and set). Linux: the
//   session's level, as Nano's volume bar reads it (persist.gammaos.nano.volume out of
//   persist.gammaos.nano.volmax, which the session writes as PhoneWindowManager does), set through
//   the session's volume request (linux/docs/session.md).
// - The volume of each panel (nano-144's Multi-Volume map, Settings.Global
//   gammaos_audio_display_volume_map: display 0 the bottom panel, display 2 the top): the firmware's,
//   when persist.gammaos.audio.multivolume is on and Dual-Stack is not. Linux has no volume per
//   panel (its Multi-Volume keeps a level per output: the speaker, the headphones, Bluetooth), so
//   the Control Center shows the one slider.
// - The panels' backlights: the sysfs names under /sys/class/backlight. The firmware's are
//   persist.gammaos.nano.cc.bl_bottom and bl_top (backlight and backlight1 on the RG DS). Linux's
//   come from device.json's panels.backlight, by video port (thimsy-prop writes
//   ro.thimsy.device.panels.backlight.<port>): the main panel's (panels.main) is the top one, the
//   other's the bottom; "" when the device names none.
// - The panels' touch screens: the evdev names the bottom panel's dashboard reads touches from, and
//   the top one's taps that hand the controller back (DUAL-PANEL-b3, CU-DUAL-PANEL-7). The firmware's
//   are persist.gammaos.nano.cc.touchdev and cc.topdev (gt9xx-0 and gt9xx-1 on the RG DS). Linux's
//   come from device.json's panels.touch, by video port (ro.thimsy.device.panels.touch.<port>), the
//   main panel's the top one as for the backlights; "" when the device names none.
// - A screenshot of the panel the app or game is on: the firmware's `screencap` of the content
//   display into /sdcard/Pictures/Screenshots. Linux's is the plane hook's picture of the game's
//   panel, written into Pictures/Screenshots on the card, or of the internal storage with none, by
//   platform/linux/Screenshot.cpp (CU-SHOT-1, CU-CARD-FILES-17).
//
// readVolume, readPanelVolumes, setVolume, setPanelVolumes and screenshot may fork a shell and wait
// on a binder call on the firmware: a worker thread, or debounced (the Control Center sends a
// slider's value at most every 90 ms and once on release). backlightName, touchName and
// canScreenshot read a key at most and are for any thread.
#pragma once

#include <string>

namespace nanoseam {
namespace controlcenter {

// The media volume: the level and the range it moves in (min may be above 0 on a vendor route).
struct Volume {
    int cur = 0;
    int min = 0;
    int max = 0;
};

// The media volume; false when it could not be read (the caller keeps what it had).
bool readVolume(Volume* out);

// Sets the media volume to `level`, in the range readVolume gave.
void setVolume(int level);

// The volume of each built-in panel, in readVolume's range: true and the two levels when the
// platform keeps one per panel and it is on now; false otherwise (the one volume applies). A panel
// the platform has no level for keeps `master`.
bool readPanelVolumes(int master, int max, int* bottom, int* top);

// Sets the volume of each panel (only after readPanelVolumes said true).
void setPanelVolumes(int bottom, int top);

// The sysfs name (under /sys/class/backlight) of the bottom or top panel's backlight; "" when the
// platform does not know it.
std::string backlightName(bool bottom);

// The evdev name (EVIOCGNAME) of the bottom or top panel's touch screen; "" when the platform does
// not know it.
std::string touchName(bool bottom);

// Whether screenshot() can take one here.
bool canScreenshot();

// Saves a picture of the panel the app or game is on.
void screenshot();

}  // namespace controlcenter
}  // namespace nanoseam
