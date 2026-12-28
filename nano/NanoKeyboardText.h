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

// What a physical (USB or Bluetooth) keyboard's keys type into Nano's on-screen keyboard: evdev key codes
// to characters on the US layout, with Shift, Caps Lock and Num Lock. Pure, for the host tests.
#pragma once

#include <linux/input.h>

namespace android {
namespace nanokbd {

inline bool isLockKey(int code) { return code == KEY_CAPSLOCK || code == KEY_NUMLOCK; }

// Caps Lock and Num Lock, one state for all keyboards. Who keeps the keyboard's lamps depends on where Nano
// runs: Android's InputReader or Linux's console switches them, and nobody does while Nano's home has the
// devices to itself (EVIOCGRAB) or padd holds them for the menu. So a press switches the state here, and a
// lamp that changes, which the kernel tells every reader of (EV_LED), sets it: with a keeper both agree, and
// without one the press alone counts.
struct Locks {
    bool caps = false;
    bool num = true;   // digits, where no keyboard has a Num Lock lamp to say otherwise

    // The lamps of all keyboards connected, read from the devices.
    void fromLamps(bool capsLit, bool hasNumLamp, bool numLit) {
        caps = capsLit;
        num = numLit || !hasNumLamp;
    }
    // An event of a keyboard's (linux/input.h's type, code and value).
    void event(int type, int code, int value) {
        if (type == EV_KEY && value == 1) {
            if (code == KEY_CAPSLOCK) caps = !caps;
            else if (code == KEY_NUMLOCK) num = !num;
        } else if (type == EV_LED) {
            if (code == LED_CAPSL) caps = value != 0;
            else if (code == LED_NUML) num = value != 0;
        }
    }
};

// The arrow (KEY_UP ...) a number pad key is with Num Lock off; 0 for any other key, and with Num Lock on.
inline int keypadArrow(int code, const Locks& locks) {
    if (locks.num) return 0;
    switch (code) {
        case KEY_KP8: return KEY_UP;
        case KEY_KP2: return KEY_DOWN;
        case KEY_KP4: return KEY_LEFT;
        case KEY_KP6: return KEY_RIGHT;
        default:      return 0;
    }
}

// The character a key types, 0 for a key that types none (arrows, Enter, function keys, the number pad's
// digits with Num Lock off): the caller handles those as navigation. Caps Lock is for letters only, and
// Shift with it gives a small letter.
inline int codepoint(int code, bool shift, const Locks& locks) {
    const bool upper = shift != locks.caps;
    switch (code) {
        case KEY_A: return upper ? 'A' : 'a';   case KEY_B: return upper ? 'B' : 'b';
        case KEY_C: return upper ? 'C' : 'c';   case KEY_D: return upper ? 'D' : 'd';
        case KEY_E: return upper ? 'E' : 'e';   case KEY_F: return upper ? 'F' : 'f';
        case KEY_G: return upper ? 'G' : 'g';   case KEY_H: return upper ? 'H' : 'h';
        case KEY_I: return upper ? 'I' : 'i';   case KEY_J: return upper ? 'J' : 'j';
        case KEY_K: return upper ? 'K' : 'k';   case KEY_L: return upper ? 'L' : 'l';
        case KEY_M: return upper ? 'M' : 'm';   case KEY_N: return upper ? 'N' : 'n';
        case KEY_O: return upper ? 'O' : 'o';   case KEY_P: return upper ? 'P' : 'p';
        case KEY_Q: return upper ? 'Q' : 'q';   case KEY_R: return upper ? 'R' : 'r';
        case KEY_S: return upper ? 'S' : 's';   case KEY_T: return upper ? 'T' : 't';
        case KEY_U: return upper ? 'U' : 'u';   case KEY_V: return upper ? 'V' : 'v';
        case KEY_W: return upper ? 'W' : 'w';   case KEY_X: return upper ? 'X' : 'x';
        case KEY_Y: return upper ? 'Y' : 'y';   case KEY_Z: return upper ? 'Z' : 'z';
        case KEY_1: return shift ? '!' : '1';   case KEY_2: return shift ? '@' : '2';
        case KEY_3: return shift ? '#' : '3';   case KEY_4: return shift ? '$' : '4';
        case KEY_5: return shift ? '%' : '5';   case KEY_6: return shift ? '^' : '6';
        case KEY_7: return shift ? '&' : '7';   case KEY_8: return shift ? '*' : '8';
        case KEY_9: return shift ? '(' : '9';   case KEY_0: return shift ? ')' : '0';
        case KEY_SPACE:      return ' ';
        case KEY_MINUS:      return shift ? '_' : '-';
        case KEY_EQUAL:      return shift ? '+' : '=';
        case KEY_LEFTBRACE:  return shift ? '{' : '[';
        case KEY_RIGHTBRACE: return shift ? '}' : ']';
        case KEY_SEMICOLON:  return shift ? ':' : ';';
        case KEY_APOSTROPHE: return shift ? '"' : '\'';
        case KEY_GRAVE:      return shift ? '~' : '`';
        case KEY_BACKSLASH:  return shift ? '|' : '\\';
        case KEY_COMMA:      return shift ? '<' : ',';
        case KEY_DOT:        return shift ? '>' : '.';
        case KEY_SLASH:      return shift ? '?' : '/';
        // The number pad: its signs always, its digits and point with Num Lock on.
        case KEY_KPASTERISK:  return '*';
        case KEY_KPMINUS:     return '-';
        case KEY_KPPLUS:      return '+';
        case KEY_KPSLASH:     return '/';
        case KEY_KPEQUAL:     return '=';
        case KEY_KPCOMMA:     return ',';
        case KEY_KPLEFTPAREN: return '(';
        case KEY_KPRIGHTPAREN: return ')';
        case KEY_KP0: return locks.num ? '0' : 0;   case KEY_KP1: return locks.num ? '1' : 0;
        case KEY_KP2: return locks.num ? '2' : 0;   case KEY_KP3: return locks.num ? '3' : 0;
        case KEY_KP4: return locks.num ? '4' : 0;   case KEY_KP5: return locks.num ? '5' : 0;
        case KEY_KP6: return locks.num ? '6' : 0;   case KEY_KP7: return locks.num ? '7' : 0;
        case KEY_KP8: return locks.num ? '8' : 0;   case KEY_KP9: return locks.num ? '9' : 0;
        case KEY_KPDOT: return locks.num ? '.' : 0;
        default:             return 0;
    }
}

}  // namespace nanokbd
}  // namespace android
