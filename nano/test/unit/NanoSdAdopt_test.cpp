#include <gtest/gtest.h>

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "NanoJson.h"
#include "NanoSdAdopt.h"
#include "nano_test_fs.h"

using namespace android;
using sdadopt::Act;

namespace {

bool writeFile(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok;
}

std::string readFile(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

std::vector<std::string> names(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') out.push_back(e->d_name);
        closedir(d);
    }
    return out;
}

// 2026-11-28 10:15:00 UTC.
const time_t kWhen = 1795860900;

// Set-aside names in UTC for the test; the zone before is put back.
struct Utc {
    Utc() {
        const char* tz = getenv("TZ");
        had = tz != nullptr;
        if (had) old = tz;
        setenv("TZ", "UTC", 1);
        tzset();
    }
    ~Utc() {
        if (had) setenv("TZ", old.c_str(), 1);
        else unsetenv("TZ");
        tzset();
    }
    bool had = false;
    std::string old;
};

// The owner's damaged scrape index of test 42: binary from its first byte.
std::string damagedIndex() {
    std::string s("\xe0\x46\xbc\xe6\x01\x00\x9f\x7f", 8);
    for (int i = 0; i < 4096; i++) s.push_back((char)((i * 131 + 7) & 0xff));
    return s;
}

// The owner's card: its own folders under Roms, in the systems Nano saved there.
std::string ownersSystems() {
    return "{\n  \"version\": 1,\n  \"systems\": [\n"
           "    {\"id\": \"nes\", \"scanSources\": [{\"type\": \"path\", \"value\": "
           "\"/storage/%CARDID%/Roms/Nintendo Entertainment System\"}]},\n"
           "    {\"id\": \"psx\", \"scanSources\": [{\"type\": \"path\", \"value\": "
           "\"/storage/%CARDID%/Roms/Sony Playstation\"}]},\n"
           "    {\"id\": \"n3ds\", \"scanSources\": [{\"type\": \"path\", \"value\": "
           "\"/storage/%CARDID%/Roms/Nintendo 3DS\"}]}\n  ]\n}\n";
}

}  // namespace

TEST(SdAdopt, SetAsideNameIsBesideTheFile) {
    Utc utc;
    EXPECT_EQ(sdadopt::setAsideName("/storage/1234-ABCD/ES-DE/nano/index.json", kWhen),
              "/storage/1234-ABCD/ES-DE/nano/index.json.damaged-20261128-101500");
}

TEST(SdAdopt, SetAsideKeepsTheBytesAndNeverWritesOverAFile) {
    Utc utc;
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string index = dir / "index.json";
    ASSERT_TRUE(writeFile(index, damagedIndex()));
    const std::string first = sdadopt::setAsideName(index, kWhen);
    ASSERT_TRUE(writeFile(first, "set aside before"));   // taken: the next free name is used
    std::string to;
    ASSERT_TRUE(sdadopt::setAside(index, kWhen, &to));
    EXPECT_EQ(to, first + "-2");
    EXPECT_FALSE(exists(index));
    EXPECT_EQ(readFile(to), damagedIndex());
    EXPECT_EQ(readFile(first), "set aside before");
}

// WatermelonDS's layouts: a sync that keeps the app's copy (a layout replaced), then one that keeps
// a broken card copy. Each is kept: the second never goes over the first.
TEST(SdAdopt, KeepNameNeverWritesOverAnEarlierCopy) {
    Utc utc;
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string layouts = dir / "layouts.json";
    const std::string appsV1 = "[{\"id\":\"x\",\"v\":1}]";
    const std::string broken = "[{\"id\":\"x\"";
    EXPECT_EQ(sdadopt::keepName(layouts, appsV1, kWhen), layouts + ".bak");   // none yet
    ASSERT_TRUE(writeFile(layouts + ".bak", appsV1));
    EXPECT_EQ(sdadopt::keepName(layouts, appsV1, kWhen), layouts + ".bak");   // the same copy again
    const std::string second = sdadopt::keepName(layouts, broken, kWhen);
    EXPECT_EQ(second, layouts + ".bak-20261128-101500");
    ASSERT_TRUE(writeFile(second, broken));
    EXPECT_EQ(sdadopt::keepName(layouts, "third", kWhen), second + "-2");     // taken in the same second
    EXPECT_EQ(sdadopt::keepName(layouts, broken, kWhen), second);
    EXPECT_EQ(readFile(layouts + ".bak"), appsV1);
    EXPECT_EQ(readFile(second), broken);
    ASSERT_EQ(mkdir((layouts + ".bak-20261128-101500-2").c_str(), 0700), 0);   // not a file: passed over
    EXPECT_EQ(sdadopt::keepName(layouts, "third", kWhen), second + "-3");
}

