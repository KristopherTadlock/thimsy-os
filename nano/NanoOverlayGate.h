// One Nano overlay at a time over a game (single53, owner decision 2026-12-16): "only a single overlay
// should be allowed at a time. If in a quick menu, you have to exit the quick menu to load the button
// map, or the apps menu, ect."
//
// While an overlay is up over a game (the Quick Menu, Applications, the button map, the app's keyboard,
// a pop-up), the chord or hotkey that opens a different overlay does nothing: its press is swallowed
// (it never reaches the game either) and the user closes the current overlay first. Each overlay's own
// chord still closes it (Anbernic the Quick Menu, Anbernic + Start Applications, Anbernic + the Button
// Map Button the map). A dialog (Close Game?) belongs to the menu it is on: Anbernic still cancels it and
// closes the Quick Menu. The 3 s Back hold is not a chord: it closes everything (owner rule).
//
// Before this, the Button Map opened over the Quick Menu and Applications over it, each needing its own
// close; a second close press then landed on the Quick Menu's Close Game row (build 52 Flycast) and the
// game stayed paused under Nano's home ("fails to restart the game when both are closed").
//
// At Nano's own home (no game behind it) nothing changes: the menus there are the home, not overlays.
// Dual Screen over a game is the same rule (a touch-only Quick Menu is an overlay too).
//
// No Android calls: Android's Nano and the Linux build (nanoplat) can share it. Asked only when a chord
// is pressed (no per-frame cost).
#pragma once

#include <cstdint>

namespace nanogate {

// What is up over a game, the one that decides.
enum class Up : uint8_t {
    None,          // the layer is up for nothing a chord could stack on (the PSP clock), or no layer
    QuickMenu,     // the Quick Menu (and a dialog or screen opened from it)
    Applications,  // the Applications view raised by its own chord (Anbernic + Start over the game)
    OtherMenu,     // the Quick Menu's overlay moved to another of Nano's categories (still the same overlay)
    ButtonMap,     // the button map
    Keyboard,      // the app's keyboard (Nano's keyboard over the app)
    Prompt,        // a Nano pop-up
};

// The chord or hotkey pressed.
enum class Chord : uint8_t {
    QuickMenu,     // the Anbernic button (or Start + Select, or the hotkey combo) released alone
    Applications,  // Anbernic + Start
    ButtonMap,     // Anbernic + the Button Map Button (or the pair + it)
};

enum class Verdict : uint8_t {
    Open,     // nothing in the way: open it as before
    Close,    // its own overlay is up: the chord closes it (as before)
    Swallow,  // another overlay is up: nothing opens, the press is taken
    Yield,    // a pop-up yields to the Quick Menu (it waits while the menu shows; already one at a time)
};

// What Nano has up, as flags (NanoMenu's state).
struct State {
    bool overGame = false;      // the layer is up over a running app (not Nano's home)
    bool buttonMap = false;     // bmapActive()
    bool prompt = false;        // a pop-up is up
    bool keyboard = false;      // Nano's keyboard for a text field that is not the Applications grid's own
    bool applications = false;  // applicationsViewOpen() and raised by its own chord (mAppsSummoned)
    bool quickMenu = false;     // quickMenuOpen()
    bool menuShown = false;     // Nano's menu is drawn on the layer (not deferred for a pop-up or the map alone)
};

inline Up current(const State& s) {
    if (!s.overGame) return Up::None;
    if (s.buttonMap) return Up::ButtonMap;
    if (s.prompt) return Up::Prompt;
    if (s.keyboard) return Up::Keyboard;
    if (s.applications) return Up::Applications;
    if (s.quickMenu) return Up::QuickMenu;
    if (s.menuShown) return Up::OtherMenu;
    return Up::None;
}

inline Verdict gate(Up up, Chord c) {
    switch (up) {
        case Up::None:
            return Verdict::Open;
        case Up::QuickMenu:
            return c == Chord::QuickMenu ? Verdict::Close : Verdict::Swallow;
        case Up::Applications:
            return c == Chord::Applications ? Verdict::Close : Verdict::Swallow;
        case Up::ButtonMap:
            return c == Chord::ButtonMap ? Verdict::Close : Verdict::Swallow;
        case Up::OtherMenu:
            // The Anbernic button brings the same overlay back to its Quick Menu (as before); nothing else opens.
            return c == Chord::QuickMenu ? Verdict::Open : Verdict::Swallow;
        case Up::Keyboard:
            return Verdict::Swallow;   // close the keyboard first (B / Back)
        case Up::Prompt:
            return c == Chord::QuickMenu ? Verdict::Yield : Verdict::Swallow;
    }
    return Verdict::Swallow;
}

inline Verdict gate(const State& s, Chord c) {
    return gate(current(s), c);
}

// For the logs.
inline const char* upName(Up up) {
    switch (up) {
        case Up::None: return "nothing";
        case Up::QuickMenu: return "the Quick Menu";
        case Up::Applications: return "Applications";
        case Up::OtherMenu: return "Nano's menu";
        case Up::ButtonMap: return "the button map";
        case Up::Keyboard: return "the keyboard";
        case Up::Prompt: return "a pop-up";
    }
    return "?";
}

inline const char* chordName(Chord c) {
    switch (c) {
        case Chord::QuickMenu: return "Quick Menu";
        case Chord::Applications: return "Applications";
        case Chord::ButtonMap: return "Button Map";
    }
    return "?";
}

// Whether a new Nano pop-up waits (system_server asks again every second) for what is up over a game:
// Applications, another of Nano's categories or the button map, as it already waits for the Quick Menu
// (quickMenuShowing, which also knows a parked menu) and the keyboard (mOskActive). Otherwise a pop-up
// drawn over Applications would be two layers on screen, and the Anbernic button would then swap
// Applications for the Quick Menu under it (armsnd53 review). nullptr: it does not wait for this.
inline const char* popUpWaitsFor(Up up) {
    switch (up) {
        case Up::Applications:
        case Up::OtherMenu:
        case Up::ButtonMap:
            return upName(up);
        default:
            return nullptr;
    }
}

// The chord a PhoneWindowManager summon (sys.gammaos.nano.qs_summon) stands for: 1 the Quick Menu,
// 2 Applications, 3 the button map.
inline Chord chordForSummon(int summon) {
    return summon == 3 ? Chord::ButtonMap : summon == 2 ? Chord::Applications : Chord::QuickMenu;
}

}  // namespace nanogate
