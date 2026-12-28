// NanoAppIcons: which file an app's icon is, and when a missing one is looked for again.

#include <gtest/gtest.h>

#include "NanoAppIcons.h"

using namespace android::nanoappicons;

// Android has no list of its own: the system server's file for every package, as before.
TEST(NanoAppIcons, AndroidsIconIsTheSystemServersFile) {
    Source s;
    EXPECT_EQ(s.file("org.ppsspp.ppsspp"), "/data/system/nano_app_icons/org.ppsspp.ppsspp.png");
}

// A platform's list names each icon; an app it names none for has no file to look for.
TEST(NanoAppIcons, AListedAppsIconIsTheListsFile) {
    Source s;
    s.listed = true;
    s.files["org.ppsspp.ppsspp"] = "/usr/share/thimsy/app-icons/ppsspp.png";
    s.files["emu:exampleds"] = "";
    EXPECT_EQ(s.file("org.ppsspp.ppsspp"), "/usr/share/thimsy/app-icons/ppsspp.png");
    EXPECT_EQ(s.file("emu:exampleds"), "");
    EXPECT_EQ(s.file("not.listed"), "");
}

// Drawn at 60 frames a second, a missing icon is opened once in kRetryMs, not every frame.
TEST(NanoAppIcons, AMissingIconIsNotLookedForEveryFrame) {
    Misses m;
    int opens = 0;
    for (int64_t t = 0; t < 10000; t += 16) {
        if (!m.due("a", t)) continue;
        opens++;
        m.missed("a", t);
    }
    EXPECT_EQ(opens, 5);
    EXPECT_TRUE(m.due("b", 0));   // each app for itself
}

// A changed app list looks again at once, and a clock that went back does not hold an icon off.
TEST(NanoAppIcons, AChangedListLooksAgainAtOnce) {
    Misses m;
    m.missed("a", 5000);
    EXPECT_FALSE(m.due("a", 5001));
    EXPECT_TRUE(m.due("a", 100));
    m.clear();
    EXPECT_TRUE(m.due("a", 5001));
}