TEST(SdAdopt, SetAsideLeavesWhatIsNotAFile) {
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    EXPECT_FALSE(sdadopt::setAside(dir / "missing.json", kWhen));
    ASSERT_EQ(mkdir((dir / "folder.json").c_str(), 0700), 0);
    EXPECT_FALSE(sdadopt::setAside(dir / "folder.json", kWhen));
    EXPECT_TRUE(exists(dir / "folder.json"));
    EXPECT_EQ(names(dir.path()).size(), 1u);
}

TEST(SdAdopt, SetAsideIfSameLeavesAFileWrittenSince) {
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string index = dir / "index.json";
    ASSERT_TRUE(writeFile(index, damagedIndex()));
    struct stat seen;
    ASSERT_EQ(lstat(index.c_str(), &seen), 0);
    // The other Nano process set it aside and saved a new one meanwhile.
    ASSERT_TRUE(writeFile(dir / "index.json.tmp", "{\"version\": 2, \"items\": []}"));
    ASSERT_EQ(rename((dir / "index.json.tmp").c_str(), index.c_str()), 0);
    EXPECT_FALSE(sdadopt::setAsideIfSame(index, seen, kWhen));
    EXPECT_EQ(readFile(index), "{\"version\": 2, \"items\": []}");
    struct stat now;
    ASSERT_EQ(lstat(index.c_str(), &now), 0);
    EXPECT_FALSE(sdadopt::sameFile(now, seen));   // so the load reads the new one
    EXPECT_TRUE(sdadopt::sameFile(now, now));
    std::string to;
    EXPECT_TRUE(sdadopt::setAsideIfSame(index, now, kWhen, &to));
    EXPECT_FALSE(exists(index));
    EXPECT_TRUE(exists(to));
}

TEST(SdAdopt, MergeKeepsTheCardsEntries) {
    const std::string card = "{\"version\": 1, \"items\": [{\"rom\": \"/a.nes\", \"name\": \"Card A\"}]}";
    const std::string mine =
        "{\"version\": 1, \"items\": [{\"rom\": \"/a.nes\", \"name\": \"Mine A\"}, {\"rom\": \"/b.nes\", \"name\": \"Mine B\"}]}";
    std::string out;
    ASSERT_EQ(sdadopt::mergeItems(card, mine, "rom", &out), sdadopt::Merge::Merged);
    njson::Value root;
    ASSERT_TRUE(njson::parse(out, &root));
    const njson::Value* items = root.find("items");
    ASSERT_TRUE(items && items->isArray());
    ASSERT_EQ(items->arr.size(), 2u);
    EXPECT_EQ(items->arr[0].getString("name"), "Card A");   // the card's wins
    EXPECT_EQ(items->arr[1].getString("name"), "Mine B");   // what it lacked is added
    EXPECT_EQ(root.getInt("version"), 1);
}

TEST(SdAdopt, ADamagedCardCopyIsNotMerged) {
    const std::string mine = "{\"version\": 2, \"items\": []}";
    std::string out = "untouched";
    EXPECT_EQ(sdadopt::mergeItems(damagedIndex(), mine, "rom", &out), sdadopt::Merge::CardDamaged);
    EXPECT_EQ(sdadopt::mergeItems("", mine, "rom", &out), sdadopt::Merge::CardDamaged);
    EXPECT_EQ(sdadopt::mergeItems("{\"items\": [", mine, "rom", &out), sdadopt::Merge::CardDamaged);   // cut short
    EXPECT_EQ(sdadopt::mergeItems("[]", mine, "rom", &out), sdadopt::Merge::CardDamaged);
    EXPECT_EQ(sdadopt::mergeItems("{\"items\": []}", "{", "rom", &out), sdadopt::Merge::MineBad);
    EXPECT_EQ(out, "untouched");
    EXPECT_FALSE(sdadopt::itemsReadable(damagedIndex()));
    EXPECT_FALSE(sdadopt::itemsReadable("[]"));
    EXPECT_TRUE(sdadopt::itemsReadable(mine));
}

