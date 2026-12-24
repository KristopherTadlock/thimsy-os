#include <gtest/gtest.h>

#include "NanoMonitorMode.h"

using namespace android;

namespace {

monmode::Mode mode(const char* text) {
    monmode::Mode m;
    EXPECT_TRUE(monmode::parseMode(text, &m)) << text;
    return m;
}

std::vector<std::string> texts(const std::vector<monmode::Mode>& modes) {
    std::vector<std::string> out;
    for (const auto& m : modes) out.push_back(m.text());
    return out;
}

// What `cmd display gammaos-monitor-mode list` prints (DisplayManagerService.gammaosListMonitorModes).
const char* kList =
    "monitor local:4619827259835644672\n"
    "key 0123456789abcdef\n"
    "held 2560x1440@60 user\n"
    "active 2560x1440@60\n"
    "auto 1920x1080@60\n"
    "native 3840x2160\n"
    "stored 2560x1440@60\n"
    "revert 2560x1440@60\n"
    "trial none\n"
    "mode 3840x2160@30\n"
    "mode 2560x1440@60\n"
    "mode 1920x1080@120\n"
    "mode 1920x1080@60\n"
    "mode 1920x1080@59.94\n"
    "mode 1920x1080@50\n"
    "mode 1920x1080@24\n"
    "mode 1280x720@60\n";

}  // namespace

TEST(MonitorMode, ParsesModes) {
    monmode::Mode m;
    ASSERT_TRUE(monmode::parseMode("2560x1440@60", &m));
    EXPECT_EQ(m.width, 2560);
    EXPECT_EQ(m.height, 1440);
    EXPECT_EQ(m.rate, "60");
    EXPECT_EQ(m.text(), "2560x1440@60");
    ASSERT_TRUE(monmode::parseMode("1920x1080@59.94", &m));
    EXPECT_NEAR(m.hz(), 59.94f, 0.001f);
    EXPECT_EQ(monmode::sizeText(m), "1920 x 1080");
    // Anything that could not go on a command line as it is, or is no mode.
    for (const char* bad : {"", "none", "1920x1080", "1920x1080@", "x1080@60", "1920x@60", "1920x1080@60;rm",
                            "1920x1080@6 0", "1920x1080@-60", "1920x1080@.5", "1920x1080@60.", "1920x1080@1.2.3",
                            "123456x1080@60", "0x1080@60", "1920x1080@0", "@60x1080"}) {
        monmode::Mode keep = m;
        EXPECT_FALSE(monmode::parseMode(bad, &keep)) << bad;
        EXPECT_EQ(keep.text(), m.text()) << bad;
    }
    EXPECT_EQ(monmode::Mode().text(), "");
}

TEST(MonitorMode, MatchesRatesWithinHalfAHertz) {
    EXPECT_TRUE(monmode::sameMode(mode("1920x1080@60"), mode("1920x1080@59.94")));
    EXPECT_FALSE(monmode::sameMode(mode("1920x1080@60"), mode("1920x1080@50")));
    EXPECT_FALSE(monmode::sameMode(mode("1920x1080@60"), mode("1920x1200@60")));
    EXPECT_TRUE(monmode::sameSize(mode("1920x1080@60"), mode("1920x1080@24")));
    EXPECT_FALSE(monmode::sameSize(monmode::Mode(), monmode::Mode()));
}

TEST(MonitorMode, ReadsTheProperty) {
    monmode::Mode held;
    std::string why;
    ASSERT_TRUE(monmode::parseProp("2560x1440@60;trial", &held, &why));
    EXPECT_EQ(held.text(), "2560x1440@60");
    EXPECT_EQ(why, "trial");
    ASSERT_TRUE(monmode::parseProp("1920x1080@60;auto", &held, &why));
    EXPECT_EQ(why, "auto");
    EXPECT_FALSE(monmode::parseProp("", &held, &why));             // no monitor
    EXPECT_FALSE(monmode::parseProp("1920x1080@60", &held, &why));
    EXPECT_FALSE(monmode::parseProp("none;auto", &held, &why));
    EXPECT_EQ(held.text(), "1920x1080@60");                          // untouched by a failed parse
}

