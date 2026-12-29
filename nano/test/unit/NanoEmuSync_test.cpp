#include <gtest/gtest.h>

#include <algorithm>
#include <set>

#include "NanoEmuSync.h"

using namespace android;
using emusync::Act;

TEST(EmuSync, NeverSyncedTheCardWins) {
    EXPECT_EQ(emusync::decide(false, -1, -1, 100, 200), Act::ToApp);    // a reinstall: the card's settings
    EXPECT_EQ(emusync::decide(false, -1, -1, -1, 200), Act::ToApp);
    EXPECT_EQ(emusync::decide(false, -1, -1, 100, -1), Act::ToCard);    // a card new to them: the app's go there
    EXPECT_EQ(emusync::decide(false, -1, -1, -1, -1), Act::None);
}

TEST(EmuSync, ACardNewToThisDeviceCanTakeItsSettings) {
    EXPECT_EQ(emusync::decide(false, -1, -1, 100, 200, true), Act::ToCard);
    EXPECT_EQ(emusync::decide(false, -1, -1, -1, 200, true), Act::ToApp);   // what this device lacks still comes
    EXPECT_EQ(emusync::decide(false, -1, -1, 100, 100, true), Act::None);
    EXPECT_EQ(emusync::decide(true, 100, 200, 100, 300, true), Act::ToApp);  // once synced, as always
}

TEST(EmuSync, WhatChangedGoesAcross) {
    EXPECT_EQ(emusync::decide(true, 100, 200, 100, 200), Act::None);
    EXPECT_EQ(emusync::decide(true, 100, 200, 100, 300), Act::ToApp);   // edited on the card
    EXPECT_EQ(emusync::decide(true, 100, 200, 150, 200), Act::ToCard);  // changed in the emulator
    EXPECT_EQ(emusync::decide(true, 100, 200, 150, 300), Act::ToApp);   // both: the card wins
}

TEST(EmuSync, DeletionsGoAcross) {
    EXPECT_EQ(emusync::decide(true, 100, 200, 100, -1), Act::DeleteApp);    // deleted on the card
    EXPECT_EQ(emusync::decide(true, 100, 200, -1, 200), Act::DeleteCard);   // deleted by the emulator
    EXPECT_EQ(emusync::decide(true, 100, 200, 150, -1), Act::ToCard);       // deleted on the card, changed here: kept, back there
    EXPECT_EQ(emusync::decide(true, 100, 200, -1, 300), Act::ToApp);        // deleted here, edited on the card
    EXPECT_EQ(emusync::decide(true, 100, 200, -1, -1), Act::None);          // gone from both
}

TEST(EmuSync, BaseRoundTrips) {
    emusync::Base b;
    b[emusync::baseKey("1234-ABCD", "scummvm", "files/scummvm.ini")] = {123456789012345LL, -1, 0};
    b[emusync::baseKey("1234-ABCD", "retroarch", "autoconfig/android/Xbox One.cfg")] = {1, 2, 18446744073709551615ULL};
    EXPECT_EQ(emusync::baseLoad(emusync::baseSave(b)), b);
    EXPECT_TRUE(emusync::baseLoad("garbage\nno\ttabs-enough\n").empty());
    EXPECT_TRUE(emusync::baseLoad("a\t1\t2\n").empty());   // the card copy's hash is part of every line
}

TEST(EmuSync, Paths) {
    for (const auto& it : emusync::items()) {
        if (std::string(it.rel) == "config.yml") {
            EXPECT_EQ(emusync::appPath(it), "/data/media/0/Android/data/org.vita3k.emulator/files/config.yml");
            EXPECT_EQ(emusync::cardPath("/storage/1234-ABCD", it),
                      "/storage/1234-ABCD/emulator_config/vita3k/app/external/config.yml");
        }
        if (std::string(it.rel) == "files/scummvm.ini") {
            EXPECT_EQ(emusync::appPath(it), "/data/data/org.scummvm.scummvm/files/scummvm.ini");
            EXPECT_EQ(emusync::cardPath("/storage/1234-ABCD", it),
                      "/storage/1234-ABCD/emulator_config/scummvm/app/files/scummvm.ini");
        }
    }
}

// GAMMAOS (Thimsy): Nano's links to a card name its own mount when the emulators can write there.
TEST(EmuSync, CardPathForms) {
    const std::string id = "00000000-0000-0000-0000-000000000001";   // the Cube's card
    EXPECT_EQ(id, emusync::cardVolume("/storage/" + id + "/emulator_config/hakux/native"));
    EXPECT_EQ(id, emusync::cardVolume("/mnt/media_rw/" + id + "/emulator_config/hakux/native"));
    EXPECT_EQ("1A2B-3C4D", emusync::cardVolume("/storage/1A2B-3C4D"));
    EXPECT_EQ("", emusync::cardVolume("/storage/emulated/0/emulator_config"));
    EXPECT_EQ("", emusync::cardVolume("/storage/self/primary"));
    EXPECT_EQ("", emusync::cardVolume("/mnt/media_rw/odd_vol/emulator_config"));
    EXPECT_EQ("", emusync::cardVolume("/data/media/0/emulator_config"));
    EXPECT_EQ("", emusync::cardVolume("/storage/1A2B-3C4Dx/emulator_config"));

    EXPECT_EQ("/storage/1A2B-3C4D/emulator_config/dolphin/GC",
              emusync::storageForm("/mnt/media_rw/1A2B-3C4D/emulator_config/dolphin/GC"));
    EXPECT_EQ("/storage/1A2B-3C4D", emusync::storageForm("/mnt/media_rw/1A2B-3C4D"));
    EXPECT_EQ("/storage/1A2B-3C4D/x", emusync::storageForm("/storage/1A2B-3C4D/x"));
    EXPECT_EQ("/mnt/media_rw/odd_vol/x", emusync::storageForm("/mnt/media_rw/odd_vol/x"));
    EXPECT_EQ("/data/media/0/x", emusync::storageForm("/data/media/0/x"));

    EXPECT_EQ("/mnt/media_rw/1A2B-3C4D/emulator_config/hakux/native",
              emusync::linkForm("/storage/1A2B-3C4D/emulator_config/hakux/native", true));
    EXPECT_EQ("/mnt/media_rw/1A2B-3C4D/emulator_config/hakux/native",
              emusync::linkForm("/mnt/media_rw/1A2B-3C4D/emulator_config/hakux/native", true));
    EXPECT_EQ("/storage/1A2B-3C4D/emulator_config/hakux/native",
              emusync::linkForm("/mnt/media_rw/1A2B-3C4D/emulator_config/hakux/native", false));
    EXPECT_EQ("/storage/1A2B-3C4D/emulator_config/hakux/native",
              emusync::linkForm("/storage/1A2B-3C4D/emulator_config/hakux/native", false));
    EXPECT_EQ("/storage/emulated/0/x", emusync::linkForm("/storage/emulated/0/x", true));   // internal storage: as it is
    EXPECT_EQ("/data/data/a/x", emusync::linkForm("/data/data/a/x", true));
}

// Per package (review44 round 2): a hakuX or Dolphin system_server gives no card groups (an update
// signed with another key, owner decision rr1-16) would get EACCES at the card's own mount, with no
// fallback to FUSE, so its links name /storage/<id>, on a card that allows the direct form too.
TEST(EmuSync, LinkFormPerPackage) {
    const std::string st = "/storage/1A2B-3C4D/emulator_config/hakux/native";
    const std::string rw = "/mnt/media_rw/1A2B-3C4D/emulator_config/hakux/native";
    EXPECT_EQ(1, emusync::cardGroupsFrom("1"));
    EXPECT_EQ(0, emusync::cardGroupsFrom("0"));
    EXPECT_EQ(-1, emusync::cardGroupsFrom(""));
    EXPECT_EQ(-1, emusync::cardGroupsFrom("yes"));
    EXPECT_EQ(std::string("sys.gammaos.card_groups."), emusync::kCardGroupsProp);
    // The shipped, signature-matched app on a card that allows it: the card's own mount.
    EXPECT_EQ(rw, emusync::linkFormFor(st, true, 1));
    EXPECT_EQ(rw, emusync::linkFormFor(rw, true, 1, st));
    // Without the groups: /storage, a link there already rewritten.
    EXPECT_EQ(st, emusync::linkFormFor(st, true, 0));
    EXPECT_EQ(st, emusync::linkFormFor(rw, true, 0, rw));
    // A card that does not allow it: /storage whatever the package.
    EXPECT_EQ(st, emusync::linkFormFor(rw, false, 1, rw));
    // Not published yet (before the sweep after boot): a link there keeps its form, a new one /storage.
    EXPECT_EQ(rw, emusync::linkFormFor(st, true, -1, rw));
    EXPECT_EQ(st, emusync::linkFormFor(rw, true, -1, st));
    EXPECT_EQ(st, emusync::linkFormFor(rw, true, -1));
    EXPECT_EQ(st, emusync::linkFormFor(rw, false, -1, rw));   // the card no longer allows it
    EXPECT_EQ("/data/data/a/x", emusync::linkFormFor("/data/data/a/x", true, 1));
}

// A link to the card's own mount of a card that is out names this card's own mount.
TEST(EmuSync, ALinkToACardThatIsOutInEitherForm) {
    auto absent = [](const std::string& v) { return v == "AAAA-1111"; };
    EXPECT_EQ("/mnt/media_rw/BBBB-2222/emulator_config/hakux/native",
              emusync::repoint("/mnt/media_rw/AAAA-1111/emulator_config/hakux/native", "BBBB-2222", absent));
    EXPECT_EQ("/storage/BBBB-2222/emulator_config/hakux/native",
              emusync::repoint("/storage/AAAA-1111/emulator_config/hakux/native", "BBBB-2222", absent));
}

TEST(EmuSync, EveryShippedEmulatorKeepsItsAppSettings) {
    std::set<std::string> emus;
    for (const auto& it : emusync::items()) emus.insert(it.emu);
    for (const char* e : {"retroarch", "ppsspp", "m64plus", "dolphin", "armsx2", "scummvm", "vita3k", "azahar",
                          "watermelonds", "seedlessds", "hakux", "joey64"})
        EXPECT_TRUE(emus.count(e)) << e;
}

TEST(EmuSync, LeftoversAreNotSynced) {
    EXPECT_TRUE(emusync::skipFile("prefs.xml.bak"));
    EXPECT_TRUE(emusync::skipFile("prefs.xml.nanotmp"));
    EXPECT_TRUE(emusync::skipFile(".hidden"));
    EXPECT_TRUE(emusync::skipFile("x.tmp"));
    EXPECT_TRUE(emusync::skipFile("com.google.android.gms.appid.xml"));
    EXPECT_TRUE(emusync::skipFile("WebViewChromiumPrefs.xml"));
    EXPECT_TRUE(emusync::skipFile("FirebaseHeartBeatW0RFRkFVTFRd+MTo1.xml"));
    EXPECT_FALSE(emusync::skipFile("org.ppsspp.ppsspp_preferences.xml"));
    EXPECT_FALSE(emusync::skipFile("keymap.xml"));
    EXPECT_FALSE(emusync::skipFile("Xbox One Controller.cfg"));
}

