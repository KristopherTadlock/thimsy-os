// The emulator settings that live in an app's private folder (Android preferences, button maps,
// ScummVM's scummvm.ini, Vita3K's config.yml, WatermelonDS's layouts, RetroArch's controller
// profiles), kept in step with a copy on the microSD card (NanoEmuSync.cpp has why and how). No
// Android code: host tested.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace emusync {

// One thing kept in step: rel under the app's private folder (/data/data/<pkg>), or with media under
// its shared one (Android/data/<pkg>/files); a file or a folder (all of it but skip, top level).
struct Item {
    const char* emu;    // its folder under <card>/emulator_config
    const char* pkg;
    bool media;
    const char* rel;
    std::vector<std::string> skip;
    bool many = false;   // many files: not checked just before the emulator starts (that waits for it)
    bool games = false;  // ScummVM's scummvm.ini: a card win keeps the games only the app's copy has (mergeGames)
    bool byId = false;   // WatermelonDS's layouts.json: a card win keeps the entries only the app's has (mergeById)
};
const std::vector<Item>& items();

std::string appPath(const Item& it);                              // where the app keeps it
std::string cardPath(const std::string& card, const Item& it);    // <card>/emulator_config/<emu>/app[/external]/<rel>

// A card path in its two forms. Apps see a card at /storage/<id> (through MediaProvider's FUSE);
// its own mount is /mnt/media_rw/<id>. GAMMAOS (Thimsy): Nano's links to a card's emulator_config
// name the card's own mount when the shipped emulators can write there (vold gives a card's files
// group sdcard_rw, ProcessList gives the emulators that group): a file create through FUSE waits
// seconds while the card writes, on the card's own mount a few ms (sdcard_speed_findings.md).
// The card's id in either form ("" for any other path).
std::string cardVolume(const std::string& path);
// path in its /storage/<id> form (one on the card's own mount moved there); any other path as it is.
std::string storageForm(const std::string& path);
// A card path on the card's own mount when direct, else in its /storage form; any other path as it is.
std::string linkForm(const std::string& path, bool direct);
// What system_server says of a package's card groups (sdcard_rw and external_storage, which open the
// card's own mount): NanoPermGrantBridge publishes its NanoCardGroups decision (owner decision rr1-16:
// only the emulators Thimsy ships, signed like the APK it ships) as kCardGroupsProp + package, "1" or
// "0", at its sweep after boot, on every install or update, and at the app's start.
inline constexpr const char* kCardGroupsProp = "sys.gammaos.card_groups.";
// groups from that property's value: 1 yes, 0 no, -1 not published yet ("" or anything else).
int cardGroupsFrom(const std::string& value);
// The form of a link of a package's to a card folder: the card's own mount only when the card allows
// it (cardDirect: its files are group sdcard_rw, SELinux not enforcing) and the package gets the card
// groups (groups 1). A package without them (an update signed with another key, an app not shipped)
// gets EACCES at /mnt/media_rw and no fallback to FUSE, so its links name /storage/<id>. Not
// published yet (groups -1, before the sweep after boot): a link already there (current) keeps its
// form, a new one names /storage. Any path not on a card as it is.
std::string linkFormFor(const std::string& path, bool cardDirect, int groups, const std::string& current = std::string());

// A file the sync never copies: an editor's or SharedPreferences' leftovers, libraries' own preferences.
bool skipFile(const std::string& name);

