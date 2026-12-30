/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The pad remap settings as strings: Button Remap and Axis Remap (remap_btn, remap_axis), Button
 * Combo Map (combo_map), Axis to Button (axis_btn), Button to Trigger Axis (btn_axis) and the
 * Passthrough Blacklist (blacklist_pass). gammapad reads them on Android; thimsy-padd on Linux
 * (docs/linux/controls.md P-49, 11.8). One parser and one writer, so Nano's editors, padd and gammapad
 * read a value the same way (OA-72, OA-73). NanoPadTransform.h applies them.
 *
 * Dual-licensed (Apache-2.0 OR MIT) so the MIT thimsy-padd may compile it (decision I5). Header only,
 * plain C++17, no kernel or Android headers, no global state.
 *
 * The codes are evdev numbers in gammapad's virtual pad's space, the one Nano's pickers list
 * (NanoMenuPS3Menu.cpp's kGpButtons and kGpAxes): its face buttons are the XInput family's (304 the
 * bottom, 305 the right, 307 the left, 308 the top: "X (West)" is 0x133), its other buttons
 * gamepad.rst's (310 L1 to 318 R3, 312 and 313 L2 and R2 as keys), its axes ABS_X and ABS_Y (left
 * stick), ABS_RX and ABS_RY (right stick), ABS_Z and ABS_RZ (the triggers), ABS_GAS and ABS_BRAKE
 * (the triggers as some pads name them) and ABS_HAT0X and ABS_HAT0Y (the d-pad). gammapad's own pad has
 * its right stick on ABS_Z and ABS_RZ: there these two and ABS_RX and ABS_RY both mean it. padd turns its own
 * gamepad.rst codes into this space before it applies a rule (NanoPadTransform.h's ruleFromStandard).
 *
 * The formats are the ones Nano's editors write and gammapad's README names:
 *   remap_btn, remap_axis   "SRC:DST,SRC:DST"            decimal or 0x hex; a rule per source
 *   combo_map               "B1+B2=EMIT,..."             both held: EMIT instead of the two
 *   axis_btn                "AXIS:BTN:ON:OFF[:h|b],..."  the button down at ON percent of the axis's
 *                                                        travel, up below OFF; h hides the axis from
 *                                                        games, b (the default) keeps it
 *                                                        ("9:311:80:60:h")
 *   btn_axis                "BTN:AXIS[:VALUE[:KEEP]],..." the button held sets the axis to VALUE
 *                                                        (32767 by default, full travel); KEEP 1 also
 *                                                        keeps the button ("312:10,313:9")
 *   blacklist_pass          "CODE,CODE,..."              buttons games never get
 * A malformed entry is skipped; the rest of the value still applies.
 */
#pragma once

#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace padremap {

// Button Combo Map: the second button of a combo counts only when it goes down within this long of
// the first (either order). gammapad's own window for its button chords (BrowserMode.cpp's
// COMBO_WINDOW_MS, 200 ms, when this was written; the hotkey combo has no window any more). Guess: InputTransformer.cpp's
// combo window is not in the patch; this is the value gammapad uses elsewhere.
inline constexpr int kComboWindowMs = 200;

// The value's comma-separated entries, empty ones left out.
inline std::vector<std::string> splitList(const std::string& s, char sep = ',') {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t e = s.find(sep, i);
        if (e == std::string::npos) e = s.size();
        if (e > i) out.push_back(s.substr(i, e - i));
        i = e + 1;
    }
    return out;
}

// value with entry added at its end in place of the entries replaces(e) is true for: the rest stays as
// written, spaces and entries no parser reads included.
template <class Replaces>
std::string replaceEntry(const std::string& value, const std::string& entry, Replaces&& replaces) {
    std::string out;
    for (const std::string& e : splitList(value)) {
        if (!replaces(e)) out += e + ",";
    }
    return out + entry;
}

// A whole number (decimal, or 0x hex; leading spaces allowed), as strtol with base 0 reads it; false
// when tok has no digits or has anything after them but spaces.
inline bool parseCode(const std::string& tok, long* out) {
    const char* p = tok.c_str();
    char* end = nullptr;
    const long v = std::strtol(p, &end, 0);
    if (end == p) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != 0) return false;
    *out = v;
    return true;
}

// ---- remap_btn and remap_axis ----

// The number a remap entry's side starts with: C's strtol with base 0, so leading spaces and a sign
// are allowed, 0x is hex and a leading 0 octal, and reading stops at the first other character (0
// when there is no number at all).
inline long leadingNumber(const char* text) {
    return std::strtol(text, nullptr, 0);
}