TEST(EmuSync, VolumeIds) {
    EXPECT_TRUE(emusync::isVolumeId("1A2B-3C4D"));
    EXPECT_TRUE(emusync::isVolumeId("0123456789abcdef0123456789ABCDEF"));
    EXPECT_TRUE(emusync::isVolumeId("01D7A5B2C3E4F506"));   // NTFS
    EXPECT_FALSE(emusync::isVolumeId("01D7A5B2C3E4F50G"));
    EXPECT_FALSE(emusync::isVolumeId("emulated"));
    EXPECT_FALSE(emusync::isVolumeId("primary"));
    EXPECT_FALSE(emusync::isVolumeId("1A2B3C4D"));
    EXPECT_FALSE(emusync::isVolumeId("1A2B-3C4G"));
    // A UUID's 8-4-4-4-12, as the Cube names its card.
    EXPECT_TRUE(emusync::isVolumeId("00000000-0000-0000-0000-000000000001"));
    EXPECT_TRUE(emusync::isVolumeId("0a1B2c3D-4e5F-6789-abcd-EF0123456789"));
    EXPECT_FALSE(emusync::isVolumeId("00000000-0000-0000-0000-00000000000g"));
    EXPECT_FALSE(emusync::isVolumeId("000000000-000-0000-0000-000000000001"));   // a '-' out of place
    EXPECT_FALSE(emusync::isVolumeId("00000000-0000-0000-0000-0000000000011"));  // 37 characters
    EXPECT_FALSE(emusync::isVolumeId("00000000-0000-0000-0000-00000000001"));    // 35
    EXPECT_FALSE(emusync::isVolumeId("000000000000000000000000000000000001"));   // 36 with no '-'
    EXPECT_FALSE(emusync::isVolumeId("00000000-0000-0000-0000-0000000000-1"));
}

TEST(EmuSync, TheCubesCardIdIsRepointed) {
    const std::string cube = "00000000-0000-0000-0000-000000000001", other = "00000000-0000-0000-0000-000000000002";
    auto out = [&](const std::string& v) { return v != other; };   // the other one is in
    // Settings from the Cube's card at index 1, now at index 3 (a USB drive came first).
    EXPECT_EQ(emusync::repoint("<string name=\"dir\">/storage/" + cube + "/emulator_config/m64plus</string>",
                               "00000000-0000-0000-0000-000000000003", out),
              "<string name=\"dir\">/storage/00000000-0000-0000-0000-000000000003/emulator_config/m64plus</string>");
    EXPECT_EQ(emusync::repoint("savepath=/mnt/media_rw/" + cube + "/emulator_config/scummvm/saves\n", "AAAA-BBBB", out),
              "savepath=/mnt/media_rw/AAAA-BBBB/emulator_config/scummvm/saves\n");
    EXPECT_EQ(emusync::repoint("content://com.android.externalstorage.documents/tree/" + cube + "%3Aemulator_config%2Fazahar",
                               "AAAA-BBBB", out),
              "content://com.android.externalstorage.documents/tree/AAAA-BBBB%3Aemulator_config%2Fazahar");
    EXPECT_EQ(emusync::repoint("tree%2F" + cube + "%253Aemulator_config", "AAAA-BBBB", out),
              "tree%2FAAAA-BBBB%253Aemulator_config");
    EXPECT_EQ(emusync::repoint("/storage/1111-2222/emulator_config/x", cube, out), "/storage/" + cube + "/emulator_config/x");
    // Left as they are: the card that is in, this card, other folders.
    EXPECT_EQ(emusync::repoint("/storage/" + other + "/emulator_config/x", cube, out), "/storage/" + other + "/emulator_config/x");
    EXPECT_EQ(emusync::repoint("/storage/" + cube + "/emulator_config/x", cube, out), "/storage/" + cube + "/emulator_config/x");
    EXPECT_EQ(emusync::repoint("/storage/" + cube + "/ROMs/psx", "AAAA-BBBB", out), "/storage/" + cube + "/ROMs/psx");
    EXPECT_EQ(emusync::repoint("/storage/" + cube + "0/emulator_config/x", "AAAA-BBBB", out),
              "/storage/" + cube + "0/emulator_config/x");   // 37 characters: not a volume id
}

TEST(EmuSync, OnlyScummvmIniMergesGames) {
    size_t games = 0;
    for (const auto& it : emusync::items()) {
        if (!it.games) continue;
        games++;
        EXPECT_EQ(std::string(it.emu) + "/" + it.rel, "scummvm/files/scummvm.ini");
    }
    EXPECT_EQ(games, 1u);
}

TEST(EmuSync, ACardWinKeepsTheGamesOnlyScummvmHas) {
    const std::string card =
        "[scummvm]\nversioninfo=2026.3.0\ngfx_mode=opengl\n\n"
        "[keymapper]\nkeymap_global_MENU=JOY_START\n\n"
        "[sky]\ndescription=Beneath a Steel Sky (CD/DOS/English)\ngameid=sky\n"
        "path=/storage/emulated/0/ROMs/scummvm/Beneath a Steel Sky\n\n";
    const std::string app =
        "[scummvm]\nversioninfo=2026.3.0\ngfx_mode=surfacesdl\nlastselectedgame=tentacle\n\n"
        "[keymapper]\nkeymap_global_MENU=JOY_BACK\n\n"
        "[cloud]\nstorage_current=1\n\n"
        "[tentacle]\ndescription=Day of the Tentacle (CD/DOS/English)\nengineid=scumm\ngameid=tentacle\n"
        "path=/storage/00000000-0000-0000-0000-000000000001/Roms/scummvm/Day Of The Tentacle (DOS CD)\n\n"
        "[SKY]\ndescription=Beneath a Steel Sky, ScummVM's copy\ngameid=sky\n\n"
        "[monkey1]\ngameid=monkey1\npath=/storage/emulated/0/ROMs/scummvm/Monkey Island";
    // The card's file as it is (its settings, key maps and shared games), then the games only
    // ScummVM's copy has, as that copy has them; [SKY] is the card's [sky] (names ignore case).
    EXPECT_EQ(emusync::mergeGames(card, app),
              card +
                  "[tentacle]\ndescription=Day of the Tentacle (CD/DOS/English)\nengineid=scumm\ngameid=tentacle\n"
                  "path=/storage/00000000-0000-0000-0000-000000000001/Roms/scummvm/Day Of The Tentacle (DOS CD)\n\n"
                  "[monkey1]\ngameid=monkey1\npath=/storage/emulated/0/ROMs/scummvm/Monkey Island");
    // Nothing only ScummVM has: the card's file, byte for byte.
    EXPECT_EQ(emusync::mergeGames(card, card), card);
    EXPECT_EQ(emusync::mergeGames(card, ""), card);
    EXPECT_EQ(emusync::mergeGames(card, "[scummvm]\nx=1\n[__TRANSIENT]\ny=2\n[Cloud]\nz=3\n"), card);
}

TEST(EmuSync, MergedGamesKeepTheCardsLineEnds) {
    // A card file edited on a PC: CRLF, a BOM and no last line end; ScummVM's game goes after a CRLF.
    const std::string card = "\xEF\xBB\xBF[scummvm]\r\nversioninfo=2026.3.0\r\n\r\n[sky]\r\ngameid=sky";
    const std::string app = "[sky]\ngameid=sky\n\n[dig]\ngameid=dig\n\n";
    EXPECT_EQ(emusync::mergeGames(card, app), card + "\r\n[dig]\ngameid=dig\n\n");
    // A BOM on ScummVM's copy is not carried over; the card's [scummvm] behind a BOM is still seen.
    EXPECT_EQ(emusync::mergeGames("[sky]\n", "\xEF\xBB\xBF[dig]\ngameid=dig\n"), "[sky]\n[dig]\ngameid=dig\n");
    EXPECT_EQ(emusync::mergeGames(card, "[scummvm]\nx=1\n"), card);
    // An empty card file (none on the card yet, or no sections) takes ScummVM's games alone.
    EXPECT_EQ(emusync::mergeGames("", "[scummvm]\nx=1\n\n[dig]\ngameid=dig\n"), "[dig]\ngameid=dig\n");
    // Not a section: a line that only has a '[' later on, or a '[' with no ']'.
    EXPECT_EQ(emusync::mergeGames("[sky]\n", " [dig]\nkey=[a]\n[broken\n"), "[sky]\n");
}

TEST(EmuSync, CommentsGoWithTheSectionBelowThem) {
    // ScummVM keeps a comment with the section (or setting) under it: an app-only game takes its
    // own comments along, and a shared section's comments stay out.
    const std::string card = "[scummvm]\na=1\n\n[sky]\ngameid=sky\n";
    const std::string app =
        "[scummvm]\na=1\n\n# my note\n; and more\n\n[dig]\ngameid=dig\n# about sky\n[sky]\ngameid=sky\n"
        "[monkey1]\n# about the path\npath=/x\n// last\n";
    EXPECT_EQ(emusync::mergeGames(card, app),
              card + "# my note\n; and more\n\n[dig]\ngameid=dig\n[monkey1]\n# about the path\npath=/x\n// last\n");
    // Comments at the top of ScummVM's copy, behind a BOM, go with its first section.
    EXPECT_EQ(emusync::mergeGames("[sky]\n", "\xEF\xBB\xBF# top\n[dig]\ngameid=dig\n"), "[sky]\n# top\n[dig]\ngameid=dig\n");
}

TEST(EmuSync, OnlyThisDevicesScummvmCopyKeepsItsGames) {
    const emusync::Item* ini = nullptr;
    const emusync::Item* prefs = nullptr;
    for (const auto& it : emusync::items()) {
        if (it.games) ini = &it;
        else if (std::string(it.emu) == "scummvm") prefs = &it;
    }
    ASSERT_TRUE(ini && prefs);
    EXPECT_TRUE(emusync::keepsAppGames(*ini, true, 100, 150, false));    // changed in ScummVM too
    EXPECT_TRUE(emusync::keepsAppGames(*ini, false, -1, 150, false));    // never synced on this card
    EXPECT_FALSE(emusync::keepsAppGames(*ini, true, 100, 100, false));   // ScummVM's copy as synced
    EXPECT_FALSE(emusync::keepsAppGames(*ini, false, -1, -1, false));    // none in ScummVM
    EXPECT_FALSE(emusync::keepsAppGames(*prefs, false, -1, 150, false)); // not scummvm.ini
    // Another card's sync wrote ScummVM's copy, unchanged since: its games are that card's (their
    // folders are on it), so this card's copy goes in whole.
    EXPECT_FALSE(emusync::keepsAppGames(*ini, false, -1, 150, true));
}

TEST(EmuSync, MergedGamesTheCardMissedGoThereNextTime) {
    // The merge went into ScummVM (its copy now 160) but not to the card (still 200). Kept as the app
    // copy before it (150): ScummVM's copy reads as changed, so it goes to the card next time ...
    EXPECT_EQ(emusync::decide(true, 150, 200, 160, 200), Act::ToCard);
    // ... or, the card edited meanwhile, the card wins over a changed ScummVM copy: merged again.
    EXPECT_EQ(emusync::decide(true, 150, 200, 160, 300), Act::ToApp);
    const emusync::Item* ini = nullptr;
    for (const auto& it : emusync::items())
        if (it.games) ini = &it;
    ASSERT_TRUE(ini);
    EXPECT_TRUE(emusync::keepsAppGames(*ini, true, 150, 160, false));
}