// A setting a card copy never brings into an app: one that says what the app unpacked into its own
// private folder, which an app installed again (or cleared) does not have. Dolphin's
// sysDirectoryVersion: Dolphin unpacks its Sys folder (files/Sys: the GameCube fonts, shaders, game
// settings) from its APK only when that setting differs from its revision, and never checks the
// folder (DirectoryInitialization.kt extractSysDirectory). Brought in from the card, it left a fresh
// Dolphin with no Sys folder: no fonts for GameCube games (test 43).
struct LocalKey {
    const char* pkg;
    const char* rel;     // the settings file under the app's folder
    const char* key;     // a SharedPreferences entry's name
    const char* needs;   // the file under the app's folder the setting stands for
};
const std::vector<LocalKey>& localKeys();
bool hasLocalKeys(const std::string& pkg, const std::string& rel);
// text (pkg's rel, SharedPreferences XML) without its local keys' entries (each one's line removed).
std::string dropLocalKeys(const std::string& pkg, const std::string& rel, const std::string& text);
// text (a card copy going into the app) with the app's own entries for its local keys (from appText,
// the app's copy now; none when it has none), each on its own line before </map>: an app that has
// what it unpacked keeps its word for it, so Dolphin does not unpack Sys again after every sync.
std::string keepLocalKeys(const std::string& pkg, const std::string& rel, const std::string& text, const std::string& appText);
// pkg's rel holds a local key whose needs is not there (exists() of that path under the app's
// folder): the app would take what it unpacked as there. Such a setting is dropped before the app
// next starts (dropLocalKeys), so it unpacks it again.
bool staleLocalKey(const std::string& pkg, const std::string& rel, const std::string& text,
                   const std::function<bool(const std::string&)>& exists);

// A file's state on one side: -1 when it is not there, else its modification time and size in one number.
// haveBase: both sides as the last sync left them (none: never synced on this card, when the card's
// copy wins, or with preferApp this device's). A file deleted on the card is deleted in the app
// (DeleteApp) only while the app's copy is as synced; one changed since goes back to the card (ToCard).
enum class Act { None, ToApp, ToCard, DeleteApp, DeleteCard };
// That number, never negative (only a file that is not there is): the sum in 64 bits without its top bit.
// Builds before kept the top bit, which a time from February 2017 to July 2026 sets (a clock that was
// wrong, files copied with their times): such a file counted as not there. baseLoad reads theirs the same.
inline int64_t fileStamp(int64_t sec, int64_t nsec, int64_t size) {
    return (int64_t)((((uint64_t)sec * 1000000000ULL + (uint64_t)nsec) * 31 + (uint64_t)size) & (uint64_t)INT64_MAX);
}
// A settings file no emulator leaves empty (XML, JSON, INI, YAML): an empty copy is one a write or a card
// lost, and never goes into an app.
bool neverEmpty(const std::string& path);
// An Android preferences file (shared_prefs/*.xml) without its end, cut short by a write or a card: Android
// reads it as no settings at all, so it never goes into an app either. rel: below the app's data folder.
bool prefsCutShort(const std::string& rel, const std::string& text);
// A settings file (rel: below the app's data folder) its emulator could not read: empty (neverEmpty), an
// Android preferences file without its end (prefsCutShort) or with a slip from an edit on a PC (a quote, a
// '>' or a '/' missing, a bare '&', a number or a true/false that is none, an element Android does not
// write there), or a .json file that is not one whole object or list (cut short, a ',' missing). Android,
// Joey64, hakuX and WatermelonDS start with the defaults then, and the next save would go over the card's
// copy too. So a card copy like that stays on the card and out of the app (cardRefused).
// Of an .ini, .yml or other file only an empty one can be told.
bool settingsBroken(const std::string& rel, const std::string& text);
Act decide(bool haveBase, int64_t baseApp, int64_t baseCard, int64_t app, int64_t card, bool preferApp = false);

// What the last sync left, per card, emulator and file ("<card>\x1f<emu>\x1f<rel>"): the app side's
// state, the card side's, and the card copy's contents hash (0: not known), which tells a card file
// whose time alone moved (a FAT card's times are local time) from one that was edited. The hash is of the
// text without its local keys (dropLocalKeys); builds before took it with them.
struct State {
    int64_t app = -1, card = -1;
    uint64_t hash = 0;
    bool operator==(const State& o) const { return app == o.app && card == o.card && hash == o.hash; }
    bool operator!=(const State& o) const { return !(*this == o); }
};
using Base = std::map<std::string, State>;
std::string baseKey(const std::string& cardId, const std::string& emu, const std::string& rel);
std::string baseSave(const Base& b);
Base baseLoad(const std::string& text);   // without the lines that are not whole: those files count as never synced
uint64_t hash(const std::string& data);   // never 0

