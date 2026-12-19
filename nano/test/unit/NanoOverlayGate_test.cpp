// One Nano overlay at a time over a game (NanoOverlayGate.h, single53, owner decision 2026-12-16).
#include <gtest/gtest.h>

#include <initializer_list>
#include <vector>

#include "NanoOverlayGate.h"

using namespace nanogate;

namespace {

State over(Up up) {
    State s;
    s.overGame = true;
    s.menuShown = up == Up::QuickMenu || up == Up::Applications || up == Up::OtherMenu;
    s.buttonMap = up == Up::ButtonMap;
    s.prompt = up == Up::Prompt;
    s.keyboard = up == Up::Keyboard;
    s.applications = up == Up::Applications;
    s.quickMenu = up == Up::QuickMenu;
    return s;
}

// The overlays over a game as the user sees them, with the gate in front of every chord: an open from
// nothing raises the layer and suspends the game, a close resumes it (one suspend owner per raise).
struct Model {
    Up up = Up::None;
    bool dualTouchOnly = false;   // Dual Screen: the Quick Menu and Applications never pause the game
    int suspends = 0;
    int resumes = 0;
    int shown = 0;                // overlays on screen now (never more than one)

    bool gameRunning() const { return suspends == resumes; }

    void chord(Chord c) {
        const Verdict v = gate(over(up), c);
        if (v == Verdict::Open) {
            if (up == Up::OtherMenu && c == Chord::QuickMenu) {   // the same overlay back on its Quick Menu
                up = Up::QuickMenu;
                return;
            }
            up = c == Chord::QuickMenu ? Up::QuickMenu : c == Chord::Applications ? Up::Applications : Up::ButtonMap;
            shown = 1;
            const bool pauses = !(dualTouchOnly && (up == Up::QuickMenu || up == Up::Applications));
            if (pauses) suspends++;
        } else if (v == Verdict::Close) {
            closeIt();
        }
    }
    // B, Back, Start or a tap on the overlay: it closes, and the game resumes.
    void closeIt() {
        if (up == Up::None) return;
        const bool paused = suspends != resumes;
        up = Up::None;
        shown = 0;
        if (paused) resumes++;
    }
    // Back held 3 s: everything closes and Nano is the home (the game thawed).
    void backHold() { closeIt(); }
};

}  // namespace

TEST(OverlayGate, NothingUpOpensEveryChord) {
    for (Chord c : {Chord::QuickMenu, Chord::Applications, Chord::ButtonMap})
        EXPECT_TRUE(gate(over(Up::None), c) == Verdict::Open);
}

TEST(OverlayGate, EachOverlaysOwnChordClosesIt) {
    EXPECT_TRUE(gate(over(Up::QuickMenu), Chord::QuickMenu) == Verdict::Close);
    EXPECT_TRUE(gate(over(Up::Applications), Chord::Applications) == Verdict::Close);
    EXPECT_TRUE(gate(over(Up::ButtonMap), Chord::ButtonMap) == Verdict::Close);
}

TEST(OverlayGate, TheQuickMenuTakesNoOtherOverlay) {
    // The owner's case: exit the Quick Menu first to load the Button Map or Applications.
    EXPECT_TRUE(gate(over(Up::QuickMenu), Chord::ButtonMap) == Verdict::Swallow);
    EXPECT_TRUE(gate(over(Up::QuickMenu), Chord::Applications) == Verdict::Swallow);
}

TEST(OverlayGate, ApplicationsTakesNoOtherOverlay) {
    EXPECT_TRUE(gate(over(Up::Applications), Chord::ButtonMap) == Verdict::Swallow);
    // Before single53 the Anbernic button switched Applications for the Quick Menu (owner question Q1).
    EXPECT_TRUE(gate(over(Up::Applications), Chord::QuickMenu) == Verdict::Swallow);
}