TEST(SdAdopt, IndexVerdict) {
    EXPECT_EQ(sdadopt::indexVerdict(true, true, true, false), sdadopt::Index::Ok);
    EXPECT_EQ(sdadopt::indexVerdict(true, false, true, false), sdadopt::Index::Damaged);    // read whole, not JSON
    EXPECT_EQ(sdadopt::indexVerdict(false, false, true, false), sdadopt::Index::Damaged);   // ended early twice, card in
    EXPECT_EQ(sdadopt::indexVerdict(false, false, false, false), sdadopt::Index::Unread);   // the card going out
    EXPECT_EQ(sdadopt::indexVerdict(true, false, false, false), sdadopt::Index::Unread);
    // A read that failed (EIO from a card being pulled, its folder still there) is only unread: a good
    // index is never set aside for it.
    EXPECT_EQ(sdadopt::indexVerdict(false, false, true, true), sdadopt::Index::Unread);
    EXPECT_EQ(sdadopt::indexVerdict(false, false, false, true), sdadopt::Index::Unread);
}

TEST(SdAdopt, SetupUsesTheCardsFolderWhenItsMoveFails) {
    EXPECT_EQ(sdadopt::afterSetupMove(false, true, false), Act::UseAsIs);
    EXPECT_EQ(sdadopt::afterSetupMove(true, true, false), Act::None);    // moved (or used) already
    EXPECT_EQ(sdadopt::afterSetupMove(false, false, false), Act::None);  // nothing on the card: tried at the home
}

TEST(SdAdopt, TheChoiceWaitsForItsCard) {
    sdadopt::EsdeCard s;
    s.want = "1234-ABCD";
    s.internalHasFiles = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // no card in
    s.cardId = "9999-0000";
    s.slotCard = true;
    s.cardHasEsde = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // another card
    s.cardId = "1234-ABCD";
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Move);
    s.triedThisMount = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // once each time it comes in
    s.triedThisMount = false;
    s.internalHasFiles = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);   // nothing to move: the card's folder as it is
    s.cardHasEsde = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);      // nothing to move or use: nothing is made
    s.storeMode = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Forget);    // done
    s.want = "-";
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.storeMode = false;
    s.cardHasEsde = true;
    s.internalHasFiles = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);      // declined in setup: never
}

TEST(SdAdopt, ADeviceSetUpBeforeTakesOnlyACardOfNanosStore) {
    sdadopt::EsdeCard s;   // want "": set up before build 43
    s.cardId = "1234-ABCD";
    s.slotCard = true;
    s.cardHasEsde = true;
    s.internalHasFiles = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // emulator files not kept on the card
    s.emuSd = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // an ES-DE folder Nano never kept its store in
    s.cardHasNanoSystems = true;
    s.slotCard = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // a USB drive
    s.slotCard = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);   // as it is: nothing moved, whatever is internal
    s.internalHasFiles = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);
    s.storeMode = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // already the store
}

TEST(SdAdopt, AHomeMoveThatDoesNotGoThroughUsesTheCardsFolder) {
    // Did not start or failed (a gamelist it could not read, no room, a card file not readable).
    EXPECT_EQ(sdadopt::afterHomeMove(false, true, true, false), Act::UseAsIs);
    EXPECT_EQ(sdadopt::afterHomeMove(false, true, false, false), Act::None);   // no folder there: tried again
    EXPECT_EQ(sdadopt::afterHomeMove(false, false, true, false), Act::None);   // the card went: tried again
    // Cancelled: the user said no. Nothing changes, and it is never tried again.
    EXPECT_EQ(sdadopt::afterHomeMove(true, true, true, false), Act::Forget);
    EXPECT_EQ(sdadopt::afterHomeMove(true, true, false, false), Act::Forget);
    EXPECT_EQ(sdadopt::afterHomeMove(true, false, false, false), Act::Forget);
    // Setup chose this card, which had no ES-DE folder then: the move fails (the folders it made
    // are removed again), so the next insertion tries again.
    sdadopt::EsdeCard s;
    s.want = "1234-ABCD";
    s.cardId = "1234-ABCD";
    s.slotCard = true;
    s.internalHasFiles = true;
    ASSERT_EQ(sdadopt::esdeDecide(s), Act::Move);
    EXPECT_EQ(sdadopt::afterHomeMove(false, true, false, false), Act::None);
    s.triedThisMount = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
}