// The card's copy, read: with the contents last synced it is unchanged, whatever its time says.
void cardContents(State* s, int64_t card, const std::string& text);
// The app's copy, read: with the contents last synced it is unchanged, whatever its time says (an emulator
// that saves its settings as they were). Asked before decide when the card's copy was deleted. Where the
// app's copy was never the card's word for word (this card's id in it, a folder setting of the app's own),
// one saved again reads as changed: it is kept, the safe side.
void appContents(State* s, int64_t app, const std::string& text);
// The card's copy was refused (settingsBroken). Its record keeps the app's state and the hash of what was
// last synced, and says the card has no copy (card -1; no other record of a file has a hash then). So the
// contents last synced, put back, are unchanged and do not go over what the emulator changed since, and
// a mended file is an edit on the card. Without a record that counts (haveBase) none is left.
void cardRefused(Base* b, const std::string& key, bool haveBase);
// Whether a file's record counts with the card's copy as it is now (card: its state). Not when the refused
// copy was deleted: the app's then goes to the card, rather than being deleted too. Nor a blank one (State{}):
// a file still to be filled again on a side that was found empty, as never synced, but known to be the user's.
bool recordCounts(const State& s, int64_t card);

// A card volume id as Android names it (XXXX-XXXX, an NTFS drive's 16 hex digits, 32 of them, or a UUID's 8-4-4-4-12 as the
// Cube names its card: 00000000-0000-0000-0000-000000000001).
bool isVolumeId(const std::string& s);

// Which card is in. The RG Cube's vold names a card by its place in the mount order: every Cube's first
// card is ...0001, so the id alone takes another card for the one adopted, whose files then went over
// the emulators' and whose missing files were deleted there (review 729). So a card is known by its id
// and its own serial (nanoplat::Volumes::serial).
//
// The serial in the first bytes of a volume (2 KB hold all of them): exFAT's, FAT's, NTFS's, or the UUID
// of ext4 and f2fs. "" when there is none, it is 0, or the filesystem is another one.
std::string volumeSerial(const std::string& head);
// A card as the properties hold it (the card adopted, left alone, failed, taking this device's files):
// "<id>#<serial>", or the id alone when the serial is not known, as builds before wrote it.
std::string cardKey(const std::string& id, const std::string& serial);
std::string cardKeyId(const std::string& key);   // its id
// The same card: the same id, and the same serial where both are known. One that is not known (a
// property from a build before, a serial that cannot be read) leaves it to the id, as before. "" is no card.
bool sameCard(const std::string& a, const std::string& b);

// What the home does with the card that came in (card: its key), from the properties' cards.
enum class CardStep {
    Keep,    // adopted before: kept in step
    Leave,   // left alone this boot (Not Now), or its adoption failed
    New,     // adopted, or asked about first (cardSeen)
};
CardStep cardStep(const std::string& card, const std::string& adopted, const std::string& skipped, const std::string& failed);

// The records of the last sync are kept by the card's id, with a mark of whose they are: its serial.
void markCard(Base* b, const std::string& card);   // no serial known: nothing
bool cardMarked(const Base& b, const std::string& card);   // the records of its id name a card
// The records of card's id are another card's (their mark names another serial).
bool recordsOfOther(const Base& b, const std::string& card);
// The records of card's id count no more, and what they brought into the apps is told as another card's from
// now on: card is as one never synced, so nothing counts as deleted on either side. The files' records are
// blanked (recordCounts), so the player's files stay known and go to the new card too.
void forgetCard(Base* b, const std::string& card);
// Whom the records know: this card, only others, or none.
enum class Seen { This, Others, None };
Seen cardSeen(const Base& b, const std::string& card);
// What a sync with card does about the records. Refuse: they are another card's and nobody chose this one,
// so nothing is synced and the card is to be asked about. Forget: they are another card's, and this one
// is being adopted (adopt), or was by name and serial (a move from the menu).
enum class CardSync { Go, Forget, Refuse };
CardSync cardSync(const Base& b, const std::string& card, const std::string& adopted, bool adopt);

// text with the emulator_config folder of a card that is out (absent(id)) named on the card with id
// instead: as a path (/storage/<id>/..., /mnt/media_rw/<id>/...) or in a content:// folder grant
// (<id>%3Aemulator_config, also encoded twice). A copy of the card with another id, or settings from
// a card that was replaced, then name this card's folders.
std::string repoint(const std::string& text, const std::string& id, const std::function<bool(const std::string&)>& absent);