// "src:dst,src:dst" into a map of source to target, written from the format above (this header's
// own code, not taken from Nano's editor). The rules: an entry without ':' is skipped; each side is
// its leadingNumber; a source below 0 is skipped, and a source of 0 counts only when the entry
// starts with the digit 0 (ABS_X is axis 0, while "abc" also reads 0); the target is kept as read,
// negative ones too; a later entry for a source replaces an earlier one. These are the results Nano's
// editor gave too (NanoMenuPS3Menu.cpp's gpParseRemap, which MENU-A replaced with this function), and
// cases.json's "remap" cases hold them (I5: DECISIONS.md CU-PADD-XFORM-11).
inline std::map<int, int> parseRemap(const std::string& s) {
    std::map<int, int> rules;
    for (const std::string& entry : splitList(s)) {
        const size_t sep = entry.find(':');
        if (sep == std::string::npos) continue;
        const long source = leadingNumber(entry.c_str());
        const bool zeroWritten = entry.front() == '0';
        if (source < 0 || (source == 0 && !zeroWritten)) continue;
        rules[static_cast<int>(source)] = static_cast<int>(leadingNumber(entry.c_str() + sep + 1));
    }
    return rules;
}

// The map back to "src:dst,..." in decimal, sources in ascending order. A rule that changes nothing
// is not written: a negative target (Nano's "Default") or a target equal to its source.
inline std::string serializeRemap(const std::map<int, int>& rules) {
    std::vector<std::string> parts;
    for (const auto& [source, target] : rules) {
        if (target >= 0 && target != source) parts.push_back(std::to_string(source) + ":" + std::to_string(target));
    }
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? "," : "") + parts[i];
    return out;
}

// ---- combo_map ----

struct Combo {
    int first = 0;
    int second = 0;
    int emit = 0;
    bool operator==(const Combo& o) const { return first == o.first && second == o.second && emit == o.emit; }
};

// "b1+b2=emit,...": each part a code above 0, the two buttons different. Malformed entries are skipped.
inline std::vector<Combo> parseCombos(const std::string& s) {
    std::vector<Combo> out;
    for (const std::string& e : splitList(s)) {
        const size_t plus = e.find('+');
        const size_t eq = e.find('=');
        if (plus == std::string::npos || eq == std::string::npos || eq < plus) continue;
        long a = 0, b = 0, c = 0;
        if (!parseCode(e.substr(0, plus), &a) || !parseCode(e.substr(plus + 1, eq - plus - 1), &b) ||
            !parseCode(e.substr(eq + 1), &c)) {
            continue;
        }
        if (a <= 0 || b <= 0 || c <= 0 || a == b) continue;
        out.push_back({static_cast<int>(a), static_cast<int>(b), static_cast<int>(c)});
    }
    return out;
}

inline std::string serializeCombos(const std::vector<Combo>& combos) {
    std::string out;
    for (const Combo& c : combos) {
        if (!out.empty()) out += ',';
        out += std::to_string(c.first) + "+" + std::to_string(c.second) + "=" + std::to_string(c.emit);
    }
    return out;
}

// combo_map with entry ("b1+b2=emit") added. It takes the place of the entries for the same two buttons,
// in either order: of two combos for a pair, only the first ever fires (NanoPadTransform.h's step 7).
inline std::string addCombo(const std::string& value, const std::string& entry) {
    const std::vector<Combo> added = parseCombos(entry);
    return replaceEntry(value, entry, [&added](const std::string& e) {
        const std::vector<Combo> old = parseCombos(e);
        if (old.empty() || added.empty()) return false;
        const Combo& a = added.front();
        const Combo& o = old.front();
        return (o.first == a.first && o.second == a.second) || (o.first == a.second && o.second == a.first);
    });
}

// ---- blacklist_pass ----

// "code,code,...": codes above 0; anything else is skipped.
inline std::set<int> parseCodeList(const std::string& s) {
    std::set<int> out;
    for (const std::string& e : splitList(s)) {
        long v = 0;
        if (parseCode(e, &v) && v > 0) out.insert(static_cast<int>(v));
    }
    return out;
}

inline std::string serializeCodeList(const std::set<int>& codes) {
    std::string out;
    for (int c : codes) {
        if (!out.empty()) out += ',';
        out += std::to_string(c);
    }
    return out;
}

// Whether combo_map gives another button for these two held together, in either order.
inline bool mapsPair(const std::string& comboMap, int a, int b) {
    for (const Combo& c : parseCombos(comboMap)) {
        if ((c.first == a && c.second == b) || (c.first == b && c.second == a)) return true;
    }
    return false;
}

// ---- axis_btn ----

struct AxisButton {
    int axis = 0;
    int button = 0;
    // Percent of the axis's travel from rest: the button goes down at on and up below off. A negative
    // on measures the travel towards the axis's minimum (a stick pushed left or up); off is then read
    // as a distance the same way. gammapad's processAxisButton does the same.
    int on = 50;
    int off = 40;
    bool keepAxis = true;  // b (the default): games still get the axis; h: it rests for games
    bool operator==(const AxisButton& o) const {
        return axis == o.axis && button == o.button && on == o.on && off == o.off && keepAxis == o.keepAxis;
    }
};