// The owner's test 42: Full install, then Move Emulator Files to microSD in setup. The card has
// ES-DE/nano/systems.json (the owner's Roms folders), names.json with no items, a damaged index.json
// and the gamelists; the ES-DE move stopped at the index ("cannot be read; nothing moved"), the
// emulator move failed (emu_sd_adopt_failed), and Nano showed only the pack-in games. After build 43
// is installed the device recovers by itself: the card's folder is used as it is (nothing moved),
// its damaged index is set aside at the first load, and nothing on the card is written over.
TEST(SdAdopt, OwnersCardOfTest42) {
    Utc utc;
    nanotest::TempDir card("sdadopt");
    ASSERT_FALSE(card.path().empty());
    const std::string nano = card / "ES-DE/nano";
    ASSERT_EQ(mkdir((card / "ES-DE").c_str(), 0700), 0);
    ASSERT_EQ(mkdir(nano.c_str(), 0700), 0);
    ASSERT_TRUE(writeFile(nano + "/systems.json", ownersSystems()));
    ASSERT_TRUE(writeFile(nano + "/names.json", "{\"version\": 1, \"items\": []}"));
    ASSERT_TRUE(writeFile(nano + "/index.json", damagedIndex()));

    // The first look at the home: set up before, emulator files kept on this card, its ES-DE folder
    // Nano's. The Full install's internal ES-DE folder has files; whatever the emulator move did.
    sdadopt::EsdeCard s;
    s.emuSd = true;
    s.cardId = "1234-ABCD";
    s.slotCard = true;
    s.cardHasEsde = true;
    s.cardHasNanoSystems = true;
    s.internalHasFiles = true;
    ASSERT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);
    // Used as it is: Nano's store is the card's folder (esdeUseCard), and the choice is done ("-").
    s.storeMode = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.want = "-";
    s.storeMode = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // never again, even with the store changed back

    // The first load of the card's index: read whole, not JSON. Set aside, a new one started.
    {
        struct stat st;
        ASSERT_EQ(lstat((nano + "/index.json").c_str(), &st), 0);
        njson::Value parsed;
        const bool ok = njson::parse(readFile(nano + "/index.json"), &parsed) && parsed.isObject();
        ASSERT_EQ(sdadopt::indexVerdict(true, ok, true, false), sdadopt::Index::Damaged);
        std::string aside;
        ASSERT_TRUE(sdadopt::setAsideIfSame(nano + "/index.json", st, kWhen, &aside));
        EXPECT_EQ(aside, nano + "/index.json.damaged-20261128-101500");
        EXPECT_EQ(readFile(aside), damagedIndex());
        ASSERT_TRUE(writeFile(nano + "/index.json", "{\n  \"version\": 2,\n  \"items\": []\n}"));
        EXPECT_TRUE(sdadopt::itemsReadable(readFile(nano + "/index.json")));
    }
    EXPECT_EQ(readFile(nano + "/systems.json"), ownersSystems());   // the card's systems, untouched
    EXPECT_EQ(readFile(nano + "/names.json"), "{\"version\": 1, \"items\": []}");

    // Move ES-DE to microSD on such a card (as on a device whose setup chose it) merges with the
    // card, never over it. Its index damaged again: set aside, and Nano's takes its place.
    s.want = s.cardId;
    ASSERT_EQ(sdadopt::esdeDecide(s), Act::Move);
    ASSERT_TRUE(writeFile(nano + "/index.json", damagedIndex()));
    const std::string mineIndex = "{\n  \"version\": 2,\n  \"items\": []\n}";
    std::string merged;
    ASSERT_EQ(sdadopt::mergeItems(readFile(nano + "/index.json"), mineIndex, "rom", &merged),
              sdadopt::Merge::CardDamaged);
    std::string aside;
    ASSERT_TRUE(sdadopt::setAside(nano + "/index.json", kWhen, &aside));
    EXPECT_EQ(aside, nano + "/index.json.damaged-20261128-101500-2");   // the first one kept
    EXPECT_EQ(readFile(aside), damagedIndex());
    EXPECT_FALSE(exists(nano + "/index.json"));
    EXPECT_TRUE(sdadopt::itemsReadable(mineIndex));
    // Its titles: the card's file, merged (it keeps all it had).
    const std::string mineNames = "{\"version\": 1, \"items\": [{\"rom\": \"/x.nes\", \"name\": \"X\"}]}";
    ASSERT_EQ(sdadopt::mergeItems(readFile(nano + "/names.json"), mineNames, "rom", &merged), sdadopt::Merge::Merged);
    njson::Value root;
    ASSERT_TRUE(njson::parse(merged, &root));
    EXPECT_EQ(root.find("items")->arr.size(), 1u);
    // Its systems are never part of the move: read from the card once it is the store.
    EXPECT_EQ(readFile(nano + "/systems.json"), ownersSystems());

    // The move went through: done, and never again.
    s.storeMode = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Forget);
    s.want = "-";
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);

    // An index found damaged at a load (a card with Nano's store already) is set aside the same way.
    ASSERT_TRUE(writeFile(nano + "/index.json", damagedIndex()));
    struct stat st;
    ASSERT_EQ(lstat((nano + "/index.json").c_str(), &st), 0);
    njson::Value parsed;
    const bool ok = njson::parse(readFile(nano + "/index.json"), &parsed) && parsed.isObject();
    ASSERT_EQ(sdadopt::indexVerdict(true, ok, true, false), sdadopt::Index::Damaged);
    ASSERT_TRUE(sdadopt::setAsideIfSame(nano + "/index.json", st, kWhen, &aside));
    EXPECT_EQ(aside, nano + "/index.json.damaged-20261128-101500-3");   // the others kept
    EXPECT_EQ(names(nano).size(), 5u);   // systems, names and the three set aside: nothing deleted
}

