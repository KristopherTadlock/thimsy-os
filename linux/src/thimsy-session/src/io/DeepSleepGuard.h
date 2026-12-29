// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The way back from a deep sleep that does not wake (CU-ARCD-SLEEP-12), on every image. In a suspend to
// RAM ("deep") the firmware has the device: when it does not come back, no watchdog runs, and a person
// holds Power until it is off. Without a note the next start would sleep in deep again, and hang again.
//
// So a note goes to the card before each deep suspend and is taken away once the whole wake has run. A
// start that finds one knows that the last deep sleep did not end: the device sleeps in s2idle from then
// on, until another image is installed, the settings are erased, or the note is removed by hand
// (kDeepSleepNote, then a restart). When the note cannot be written (a full or dead card, a /storage
// that is a tmpfs), nothing could tell the next start, and the sleep is s2idle.
//
// A battery that ran out during a sleep that was fine leaves the same note. When the battery was low
// before the sleep or is low at the start, or the hardware clock went back or on by more than a day, the
// first such note is only a doubt: deep is tried again, and a second one in a row counts whatever the
// battery says. A deep sleep that wakes clears the doubt. Only a device that has woken from deep with this
// image gets the doubt (kDeepSleepProof, written once, at the first such wake): one that never wakes hangs
// until its battery is empty, and would go dark a second time.
//
// The note is one line in root's own folder, written by a child the session waits for only so long. One
// small write and one removal for each deep sleep, none for an s2idle.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <string>

#include "io/Sysfs.h"

namespace thimsy {
namespace session {

constexpr const char* kDeepSleepNote = "/storage/.config/thimsy/root/deep-sleep";
constexpr const char* kDeepSleepProof = "/storage/.config/thimsy/root/deep-sleep-woke";   // the image's name
constexpr int kNoteWaitMs = 3000;

struct DeepNote {
    enum class Kind {
        None,      // no note: nothing against deep
        Asleep,    // written before a deep suspend, and not taken away since
        Doubt,     // the last deep sleep may have ended with an empty battery
        Off,       // a deep sleep did not wake: s2idle
        Damaged,   // a note nobody can read
    };
    Kind kind = Kind::None;
    std::string image;      // the image that wrote it
    // Asleep only.
    std::string boot;       // the kernel's boot id
    int percent = -1;       // the battery, -1 when unknown
    int64_t rtc = -1;       // the hardware clock in seconds, -1 without one
    bool doubted = false;   // a doubt was open when the sleep began
};

// The note's line, "" for None; and back (text as read, "" when there is no file).
std::string deepNoteText(const DeepNote& note);
DeepNote parseDeepNote(const std::string& text);

// What a start makes of the note it finds. now: this start's image, boot id, battery and clock. proven:
// this image has woken the device from deep before.
DeepNote judgeDeepNote(const DeepNote& found, const DeepNote& now, bool proven);

class DeepSleepGuard {
 public:
    // Reads the note and settles it. The line for the log, "" when there is nothing to say.
    // waitMs: the longest a sleep waits for the card (tests, on a busy PC's disk, wait longer).
    std::string start(const Sysfs& sysfs, const std::string& image, int waitMs = kNoteWaitMs);

    bool allowed() const { return kept_ && rest_.kind != DeepNote::Kind::Off; }
    // This start is the one that turned deep off: the player is told (modules/SleepNotice.h).
    bool turnedOff() const { return turnedOff_; }

    // Before a deep suspend: true once the note is on the card. False with the reason: do not go deep.
    bool arm(std::string* why);
    // The wake's last step has run. slept: the device was in deep; false when the suspend was given up or
    // ended in s2idle, which says nothing against a doubt. Not waited for.
    void woke(bool slept = true);
    // The session's loop collected a child that nobody else knows: its number may be another's soon.
    void reaped(pid_t pid) {
        if (pid == child_) child_ = 0;
    }

 private:
    DeepNote here() const;   // this image and boot, the battery and the clock as they read now
    // The child that writes it, or removes the file for None. proof: and writes kDeepSleepProof.
    pid_t store(const DeepNote& note, bool proof = false);

    Sysfs sysfs_;
    std::string image_;
    int waitMs_ = kNoteWaitMs;
    bool kept_ = false;    // /storage outlives a restart
    bool turnedOff_ = false;
    bool proven_ = false;  // this image has woken from deep
    bool open_ = false;    // the card may have an Asleep note
    bool armed_ = false;   // and it was written for sure
    DeepNote rest_;        // what the card says while no deep sleep is under way
    pid_t child_ = 0;      // may still be writing
};

}  // namespace session
}  // namespace thimsy
