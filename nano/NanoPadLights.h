// Player LEDs and lightbars (docs/linux/controls.md 4.12; the owner's OA-76 Q7): each external pad's
// LEDs show its player number, the number nano/NanoPadMerge.h's PlayerPlan gives it, so the pad merged
// into player 1 shows 1 and every other pad its own 2 to N. Header only, plain C++ with POSIX file
// reads and writes, so thimsy-padd on Linux and gammapad on Android (the one owner of the numbers on
// each build) light pads by one rule (OA-72, OA-73), held to the same cases
// (test/fixtures/padlights/cases.json).
//
// The kernel drivers expose a pad's lights as LED class devices (<device>/leds/<name>/brightness), and
// each driver sets them from its own counter when the pad is probed, which knows nothing of Thimsy's
// numbers. These are the drivers and names this header knows (from the drivers' sources, torvalds/linux
// master, 2026-11-30):
//   xpad (Xbox 360 wired and wireless only; CONFIG_JOYSTICK_XPAD_LEDS): one LED "xpad<N>" on the USB
//     device, whose brightness is a ring command: 6 to 9 light quadrant 1 to 4 steadily. The pads of one
//     wireless receiver have theirs side by side there (pickRing).
//   hid-playstation DualSense: five "<input dev>:white:player-1..5" (0 or 1) and a multicolor lightbar
//     "<input dev>:rgb:indicator" (multi_intensity "r g b", brightness 0-255), on the HID device. The
//     driver centres the number across the five, as the PS5 does.
//   hid-playstation DualShock 4 (and hid-sony's before 5.12, and hid-sony's Move): a lightbar as
//     "<dev>:red", ":green", ":blue" (0-255) and ":global" (the bar on or off).
//   hid-nintendo (Switch Pro, Joy-Con, the Online pads; Switch 2 pads on the input device): four
//     "<dev>:green:player-1..4" (0 or 1); a Pro Controller or right Joy-Con also has its home LED named
//     "<dev>:blue:player-5", which is not a player LED (its colour is not player-1's).
//   hid-sony Sixaxis (DualShock 3): four "<dev>::sony1..4" (0 or 1).
// Xbox One and Series pads (xpad, hid-microsoft over Bluetooth) have no LED the kernel exposes.
//
// Android 14 does none of this by itself: EventHub's controller LEDs need key layout "led" lines no
// pad's layout has, and a PlayerIdLight is composed only from names like "sony1", never "player-1",
// and only an app's LightsManager call drives it (controls.md 4.12). So on Android gammapad writes
// the same sysfs files with this header (TODO.md, AOSP job).
#pragma once

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace android {
namespace padlights {

// ---- the patterns (each driver's own table, so a pad looks as its console shows that number) ----

// xpad's ring: player n is brightness 6 + (n - 1) % 4 (the "1/top-left on" to "4/bottom-right on"
// commands; xpad_send_led_command).
inline constexpr int kXpadRingFirst = 6;
// The DualSense's five LEDs, left to right, for players 1 to 5 (hid-playstation's player_ids, centred
// like the PS5); player n uses row (n - 1) % 5.
inline constexpr unsigned char kPs5Bar[5][5] = {
    {0, 0, 1, 0, 0},
    {0, 1, 0, 1, 0},
    {1, 0, 1, 0, 1},
    {1, 1, 0, 1, 1},
    {1, 1, 1, 1, 1},
};
// Nintendo's four LEDs (hid-nintendo's joycon_player_led_patterns, the Switch's own table); player n
// uses row (n - 1) % 8.
inline constexpr unsigned char kNintendoBar[8][4] = {
    {1, 0, 0, 0}, {1, 1, 0, 0}, {1, 1, 1, 0}, {1, 1, 1, 1},
    {1, 0, 0, 1}, {1, 0, 1, 0}, {1, 0, 1, 1}, {0, 1, 1, 0},
};
// The DualShock 3's four LEDs (hid-sony's sixaxis_leds, the PS3's own); player n uses row (n - 1) % 10.
inline constexpr unsigned char kPs3Bar[10][4] = {
    {1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}, {1, 0, 0, 1},
    {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 0, 1, 1}, {0, 1, 1, 1}, {1, 1, 1, 1},
};
// A lightbar's colour, red green blue (hid-playstation's player_colors, the PS4's own: blue, red,
// green, pink); player n uses row (n - 1) % 4. The DualSense's bar takes the same colours.
inline constexpr unsigned char kLightbar[4][3] = {
    {0x00, 0x00, 0x40},
    {0x40, 0x00, 0x00},
    {0x00, 0x40, 0x00},
    {0x20, 0x00, 0x20},
};
// A multicolor lightbar's brightness while it shows a colour (hid-playstation's max_brightness).
inline constexpr int kRgbBrightness = 255;

// ---- one pad's LEDs ----

enum class Bar { None, Ps5, Nintendo, Ps3 };

struct LedSet {
    std::string ring;                       // xpad's "xpad<N>", when it is certain which (pickRing)
    Bar bar = Bar::None;
    std::vector<std::string> barLeds;       // the player LEDs, first (left) to last
    std::string red, green, blue, global;   // a lightbar as three LEDs and its switch
    std::string rgb;                        // a multicolor lightbar
    bool empty() const { return ring.empty() && barLeds.empty() && red.empty() && rgb.empty(); }
};

// One file to write: <leds dir>/<led>/<file>.
struct LedWrite {
    std::string led;
    std::string file;  // "brightness" or "multi_intensity"
    std::string value;
    bool operator==(const LedWrite& o) const { return led == o.led && file == o.file && value == o.value; }
};

// An LED class name's last two ':' fields: "input8:white:player-1" is colour "white", function
// "player-1"; "input8:red" is colour "input8", function "red"; "0005:054C:0268.0001::sony1" is colour
// "", function "sony1". A name without ':' has both empty.
inline void splitLedName(std::string_view name, std::string_view* colour, std::string_view* function) {
    *colour = {};
    *function = {};
    const size_t last = name.rfind(':');
    if (last == std::string_view::npos) return;
    *function = name.substr(last + 1);
    const size_t prev = last == 0 ? std::string_view::npos : name.rfind(':', last - 1);
    *colour = prev == std::string_view::npos ? name.substr(0, last) : name.substr(prev + 1, last - prev - 1);
}

// "<word><digits>" with the digits' value, or -1: ("player-", "player-3") gives 3.
inline int numberAfter(std::string_view prefix, std::string_view s) {
    if (s.size() <= prefix.size() || s.compare(0, prefix.size(), prefix) != 0) return -1;
    int n = 0;
    for (size_t i = prefix.size(); i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9' || n > 1000) return -1;
        n = n * 10 + (s[i] - '0');
    }
    return n;
}

// Which of the rings in one leds directory is the pad's. An Xbox 360 wireless receiver has a ring for
// each pad that is on, and sysfs does not say whose is whose; but xpad registers a pad's ring before its
// input device and takes it away before it too (xpad_init_input, xpad_deinit_input), so the ring of a
// pad that is there is always among them.
//   own: the ring this pad was found to have before, "" none yet. It keeps that one and no other: when it
//     is not there, the pad is going.
//   taken: the rings of the other pads that are still there. The one ring nobody has is this pad's.
// "" when it is not certain (two pads whose rings nobody saw come): nothing is written then.
inline std::string pickRing(const std::vector<std::string>& rings, const std::string& own,
                            const std::vector<std::string>& taken) {
    std::string left;
    for (const std::string& r : rings) {
        if (!own.empty()) {
            if (r == own) return own;
            continue;
        }
        if (std::find(taken.begin(), taken.end(), r) != taken.end()) continue;
        if (!left.empty()) return "";
        left = r;
    }
    return left;
}

// Sorts one leds directory's names into the lights it knows; anything else (a keyboard's capslock,
// a mute LED, another driver's) is left out. A bar needs every one of its LEDs, all one colour.
// ownRing, takenRings: pickRing's.
inline LedSet classifyLeds(const std::vector<std::string>& names, const std::string& ownRing = "",
                           const std::vector<std::string>& takenRings = {}) {
    LedSet s;
    std::vector<std::string> rings;
    std::string barColour;
    bool barColourSet = false;
    std::vector<std::string> player(6), sony(5);
    for (const std::string& name : names) {
        if (numberAfter("xpad", name) >= 0) {
            rings.push_back(name);
            continue;
        }
        std::string_view colour, function;
        splitLedName(name, &colour, &function);
        if (function == "player-1") {
            barColour = std::string(colour);
            barColourSet = true;
        }
        const int k = numberAfter("player-", function);
        if (k >= 1 && k <= 5) player[k] = name;
        const int j = numberAfter("sony", function);
        if (j >= 1 && j <= 4 && colour.empty()) sony[j] = name;
        if (function == "red") s.red = name;
        else if (function == "green") s.green = name;
        else if (function == "blue") s.blue = name;
        else if (function == "global") s.global = name;
        else if (function == "indicator" && colour == "rgb") s.rgb = name;
    }
    s.ring = pickRing(rings, ownRing, takenRings);
    // Player LEDs of player-1's colour: five is the DualSense's bar, four Nintendo's (a blue player-5
    // beside four green ones is a home LED).
    auto sameColour = [&](int k) {
        if (player[k].empty()) return false;
        std::string_view c, f;
        splitLedName(player[k], &c, &f);
        return c == barColour;
    };
    if (barColourSet && sameColour(1) && sameColour(2) && sameColour(3) && sameColour(4)) {
        s.bar = sameColour(5) ? Bar::Ps5 : Bar::Nintendo;
        for (int k = 1; k <= (s.bar == Bar::Ps5 ? 5 : 4); ++k) s.barLeds.push_back(player[k]);
    } else if (!sony[1].empty() && !sony[2].empty() && !sony[3].empty() && !sony[4].empty()) {
        s.bar = Bar::Ps3;
        for (int k = 1; k <= 4; ++k) s.barLeds.push_back(sony[k]);
    }
    if (s.red.empty() || s.green.empty() || s.blue.empty()) {  // a lightbar needs all three colours
        s.red.clear();
        s.green.clear();
        s.blue.clear();
        s.global.clear();
    }
    return s;
}

// What to write so the pad shows player (1 or more; anything less writes nothing). In order: the ring,
// the player LEDs left to right, a three-LED lightbar's colours and then its switch, a multicolor
// lightbar's colour and then its brightness.
inline std::vector<LedWrite> ledWrites(const LedSet& s, int player) {
    std::vector<LedWrite> out;
    if (player < 1) return out;
    const int i = player - 1;
    if (!s.ring.empty()) out.push_back({s.ring, "brightness", std::to_string(kXpadRingFirst + i % 4)});
    for (size_t k = 0; k < s.barLeds.size(); ++k) {
        int on = 0;
        if (s.bar == Bar::Ps5) on = kPs5Bar[i % 5][k];
        else if (s.bar == Bar::Nintendo) on = kNintendoBar[i % 8][k];
        else if (s.bar == Bar::Ps3) on = kPs3Bar[i % 10][k];
        out.push_back({s.barLeds[k], "brightness", on ? "1" : "0"});
    }
    const unsigned char* c = kLightbar[i % 4];
    if (!s.red.empty()) {
        out.push_back({s.red, "brightness", std::to_string(c[0])});
        out.push_back({s.green, "brightness", std::to_string(c[1])});
        out.push_back({s.blue, "brightness", std::to_string(c[2])});
        if (!s.global.empty()) out.push_back({s.global, "brightness", "1"});
    }
    if (!s.rgb.empty()) {
        out.push_back({s.rgb, "multi_intensity",
                       std::to_string(c[0]) + " " + std::to_string(c[1]) + " " + std::to_string(c[2])});
        out.push_back({s.rgb, "brightness", std::to_string(kRgbBrightness)});
    }
    return out;
}

// ---- where a pad's LEDs are ----

inline bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }

// A HID device's sysfs name: "0005:054C:0CE6.0003" (bus:vendor:product.instance, hex).
inline bool isHidDeviceName(std::string_view n) {
    if (n.size() != 19 || n[4] != ':' || n[9] != ':' || n[14] != '.') return false;
    for (size_t i = 0; i < n.size(); ++i) {
        if (i == 4 || i == 9 || i == 14) continue;
        if (!isHex(n[i])) return false;
    }
    return true;
}

// A USB device's sysfs name: "1-1", "3-1.4.2" (bus-port[.port...]); not an interface ("1-1:1.0"), not
// a root hub ("usb1").
inline bool isUsbDeviceName(std::string_view n) {
    const size_t dash = n.find('-');
    if (n.empty() || dash == 0 || dash == std::string_view::npos || dash + 1 >= n.size()) return false;
    for (char c : n) {
        if (!((c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
    }
    return true;
}

// The directories whose leds/ may hold a pad's LEDs, nearest first, from its event node's real sysfs
// path (/sys/devices/.../inputN/eventM): the input device, then each parent up to and including the
// pad's own HID device or USB device, never past /sys/devices and never more than six. The first
// leds/ with names classifyLeds knows is the pad's (as EventHub looks for the first leds/ going up),
// so a hub's or another device's LEDs are never reached.
inline std::vector<std::string> ledSearchDirs(std::string_view eventSysPath) {
    std::vector<std::string> out;
    std::string p(eventSysPath);
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    size_t cut = p.rfind('/');
    if (cut == std::string::npos || cut == 0) return out;
    p.resize(cut);  // the input device
    while (out.size() < 6 && p.size() > 1 && p != "/sys/devices" && p != "/sys") {
        out.push_back(p);
        cut = p.rfind('/');
        const std::string_view base = std::string_view(p).substr(cut == std::string::npos ? 0 : cut + 1);
        if (isHidDeviceName(base) || isUsbDeviceName(base)) break;
        if (cut == std::string::npos || cut == 0) break;
        p.resize(cut);
    }
    return out;
}

// ---- the sysfs side (root on both builds: padd, gammapad) ----

// The names in dir, sorted; empty when it cannot be read.
inline std::vector<std::string> listNames(const std::string& dir) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") out.push_back(n);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

// The real sysfs path of an event node ("event8") under sysDir (normally /sys): its
// class/input/eventN link resolved; "" when it cannot be.
inline std::string eventSysPath(const std::string& sysDir, const std::string& event) {
    char real[PATH_MAX];
    if (!realpath((sysDir + "/class/input/" + event).c_str(), real)) return "";
    return real;
}

// The pad's LEDs, from its event node's real sysfs path; *ledsDir: the leds/ directory they are in.
// Empty when it has none (an Xbox One pad, a pad whose driver registers none, a kernel built without
// them). ownRing, takenRings: pickRing's.
inline LedSet findLeds(const std::string& eventSysPathText, std::string* ledsDir, const std::string& ownRing = "",
                       const std::vector<std::string>& takenRings = {}) {
    for (const std::string& dir : ledSearchDirs(eventSysPathText)) {
        const std::string leds = dir + "/leds";
        LedSet s = classifyLeds(listNames(leds), ownRing, takenRings);
        if (s.empty()) continue;
        if (ledsDir) *ledsDir = leds;
        return s;
    }
    if (ledsDir) ledsDir->clear();
    return LedSet{};
}

// Writes the files; returns how many writes failed (0: all done). *firstError: the first failure's
// path. A pad gone midway fails its writes, which does no harm.
inline int writeLeds(const std::string& ledsDir, const std::vector<LedWrite>& writes, std::string* firstError) {
    int failed = 0;
    for (const LedWrite& w : writes) {
        const std::string path = ledsDir + "/" + w.led + "/" + w.file;
        bool ok = false;
        if (FILE* f = fopen(path.c_str(), "w")) {
            ok = fputs(w.value.c_str(), f) >= 0;
            ok = (fclose(f) == 0) && ok;
        }
        if (!ok) {
            if (failed == 0 && firstError) *firstError = path;
            ++failed;
        }
    }
    return failed;
}

// Lights a pad as player: finds its LEDs and writes them. Returns the writes made (empty: the pad has
// no LEDs this header knows, or it is not certain which are its own); *failed: how many of them failed.
// *ring: the pad's own ring, kept by the caller as long as the pad is there ("" at first; set once it is
// certain). takenRings: the *ring of every other pad that is still there.
inline std::vector<LedWrite> showPlayer(const std::string& eventSysPathText, int player, int* failed,
                                        std::string* firstError, std::string* ring = nullptr,
                                        const std::vector<std::string>& takenRings = {}) {
    std::string dir;
    const LedSet s = findLeds(eventSysPathText, &dir, ring ? *ring : std::string(), takenRings);
    if (ring && ring->empty()) *ring = s.ring;
    std::vector<LedWrite> w = ledWrites(s, player);
    const int f = w.empty() ? 0 : writeLeds(dir, w, firstError);
    if (failed) *failed = f;
    return w;
}

}  // namespace padlights
}  // namespace android
