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

// What a launch of the game does, with no override of the user's.
StateUse use(const QuickResumeStates& s, const AutoState& user, bool resume, const char* stamp, const char* path = kPath) {
    return stateUseFor(s, user, resume, path, stamp, [] { return false; });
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

TEST(NanoAutoState, ReadsAnyKeyOfRetroArchsFile) {
    const std::string cfg = "rgui_config_directory = \"~/.config/retroarch/config\"\r\n#a = \"1\"\nb = 2";
    EXPECT_EQ(valueIn(cfg, "rgui_config_directory"), "~/.config/retroarch/config");
    EXPECT_EQ(valueIn(cfg, "b"), "2");
    EXPECT_EQ(valueIn(cfg, "a"), "");
    EXPECT_EQ(valueIn(cfg, "config_directory"), "");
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
    QuickResumeStates s = madeOne("5.1 100");
    EXPECT_EQ(use(s, kOff, true, "5.1 100"), StateUse::Use);        // the resume itself loads it
    noteUsed(&s, kPath);
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::PutAside);   // every launch after it
    EXPECT_EQ(use(s, kOff, true, "5.1 100"), StateUse::Use);          // a resume always loads
    EXPECT_EQ(use(s, kOff, false, "5.1 100"), StateUse::Nothing);     // nothing loads it: it stays where it is
    EXPECT_EQ(use(s, kBoth, false, "5.1 100"), StateUse::Nothing);    // the user's Auto Save goes on from it
}

// No resume ran (another game was started first, or Quick Resume was turned off): the player's place still
// loads once by their Auto Load.
TEST(NanoAutoState, AStateNoLaunchHasLoadedYetIsNotPutAside) {
    QuickResumeStates s = madeOne("5.1 100");
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::Use);
    noteUsed(&s, "/storage/roms/snes/b.state.auto");   // another game's launch
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::Use);
    noteUsed(&s, kPath);
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::PutAside);
}

// Auto Load off in retroarch.cfg and on in the game's own override file: the same as Auto Load alone.
TEST(NanoAutoState, AnOverridesAutoLoadCounts) {
    QuickResumeStates s = madeOne("5.1 100");
    noteUsed(&s, kPath);
    int asked = 0;
    auto on = [&] { ++asked; return true; };
    EXPECT_EQ(stateUseFor(s, kOff, false, kPath, "5.1 100", on), StateUse::PutAside);
    EXPECT_EQ(asked, 1);
    // Not asked where the answer changes nothing: no state of Quick Resume's here, or it loads anyway.
    EXPECT_EQ(stateUseFor(s, kOff, false, kPath, "6.0 100", on), StateUse::Nothing);
    EXPECT_EQ(stateUseFor(s, kLoad, false, kPath, "5.1 100", on), StateUse::PutAside);
    EXPECT_EQ(asked, 1);
}

TEST(NanoAutoState, AStateThatIsNotQuickResumesIsLeftAlone) {
    QuickResumeStates s = madeOne("5.1 100");
    noteUsed(&s, kPath);
    EXPECT_EQ(use(s, kLoad, false, "6.0 100"), StateUse::Nothing);   // written again since: the user's
    EXPECT_EQ(use(s, kLoad, false, ""), StateUse::Nothing);          // none there
    EXPECT_EQ(use(s, kLoad, false, "5.1 100", "/storage/roms/snes/b.state.auto"), StateUse::Nothing);
    EXPECT_EQ(use(QuickResumeStates(), kLoad, false, "5.1 100"), StateUse::Nothing);
    EXPECT_EQ(use(s, kLoad, false, "5.1 100", ""), StateUse::Nothing);
}

// Put aside, and the user gives it its old name back (same date and size): theirs from then on.
TEST(NanoAutoState, AStatePutBackByTheUserIsTheirs) {
    QuickResumeStates s = madeOne("5.1 100");
    noteUsed(&s, kPath);
    forget(&s, kPath);
    EXPECT_TRUE(s.made.empty());
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::Nothing);
}

TEST(NanoAutoState, OnlyASavedPowerOffMakesOne) {
    QuickResumeStates s;
    s.pending = kPath;
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::Nothing);   // noted at the launch, no power off yet
    noteSaved(&s, "");                                             // recorded, and the file is not there
    EXPECT_TRUE(s.pending.empty());
    EXPECT_TRUE(s.made.empty());
    noteSaved(&s, "5.1 100");                                      // nothing pending: nothing noted
    EXPECT_TRUE(s.made.empty());
}

