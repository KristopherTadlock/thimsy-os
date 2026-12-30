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

// PackIns: what is still to do for the image's pack-in games once the home is up (CU-PACKINS-KEPT-1,
// CU-SCUMMVM-SKY-1).
//
// Each platform:
//   Android (platform/firmware/PackIns.cpp): nothing. setup.sh unpacks the ROM pack at the first start, and
//     the image holds ScummVM's list with Beneath a Steel Sky in it (mods/46-scummvm-game.sh).
//   Linux (platform/linux/PackIns.cpp): the first start copies the pack-in games to a games drive it has just
//     made (D60firstboot) and leaves a library it finds as it is. So here, for a kept library: each game this
//     image brings and the drive never had is copied once, with its art. Then Beneath a Steel Sky goes into
//     ScummVM's own list, once.
//   The host (platform/host/PackIns.cpp): nothing, but for a scenario that asks for a game.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace nanoseam {
namespace packins {

// A game to put in the lists: its details, for whatever the lists do not have yet.
struct Row {
    std::string rom;   // the file Nano lists it by
    std::string title, synopsis, genre, players, releaseDate, developer, publisher;
    std::string box, fan;   // its cover and screenshot, "" when the drive has none
};

struct Work {
    bool rescan = false;     // a system has a game it had not when the library was scanned
    std::vector<Row> rows;   // owed to the lists, until rowsListed()
};

// Whether bring() can ever have something to do: a constant, asked once.
bool any();

// Does it, for the ES-DE folder `storeDir`. Blocks for as long as copying takes (a hundred megabytes at
// most), so it runs on a thread of its own, at low priority. `stop` is asked between two pieces of a file:
// what is left is done by a later call, by the record kept beside the library.
Work bring(const std::string& storeDir, const std::function<bool()>& stop);

// The rows bring() gave are in the lists and on the disk: they are not given again. Writes a file.
void rowsListed(const std::string& storeDir);

}  // namespace packins
}  // namespace nanoseam
