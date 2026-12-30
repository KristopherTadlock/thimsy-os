// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: MIT
//
// CardFiles (CU-CARD-FILES) on scratch folders: the links, the one move of old saves, two saves of one name,
// a card that is missing, full or fails, links nobody but Nano may have made, and a power cut or an error
// before every single change on the disk.

#include "CardFiles.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "compat_test_util.h"

namespace cf = nanolinux::cardfiles;
using compat_test::readFile;
using compat_test::ScratchDir;

namespace {

constexpr long long kNow = 1800000000;      // 2027-01-15
constexpr long long kOld = kNow - 86400;

struct PowerCut {};

void makeDirs(const std::string& path) {
    for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1))
        mkdir(path.substr(0, at).c_str(), 0755);
    mkdir(path.c_str(), 0755);
}

void put(const std::string& path, const std::string& text, long long mtime = kOld) {
    makeDirs(path.substr(0, path.find_last_of('/')));
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    const struct timespec t[2] = {{(time_t)mtime, 0}, {(time_t)mtime, 0}};
    utimensat(AT_FDCWD, path.c_str(), t, 0);
}

bool there(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

bool isLink(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}

bool isRealDir(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string linkOf(const std::string& path) {
    char buf[4096];
    const ssize_t n = readlink(path.c_str(), buf, sizeof buf);
    return n > 0 ? std::string(buf, (size_t)n) : std::string();
}

// Every plain file under dir, by its path from there, links not followed.
void walk(const std::string& dir, const std::string& rel, std::map<std::string, std::string>* out) {
    DIR* d = opendir((rel.empty() ? dir : dir + "/" + rel).c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name, at = rel.empty() ? name : rel + "/" + name;
        if (name == "." || name == "..") continue;
        struct stat st;
        if (lstat((dir + "/" + at).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) walk(dir, at, out);
        else if (S_ISREG(st.st_mode)) (*out)[at] = readFile(dir + "/" + at);
    }
    closedir(d);
}

class CardFilesTest : public ::testing::Test {
 protected:
    void SetUp() override {
        makeDirs(storage + "/.config/thimsy");
        makeDirs(storage + "/.local/share");
        makeDirs(card);
    }

    cf::Options options() {
        cf::Options o;
        o.card = [this] { return cardNow; };
        o.recordFile = record;
        o.storageDir = storage;
        o.now = [this] { return now; };
        o.notice = [this](const std::string& key, const std::string& arg) { notices.push_back(key + " " + arg); };
        o.sleep = [this](int ms) {
            slept += ms;
            if (onSleep) onSleep();
        };
        o.fatNames = 0;
        o.flush = flush;
        o.before = [this](const std::string& what) {
            steps++;
            if (steps != stopAt) return 0;
            stopped = what;
            if (cut) throw PowerCut();
            return stopErrno;
        };
        return o;
    }

    cf::Emulator psp() const {
        cf::Emulator e;
        e.id = "ppsspp";
        e.name = "PPSSPP";
        e.folder = "ppsspp";
        e.items.push_back({storage + "/.config/ppsspp/PSP/SAVEDATA", "PSP/SAVEDATA", "", true, true});
        e.items.push_back({storage + "/.config/ppsspp/PSP/PPSSPP_STATE", "PSP/PPSSPP_STATE", "", true, false});
        return e;
    }

    // Flycast: the whole folder is a link; what an older image put in data/ belongs in the same place.
    cf::Emulator dreamcast() const {
        cf::Emulator e;
        e.id = "flycast";
        e.name = "Flycast";
        e.folder = "flycast";
        e.items.push_back({storage + "/.local/share/flycast/data", "data", "", false, false});
        e.items.push_back({storage + "/.local/share/flycast", "data", "", true, false});
        return e;
    }

    // YabaSanshiro 2: told its folder, no link.
    cf::Emulator saturn() const {
        cf::Emulator e;
        e.id = "yabasanshiro2";
        e.name = "YabaSanshiro 2";
        e.folder = "yabasanshiro2";
        e.items.push_back({storage + "/.config/yabasanshiro2/states", "states", "", false, false});
        e.items.push_back({storage + "/.config/yabasanshiro2", "", "*.ram", false, false});
        return e;
    }

    // SeedlessDS: saves and states side by side in the card's folder itself, as on Android.
    cf::Emulator ds() const {
        cf::Emulator e;
        e.id = "seedlessds";
        e.name = "SeedlessDS";
        e.folder = "seedlessds";
        e.items.push_back({storage + "/.config/seedlessds/user/backup", "", "", true, false});
        e.items.push_back({storage + "/.config/seedlessds/user/savestates", "", "", true, false});
        e.items.push_back({storage + "/.config/seedlessds/system", "system", "", true, false});
        return e;
    }

    // hakuX: the Xbox's hard disk is one save, each save state its own, and the folder of both is a link.
    cf::Emulator xbox() const {
        cf::Emulator e;
        e.id = "hakux";
        e.name = "hakuX";
        e.folder = "hakux";
        e.items.push_back({storage + "/.local/share/hakux/files/native/states", "native/states", "", false, false});
        e.items.push_back({storage + "/.local/share/hakux/files/native", "native", "", true, true});
        return e;
    }

    std::string run(const cf::Emulator& e) { return cf::settle(e, options()); }

    std::map<std::string, std::string> all(const std::string& dir) {
        std::map<std::string, std::string> files;
        walk(dir, "", &files);
        return files;
    }

    // The texts of every save there is, but for what a cut move has under its temporary name.
    std::set<std::string> texts() {
        std::set<std::string> out;
        for (const auto& f : all(storage))
            if (f.first.find(cf::kStagingName) == std::string::npos && f.first.find("card_files.json") == std::string::npos)
                out.insert(f.second);
        return out;
    }

    ScratchDir dir;
    const std::string storage = dir / "storage";
    const std::string id = "AAAA-0001";
    const std::string card = storage + "/" + id;
    const std::string pspCard = card + "/emulator_config/ppsspp";
    const std::string pspLocal = storage + "/.config/ppsspp/PSP";
    const std::string record = storage + "/.config/thimsy/card_files.json";
    nanoplat::Volumes::EmulatorCard cardNow{card, false, false};
    long long now = kNow;
    std::vector<std::string> notices;
    int slept = 0;
    std::function<void()> onSleep;
    int steps = 0, stopAt = -1, stopErrno = EIO;
    std::string stopped;   // the change stopAt was
    bool cut = false;
    bool flush = true;
};

}  // namespace

// ---- The links ----

TEST_F(CardFilesTest, FirstStartMakesTheLinksAndTheCardsFolders) {
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(linkOf(pspLocal + "/SAVEDATA"), pspCard + "/PSP/SAVEDATA");
    EXPECT_EQ(linkOf(pspLocal + "/PPSSPP_STATE"), pspCard + "/PSP/PPSSPP_STATE");
    EXPECT_TRUE(isRealDir(pspCard + "/PSP/SAVEDATA"));
    EXPECT_TRUE(isRealDir(pspCard + "/PSP/PPSSPP_STATE"));
    EXPECT_TRUE(notices.empty());
    EXPECT_FALSE(there(pspCard + "/" + cf::kStagingName));
}

TEST_F(CardFilesTest, NothingIsWrittenOnceAllIsInPlace) {
    run(psp());
    struct stat before, after;
    ASSERT_EQ(stat(record.c_str(), &before), 0);
    steps = 0;
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(steps, 0);
    ASSERT_EQ(stat(record.c_str(), &after), 0);
    EXPECT_EQ(before.st_ino, after.st_ino);
}

TEST_F(CardFilesTest, ALinkToAnotherCardIsTurnedToThisOne) {
    run(psp());
    const std::string other = storage + "/BBBB-0002";
    makeDirs(other);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "first card");
    cardNow.path = other;
    EXPECT_EQ(run(psp()), other + "/emulator_config/ppsspp");
    EXPECT_EQ(linkOf(pspLocal + "/SAVEDATA"), other + "/emulator_config/ppsspp/PSP/SAVEDATA");
    EXPECT_EQ(readFile(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN"), "first card");   // stays with its card
    EXPECT_TRUE(all(other).empty());
}

TEST_F(CardFilesTest, AFolderDeletedOnTheCardIsMadeAgain) {
    run(psp());
    rmdir((pspCard + "/PSP/SAVEDATA").c_str());
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_TRUE(isRealDir(pspCard + "/PSP/SAVEDATA"));
}

TEST_F(CardFilesTest, TheUsersOwnLinkStays) {
    makeDirs(storage + "/elsewhere");
    makeDirs(pspLocal);
    ASSERT_EQ(symlink((storage + "/elsewhere").c_str(), (pspLocal + "/SAVEDATA").c_str()), 0);
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(linkOf(pspLocal + "/SAVEDATA"), storage + "/elsewhere");
    EXPECT_TRUE(isLink(pspLocal + "/PPSSPP_STATE"));
    cardNow = {};
    run(psp());
    EXPECT_EQ(linkOf(pspLocal + "/SAVEDATA"), storage + "/elsewhere");
}

// ---- The move ----

TEST_F(CardFilesTest, OldSavesMoveWithTheirTimes) {
    put(pspLocal + "/SAVEDATA/ULUS10000DATA00/DATA.BIN", "one", kOld - 1000);
    put(pspLocal + "/SAVEDATA/ULUS10000DATA00/ICON0.PNG", "icon", kOld - 1000);
    put(pspLocal + "/PPSSPP_STATE/ULUS10000_1.00_0.ppst", std::string(700 * 1024, 's'), kOld);
    put(pspLocal + "/SYSTEM/ppsspp.ini", "settings");
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{
                                {"PSP/SAVEDATA/ULUS10000DATA00/DATA.BIN", "one"},
                                {"PSP/SAVEDATA/ULUS10000DATA00/ICON0.PNG", "icon"},
                                {"PSP/PPSSPP_STATE/ULUS10000_1.00_0.ppst", std::string(700 * 1024, 's')}}));
    struct stat st;
    ASSERT_EQ(stat((pspCard + "/PSP/SAVEDATA/ULUS10000DATA00/DATA.BIN").c_str(), &st), 0);
    EXPECT_EQ((long long)st.st_mtime, kOld - 1000);
    EXPECT_TRUE(isLink(pspLocal + "/SAVEDATA"));
    EXPECT_FALSE(there(pspLocal + "/SAVEDATA" + cf::kAsideSuffix));
    EXPECT_FALSE(there(pspLocal + "/SAVEDATA" + cf::kGoneSuffix));
    EXPECT_EQ(readFile(pspLocal + "/SYSTEM/ppsspp.ini"), "settings");   // settings stay
    EXPECT_TRUE(notices.empty());
}

TEST_F(CardFilesTest, FlycastsFolderIsAndroidsDataFolder) {
    const std::string local = storage + "/.local/share/flycast";
    put(local + "/vmu_save_A1.bin", "vmu");
    put(local + "/data/dc_boot.bin", "bios");         // where images before this put the BIOS
    put(local + "/textures/T1/a.png", "texture");
    const std::string data = card + "/emulator_config/flycast/data";
    EXPECT_EQ(run(dreamcast()), card + "/emulator_config/flycast");
    EXPECT_EQ(linkOf(local), data);
    EXPECT_EQ(all(data), (std::map<std::string, std::string>{
                             {"vmu_save_A1.bin", "vmu"}, {"dc_boot.bin", "bios"}, {"textures/T1/a.png", "texture"}}));
    // The second start looks at data/ behind the link, which is no old folder of ours.
    put(data + "/data/own.bin", "own");
    EXPECT_EQ(run(dreamcast()), card + "/emulator_config/flycast");
    EXPECT_EQ(readFile(data + "/data/own.bin"), "own");
}

// Before hakuX's first start only the link is made, so its disk never begins on /storage (CU-HAKUX-LINUX-6). A
// dashboard the BIOS installer put on the card is found behind it.
TEST_F(CardFilesTest, HakuxsDiskIsOnTheCardFromTheFirstStart) {
    const std::string native = storage + "/.local/share/hakux/files/native", on = card + "/emulator_config/hakux";
    put(on + "/native/hdd/Partition2/xboxdash.xbe", "dashboard");
    EXPECT_EQ(run(xbox()), on);
    EXPECT_EQ(linkOf(native), on + "/native");
    EXPECT_EQ(readFile(native + "/hdd/Partition2/xboxdash.xbe"), "dashboard");
    steps = 0;
    EXPECT_EQ(run(xbox()), on);
    EXPECT_EQ(steps, 0);
    EXPECT_TRUE(notices.empty());
}

// Played with no card in, and the card has a disk too: the newer disk is used whole, the other is put aside
// whole, and the states of both are there.
TEST_F(CardFilesTest, TwoHakuxDisksAreNeverMixed) {
    const std::string home = storage + "/.local/share/hakux", on = card + "/emulator_config/hakux";
    put(home + "/files/native/hdd/Partition1/UDATA/a.sav", "device", kOld);
    put(home + "/files/native/states/4D530004.1/slot1.hxs", "device state", kOld);
    put(home + "/files/controllers.json", "settings", kOld);
    put(on + "/native/hdd/Partition1/UDATA/b.sav", "card", kOld - 5000);
    put(on + "/native/states/4D530004.1/slot2.hxs", "card state", kOld - 5000);
    EXPECT_EQ(run(xbox()), on);
    std::map<std::string, std::string> now = all(on + "/native");
    EXPECT_EQ(now, (std::map<std::string, std::string>{{"hdd/Partition1/UDATA/a.sav", "device"},
                                                       {"states/4D530004.1/slot1.hxs", "device state"},
                                                       {"states/4D530004.1/slot2.hxs", "card state"}}));
    std::string older;
    for (const auto& f : all(on + "/" + cf::kOlderName)) older += f.second + ";";
    EXPECT_EQ(older, "card;");
    EXPECT_EQ(readFile(home + "/files/controllers.json"), "settings");
    EXPECT_EQ(notices.size(), 1u);
}

// Played with no card in, then a card with nothing on it: the states move first and leave their folder empty, which
// is no second copy of the states now on the card. Nothing is put aside and nobody is told of two saves.
TEST_F(CardFilesTest, HakuxsDiskAndStatesMoveToAnEmptyCardWithNoClash) {
    const std::string home = storage + "/.local/share/hakux", on = card + "/emulator_config/hakux";
    put(home + "/files/native/hdd/Partition1/UDATA/a.sav", "disk");
    put(home + "/files/native/states/4D530004.1/slot1.hxs", "state");
    EXPECT_EQ(run(xbox()), on);
    EXPECT_EQ(linkOf(home + "/files/native"), on + "/native");
    EXPECT_EQ(all(on), (std::map<std::string, std::string>{{"native/hdd/Partition1/UDATA/a.sav", "disk"},
                                                           {"native/states/4D530004.1/slot1.hxs", "state"}}));
    EXPECT_FALSE(there(on + "/" + cf::kOlderName));
    EXPECT_FALSE(there(home + "/files/native" + cf::kAsideSuffix));
    EXPECT_FALSE(there(home + "/files/native" + cf::kGoneSuffix));
    EXPECT_TRUE(notices.empty());
}

TEST_F(CardFilesTest, SeedlessdsSavesAndStatesAreSideBySideAsOnAndroid) {
    const std::string home = storage + "/.config/seedlessds", on = card + "/emulator_config/seedlessds";
    put(home + "/user/backup/Game.dsv", "battery");
    put(home + "/user/savestates/Game.ds1", "state");
    put(home + "/system/nds_bios_arm7.bin", "bios");
    put(home + "/shared_prefs/seedless_config.xml", "settings");
    put(on + "/Android.dsv", "from Android");
    EXPECT_EQ(run(ds()), on);
    EXPECT_EQ(linkOf(home + "/user/backup"), on);
    EXPECT_EQ(linkOf(home + "/user/savestates"), on);
    EXPECT_EQ(all(on), (std::map<std::string, std::string>{{"Game.dsv", "battery"},
                                                           {"Game.ds1", "state"},
                                                           {"system/nds_bios_arm7.bin", "bios"},
                                                           {"Android.dsv", "from Android"}}));
    EXPECT_EQ(readFile(home + "/shared_prefs/seedless_config.xml"), "settings");
    // The next start finds all in place.
    steps = 0;
    EXPECT_EQ(run(ds()), on);
    EXPECT_EQ(steps, 0);
    EXPECT_TRUE(notices.empty());
    // With the card out, real folders again.
    cardNow = {};
    EXPECT_EQ(run(ds()), "");
    EXPECT_TRUE(isRealDir(home + "/user/backup") && isRealDir(home + "/user/savestates") && isRealDir(home + "/system"));
}

TEST_F(CardFilesTest, AProgramToldItsFolderHasOnlyItsSavesMoved) {
    const std::string local = storage + "/.config/yabasanshiro2";
    put(local + "/memory.ram", "backup");
    put(local + "/cart4.ram", "cart");
    put(local + "/states/T-1/a.yss", "state");
    put(local + "/yabasanshiro2.ini", "settings");
    const std::string folder = card + "/emulator_config/yabasanshiro2";
    EXPECT_EQ(run(saturn()), folder);
    EXPECT_EQ(all(folder), (std::map<std::string, std::string>{
                               {"memory.ram", "backup"}, {"cart4.ram", "cart"}, {"states/T-1/a.yss", "state"}}));
    EXPECT_EQ(all(local), (std::map<std::string, std::string>{{"yabasanshiro2.ini", "settings"}}));
}

TEST_F(CardFilesTest, AProgramToldItsFolderKeepsAllOrMovesAll) {
    const std::string local = storage + "/.config/yabasanshiro2";
    put(local + "/memory.ram", "backup");
    put(local + "/states/T-1/a.yss", "state");
    int rooms = 0;
    cf::Options o = options();
    o.before = [&](const std::string& what) { return what == "room" && ++rooms == 2 ? ENOSPC : 0; };
    EXPECT_EQ(cf::settle(saturn(), o), "");   // the states had room, the backup memory had none
    EXPECT_EQ(readFile(local + "/memory.ram"), "backup");
    EXPECT_EQ(readFile(local + "/states/T-1/a.yss"), "state");
    EXPECT_EQ(notices, (std::vector<std::string>{"files_card_full YabaSanshiro 2"}));
    notices.clear();
    EXPECT_NE(run(saturn()), "");   // the states are there twice, the same: no second copy is kept
    EXPECT_TRUE(notices.empty());
    EXPECT_EQ(all(local).size(), 0u);
}

// ---- Two saves of one name ----

TEST_F(CardFilesTest, TheSameSaveOnBothSidesIsNoClash) {
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "same", kOld);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "same", kOld - 5000);
    run(psp());
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{{"PSP/SAVEDATA/ULUS1/DATA.BIN", "same"}}));
    EXPECT_TRUE(notices.empty());
}

