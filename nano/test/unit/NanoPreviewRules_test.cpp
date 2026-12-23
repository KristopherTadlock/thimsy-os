#include <gtest/gtest.h>

#include "NanoPreviewRules.h"

using namespace nanopreview;

namespace {

MayWrite may(bool stateFound, bool stateLoaded, bool sramFound, bool sramLoaded) {
    Restored state, sram;
    state.found = stateFound;
    state.loaded = stateLoaded;
    sram.found = sramFound;
    sram.loaded = sramLoaded;
    return mayWrite(state, sram);
}

}  // namespace

// The player's resume point was read by the core: the preview went on from it.
TEST(PreviewRules, ARestoredGameWritesBothBack) {
    const MayWrite both = may(true, true, true, true);
    EXPECT_TRUE(both.state);
    EXPECT_TRUE(both.sram);
}

// The case that lost a save: a state of another build of the core (or a damaged one) is refused, the game
// starts from its title, and that start was written over the state and the battery save.
TEST(PreviewRules, ARefusedStateLeavesBothFilesAlone) {
    for (bool sramLoaded : {false, true}) {
        const MayWrite none = may(true, false, true, sramLoaded);
        EXPECT_FALSE(none.state);
        EXPECT_FALSE(none.sram);
    }
    EXPECT_FALSE(may(true, false, false, false).sram);
}

// No state, and a battery save the core did not take: a state of that game would hold an empty save.
TEST(PreviewRules, ABatterySaveNotTakenLeavesBothFilesAlone) {
    const MayWrite none = may(false, false, true, false);
    EXPECT_FALSE(none.state);
    EXPECT_FALSE(none.sram);
}

// The state brought the battery save with it, but the file holds more than the core would write.
TEST(PreviewRules, ALongerBatterySaveIsNotCutByARestoredGame) {
    const MayWrite one = may(true, true, true, false);
    EXPECT_TRUE(one.state);
    EXPECT_FALSE(one.sram);
}

// A game that never saved, and one with a battery save only, are written as before.
TEST(PreviewRules, NothingThereIsNothingToLose) {
    EXPECT_TRUE(may(false, false, false, false).state);
    EXPECT_TRUE(may(false, false, false, false).sram);
    EXPECT_TRUE(may(false, false, true, true).state);
    EXPECT_TRUE(may(false, false, true, true).sram);
}

// A Game Boy Advance save of 4 bytes here, in a core that has room for 8 until it knows the kind.
TEST(PreviewRules, AShorterBatterySaveIsLoaded) {
    uint8_t core[8];
    memset(core, 0xff, sizeof(core));
    EXPECT_TRUE(loadSram(core, sizeof(core), {1, 2, 3, 4}));
    const uint8_t want[8] = {1, 2, 3, 4, 0xff, 0xff, 0xff, 0xff};
    EXPECT_EQ(0, memcmp(want, core, sizeof(core)));
}

TEST(PreviewRules, ALongerBatterySaveGoesInAsFarAsItFits) {
    uint8_t core[3] = {9, 9, 9};   // the last one is not the core's
    EXPECT_FALSE(loadSram(core, 2, {1, 2, 3}));
    EXPECT_EQ(1, core[0]);
    EXPECT_EQ(2, core[1]);
    EXPECT_EQ(9, core[2]);
}

TEST(PreviewRules, AnEmptyBatterySaveOrACoreWithoutOneIsNotLoaded) {
    uint8_t core[2] = {9, 9};
    EXPECT_FALSE(loadSram(core, 2, {}));
    EXPECT_FALSE(loadSram(nullptr, 2, {1}));
    EXPECT_FALSE(loadSram(core, 0, {1}));
    EXPECT_EQ(9, core[0]);
}

// RetroArch's SaveRAM Compression, not unpacked (a damaged file): its bytes are no save, and it stays as it is.
TEST(PreviewRules, ACompressedBatterySaveIsNotLoadedAsItIs) {
    const std::vector<uint8_t> packed = {'#', 'R', 'Z', 'I', 'P', 'v', 1, '#', 0, 0};
    uint8_t core[32] = {9};
    EXPECT_FALSE(loadSram(core, sizeof(core), packed));
    EXPECT_EQ(9, core[0]);
    EXPECT_FALSE(may(false, false, true, false).sram);
    EXPECT_FALSE(isRzip({'#', 'R', 'Z'}));
}

// What lies beside the game in the cache. The clock file was taken for the game itself.
TEST(PreviewRules, SavesAndPicturesAreNotTheGame) {
    for (const char* name : {"Pokemon Gold.srm", "Pokemon Gold.rtc", "Pokemon Gold.state", "Pokemon Gold.state.auto",
                             "Pokemon Gold.state.auto.png", "Pokemon Gold.sav", "Sonic CD.brm", "Pokemon Gold.gbc.tmp.812"})
        EXPECT_TRUE(isCacheExtra(name)) << name;
    for (const char* name : {"Pokemon Gold.gbc", "Pokemon Gold.zip", "Dr. Mario.nes", "Chrono Trigger (USA).sfc"})
        EXPECT_FALSE(isCacheExtra(name)) << name;
}

// The arcade cores open their .zip sets themselves; a console core would run the archive's bytes.
TEST(PreviewRules, AnArchiveGoesOnlyToACoreThatOpensIt) {
    EXPECT_TRUE(coreTakesFile("/c/rom/kof98.zip", "zip", false));
    EXPECT_TRUE(coreTakesFile("/c/rom/kof98.7z", "cue|ccd|ZIP|7z", false));
    EXPECT_TRUE(coreTakesFile("/c/rom/kof98.zip", "bin", true));   // the core forbids unpacking
    EXPECT_FALSE(coreTakesFile("/c/rom/Zelda.7z", "smc|sfc|swc|fig", false));
    EXPECT_FALSE(coreTakesFile("/c/rom/Zelda.ZIP", "smc|sfc|swc|fig", false));
    EXPECT_FALSE(coreTakesFile("/c/rom/Zelda.zip", "zipx|gzip|", false));   // whole endings only
    EXPECT_FALSE(coreTakesFile("/c/rom/Zelda.zip", nullptr, false));
}

TEST(PreviewRules, AnUnpackedGameGoesToAnyCore) {
    EXPECT_TRUE(coreTakesFile("/c/rom/Zelda.sfc", "smc|sfc", false));
    EXPECT_TRUE(coreTakesFile("/c/rom/Zelda.sfc", nullptr, false));
    EXPECT_TRUE(coreTakesFile("/c.zip/rom/Zelda", "smc", false));
}

// Red, green, blue and white of libretro's 0RGB1555 as GL's 5_5_5_1, opaque; the row's gap is left out.
TEST(PreviewRules, Colours1555AreMovedToGlsOrder) {
    const uint16_t in[6] = {0x7c00, 0x03e0, 0xdead, 0x001f, 0x7fff, 0xdead};
    std::vector<uint16_t> out;
    from0rgb1555(in, 2, 2, 6, &out);
    const std::vector<uint16_t> want = {0xf801, 0x07c1, 0x003f, 0xffff};
    EXPECT_EQ(want, out);
}