// The state went elsewhere (an override of the state folder): the file at the noted path is what it was at
// the launch, the user's own, and stays theirs.
TEST(NanoAutoState, AFileThePowerOffDidNotWriteIsNotQuickResumes) {
    QuickResumeStates s;
    s.pending = kPath;
    s.pendingStamp = "3.0 80";
    noteSaved(&s, "3.0 80");
    EXPECT_TRUE(s.pending.empty());
    EXPECT_TRUE(s.pendingStamp.empty());
    EXPECT_TRUE(s.made.empty());
    // An older one of Quick Resume's that is still there stays known, and stays used.
    s = madeOne("5.1 100");
    noteUsed(&s, kPath);
    s.pending = kPath;
    s.pendingStamp = "5.1 100";
    noteSaved(&s, "5.1 100");
    EXPECT_EQ(use(s, kLoad, false, "5.1 100"), StateUse::PutAside);
    // Written over: Quick Resume's.
    s.pending = kPath;
    s.pendingStamp = "5.1 100";
    noteSaved(&s, "7.0 100");
    EXPECT_EQ(use(s, kLoad, false, "7.0 100"), StateUse::Use);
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
    noteUsed(&s, kPath);
    s.pending = kPath;
    s.pendingStamp = "5.1 100";
    noteSaved(&s, "7.0 100");
    ASSERT_EQ(s.made.size(), 1u);
    EXPECT_EQ(use(s, kLoad, false, "7.0 100"), StateUse::Use);   // a new place, not loaded yet
}

TEST(NanoAutoState, TheListsTextBothWays) {
    QuickResumeStates s = madeOne("5.1 100");
    s.pending = "/storage/roms/c.state.auto";
    noteSaved(&s, "6.1 100");
    noteUsed(&s, kPath);
    s.pending = "/storage/roms/b.state.auto";
    s.pendingStamp = "4.2 70";
    const std::string text = quickResumeStatesText(s);
    EXPECT_EQ(text, std::string("pending 4.2 70\t/storage/roms/b.state.auto\nused 5.1 100\t") + kPath +
                            "\n6.1 100\t/storage/roms/c.state.auto\n");
    QuickResumeStates back = quickResumeStatesIn(text);
    EXPECT_EQ(back.pending, s.pending);
    EXPECT_EQ(back.pendingStamp, "4.2 70");
    ASSERT_EQ(back.made.size(), 2u);
    EXPECT_EQ(back.made[0].path, kPath);
    EXPECT_EQ(back.made[0].stamp, "5.1 100");
    EXPECT_TRUE(back.made[0].used);
    EXPECT_FALSE(back.made[1].used);
    EXPECT_TRUE(quickResumeStatesIn("no tab\n\t\nx\t\n").made.empty());
    EXPECT_EQ(quickResumeStatesText(QuickResumeStates()), "");
    // No file there at the launch.
    s = QuickResumeStates();
    s.pending = kPath;
    back = quickResumeStatesIn(quickResumeStatesText(s));
    EXPECT_EQ(back.pending, kPath);
    EXPECT_EQ(back.pendingStamp, "");
    EXPECT_TRUE(back.made.empty());
}

TEST(NanoAutoState, TheListKeepsTheNewest) {
    QuickResumeStates s;
    for (std::size_t i = 0; i < kMaxStates + 2; ++i) {
        s.pending = "/r/" + std::to_string(i) + ".state.auto";
        noteSaved(&s, "1 1");
    }
    const QuickResumeStates back = quickResumeStatesIn(quickResumeStatesText(s));
    ASSERT_EQ(back.made.size(), kMaxStates);
    EXPECT_EQ(back.made.front().path, "/r/2.state.auto");
}

TEST(NanoAutoState, TheAsidePlaceIsItsOwnName) {
    EXPECT_EQ(asidePath(kPath), "/storage/roms/snes/a game.nano-resume.state.auto");
    EXPECT_EQ(asidePath(".state.auto"), "");
    EXPECT_EQ(asidePath("/r/a.state1"), "");
    EXPECT_EQ(asidePath(""), "");
}