TEST_F(CardFilesTest, TheNewerSaveIsUsedAndTheOlderKept) {
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device, newer", kOld);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "card, older", kOld - 5000);
    put(pspLocal + "/PPSSPP_STATE/a.ppst", "device, older", kOld - 5000);
    put(pspCard + "/PSP/PPSSPP_STATE/a.ppst", "card, newer", kOld);
    EXPECT_EQ(run(psp()), pspCard);
    const std::string older = std::string(cf::kOlderName) + "/2027-01-15/";
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{
                                {"PSP/SAVEDATA/ULUS1/DATA.BIN", "device, newer"},
                                {older + "PSP/SAVEDATA/ULUS1/DATA.BIN", "card, older"},
                                {"PSP/PPSSPP_STATE/a.ppst", "card, newer"},
                                {older + "PSP/PPSSPP_STATE/a.ppst", "device, older"}}));
    EXPECT_EQ(notices, (std::vector<std::string>{"files_two_copies PPSSPP"}));
    EXPECT_TRUE(isLink(pspLocal + "/SAVEDATA"));
}

TEST_F(CardFilesTest, APspSaveIsNeverMixedFromTwo) {
    // The device has the newer DATA.BIN, the card a file the device's save does not have.
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device", kOld);
    put(pspLocal + "/SAVEDATA/ULUS1/PARAM.SFO", "same", kOld - 9000);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "card", kOld - 5000);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/PARAM.SFO", "same", kOld - 9000);
    put(pspCard + "/PSP/SAVEDATA/ULUS1/SECOND.BIN", "card", kOld - 5000);
    run(psp());
    const std::string older = std::string(cf::kOlderName) + "/2027-01-15/PSP/SAVEDATA/ULUS1/";
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{
                                {"PSP/SAVEDATA/ULUS1/DATA.BIN", "device"},
                                {"PSP/SAVEDATA/ULUS1/PARAM.SFO", "same"},
                                {older + "DATA.BIN", "card"},
                                {older + "PARAM.SFO", "same"},
                                {older + "SECOND.BIN", "card"}}));
}