TEST(EmuSync, WatermelonDsLayoutsAreKept) {
    std::set<std::string> byId;
    for (const auto& it : emusync::items()) {
        if (!it.byId) continue;
        EXPECT_FALSE(it.games);
        EXPECT_FALSE(it.many);
        byId.insert(std::string(it.emu) + "/" + it.rel);
        if (std::string(it.rel) == "files/layouts.json") {
            EXPECT_EQ(emusync::appPath(it), "/data/data/me.magnum.melondualds/files/layouts.json");
            EXPECT_EQ(emusync::cardPath("/storage/1234-ABCD", it),
                      "/storage/1234-ABCD/emulator_config/watermelonds/app/files/layouts.json");
        }
    }
    EXPECT_EQ(byId, (std::set<std::string>{"watermelonds/files/layouts.json"}));
    // Not its backgrounds: their images are documents only the install that picked them may read.
    for (const auto& it : emusync::items()) EXPECT_NE(std::string(it.rel), "files/backgrounds.json");
    // The .bak kept beside a card copy is never synced itself.
    EXPECT_TRUE(emusync::skipFile("layouts.json.bak"));
}

// Two WatermelonDS layouts as Gson writes them: one variant each, a screen with a nested object.
static std::string layout(const std::string& id, const std::string& name, int width) {
    return "{\"id\":\"" + id + "\",\"name\":\"" + name + "\",\"type\":\"CUSTOM\",\"orientation\":\"FOLLOW_SYSTEM\","
           "\"useCustomOpacity\":false,\"opacity\":50,\"layoutVariants\":[{\"variant\":{\"uiSize\":{\"x\":720,\"y\":720},"
           "\"insets\":{\"left\":0,\"top\":0,\"right\":0,\"bottom\":0},\"orientation\":\"LANDSCAPE\",\"folds\":[],"
           "\"displays\":{\"mainScreenDisplay\":{\"id\":0,\"type\":\"EXTERNAL\",\"width\":720,\"height\":720}}},"
           "\"layout\":{\"mainScreenLayoutDto\":{\"backgroundMode\":\"FIT_CENTER\",\"components\":[{\"rect\":{\"x\":120,"
           "\"y\":0,\"width\":" + std::to_string(width) + ",\"height\":360},\"component\":\"TOP_SCREEN\",\"alpha\":1.0,"
           "\"onTop\":false}]}}}]}";
}

TEST(EmuSync, ACardOlderThanTheAppKeepsTheAppsLayouts) {
    const std::string a = "0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10", b = "d4c3b2a1-0000-4000-8000-123456789abc";
    // The card's copy is from before: layout A as it was then. WatermelonDS's copy has A edited since
    // and a new layout B. The card's list wins (A as the card has it), B is kept.
    const std::string card = "[" + layout(a, "Thimsy", 480) + "]";
    const std::string app = "[" + layout(a, "Thimsy", 500) + "," + layout(b, "Monitor", 960) + "]";
    bool replaced = false;
    const std::string merged = emusync::mergeById(card, app, &replaced);
    EXPECT_EQ(merged, "[" + layout(a, "Thimsy", 480) + "," + layout(b, "Monitor", 960) + "]");
    // So A as WatermelonDS had it is only in its copy: the .bak keeps that copy.
    EXPECT_TRUE(replaced);
    // Nothing only the app has: the card's file, byte for byte; nothing replaced but A.
    EXPECT_EQ(emusync::mergeById(card, card, &replaced), card);
    EXPECT_FALSE(replaced);
    EXPECT_EQ(emusync::mergeById(card, "[" + layout(a, "Thimsy", 500) + "]", &replaced), card);
    EXPECT_TRUE(replaced);
    EXPECT_EQ(emusync::mergeById(card, "[]", &replaced), card);
    EXPECT_FALSE(replaced);
    // B only added, A as the card has it: no .bak needed.
    EXPECT_EQ(emusync::mergeById(card, "[" + layout(b, "Monitor", 960) + "," + layout(a, "Thimsy", 480) + "]", &replaced),
              "[" + layout(a, "Thimsy", 480) + "," + layout(b, "Monitor", 960) + "]");
    EXPECT_FALSE(replaced);
    // No layouts on the card yet (or none left): WatermelonDS's all go in.
    EXPECT_EQ(emusync::mergeById("[]", app, &replaced), app);
    EXPECT_FALSE(replaced);
    EXPECT_EQ(emusync::mergeById(" [ ]\n", app), " [ " + layout(a, "Thimsy", 500) + "," + layout(b, "Monitor", 960) + "]\n");
}

TEST(EmuSync, MergeByIdReadsTheListAsJson) {
    // Ids ignore case (UUID.fromString does); a nested "id" (a display's) is not the entry's.
    EXPECT_EQ(emusync::mergeById("[{\"id\":\"AB-CD\",\"n\":1}]", "[{\"id\":\"ab-cd\",\"n\":2}]"), "[{\"id\":\"AB-CD\",\"n\":1}]");
    EXPECT_EQ(emusync::mergeById("[{\"d\":{\"id\":0},\"id\":\"x\"}]", "[{\"d\":{\"id\":\"x\"}},{\"id\":\"y\"}]"),
              "[{\"d\":{\"id\":0},\"id\":\"x\"},{\"d\":{\"id\":\"x\"}},{\"id\":\"y\"}]");
    // An entry with no id goes along unless the card has the same one.
    EXPECT_EQ(emusync::mergeById("[{\"n\":1}]", "[{\"n\":1},{\"n\":2}]"), "[{\"n\":1},{\"n\":2}]");
    // Brackets, braces and quotes inside strings are text, not structure.
    const std::string tricky = "[{\"id\":\"q\",\"name\":\"a ] } \\\" [ {\"}]";
    EXPECT_EQ(emusync::mergeById(tricky, "[{\"id\":\"r\"}]"), "[{\"id\":\"q\",\"name\":\"a ] } \\\" [ {\"},{\"id\":\"r\"}]");
    // A card copy edited on a PC: a BOM, spaces and line ends kept; the entries go before its ']'.
    EXPECT_EQ(emusync::mergeById("\xEF\xBB\xBF[\r\n  {\"id\": \"q\"}\r\n]\r\n", "[{\"id\":\"r\"}]"),
              "\xEF\xBB\xBF[\r\n  {\"id\": \"q\"}\r\n,{\"id\":\"r\"}]\r\n");
    // Either side not one JSON list: the card's copy as it is, all of the app's replaced.
    for (const char* bad : {"", "null", "{\"id\":\"r\"}", "[{\"id\":\"r\"}", "[{\"id\":\"r\"},]", "[{\"id\":\"r\"}] x",
                            "[{\"id\":\"r\"} {\"id\":\"s\"}]", "[{\"id\":\"r\"]}"}) {
        bool replaced = false;
        EXPECT_EQ(emusync::mergeById("[{\"id\":\"q\"}]", bad, &replaced), "[{\"id\":\"q\"}]") << bad;
        EXPECT_TRUE(replaced) << bad;
        EXPECT_EQ(emusync::mergeById(bad, "[{\"id\":\"q\"}]", &replaced), bad) << bad;
        EXPECT_TRUE(replaced) << bad;
        EXPECT_EQ(emusync::mergeById(bad, bad, &replaced), bad) << bad;
        EXPECT_FALSE(replaced) << bad;
    }
}

TEST(EmuSync, OnlyThisDevicesLayoutsAreKept) {
    const emusync::Item* layouts = nullptr;
    const emusync::Item* controls = nullptr;
    for (const auto& it : emusync::items()) {
        if (std::string(it.emu) != "watermelonds") continue;
        if (std::string(it.rel) == "files/layouts.json") layouts = &it;
        if (std::string(it.rel) == "files/controller_config.json") controls = &it;
    }
    ASSERT_TRUE(layouts && controls);
    EXPECT_TRUE(emusync::keepsAppEntries(*layouts, true, 100, 150, false));     // changed in WatermelonDS too
    EXPECT_TRUE(emusync::keepsAppEntries(*layouts, false, -1, 150, false));     // never synced on this card
    EXPECT_FALSE(emusync::keepsAppEntries(*layouts, true, 100, 100, false));    // its copy as synced
    EXPECT_FALSE(emusync::keepsAppEntries(*layouts, false, -1, -1, false));     // none in WatermelonDS
    EXPECT_FALSE(emusync::keepsAppEntries(*layouts, false, -1, 150, true));     // another card's, unchanged
    EXPECT_FALSE(emusync::keepsAppEntries(*controls, false, -1, 150, false));   // not merged by id
    EXPECT_FALSE(emusync::keepsAppGames(*layouts, false, -1, 150, false));      // nor as scummvm.ini
}

TEST(EmuSync, ABrokenCardCopyNeverEmptiesTheAppsLayouts) {
    const emusync::Item* layouts = nullptr;
    const emusync::Item* ini = nullptr;
    for (const auto& it : emusync::items()) {
        if (std::string(it.rel) == "files/layouts.json") layouts = &it;
        if (it.games) ini = &it;
    }
    ASSERT_TRUE(layouts && ini);
    const std::string app = "[" + layout("0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10", "Thimsy", 480) + "]";
    // Empty (written as the card was pulled out), cut short, or broken on a PC: WatermelonDS would
    // read it as no layouts, so its own copy goes to the card instead.
    for (const char* bad : {"", "  \r\n", "null", "{}", "[{\"id\":\"q\"}", "[{\"id\":\"q\"},]", "\xEF\xBB\xBF"}) {
        EXPECT_FALSE(emusync::isJsonList(bad)) << bad;
        EXPECT_TRUE(emusync::cardListBroken(*layouts, bad, app)) << bad;
        EXPECT_FALSE(emusync::cardListBroken(*layouts, bad, bad)) << bad;   // no list on either side: neither is touched
        EXPECT_FALSE(emusync::cardListBroken(*ini, bad, app)) << bad;       // not merged by id
    }
    for (const std::string& good : {std::string("[]"), std::string("\xEF\xBB\xBF [ ]\r\n"), app}) {
        EXPECT_TRUE(emusync::isJsonList(good)) << good;
        EXPECT_FALSE(emusync::cardListBroken(*layouts, good, app)) << good;   // merged as usual
        EXPECT_FALSE(emusync::cardListBroken(*layouts, good, "")) << good;    // a broken app copy: the card's goes in
    }
}

TEST(EmuSync, SettingsNamingACardThatIsOutNameThisOne) {
    auto out = [](const std::string& v) { return v != "9999-9999"; };
    EXPECT_EQ(emusync::repoint("<string name=\"dir\">/storage/1111-2222/emulator_config/m64plus</string>", "AAAA-BBBB", out),
              "<string name=\"dir\">/storage/AAAA-BBBB/emulator_config/m64plus</string>");
    EXPECT_EQ(emusync::repoint("pref-path: /mnt/media_rw/1111-2222/emulator_config/vita3k/", "AAAA-BBBB", out),
              "pref-path: /mnt/media_rw/AAAA-BBBB/emulator_config/vita3k/");
    EXPECT_EQ(emusync::repoint("content://com.android.externalstorage.documents/tree/1111-2222%3Aemulator_config%2Fazahar",
                               "AAAA-BBBB", out),
              "content://com.android.externalstorage.documents/tree/AAAA-BBBB%3Aemulator_config%2Fazahar");
    EXPECT_EQ(emusync::repoint("tree%2F1111-2222%253Aemulator_config and /storage/1111-2222/emulator_config", "AAAA-BBBB", out),
              "tree%2FAAAA-BBBB%253Aemulator_config and /storage/AAAA-BBBB/emulator_config");
    // Left as they are: a card that is in, this card, other folders, internal storage.
    EXPECT_EQ(emusync::repoint("/storage/9999-9999/emulator_config/x", "AAAA-BBBB", out), "/storage/9999-9999/emulator_config/x");
    EXPECT_EQ(emusync::repoint("/storage/AAAA-BBBB/emulator_config/x", "AAAA-BBBB", out), "/storage/AAAA-BBBB/emulator_config/x");
    EXPECT_EQ(emusync::repoint("/storage/1111-2222/ROMs/psx", "AAAA-BBBB", out), "/storage/1111-2222/ROMs/psx");
    EXPECT_EQ(emusync::repoint("/storage/emulated/0/emulator_config/x", "AAAA-BBBB", out), "/storage/emulated/0/emulator_config/x");
    EXPECT_EQ(emusync::repoint("", "AAAA-BBBB", out), "");
}

