// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/PadClass.h"

#include <linux/input.h>

#include <algorithm>
#include <vector>

namespace padd {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::set<uint16_t> parseSysfsBitmap(std::string_view text, unsigned bitsPerWord) {
    std::set<uint16_t> out;
    if (bitsPerWord == 0 || bitsPerWord % 4 != 0) return out;
    std::vector<std::string_view> words;
    std::string_view t = trim(text);
    while (!t.empty()) {
        size_t sp = t.find_first_of(" \t");
        words.push_back(t.substr(0, sp));
        if (sp == std::string_view::npos) break;
        t = trim(t.substr(sp));
    }
    // The last word holds bits 0 .. bitsPerWord-1, the one before it the next ones, and so on.
    for (size_t w = 0; w < words.size(); ++w) {
        std::string_view word = words[words.size() - 1 - w];
        if (word.size() > bitsPerWord / 4) return {};
        for (size_t d = 0; d < word.size(); ++d) {
            int v = hexDigit(word[word.size() - 1 - d]);
            if (v < 0) return {};
            for (int b = 0; b < 4; ++b) {
                if (!(v & (1 << b))) continue;
                uint64_t bit = static_cast<uint64_t>(w) * bitsPerWord + d * 4 + static_cast<unsigned>(b);
                if (bit <= 0xffff) out.insert(static_cast<uint16_t>(bit));
            }
        }
    }
    return out;
}

std::vector<std::string> parseDeviceList(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        size_t semi = text.find(';');
        std::string_view name = trim(text.substr(0, semi));
        if (!name.empty()) out.emplace_back(name);
        if (semi == std::string_view::npos) break;
        text.remove_prefix(semi + 1);
    }
    return out;
}

bool isUinputPath(std::string_view realPath) {
    return realPath.find("/devices/virtual/input/") != std::string_view::npos;
}

Classified classifyNode(const NodeClassInput& n, const std::vector<std::string>& devicesToCapture) {
    Classified c;
    if (n.isVirtual || n.bus == BUS_VIRTUAL) {
        c.reason = IgnoreReason::Virtual;
        c.why = "a virtual device (uinput: padd's own, a port's)";
        return c;
    }
    // A mirror keeps its pad's bus (USB, Bluetooth), so when the path test cannot tell (realpath
    // failed, an odd sysfs layout) its phys still does: padd never takes its own mirror.
    if (n.phys.compare(0, std::string(kPhysPrefix).size(), kPhysPrefix) == 0) {
        c.reason = IgnoreReason::OwnMirror;
        c.why = "padd's own mirror (its phys starts with thimsy-padd/)";
        return c;
    }
    if (n.props.count(INPUT_PROP_ACCELEROMETER)) {
        c.reason = IgnoreReason::Sensor;
        c.why = "a motion sensor";
        return c;
    }
    if (n.props.count(INPUT_PROP_POINTER) || n.props.count(INPUT_PROP_BUTTONPAD)) {
        c.reason = IgnoreReason::Pointer;
        c.why = "a pointer or touchpad";
        return c;
    }
    bool listed = std::find(devicesToCapture.begin(), devicesToCapture.end(), n.name) != devicesToCapture.end();
    bool keys = n.ev.count(EV_KEY) && n.keys.count(BTN_GAMEPAD);
    bool stick = n.abs.count(ABS_X) && n.abs.count(ABS_Y);
    bool hat = n.abs.count(ABS_HAT0X) && n.abs.count(ABS_HAT0Y);
    bool axes = n.ev.count(EV_ABS) && (stick || hat);
    if (listed || (keys && axes)) {
        c.cls = NodeClass::External;
        return c;
    }
    c.reason = !keys ? IgnoreReason::NoGamepadButton : IgnoreReason::NoStickOrHat;
    c.why = !keys ? "not a gamepad (no BTN_GAMEPAD)" : "not a gamepad (no stick or hat)";
    return c;
}

int faceTagFor(const PadSpec& spec) {
    return spec.faceLayout == "nintendo" || spec.faceLayout == "saturn" ? kTagNintendo : kTagXbox;
}

int faceTagForExternal(const NodeInfo&) { return kTagXbox; }

PadCodes padCodesOf(const NodeInfo& node) {
    return android::bmap::padCodesFor(node.bus, node.vendor, node.product, node.driver, node.phys);
}

std::string mirrorPhys(int player, const std::string& padPhys, PadCodes codes) {
    std::string p = std::string(kPhysPrefix) + "p" + std::to_string(player);
    const std::string token = android::bmap::padCodesToken(codes);
    if (!token.empty()) p += "/" + token;
    if (!padPhys.empty()) p += "/" + padPhys;
    if (p.size() > 63) p.resize(63);
    return p;
}

}  // namespace padd