TEST_F(CardFilesTest, WithNoClockTheCardsSaveIsUsed) {
    put(pspLocal + "/PPSSPP_STATE/a.ppst", "device", 1000);   // written before the clock was set
    put(pspCard + "/PSP/PPSSPP_STATE/a.ppst", "card", kOld - 5000);
    now = 1000;
    run(psp());
    EXPECT_EQ(readFile(pspCard + "/PSP/PPSSPP_STATE/a.ppst"), "card");
    EXPECT_EQ(readFile(pspCard + "/" + cf::kOlderName + "/no-date/PSP/PPSSPP_STATE/a.ppst"), "device");
}

TEST_F(CardFilesTest, WhichSaveIsNewer) {
    EXPECT_TRUE(cf::localIsNewer(kOld, kOld - 3, kNow));
    EXPECT_FALSE(cf::localIsNewer(kOld, kOld - 2, kNow));       // FAT's two seconds
    EXPECT_FALSE(cf::localIsNewer(kOld - 3, kOld, kNow));
    EXPECT_FALSE(cf::localIsNewer(1000, 400000000, kNow));      // the device's clock was not set
    EXPECT_FALSE(cf::localIsNewer(kNow + 100000, kOld, kNow));  // from the future
    EXPECT_FALSE(cf::localIsNewer(kOld, 0, kNow));              // the card's time is none
    EXPECT_FALSE(cf::localIsNewer(kOld, kNow + 100000, kNow));
    EXPECT_TRUE(cf::localIsNewer(kOld, 1000000000, kNow));      // an old Android save
}