TEST(MonitorMode, ReadsTheList) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    EXPECT_EQ(l.held.text(), "2560x1440@60");
    EXPECT_EQ(l.why, "user");
    EXPECT_EQ(l.active.text(), "2560x1440@60");
    EXPECT_EQ(l.autoMode.text(), "1920x1080@60");
    EXPECT_EQ(l.stored.text(), "2560x1440@60");
    EXPECT_EQ(l.nativeWidth, 3840);
    EXPECT_EQ(l.nativeHeight, 2160);
    ASSERT_EQ(l.modes.size(), 8u);
    EXPECT_EQ(l.modes.front().text(), "3840x2160@30");
    EXPECT_EQ(l.modes.back().text(), "1280x720@60");

    ASSERT_TRUE(monmode::parseList("held 1920x1080@60 auto\nactive none\nauto 1920x1080@60\nnative none\n"
                                   "stored none\ntrial none\nmode 1920x1080@60\n", &l));
    EXPECT_FALSE(l.active.valid());
    EXPECT_FALSE(l.stored.valid());
    EXPECT_EQ(l.nativeWidth, 0);
    EXPECT_EQ(l.nativeHeight, 0);
    EXPECT_EQ(l.modes.size(), 1u);
    // A framework without the native line, or a garbled one: no native size.
    for (const char* line : {"", "native 2560\n", "native 2560x\n", "native x1440\n", "native 2560x1440@60\n",
                             "native 0x1440\n", "native -2560x1440\n"}) {
        ASSERT_TRUE(monmode::parseList(std::string("held 1920x1080@60 auto\n") + line, &l)) << line;
        EXPECT_EQ(l.nativeWidth, 0) << line;
        EXPECT_EQ(l.nativeHeight, 0) << line;
    }

    monmode::List keep = l;
    EXPECT_FALSE(monmode::parseList("", &l));
    EXPECT_FALSE(monmode::parseList("Error: no monitor\n", &l));
    EXPECT_EQ(l.modes.size(), keep.modes.size());
}

TEST(MonitorMode, ReadsATrial) {
    monmode::Trial t;
    ASSERT_TRUE(monmode::parseTrial("trial 2560x1440@60 15 1920x1080@60\n", &t));
    EXPECT_EQ(t.mode.text(), "2560x1440@60");
    EXPECT_EQ(t.seconds, 15);
    EXPECT_EQ(t.revert.text(), "1920x1080@60");
    EXPECT_FALSE(monmode::parseTrial("Error: the monitor didn't switch to 2560x1440@60\n", &t));
    EXPECT_FALSE(monmode::parseTrial("trial 2560x1440@60 x 1920x1080@60\n", &t));
    EXPECT_FALSE(monmode::parseTrial("trial none\n", &t));
    EXPECT_FALSE(monmode::parseTrial("", &t));
}

TEST(MonitorMode, HidesSlowModesInDualScreen) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    EXPECT_EQ(monmode::offered(l.modes, false).size(), 8u);
    const auto dual = texts(monmode::offered(l.modes, true));
    EXPECT_EQ(dual, (std::vector<std::string>{"2560x1440@60", "1920x1080@120", "1920x1080@60", "1920x1080@59.94",
                                              "1920x1080@50", "1280x720@60"}));
}

TEST(MonitorMode, OffersOneListOfModes) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    const monmode::Mode none;
    // Each entry the monitor has, highest first; 1080p at 60 rather than 59.94; never 1080p at 50 or 24.
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, none)),
              (std::vector<std::string>{"3840x2160@30", "2560x1440@60", "1920x1080@120", "1920x1080@60",
                                        "1280x720@60"}));
    // The Y420 driver's modes, in list order (largest first, then the higher rate).
    const std::vector<monmode::Mode> y420 = {mode("3840x2160@60"), mode("3840x2160@30"), mode("2560x1440@59.93"),
                                             mode("1920x1080@120"), mode("1920x1080@60"), mode("1280x720@60")};
    const auto all = monmode::entryChoices(y420, none);
    EXPECT_EQ(texts(all), (std::vector<std::string>{"3840x2160@60", "3840x2160@30", "2560x1440@59.93",
                                                    "1920x1080@120", "1920x1080@60", "1280x720@60"}));
    std::vector<std::string> labels;
    for (const auto& m : all) labels.push_back(monmode::entryLabel(m));
    EXPECT_EQ(labels, (std::vector<std::string>{"4K60 (4:2:0)", "4K30", "2560 x 1440", "1080p 120Hz", "1920 x 1080",
                                                "1280 x 720"}));
    // In the entries' order whatever the list's.
    EXPECT_EQ(texts(monmode::entryChoices({mode("1280x720@60"), mode("1920x1080@60"), mode("3840x2160@60")}, none)),
              (std::vector<std::string>{"3840x2160@60", "1920x1080@60", "1280x720@60"}));
    // Rates within 1 Hz: 29.97, 59.94 and 119.88 count; the nearest of two.
    EXPECT_EQ(texts(monmode::entryChoices({mode("3840x2160@29.97"), mode("1920x1080@119.88"),
                                           mode("1920x1080@59.94"), mode("1280x720@59.5"), mode("1280x720@60.2")},
                                          none)),
              (std::vector<std::string>{"3840x2160@29.97", "1920x1080@119.88", "1920x1080@59.94", "1280x720@60.2"}));
    // Modes that are no entry's: none offered.
    const std::vector<monmode::Mode> others = {mode("1920x1080@50"), mode("1920x1080@24"), mode("1920x1200@60"),
                                               mode("4096x2160@60"), mode("3840x2160@50"), mode("1280x720@50"),
                                               mode("2560x1440@75"), mode("640x480@60")};
    EXPECT_TRUE(monmode::entryChoices(others, none).empty());
    EXPECT_TRUE(monmode::entryChoices({}, none).empty());
    EXPECT_TRUE(monmode::entryChoices({}, mode("1920x1080@50")).empty());   // kept, but not offered
}

