#include <gtest/gtest.h>

#include "NanoMoveApp.h"

using namespace nanomove;

TEST(MoveApp, PackageNames) {
    EXPECT_TRUE(packageName("com.brave.browser"));
    EXPECT_TRUE(packageName("org.ppsspp.ppsspp"));
    EXPECT_TRUE(packageName("a.b_2"));
    EXPECT_FALSE(packageName(""));
    EXPECT_FALSE(packageName("brave"));             // one part
    EXPECT_FALSE(packageName("com..brave"));
    EXPECT_FALSE(packageName(".com.brave"));
    EXPECT_FALSE(packageName("com.brave."));
    EXPECT_FALSE(packageName("com.2brave"));        // a part starts with a letter
    EXPECT_FALSE(packageName("com.brave;reboot"));  // nothing for the shell
    EXPECT_FALSE(packageName("com.brave browser"));
    EXPECT_FALSE(packageName("com.b$(id)"));
    EXPECT_FALSE(packageName(std::string("com.") + std::string(260, 'a')));
}

TEST(MoveApp, AsksSystemServer) {
    EXPECT_EQ(command(0, 3, "com.brave.browser", ""),
              "timeout -s KILL 10 cmd window gammaos-move-task 0 3 com.brave.browser 2>&1");
    EXPECT_EQ(command(3, 0, "com.brave.browser", "org.mozilla.firefox"),
              "timeout -s KILL 10 cmd window gammaos-move-task 3 0 com.brave.browser swap org.mozilla.firefox 2>&1");
    EXPECT_EQ(command(3, 0, "com.brave.browser", "", true),
              "timeout -s KILL 10 cmd window gammaos-move-task 3 0 com.brave.browser over-home 2>&1");
    EXPECT_EQ(command(0, 0, "com.brave.browser", ""), "");     // the same screen
    EXPECT_EQ(command(-1, 3, "com.brave.browser", ""), "");    // no second screen yet
    EXPECT_EQ(command(0, 3, "brave; reboot", ""), "");
    EXPECT_EQ(command(0, 3, "com.brave.browser", "x;y"), "");
    EXPECT_EQ(command(0, 3, "com.brave.browser", "com.brave.browser"), "");   // itself
}

TEST(MoveApp, ReadsTheAnswer) {
    Reply r = parseReply(true, "ok\n");
    EXPECT_TRUE(r.moved);
    EXPECT_EQ(r.swapped, "");
    EXPECT_EQ(r.stayed, "");
    r = parseReply(true, "ok swapped org.mozilla.firefox\n");
    EXPECT_TRUE(r.moved);
    EXPECT_EQ(r.swapped, "org.mozilla.firefox");
    r = parseReply(true, "ok unswapped org.mozilla.firefox\n");
    EXPECT_TRUE(r.moved);
    EXPECT_EQ(r.swapped, "");
    EXPECT_EQ(r.stayed, "org.mozilla.firefox");
    r = parseReply(false, "Error: game\n");
    EXPECT_FALSE(r.moved);
    EXPECT_EQ(r.reason, "game");
    r = parseReply(false, "Error: home\r\n");
    EXPECT_EQ(r.reason, "home");
    EXPECT_EQ(parseReply(false, "Error: home-partner\n").reason, "home-partner");
    // No answer, a killed binder, a system image without the command, an exit code that disagrees.
    EXPECT_EQ(parseReply(false, "").reason, "failed");
    EXPECT_EQ(parseReply(false, "Unknown command: gammaos-move-task\n").reason, "failed");
    EXPECT_FALSE(parseReply(false, "ok\n").moved);
    EXPECT_EQ(parseReply(true, "Error: game\n").reason, "failed");
    EXPECT_EQ(parseReply(true, "ok swapped x;y\n").reason, "failed");
    EXPECT_EQ(parseReply(true, "ok unswapped x;y\n").reason, "failed");
}