TEST_F(CardFilesTest, OlderSavesOfOneDayGetNamesOfTheirOwn) {
    for (const char* text : {"first", "second", "third"}) {
        put(pspLocal + "/PPSSPP_STATE/a.ppst", text, kOld - 5000);
        if (!there(pspCard + "/PSP/PPSSPP_STATE/a.ppst")) put(pspCard + "/PSP/PPSSPP_STATE/a.ppst", "card", kOld);
        run(psp());
        unlink((pspLocal + "/PPSSPP_STATE").c_str());   // as if the card had been away
    }
    const std::string older = pspCard + "/" + cf::kOlderName + "/2027-01-15/PSP/PPSSPP_STATE/a.ppst";
    EXPECT_EQ(readFile(older), "first");
    EXPECT_EQ(readFile(older + " (2)"), "second");
    EXPECT_EQ(readFile(older + " (3)"), "third");
}

// ---- No card, a full one, one that fails ----

TEST_F(CardFilesTest, WithoutACardTheEmulatorGetsRealFoldersAndTheUserIsToldOnce) {
    run(psp());
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "card", kOld - 5000);
    cardNow = {};
    EXPECT_EQ(run(psp()), "");
    EXPECT_TRUE(isRealDir(pspLocal + "/SAVEDATA"));
    EXPECT_TRUE(isRealDir(pspLocal + "/PPSSPP_STATE"));
    EXPECT_EQ(run(psp()), "");
    EXPECT_EQ(notices, (std::vector<std::string>{"files_on_device PPSSPP"}));
    // What was saved meanwhile goes to the card when it is back, and the next time without it is told again.
    put(pspLocal + "/SAVEDATA/ULUS2/DATA.BIN", "meanwhile");
    cardNow.path = card;
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{{"PSP/SAVEDATA/ULUS1/DATA.BIN", "card"},
                                                                {"PSP/SAVEDATA/ULUS2/DATA.BIN", "meanwhile"}}));
    cardNow = {};
    run(psp());
    EXPECT_EQ(notices.size(), 2u);
}