TEST(SdAdopt, AMoveThatFailsIsTriedAgainWhenTheCardComesBack) {
    sdadopt::EsdeCard s;
    s.want = "1234-ABCD";
    s.cardId = "1234-ABCD";
    s.slotCard = true;
    s.cardHasEsde = true;
    s.internalHasFiles = true;
    s.triedThisMount = true;   // tried and failed since the card came in
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.cardId.clear();          // taken out: the tick clears what was tried
    s.triedThisMount = false;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.cardId = "1234-ABCD";    // back in, or the next start
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Move);
}

// wiibmap53: the Button Map labels file (nano/button_labels.json) merges by "game" like the others: the
// card's games as they are, Nano's other games added, the card's own fields kept.
TEST(SdAdopt, ButtonLabelsMergeByGame) {
    const std::string card = "{\"version\":1,\"items\":[{\"game\":\"dolphin:RMG\",\"labels\":{\"Shake\":\"Spin\"}}]}";
    const std::string mine = "{\"version\":1,\"items\":[{\"game\":\"dolphin:RMG\",\"labels\":{\"Shake\":\"Other\"}},"
                             "{\"game\":\"arcade:sf2\",\"labels\":{\"button1\":\"Jab\"}}]}";
    std::string out;
    ASSERT_EQ(sdadopt::mergeItems(card, mine, "game", &out), sdadopt::Merge::Merged);
    EXPECT_NE(out.find("\"Spin\""), std::string::npos);
    EXPECT_EQ(out.find("\"Other\""), std::string::npos);
    EXPECT_NE(out.find("\"arcade:sf2\""), std::string::npos);
    EXPECT_TRUE(sdadopt::itemsReadable(out));
    // The labels left out are said, so that the move keeps a copy of them; none is when nothing was.
    bool gaveWay = false;
    ASSERT_EQ(sdadopt::mergeItems(card, mine, "game", &out, &gaveWay), sdadopt::Merge::Merged);
    EXPECT_TRUE(gaveWay);
    ASSERT_EQ(sdadopt::mergeItems(card, card, "game", &out, &gaveWay), sdadopt::Merge::Merged);
    EXPECT_FALSE(gaveWay);
}