TEST(EmuSync, FolderGrantsInSettings) {
    const std::string prefs =
        "<string name=\"roms\">content://com.android.externalstorage.documents/tree/1A2B-3C4D%3AROMs%2Fpsx</string>"
        "<string name=\"r2\">content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fsnes/document/primary%3AROMs%2Fsnes</string>"
        "<string name=\"dup\">content://com.android.externalstorage.documents/tree/1A2B-3C4D%3AROMs%2Fpsx%2F</string>"
        "<string name=\"bad\">content://com.android.externalstorage.documents/tree/nocolon</string>";
    const auto u = emusync::treeUris(prefs);
    ASSERT_EQ(u.size(), 2u);
    EXPECT_EQ(u[0], std::make_pair(std::string("1A2B-3C4D"), std::string("ROMs/psx")));
    EXPECT_EQ(u[1], std::make_pair(std::string("primary"), std::string("ROMs/snes")));
    EXPECT_TRUE(emusync::treeUris("no grants").empty());
    // ScummVM's paths name the tree as Uri.encode writes it.
    const auto s = emusync::treeUris("[monkey1]\npath=/saf/primary%3AROMs%2Fscummvm/Monkey Island\nsavepath=/saf/1A2B-3C4D%3Asaves\n");
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], std::make_pair(std::string("primary"), std::string("ROMs/scummvm")));
    EXPECT_EQ(s[1], std::make_pair(std::string("1A2B-3C4D"), std::string("saves")));
    // ARMSX2's romsDirs: a JSON list inside its preferences, every slash escaped as org.json writes it.
    const auto j = emusync::treeUris(
        "<string name=\"romsDirs\">[&quot;content:\\/\\/com.android.externalstorage.documents\\/tree\\/"
        "1A2B-3C4D%3AROMs%2Fps2&quot;,&quot;content:\\/\\/com.android.externalstorage.documents\\/tree\\/"
        "primary%3AROMs%2Fps2&quot;]</string>");
    ASSERT_EQ(j.size(), 2u);
    EXPECT_EQ(j[0], std::make_pair(std::string("1A2B-3C4D"), std::string("ROMs/ps2")));
    EXPECT_EQ(j[1], std::make_pair(std::string("primary"), std::string("ROMs/ps2")));
}

TEST(EmuSync, ProfilesAnAppUnpackedAreLeftOut) {
    std::vector<int64_t> t;
    for (int i = 0; i < 300; i++) t.push_back(1000070 + i / 10);   // unpacked over 30 s, into the next minute
    t.push_back(5000000);   // the user's own, later
    t.push_back(10);        // and one from before
    const auto u = emusync::unpackedTogether(t);
    EXPECT_EQ(u.size(), 300u);
    EXPECT_TRUE(std::find(u.begin(), u.end(), 300u) == u.end());
    EXPECT_TRUE(std::find(u.begin(), u.end(), 301u) == u.end());
    EXPECT_TRUE(emusync::unpackedTogether({1, 2, 3}).empty());   // a few files: all the user's
}

TEST(EmuSync, HashIsNeverUnknown) {
    EXPECT_NE(emusync::hash(""), 0u);
    EXPECT_NE(emusync::hash("a"), emusync::hash("b"));
}

// Test 43: a card copy of Dolphin's preferences carried sysDirectoryVersion into a fresh Dolphin,
// which then never unpacked its Sys folder (no GameCube fonts). The setting never comes in from
// the card, and one that stands for a Sys folder that is not there is dropped.
namespace {
const char kDolphinPrefs[] = "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml";
const char kDolphinPkg[] = "org.dolphinemu.dolphinemu";
}  // namespace

TEST(EmuSync, DolphinsSysVersionNeverComesFromTheCard) {
    const std::string card =
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
        "    <boolean name=\"FirstRun\" value=\"false\" />\n"
        "    <string name=\"sysDirectoryVersion\">41799046d68b2e5ea7cfde91f122320a472b7a61</string>\n"
        "    <string name=\"lastPlatformTab\">0</string>\n"
        "</map>\n";
    const std::string want =
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
        "    <boolean name=\"FirstRun\" value=\"false\" />\n"
        "    <string name=\"lastPlatformTab\">0</string>\n"
        "</map>\n";
    EXPECT_TRUE(emusync::hasLocalKeys(kDolphinPkg, kDolphinPrefs));
    EXPECT_EQ(want, emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs, card));
    EXPECT_EQ(want, emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs, want));   // nothing to drop
    // Only Dolphin's own preferences file; any other file or app keeps it as it is.
    EXPECT_FALSE(emusync::hasLocalKeys(kDolphinPkg, "shared_prefs/other.xml"));
    EXPECT_EQ(card, emusync::dropLocalKeys(kDolphinPkg, "shared_prefs/other.xml", card));
    EXPECT_EQ(card, emusync::dropLocalKeys("org.ppsspp.ppsspp", kDolphinPrefs, card));
    // A name that only ends the same, and CRLF line ends.
    const std::string other = "<map>\r\n    <string name=\"oldsysDirectoryVersion\">x</string>\r\n"
                              "    <string name=\"sysDirectoryVersion\">y</string>\r\n</map>\r\n";
    EXPECT_EQ("<map>\r\n    <string name=\"oldsysDirectoryVersion\">x</string>\r\n</map>\r\n",
              emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs, other));
    // A self-closing entry, and one sharing its line with another.
    EXPECT_EQ("<map>\n</map>\n",
              emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs, "<map>\n  <string name=\"sysDirectoryVersion\" />\n</map>\n"));
    EXPECT_EQ("<map><int name=\"a\" value=\"1\" /></map>",
              emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs,
                                     "<map><string name=\"sysDirectoryVersion\">y</string><int name=\"a\" value=\"1\" /></map>"));
}

// A card copy going into a Dolphin that has its Sys folder keeps that Dolphin's own sysDirectoryVersion
// (else Dolphin would wipe and unpack Sys again after every sync); none when Dolphin has none.
TEST(EmuSync, DolphinKeepsItsOwnSysVersionThroughASync) {
    const std::string card =
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
        "    <string name=\"sysDirectoryVersion\">cardsrevision</string>\n"
        "    <string name=\"lastPlatformTab\">2</string>\n"
        "</map>\n";
    const std::string app =
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
        "    <string name=\"lastPlatformTab\">0</string>\n"
        "    <string name=\"sysDirectoryVersion\">appsrevision</string>\n"
        "</map>\n";
    EXPECT_EQ("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <string name=\"lastPlatformTab\">2</string>\n"
              "    <string name=\"sysDirectoryVersion\">appsrevision</string>\n"
              "</map>\n",
              emusync::keepLocalKeys(kDolphinPkg, kDolphinPrefs, card, app));
    // Dolphin with none (fresh, or dropped as stale): the card's copy without it.
    EXPECT_EQ(emusync::dropLocalKeys(kDolphinPkg, kDolphinPrefs, card),
              emusync::keepLocalKeys(kDolphinPkg, kDolphinPrefs, card, "<map>\n</map>\n"));
    // An entry sharing its line in the app's copy goes on a line of its own, with the card copy's line ends.
    EXPECT_EQ("<map>\r\n    <int name=\"a\" value=\"1\" />\r\n    <string name=\"sysDirectoryVersion\">x</string>\r\n</map>\r\n",
              emusync::keepLocalKeys(kDolphinPkg, kDolphinPrefs, "<map>\r\n    <int name=\"a\" value=\"1\" />\r\n</map>\r\n",
                                     "<map><string name=\"sysDirectoryVersion\">x</string></map>"));
    // Any other file or app: dropLocalKeys' result, nothing added.
    EXPECT_EQ(card, emusync::keepLocalKeys("org.ppsspp.ppsspp", kDolphinPrefs, card, app));
}

TEST(EmuSync, ASysVersionWithNoSysFolderIsStale) {
    const std::string prefs = "<map>\n    <string name=\"sysDirectoryVersion\">abc</string>\n</map>\n";
    std::string asked;
    auto none = [&](const std::string& p) { asked = p; return false; };
    auto there = [](const std::string&) { return true; };
    EXPECT_TRUE(emusync::staleLocalKey(kDolphinPkg, kDolphinPrefs, prefs, none));
    EXPECT_EQ("files/Sys/GC/font_western.bin", asked);
    EXPECT_FALSE(emusync::staleLocalKey(kDolphinPkg, kDolphinPrefs, prefs, there));   // Dolphin unpacked it
    EXPECT_FALSE(emusync::staleLocalKey(kDolphinPkg, kDolphinPrefs, "<map />\n", none));   // will unpack it
    EXPECT_FALSE(emusync::staleLocalKey("org.ppsspp.ppsspp", kDolphinPrefs, prefs, none));
}

// hakuX's hard disk stays on internal storage (hakuxhdd-1): the table and the plan for its folder.
TEST(EmuSyncInternalOnly, HakuxHardDiskStaysInternalAndStatesFollowTheCard) {
    const emusync::InternalOnly* t = emusync::internalOnlyFor("com.rfandango.haku_x");
    ASSERT_NE(t, nullptr);
    EXPECT_STREQ("files/native", t->folder);
    EXPECT_TRUE(emusync::staysInternal(*t, "hdd"));
    EXPECT_TRUE(emusync::staysInternal(*t, "hdd-2"));      // a prefix entry
    EXPECT_TRUE(emusync::staysInternal(*t, ".restore"));
    EXPECT_TRUE(emusync::staysInternal(*t, ".restore-old-1"));
    EXPECT_FALSE(emusync::staysInternal(*t, "states"));
    EXPECT_FALSE(emusync::staysInternal(*t, "hd"));        // not a prefix match of "hdd"
    EXPECT_EQ(std::vector<std::string>{"hdd"}, emusync::internalNames(*t));
    EXPECT_EQ(std::vector<std::string>{"states"}, t->linked);
    for (const auto& l : t->linked) EXPECT_FALSE(emusync::staysInternal(*t, l)) << l;   // never both
    EXPECT_EQ(emusync::internalOnlyFor("org.ppsspp.ppsspp"), nullptr);
}

TEST(EmuSyncInternalOnly, EveryEntryHasItsFoldersAndNoName) {
    for (const auto& t : emusync::internalOnly()) {
        EXPECT_TRUE(t.emu[0] && t.pkg[0]);
        EXPECT_FALSE(t.internal.empty()) << t.pkg;
        if (t.whole) {   // its settings name the folder: no fixed one, nothing linked, everything internal
            EXPECT_STREQ("", t.folder) << t.pkg;
            EXPECT_TRUE(t.linked.empty()) << t.pkg;
            EXPECT_TRUE(emusync::staysInternal(t, "anything")) << t.pkg;
            continue;
        }
        EXPECT_TRUE(t.folder[0]) << t.pkg;
        EXPECT_NE(std::string(t.folder).front(), '/') << t.pkg;   // under /data/data/<pkg>
    }
}

