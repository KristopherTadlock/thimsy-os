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

// M64Plus FZ's game library written by Nano (romseed53-3, option (b); owner 2026-12-16: "it takes too
// long. The mupen64 fz should be preseeded without relying on the emulator to scan and download box
// art"). The app has no games-folder setting: its library is files/romInfoCache.cfg, one [MD5] section
// per game, filled by its own scan (CacheRomInfoService). Nano writes those sections itself, as that
// scan would, from the N64 folders the seeding gives M64Plus FZ, so the app opens with every game listed,
// named and with its box art: no scan by the app and no download.
//
// Read in mupen64plus-ae's source (master 33bf7021, 3.0.249, the newest public source of the 3.0.335
// the Cube ships): CacheRomInfoService.cacheFile, RomHeader, FileUtil.computeMd5, ConfigFile,
// GalleryRefreshTask.createGalleryItem, GalleryActivity, GamePrefs.getGameDataPath.
//  - Section name: the MD5 of the ROM as big-endian (.z64) bytes: a .v64 (first byte 0x37) is
//    byte-swapped and an .n64 (0x40) word-swapped first, upper-case hex. A zipped ROM: the MD5 of the
//    entry's bytes, the same way.
//  - goodName (shown by the gallery while "show full names" is on, the default), baseName (shown when
//    it is off), romPathUri (the ROM's document URI under the folder the app holds a grant for; a zipped
//    ROM: the entry's file name, with zipPathUri the zip's document URI), artPath (the gallery takes only
//    its file name, in files/CoverArt), crc ("%08X %08X" of the header's two CRC words), headerName (the
//    header's 20-byte name as Java reads it: the game's data folder is "<headerName> <country> <md5>"),
//    countryCode (Byte.toString of the header's country byte when it is a known code, else -1; but see
//    listCountry: 0 for the files Nano starts itself).
//  - The app only adds a game that is not there and keeps lastPlayed; its "Remove from library" deletes a
//    section; a scan of its own drops sections whose file is not under one of its grants. So a folder
//    Nano lists is granted to the app first (NanoUriGrant.APPS), as if picked in its folder picker.
//
// Nano's rules: computed on the seeding worker at the home (stops the moment a game or app is in front:
// tried again at the next trigger), each file read once (cached by path, size and time), written only
// while the app is not running, atomically, owned and labelled as the app's. Sections the app or the user
// made or changed are never touched; Nano removes only sections it wrote, for files that are gone (not merely
// unreadable, nor on a drive that shows nothing now), and never adds back a section the app removed (see merge
// for several gone at once). A cover is removed only while it is Nano's copy and no section names it.
#pragma once

#include <stdint.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoRomSeed.h"