TEST(MonitorMode, OffersTheKeptMode) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    // A kept mode that is no entry's (1080p at 50 Hz from an earlier build's Refresh Rate) is a choice
    // of its own, in its place: after 1080p at 60 Hz, before 720p.
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, mode("1920x1080@50"))),
              (std::vector<std::string>{"3840x2160@30", "2560x1440@60", "1920x1080@120", "1920x1080@60",
                                        "1920x1080@50", "1280x720@60"}));
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, mode("1920x1080@24"))),
              (std::vector<std::string>{"3840x2160@30", "2560x1440@60", "1920x1080@120", "1920x1080@60",
                                        "1920x1080@24", "1280x720@60"}));
    // Wider at 1080 lines comes before 1920 x 1080; the largest first.
    EXPECT_EQ(texts(monmode::entryChoices({mode("2560x1080@60"), mode("1920x1080@60")}, mode("2560x1080@60"))),
              (std::vector<std::string>{"2560x1080@60", "1920x1080@60"}));
    EXPECT_EQ(texts(monmode::entryChoices({mode("1920x1080@60"), mode("3840x2160@50")}, mode("3840x2160@50"))),
              (std::vector<std::string>{"3840x2160@50", "1920x1080@60"}));
    EXPECT_EQ(texts(monmode::entryChoices({mode("640x480@60")}, mode("640x480@60"))),
              (std::vector<std::string>{"640x480@60"}));
    // A kept mode that is an entry's is that entry's choice, though another rate is nearer the entry's.
    EXPECT_EQ(texts(monmode::entryChoices({mode("1920x1080@60"), mode("1920x1080@59.4")}, mode("1920x1080@59.4"))),
              (std::vector<std::string>{"1920x1080@59.4"}));
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, mode("1920x1080@59.94"))),
              (std::vector<std::string>{"3840x2160@30", "2560x1440@60", "1920x1080@120", "1920x1080@59.94",
                                        "1280x720@60"}));
    // An entry kept: the list as without one.
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, mode("2560x1440@60"))),
              texts(monmode::entryChoices(l.modes, monmode::Mode())));
}

// After a crash within 20 s of a connect Auto skips the monitor's own size: the list offers it then, or
// nothing would bring it back.
TEST(MonitorMode, OffersTheNativeModeAutoSkips) {
    const std::string tv = "held 1920x1080@60 auto\nauto 1920x1080@60\nnative 1366x768\n";
    const std::string modes = "mode 1920x1080@60\nmode 1366x768@75\nmode 1366x768@59.79\nmode 1280x720@60\n";
    const monmode::Mode none;
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(tv + "nativeauto off\n" + modes, &l));
    const auto all = monmode::entryChoices(l.modes, none, monmode::skippedNative(l.modes, l));
    EXPECT_EQ(texts(all), (std::vector<std::string>{"1920x1080@60", "1366x768@59.79", "1280x720@60"}));
    EXPECT_EQ(monmode::nativeIndex(all, l.nativeWidth, l.nativeHeight), 1);
    // Kept, it is listed once.
    const monmode::Mode own = mode("1366x768@59.79");
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, own, monmode::skippedNative(l.modes, l))), texts(all));
    // While Auto takes it, or from a framework that doesn't say: the entries only.
    for (const char* line : {"nativeauto on\n", ""}) {
        ASSERT_TRUE(monmode::parseList(tv + line + modes, &l)) << line;
        EXPECT_FALSE(monmode::skippedNative(l.modes, l).valid()) << line;
    }
    // An entry's size is that entry; a size with only a film rate, or none known, was never Auto's.
    ASSERT_TRUE(monmode::parseList("held 1920x1080@60 auto\nnative 2560x1440\nnativeauto off\n"
                                   "mode 2560x1440@60\nmode 1920x1080@60\n", &l));
    EXPECT_EQ(texts(monmode::entryChoices(l.modes, none, monmode::skippedNative(l.modes, l))),
              (std::vector<std::string>{"2560x1440@60", "1920x1080@60"}));
    ASSERT_TRUE(monmode::parseList("held 1920x1080@60 auto\nnative 1366x768\nnativeauto off\n"
                                   "mode 1920x1080@60\nmode 1366x768@24\n", &l));
    EXPECT_FALSE(monmode::skippedNative(l.modes, l).valid());
    ASSERT_TRUE(monmode::parseList("held 1920x1080@60 auto\nnative none\nnativeauto off\nmode 1920x1080@60\n", &l));
    EXPECT_FALSE(monmode::skippedNative(l.modes, l).valid());
}