TEST(EmuSyncInternalOnly, PlanForAFolderThatIsALink) {
    emusync::SplitState s;
    s.folderLink = true;
    s.linkTargetThere = true;
    s.wantCopy = true;
    auto p = emusync::planSplit(s);   // an earlier build's whole-folder link: copy the disk, then swap
    EXPECT_TRUE(p.copyFromCard);
    EXPECT_TRUE(p.swapLink);
    EXPECT_FALSE(p.linkRest);         // the card already holds the states: the swap links them
    s.wantCopy = false;               // no disk on the card: a real folder at once
    p = emusync::planSplit(s);
    EXPECT_FALSE(p.copyFromCard);
    EXPECT_TRUE(p.swapLink);
    s.linkTargetThere = false;        // the card is out (or the link dangles): nothing changes
    p = emusync::planSplit(s);
    EXPECT_FALSE(p.swapLink || p.copyFromCard || p.linkRest || p.makeFolder);
    s.linkTargetThere = true;
    s.leftover = true;                // an earlier move stopped part way: it finishes first
    p = emusync::planSplit(s);
    EXPECT_TRUE(p.leftoverFirst);
    EXPECT_FALSE(p.swapLink || p.copyFromCard);
}

TEST(EmuSyncInternalOnly, PlanForARealFolderAndAFreshInstall) {
    emusync::SplitState s;
    s.folderDir = true;
    auto p = emusync::planSplit(s);   // only the parts that follow the card are linked
    EXPECT_TRUE(p.linkRest);
    EXPECT_FALSE(p.copyFromCard || p.swapLink || p.makeFolder);
    s.wantCopy = true;                // the card has a disk this folder lacks (another device's card)
    EXPECT_TRUE(emusync::planSplit(s).copyFromCard);
    s = emusync::SplitState();        // not there yet, nor its files folder (never started: test 50 made both)
    s.parentThere = true;
    EXPECT_FALSE(emusync::planSplit(s).makeFolder);   // the look after a game never makes it
    s.mayMake = true;
    p = emusync::planSplit(s);
    EXPECT_TRUE(p.makeFolder);
    EXPECT_TRUE(p.linkRest);
    EXPECT_FALSE(p.swapLink);
    s.wantCopy = true;                // the card's disk is copied in before hakuX makes a blank one
    p = emusync::planSplit(s);
    EXPECT_TRUE(p.makeFolder && p.copyFromCard);
    s.wantCopy = false;
    s.parentThere = false;            // hakuX not even installed as a folder yet
    p = emusync::planSplit(s);
    EXPECT_FALSE(p.makeFolder || p.linkRest);
}

// Azahar's and Vita3K's whole user folder stays on internal storage (internalonly-1).
TEST(EmuSyncInternalOnly, AzaharAndVita3kKeepAllOfTheirUserFolderInternal) {
    for (const char* pkg : {"org.azahar_emu.azahar", "org.vita3k.emulator"}) {
        const emusync::InternalOnly* t = emusync::wholeInternalFor(pkg);
        ASSERT_NE(t, nullptr) << pkg;
        EXPECT_TRUE(t->whole);
        EXPECT_TRUE(emusync::staysInternal(*t, "nand")) << pkg;
        EXPECT_TRUE(emusync::staysInternal(*t, "ux0")) << pkg;
        EXPECT_TRUE(t->linked.empty());
        EXPECT_EQ(emusync::internalOnlyFor(pkg), nullptr) << pkg;   // not a split one
    }
    EXPECT_STREQ("azahar", emusync::wholeInternalFor("org.azahar_emu.azahar")->emu);
    EXPECT_STREQ("vita3k", emusync::wholeInternalFor("org.vita3k.emulator")->emu);
    EXPECT_EQ(emusync::wholeInternalFor("com.rfandango.haku_x"), nullptr);   // hakuX is split
    EXPECT_NE(emusync::internalOnlyFor("com.rfandango.haku_x"), nullptr);
    EXPECT_EQ(emusync::wholeInternalFor("org.ppsspp.ppsspp"), nullptr);
}

TEST(EmuSyncInternalOnly, TheirSettingsFilesStillFollowTheCard) {
    // Only the folder stays: the small settings are still kept in step (settings on the card holds).
    std::set<std::string> kept;
    for (const auto& it : emusync::items())
        if (std::string(it.pkg) == "org.azahar_emu.azahar" || std::string(it.pkg) == "org.vita3k.emulator")
            kept.insert(std::string(it.emu) + ":" + it.rel);
    EXPECT_TRUE(kept.count("azahar:shared_prefs"));
    EXPECT_TRUE(kept.count("vita3k:shared_prefs"));
    EXPECT_TRUE(kept.count("vita3k:config.yml"));
    for (const auto& k : kept) {   // no item carries the data folders themselves
        EXPECT_EQ(k.find("nand"), std::string::npos) << k;
        EXPECT_EQ(k.find("sdmc"), std::string::npos) << k;
        EXPECT_EQ(k.find("ux0"), std::string::npos) << k;
        EXPECT_EQ(k.find("vita/"), std::string::npos) << k;
    }
}

TEST(EmuSyncInternalOnly, PlanWholeBringsAnEarlierMoveBackOnlyWithTheCardIn) {
    emusync::WholeState s;
    s.at = emusync::DataAt::MovedToCard;
    s.cardThere = true;
    s.hasFiles = true;
    auto p = emusync::planWhole(s);
    EXPECT_TRUE(p.copyBack);
    EXPECT_FALSE(p.cardOut || p.leftOnCard);
    s.cardThere = false;   // the card is out: nothing changes, and it is said
    p = emusync::planWhole(s);
    EXPECT_FALSE(p.copyBack);
    EXPECT_TRUE(p.cardOut);
    s.cardThere = true;
    s.hasFiles = false;    // nothing there to bring back: only the emulator's setting moves off the card
    p = emusync::planWhole(s);
    EXPECT_FALSE(p.copyBack || p.cardOut || p.leftOnCard);
    EXPECT_TRUE(p.pointOnly);
    s.cardThere = false;   // the card is out: nothing changes, not even the setting
    p = emusync::planWhole(s);
    EXPECT_FALSE(p.pointOnly);
    EXPECT_TRUE(p.cardOut);
}

TEST(EmuSyncInternalOnly, PlanWholeLeavesTheUsersOwnFoldersAndInternalOnesAlone) {
    emusync::WholeState s;
    s.cardThere = true;
    s.hasFiles = true;
    s.at = emusync::DataAt::OwnCardFolder;   // Azahar pointed at the card's Roms/Nintendo 3DS
    auto p = emusync::planWhole(s);
    EXPECT_TRUE(p.leftOnCard);
    EXPECT_FALSE(p.copyBack || p.cardOut || p.pointOnly);
    for (auto at : {emusync::DataAt::Internal, emusync::DataAt::Unset}) {
        s.at = at;
        p = emusync::planWhole(s);
        EXPECT_FALSE(p.copyBack || p.cardOut || p.leftOnCard || p.pointOnly);   // a fresh install: nothing to do
    }
}

TEST(EmuSyncInternalOnly, ReturnFolderNeverReplacesWhatIsThere) {
    bool usable = false;
    using emusync::Spot;
    EXPECT_EQ("/s/azahar", emusync::wholeReturnFolder("/s/azahar", Spot::Absent, Spot::Absent, &usable));
    EXPECT_TRUE(usable);
    EXPECT_EQ("/s/azahar", emusync::wholeReturnFolder("/s/azahar", Spot::Empty, Spot::Holds, &usable));
    EXPECT_TRUE(usable);
    EXPECT_EQ("/s/azahar-from-microsd", emusync::wholeReturnFolder("/s/azahar", Spot::Holds, Spot::Absent, &usable));
    EXPECT_TRUE(usable);
    EXPECT_EQ("/s/azahar-from-microsd", emusync::wholeReturnFolder("/s/azahar", Spot::Holds, Spot::Empty, &usable));
    EXPECT_EQ("", emusync::wholeReturnFolder("/s/azahar", Spot::Holds, Spot::Holds, &usable));   // refuse
    EXPECT_FALSE(usable);
}

TEST(EmuSyncStamp, AFileThatIsThereIsNeverNegative) {
    // 2017-03-01, 2021-01-01, 2026-01-01 (their sums have the top bit set) and 2026-12-22, 1970.
    for (int64_t sec : {1488326400LL, 1609459200LL, 1767225600LL, 1797897600LL, 0LL})
        EXPECT_GE(emusync::fileStamp(sec, 5, 100), 0) << sec;
    EXPECT_NE(emusync::fileStamp(1609459200, 0, 100), emusync::fileStamp(1609459200, 0, 101));
    EXPECT_NE(emusync::fileStamp(1609459200, 0, 100), emusync::fileStamp(1609459201, 0, 100));
}

TEST(EmuSyncStamp, AnEarlierBuildsNegativeStateReadsAsTheSameFile) {
    const int64_t now = emusync::fileStamp(1609459200, 0, 100);
    const int64_t then = (int64_t)((uint64_t)now | (1ULL << 63));   // as it was saved
    emusync::Base b = emusync::baseLoad("k\t" + std::to_string(then) + "\t-1\t7\n");
    EXPECT_EQ(now, b["k"].app);
    EXPECT_EQ(-1, b["k"].card);   // no file stays no file
    EXPECT_EQ(7u, b["k"].hash);
}

TEST(EmuSyncStamp, SettingsFilesThatAreNeverEmpty) {
    for (const char* p : {"/a/b.xml", "/a/layouts.json", "/a/scummvm.ini", "/a/config.yml"}) EXPECT_TRUE(emusync::neverEmpty(p)) << p;
    for (const char* p : {"/a/b.opt", "/a/.ini", "/a/b", ""}) EXPECT_EQ(std::string(p) == "/a/.ini", emusync::neverEmpty(p)) << p;
}

// A card copy of an app's preferences that lost its end would reset the emulator, as an empty one would.
TEST(EmuSyncStamp, PreferencesWithoutTheirEndStayOut) {
    const std::string head = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
    const std::string whole = head + "<map>\n    <boolean name=\"a\" value=\"true\" />\n</map>\n";
    for (const std::string& t : {whole, whole + "\r\n ", head + "<map />\n", head + "<map/>"})
        EXPECT_FALSE(emusync::prefsCutShort("shared_prefs/a.xml", t)) << t;
    for (const std::string& t : {std::string(), std::string("\n"), head, head + "<map>\n", whole.substr(0, whole.size() - 2),
                                 whole.substr(0, whole.size() - 9), whole + std::string(4, '\0')})
        EXPECT_TRUE(emusync::prefsCutShort("shared_prefs/a.xml", t)) << t;
    // Not Android's preferences: a file of the emulator's own ends as it likes.
    for (const char* rel : {"files/keymap.xml", "shared_prefs/a.json", "shared_prefs", ".xml", ""})
        EXPECT_FALSE(emusync::prefsCutShort(rel, "<map>")) << rel;
}