namespace android {
namespace nanom64 {

inline constexpr const char* kPkg = "org.mupen64plusae.v3.fzurita";
inline constexpr const char* kCfgFile = "/data/data/org.mupen64plusae.v3.fzurita/files/romInfoCache.cfg";
inline constexpr const char* kArtDir = "/data/data/org.mupen64plusae.v3.fzurita/files/CoverArt";
// The folder as the app names it in artPath (context.getFilesDir()).
inline constexpr const char* kAppArtDir = "/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt";
inline constexpr size_t kHeaderSize = 0xe8;       // the bytes RomHeader reads
inline constexpr size_t kMd5Chunk = 1u << 20;     // computeMd5's read size
inline constexpr size_t kMaxArtBytes = 8u << 20;  // a cover bigger than this is not copied (the app's cap is 20 MB)
inline constexpr size_t kMaxCfgBytes = 16u << 20;
inline constexpr int kMaxDepth = 10;              // folders below a ROM folder (FileUtil.listAllFilesLegacy's limit)

// ---- the ROM header, as RomHeader.java reads it ----

struct Header {
    bool valid = false;   // a cartridge: 80 37 12 40 once in big-endian order
    bool ndd = false;     // a 64DD disk
    std::string crc;      // "XXXXXXXX XXXXXXXX"
    int country = -1;     // the CountryCode's value as Byte.toString writes it; -1 = unknown
    std::string name;     // the 20-byte name, as new String(bytes).trim() makes it (UTF-8); "" for a disk
};
// buf: the first bytes of the file (kHeaderSize, or fewer: a short file is no ROM).
Header parseHeader(const uint8_t* buf, size_t n);
// new String(bytes).trim() on Android: UTF-8, each ill-formed sequence one U+FFFD, then the characters
// up to U+0020 cut at both ends. Returned as UTF-8.
std::string javaString(const uint8_t* b, size_t n);

// ---- the MD5 the app computes (FileUtil.computeMd5) ----

class RomMd5 {
public:
    RomMd5();
    void update(const uint8_t* data, size_t n);
    std::string finish();   // upper-case hex
    // The MD5 of these bytes alone (no ROM byte order), lower-case hex: for tests.
    static std::string plain(const std::string& bytes);

private:
    void chunk(size_t count);
    std::vector<uint8_t> mBuf;   // reused as Java reuses its 1 MiB array
    size_t mFill = 0;
    int mFirst = -1;
    uint32_t mState[4];
    uint64_t mLen = 0;
    uint8_t mBlock[64];
    size_t mBlockFill = 0;
    void md5Update(const uint8_t* d, size_t n);
    void md5Block(const uint8_t* b);
};

// ---- one file: a ROM, a zip of ROMs, or neither ----

struct Item {
    std::string entry;   // a zip's entry file name; "" for a ROM file
    std::string md5;
    Header header;
};
struct Scan {
    // 'R' a ROM file, 'Z' a zip (its ROMs in items), 'z' a zip Nano could read only the first ROMs of (in items),
    // 'N' neither, 'U' a zip Nano cannot read.
    char kind = 'N';
    std::vector<Item> items;
};
// Reads path (not through a link): false when stopped (stop() said so) or the file cannot be read.
// A zip: its entries in its directory's order, ten in a row that are no ROM end the look (as the app's
// cacheZipFast); stored and deflated entries (a 7z, a zip64, other methods or encryption: 'U'; so are a zip
// whose first ROM is damaged and a file past 128 MB, which is no game; 'z' when a ROM before it was good). A read
// the drive does not answer: false.
bool scanFile(const std::string& path, const std::function<bool()>& stop, Scan* out);

// Nano's cache of scanFile results, keyed by path, size and modification time (ns).
struct CacheEntry {
    long long size = 0, mtime = 0;
    Scan scan;
};
using Cache = std::map<std::string, CacheEntry>;
Cache parseCache(const std::string& text);
std::string cacheText(const Cache& cache);

// ---- romInfoCache.cfg, as ConfigFile.java reads it ----

struct Section {
    std::string name;                // "" for the lines before the first section
    std::vector<std::string> lines;  // as in the file (no line end); a named section's first is its [name]
};
// False (why says where) when the app's reader would stop before the end: it then loses the rest.
bool parseCfg(const std::string& text, std::vector<Section>* out, std::string* why);
// The value of key as ConfigSection.get gives it (the last line of it, trimmed); "" when none.
std::string cfgValue(const Section& s, const std::string& key);
std::string cfgText(const std::vector<Section>& sections);

// ---- one save folder however the game is started (review53 m64seed53 finding 1) ----
//
// The app names a game's save folder "<headerName> <country> <MD5>" (GamePrefs.getGameDataPath). Nano
// starts a plain cartridge file straight in GameActivity (NanoMenuXmb mupenDirectIntent: the fast start
// that skips the app's gallery). That start cannot carry the region: GameActivity reads ROM_COUNTRY_CODE
// with getByte, and neither `am` nor Nano's intent file can pass a byte, so the app reads 0, "(Demo)".
// The owner's saves from Nano's starts are in "(Demo)" folders already. The app's list starts a game with
// its section's countryCode and headerName (or goodName when there is none). So, for the same folder both
// ways: Nano's sections give countryCode 0 to the files Nano starts directly, and Nano's direct start
// takes the header name the list would. A ROM with no name in its header gets the goodName it was first listed
// under as its section's headerName, so that a new title does not move the folder. Zips and 64DD disks start through the app's list (stock intent):
// they keep the header's region.
//
// The countryCode Nano writes for it: "0" for a ROM file Nano starts directly, else the header's.
std::string listCountry(const Item& it);
// The header name Nano's direct start passes: the list's (its section's headerName, else its goodName,
// as GalleryRefreshTask.createGalleryItem) when the library lists md5, else header (javaString of the ROM's).
std::string launchHeaderName(const std::string& cfgText, const std::string& md5, const std::string& header);
// The save folder's name the app makes from these (getGameDataPath with removeInvalidCharacters and
// CountryCode.toString of country as a byte): for tests and logs.
std::string gameDataName(const std::string& headerName, int country, const std::string& md5);

// ---- what Nano writes ----

// A game's document URI under the folder granted to the app (tree), rel below it: as
// DocumentsContract.buildDocumentUriUsingTree writes it.
std::string documentUri(const nanoromseed::Folder& tree, const std::string& rel);
// The file a document URI names (volume and path below it); false for anything else.
bool documentOf(const std::string& uri, nanoromseed::Folder* file);
// URLDecoder.decode (the app's way to compare two URIs).
std::string urlDecode(const std::string& s);
// The key a game is known by on both sides (Nano's names and art, the folders walked): sameFolderKey of
// the file. "" for a path folderOf does not take.
std::string gameKey(const std::string& path);
std::string gameKey(const nanoromseed::Folder& file);
// goodName and baseName: the ES-DE name (or Nano's scraped title) when there is one, else the file name
// without its extension and [..] dump tags (goodName) and without any (..) group too (baseName).
void namesFor(const std::string& title, const std::string& fileName, std::string* goodName, std::string* baseName);

struct Want {
    std::string md5, goodName, baseName, romPathUri, zipPathUri, crc, headerName, countryCode;
    std::string artName;   // its file name in CoverArt
};
// The keys Nano writes in a section, in the order the app writes them.
const std::vector<std::string>& ownedKeys();
std::string wantValue(const Want& w, const std::string& key, const std::string& appArtDir);
// What identifies a section as Nano's own: a hash of the values of ownedKeys() as the file has them.
std::string fingerprint(const Section& s);

// Nano's record of the sections it wrote: md5 -> state ('W' written and still as written, 'X' removed by
// the app or the user: never added again, 'P' pending: saved just before Nano writes the library, so a
// write that fails or a stop between the two writes loses nothing: Nano's if there with one of its
// fingerprints, forgotten (not 'X') if not; 'U' the same for a section that was in the file before that
// write: missing, it was removed; 'A' the app's own section of a game Nano would list: missing, it was removed
// too), its fingerprints (','-separated: the new one and, while pending, the one before), the cover's file name
// and, when Nano copied the cover, where from ("<path>|<size>|<mtime>").
struct Owned {
    char state = 'W';
    std::string fp, artName, artSig;
    bool again = false;   // 'W' only (the record's 'R'): added again once after a loss of some of the games
};
using Record = std::map<std::string, Owned>;
Record parseRecord(const std::string& text);
std::string recordText(const Record& record);

struct MergeOut {
    std::string text;
    Record record;
    int added = 0, updated = 0, removed = 0;
    std::vector<std::string> artGone;   // covers Nano copied, of sections it removed or renamed
    bool reset = false;   // several of Nano's sections vanished at once: added again (see merge)
};
// The library with wants merged in. text: the file (parseCfg took it), "" with fresh = no file yet (the
// record is then forgotten: the app's data was cleared). gone(section): whether a section Nano wrote and
// no want names is for a file that is gone. A want whose MD5 or file (romPathUri and zipPathUri, URL-decoded)
// a section of the app's has, is left to the app's. One of Nano's sections, or of the app's for a game wanted,
// missing from the file: the app's "Remove from library" ('X', never added again). Two or more at once: not the
// user (a stale save by the app, its "clear gallery", its own scan without the grant, a cut-short save): added
// again; but those of them that were added again before, while other games are still there, stay removed.
MergeOut merge(const std::string& text, bool fresh, const std::vector<Want>& wants, const Record& record,
               const std::function<bool(const Section&)>& gone, const std::string& appArtDir);

// ---- the run ----

struct Game {
    std::string title;              // ES-DE's name, the user's or Nano's scraped one; "" = from the file name
    std::vector<std::string> art;   // cover candidates, best first (files that may not be there)
};

struct LibEnv {
    std::function<std::string(const nanoromseed::Folder&)> pathOf;   // where Nano reads a folder or file
    std::function<bool(const std::string& volume)> mounted;
    std::function<bool()> stop;                      // a game or app is in front: stop, tried again later
    std::function<bool(const std::string& pkg)> running;
    // false: not there or not readable (syncLibrary tells them apart with lstat: an existing file it
    // cannot read is never taken as no library).
    std::function<bool(const std::string& path, std::string* out)> readApp;
    // The app's file replaced (or made) as the app's own, only while stillAsRead(path, original).
    std::function<bool(const std::string& path, const std::string& original, const std::string& text)> writeApp;
    std::function<bool(const std::string& path, const std::string& bytes)> writeArt;
    std::function<void(const std::string& path)> removeArt;
    std::function<bool(const std::string& pkg, const std::string& path, const std::string& text)> backup;
    std::function<std::string()> readCache;
    std::function<void(const std::string&)> writeCache;
    std::function<std::string()> readRecord;
    std::function<void(const std::string&)> writeRecord;
    // How a file is read (scanFile when unset; tests put a failing one in).
    std::function<bool(const std::string& path, const std::function<bool()>& stop, Scan* out)> scan;
    std::string cfgFile = kCfgFile;
    std::string artDir = kArtDir;
    std::string appArtDir = kAppArtDir;
};
inline constexpr const char* kStopped = "a game or app is in front";
// Whether the app's file at path still holds original: "" = absent or empty. An existing file read cannot
// read is never "absent" (review53: a failed read must not let Nano write over the owner's library).
bool stillAsRead(const std::string& path, const std::string& original,
                 const std::function<bool(const std::string& path, std::string* out)>& read);
// Walks folders (the seeding's folders for M64Plus FZ, granted already), reads what is new or changed, and
// merges the library. games: by gameKey.
nanoromseed::Report syncLibrary(const LibEnv& env, const std::vector<nanoromseed::Folder>& folders,
                                const std::map<std::string, Game>& games);

}  // namespace nanom64
}  // namespace android