// "axis:btn:on:off[:h|b]". The thresholds default to 50 and 40 when left out (guess: Nano's editor
// always writes them); on is clamped to -100..100 and off to 0..|on| in on's direction. The mode
// defaults to b, as gammapad reads a value written without it (its README, Axis-to-Button Triggers).
inline std::vector<AxisButton> parseAxisButtons(const std::string& s) {
    std::vector<AxisButton> out;
    for (const std::string& e : splitList(s)) {
        const std::vector<std::string> f = splitList(e, ':');
        if (f.size() < 2 || f.size() > 5) continue;
        long axis = 0, button = 0, on = 50, off = 0;
        if (!parseCode(f[0], &axis) || !parseCode(f[1], &button) || axis < 0 || button <= 0) continue;
        if (f.size() >= 3 && !parseCode(f[2], &on)) continue;
        if (f.size() >= 4 && !parseCode(f[3], &off)) continue;
        AxisButton r;
        r.axis = static_cast<int>(axis);
        r.button = static_cast<int>(button);
        r.on = static_cast<int>(on < -100 ? -100 : on > 100 ? 100 : on);
        if (r.on == 0) r.on = 1;  // a button down at rest would never come up
        const long mag = r.on < 0 ? -r.on : r.on;
        long offMag = f.size() < 4 ? mag * 4 / 5 : (off < 0 ? -off : off);
        if (offMag > mag) offMag = mag;
        r.off = static_cast<int>(offMag);
        if (f.size() == 5) {
            if (f[4] == "h") r.keepAxis = false;
            else if (f[4] != "b") continue;
        }
        out.push_back(r);
    }
    return out;
}

inline std::string serializeAxisButtons(const std::vector<AxisButton>& rules) {
    std::string out;
    for (const AxisButton& r : rules) {
        if (!out.empty()) out += ',';
        out += std::to_string(r.axis) + ":" + std::to_string(r.button) + ":" + std::to_string(r.on) + ":" +
               std::to_string(r.off) + ":" + (r.keepAxis ? "b" : "h");
    }
    return out;
}

// axis_btn with entry ("axis:btn:on:off[:h|b]") added. It takes the place of the entries for the same
// axis, direction (on's sign) and button: with both kept, the lower on would press the button and one h
// would hide the axis, whatever the new entry says (NanoPadTransform.h's step 6).
inline std::string addAxisButton(const std::string& value, const std::string& entry) {
    const std::vector<AxisButton> added = parseAxisButtons(entry);
    return replaceEntry(value, entry, [&added](const std::string& e) {
        const std::vector<AxisButton> old = parseAxisButtons(e);
        if (old.empty() || added.empty()) return false;
        const AxisButton& a = added.front();
        const AxisButton& o = old.front();
        return o.axis == a.axis && o.button == a.button && (o.on < 0) == (a.on < 0);
    });
}

// ---- btn_axis ----

struct ButtonAxis {
    int button = 0;
    int axis = 0;
    int32_t value = 32767;  // gammapad's full travel; padd scales it to each axis's range
    bool keepButton = false;
    bool operator==(const ButtonAxis& o) const {
        return button == o.button && axis == o.axis && value == o.value && keepButton == o.keepButton;
    }
};

// "btn:axis[:value[:keep]]": the value is clamped to -32768..32767; keep is 0 or 1.
inline std::vector<ButtonAxis> parseButtonAxes(const std::string& s) {
    std::vector<ButtonAxis> out;
    for (const std::string& e : splitList(s)) {
        const std::vector<std::string> f = splitList(e, ':');
        if (f.size() < 2 || f.size() > 4) continue;
        long button = 0, axis = 0, value = 32767, keep = 0;
        if (!parseCode(f[0], &button) || !parseCode(f[1], &axis) || button <= 0 || axis < 0) continue;
        if (f.size() >= 3 && !parseCode(f[2], &value)) continue;
        if (f.size() == 4 && (!parseCode(f[3], &keep) || (keep != 0 && keep != 1))) continue;
        ButtonAxis r;
        r.button = static_cast<int>(button);
        r.axis = static_cast<int>(axis);
        r.value = static_cast<int32_t>(value < -32768 ? -32768 : value > 32767 ? 32767 : value);
        r.keepButton = keep == 1;
        out.push_back(r);
    }
    return out;
}

inline std::string serializeButtonAxes(const std::vector<ButtonAxis>& rules) {
    std::string out;
    for (const ButtonAxis& r : rules) {
        if (!out.empty()) out += ',';
        out += std::to_string(r.button) + ":" + std::to_string(r.axis);
        if (r.value != 32767 || r.keepButton) out += ":" + std::to_string(r.value);
        if (r.keepButton) out += ":1";
    }
    return out;
}

}  // namespace padremap
}  // namespace android