// The record of the last sync, damaged: read as "both sides had this file", a line would have the side
// that still has it deleted. Its file is copied instead, and the lines around it still count.
TEST(EmuSync, ADamagedRecordIsNeverSyncedNotDeleted) {
    const std::string key = emusync::baseKey("1234-ABCD", "ppsspp", "shared_prefs/a.xml");
    const std::string good = emusync::baseKey("1234-ABCD", "ppsspp", "shared_prefs/b.xml") + "\t10\t20\t30\n";
    const std::vector<std::string> damaged = {
        "\tx\ty\tz\n",                                  // no numbers
        "\t12x\t5\t9\n", "\t12\t5\t9x\n",               // a number with something after it
        "\t\t5\t9\n", "\t12\t\t9\n", "\t12\t5\t\n",     // one missing
        "\t12\t5\t9\tmore\t1\t2\t3\n",                  // two lines run together
        "\t99999999999999999999\t5\t9\n",               // more digits than a state has
        "\t12\t5\t-9\n",
        std::string("\t12\t5\t9\0\0\0\n", 11),          // zeros where a read stopped
        "\t12\t5\t9",                                   // cut short, perhaps inside the number
    };
    for (const auto& d : damaged) {
        const emusync::Base b = emusync::baseLoad(good + key + d);
        EXPECT_EQ(1u, b.size()) << d;
        EXPECT_EQ(0u, b.count(key)) << d;
        // Only the emulator has the file: it goes to the card, and is not deleted.
        EXPECT_EQ(Act::ToCard, emusync::decide(b.count(key) != 0, 0, 0, 100, -1)) << d;
    }
    const emusync::Base b = emusync::baseLoad(key + "\tx\ty\tz\n" + good);   // a line after the damaged one
    EXPECT_EQ(1u, b.size());
}

// A card copy of the layouts broken inside an entry (edited on a PC, or part of it lost by the card) has
// its brackets matched, and WatermelonDS still reads none of it: its own copy goes to the card instead.
TEST(EmuSync, ACardCopyBrokenInsideALayoutStaysOut) {
    const emusync::Item* layouts = nullptr;
    for (const auto& it : emusync::items())
        if (std::string(it.rel) == "files/layouts.json") layouts = &it;
    ASSERT_TRUE(layouts);
    const std::string id = "0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10";
    const std::string app = "[" + layout(id, "Thimsy", 480) + "]";
    std::string zeros = app;
    zeros.replace(zeros.find("\"insets\""), 8, 8, '\0');
    const std::vector<std::string> broken = {
        "[{\"id\":\"q\" \"name\":\"a\"}]",       // a ',' missing
        "[{\"id\":\"q\",}]",                     // one too many
        "[{\"id\" \"q\"}]", "[{\"id\":}]",       // no ':', no value
        "[{\"id\":\"q}]", "[{id:\"q\"}]",        // a quote missing, a name without any
        "[{\"id\":\"q\",\"opacity\":5O}]", "[{\"id\":\"q\",\"onTop\":flase}]", "[{\"id\":\"q\",\"x\":01}]",
        "[{\"id\":\"q\",\"name\":\"a\\q\"}]", "[{\"id\":\"q\",\"name\":\"a\nb\"}]",
        "[{\"id\":\"q\",\"folds\":[1,2,]}]",
        zeros,
        "[1,2]", "[null]", "[\"q\"]", "[[]]",    // a list, but not of layouts
        "[{\"a\":" + std::string(100000, '['),   // never read deeper than a layout goes
    };
    for (const auto& bad : broken) {
        const std::string shown = bad.substr(0, 60);
        EXPECT_FALSE(emusync::isJsonList(bad)) << shown;
        EXPECT_TRUE(emusync::cardListBroken(*layouts, bad, app)) << shown;
    }
    // Everything JSON allows in an entry is still a list, and is merged.
    const std::string good =
        "[ {\"id\" : \"q\",\r\n\t\"a\": [ ], \"b\": { }, \"c\": [-1, 0, 0.5, -0.0, 1.0E-5, 2e+3],\r\n"
        "\t\"d\": [true, false, null], \"e\": \"\\u003d \\\" \\\\ \\/ \\n\"} ]";
    EXPECT_TRUE(emusync::isJsonList(good));
    EXPECT_FALSE(emusync::cardListBroken(*layouts, good, app));
    EXPECT_EQ(good.substr(0, good.size() - 1) + "," + layout(id, "Thimsy", 480) + "]", emusync::mergeById(good, app));
}

// The card's layouts are broken and WatermelonDS has none (installed again): left out of the record of the
// last sync, so once WatermelonDS has a list that goes to the card with the broken one kept as .bak.
TEST(EmuSync, ABrokenCardCopyIsKeptUntilTheAppHasAList) {
    const emusync::Item* layouts = nullptr;
    for (const auto& it : emusync::items())
        if (std::string(it.rel) == "files/layouts.json") layouts = &it;
    ASSERT_TRUE(layouts);
    const std::string bad = "[{\"id\":\"q\" \"name\":\"a\"}]";
    const std::string app = "[" + layout("0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10", "Thimsy", 480) + "]";
    EXPECT_EQ(Act::ToApp, emusync::decide(false, -1, -1, -1, 200));   // where the list check stands
    EXPECT_FALSE(emusync::cardListBroken(*layouts, bad, ""));
    EXPECT_EQ(Act::ToApp, emusync::decide(false, -1, -1, 150, 200));   // the app has one: checked again
    EXPECT_TRUE(emusync::cardListBroken(*layouts, bad, app));
    EXPECT_EQ(Act::ToCard, emusync::decide(true, 100, 200, 150, 200));   // with a record: over it, unchecked
}

// Joey64's controls (org.json, indented by one) and hakuX's (compact), broken on the card: both emulators
// read such a file as none, start with their defaults and save those.
TEST(EmuSync, ABrokenSettingsFileOnTheCardStaysOut) {
    const std::string joey =
        "{\n \"version\": 1,\n \"players\": [\n  {\n   \"device\": \"auto\",\n   \"deadzone\": 0.15,\n"
        "   \"buttons\": {\n    \"A\": [\n     96\n    ]\n   }\n  }\n ]\n}";
    const std::string haku = "{\"slots\":[{\"mode\":\"auto\",\"key\":\"\",\"name\":\"\"}],\"profiles\":{},\"names\":{}}";
    const std::vector<std::pair<std::string, std::string>> files = {
        {"files/controls/all.json", joey}, {"files/controllers.json", haku}, {"files/controller_config.json", haku}};
    for (const auto& f : files) {
        const std::string& whole = f.second;
        for (const std::string& good : {whole, whole + "\r\n", "\xEF\xBB\xBF" + whole, std::string("{}"), std::string("[]")})
            EXPECT_FALSE(emusync::settingsBroken(f.first, good)) << good;
        for (size_t n = 0; n < whole.size(); n++)   // cut short anywhere
            EXPECT_TRUE(emusync::settingsBroken(f.first, whole.substr(0, n))) << n;
        std::string comma = whole;
        comma.erase(comma.find(','), 1);
        for (const std::string& bad : {comma, whole + "}", whole + std::string(4, '\0'), std::string(whole.size(), '\0'),
                                       std::string("null"), std::string(" \n")})
            EXPECT_TRUE(emusync::settingsBroken(f.first, bad)) << bad;
    }
    // Preferences and the empty files as before; what has no form to check goes in as it is.
    EXPECT_TRUE(emusync::settingsBroken("shared_prefs/a.xml", "<map>\n"));
    EXPECT_FALSE(emusync::settingsBroken("shared_prefs/a.xml", "<map>\n</map>\n"));
    EXPECT_TRUE(emusync::settingsBroken("files/scummvm.ini", ""));
    EXPECT_FALSE(emusync::settingsBroken("files/scummvm.ini", "[scummvm]\n"));
    EXPECT_FALSE(emusync::settingsBroken("files/Profiles/controller.cfg", ""));   // M64Plus FZ with no profiles
    EXPECT_FALSE(emusync::settingsBroken("files/controls/seen.txt", "pad"));
}

// A slip in an edit of an emulator's Android preferences on a PC: one of them, and Android reads no setting.
TEST(EmuSync, PreferencesWithASlipStayOut) {
    const std::string rel = "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml";
    const std::string head = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
    const std::string whole = head +
        "<map>\n    <string name=\"path\">/storage/1234-ABCD/Tom &amp; Co&#10;&quot;x&quot;</string>\n"
        "    <boolean name=\"on\" value=\"true\" />\n    <set name=\"dirs\">\n        <string>a &gt; b</string>\n"
        "    </set>\n    <set name=\"none\" />\n    <null name=\"n\" />\n    <string name=\"e\"></string>\n</map>\n";
    for (const std::string& good : {whole, "\xEF\xBB\xBF" + whole, head + "<map />\n", std::string("<map></map>"),
                                    head + "<!-- <mine> & -->\n<map>\n  <!-- a -->\n  <int name = 'a' value='1'/>\n</map>"})
        EXPECT_FALSE(emusync::settingsBroken(rel, good)) << good;
    auto edited = [&](const std::string& from, const std::string& to) {
        std::string t = whole;
        const size_t at = t.find(from);
        EXPECT_NE(std::string::npos, at) << from;
        return t.replace(at, from.size(), to);
    };
    const std::vector<std::string> slips = {
        edited("\"path\">", "\"path>"), edited("\"path\"", "path\""), edited("\"true\"", "\"true"),   // a quote missing
        edited("\"true\"", "true"), edited("=\"true\"", "\"true\""),
        edited("\"on\" value=\"true\" />", "\"on\" value=\"true\" >"),   // the '/', the '>'
        edited("\"true\" />", "\"true\" /"), edited("</string>", "</string"), edited("</string>", "<string>"),
        edited("</set>", ""), edited("</set>", "</sett>"), edited("<map>", ""), edited("<map>", "<map"),
        edited("&amp;", "&"), edited("&amp;", "&amp"), edited("a &gt; b", "a < b"),   // written bare
        edited("<map>", "<maps>"), edited("<map>", "x<map>"), whole + "<map />", edited("?>", ">"),
    };
    for (const auto& bad : slips) EXPECT_TRUE(emusync::settingsBroken(rel, bad)) << bad;
    EXPECT_FALSE(emusync::settingsBroken("files/keymap.xml", slips[0]));   // not Android's: its form is not known
}

// A value changed on a PC to one Android cannot read: it reads no setting then either.
TEST(EmuSync, PreferencesWithAValueAndroidCannotReadStayOut) {
    const std::string rel = "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml";
    auto prefs = [](const std::string& in) {
        return "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n    " + in + "\n</map>\n";
    };
    auto valued = [&](const char* tag, const std::string& v) {
        return prefs(std::string("<") + tag + " name=\"a\" value=\"" + v + "\" />");
    };
    const std::vector<std::pair<const char*, std::vector<std::string>>> good = {
        {"int", {"0", "-1", "+5", "007", "2147483647", "-2147483648"}},
        {"long", {"4102444800000", "9223372036854775807", "-9223372036854775808"}},
        {"float", {"1.0", "-0.5", "1.0E10", "1.4E-45", "3.4028235E38", "NaN", "Infinity", "-Infinity", "2", ".5", "1.",
                   "1.5f"}},
        {"boolean", {"true", "false", "True"}},
    };
    const std::vector<std::pair<const char*, std::vector<std::string>>> bad = {
        {"int", {"", "-", "1.5", "1O", "0x10", " 1", "1 ", "true", "2147483648", "-2147483649", "4102444800000"}},
        {"long", {"", "1.5", "10L", "9223372036854775808", "-9223372036854775809", "10000000000000000000"}},
        {"float", {"", ".", "0,5", "1.0.0", "1E", "1e+", "nan", "on", "-"}},
        {"boolean", {"", "1", "0", "yes", "on", "true "}},
    };
    for (const auto& g : good)
        for (const auto& v : g.second) EXPECT_FALSE(emusync::settingsBroken(rel, valued(g.first, v))) << g.first << " " << v;
    for (const auto& b : bad)
        for (const auto& v : b.second) EXPECT_TRUE(emusync::settingsBroken(rel, valued(b.first, v))) << b.first << " " << v;
    for (const char* in : {"<int name=\"a\" value=\"1\"></int>", "<null name=\"a\"></null>", "<string name=\"a\">1O</string>",
                           "<string name=\"a\">&lt;&apos;&#xE9;</string>", "<set name=\"a\"><null /><string>b</string></set>"})
        EXPECT_FALSE(emusync::settingsBroken(rel, prefs(in))) << in;
    for (const char* in : {"<bool name=\"a\" value=\"true\" />", "<Int name=\"a\" value=\"1\" />", "<int name=\"a\" />",
                           "<boolean name=\"a\"></boolean>", "<int name=\"a\" Value=\"1\" />", "<int name=\"a\">1</int>",
                           "<int name=\"a\" value=\"1\">1</int>", "<string name=\"a\"><b>c</b></string>",
                           "<string name=\"a\">&eacute;</string>", "<string name=\"a\">&#;</string>",
                           "<string name=\"a\">&#xZ;</string>"})
        EXPECT_TRUE(emusync::settingsBroken(rel, prefs(in))) << in;
}

