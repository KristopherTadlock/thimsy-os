// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What the start system does (linux/docs/update.md, "The start system"): the card's system is not
// running, so it can be written. The record says where the update is; this reads it, does the one thing
// that is next, writes what the start after it does, and says how to go on. Every step can be cut by a
// power loss: the next start comes here again and does it once more.
//
//   ready               write the new system, then three starts on trial. A file that was changed: the update
//                       is dropped, and the card was not touched
//   writing             the same again; what is no longer there or changed: put the old system back
//   trial (used up)     put the old system back
//   restoring           put the old system back
//   nothing usable      a whole update file of the old or the new version on the games drive; without one,
//                       a text that names it. The card is as it was, and the next start looks again
//
// Pure apart from its Options, so the tests run it on image files (start_main.cpp is the program).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "Disk.h"
#include "Record.h"

namespace thimsy {
namespace update {

// What the screen says (nano/bootscreen/NanoBootStatus.h has the words).
enum class Say { Checking, Installing, Verifying, PuttingBack, LowBattery, CardBad, OtherCard, NeedFile };

struct StartOptions {
    std::string disk;      // the card: its whole-disk node
    std::string games;     // the games drive's folder, mounted read-only; "" when it could not be mounted
    std::string device;    // the device's id and the layout's name (the start system's own)
    std::string layout;
    std::function<void(Say what, int percent)> say;
    // Called before the first write: comes back when there is enough power.
    std::function<void()> waitForPower;
    std::function<void(const std::string& line)> log;
};

struct StartEnd {
    enum What { Restart, CardBad, NeedFile } what = Restart;
    std::string file;     // NeedFile: the name of the file that helps
};

StartEnd startSystem(const StartOptions& o);

// The disks among paths whose record is this start's: an update that is not idle with this nonce.
std::vector<std::string> cardsOf(const std::vector<std::string>& paths, uint32_t nonce, std::string* language);

}  // namespace update
}  // namespace thimsy