// The external storage folder grants text names (content://com.android.externalstorage.documents/
// tree/<volume>%3A<path>, or ScummVM's /saf/<volume>%3A<path>): {volume, path}, path decoded. Also
// in a JSON string, slashes escaped as "\/" (ARMSX2's romsDirs).
std::vector<std::pair<std::string, std::string>> treeUris(const std::string& text);

// scummvm.ini as it goes into ScummVM when the card's copy wins over a ScummVM copy that changed too
// (or was never synced on this card): the card's file, then each game section only app has, as app
// has it. ScummVM's own sections ([scummvm], [keymapper], [cloud]) are the card's alone. Section names
// compare ignoring case, as ScummVM's do. So a game added in ScummVM is not lost to the card's copy.
std::string mergeGames(const std::string& card, const std::string& app);

// Whether the card's copy of it, winning (Act::ToApp), is merged with the app's (mergeGames): for
// scummvm.ini, when the app's copy (app, its state) changed since the last sync (baseApp) or was
// never synced on this card. Not for a copy another card's sync wrote, unchanged since
// (fromOtherCard): its games are that card's, and it gives way to this card's whole.
bool keepsAppGames(const Item& it, bool haveBase, int64_t baseApp, int64_t app, bool fromOtherCard);

// WatermelonDS's layouts.json (a JSON list of objects, each with an "id") as it goes into
// WatermelonDS when the card's copy wins over one that changed too (or was never synced on
// this card): the card's list, then each entry whose id the card's list lacks, as app has it. Ids
// compare ignoring case (UUIDs). An entry with no id goes along unless the card has the same one.
// Either file not a JSON list: the card's, as it is (a card copy that is not one is kept out of the
// app before this: cardListBroken). So a layout made in WatermelonDS is not lost to an old card
// copy. replaced: something of app's is not in the result as app has it (an entry the card has in
// another version, a second entry with an id app has already, or all of app when either is not a
// list).
std::string mergeById(const std::string& card, const std::string& app, bool* replaced = nullptr);

// As keepsAppGames, for the files merged by id (mergeById): WatermelonDS's layouts.
// When the merge replaced some of it, the app's copy is also kept on the card, as <file>.bak beside
// the card's copy.
bool keepsAppEntries(const Item& it, bool haveBase, int64_t baseApp, int64_t app, bool fromOtherCard);

// Whether t is one JSON list of objects, every entry whole (spaces and a BOM around it aside).
// WatermelonDS reads anything else in layouts.json as no layouts at all, and its next save writes only
// what is new.
bool isJsonList(const std::string& t);

// For a file merged by id, a card copy (card) that is not a JSON list (empty, cut short, broken on
// a PC) never goes into the app over a copy that is one (app): the app's goes to the card instead,
// and the card's is kept beside it as <file>.bak. Else WatermelonDS would lose every layout. While the
// app has no list either, neither copy is touched and the file counts as never synced.
bool cardListBroken(const Item& it, const std::string& card, const std::string& app);

// The files of a folder an app filled from its own package in one go (RetroArch's controller
// profiles, hundreds unpacked within a minute): those of the minute (and the next) holding at least
// minCount of mtimes (seconds), by index. What the user added or changed is outside it.
std::vector<size_t> unpackedTogether(const std::vector<int64_t>& mtimes, size_t minCount = 50);