TEST_F(CardFilesTest, ADeviceThatNeverHadACardIsToldNothing) {
    cardNow = {};
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device");
    EXPECT_EQ(run(psp()), "");
    EXPECT_TRUE(notices.empty());
    EXPECT_EQ(readFile(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), "device");
    EXPECT_FALSE(there(record));
}

TEST_F(CardFilesTest, AReadOnlyCardIsToldOnceAndTheSavesStay) {
    cardNow = {"", false, true};
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device");
    EXPECT_EQ(run(psp()), "");
    EXPECT_EQ(run(psp()), "");
    EXPECT_EQ(notices, (std::vector<std::string>{"files_on_device PPSSPP"}));
    EXPECT_EQ(readFile(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), "device");
}

TEST_F(CardFilesTest, AFullCardMovesNothingAndIsTriedAgain) {
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device");
    cf::Options o = options();
    o.before = [](const std::string& what) { return what == "room" ? ENOSPC : 0; };
    EXPECT_EQ(cf::settle(psp(), o), "");
    EXPECT_EQ(cf::settle(psp(), o), "");
    EXPECT_EQ(notices, (std::vector<std::string>{"files_card_full PPSSPP"}));
    EXPECT_EQ(readFile(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), "device");
    EXPECT_TRUE(isRealDir(pspLocal + "/PPSSPP_STATE"));   // no link to a card with no room
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(readFile(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN"), "device");
    EXPECT_EQ(notices.size(), 1u);
}

TEST_F(CardFilesTest, AFullCardsSavesAreUsedByADeviceThatHasNone) {
    put(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN", "card");
    makeDirs(pspLocal + "/SAVEDATA");   // the emulator makes its folders itself
    cf::Options o = options();
    o.before = [](const std::string& what) { return what == "room" ? ENOSPC : 0; };
    EXPECT_EQ(cf::settle(psp(), o), "");   // the states have no room
    EXPECT_EQ(readFile(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), "card");
    EXPECT_TRUE(isRealDir(pspLocal + "/PPSSPP_STATE"));
    EXPECT_EQ(notices, (std::vector<std::string>{"files_card_full PPSSPP"}));
}

TEST_F(CardFilesTest, TheCardIsNotedThoughOneFolderStaysOnTheDevice) {
    put(pspLocal + "/PPSSPP_STATE/a.ppst", "state");
    cf::Options o = options();
    o.before = [](const std::string& what) { return what == "write" ? EIO : 0; };
    EXPECT_EQ(cf::settle(psp(), o), "");
    ASSERT_TRUE(isLink(pspLocal + "/SAVEDATA"));
    // At the next boot the card is late: the saves behind that link are waited for.
    cardNow = {"", true, false};
    onSleep = [&] { cardNow = {card, false, false}; };
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(slept, 100);
}

TEST_F(CardFilesTest, AnotherCardThatIsInFirstDoesNotGetTheSaves) {
    run(psp());
    const std::string other = storage + "/BBBB-0002";
    makeDirs(other);
    cardNow = {other, true, false};   // the boot card's games drive is still being checked
    onSleep = [&] {
        if (slept >= 300) cardNow = {card, false, false};
    };
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(slept, 300);
    EXPECT_FALSE(there(other + "/emulator_config"));
    // One put in for good, with nothing else on its way, is used at once.
    cardNow = {other, false, false};
    EXPECT_EQ(run(psp()), other + "/emulator_config/ppsspp");
    EXPECT_EQ(slept, 300);
}

TEST_F(CardFilesTest, ACardStillBeingCheckedIsWaitedForWhenTheSavesAreOnOne) {
    run(psp());
    cardNow = {"", true, false};
    onSleep = [&] {
        if (slept >= 500) cardNow = {card, false, false};
    };
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(slept, 500);
    EXPECT_TRUE(notices.empty());
}

TEST_F(CardFilesTest, TheWaitEndsAndADeviceWithNoCardNeverWaits) {
    cardNow = {"", true, false};
    EXPECT_EQ(run(psp()), "");
    EXPECT_EQ(slept, 0);
    cardNow = {card, false, false};
    run(psp());
    cardNow = {"", true, false};
    EXPECT_EQ(run(psp()), "");
    EXPECT_EQ(slept, 10000);
}

// ---- What a game may have planted ----

TEST_F(CardFilesTest, ALinkAmongTheSavesIsNeitherFollowedNorDeleted) {
    put(storage + "/.config/secret", "secret");
    put(pspLocal + "/PPSSPP_STATE/a.ppst", "state");
    ASSERT_EQ(symlink((storage + "/.config/secret").c_str(), (pspLocal + "/PPSSPP_STATE/b.ppst").c_str()), 0);
    makeDirs(storage + "/.config/private");
    put(storage + "/.config/private/key", "key");
    ASSERT_EQ(symlink((storage + "/.config/private").c_str(), (pspLocal + "/PPSSPP_STATE/dir").c_str()), 0);
    EXPECT_EQ(run(psp()), pspCard);
    EXPECT_EQ(all(card), (std::map<std::string, std::string>{{"emulator_config/ppsspp/PSP/PPSSPP_STATE/a.ppst", "state"}}));
    EXPECT_EQ(readFile(storage + "/.config/secret"), "secret");
    EXPECT_EQ(readFile(storage + "/.config/private/key"), "key");
    EXPECT_TRUE(isLink(pspLocal + "/PPSSPP_STATE" + cf::kGoneSuffix + "/b.ppst"));
    EXPECT_EQ(run(psp()), pspCard);   // and it holds nothing up
}

TEST_F(CardFilesTest, ALinkOnTheCardIsNotWrittenThrough) {
    // An ext4 card can hold links.
    makeDirs(storage + "/.config/private");
    makeDirs(pspCard + "/PSP");
    ASSERT_EQ(symlink((storage + "/.config/private").c_str(), (pspCard + "/PSP/SAVEDATA").c_str()), 0);
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device");
    EXPECT_EQ(run(psp()), "");
    EXPECT_TRUE(all(storage + "/.config/private").empty());
    EXPECT_EQ(readFile(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), "device");
}

TEST_F(CardFilesTest, AnEmulatorsFolderBehindALinkIsLeftAlone) {
    makeDirs(storage + "/elsewhere/PSP");
    put(storage + "/elsewhere/PSP/SAVEDATA/ULUS1/DATA.BIN", "theirs");
    ASSERT_EQ(symlink((storage + "/elsewhere").c_str(), (storage + "/.config/ppsspp").c_str()), 0);
    run(psp());
    EXPECT_EQ(readFile(storage + "/elsewhere/PSP/SAVEDATA/ULUS1/DATA.BIN"), "theirs");
    EXPECT_TRUE(isRealDir(storage + "/elsewhere/PSP/SAVEDATA"));
}

// ---- Names a card refuses ----

TEST_F(CardFilesTest, NamesExfatRefusesAreChanged) {
    EXPECT_EQ(cf::cardName("a:b?.state"), "a_b_.state");
    EXPECT_EQ(cf::cardName("plain name (1).bin"), "plain name (1).bin");
    put(pspLocal + "/PPSSPP_STATE/a:b.ppst", "one");
    put(pspLocal + "/SAVEDATA/UL:1/DATA?.BIN", "two");
    cf::Options o = options();
    o.fatNames = 1;
    EXPECT_EQ(cf::settle(psp(), o), pspCard);
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{{"PSP/PPSSPP_STATE/a_b.ppst", "one"},
                                                                {"PSP/SAVEDATA/UL_1/DATA_.BIN", "two"}}));
}

TEST_F(CardFilesTest, TwoNamesThatAreOneOnTheCardAreBothKept) {
    put(pspLocal + "/PPSSPP_STATE/a:b.ppst", "one", kOld);
    put(pspLocal + "/PPSSPP_STATE/a?b.ppst", "two", kOld - 5000);
    cf::Options o = options();
    o.fatNames = 1;
    EXPECT_EQ(cf::settle(psp(), o), pspCard);
    EXPECT_EQ(readFile(pspCard + "/PSP/PPSSPP_STATE/a_b.ppst"), "one");
    EXPECT_EQ(readFile(pspCard + "/" + cf::kOlderName + "/2027-01-15/PSP/PPSSPP_STATE/a_b.ppst"), "two");
}

TEST_F(CardFilesTest, NamesTheKernelWouldRefuseOrCut) {
    EXPECT_EQ(cf::cardName("save."), "save_");
    EXPECT_EQ(cf::cardName("..."), "___");
    EXPECT_EQ(cf::cardName("Pok\xC3\xA9mon \xE3\x83\x9D \xF0\x9F\x8E\xAE.sav"), "Pok\xC3\xA9mon \xE3\x83\x9D \xF0\x9F\x8E\xAE.sav");
    EXPECT_EQ(cf::cardName("Pok\xE9mon.sav"), "Pok_mon.sav");                    // Latin-1
    EXPECT_EQ(cf::cardName("a\xC0\x80" "b\xED\xA0\x80" "c\xF4\x90\x80\x80"), "a__b___c____");   // no characters
    EXPECT_EQ(cf::cardName("cut\xE3\x83"), "cut__");
    put(pspLocal + "/PPSSPP_STATE/Pok\xE9mon.ppst", "one");
    cf::Options o = options();
    o.fatNames = 1;
    EXPECT_EQ(cf::settle(psp(), o), pspCard);
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{{"PSP/PPSSPP_STATE/Pok_mon.ppst", "one"}}));
}

