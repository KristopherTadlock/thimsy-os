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

// A microSD card's ES-DE folder (Nano's systems, titles, scrape index, ES-DE's settings and
// gamelists) used whatever happens to the moves to the card (NanoSdMove.cpp). Pure helpers,
// host-tested (test/unit/NanoSdAdopt_test.cpp).
#pragma once

#include <sys/stat.h>
#include <time.h>

#include <string>

namespace android {
namespace njson {
class Value;
}  // namespace njson
namespace sdadopt {

// A file that cannot be read is set aside beside itself, never deleted or written over:
// "<path>.damaged-<YYYYMMDD-HHMMSS>" (local time), "-2", "-3", ... after it when that is taken.
std::string setAsideName(const std::string& path, time_t when);
// Renames path to the first free set-aside name: true, with *to that name (when given).
bool setAside(const std::string& path, time_t when, std::string* to = nullptr);
// Where a safety copy of path holding text goes, never over an earlier one: "<path>.bak" when that is
// free or holds text already, else "<path>.bak-<YYYYMMDD-HHMMSS>" (local time), "-2", "-3", ... after
// it, the first that is free or holds text. "" when all are taken.
std::string keepName(const std::string& path, const std::string& text, time_t when);
// Whether two looks at a path saw the same file (same device, inode, size and time).
bool sameFile(const struct stat& a, const struct stat& b);
// The same, only while path is still the file seen (sameFile): the other Nano process may have set
// it aside and written a new one since.
bool setAsideIfSame(const std::string& path, const struct stat& seen, time_t when, std::string* to = nullptr);

// One of Nano's item files (nano/index.json, names.json, emulators.json): a JSON object whose "items", when
// there, is a list. Anything else is damaged: read as a file without entries, a save would write over it.
bool itemsRoot(const njson::Value& root);
bool itemsReadable(const std::string& text);
// The card's copy with the entries of Nano's copy it lacks (by key; the card's entries win). *gaveWay: an
// entry of Nano's that is not the same as the card's was left out (the caller keeps Nano's copy).
// keyOf: an entry's key where that is not its key field as it stands (the labels' itemKey). Nano's entries
// then go before the card's: the labels' reader takes the last where two entries still are one game.
// A scrape index's "journal" (how much of which scrape it holds) is the later scrape's of the two: a home
// applies a scrape later than the index's again, over the merged entries.
enum class Merge { Merged, CardDamaged, MineBad };
Merge mergeItems(const std::string& cardText, const std::string& mineText, const char* key, std::string* out,
                 bool* gaveWay = nullptr, std::string (*keyOf)(const njson::Value&) = nullptr);
// Whether the first of two journals (a scrape's number, how much of its results is held) is the later one.
bool journalLater(const std::string& run, long long offset, const std::string& thanRun, long long thanOffset);

// A scrape index read from disk that does not parse: whole, it is damaged; ended early twice while
// its folder is still there (a file the card cut short), it is damaged too. Else it is only unread,
// and kept for a later load: the card going out, or a read that failed (readError: EIO from a card
// that is slow or being pulled, its folder still answering).
enum class Index { Ok, Damaged, Unread };
Index indexVerdict(bool whole, bool parsed, bool folderThere, bool readError);

// An item file (names.json) read at a load, a damaged one (indexVerdict) set aside beside itself.
// Nothing is written in its place: the caller's next save starts the new file. So of two Nano processes
// that load the same damaged file one sets it aside and the other finds none, or the new one saved since.
enum class Load {
    Read,      // *root holds it
    None,      // no file, or an empty one: saving is safe
    SetAside,  // damaged, set aside (*note: its name now): saving is safe
    Unread,    // there, and kept as it is (*note: why): nothing may be saved over it
};
Load loadItems(const std::string& path, size_t maxBytes, time_t when, njson::Value* root, std::string* note);

// Keep ES-DE on the microSD card, at the home screen (NanoMenu::esdeSdTick).
struct EsdeCard {
    bool storeMode = false;           // Nano uses an ES-DE folder on a card (persist.gammaos.nano.esde.dir)
    std::string want;                 // persist.gammaos.nano.esde_sd: a card's id, "-" none, "" set up before it
    bool emuSd = false;               // emulator files kept on the card (persist.gammaos.nano.emu_sd)
    std::string cardId;               // the card in (NanoMenu::sdCardRoot), "" none
    bool slotCard = false;            // ... the microSD slot's
    bool cardHasEsde = false;         // <card>/ES-DE is a folder
    bool cardHasNanoSystems = false;  // <card>/ES-DE/nano/systems.json: a folder Nano kept its store in
    bool cardCut = false;             // ... or half of a move from this device that was cut short (nanofilejob::cutShort)
    bool internalHasFiles = false;    // the internal ES-DE folder has files
    bool triedThisMount = false;      // a move to this card was tried since it came in
};
enum class Act {
    None,      // nothing now
    Forget,    // nothing wanted any more: want "-"
    UseAsIs,   // the card's ES-DE folder becomes the store as it is (nothing moved); also a device set
               // up before build 43 with emulator files on this card, whose ES-DE folder is Nano's
    Move,      // Move ES-DE to microSD, the card's copies winning
};
Act esdeDecide(const EsdeCard& s);
// Setup, after its ES-DE move (or none): the card's ES-DE folder as it is when Nano is not using it. Not
// one that is half of an earlier move from this device (cardCut): the whole one is still on internal storage.
Act afterSetupMove(bool storeMode, bool cardHasEsde, bool cardCut);
// The home, after its move (Act::Move) did not start, failed or was cancelled. A cancel is the user
// saying no: nothing changed, never tried again (Forget; Move ES-DE to microSD in the menu still
// does it). Else the card's ES-DE folder as it is while that card is in (UseAsIs), or tried again
// when the card comes back (None; also with cardCut, as in setup).
Act afterHomeMove(bool cancelled, bool cardIn, bool cardHasEsde, bool cardCut);

}  // namespace sdadopt
}  // namespace android