// Two entries with one key field can be two games (every disc.gdi was once "dreamcast:disc"): keyOf tells them
// apart. Nano's go first, so that the labels' reader, which takes the last, has the card's win.
TEST(SdAdopt, EntriesOfOneNameAndTwoGamesAreBothKept) {
    const std::string card = "{\"items\":[{\"game\":\"dreamcast:disc\",\"rom\":\"shenmue\",\"labels\":{\"a\":\"Card\"}}]}";
    const std::string mine = "{\"items\":[{\"game\":\"dreamcast:disc\",\"rom\":\"crazy taxi\",\"labels\":{\"a\":\"Drive\"}},"
                             "{\"game\":\"dreamcast:shenmue\",\"rom\":\"shenmue\",\"labels\":{\"a\":\"Mine\"}}]}";
    std::string out;
    bool gaveWay = false;
    ASSERT_EQ(sdadopt::mergeItems(card, mine, "game", &out, &gaveWay,
                                  [](const njson::Value& it) { return it.getString("rom"); }),
              sdadopt::Merge::Merged);
    EXPECT_TRUE(gaveWay);   // the one game both have
    njson::Value root;
    ASSERT_TRUE(njson::parse(out, &root));
    const njson::Value* items = root.find("items");
    ASSERT_TRUE(items && items->isArray());
    ASSERT_EQ(items->arr.size(), 2u);
    EXPECT_EQ(items->arr[0].getString("rom"), "crazy taxi");
    EXPECT_EQ(items->arr[1].getString("rom"), "shenmue");
    EXPECT_EQ(out.find("\"Mine\""), std::string::npos);
}

// The card's ES-DE folder is what a move from this device left there when the power went: half of it, or
// torn. The whole one on internal storage stays in use, and the move is tried again.
TEST(SdAdopt, HalfOfAMoveThatWasCutShortIsNotUsedAsItIs) {
    EXPECT_EQ(sdadopt::afterSetupMove(false, true, true), Act::None);
    EXPECT_EQ(sdadopt::afterHomeMove(false, true, true, true), Act::None);
    EXPECT_EQ(sdadopt::afterHomeMove(true, true, true, true), Act::Forget);
    // A device set up before build 43, whose move from the menu was cut short.
    sdadopt::EsdeCard s;
    s.cardId = "1234-ABCD";
    s.slotCard = s.emuSd = s.cardHasEsde = s.cardHasNanoSystems = true;
    s.internalHasFiles = true;
    s.cardCut = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.internalHasFiles = false;   // nothing better is left
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);
    // Chosen in setup: tried again.
    s.want = s.cardId;
    s.internalHasFiles = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Move);
}

// A card's file whose "items" is not a list (edited by hand, or damaged and still JSON): what it holds is not
// written over, as with one that is not JSON. One without "items" holds no entries and takes Nano's.
TEST(SdAdopt, ACardFileWhoseItemsAreNoListIsDamaged) {
    const std::string card = "{\"version\": 1, \"items\": {\"/a.nes\": \"Card A\"}}";
    const std::string mine = "{\"version\": 1, \"items\": [{\"rom\": \"/b.nes\", \"name\": \"Mine B\"}]}";
    std::string out = "untouched";
    EXPECT_EQ(sdadopt::mergeItems(card, mine, "rom", &out), sdadopt::Merge::CardDamaged);
    EXPECT_EQ(sdadopt::mergeItems("{\"items\": null}", mine, "rom", &out), sdadopt::Merge::CardDamaged);
    EXPECT_EQ(out, "untouched");
    EXPECT_FALSE(sdadopt::itemsReadable(card));
    EXPECT_TRUE(sdadopt::itemsReadable("{\"version\": 1}"));
    EXPECT_EQ(sdadopt::mergeItems("{\"version\": 1}", mine, "rom", &out), sdadopt::Merge::Merged);
    EXPECT_NE(out.find("\"Mine B\""), std::string::npos);
}