TEST_F(CardFilesTest, OneSaveWithNamesThatAreOneOnTheCardKeepsAll) {
    put(pspLocal + "/SAVEDATA/ULUS1/a:b", "one");
    put(pspLocal + "/SAVEDATA/ULUS1/a?b", "two");
    put(pspLocal + "/SAVEDATA/ULUS1/d:/x", "three");
    put(pspLocal + "/SAVEDATA/ULUS1/d?/x", "four");
    cf::Options o = options();
    o.fatNames = 1;
    EXPECT_EQ(cf::settle(psp(), o), pspCard);   // and it does not keep the others from the card for good
    EXPECT_EQ(all(pspCard), (std::map<std::string, std::string>{{"PSP/SAVEDATA/ULUS1/a_b", "one"},
                                                                {"PSP/SAVEDATA/ULUS1/a_b (2)", "two"},
                                                                {"PSP/SAVEDATA/ULUS1/d_/x", "three"},
                                                                {"PSP/SAVEDATA/ULUS1/d_/x (2)", "four"}}));
    EXPECT_TRUE(all(pspLocal).empty());
}

TEST_F(CardFilesTest, ManyFilesGoWithOneFlush) {
    for (int i = 0; i < 3000; i++) put(pspLocal + "/SAVEDATA/ULUS1/t" + std::to_string(i) + ".png", std::to_string(i));
    int flushes = 0;
    cf::Options o = options();
    o.before = [&](const std::string& what) {
        flushes += what == "flush" || what == "flush-card";
        return 0;
    };
    EXPECT_EQ(cf::settle(psp(), o), pspCard);
    EXPECT_EQ(flushes, 2);
    EXPECT_EQ(all(pspCard).size(), 3000u);
    EXPECT_EQ(readFile(pspCard + "/PSP/SAVEDATA/ULUS1/t2999.png"), "2999");
    EXPECT_TRUE(all(pspLocal).empty());
}

