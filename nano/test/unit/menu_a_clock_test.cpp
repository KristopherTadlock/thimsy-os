// Date and Time's rules before the Clock seam (MENU-A; NanoMenuSysRules.h; docs/linux/DECISIONS.md
// CU-MENU-A-2): the zone Daylight Saving sets, and the instant Set Manually sets. They were inline in
// NanoMenuPS3Menu.cpp; the old code is kept here, verbatim, as the reference, so Android's rows set
// exactly the zones and instants they did. The instants use POSIX TZ rules, so no zone database is
// needed on the host.

#include <gtest/gtest.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>

#include "NanoMenuSysRules.h"

using namespace android;

namespace {

// NanoMenuPS3Menu.cpp's Daylight Saving (applyThemeSetting case 9) before MENU-A, verbatim but for
// the inputs: the zone to set, "" when nothing is set.
std::string oldDaylightSavingZone(const std::string& olsonIn, int off, bool on) {
    std::string olson = olsonIn, etc;
    if (off % 60 == 0) {                               // Etc/GMT is whole-hours only
        int h = off / 60;
        char b[24];
        if (h == 0) snprintf(b, sizeof(b), "Etc/GMT");
        else        snprintf(b, sizeof(b), "Etc/GMT%+d", -h);   // sign is inverted in Etc/GMT
        etc = b;
    }
    if (olson.empty()) return std::string();
    return on ? olson : (etc.empty() ? olson : etc);
}

// NanoMenuPS3Menu.cpp's Set Manually (wizEnter WS_DT_SM_DONE) before MENU-A: the milliseconds it
// passed to cmd alarm set-time, 0 when it set nothing.
long long oldManualEpochMs(const std::string& dStr, const std::string& tStr) {
    int Y = 0, Mo = 0, D = 0, h = 0, mi = 0;
    if (sscanf(dStr.c_str(), "%d/%d/%d", &Y, &Mo, &D) == 3 &&
        sscanf(tStr.c_str(), "%d:%d", &h, &mi) == 2) {
        struct tm tmv; memset(&tmv, 0, sizeof(tmv));
        tmv.tm_year = Y - 1900; tmv.tm_mon = Mo - 1; tmv.tm_mday = D;
        tmv.tm_hour = h; tmv.tm_min = mi; tmv.tm_sec = 0; tmv.tm_isdst = -1;
        time_t epoch = mktime(&tmv);
        if (epoch > 0) return (long long)epoch * 1000LL;
    }
    return 0;
}

// Sets TZ for one test and puts the old value back.
class ScopedTz {
 public:
    explicit ScopedTz(const char* tz) {
        const char* old = getenv("TZ");
        mHad = old != nullptr;
        if (mHad) mOld = old;
        setenv("TZ", tz, 1);
        tzset();
    }
    ~ScopedTz() {
        if (mHad) setenv("TZ", mOld.c_str(), 1);
        else unsetenv("TZ");
        tzset();
    }

 private:
    bool mHad = false;
    std::string mOld;
};

}  // namespace

TEST(MenuAClock, DaylightSavingOnIsTheOlsonZone) {
    EXPECT_EQ(menusys::daylightSavingZone("Europe/London", 0, true), "Europe/London");
    EXPECT_EQ(menusys::daylightSavingZone("Asia/Kolkata", 330, true), "Asia/Kolkata");
}

TEST(MenuAClock, DaylightSavingOffIsTheFixedZoneWithTheSignInverted) {
    EXPECT_EQ(menusys::daylightSavingZone("Europe/London", 0, false), "Etc/GMT");
    EXPECT_EQ(menusys::daylightSavingZone("Europe/Berlin", 60, false), "Etc/GMT-1");
    EXPECT_EQ(menusys::daylightSavingZone("America/New_York", -300, false), "Etc/GMT+5");
    EXPECT_EQ(menusys::daylightSavingZone("Pacific/Auckland", 720, false), "Etc/GMT-12");
}

TEST(MenuAClock, AHalfHourZoneKeepsItsOlsonZone) {
    EXPECT_EQ(menusys::daylightSavingZone("Asia/Kolkata", 330, false), "Asia/Kolkata");
    EXPECT_EQ(menusys::daylightSavingZone("America/St_Johns", -210, false), "America/St_Johns");
    EXPECT_EQ(menusys::daylightSavingZone("Asia/Kathmandu", 345, false), "Asia/Kathmandu");
}

TEST(MenuAClock, NoZoneSelectedSetsNothing) {
    EXPECT_EQ(menusys::daylightSavingZone("", 60, false), "");
    EXPECT_EQ(menusys::daylightSavingZone("", 0, true), "");
}

TEST(MenuAClock, DaylightSavingAsTheRowDid) {
    for (const char* olson : {"", "Europe/London", "Asia/Kolkata"}) {
        for (int off : {-720, -600, -210, -60, 0, 60, 330, 345, 540, 840}) {
            for (bool on : {false, true}) {
                EXPECT_EQ(menusys::daylightSavingZone(olson, off, on), oldDaylightSavingZone(olson, off, on))
                    << olson << " " << off << " " << on;
            }
        }
    }
}

TEST(MenuAClock, SetManuallyIsAnInstantInTheCurrentZone) {
    {
        ScopedTz tz("UTC0");
        EXPECT_EQ(menusys::manualClockEpochMs("2026/12/08", "13:45"), 1796737500000LL);
        EXPECT_EQ(menusys::manualClockEpochMs("2000/01/01", "00:00"), 946684800000LL);
    }
    {
        // British time: GMT in winter, BST (UTC+1) in summer, as mktime decides with tm_isdst -1.
        ScopedTz tz("GMT0BST,M3.5.0/1,M10.5.0");
        EXPECT_EQ(menusys::manualClockEpochMs("2026/12/08", "13:45"), 1796737500000LL);
        EXPECT_EQ(menusys::manualClockEpochMs("2026/07/01", "12:00"), 1782903600000LL);
    }
}

TEST(MenuAClock, SetManuallySetsNothingForWhatDoesNotParse) {
    ScopedTz tz("UTC0");
    EXPECT_EQ(menusys::manualClockEpochMs("", "13:45"), 0);
    EXPECT_EQ(menusys::manualClockEpochMs("2026/12/08", ""), 0);
    EXPECT_EQ(menusys::manualClockEpochMs("2026-12-08", "13:45"), 0);
    EXPECT_EQ(menusys::manualClockEpochMs("2026/12/08", "1345"), 0);
    EXPECT_EQ(menusys::manualClockEpochMs("1970/01/01", "00:00"), 0);   // not after the epoch
}

TEST(MenuAClock, SetManuallyAsTheWizardDid) {
    ScopedTz tz("CET-1CEST,M3.5.0,M10.5.0/3");
    for (const char* d : {"2026/12/08", "2026/03/29", "2026/10/25", "1999/12/31", "2038/01/19", "x"}) {
        for (const char* t : {"00:00", "02:30", "13:45", "23:59", "y"}) {
            EXPECT_EQ(menusys::manualClockEpochMs(d, t), oldManualEpochMs(d, t)) << d << " " << t;
        }
    }
}