// Parts of an emulator's folder that stay on internal storage when its files follow the microSD card.
// hakuX's `native` folder holds its virtual Xbox hard disk (hdd: C: and the cache drives, the EEPROM),
// written all the time (the card is slow at that, and pulling it out damages the disk), beside its
// save states, which follow the card. A card cannot hold a link back to internal storage, so the
// folder itself stays on internal storage and each part that follows the card is a link of its own
// (the `linked` ones). A name ending in * is a prefix. One table holds what stays and what follows (the
// decision); the moving itself (NanoSdMove: paths, copy, swap) is written for hakuX only, so another
// emulator needs its row here and the same steps there.
//
// Two kinds. A split one (hakuX): the folder stays on internal storage, `internal` names what never
// goes to the card and `linked` what follows it. A whole one (`whole`: Azahar, Vita3K): the emulator
// has ONE user folder it cannot split (Azahar's CITRA_DIRECTORY holds nand, sdmc, sysdata and the
// installed games, updates and saves; Vita3K's pref-path holds ux0 with its games, and ur0, vd0, os0,
// sa0, pd0, vs0), so all of it stays on internal storage: the move to the card neither moves nor
// re-points it, and only the small settings files (items) follow the card. Its internal is "*" (every
// name), linked is empty, and folder is "" (its settings name the folder, not a fixed path).
struct InternalOnly {
    const char* emu;                       // its folder under <card>/emulator_config
    const char* pkg;
    const char* folder;                    // under /data/data/<pkg> (a split one)
    std::vector<std::string> internal;     // children that never go to the card
    std::vector<std::string> linked;       // children that follow the card, each as a link
    bool whole = false;                    // all of the user folder stays internal
};
const std::vector<InternalOnly>& internalOnly();
const InternalOnly* internalOnlyFor(const std::string& pkg);   // null: none of its folder stays internal, or it is a whole one
const InternalOnly* wholeInternalFor(const std::string& pkg);  // null: not a whole-folder one (Azahar and Vita3K are)
// name (a child of the folder) is one of it.internal.
bool staysInternal(const InternalOnly& it, const std::string& name);
// The exact names of it.internal (those without *): the ones that can be copied in or out by name.
std::vector<std::string> internalNames(const InternalOnly& it);

// What Nano finds when it looks at such a folder, and what it then does (planSplit).
struct SplitState {
    bool folderLink = false;       // the folder is a link (an earlier build moved all of it to the card)
    bool folderDir = false;        // a real folder
    bool parentThere = false;      // the app's own folder exists (files, if hakuX never started, and the folder can be made in it)
    bool mayMake = false;          // setup may make a folder that is not there (not the look after a game)
    bool leftover = false;         // <folder>.nanomove: an earlier move that stopped part way
    bool linkTargetThere = false;  // for a link: the card folder it names can be read
    bool wantCopy = false;         // the card has an internal-only child the internal folder lacks
};
struct SplitPlan {
    bool leftoverFirst = false;    // finish the earlier move first, nothing else yet
    bool makeFolder = false;       // make the folder (as the app's)
    bool linkRest = false;         // link the children that follow the card
    bool copyFromCard = false;     // copy the internal-only children from the card to internal storage
    bool swapLink = false;         // replace the link on the folder with a real folder (after the copy)
};
SplitPlan planSplit(const SplitState& s);

// A whole-folder one's user folder as Nano finds it, and what it then does (planWhole).
enum class DataAt {
    Unset,          // its settings name no folder (never started, or one it manages itself)
    Internal,       // on internal storage, or anywhere that is not the card: as it should be
    MovedToCard,    // in <card>/emulator_config: an earlier build's move put it there
    OwnCardFolder,  // a folder the user picked on the card (a games folder): never touched
};
struct WholeState {
    DataAt at = DataAt::Unset;
    bool cardThere = false;   // the card is in and the folder its settings name can be read there
    bool hasFiles = false;    // that folder holds something to copy
};
struct WholePlan {
    bool copyBack = false;      // copy it to internal storage, then point the emulator there
    bool pointOnly = false;     // on the card but empty (or none of the emulator's own folders): nothing to copy, point it at internal storage
    bool cardOut = false;       // it is on the card and the card cannot be read: nothing changes (said so)
    bool leftOnCard = false;    // the user's own card folder: stays, as before
};
WholePlan planWhole(const WholeState& s);

// What is at a folder (for choosing where the copy goes).
enum class Spot { Absent, Empty, Holds };
// Where a whole-folder emulator's files return to on internal storage: base when nothing of the
// emulator's is there (atBase is not Holds), else base + kReturnSuffix when nothing is there. usable
// false: both hold something, nothing is copied (what is already there is never replaced).
inline constexpr const char* kReturnSuffix = "-from-microsd";
std::string wholeReturnFolder(const std::string& base, Spot atBase, Spot atFallback, bool* usable);

}  // namespace emusync
}  // namespace android