TEST(OverlayGate, TheButtonMapTakesNoOtherOverlay) {
    EXPECT_TRUE(gate(over(Up::ButtonMap), Chord::QuickMenu) == Verdict::Swallow);
    EXPECT_TRUE(gate(over(Up::ButtonMap), Chord::Applications) == Verdict::Swallow);
}

TEST(OverlayGate, TheKeyboardTakesNoOverlay) {
    for (Chord c : {Chord::QuickMenu, Chord::Applications, Chord::ButtonMap})
        EXPECT_TRUE(gate(over(Up::Keyboard), c) == Verdict::Swallow);
}

TEST(OverlayGate, APopUpYieldsToTheQuickMenuOnly) {
    EXPECT_TRUE(gate(over(Up::Prompt), Chord::QuickMenu) == Verdict::Yield);
    EXPECT_TRUE(gate(over(Up::Prompt), Chord::Applications) == Verdict::Swallow);
    EXPECT_TRUE(gate(over(Up::Prompt), Chord::ButtonMap) == Verdict::Swallow);
}

TEST(OverlayGate, ACloseGameDialogIsPartOfTheQuickMenu) {
    // Close Game? is drawn on the Quick Menu: the map chord does nothing, Anbernic cancels it and closes.
    State s = over(Up::QuickMenu);
    EXPECT_TRUE(current(s) == Up::QuickMenu);
    EXPECT_TRUE(gate(s, Chord::ButtonMap) == Verdict::Swallow);
    EXPECT_TRUE(gate(s, Chord::QuickMenu) == Verdict::Close);
}

TEST(OverlayGate, TheSameOverlayMovedToAnotherCategory) {
    // The Quick Menu's overlay moved to another of Nano's categories (or Applications reached from there):
    // still one overlay. Anbernic brings it back to the Quick Menu; nothing else opens.
    State s = over(Up::OtherMenu);
    EXPECT_TRUE(current(s) == Up::OtherMenu);
    EXPECT_TRUE(gate(s, Chord::QuickMenu) == Verdict::Open);
    EXPECT_TRUE(gate(s, Chord::ButtonMap) == Verdict::Swallow);
    EXPECT_TRUE(gate(s, Chord::Applications) == Verdict::Swallow);
}

TEST(OverlayGate, ThePriorityOfWhatIsUp) {
    State s = over(Up::QuickMenu);
    s.buttonMap = true;   // never both any more, but if so the map decides
    EXPECT_TRUE(current(s) == Up::ButtonMap);
    s = over(Up::Applications);
    s.keyboard = true;
    EXPECT_TRUE(current(s) == Up::Keyboard);
    s = over(Up::QuickMenu);
    s.prompt = true;
    EXPECT_TRUE(current(s) == Up::Prompt);
}

TEST(OverlayGate, NanosOwnHomeIsUnchanged) {
    // At the home the menus are the home, not overlays over a game: every chord goes on as before.
    State s = over(Up::QuickMenu);
    s.overGame = false;
    EXPECT_TRUE(current(s) == Up::None);
    for (Chord c : {Chord::QuickMenu, Chord::Applications, Chord::ButtonMap})
        EXPECT_TRUE(gate(s, c) == Verdict::Open);
}

TEST(OverlayGate, ALayerUpForAPopUpAloneHasNoMenu) {
    // A layer raised for a pop-up or the map alone keeps the last raise's menu state, not drawn: it
    // does not count (menuShown false), so a Quick Menu summon on a PSP clock layer still opens.
    State s;
    s.overGame = true;
    s.quickMenu = false;
    s.menuShown = false;
    EXPECT_TRUE(current(s) == Up::None);
    EXPECT_TRUE(gate(s, Chord::QuickMenu) == Verdict::Open);
}

