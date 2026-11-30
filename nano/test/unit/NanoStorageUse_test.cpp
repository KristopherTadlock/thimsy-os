#include <gtest/gtest.h>

#include "NanoStorageUse.h"

using namespace nanostorage;

namespace {

Attached dev(const std::string& id, int slot, uint64_t seq, bool settings = true) {
    Attached a;
    a.id = id;
    a.slot = slot;
    a.seq = seq;
    a.holdsSettings = settings;
    return a;
}

}  // namespace

TEST(StorageUse, TheRememberedValue) {
    EXPECT_EQ(parseRemembered("9602-C755"), "9602-C755");
    EXPECT_EQ(parseRemembered(" 9602-C755\n"), "9602-C755");
    EXPECT_EQ(parseRemembered("0b1c2d3e-0000-4000-8000-00000000abcd"), "0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_EQ(parseRemembered(""), "");
    EXPECT_EQ(parseRemembered("/storage/9602-C755"), "");  // a path, not an id
    EXPECT_EQ(parseRemembered("96 02"), "");
    EXPECT_EQ(parseRemembered(std::string(65, 'A')), "");
}

// A2: the device last used is used at once after a reboot; no prompt.
TEST(StorageUse, AtStartTheRememberedDeviceIsUsedWithNoPrompt) {
    Decision d = atStart(true, "9602-C755", {dev("9602-C755", 2, 0)});
    EXPECT_EQ(d.act, Act::Use);
    EXPECT_EQ(d.id, "9602-C755");
    // Beside another that holds settings: still used at once, and the other is not asked about.
    d = atStart(true, "9602-C755", {dev("1234-ABCD", 1, 0), dev("9602-C755", 2, 0)});
    EXPECT_EQ(d.act, Act::Use);
    EXPECT_EQ(d.id, "9602-C755");
}

TEST(StorageUse, AtStartANewDeviceIsAskedAboutAndSeveralAreListed) {
    Decision d = atStart(true, "9602-C755", {dev("1234-ABCD", 2, 0)});
    EXPECT_EQ(d.act, Act::Ask);
    EXPECT_EQ(d.id, "1234-ABCD");
    d = atStart(true, "", {dev("AAAA-0002", 3, 0), dev("AAAA-0001", 2, 0)});
    EXPECT_EQ(d.act, Act::List);
    EXPECT_EQ(d.ids, (std::vector<std::string>{"AAAA-0001", "AAAA-0002"}));  // slot order
    EXPECT_EQ(atStart(true, "9602-C755", {}).act, Act::None);
}

// OA-60 Q32: not set up for external storage, no prompt and nothing used.
TEST(StorageUse, NotSetUpUsesAndAsksNothing) {
    EXPECT_EQ(atStart(false, "9602-C755", {dev("9602-C755", 2, 0)}).act, Act::None);
    EXPECT_EQ(onAttach(false, "9602-C755", "", dev("9602-C755", 2, 5)).act, Act::None);
}

// A2: the same card removed and put back is used at once; a new card asks to switch.
TEST(StorageUse, TheSameCardPutBackIsUsedAtOnce) {
    Decision d = onAttach(true, "9602-C755", "", dev("9602-C755", 2, 7));
    EXPECT_EQ(d.act, Act::Use);
    EXPECT_EQ(d.id, "9602-C755");
}

TEST(StorageUse, ANewCardAsksToSwitch) {
    Decision d = onAttach(true, "9602-C755", "9602-C755", dev("1234-ABCD", 3, 8));
    EXPECT_EQ(d.act, Act::Ask);
    EXPECT_EQ(d.id, "1234-ABCD");
    // With nothing in use, any new device is asked about, settings or not.
    d = onAttach(true, "9602-C755", "", dev("1234-ABCD", 3, 8, false));
    EXPECT_EQ(d.act, Act::Ask);
    // While one is in use, one with no settings is not (§4.4).
    EXPECT_EQ(onAttach(true, "9602-C755", "9602-C755", dev("1234-ABCD", 3, 8, false)).act, Act::None);
}

TEST(StorageUse, YesIsRememberedAndNoIsNot) {
    EXPECT_EQ(rememberAfter("9602-C755", "1234-ABCD", true), "1234-ABCD");
    EXPECT_EQ(rememberAfter("9602-C755", "1234-ABCD", false), "9602-C755");
    EXPECT_EQ(rememberAfter("", "1234-ABCD", false), "");
    EXPECT_EQ(rememberAfter("9602-C755", "", true), "9602-C755");  // "None" in the list
    // After "No", the same device is asked about again at its next attachment.
    EXPECT_EQ(onAttach(true, "9602-C755", "", dev("1234-ABCD", 3, 9)).act, Act::Ask);
}

// A54: clones are one card. Of clones attached at once, the one attached first is used, or at start
// the lower slot; a clone of the card in use is ignored.
TEST(StorageUse, ClonesAreOneCard) {
    std::vector<Attached> one = oneOfEach({dev("9602-C755", 3, 4), dev("9602-C755", 2, 6)});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].slot, 3);  // attached first
    one = oneOfEach({dev("9602-C755", 3, 0), dev("9602-C755", 2, 0)});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].slot, 2);  // both there at start: the lower slot
    // A clone of the remembered card is that card.
    Decision d = atStart(true, "9602-C755", {dev("9602-C755", 3, 0), dev("9602-C755", 2, 0)});
    EXPECT_EQ(d.act, Act::Use);
    // Two clones of a new card are asked about once, not listed as two.
    d = atStart(true, "", {dev("1234-ABCD", 3, 0), dev("1234-ABCD", 2, 0)});
    EXPECT_EQ(d.act, Act::Ask);
    EXPECT_EQ(onAttach(true, "9602-C755", "9602-C755", dev("9602-C755", 3, 9)).act, Act::None);
}

// A6: the device in use left while others are still attached: they are asked about as at start; a
// clone of the one that left is that card, used at once.
TEST(StorageUse, TheDeviceInUseLeft) {
    EXPECT_EQ(onInUseLeft(true, "9602-C755", {dev("1234-ABCD", 3, 2)}).act, Act::Ask);
    EXPECT_EQ(onInUseLeft(true, "9602-C755", {dev("9602-C755", 3, 2)}).act, Act::Use);
    EXPECT_EQ(onInUseLeft(true, "9602-C755", {}).act, Act::None);
}
