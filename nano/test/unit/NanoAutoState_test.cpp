// NanoAutoState: RetroArch's Auto Save State and Auto Load State as the user has them, what a launch gives
// RetroArch, and the auto states Quick Resume made (CU-AUTOSAVE-OFF-1).
#include <gtest/gtest.h>

#include "NanoAutoState.h"

using namespace android::nanoautostate;

namespace {

AutoStateRecord record(AutoState user, AutoState appended, const char* stamp) {
    AutoStateRecord r;
    r.present = true;
    r.user = user;
    r.appended = appended;
    r.stamp = stamp;
    return r;
}

const AutoState kOff, kSave{true, false}, kLoad{false, true}, kBoth{true, true};
const char kPath[] = "/storage/roms/snes/a game.state.auto";

QuickResumeStates madeOne(const char* stamp) {
    QuickResumeStates s;
    s.pending = kPath;
    noteSaved(&s, stamp);
    return s;
}

}  // namespace

// The owner's decision of 2026-12-23: a user who set neither has both off, Quick Resume on or not.
TEST(NanoAutoState, BothAreOffByDefault) {
    const AutoState user = userAutoState(autoStateIn(""), "", AutoStateRecord());
    EXPECT_FALSE(user.save || user.load);
    const AutoState given = appendedAutoState(user, false);
    EXPECT_FALSE(given.save || given.load);
}

TEST(NanoAutoState, AResumeLoadsOnceAndNeverSavesByItself) {
    EXPECT_FALSE(appendedAutoState(kOff, true).save);
    EXPECT_TRUE(appendedAutoState(kOff, true).load);
    EXPECT_FALSE(appendedAutoState(kOff, false).load);
}

TEST(NanoAutoState, TheUsersOwnSettingsArePassedOn) {
    EXPECT_TRUE(appendedAutoState(kSave, false).save);
    EXPECT_FALSE(appendedAutoState(kSave, false).load);
    EXPECT_FALSE(appendedAutoState(kLoad, false).save);
    EXPECT_TRUE(appendedAutoState(kLoad, false).load);
}

TEST(NanoAutoState, ReadsTheTwoKeysOfRetroArchsFile) {
    AutoState s = autoStateIn("# savestate_auto_save = \"true\"\nsavestate_auto_load = \"true\"\r\n"
                              "savestate_auto_index = \"true\"\n");
    EXPECT_FALSE(s.save);
    EXPECT_TRUE(s.load);
    s = autoStateIn("savestate_auto_load = \"false\"\n  savestate_auto_save = true");
    EXPECT_TRUE(s.save);
    EXPECT_FALSE(s.load);
}

// An older image gave every launch auto save for Quick Resume, and RetroArch wrote it into its file.
TEST(NanoAutoState, AnOlderImagesTrueIsNotTheUsers) {
    // Its record: the user's both off, auto save given ("0010"), after a resume "0011".
    EXPECT_FALSE(userAutoState(kSave, "2 9", parseAutoStateRecord("0010 1 9")).save);
    const AutoState s = userAutoState(kBoth, "2 9", parseAutoStateRecord("0011 1 9"));
    EXPECT_FALSE(s.save || s.load);
    // RetroArch did not write its file (a crash, a power cut): off all the same.
    EXPECT_FALSE(userAutoState(kSave, "1 9", parseAutoStateRecord("0010 1 9")).save);
    // One the user had on stays on.
    EXPECT_TRUE(userAutoState(kSave, "2 9", parseAutoStateRecord("1010 1 9")).save);
    EXPECT_TRUE(userAutoState(kBoth, "2 9", parseAutoStateRecord("0111 1 9")).load);
    // And one the user turned off in RetroArch while it was given stays off.
    EXPECT_FALSE(userAutoState(kOff, "2 9", parseAutoStateRecord("1010 1 9")).save);
}

TEST(NanoAutoState, AChangeInRetroArchIsTheUsers) {
    const AutoStateRecord off = record(kOff, kOff, "1 9");
    EXPECT_TRUE(userAutoState(kSave, "2 9", off).save);
    EXPECT_TRUE(userAutoState(kLoad, "2 9", off).load);
    const AutoStateRecord on = record(kBoth, kBoth, "1 9");
    EXPECT_FALSE(userAutoState(kLoad, "2 9", on).save);
    EXPECT_FALSE(userAutoState(kSave, "2 9", on).load);
}

TEST(NanoAutoState, TheResumesAutoLoadIsNotTheUsers) {
    const AutoStateRecord resume = record(kOff, appendedAutoState(kOff, true), "1 9");
    EXPECT_FALSE(userAutoState(kLoad, "2 9", resume).load);
    EXPECT_FALSE(userAutoState(kLoad, "1 9", resume).load);
}

TEST(NanoAutoState, TheRecordsTextBothWays) {
    const AutoStateRecord r = record(kSave, kBoth, "1734890000.5 99");
    EXPECT_EQ(autoStateRecordText(r), "1011 1734890000.5 99");
    const AutoStateRecord back = parseAutoStateRecord("1011 1734890000.5 99");
    EXPECT_TRUE(back.present && back.user.save && !back.user.load && back.appended.save && back.appended.load);
    EXPECT_EQ(back.stamp, r.stamp);
    EXPECT_TRUE(parseAutoStateRecord("0000 ").present);   // no retroarch.cfg yet
    for (const char* bad : {"", "1011", "10112", "10x1 5", "1", "1011x5"}) EXPECT_FALSE(parseAutoStateRecord(bad).present) << bad;
    EXPECT_EQ(autoStateRecordText(AutoStateRecord()), "");
}