TEST(OverlayGate, APopUpWaitsForEveryOverlayOverAGame) {
    // Review: a pop-up over Applications was two layers, and Anbernic then swapped Applications for the
    // Quick Menu under it. It waits for Applications, another category and the map now; the Quick Menu
    // and the keyboard have their own waits (quickMenuShowing, mOskActive).
    EXPECT_STREQ(popUpWaitsFor(current(over(Up::Applications))), "Applications");
    EXPECT_STREQ(popUpWaitsFor(current(over(Up::OtherMenu))), "Nano's menu");
    EXPECT_STREQ(popUpWaitsFor(current(over(Up::ButtonMap))), "the button map");
    EXPECT_TRUE(popUpWaitsFor(current(over(Up::QuickMenu))) == nullptr);
    EXPECT_TRUE(popUpWaitsFor(current(over(Up::Keyboard))) == nullptr);
    EXPECT_TRUE(popUpWaitsFor(Up::None) == nullptr);
    EXPECT_TRUE(popUpWaitsFor(Up::Prompt) == nullptr);   // a pop-up replacing a pop-up: as before
    // At Nano's home nothing waits for the menus (they are the home).
    State home = over(Up::Applications);
    home.overGame = false;
    EXPECT_TRUE(popUpWaitsFor(current(home)) == nullptr);
    // A layer up for the PSP clock alone (no menu drawn): no wait.
    State clock;
    clock.overGame = true;
    EXPECT_TRUE(popUpWaitsFor(current(clock)) == nullptr);
}

TEST(OverlayGate, SummonsMapToChords) {
    EXPECT_TRUE(chordForSummon(1) == Chord::QuickMenu);
    EXPECT_TRUE(chordForSummon(2) == Chord::Applications);
    EXPECT_TRUE(chordForSummon(3) == Chord::ButtonMap);
    EXPECT_TRUE(chordForSummon(0) == Chord::QuickMenu);
}

TEST(OverlaySequences, QuickMenuThenButtonMapThenCloseBoth) {
    // Owner, 2026-12-16: "pressing the hotkey for quick menu, and then pressing the hotkey for button map,
    // fails to restart the game when both are closed". Now the map chord does nothing and one close resumes.
    Model m;
    m.chord(Chord::QuickMenu);
    EXPECT_TRUE(m.up == Up::QuickMenu);
    m.chord(Chord::ButtonMap);
    EXPECT_TRUE(m.up == Up::QuickMenu);
    EXPECT_EQ(m.shown, 1);
    m.chord(Chord::QuickMenu);   // the Anbernic button closes it
    EXPECT_TRUE(m.up == Up::None);
    EXPECT_TRUE(m.gameRunning());
    // A second "close" press (the user expected two overlays) opens the Quick Menu again; it never
    // selects Close Game on a menu left underneath.
    m.chord(Chord::QuickMenu);
    EXPECT_TRUE(m.up == Up::QuickMenu);
    m.closeIt();
    EXPECT_TRUE(m.gameRunning());
}

TEST(OverlaySequences, ButtonMapThenQuickMenuThenCloseBoth) {
    Model m;
    m.chord(Chord::ButtonMap);
    m.chord(Chord::QuickMenu);       // swallowed
    m.chord(Chord::Applications);    // swallowed
    EXPECT_TRUE(m.up == Up::ButtonMap);
    m.closeIt();                     // B
    EXPECT_TRUE(m.gameRunning());
    m.chord(Chord::QuickMenu);       // now it opens
    EXPECT_TRUE(m.up == Up::QuickMenu);
    m.chord(Chord::QuickMenu);
    EXPECT_TRUE(m.gameRunning());
}

TEST(OverlaySequences, ApplicationsOverTheQuickMenuNeverOpens) {
    Model m;
    m.chord(Chord::QuickMenu);
    m.chord(Chord::Applications);
    EXPECT_TRUE(m.up == Up::QuickMenu);
    m.closeIt();                     // B at the top
    EXPECT_TRUE(m.up == Up::None);
    EXPECT_TRUE(m.gameRunning());
    m.chord(Chord::Applications);
    EXPECT_TRUE(m.up == Up::Applications);
    m.chord(Chord::Applications);    // its own chord closes it
    EXPECT_TRUE(m.gameRunning());
}