// A file in step on both sides (the app's state 100, the card's 200) whose card copy is then broken and
// refused, and what a later sync does, as emuSettingsSync asks it.
namespace {
struct Refused {
    const std::string key = emusync::baseKey("1234-ABCD", "scummvm", "files/scummvm.ini");
    const std::string synced = "[scummvm]\n[a]\n[b]\n";
    emusync::Base base;
    explicit Refused(bool haveBase = true) {
        base[key] = {100, 200, emusync::hash(synced)};
        EXPECT_EQ(Act::ToApp, look(100, 300, ""));   // refused where this stands
        for (int i = 0; i < 2; i++) emusync::cardRefused(&base, key, haveBase);   // at every sync
        base = emusync::baseLoad(emusync::baseSave(base));
    }
    bool have = false;
    Act look(int64_t app, int64_t card, const std::string& text) {
        auto b = base.find(key);
        have = b != base.end() && emusync::recordCounts(b->second, card);
        if (have && card >= 0) emusync::cardContents(&b->second, card, text);
        return emusync::decide(have, have ? b->second.app : -1, have ? b->second.card : -1, app, card);
    }
};
}  // namespace

TEST(EmuSync, ARefusedCardCopyDeletedGetsTheApps) {
    EXPECT_EQ(Act::ToCard, Refused().look(100, -1, ""));   // not DeleteApp, and not None
    EXPECT_EQ(Act::ToCard, Refused().look(150, -1, ""));
    EXPECT_EQ(Act::None, Refused().look(-1, -1, ""));
}

TEST(EmuSync, ARefusedCardCopyPutBackKeepsWhatTheEmulatorChanged) {
    Refused r;
    EXPECT_EQ(Act::ToCard, r.look(150, 400, r.synced));   // the player went on using the emulator
    EXPECT_EQ(Act::None, Refused().look(100, 400, r.synced));
    EXPECT_EQ(Act::ToCard, Refused().look(150, 200, r.synced));   // with its old time
}

TEST(EmuSync, ARefusedCardCopyMendedIsAnEditOnTheCard) {
    const emusync::Item* ini = nullptr;
    for (const auto& it : emusync::items())
        if (it.games) ini = &it;
    ASSERT_TRUE(ini);
    Refused r;
    EXPECT_EQ(Act::ToApp, r.look(100, 400, "[scummvm]\n[a]\n"));   // game b taken out on the PC
    EXPECT_FALSE(emusync::keepsAppGames(*ini, r.have, r.base[r.key].app, 100, false));   // and not put back
    EXPECT_EQ(Act::ToApp, r.look(150, 400, "[scummvm]\n[a]\n"));
    EXPECT_TRUE(emusync::keepsAppGames(*ini, r.have, r.base[r.key].app, 150, false));   // ScummVM changed too
}

// The emulator was installed again (or its copy is another card's): what was synced before is not its copy,
// so the good file put back is not "unchanged" and goes in, rather than the new install's defaults over it.
TEST(EmuSync, ARefusedCardCopyOfANewInstallLeavesNoRecord) {
    Refused r(false);
    EXPECT_TRUE(r.base.empty());
    EXPECT_EQ(Act::ToApp, r.look(150, 400, r.synced));
    EXPECT_EQ(Act::ToCard, r.look(150, -1, ""));
}

// A file in step on both sides (the app's state 100, the card's 200) that is then deleted on the card, and
// what the sync does with the app's copy, as emuSettingsSync asks it.
namespace {
struct Deleted {
    std::string pkg = "org.dolphinemu.dolphinemu", rel = "shared_prefs/org.dolphinemu.dolphinemu_preferences.xml";
    emusync::State s;
    explicit Deleted(const std::string& synced) : s{100, 200, emusync::hash(emusync::dropLocalKeys(pkg, rel, synced))} {}
    Act look(int64_t app, const std::string& text) {
        emusync::appContents(&s, app, text);
        emusync::appContents(&s, app, emusync::dropLocalKeys(pkg, rel, text));
        return emusync::decide(emusync::recordCounts(s, -1), s.app, s.card, app, -1);
    }
};
std::string dolphinPrefs(const std::string& volume, const std::string& sys) {
    return "<map>\n    <int name=\"volume\" value=\"" + volume + "\" />\n" +
           (sys.empty() ? "" : "    <string name=\"sysDirectoryVersion\">" + sys + "</string>\n") + "</map>\n";
}
}  // namespace

TEST(EmuSync, DeletedOnTheCardButChangedInTheEmulatorGoesBack) {
    Deleted d(dolphinPrefs("50", "a1"));
    const std::string now = dolphinPrefs("80", "a1");
    EXPECT_EQ(Act::ToCard, d.look(150, now));
    // The record that leaves (the card's new state 300): the next sync does nothing, and deleted again there
    // it goes in the emulator too.
    d.s = {150, 300, emusync::hash(emusync::dropLocalKeys(d.pkg, d.rel, now))};
    EXPECT_EQ(Act::None, emusync::decide(true, d.s.app, d.s.card, 150, 300));
    EXPECT_EQ(Act::DeleteApp, d.look(150, now));
}

TEST(EmuSync, DeletedOnTheCardAndOnlySavedAgainIsDeleted) {
    const std::string synced = dolphinPrefs("50", "a1");
    Deleted d(synced);
    EXPECT_EQ(Act::DeleteApp, d.look(150, synced));   // the same contents, a new time
    EXPECT_EQ(150, d.s.app);                          // so while it must wait (the emulator runs) it stays so
    EXPECT_EQ(Act::DeleteApp, emusync::decide(true, d.s.app, d.s.card, 150, -1));
    EXPECT_EQ(Act::ToCard, d.look(160, dolphinPrefs("80", "a1")));   // but changed by then: kept
}

TEST(EmuSync, DeletedOnTheCardWithOnlyALocalKeyChangedIsDeleted) {
    EXPECT_EQ(Act::DeleteApp, Deleted(dolphinPrefs("50", "a1")).look(150, dolphinPrefs("50", "")));     // Nano dropped it
    EXPECT_EQ(Act::DeleteApp, Deleted(dolphinPrefs("50", "a1")).look(150, dolphinPrefs("50", "b2")));   // Dolphin updated
    EXPECT_EQ(Act::ToCard, Deleted(dolphinPrefs("50", "a1")).look(150, dolphinPrefs("80", "b2")));
}

// Records of earlier builds: the hash of the text with its local keys, or none (then only the time is known).
TEST(EmuSync, DeletedOnTheCardWithAnEarlierBuildsRecord) {
    const std::string synced = dolphinPrefs("50", "a1");
    Deleted d(synced);
    d.s = {100, 200, emusync::hash(synced)};
    EXPECT_EQ(Act::DeleteApp, d.look(150, synced));
    d.s = {100, 200, 0};
    EXPECT_EQ(Act::ToCard, d.look(150, synced));
    d.s = {100, 200, 0};
    EXPECT_EQ(Act::DeleteApp, d.look(100, synced));
}

// Nano pointed the app's copy at this card: not what was synced, so it is kept.
TEST(EmuSync, DeletedOnTheCardAndPointedAtThisCardIsKept) {
    const std::string synced = "<map>\n    <string name=\"dir\">/storage/1111-2222/emulator_config/m64plus</string>\n</map>\n";
    const std::string now = emusync::repoint(synced, "AAAA-BBBB", [](const std::string&) { return true; });
    ASSERT_NE(synced, now);
    EXPECT_EQ(Act::ToCard, Deleted(synced).look(150, now));
}

// RetroArch's profiles deleted on the card and their refill cut off: a file not sent back yet has a blank
// record. It is kept in the saved base (its key says it is the player's) and counts as never synced.
TEST(EmuSync, AFileStillToBeFilledAgainIsKnownButNeverSynced) {
    const std::string key = emusync::baseKey("1234-ABCD", "retroarch", "autoconfig/android/My Pad.cfg");
    emusync::Base base;
    base[key] = emusync::State{};
    base = emusync::baseLoad(emusync::baseSave(base));
    ASSERT_EQ(1u, base.count(key));
    const emusync::State s = base[key];
    auto look = [&s](int64_t app, int64_t card, bool preferApp) {
        return emusync::decide(emusync::recordCounts(s, card), s.app, s.card, app, card, preferApp);
    };
    EXPECT_EQ(Act::ToCard, look(100, -1, false));   // sent back by the next sync
    EXPECT_EQ(Act::ToApp, look(100, 200, false));   // put back on the card meanwhile: the card's wins
    EXPECT_EQ(Act::ToCard, look(100, 200, true));   // but not with Keep This Device's
    EXPECT_EQ(Act::None, look(-1, -1, false));      // gone from both
    EXPECT_TRUE(emusync::recordCounts({100, 200, 0}, -1));   // an earlier build's record without a hash does count
}

// ---------------------------------------------------------------------------
// Which card is in (review 729): every RG Cube names its first card ...0001
// ---------------------------------------------------------------------------

namespace {

const std::string kCube = "00000000-0000-0000-0000-000000000001", kCube2 = "00000000-0000-0000-0000-000000000002";
const std::string kCardA = emusync::cardKey(kCube, "9602-C755"), kCardB = emusync::cardKey(kCube, "1A2B-3C4D");

std::string fileKey(const std::string& id, const std::string& name = "a.xml") {
    return emusync::baseKey(id, "ppsspp", "shared_prefs/" + name);
}

// Nano with a card's files synced: the properties, the records, and what follows when a card comes in.
struct Device {
    std::string adopted, skipped, failed;
    emusync::Base base;