TEST(MoveApp, RefusalsHaveTheirOwnWords) {
    EXPECT_STREQ(refusalMessage("game"), "Games stay on the main screen");
    EXPECT_STREQ(refusalMessage("no-task"), "Nothing to move");
    EXPECT_STREQ(refusalMessage("presentation"), "Close the game's second screen first");
    EXPECT_STREQ(refusalMessage("not-dual"), "Wait a moment, then try again");
    EXPECT_STREQ(refusalMessage("bad-display"), "Wait a moment, then try again");
    EXPECT_STREQ(refusalMessage("busy"), "Wait a moment, then try again");
    // An app the boot home started can't swap; alone it starts again (or, without that path, can't).
    EXPECT_STREQ(refusalMessage("home-partner"), "Close the other screen's app first");
    EXPECT_STREQ(refusalMessage("home", true), "Close the other screen's app first");
    EXPECT_STREQ(refusalMessage("home", false), "This app can't change screens");
    for (const char* r : {"refused", "pinned", "failed", "permission", "usage", ""})
        EXPECT_STREQ(refusalMessage(r), "This app can't change screens");
}

TEST(MoveApp, RestartsOnlyWhenNothingIsLost) {
    EXPECT_TRUE(restartInstead("home", false, false));
    EXPECT_TRUE(restartInstead("home", true, false));
    // A swap was asked: the restart would close the partner.
    EXPECT_FALSE(restartInstead("home", true, true));
    EXPECT_FALSE(restartInstead("home", false, true));
    EXPECT_FALSE(restartInstead("home-partner", true, true));
    // A game Nano didn't know of in front on the main screen: the usual launch replaces it.
    EXPECT_TRUE(restartInstead("game", true, false));
    EXPECT_FALSE(restartInstead("game", true, true));    // the game would leave the main screen
    EXPECT_FALSE(restartInstead("game", false, false));
    EXPECT_FALSE(restartInstead("failed", true, false));
    EXPECT_FALSE(restartInstead("no-task", false, false));
}

TEST(MoveApp, RowsAreForAppsNotTheHome) {
    EXPECT_TRUE(otherScreenRowShown(true, true, true));
    EXPECT_FALSE(otherScreenRowShown(false, true, true));   // not Dual Screen
    EXPECT_FALSE(otherScreenRowShown(true, false, true));   // at the home
    EXPECT_FALSE(otherScreenRowShown(true, true, false));   // an app Nano can't name
    EXPECT_TRUE(toMainRowShown(false, false));              // at the home
    EXPECT_TRUE(toMainRowShown(true, true));                // over an app (or a game: refused)
    EXPECT_FALSE(toMainRowShown(true, false));
}

TEST(MoveApp, TheOtherAppSwaps) {
    EXPECT_EQ(swapPartner(true, "org.mozilla.firefox", "com.brave.browser"), "org.mozilla.firefox");
    EXPECT_EQ(swapPartner(false, "org.mozilla.firefox", "com.brave.browser"), "com.brave.browser");
    EXPECT_EQ(swapPartner(true, "", "com.brave.browser"), "");
    EXPECT_EQ(swapPartner(false, "com.brave.browser", ""), "");
    EXPECT_EQ(swapPartner(true, "com.brave.browser", "com.brave.browser"), "");
    EXPECT_STREQ(kNoStart, "true");
}

static const char* kBrave = "com.brave.browser";
static const char* kFirefox = "org.mozilla.firefox";
static const char* kSettings = "com.android.settings";

