/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The browser controls' layouts (docs/linux/DECISIONS.md CU-BROWSER-PADS): what the D-pad, the sticks and the
 * triggers do in a web page on a device with both sticks, with one, and with none. Both pad daemons compile this
 * header, thimsy-padd on Linux and gammapad on Android (through its Android.bp's include_dirs), for their
 * BrowserMode, and Nano reads it for the Button Map and the hint of the first time.
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Header only, plain
 * C++17, no kernel or Android headers, no global state.
 */
#pragma once

#include <algorithm>
#include <string>

#include "NanoDpadAxis.h"   // Sticks: the device's own, from its description

namespace android {
namespace browserpad {

// Which layout: by the sticks of the pad in hand. An external controller has the one for two.
enum class Layout { Two = 0, Left = 1, Right = 2, None = 3 };
inline constexpr Layout kLayouts[] = {Layout::Two, Layout::Left, Layout::Right, Layout::None};

// The names in browser.json ("layouts") and in the hint's key.
inline const char* name(Layout l) {
    switch (l) {
        case Layout::Left: return "left";
        case Layout::Right: return "right";
        case Layout::None: return "none";
        default: return "two";
    }
}
inline bool parse(const std::string& v, Layout* out) {
    for (Layout l : kLayouts) {
        if (v != name(l)) continue;
        *out = l;
        return true;
    }
    return false;
}

// The layout of the device's own pad. A description that does not say has both sticks (dpadaxis::Sticks).
inline Layout layoutOf(const dpadaxis::Sticks& s) {
    return s.left ? (s.right ? Layout::Two : Layout::Left) : s.right ? Layout::Right : Layout::None;
}

// Cursor mode (A clicks, and what dpadUse says) as the browser opens: on where a stick is missing.
inline bool startsInCursorMode(Layout l) { return l != Layout::Two; }

// What the D-pad does now. With one stick, that stick is the pointer and the D-pad scrolls, and Select turns it into
// the arrow keys for a step on the links; without cursor mode it is the other way round.
enum class DpadUse { Arrows, Pointer, Scroll };
inline DpadUse dpadUse(Layout l, bool cursorMode, bool select) {
    if (l == Layout::Left || l == Layout::Right) return cursorMode != select ? DpadUse::Scroll : DpadUse::Arrows;
    return select ? DpadUse::Scroll : cursorMode ? DpadUse::Pointer : DpadUse::Arrows;
}

// L2 scrolls up and R2 down while held, in place of their clicks: A and X click there.
inline bool triggersScroll(Layout l) { return l == Layout::None; }
// The left stick is the pointer, not the wheel.
inline bool leftStickPoints(Layout l) { return l == Layout::Left; }

// ---- the D-pad's and the triggers' speed ----

// Whether a held D-pad starts slowly again as it turns from one use to another (Select let go, a hotkey chord over). With
// two sticks it goes on, as it always has.
inline bool useRestarts(Layout l, DpadUse was, DpadUse now) { return l != Layout::Two && was != now; }

// Select + X reloads the page: where a stick is missing X alone is the right click from the start. With two sticks it
// is X, as before.
inline bool selectReloads(Layout l) { return l != Layout::Two; }

// A share of the way from the slow start to the full speed, by how long it has been held.
inline double ramp(double heldMs) { return std::max(0.0, std::min(1.0, heldMs / 1000.0)); }
// Whether a D-pad going from (x, y) to (nx, ny) starts slowly again. Where the D-pad is how the page is moved in, a
// thumb rolling to the next direction keeps the speed; with two sticks every change starts again, as it always has.
inline bool rampRestarts(Layout l, int x, int y, int nx, int ny) {
    if (x == nx && y == ny) return false;
    return l == Layout::Two || (x == 0 && y == 0) || (nx == 0 && ny == 0);
}
// The pointer's speed on each axis of a diagonal, so that it is no faster than a straight line there.
inline double diagonal(Layout l, int x, int y) { return l != Layout::Two && x != 0 && y != 0 ? 0.7071 : 1.0; }
// A D-pad or trigger that begins to scroll moves the page one step at once, so that a short tap does something.
inline bool stepsAtOnce(Layout l, int was, int now) { return l != Layout::Two && now != 0 && now != was; }

// ---- the hint of the first time ----

// "1" once it was shown, on this device: written by whoever shows it (Nano on Android, the session on Linux), as the
// daemon can't know. Until then the daemon asks at the first use in each browser opened.
inline constexpr const char* kHintShownKey = "persist.gammaos.gamepad.browser_layout_hint";
// The daemon's word that it is due, with the layout's name: Nano's overlay on Android, the session on Linux.
inline constexpr const char* kHintSaidKey = "sys.gammaos.gamepad.browser_layout_said";
// The notice's name (NanoMenu::bannerText).
inline constexpr const char* kHintNotice = "browser_layout";
inline constexpr int kHintMs = 8000;

// A layout that has a hint, from the said key.
inline bool parseHint(const std::string& v, Layout* out) { return parse(v, out) && *out != Layout::Two; }
// English, translated by Nano. %1$s is the button that clicks, %2$s Select, %3$s and %4$s L2 and R2, as printed.
inline const char* hint(Layout l) {
    return l == Layout::None ? "D-pad: cursor. %1$s: click. %3$s / %4$s: scroll. %2$s + %1$s: arrow keys."
                             : "Stick: cursor. D-pad: scroll. %1$s: click. %2$s + %1$s: arrow keys.";
}

}  // namespace browserpad
}  // namespace android