    // A card synced here by a build before: the id alone, records without a mark.
    static Device before() {
        Device d;
        d.adopted = kCube;
        d.base[fileKey(kCube)] = {100, 200, 7};
        d.base[emusync::baseKey(kCube, "\x1e", "/data/data/org.ppsspp.ppsspp")] = {55, -1, 0};
        d.base[fileKey("")] = {100, -1, emusync::hash(kCube)};   // the app's copy came from the card
        return d;
    }
    // The same one after its first sync with this build.
    static Device withA() {
        Device d = before();
        EXPECT_TRUE(d.sync(kCardA));
        return d;
    }
    emusync::CardStep in(const std::string& card) const { return emusync::cardStep(card, adopted, skipped, failed); }
    // A sync with card, as emuSettingsSync begins it: false when nothing may be synced.
    bool sync(const std::string& card, bool adopt = false) {
        const emusync::CardSync what = emusync::cardSync(base, card, adopted, adopt);
        if (what == emusync::CardSync::Refuse) {
            if (emusync::sameCard(card, adopted)) adopted.clear();
            return false;
        }
        if (what == emusync::CardSync::Forget) emusync::forgetCard(&base, card);
        if (!emusync::cardMarked(base, card)) emusync::markCard(&base, card);
        if (adopted == emusync::cardKeyId(card)) adopted = card;
        base = emusync::baseLoad(emusync::baseSave(base));   // as the next sync finds it
        return true;
    }
    bool asks(const std::string& card) const {
        return in(card) == emusync::CardStep::New && emusync::cardSeen(base, card) == emusync::Seen::Others;
    }
};

std::string sector(size_t size, std::initializer_list<std::pair<size_t, std::string>> parts) {
    std::string s(size, '\0');
    for (const auto& p : parts) s.replace(p.first, p.second.size(), p.second);
    return s;
}

}  // namespace

// The update: the card in is the one adopted, nothing is asked, its records count on, and it is known by
// its serial from then on.
TEST(EmuSyncCard, TheFirstRunAfterAnUpdateAsksNothing) {
    Device d = Device::before();
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCardA));
    ASSERT_TRUE(d.sync(kCardA));
    EXPECT_EQ(kCardA, d.adopted);
    EXPECT_EQ((emusync::State{100, 200, 7}), d.base[fileKey(kCube)]);
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCardA));
    EXPECT_TRUE(d.sync(kCardA));
}

// The fault: another card under the same name was synced by the first one's records.
TEST(EmuSyncCard, AnotherCardUnderTheSameNameIsAskedAboutAndNotSynced) {
    Device d = Device::withA();
    EXPECT_TRUE(d.asks(kCardB));
    EXPECT_FALSE(emusync::sameCard(kCardB, d.adopted));   // so no sync before a game either
    const emusync::Base records = d.base;
    EXPECT_FALSE(d.sync(kCardB));   // one that was on its way when the cards were changed
    EXPECT_EQ(records, d.base);
    EXPECT_EQ(kCardA, d.adopted);
}

TEST(EmuSyncCard, NotNowLeavesThatCardAloneAndTheFirstOneGoesOn) {
    Device d = Device::withA();
    d.skipped = kCardB;
    EXPECT_EQ(emusync::CardStep::Leave, d.in(kCardB));
    EXPECT_FALSE(emusync::sameCard(kCardB, d.adopted));
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCardA));   // back in the same boot: neither left alone nor asked about
    EXPECT_TRUE(d.sync(kCardA));
    EXPECT_EQ(1u, d.base.count(fileKey(kCube)));
}

// Adopted after the question: nothing the first card had counts as deleted on this one.
TEST(EmuSyncCard, AnAdoptedCardIsAsOneNeverSynced) {
    Device d = Device::withA();
    d.adopted.clear();   // emuSdAdoptBegin
    ASSERT_TRUE(d.sync(kCardB, true));
    EXPECT_EQ(emusync::State{}, d.base[fileKey(kCube)]);
    EXPECT_EQ(0u, d.base.count(emusync::baseKey(kCube, "\x1e", "/data/data/org.ppsspp.ppsspp")));
    ASSERT_EQ(1u, d.base.count(fileKey("")));   // what the first card brought is told as another card's
    EXPECT_NE(emusync::hash(kCube), d.base[fileKey("")].hash);
    d.base[fileKey(kCube, "b.xml")] = {1, 2, 3};
    ASSERT_TRUE(d.sync(kCardB, true));   // run again (it stopped early): its own records stay
    EXPECT_EQ((emusync::State{1, 2, 3}), d.base[fileKey(kCube, "b.xml")]);
}

// The player's RetroArch profiles came from the first card in one go, so by their times they look like the
// ones RetroArch unpacked (unpackedTogether): only their records' keys say they are not. On a card formatted
// anew, or another one adopted, they must still be known, and go there.
TEST(EmuSyncCard, ThePlayersControllerProfilesGoToTheNewCardToo) {
    const std::string profile = emusync::baseKey(kCube, "retroarch", "autoconfig/android/My Pad.cfg");
    for (const std::string& card : {emusync::cardKey(kCube, "7777-0001"), kCardB}) {
        Device d = Device::withA();
        d.base[profile] = {100, 200, 7};
        d.adopted.clear();   // emuSdAdoptBegin
        ASSERT_TRUE(d.sync(card, true));
        ASSERT_EQ(1u, d.base.count(profile)) << card;
        const emusync::State s = d.base[profile];
        EXPECT_EQ(Act::ToCard, emusync::decide(emusync::recordCounts(s, -1), s.app, s.card, 100, -1));   // not deleted here
        EXPECT_EQ(emusync::Seen::This, emusync::cardSeen(d.base, card));
        EXPECT_TRUE(d.asks(kCardA));   // the blank records do not make the first card this one
    }
}

TEST(EmuSyncCard, TheFirstCardBackAfterAnotherWasAdoptedIsAskedAbout) {
    Device d = Device::withA();
    d.adopted.clear();
    ASSERT_TRUE(d.sync(kCardB, true));
    EXPECT_TRUE(d.asks(kCardA));   // also when the other's adoption did not finish
    d.adopted = kCardB;
    EXPECT_TRUE(d.asks(kCardA));
    EXPECT_FALSE(d.sync(kCardA));
}

TEST(EmuSyncCard, TheFirstCardBackBeforeTheOthersSyncRanGoesOn) {
    Device d = Device::withA();
    d.adopted.clear();
    EXPECT_FALSE(d.asks(kCardA));
    EXPECT_EQ(emusync::Seen::This, emusync::cardSeen(d.base, kCardA));
}

// Its serial cannot be read, or is 0: known by the id, as before, and what is known stays.
TEST(EmuSyncCard, AnUnreadableSerialIsAsBefore) {
    Device d = Device::withA();
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCube));
    ASSERT_TRUE(d.sync(kCube));
    EXPECT_EQ(kCardA, d.adopted);
    EXPECT_TRUE(d.asks(kCardB));
    Device old = Device::before();   // never readable
    ASSERT_TRUE(old.sync(kCube));
    EXPECT_EQ(kCube, old.adopted);
    EXPECT_FALSE(emusync::cardMarked(old.base, kCube));
}

// Formatted anew it has another serial: as a card never synced, so nothing is deleted for being gone.
TEST(EmuSyncCard, AFormattedCardIsANewOne) {
    Device d = Device::withA();
    const std::string formatted = emusync::cardKey(kCube, "7777-0001");
    EXPECT_EQ(emusync::CardStep::New, d.in(formatted));
    ASSERT_TRUE(d.sync(formatted, true));
    EXPECT_EQ(emusync::State{}, d.base[fileKey(kCube)]);
}

// A copy made whole on a PC has the same serial: as before.
TEST(EmuSyncCard, AClonedCardIsTheSameOne) {
    const Device d = Device::withA();
    EXPECT_EQ(emusync::CardStep::Keep, d.in(emusync::cardKey(kCube, "9602-C755")));
}

// A USB drive mounted first takes ...0001 and the card is ...0002: asked about, as before.
TEST(EmuSyncCard, TheCardUnderAnotherNameIsAskedAbout) {
    const Device d = Device::withA();
    EXPECT_TRUE(d.asks(emusync::cardKey(kCube2, "9602-C755")));
    EXPECT_TRUE(Device::before().asks(kCube2));
}

// Power lost between the records' mark and the property: the property still has the id alone.
TEST(EmuSyncCard, TheRecordsMarkAloneKeepsAnotherCardOut) {
    Device d = Device::withA();
    d.adopted = kCube;
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCardB));
    EXPECT_FALSE(d.sync(kCardB));
    EXPECT_TRUE(d.adopted.empty());
    EXPECT_TRUE(d.asks(kCardB));
}

// Move Emulator Files to microSD chose the other card: no question, but not by the first one's records.
TEST(EmuSyncCard, ACardAdoptedByAMoveFromTheMenu) {
    Device d = Device::withA();
    d.adopted = kCardB;
    ASSERT_TRUE(d.sync(kCardB));
    EXPECT_EQ(emusync::State{}, d.base[fileKey(kCube)]);
    EXPECT_EQ(kCardB, d.adopted);
}

TEST(EmuSyncCard, AFailedAdoptionHoldsForThatCardOnly) {
    Device d = Device::withA();
    d.failed = kCardB;
    EXPECT_EQ(emusync::CardStep::Leave, d.in(kCardB));
    EXPECT_EQ(emusync::CardStep::New, d.in(emusync::cardKey(kCube, "7777-0001")));
    d.failed = kCardA;
    EXPECT_EQ(emusync::CardStep::Keep, d.in(kCardA));   // the one adopted is kept in step all the same
    EXPECT_FALSE(emusync::sameCard("", kCardA));
    EXPECT_FALSE(emusync::sameCard("", ""));
}

TEST(EmuSyncCard, SerialsOfTheFilesystemsACardCanHave) {
    const std::string sig("\x55\xAA", 2), serial("\x55\xC7\x02\x96", 4), uuid("\x01\x23\x45\x67\x89\xAB\xCD\xEF\x01\x23\x45\x67\x89\xAB\xCD\xEF", 16);
    const std::string jump("\xEB\x58\x90", 3), sector512("\x00\x02", 2), fats("\x02", 1), ext("\x29", 1), fatSize("\x10\x00", 2);
    EXPECT_EQ("9602-C755", emusync::volumeSerial(sector(2048, {{3, "EXFAT   "}, {100, serial}, {510, sig}})));
    EXPECT_EQ("9602-C755", emusync::volumeSerial(sector(2048, {{0, jump}, {11, sector512}, {16, fats}, {66, ext}, {67, serial}, {510, sig}})));   // FAT32
    EXPECT_EQ("9602-C755", emusync::volumeSerial(sector(2048, {{0, jump}, {11, sector512}, {16, fats}, {22, fatSize}, {38, ext}, {39, serial}, {510, sig}})));   // FAT16
    EXPECT_EQ("000000009602C755", emusync::volumeSerial(sector(2048, {{3, "NTFS    "}, {72, serial}, {510, sig}})));
    EXPECT_EQ("0123456789ABCDEF0123456789ABCDEF", emusync::volumeSerial(sector(2048, {{1080, "\x53\xEF"}, {1128, uuid}})));   // ext4
    EXPECT_EQ("0123456789ABCDEF0123456789ABCDEF", emusync::volumeSerial(sector(2048, {{1024, "\x10\x20\xF5\xF2"}, {1132, uuid}})));   // f2fs
    // None: 0, a FAT without the field, a short read, another filesystem.
    EXPECT_EQ("", emusync::volumeSerial(sector(2048, {{3, "EXFAT   "}, {510, sig}})));
    EXPECT_EQ("", emusync::volumeSerial(sector(2048, {{0, jump}, {11, sector512}, {16, fats}, {67, serial}, {510, sig}})));
    EXPECT_EQ("", emusync::volumeSerial(sector(100, {{3, "EXFAT   "}})));
    EXPECT_EQ("", emusync::volumeSerial(std::string()));
    EXPECT_EQ("", emusync::volumeSerial(std::string(2048, '\0')));
}