// The card's index comes from a device that scraped less often than this one. With the card's journal kept,
// this device's last scrape counted as not yet in the index and was applied again, over the card's entries
// and with the covers where they were before the move. Of the two journals the later one stays, so neither
// device applies a scrape again.
TEST(SdAdopt, AMergedIndexHoldsTheLaterScrape) {
    auto index = [](const std::string& run, int offset) {
        return "{\"version\": 2, \"items\": [], \"journal\": {\"run\": \"" + run + "\", \"offset\": " +
               std::to_string(offset) + "}}";
    };
    const std::string none = "{\"version\": 2, \"items\": []}";
    auto merged = [](const std::string& card, const std::string& mine) {
        std::string out;
        njson::Value root;
        if (sdadopt::mergeItems(card, mine, "rom", &out) != sdadopt::Merge::Merged || !njson::parse(out, &root))
            return std::string("not merged");
        const njson::Value* j = root.find("journal");
        return j ? j->getString("run") + "@" + std::to_string(j->getInt("offset")) : std::string("none");
    };
    EXPECT_EQ(merged(index("9", 500), index("20", 100)), "20@100");    // by number, not as text
    EXPECT_EQ(merged(index("57", 100), index("20", 500)), "57@100");
    EXPECT_EQ(merged(index("20", 100), index("20", 500)), "20@500");   // two devices' scrapes of one number
    EXPECT_EQ(merged(index("20", 500), index("20", 100)), "20@500");
    EXPECT_EQ(merged(none, index("20", 100)), "20@100");
    EXPECT_EQ(merged(index("9", 500), none), "9@500");
    EXPECT_EQ(merged(none, none), "none");
}

// A Boxart Folder on a card that another device has filled is chosen here (scraperAdoptMove): the other
// device's scrape 57 stays in the index, or that device applies it again when the card is back.
TEST(SdAdopt, TheLaterOfTwoScrapesIsToldByNumberThenByHowMuchIsHeld) {
    EXPECT_TRUE(sdadopt::journalLater("57", 100, "20", 500));
    EXPECT_FALSE(sdadopt::journalLater("20", 500, "57", 100));
    EXPECT_FALSE(sdadopt::journalLater("9", 500, "20", 100));    // by number, not as text
    EXPECT_TRUE(sdadopt::journalLater("20", 500, "20", 100));
    EXPECT_FALSE(sdadopt::journalLater("20", 500, "20", 500));
    EXPECT_TRUE(sdadopt::journalLater("57", 0, "", 0));          // nothing scraped here yet
}

// Setup offers Keep ES-DE on the microSD card for a USB drive too (sdCardRoot: the slot's card first), so a
// drive that was chosen is used like a card; one that was not is left alone.
TEST(SdAdopt, AUsbDriveChosenInSetupIsUsedLikeACard) {
    sdadopt::EsdeCard s;
    s.cardId = "1234-ABCD";
    s.slotCard = false;
    s.cardHasEsde = s.cardHasNanoSystems = s.emuSd = s.internalHasFiles = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);   // never chosen
    s.want = s.cardId;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::Move);
    s.triedThisMount = true;
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::None);
    s.internalHasFiles = false;                     // moved by hand meanwhile: nothing left to move
    EXPECT_EQ(sdadopt::esdeDecide(s), Act::UseAsIs);
}

namespace {

constexpr size_t kNamesMax = 64 * 1024;
const char kGoodNames[] = "{\"version\": 1, \"items\": [{\"rom\": \"/a.nes\", \"name\": \"A\"}]}";

// names.json holding text, loaded: a damaged one is beside itself with its bytes, and a title typed next
// is saved and read again.
void expectSetAside(const std::string& text) {
    Utc utc;
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string path = dir / "names.json";
    ASSERT_TRUE(writeFile(path, text));
    njson::Value root;
    std::string note;
    ASSERT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::SetAside);
    EXPECT_EQ(note, path + ".damaged-20261128-101500");
    EXPECT_EQ(readFile(note), text);
    EXPECT_FALSE(exists(path));
    ASSERT_TRUE(writeFile(path, kGoodNames));
    ASSERT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::Read);
    EXPECT_EQ(root.find("items")->arr.size(), 1u);
    EXPECT_EQ(names(dir.path()).size(), 2u);   // the new one and the one set aside
}

}  // namespace

// The titles typed in Nano: a damaged names.json made every later rename end in "Save failed".
TEST(SdAdopt, ADamagedNamesFileIsSetAsideAndTitlesCanBeSaved) {
    expectSetAside(damagedIndex());
    expectSetAside(std::string(200, '\0'));                       // a write the power cut left as zeros
    expectSetAside(std::string(kGoodNames).substr(0, 40));        // cut short
    expectSetAside("{\"version\": 1, \"items\": {}}");            // JSON, but items is no list
    expectSetAside("[]");
}

