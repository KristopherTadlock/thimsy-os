// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Mappings.h"

#include <linux/input.h>

#include <cstdio>
#include <map>

#include "core/PadSlots.h"
#include "core/PadSpec.h"

namespace padd {

std::map<uint16_t, int> buttonIndexes(const Layout& l) {
    std::map<uint16_t, int> idx;
    int n = 0;
    for (uint16_t k : l.padKeys) {
        if (k >= BTN_JOYSTICK) idx[k] = n++;
    }
    for (uint16_t k : l.padKeys) {
        if (k < BTN_JOYSTICK) idx[k] = n++;
    }
    return idx;
}

namespace {

bool isHat(uint16_t code) { return code >= ABS_HAT0X && code <= ABS_HAT3Y; }

}  // namespace

std::map<uint16_t, int> axisIndexes(const Layout& l) {
    std::map<uint16_t, int> idx;
    int n = 0;
    for (const auto& a : l.padAbs) {
        if (!isHat(a.first)) idx[a.first] = n++;
    }
    return idx;
}

namespace {

bool hasHat(const Layout& l) { return l.padAbs.count(ABS_HAT0X) || l.padAbs.count(ABS_HAT0Y); }

int indexOf(const std::map<uint16_t, int>& m, uint16_t code) {
    auto it = m.find(code);
    return it == m.end() ? -1 : it->second;
}

}  // namespace

std::string sdlGuid(uint16_t bus, uint16_t vendor, uint16_t product, uint16_t version) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%02x%02x0000%02x%02x0000%02x%02x0000%02x%02x0000", bus & 0xffu,
                  (bus >> 8) & 0xffu, vendor & 0xffu, (vendor >> 8) & 0xffu, product & 0xffu,
                  (product >> 8) & 0xffu, version & 0xffu, (version >> 8) & 0xffu);
    return buf;
}

std::string sdlMappings(const Layout& l) {
    std::string all;
    for (int n = 1; n <= thimsy::padd::kMaxPublishedPlayers; ++n) all += sdlMapping(l, n);
    return all;
}

std::string sdlMapping(const Layout& l, int player) {
    const std::map<uint16_t, int> b = buttonIndexes(l);
    const std::map<uint16_t, int> a = axisIndexes(l);
    std::string m = sdlGuid(kBusVirtual, kVendor, kPadProduct, playerVersion(player)) + "," +
                    playerDeviceName(player) + ",";
    auto btn = [&](const char* name, uint16_t code) {
        int i = indexOf(b, code);
        if (i >= 0) m += std::string(name) + ":b" + std::to_string(i) + ",";
        return i >= 0;
    };
    auto axis = [&](const char* name, uint16_t code) {
        int i = indexOf(a, code);
        if (i >= 0) m += std::string(name) + ":a" + std::to_string(i) + ",";
        return i >= 0;
    };
    btn("a", BTN_SOUTH);
    btn("b", BTN_EAST);
    btn("x", BTN_WEST);
    btn("y", BTN_NORTH);
    btn("back", BTN_SELECT);
    btn("guide", BTN_MODE);
    btn("start", BTN_START);
    btn("leftstick", BTN_THUMBL);
    btn("rightstick", BTN_THUMBR);
    btn("leftshoulder", BTN_TL);
    btn("rightshoulder", BTN_TR);
    if (!axis("lefttrigger", ABS_Z)) btn("lefttrigger", BTN_TL2);
    if (!axis("righttrigger", ABS_RZ)) btn("righttrigger", BTN_TR2);
    axis("leftx", ABS_X);
    axis("lefty", ABS_Y);
    axis("rightx", ABS_RX);
    axis("righty", ABS_RY);
    if (hasHat(l)) m += "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,";
    m += "platform:Linux,\n";
    return m;
}

std::string playerDeviceName(int player) {
    return player <= 1 ? std::string(kPadName) : android::padslots::slotName(player);
}

std::string retroarchAutoconfigFile(int player) {
    return std::string(thimsy::padd::kRetroarchAutoconfigDir) + "/" + playerDeviceName(player) + ".cfg";
}

std::string retroarchAutoconfig(const Layout& l, const std::string& name) {
    const std::map<uint16_t, int> b = buttonIndexes(l);
    const std::map<uint16_t, int> a = axisIndexes(l);
    std::string c =
        "# " + name + ", written by thimsy-padd from this device's layout (docs/linux/controls.md):\n"
        "# by position, the bottom button is the RetroPad's B.\n";
    auto line = [&](const std::string& key, const std::string& value) { c += key + " = \"" + value + "\"\n"; };
    line("input_driver", "udev");
    line("input_device", name);
    line("input_vendor_id", std::to_string(kVendor));
    line("input_product_id", std::to_string(kPadProduct));
    auto btn = [&](const char* key, uint16_t code) {
        int i = indexOf(b, code);
        if (i >= 0) line(key, std::to_string(i));
        return i >= 0;
    };
    auto axisHalf = [&](const char* key, uint16_t code, char sign) {
        int i = indexOf(a, code);
        if (i >= 0) line(key, std::string(1, sign) + std::to_string(i));
        return i >= 0;
    };
    btn("input_b_btn", BTN_SOUTH);
    btn("input_a_btn", BTN_EAST);
    btn("input_y_btn", BTN_WEST);
    btn("input_x_btn", BTN_NORTH);
    btn("input_select_btn", BTN_SELECT);
    btn("input_start_btn", BTN_START);
    btn("input_l_btn", BTN_TL);
    btn("input_r_btn", BTN_TR);
    if (!axisHalf("input_l2_axis", ABS_Z, '+')) btn("input_l2_btn", BTN_TL2);
    if (!axisHalf("input_r2_axis", ABS_RZ, '+')) btn("input_r2_btn", BTN_TR2);
    btn("input_l3_btn", BTN_THUMBL);
    btn("input_r3_btn", BTN_THUMBR);
    if (hasHat(l)) {
        line("input_up_btn", "h0up");
        line("input_down_btn", "h0down");
        line("input_left_btn", "h0left");
        line("input_right_btn", "h0right");
    }
    axisHalf("input_l_x_plus_axis", ABS_X, '+');
    axisHalf("input_l_x_minus_axis", ABS_X, '-');
    axisHalf("input_l_y_plus_axis", ABS_Y, '+');
    axisHalf("input_l_y_minus_axis", ABS_Y, '-');
    axisHalf("input_r_x_plus_axis", ABS_RX, '+');
    axisHalf("input_r_x_minus_axis", ABS_RX, '-');
    axisHalf("input_r_y_plus_axis", ABS_RY, '+');
    axisHalf("input_r_y_minus_axis", ABS_RY, '-');
    return c;
}

}  // namespace padd
