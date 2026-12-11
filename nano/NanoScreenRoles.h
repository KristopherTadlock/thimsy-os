/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Dual Screen with the built-in screen as the main screen (swaproles49, owner report 2026-12-10).
// The roles are the same whichever physical screen holds them: the MAIN screen runs the game, owns the
// controller and shows Nano's home; the SECOND screen takes Nano's menus over a game, the apps opened
// beside it and Nano's backdrop when idle. In the usual arrangement the second screen is the built-in
// touchscreen, so all of that is touch. Swapped, the second screen is the monitor, and the built-in
// touchscreen belongs to the main screen (the game). A monitor has no touchscreen: it is operable only
// by a mouse. These are the decisions that differ; the usual arrangement (the second screen is the
// built-in touchscreen) never calls them, so it is unchanged. Pure, so host tests can use it.
#pragma once

namespace nanoroles {

// Where a Quick Menu / Applications / power-hold menu raised over a game goes when the MONITOR is the
// second screen.
enum class MenuPlace {
    SecondTouchOnly,   // on the second screen, operated by a mouse; the game keeps running and the controller
    SecondPad,         // on the second screen, operated with the controller; the game keeps running but
                       // does not read the controller meanwhile (nothing else could operate the menu)
    MainSingle,        // on the main screen as on a single screen: the game pauses, the controller is Nano's
};

// Owner decision swaproles-2 (2026-12-10; to change: flip this one value). With a monitor that has no
// mouse the menu could only be operated with the controller, and the controller never has focus on the
// second screen. So the owner chose the single screen behaviour: the Quick Menu, Applications and
// power-hold menu stay on the main screen over the game, the game pauses, and the controller is Nano's,
// exactly as on a single screen. SecondPad (the menu on the monitor with the controller, the game
// running) is the other choice and is not used now.
inline constexpr MenuPlace kMenuPlaceWithoutPointer = MenuPlace::MainSingle;

// The monitor is the second screen: where a menu over a game goes, by whether a mouse is connected.
inline constexpr MenuPlace menuPlaceOnMonitor(bool pointerPresent) {
    return pointerPresent ? MenuPlace::SecondTouchOnly : kMenuPlaceWithoutPointer;
}

// The menu is drawn on the second screen (not the main screen).
inline constexpr bool menuOnSecond(MenuPlace p) { return p != MenuPlace::MainSingle; }

// Whether the second screen can be operated at all: the built-in screen is a touchscreen; a monitor only
// with a mouse. (The controller never has focus on the second screen: it belongs to the main screen.)
inline constexpr bool secondOperable(bool secondIsMonitor, bool pointerPresent) {
    return !secondIsMonitor || pointerPresent;
}

// Whether an app opens on the second screen. Chosen for it (Open on ...): there, as chosen. Otherwise
// beside a game on the main screen, but only when the second screen can be operated, so an app is
// never opened where nothing could touch it; with no game it opens on the main screen as always.
// choseSecond / choseMain: the screen the owner picked for the app, by role (the monitor is the second
// screen when it is swapped, the built-in screen otherwise).
inline constexpr bool openOnSecond(bool choseSecond, bool choseMain, bool gameOnMain, bool operable) {
    return choseSecond ? true : choseMain ? false : (gameOnMain && operable);
}

// A pop-up goes to the second screen only when that is a touchscreen: on a monitor it stays on the main
// screen, with the controller and the touchscreen, where it can be answered.
inline constexpr bool promptOnSecond(bool secondIsMonitor, bool usualRule) {
    return secondIsMonitor ? false : usualRule;
}

// Whether Nano's own UI (menus at the home, settings, the ES-DE game list, pop-ups) may be drawn on the
// second screen outside a game. Only a touchscreen second screen: a monitor shows Nano's backdrop and
// takes a menu only over a game (menuPlaceOnMonitor).
inline constexpr bool homeUiOnSecond(bool secondIsMonitor) { return !secondIsMonitor; }

// The touchscreen's touches while Nano's UI is on the second screen. The built-in touchscreen belongs
// to the main screen's game when the second screen is a monitor, so Nano ignores it then.
inline constexpr bool touchBelongsToMain(bool secondIsMonitor, bool uiOnSecond) {
    return secondIsMonitor && uiOnSecond;
}

// Not reached while kMenuPlaceWithoutPointer is MainSingle (nothing raises a SecondPad menu).
// A menu on the monitor with the controller (SecondPad) is left running the game behind it, so it must
// end the moment the monitor can no longer show it: the monitor gone (unplugged, its surfaces torn
// down, or no longer the second screen), the game gone from behind the menu, or Nano's UI still not on
// the second screen a moment after the raise (the monitor off). Then the menu is a single screen one
// on the main screen and the game pauses as it would there (owner rule R1: never out of reach).
inline constexpr bool secondPadMenuEnds(bool secondIsMonitor, bool surfacesPresent, bool gameBehind,
                                        bool uiOnSecond, long long sinceRaiseMs) {
    return !secondIsMonitor || !surfacesPresent || !gameBehind || (!uiOnSecond && sinceRaiseMs > 1500);
}

}  // namespace nanoroles