TEST(NanoAutoState, AResumeNeedsASavedRecord) {
    EXPECT_TRUE(resumeAllowed("saved"));
    EXPECT_FALSE(resumeAllowed(""));
    EXPECT_FALSE(resumeAllowed("graceful"));   // an older image's: a clean exit, with a state or without
    EXPECT_FALSE(resumeAllowed("term"));
}

TEST(NanoAutoState, APowerOffSavesOnlyWithQuickResumeOnAtTheLaunchAndNow) {
    EXPECT_TRUE(saveAtPowerOff(true, true));
    EXPECT_FALSE(saveAtPowerOff(true, false));
    EXPECT_FALSE(saveAtPowerOff(false, true));
}

// ---- The states Quick Resume made ----

TEST(NanoAutoState, AutoLoadAloneDoesNotGetQuickResumesStateAgain) {
    const QuickResumeStates s = madeOne("5.1 100");
    EXPECT_FALSE(putsAside(s, kLoad, true, kPath, "5.1 100"));    // the resume itself loads it
    EXPECT_TRUE(putsAside(s, kLoad, false, kPath, "5.1 100"));    // every launch after it
    EXPECT_FALSE(putsAside(s, kOff, false, kPath, "5.1 100"));    // nothing loads it: it stays where it is
    EXPECT_FALSE(putsAside(s, kBoth, false, kPath, "5.1 100"));   // the user's Auto Save goes on from it
}

TEST(NanoAutoState, AStateThatIsNotQuickResumesIsLeftAlone) {
    const QuickResumeStates s = madeOne("5.1 100");
    EXPECT_FALSE(putsAside(s, kLoad, false, kPath, "6.0 100"));   // written again since: the user's
    EXPECT_FALSE(putsAside(s, kLoad, false, kPath, ""));          // none there
    EXPECT_FALSE(putsAside(s, kLoad, false, "/storage/roms/snes/b.state.auto", "5.1 100"));
    EXPECT_FALSE(putsAside(QuickResumeStates(), kLoad, false, kPath, "5.1 100"));
    EXPECT_FALSE(putsAside(s, kLoad, false, "", "5.1 100"));
}

TEST(NanoAutoState, OnlyASavedPowerOffMakesOne) {
    QuickResumeStates s;
    s.pending = kPath;
    EXPECT_FALSE(putsAside(s, kLoad, false, kPath, "5.1 100"));   // noted at the launch, no power off yet
    noteSaved(&s, "");                                             // recorded, and the file is not there
    EXPECT_TRUE(s.pending.empty());
    EXPECT_TRUE(s.made.empty());
    noteSaved(&s, "5.1 100");                                      // nothing pending: nothing noted
    EXPECT_TRUE(s.made.empty());
}

TEST(NanoAutoState, WhatALaunchNotes) {
    EXPECT_EQ(pendingFor(true, kOff, kPath), kPath);
    EXPECT_EQ(pendingFor(true, kLoad, kPath), kPath);
    EXPECT_EQ(pendingFor(true, kSave, kPath), "");    // every auto state is the user's
    EXPECT_EQ(pendingFor(false, kOff, kPath), "");
    EXPECT_EQ(pendingFor(true, kOff, "/a\tb.state.auto"), "");
}

TEST(NanoAutoState, ASecondPowerOffReplacesTheEntry) {
    QuickResumeStates s = madeOne("5.1 100");
    s.pending = kPath;
    noteSaved(&s, "7.0 100");
    ASSERT_EQ(s.made.size(), 1u);
    EXPECT_TRUE(putsAside(s, kLoad, false, kPath, "7.0 100"));
}

TEST(NanoAutoState, TheListsTextBothWays) {
    QuickResumeStates s = madeOne("5.1 100");
    s.pending = "/storage/roms/b.state.auto";
    const std::string text = quickResumeStatesText(s);
    EXPECT_EQ(text, std::string("pending\t/storage/roms/b.state.auto\n5.1 100\t") + kPath + "\n");
    const QuickResumeStates back = quickResumeStatesIn(text);
    EXPECT_EQ(back.pending, s.pending);
    ASSERT_EQ(back.made.size(), 1u);
    EXPECT_EQ(back.made[0].first, kPath);
    EXPECT_EQ(back.made[0].second, "5.1 100");
    EXPECT_TRUE(quickResumeStatesIn("no tab\n\t\nx\t\n").made.empty());
    EXPECT_EQ(quickResumeStatesText(QuickResumeStates()), "");
}

TEST(NanoAutoState, TheListKeepsTheNewest) {
    QuickResumeStates s;
    for (std::size_t i = 0; i < kMaxStates + 2; ++i) {
        s.pending = "/r/" + std::to_string(i) + ".state.auto";
        noteSaved(&s, "1 1");
    }
    const QuickResumeStates back = quickResumeStatesIn(quickResumeStatesText(s));
    ASSERT_EQ(back.made.size(), kMaxStates);
    EXPECT_EQ(back.made.front().first, "/r/2.state.auto");
}

TEST(NanoAutoState, TheAsidePlaceIsItsOwnName) {
    EXPECT_EQ(asidePath(kPath), "/storage/roms/snes/a game.nano-resume.state.auto");
    EXPECT_EQ(asidePath(".state.auto"), "");
    EXPECT_EQ(asidePath("/r/a.state1"), "");
    EXPECT_EQ(asidePath(""), "");
}