// ---- Asked while a copy of the emulator is open ----

TEST_F(CardFilesTest, CurrentSaysWhereTheFilesAreAndMovesNothing) {
    put(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN", "device");
    EXPECT_EQ(cf::current(psp(), options()), "");
    EXPECT_TRUE(isRealDir(pspLocal + "/SAVEDATA"));
    run(psp());
    EXPECT_EQ(cf::current(psp(), options()), pspCard);
    cardNow = {};
    EXPECT_EQ(cf::current(psp(), options()), "");
}

TEST_F(CardFilesTest, AnEmulatorWithNoListOnlyLearnsItsFolder) {
    cf::Emulator joey;
    joey.id = "joey64";
    joey.folder = "joey64";
    EXPECT_EQ(run(joey), card + "/emulator_config/joey64");
    EXPECT_TRUE(all(card).empty());
    EXPECT_FALSE(there(record));
    cardNow = {};
    EXPECT_EQ(run(joey), "");
}

// ---- A power cut, or an error, before every change ----

namespace {

// Saves of every kind of case at once: alone on one side, the same on both, newer here, newer there.
void saves(const std::string& local, const std::string& card) {
    put(local + "/SAVEDATA/ULUS1/DATA.BIN", "alone", kOld);
    put(local + "/SAVEDATA/ULUS1/ICON0.PNG", "alone icon", kOld);
    put(local + "/SAVEDATA/ULUS2/DATA.BIN", "both", kOld);
    put(card + "/PSP/SAVEDATA/ULUS2/DATA.BIN", "both", kOld);
    put(local + "/SAVEDATA/ULUS3/DATA.BIN", "device newer", kOld);
    put(card + "/PSP/SAVEDATA/ULUS3/DATA.BIN", "card older", kOld - 5000);
    put(local + "/PPSSPP_STATE/a.ppst", "device older", kOld - 5000);
    put(card + "/PSP/PPSSPP_STATE/a.ppst", "card newer", kOld);
    put(card + "/PSP/PPSSPP_STATE/b.ppst", "card alone", kOld);
}

const std::set<std::string> kTexts = {"alone", "alone icon", "both", "device newer", "card older",
                                      "device older", "card newer", "card alone"};

}  // namespace

class CardFilesStopTest : public CardFilesTest {
 protected:
    // Everything from the start, in this fixture's folders.
    void begin() {
        compat_test::removeTree(storage);
        SetUp();
        saves(pspLocal, pspCard);
        flush = false;
        cardNow = {card, false, false};
        notices.clear();
        steps = 0;
        stopAt = -1;
    }

    void allIsWell(int k) {
        EXPECT_EQ(run(psp()), pspCard) << "stopped before change " << k;
        const std::map<std::string, std::string> files = all(pspCard);
        const std::string older = std::string(cf::kOlderName) + "/2027-01-15/";
        EXPECT_EQ(files, (std::map<std::string, std::string>{
                             {"PSP/SAVEDATA/ULUS1/DATA.BIN", "alone"},
                             {"PSP/SAVEDATA/ULUS1/ICON0.PNG", "alone icon"},
                             {"PSP/SAVEDATA/ULUS2/DATA.BIN", "both"},
                             {"PSP/SAVEDATA/ULUS3/DATA.BIN", "device newer"},
                             {older + "PSP/SAVEDATA/ULUS3/DATA.BIN", "card older"},
                             {"PSP/PPSSPP_STATE/a.ppst", "card newer"},
                             {older + "PSP/PPSSPP_STATE/a.ppst", "device older"},
                             {"PSP/PPSSPP_STATE/b.ppst", "card alone"}}))
            << "stopped before change " << k;
        EXPECT_TRUE(isLink(pspLocal + "/SAVEDATA"));
        EXPECT_TRUE(isLink(pspLocal + "/PPSSPP_STATE"));
        EXPECT_TRUE(all(pspLocal).empty()) << "stopped before change " << k;
        EXPECT_FALSE(there(pspCard + "/" + cf::kStagingName));
        for (const char* suffix : {cf::kAsideSuffix, cf::kGoneSuffix})
            EXPECT_FALSE(there(pspLocal + "/SAVEDATA" + suffix)) << "stopped before change " << k;
    }

    bool isCut() {
        try {
            run(psp());
        } catch (const PowerCut&) {
            return true;
        }
        return false;
    }

    // How many changes the whole move makes.
    int changes() {
        begin();
        run(psp());
        return steps;
    }
};

TEST_F(CardFilesStopTest, APowerCutAnywhereLosesNothing) {
    const int n = changes();
    ASSERT_GT(n, 25);
    for (int k = 1; k <= n; k++) {
        begin();
        cut = true;
        stopAt = k;
        EXPECT_TRUE(isCut()) << k;
        cut = false;
        stopAt = -1;
        EXPECT_EQ(texts(), kTexts) << "cut before change " << k;
        allIsWell(k);
    }
}

TEST_F(CardFilesStopTest, APowerCutWithTheCardGoneAfterItLeavesTheDevicesSaves) {
    const int n = changes();
    for (int k = 1; k <= n; k++) {
        begin();
        cut = true;
        stopAt = k;
        EXPECT_TRUE(isCut()) << k;
        cut = false;
        stopAt = -1;
        cardNow = {};
        EXPECT_EQ(run(psp()), "") << k;
        // Real folders the emulator can save in, whatever stood there.
        EXPECT_TRUE(isRealDir(pspLocal + "/SAVEDATA")) << k;
        EXPECT_TRUE(isRealDir(pspLocal + "/PPSSPP_STATE")) << k;
        // A save there is whole: never one that was half deleted when the power went.
        EXPECT_EQ(there(pspLocal + "/SAVEDATA/ULUS1/DATA.BIN"), there(pspLocal + "/SAVEDATA/ULUS1/ICON0.PNG")) << k;
        cardNow = {card, false, false};
        allIsWell(k);
    }
}

// The card is changed after the power cut: what the deletion had left of a save is no save for the other one.
TEST_F(CardFilesStopTest, APowerCutAndThenAnotherCardNeverUsesHalfASave) {
    const std::string other = storage + "/BBBB-0002", there2 = other + "/emulator_config/ppsspp";
    const int n = changes();
    int halves = 0;
    for (int k = 1; k <= n; k++) {
        begin();
        cut = true;
        stopAt = k;
        EXPECT_TRUE(isCut()) << k;
        cut = false;
        stopAt = -1;
        halves += there(pspLocal + "/SAVEDATA" + cf::kGoneSuffix + "/ULUS1/ICON0.PNG") &&
                  !there(pspLocal + "/SAVEDATA" + cf::kGoneSuffix + "/ULUS1/DATA.BIN");
        makeDirs(other);
        put(there2 + "/PSP/SAVEDATA/ULUS3/DATA.BIN", "other card", kOld - 100000);
        cardNow = {other, false, false};
        EXPECT_EQ(run(psp()), there2) << k;
        EXPECT_EQ(there(there2 + "/PSP/SAVEDATA/ULUS1/DATA.BIN"), there(there2 + "/PSP/SAVEDATA/ULUS1/ICON0.PNG")) << k;
        std::set<std::string> want = kTexts;
        want.insert("other card");
        EXPECT_EQ(texts(), want) << k;
        // The first card has what it had, or all of the device's.
        cardNow = {card, false, false};
        EXPECT_EQ(run(psp()), pspCard) << k;
        EXPECT_EQ(there(pspCard + "/PSP/SAVEDATA/ULUS1/DATA.BIN"), there(pspCard + "/PSP/SAVEDATA/ULUS1/ICON0.PNG")) << k;
        EXPECT_EQ(texts(), want) << k;
    }
    EXPECT_GT(halves, 0);   // the case this is for did come up
}

TEST_F(CardFilesStopTest, AnErrorAnywhereLosesNothingAndTheNextStartEndsIt) {
    const int n = changes();
    for (int error : {EIO, ENOSPC, EROFS}) {
        for (int k = 1; k <= n; k++) {
            begin();
            stopAt = k;
            stopErrno = error;
            const std::string folder = run(psp());
            EXPECT_EQ(texts(), kTexts) << "error before change " << k;
            // Whatever failed, the emulator can reach its saves: the card's, or the device's own.
            for (const char* f : {"/SAVEDATA/ULUS1/DATA.BIN", "/PPSSPP_STATE/a.ppst"})
                EXPECT_FALSE(readFile(pspLocal + f).empty()) << f << ", error before change " << k;
            if (folder.empty()) {
                ASSERT_FALSE(notices.empty()) << k;
                // A copy that reads back wrong is a bad card, whatever the error.
                const bool full = error == ENOSPC ? stopped != "compare" : stopped == "room";
                EXPECT_EQ(notices[0], full ? "files_card_full PPSSPP" : "files_on_device PPSSPP") << k << " " << stopped;
            }
            stopAt = -1;
            allIsWell(k);
        }
    }
}