TEST(MonitorMode, LabelsTheEntries) {
    EXPECT_EQ(monmode::entryLabel(mode("3840x2160@60")), "4K60 (4:2:0)");
    EXPECT_EQ(monmode::entryLabel(mode("3840x2160@59.94")), "4K60 (4:2:0)");
    EXPECT_EQ(monmode::entryLabel(mode("3840x2160@30")), "4K30");
    EXPECT_EQ(monmode::entryLabel(mode("2560x1440@59.93")), "2560 x 1440");
    EXPECT_EQ(monmode::entryLabel(mode("1920x1080@120")), "1080p 120Hz");
    EXPECT_EQ(monmode::entryLabel(mode("1920x1080@60")), "1920 x 1080");
    EXPECT_EQ(monmode::entryLabel(mode("1280x720@60")), "1280 x 720");
    for (const char* none : {"1920x1080@50", "1920x1080@24", "1920x1080@100", "3840x2160@50", "2560x1440@30",
                             "2560x1080@60", "1280x720@50"})
        EXPECT_EQ(monmode::entryLabel(mode(none)), "") << none;
    EXPECT_EQ(monmode::entryLabel(monmode::Mode()), "");
}

TEST(MonitorMode, FindsTheChoiceTheMonitorRunsAt) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    const auto choices = monmode::entryChoices(l.modes, monmode::Mode());
    EXPECT_EQ(monmode::indexOf(choices, mode("2560x1440@60"), false), 1);
    EXPECT_EQ(monmode::indexOf(choices, mode("1920x1080@120"), false), 2);
    EXPECT_EQ(monmode::indexOf(choices, mode("1920x1080@59.94"), false), 3);   // as 60, within 0.5 Hz
    EXPECT_EQ(monmode::indexOf(choices, mode("1920x1080@50"), false), -1);     // no entry, and not kept
    EXPECT_EQ(monmode::indexOf(choices, mode("1920x1080@24"), true), 2);
    EXPECT_EQ(monmode::indexOf(choices, monmode::Mode(), false), -1);
    // Kept, so the cursor starts on it (and X there changes nothing): 1080p at 50 Hz, or 59.4 next to 60.
    EXPECT_EQ(monmode::indexOf(monmode::entryChoices(l.modes, mode("1920x1080@50")), mode("1920x1080@50"), false), 4);
    const monmode::Mode odd = mode("1920x1080@59.4");
    EXPECT_EQ(monmode::indexOf(monmode::entryChoices({mode("1920x1080@60"), odd}, odd), odd, false), 0);
}

TEST(MonitorMode, MarksTheNativeChoice) {
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    const auto choices = monmode::entryChoices(l.modes, monmode::Mode());   // 4K30, 1440p, 1080p120, 1080p, 720p
    EXPECT_EQ(monmode::nativeIndex(choices, 3840, 2160), 0);
    EXPECT_EQ(monmode::nativeIndex(choices, 2560, 1440), 1);
    EXPECT_EQ(monmode::nativeIndex(choices, 1920, 1080), 3);   // 60 Hz, not 120 Hz: one mark only
    EXPECT_EQ(monmode::nativeIndex(choices, 1280, 720), 4);
    EXPECT_EQ(monmode::nativeIndex(choices, 1920, 1200), -1);  // no entry at that size
    EXPECT_EQ(monmode::nativeIndex(choices, 0, 0), -1);        // unknown
    // A 4K TV with both 4K entries: 4K60 (4:2:0), the one nearest 60 Hz.
    const auto tv = monmode::entryChoices({mode("3840x2160@60"), mode("3840x2160@30"), mode("1920x1080@60")},
                                          monmode::Mode());
    EXPECT_EQ(monmode::nativeIndex(tv, 3840, 2160), 0);
    EXPECT_EQ(monmode::nativeIndex({mode("3840x2160@30"), mode("3840x2160@60")}, 3840, 2160), 1);
    EXPECT_EQ(monmode::nativeIndex({mode("1920x1080@60"), mode("1920x1080@59.94")}, 1920, 1080), 0);   // the first
    EXPECT_EQ(monmode::nativeIndex({}, 1920, 1080), -1);
}

