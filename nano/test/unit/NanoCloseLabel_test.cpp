// The Close Game / Close App row, its confirmation dialog's title and name, and where the Quick
// Menu's cursor lands (NanoCloseLabel.h, PLAN.md sections 2.1-2.2, D11-D13).

#include <gtest/gtest.h>

#include <cstdio>

#include "NanoCloseLabel.h"

using namespace android::nanoclose;
using android::nanofocus::Focus;
using android::nanofocus::FocusKind;

namespace {
Focus focus(FocusKind k, const char* pkg) {
    Focus f;
    f.kind = k;
    f.pkg = pkg;
    return f;
}
}  // namespace

TEST(CloseLabel, GamesSayCloseGameAppsSayCloseApp) {
    EXPECT_STREQ(label(focus(FocusKind::Game, "com.retroarch.aarch64")), "Close Game");
    EXPECT_STREQ(label(focus(FocusKind::NativeGame, "")), "Close Game");
    EXPECT_STREQ(label(focus(FocusKind::App, "com.brave.browser")), "Close App");
    EXPECT_STREQ(confirmTitle(focus(FocusKind::Game, "com.retroarch.aarch64")), "Close Game?");
    EXPECT_STREQ(confirmTitle(focus(FocusKind::NativeGame, "")), "Close Game?");
    EXPECT_STREQ(confirmTitle(focus(FocusKind::App, "com.brave.browser")), "Close App?");
}

TEST(CloseLabel, TheBodyNamesWhatIsClosed) {
    char buf[256];
    snprintf(buf, sizeof(buf), kCloseBody, "Super Mario World");
    EXPECT_EQ(std::string(buf), "Super Mario World will be closed. Anything you haven't saved will be lost.");
}

TEST(CloseLabel, RomNamesDropTheFolderAndExtension) {
    EXPECT_EQ(romDisplayName("/sdcard/ROMs/snes/Super Mario World (USA).sfc"), "Super Mario World (USA)");
    EXPECT_EQ(romDisplayName("Tetris.gb"), "Tetris");
    EXPECT_EQ(romDisplayName("/storage/1234-ABCD/psx/Final Fantasy VII (Disc 1).chd"), "Final Fantasy VII (Disc 1)");
    EXPECT_EQ(romDisplayName("/a/b/noext"), "noext");
    EXPECT_EQ(romDisplayName("/a/b/.sfc"), ".sfc");
    EXPECT_EQ(romDisplayName("/a/b.c/name"), "name");
}

TEST(CloseLabel, TheDialogNamesTheGameThenTheAppThenThePackage) {
    const Focus game = focus(FocusKind::Game, "com.retroarch.aarch64");
    EXPECT_EQ(displayName(game, "Super Mario World", "/x/smw.sfc", "RetroArch"), "Super Mario World");
    EXPECT_EQ(displayName(game, "", "/x/Super Mario World (USA).sfc", "RetroArch"), "Super Mario World (USA)");
    EXPECT_EQ(displayName(game, "", "", "RetroArch"), "RetroArch");
    EXPECT_EQ(displayName(game, "", "", ""), "com.retroarch.aarch64");

    // An app never shows a game's name, even with the earlier game's still recorded.
    const Focus app = focus(FocusKind::App, "com.brave.browser");
    EXPECT_EQ(displayName(app, "Super Mario World", "/x/smw.sfc", "Brave"), "Brave");
    EXPECT_EQ(displayName(app, "Super Mario World", "/x/smw.sfc", ""), "com.brave.browser");

    // drastic-nano: the DS game's name, else a generic one.
    const Focus ds = focus(FocusKind::NativeGame, "");
    EXPECT_EQ(displayName(ds, "", "/sdcard/ROMs/nds/Pokemon Platinum.nds", ""), "Pokemon Platinum");
    EXPECT_EQ(displayName(ds, "", "", ""), "DS game");
    // Only the generic name is translated: a game called "DS game" by its ROM is too, harmlessly.
    auto fr = [](const char* k) { return std::string(k) == "DS game" ? "Jeu DS" : k; };
    EXPECT_EQ(translatedName(displayName(ds, "", "", ""), fr), "Jeu DS");
    EXPECT_EQ(translatedName("Super Mario 64 DS", fr), "Super Mario 64 DS");
}

TEST(CloseLabel, TheCursorLandsAfterClose) {
    // D11: with Close Game at the top, the raise lands on the row after it.
    EXPECT_EQ(landingRow(true, 8), 1);
    EXPECT_EQ(landingRow(true, 2), 1);
    // No Close row: the first row, as before.
    EXPECT_EQ(landingRow(false, 8), 0);
    // Degenerate menus.
    EXPECT_EQ(landingRow(true, 1), 0);
    EXPECT_EQ(landingRow(true, 0), 0);
    EXPECT_EQ(landingRow(false, 0), 0);
}

// SYNC54 slice 5: the row only for a live app in front, from the platform's facts.
TEST(CloseLabel, TheRowShowsOnlyForALiveAppInFront) {
    const Focus game = focus(FocusKind::Game, "com.game");
    LiveFacts live;
    live.published = true;
    live.front = "com.game";
    EXPECT_TRUE(rowShown(true, false, game, live));
    EXPECT_FALSE(rowShown(false, false, game, live));   // not the overlay
    EXPECT_FALSE(rowShown(true, true, game, live));     // Nano's home
    live.frontGone = true;                              // its task/process is gone
    EXPECT_FALSE(rowShown(true, false, game, live));
    live.frontGone = false;
    live.front = "com.dialog";                          // another app in front: still its row
    EXPECT_TRUE(rowShown(true, false, game, live));
    live.prevGone = "com.game";                         // finished behind the dialog
    EXPECT_FALSE(rowShown(true, false, game, live));
    live.prevGone = "com.other";
    live.front = "";                                    // nothing in front any more
    EXPECT_FALSE(rowShown(true, false, game, live));
    live.published = false;                             // not known yet: never on a guess
    EXPECT_TRUE(rowShown(true, false, game, live));
    const Focus ds = focus(FocusKind::NativeGame, "");
    live.pidRunning = true;
    EXPECT_TRUE(rowShown(true, false, ds, live));
    live.pidRunning = false;
    EXPECT_FALSE(rowShown(true, false, ds, live));
    EXPECT_FALSE(rowShown(true, false, Focus(), live));
}
