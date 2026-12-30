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

// The PackIns seam's Linux work (platform/seams/PackIns.h), on folders given to it, so its tests run on
// scratch folders with a power cut at every step.
//
// THE GAMES (bringGames). The image's pack-in games are in `source`: ROMs/ and ES-DE/ as they go on the
// drive, and nano-index.json with a row per game. A game is a row's file under ROMs/, everything beside it
// that has its name (<file>.license.txt, a folder of its data) or its whole folder when it is in one, and its
// pictures under ES-DE/downloaded_media.
//
// The record, ES-DE/nano/pack-ins.txt on the drive, has a line per game the drive has met: "<state> <file
// under ROMs/>". It is beside the library and not on /storage because the two part: the settings partition can
// be new while the drive is kept (the owner's ARC-D, 2026-12-29), and a drive can go into another device.
//   new   being copied: files are missing, and are not the player's deletions
//   list  its files are there; pictures may be missing, and its row is owed to the lists
//   art   its row is in the lists; pictures are still missing, for want of room or after an error, or this
//         system had none of the game to say which. Each start tries them again, and with one that came it is "list" once more, so the lists learn of it
//   ok    done. Whatever happens to its files after that is the player's: it never comes back
// A game without a line:
//   its file is on the drive      -> list: only pictures the drive lacks are copied
//   something of it is            -> ok: the player deleted it (Nano's Delete Game leaves its license file)
//   nothing of it is              -> new, when there is room; else no line, and a later start tries again
// A "list" or "art" game whose file is gone was deleted by the player: ok.
// A game whose file is not in `source` (a system whose programs are on the games drive has nano-index.json
// alone) is not copied and gets no "new"; one that is on the drive has its row given once and stays "art", so a
// system that has the files brings what is missing (CU-PACKINS-KEPT-4).
// A game deleted on a computer with every trace of it, before there was a record, so comes back once.
//
// Nothing on the drive is ever written over. Each file is written under a temporary name, synced and renamed,
// the game's own file last, so a scan never lists half a game and a power cut leaves files that are whole.
//
// SCUMMVM (listSky). ScummVM starts only games in its own list, scummvm.ini, which is on /storage with its
// other settings, while Beneath a Steel Sky's files are on the drive. Its section [sky] is added when the files
// are there, with everything else in the ini kept (NanoProvisionFile.h). `marker`, on /storage as the ini is,
// holds the path that was written: a player who removes the game in ScummVM does not get it back, while a new
// settings partition, which has neither file, does. When the games are on another drive later and the path
// written leads nowhere, it follows.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "platform/seams/PackIns.h"

namespace nanolinux {
namespace packins {

struct Options {
    std::string source = "/usr/share/thimsy/pack-ins";
    std::string drive;       // the games drive, /storage/<its serial>; its library is <drive>/ROMs and <drive>/ES-DE
    std::string scummvmIni;  // "": no ScummVM here
    std::string marker;      // listSky's
    std::string lockPath;    // the provisioning lock (nanora::kRaConfigLock)
    // Where Nano lists a ScummVM game (nanoscummvm::mirrorDir), "" when it lists the files under ROMs/.
    std::string scummvmList;
    uint64_t reserve = (uint64_t)256 << 20;   // left free on the drive
    std::function<bool()> stop;               // asked between two pieces
    std::function<uint64_t(const std::string& path)> room;                // free bytes there; default statvfs
    std::function<void(const char* step, const std::string& path)> before;   // the tests' power cut
};

// The seam's bring(). The games go only into the library on the drive itself (`storeDir` its ES-DE folder):
// an ES-DE folder on another card is that card's own. ScummVM's list needs the drive alone. scummvmRuns: it
// writes its settings when it ends, so its list is left alone then, until a later start.
nanoseam::packins::Work bring(const Options& o, const std::string& storeDir, const std::function<bool()>& scummvmRuns);

// Copies what the drive never had and gives the rows owed to the lists.
nanoseam::packins::Work bringGames(const Options& o);
// Every "list" of the record is "ok", or "art" while the drive lacks one of its pictures.
void rowsListed(const Options& o);

// Beneath a Steel Sky's folder on the drive.
std::string skyFolder(const Options& o);
// Adds it to ScummVM's list, or makes its path follow the drive. True when the list was written. The caller
// sees to it that ScummVM does not run: it writes its settings when it ends.
bool listSky(const Options& o);

}  // namespace packins
}  // namespace nanolinux