TEST(OverlaySequences, EveryOrderOfTwoChordsEndsRunningAfterOneClose) {
    const Chord all[] = {Chord::QuickMenu, Chord::Applications, Chord::ButtonMap};
    for (Chord first : all) {
        for (Chord second : all) {
            Model m;
            m.chord(first);
            m.chord(second);
            EXPECT_LE(m.shown, 1);
            if (first == second) {
                EXPECT_TRUE(m.up == Up::None);   // the second press closed it
            } else {
                EXPECT_FALSE(m.up == Up::None);  // the second press did nothing
                m.closeIt();
            }
            EXPECT_TRUE(m.gameRunning());
            EXPECT_EQ(m.suspends, 1);
            EXPECT_EQ(m.resumes, 1);
        }
    }
}

TEST(OverlaySequences, RapidTogglesNeverStackAndAlwaysEndRunning) {
    // Spamming the Quick Menu and the Button Map chords (ARMSX2, 2026-12-16).
    Model m;
    const Chord pattern[] = {Chord::QuickMenu, Chord::ButtonMap, Chord::QuickMenu, Chord::ButtonMap,
                             Chord::ButtonMap, Chord::Applications, Chord::QuickMenu, Chord::Applications};
    for (int round = 0; round < 25; round++) {
        for (Chord c : pattern) {
            m.chord(c);
            EXPECT_LE(m.shown, 1);
            EXPECT_EQ(m.suspends - m.resumes, m.up == Up::None ? 0 : 1);
        }
    }
    m.closeIt();
    EXPECT_TRUE(m.gameRunning());
}

TEST(OverlaySequences, BackHoldClosesWhateverIsUp) {
    for (Chord c : {Chord::QuickMenu, Chord::Applications, Chord::ButtonMap}) {
        Model m;
        m.chord(c);
        m.chord(Chord::ButtonMap);
        m.chord(Chord::Applications);
        m.backHold();
        EXPECT_TRUE(m.up == Up::None);
        EXPECT_TRUE(m.gameRunning());
    }
}

TEST(OverlaySequences, DualScreenSameRuleAndTheGameKeepsRunning) {
    // Dual Screen over a game: the touch-only Quick Menu and Applications never pause the game (R2); the
    // map chord over them opens nothing (before single53 the map opened over a touch-only Quick Menu
    // and took the pad).
    Model m;
    m.dualTouchOnly = true;
    m.chord(Chord::QuickMenu);
    EXPECT_EQ(m.suspends, 0);
    m.chord(Chord::ButtonMap);
    EXPECT_TRUE(m.up == Up::QuickMenu);
    EXPECT_EQ(m.suspends, 0);
    m.chord(Chord::QuickMenu);
    EXPECT_TRUE(m.up == Up::None);
    EXPECT_TRUE(m.gameRunning());
    m.chord(Chord::Applications);
    m.chord(Chord::ButtonMap);
    EXPECT_TRUE(m.up == Up::Applications);
    m.closeIt();
    EXPECT_TRUE(m.gameRunning());
}

TEST(OverlaySequences, ThePopUpStillYieldsToTheQuickMenu) {
    State s = over(Up::Prompt);
    EXPECT_TRUE(gate(s, Chord::QuickMenu) == Verdict::Yield);
    EXPECT_TRUE(gate(s, Chord::ButtonMap) == Verdict::Swallow);
}

TEST(OverlayGate, NamesForTheLogs) {
    EXPECT_STREQ(upName(Up::QuickMenu), "the Quick Menu");
    EXPECT_STREQ(upName(Up::ButtonMap), "the button map");
    EXPECT_STREQ(chordName(Chord::Applications), "Applications");
}
