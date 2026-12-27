// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <cstring>
#include <string>

#include "core/Ladder.h"
#include "core/LaunchInfo.h"
#include "core/MissRecord.h"
#include "gtest/gtest.h"
#include "thimsy/config.h"

using namespace thimsy::stage;

TEST(LaunchInfo, ReadsTheFieldsItUses) {
    LaunchInfo l;
    std::string err;
    ASSERT_TRUE(parseLaunchInfo(R"({"definition":"retroarch","kind":"retroarch",
        "argv":["/usr/bin/retroarch","-L","/usr/lib/libretro/snes9x_libretro.so","/storage/roms/snes/a.sfc"],
        "rom":"/storage/roms/snes/a.sfc","display":"kms","first_frame_timeout_s":15,"output":"DSI-1",
        "close":"retroarch","close_grace_ms":5000,"close_clean":true,
        "something_new":[1,2]})", &l, &err)) << err;
    EXPECT_EQ(l.definition, "retroarch");
    EXPECT_EQ(l.kind, "retroarch");
    EXPECT_EQ(l.argv.size(), 4u);
    EXPECT_EQ(l.rom, "/storage/roms/snes/a.sfc");
    EXPECT_EQ(l.closeGraceMs, 5000);
    EXPECT_TRUE(l.closeClean);
    EXPECT_EQ(l.output, "DSI-1");
    EXPECT_TRUE(l.retroarch());
}

// The session starts a ROM whose name is no UTF-8 (Latin-1 on an ext4 drive or a share): so does the stage.
TEST(LaunchInfo, ReadsAFileNameThatIsNoUtf8) {
    LaunchInfo l;
    std::string err;
    ASSERT_TRUE(parseLaunchInfo("{\"definition\":\"retroarch\",\"argv\":[\"/usr/bin/retroarch\",\"/r/Pok\xe9mon.gb\"],"
                                "\"rom\":\"/r/Pok\xe9mon.gb\"}", &l, &err)) << err;
    ASSERT_EQ(l.argv.size(), 2u);
    EXPECT_EQ(l.argv[1], "/r/Pok\xe9mon.gb");
    EXPECT_EQ(l.rom, "/r/Pok\xe9mon.gb");
}

TEST(LaunchInfo, Defaults) {
    LaunchInfo l;
    ASSERT_TRUE(parseLaunchInfo(R"({"definition":"ppsspp"})", &l));
    EXPECT_EQ(l.display, "kms");
    EXPECT_EQ(l.closeGraceMs, LadderConfig().graceMs);
    EXPECT_FALSE(l.closeClean);
    EXPECT_FALSE(l.retroarch());
}

TEST(LaunchInfo, RetroArchByKindByArgvOrByTheCloseField) {
    LaunchInfo l;
    ASSERT_TRUE(parseLaunchInfo(R"({"definition":"x","argv":["/opt/ra/retroarch","--verbose"]})", &l));
    EXPECT_TRUE(l.retroarch());
    ASSERT_TRUE(parseLaunchInfo(R"({"definition":"x","kind":"retroarch","close":"sigterm"})", &l));
    EXPECT_FALSE(l.retroarch());
    ASSERT_TRUE(parseLaunchInfo(R"({"definition":"x","kind":"standalone","close":"retroarch"})", &l));
    EXPECT_TRUE(l.retroarch());
}

TEST(LaunchInfo, Refusals) {
    LaunchInfo l;
    std::string err;
    EXPECT_FALSE(parseLaunchInfo("[]", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"kind":"port"})", &l, &err));
    EXPECT_NE(err.find("definition"), std::string::npos);
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","argv":"retroarch"})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","close":"kill"})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","close_grace_ms":-1})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","close_grace_ms":60001})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","close_grace_ms":"15000"})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo(R"({"definition":"x","close_clean":"true"})", &l, &err));
    EXPECT_FALSE(parseLaunchInfo("{", &l, &err));
}

TEST(MissRecord, APortIsKeyedByItsScript) {
    LaunchInfo l;
    l.definition = "portmaster";
    l.kind = "port";
    l.rom = "/storage/roms/ports/Cave Story.sh";
    const std::string key = missKey(l);
    EXPECT_EQ(key.compare(0, kMissPrefix.size(), kMissPrefix), 0);
    EXPECT_NE(key.find(".port.Cave_Story_sh."), std::string::npos) << key;
    EXPECT_TRUE(thimsy::isValidKey(key)) << key;
    // Another folder, the same name: another key.
    LaunchInfo m = l;
    m.rom = "/storage/sd/ports/Cave Story.sh";
    EXPECT_NE(missKey(m), key);
}

TEST(MissRecord, APortWithNoRomUsesItsLastArgument) {
    LaunchInfo l;
    l.definition = "portmaster";
    l.kind = "port";
    l.argv = {"/bin/sh", "/storage/roms/ports/Doom.sh"};
    EXPECT_NE(missKey(l).find(".port.Doom_sh."), std::string::npos);
}

TEST(MissRecord, OtherGamesAreKeyedByDefinitionAndRom) {
    LaunchInfo l;
    l.definition = "seedlessds";
    l.rom = "/storage/roms/nds/Pokémon (Europe).nds";
    const std::string key = missKey(l);
    EXPECT_EQ(key.compare(0, kMissPrefix.size() + 11, kMissPrefix + "seedlessds."), 0) << key;
    EXPECT_TRUE(thimsy::isValidKey(key)) << key;
    l.rom.clear();
    EXPECT_EQ(missKey(l), kMissPrefix + "seedlessds");
    l.definition.clear();
    EXPECT_EQ(missKey(l), "");
}

TEST(MissRecord, LongNamesStayAValidKey) {
    LaunchInfo l;
    l.definition = std::string(200, 'd');
    l.rom = "/x/" + std::string(300, 'r') + ".bin";
    const std::string key = missKey(l);
    EXPECT_TRUE(thimsy::isValidKey(key)) << key;
    EXPECT_LE(key.size(), 255u);
}

TEST(MissRecord, TheValueIsTheDateAndTheReasonWithinTheStoresLimit) {
    EXPECT_EQ(missValue("2026-12-08", "static binary"), "2026-12-08 static binary");
    EXPECT_EQ(missValue("2026-12-08", ""), "2026-12-08");
    const std::string v = missValue("2026-12-08", std::string(200, 'x'));
    EXPECT_EQ(v.size(), thimsy::kMaxValueLength);
    EXPECT_EQ(missValue("2026-12-08", "a\nb"), "2026-12-08 a?b");
}

TEST(MissRecord, Fnv1a) {
    EXPECT_EQ(fnv1a32(""), 2166136261u);
    EXPECT_EQ(fnv1a32("a"), 0xe40c292cu);
}
