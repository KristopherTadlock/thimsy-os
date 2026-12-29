// CardFiles: an emulator's saves, save states and BIOS files on the memory card (CU-CARD-FILES).
//
// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: MIT
//
// The owner's rule (2026-12-28): a card moves between Linux and Android with its saves. So what an
// emulator keeps goes in the card's emulator_config/<folder>, in the layout Android's build of it reads,
// and /storage has links to it. The emulator's definition says which folders (NanoEmuDefs.h SharedFiles).
//
// settle() runs before each start of an emulator whose files nobody has open. When all is in place it
// reads one small file and looks at each link. Else it moves what /storage still has, once, so that a
// save is never lost, and a power cut at any point leaves one whole copy:
//   1. the files are copied to the card under temporary names, flushed, read back and compared;
//   2. it is renamed to its own name. Where the card has another save of that name, both stay: the newer
//      one is used, the older goes to emulator_config/<folder>/older-saves/<date>/. With no clock to tell
//      by, the card's is used;
//   3. the card is flushed, the folder on /storage makes way for the link, and only then each old file
//      that was found on the card, unchanged since, is deleted.
// A failure before step 3 leaves /storage as it was, and the emulator goes on with it. What a power cut in step
// 3 leaves undeleted is looked for on the card at the next start; what is not there (another card is in, or the
// save was deleted on a PC) goes to older-saves, never in use: it may be half a save by then.
//
// With no card, a full one, or one that cannot be written to, the emulator gets real folders on /storage
// and the user is told, once until it works again. What it saves there is moved at the next start with a
// card.
//
// Nothing here follows a link: the games' user can write in these folders, and a link planted there must
// not make Nano copy or delete a file of its own. Links are made on /storage only; exFAT has none.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "NanoPlatform.h"

namespace nanolinux {
namespace cardfiles {

// The variable a launch has while its emulator's files are on the card: <card>/emulator_config/<folder>.
// Not set while they are on /storage. Read by programs that take a folder and need no link
// (YabaSanshiro 2) and by Joey64's start script.
extern const char kFolderVar[];

extern const char kStagingName[];   // the temporary folder in the card's folder
extern const char kOlderName[];     // where the older of two saves goes
extern const char kAsideSuffix[];   // a /storage folder that made way for its link, still whole
extern const char kGoneSuffix[];    // the same folder while its files are deleted: all of them are on the card

struct Item {
    std::string local;     // the folder on /storage, absolute
    std::string card;      // its folder in the card's folder, "" for that folder itself
    std::string pattern;   // only files with such a name (one '*'); "" for all
    bool link = true;      // local becomes a link; else its files are only moved
    bool whole = false;    // a folder at the top is one save
};

struct Emulator {
    std::string id;       // its definition's
    std::string name;     // shown in a notice
    std::string folder;   // in emulator_config
    std::vector<Item> items;
};

struct Options {
    std::function<nanoplat::Volumes::EmulatorCard()> card;
    // Which card each emulator's files are on, and what the user was told.
    std::string recordFile = "/storage/.config/thimsy/card_files.json";
    // Where the cards are mounted, and all of Nano's own (a link to another card is known by it).
    std::string storageDir = "/storage";
    std::function<long long()> now;        // seconds since 1970; empty: the clock
    // Tells the user: one of NanoPrompt.h's files_ notices, with the emulator's name.
    std::function<void(const std::string& key, const std::string& arg)> notice;
    // How long to wait for a card that is still being checked, when the files are on one and it is not in yet.
    int cardWaitMs = 10000;
    int fatNames = -1;                     // whether the card refuses some characters in names; -1: by its file system
    std::function<void(int ms)> sleep;     // empty: nanosleep
    bool flush = true;                     // tests alone: false, with thousands of moves on a disk that is busy
    // Tests: called before every change on a disk. Not 0: that change fails with this errno. It may throw: a
    // power cut there.
    std::function<int(const std::string& what)> before;
};

// Moves and links what needs it. The card's folder for the emulator, "" while its files are on /storage.
std::string settle(const Emulator& emulator, const Options& options);

// The same answer with nothing changed, for a start while another copy of the emulator is still open.
std::string current(const Emulator& emulator, const Options& options);

// Whether the save on /storage is the one to use: both times can be believed, and it is over 2 s newer
// (FAT keeps even seconds).
bool localIsNewer(long long localTime, long long cardTime, long long now);

// `name` as exFAT takes it: the characters it refuses become '_', and so do bytes that are no UTF-8 and dots at the
// end, which the kernel would leave out.
std::string cardName(const std::string& name);

}  // namespace cardfiles
}  // namespace nanolinux