TEST(MoveApp, HandOverToTheMainScreen) {
    Reply ok = parseReply(true, "ok\n");
    // Brave from the Cube's screen to the main screen, the usual way: the main screen's old app
    // closes (as a launch over it), nothing is on the Cube's screen.
    HandOver h = handOver(true, kBrave, ok, kBrave, false);
    EXPECT_EQ(h.mainApp, kBrave);
    EXPECT_TRUE(h.closeOldMain);
    EXPECT_FALSE(h.mainHome);
    EXPECT_TRUE(h.setSecond);
    EXPECT_EQ(h.secondApp, "");
    EXPECT_EQ(h.closeSecond, "");
    // Swapped: Firefox is the second screen's app now, nothing closes.
    h = handOver(true, kBrave, parseReply(true, "ok swapped org.mozilla.firefox\n"), kBrave, false);
    EXPECT_EQ(h.mainApp, kBrave);
    EXPECT_FALSE(h.closeOldMain);
    EXPECT_EQ(h.secondApp, kFirefox);
    // Firefox's move back failed: it keeps running under Brave, not closed.
    h = handOver(true, kBrave, parseReply(true, "ok unswapped org.mozilla.firefox\n"), kBrave, false);
    EXPECT_EQ(h.mainApp, kBrave);
    EXPECT_FALSE(h.closeOldMain);
    EXPECT_TRUE(h.setSecond);
    EXPECT_EQ(h.secondApp, "");
    EXPECT_EQ(h.closeSecond, "");
}

TEST(MoveApp, HandOverToTheSecondScreen) {
    // Firefox from the main screen, Brave on the Cube's screen, no swap: Brave closes, the home shows.
    HandOver h = handOver(false, kFirefox, parseReply(true, "ok\n"), kBrave, false);
    EXPECT_EQ(h.mainApp, "");
    EXPECT_TRUE(h.mainHome);
    EXPECT_EQ(h.secondApp, kFirefox);
    EXPECT_EQ(h.closeSecond, kBrave);
    // Swapped: Brave is handed over on the main screen.
    h = handOver(false, kFirefox, parseReply(true, "ok swapped com.brave.browser\n"), kBrave, false);
    EXPECT_EQ(h.mainApp, kBrave);
    EXPECT_FALSE(h.closeOldMain);
    EXPECT_FALSE(h.mainHome);
    EXPECT_EQ(h.secondApp, kFirefox);
    EXPECT_EQ(h.closeSecond, "");
    // Brave's move back failed: it keeps running under Firefox.
    h = handOver(false, kFirefox, parseReply(true, "ok unswapped com.brave.browser\n"), kBrave, false);
    EXPECT_TRUE(h.mainHome);
    EXPECT_EQ(h.secondApp, kFirefox);
    EXPECT_EQ(h.closeSecond, "");
    // Nothing on the Cube's screen.
    h = handOver(false, kFirefox, parseReply(true, "ok\n"), "", false);
    EXPECT_EQ(h.closeSecond, "");
}

TEST(MoveApp, HandOverAfterTheRecordsChanged) {
    // Something else happened while the move ran: nothing closes, nothing is handed over.
    HandOver h = handOver(true, kBrave, parseReply(true, "ok\n"), kBrave, true);
    EXPECT_EQ(h.mainApp, "");
    EXPECT_FALSE(h.closeOldMain);
    EXPECT_TRUE(h.setSecond);   // Brave left the Cube's screen
    EXPECT_EQ(h.secondApp, "");
    h = handOver(true, kBrave, parseReply(true, "ok\n"), kSettings, true);
    EXPECT_FALSE(h.setSecond);  // another app is recorded there now
    h = handOver(false, kFirefox, parseReply(true, "ok swapped com.brave.browser\n"), "", true);
    EXPECT_EQ(h.mainApp, "");
    EXPECT_FALSE(h.mainHome);
    EXPECT_TRUE(h.setSecond);
    EXPECT_EQ(h.secondApp, kFirefox);
    h = handOver(false, kFirefox, parseReply(true, "ok\n"), kSettings, true);
    EXPECT_FALSE(h.setSecond);
    EXPECT_EQ(h.closeSecond, "");
    // Not moved: nothing at all.
    h = handOver(true, kBrave, parseReply(false, "Error: game\n"), kBrave, false);
    EXPECT_FALSE(h.setSecond);
    EXPECT_EQ(h.mainApp, "");
}