// res1440row (build 44): Auto's row names the mode Auto runs at, so that entry is not listed again.
TEST(MonitorMode, ListsAutosModeOnce) {
    const monmode::Mode none;
    int native = 99;
    // A 1440p monitor: "Auto (2560 x 1440)", then 1920 x 1080 and 1280 x 720; the native entry was
    // Auto's, so no row says "(native)".
    const auto qhd = monmode::entryChoices({mode("2560x1440@60"), mode("1920x1080@60"), mode("1280x720@60")}, none);
    ASSERT_EQ(monmode::nativeIndex(qhd, 2560, 1440), 0);
    EXPECT_EQ(texts(monmode::withoutAuto(qhd, mode("2560x1440@60"), 0, &native)),
              (std::vector<std::string>{"1920x1080@60", "1280x720@60"}));
    EXPECT_EQ(native, -1);
    // Auto within half a hertz of the entry is the same mode.
    EXPECT_EQ(texts(monmode::withoutAuto(qhd, mode("2560x1440@59.95"), 0, &native)),
              (std::vector<std::string>{"1920x1080@60", "1280x720@60"}));
    // A 4K TV: Auto runs 1080p60, so 1920 x 1080 goes; 4K30 keeps "(native)" (this list has no 4K60).
    monmode::List l;
    ASSERT_TRUE(monmode::parseList(kList, &l));
    const auto tv = monmode::entryChoices(l.modes, none);   // 4K30, 1440p, 1080p120, 1080p, 720p
    EXPECT_EQ(texts(monmode::withoutAuto(tv, l.autoMode, 0, &native)),
              (std::vector<std::string>{"3840x2160@30", "2560x1440@60", "1920x1080@120", "1280x720@60"}));
    EXPECT_EQ(native, 0);
    // A mark after Auto's entry moves up one.
    monmode::withoutAuto(tv, mode("2560x1440@60"), 4, &native);
    EXPECT_EQ(native, 3);
    // A 1080p 120 Hz monitor: Auto runs 1080p60; the mark does not move to 1080p 120Hz.
    const auto fast = monmode::entryChoices({mode("1920x1080@120"), mode("1920x1080@60")}, none);
    ASSERT_EQ(monmode::nativeIndex(fast, 1920, 1080), 1);
    EXPECT_EQ(texts(monmode::withoutAuto(fast, mode("1920x1080@60"), 1, &native)),
              (std::vector<std::string>{"1920x1080@120"}));
    EXPECT_EQ(native, -1);
    // No Auto mode (an older framework), or one not offered (below 50 Hz in Dual Screen): all stay.
    EXPECT_EQ(texts(monmode::withoutAuto(tv, none, 2, &native)), texts(tv));
    EXPECT_EQ(native, 2);
    EXPECT_EQ(texts(monmode::withoutAuto(tv, mode("1920x1080@24"), -1, &native)), texts(tv));
    EXPECT_EQ(native, -1);
    // A kept mode that is Auto's is left out too: the cursor starts on Auto (indexOf finds none).
    const auto kept = monmode::entryChoices(l.modes, l.held);   // held 2560x1440@60 user
    const auto rows = monmode::withoutAuto(kept, mode("2560x1440@60"), -1, &native);
    EXPECT_EQ(monmode::indexOf(rows, l.held, false), -1);
    // A kept mode that is no entry's and is Auto's (1080p at 50 Hz): listed once, as Auto.
    const auto odd = monmode::entryChoices(l.modes, mode("1920x1080@50"));
    EXPECT_EQ(monmode::indexOf(odd, mode("1920x1080@50"), false), 4);
    EXPECT_EQ(monmode::indexOf(monmode::withoutAuto(odd, mode("1920x1080@50"), -1, &native), mode("1920x1080@50"), false),
              -1);
    EXPECT_TRUE(monmode::withoutAuto({}, mode("1920x1080@60"), -1, &native).empty());
}