TEST(SdAdopt, ANamesFileThatReadsIsLeftAsItIs) {
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string path = dir / "names.json";
    njson::Value root;
    std::string note;
    EXPECT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::None);   // none yet
    ASSERT_TRUE(writeFile(path, ""));
    EXPECT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::None);
    ASSERT_TRUE(writeFile(path, "{\"version\": 1}"));
    EXPECT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::Read);   // no items yet
    ASSERT_TRUE(writeFile(path, kGoodNames));
    ASSERT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::Read);
    EXPECT_EQ(root.find("items")->arr[0].getString("name"), "A");
    EXPECT_EQ(readFile(path), kGoodNames);
    EXPECT_EQ(names(dir.path()).size(), 1u);
}

// Only unread, whatever it holds: kept under its name, so no title is saved over it.
TEST(SdAdopt, ANamesFileThatCannotBeReadNowIsKept) {
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    njson::Value root;
    std::string note;
    // Too big to be read.
    const std::string big = dir / "big.json";
    ASSERT_TRUE(writeFile(big, damagedIndex()));
    EXPECT_EQ(sdadopt::loadItems(big, damagedIndex().size(), kWhen, &root, &note), sdadopt::Load::Unread);
    EXPECT_EQ(readFile(big), damagedIndex());
    // There, but it does not open (a link to itself: ELOOP, for root too).
    const std::string shut = dir / "shut.json";
    ASSERT_EQ(symlink(shut.c_str(), shut.c_str()), 0);
    EXPECT_EQ(sdadopt::loadItems(shut, kNamesMax, kWhen, &root, &note), sdadopt::Load::Unread);
    EXPECT_FALSE(note.empty());
    // It opens, and each read fails (EISDIR here, EIO from a card being pulled).
    const std::string failing = dir / "failing.json";
    ASSERT_EQ(mkdir(failing.c_str(), 0700), 0);
    ASSERT_TRUE(writeFile(failing + "/x", "x"));
    EXPECT_EQ(sdadopt::loadItems(failing, kNamesMax, kWhen, &root, &note), sdadopt::Load::Unread);
    EXPECT_EQ(names(dir.path()).size(), 3u);   // nothing renamed
}

// Damaged, and it cannot be renamed (here it is reached through a link): kept, not started again.
TEST(SdAdopt, ADamagedNamesFileThatCannotBeSetAsideIsKept) {
    nanotest::TempDir dir("sdadopt");
    ASSERT_FALSE(dir.path().empty());
    const std::string real = dir / "real.json", path = dir / "names.json";
    ASSERT_TRUE(writeFile(real, damagedIndex()));
    ASSERT_EQ(symlink(real.c_str(), path.c_str()), 0);
    njson::Value root;
    std::string note;
    EXPECT_EQ(sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note), sdadopt::Load::Unread);
    EXPECT_EQ(readFile(real), damagedIndex());
    EXPECT_EQ(names(dir.path()).size(), 2u);
}

// The home and the Quick Menu's Nano load the same damaged file at once: one sets it aside, the other
// finds none, and neither is left refusing titles.
TEST(SdAdopt, TwoNanosSetADamagedNamesFileAsideOnce) {
    for (int round = 0; round < 50; round++) {
        nanotest::TempDir dir("sdadopt");
        ASSERT_FALSE(dir.path().empty());
        const std::string path = dir / "names.json";
        ASSERT_TRUE(writeFile(path, damagedIndex()));
        std::atomic<int> ready{0};
        sdadopt::Load got[2] = {sdadopt::Load::Unread, sdadopt::Load::Unread};
        auto load = [&](int i) {
            njson::Value root;
            std::string note;
            ready++;
            while (ready.load() < 2) std::this_thread::yield();
            got[i] = sdadopt::loadItems(path, kNamesMax, kWhen, &root, &note);
        };
        std::thread other(load, 1);
        load(0);
        other.join();
        EXPECT_EQ((got[0] == sdadopt::Load::SetAside) + (got[1] == sdadopt::Load::SetAside), 1);
        EXPECT_EQ((got[0] == sdadopt::Load::None) + (got[1] == sdadopt::Load::None), 1);
        EXPECT_FALSE(exists(path));
        const std::vector<std::string> left = names(dir.path());
        ASSERT_EQ(left.size(), 1u);
        EXPECT_EQ(readFile(dir / left[0]), damagedIndex());
    }
}
