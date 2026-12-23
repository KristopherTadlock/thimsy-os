// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A fake host for the player slot tests (core/Router.h; player_slots_plan.md 20.7), and pads to plug into
// it. It keeps what every uinput device shows and fails the test on anything a game could not survive: an
// event for a device that does not stand, a second press or a second release of one button, a value sent
// twice, a device that goes with something still held, a node that goes and comes back in one call.
#pragma once

#include <linux/input.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/PadClass.h"
#include "core/Router.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/padd_protocol.h"

namespace padd_test {

constexpr int64_t kNsPerMs = 1000000;

// One physical node of a pad, and what it holds.
struct Pad {
    int id = -1;  // the host's number; -1 unplugged
    padd::NodeInfo info;
    padd::SourceCaps caps;
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    bool connected = true;
};

inline padd::AbsInfo axis(int32_t min, int32_t max) {
    padd::AbsInfo a;
    a.min = min;
    a.max = max;
    return a;
}

// An Xbox 360 pad on USB port `port` through xpad: 304 its bottom button, 307 its left, 308 its top.
inline Pad xpad(const std::string& port, int iface = 0) {
    Pad p;
    p.info.name = "Microsoft X-Box 360 pad";
    p.info.phys = "usb-xhci-hcd.0.auto-" + port + "/input0";
    p.info.bus = BUS_USB;
    p.info.vendor = 0x045e;
    p.info.product = 0x028e;
    p.info.version = 0x0114;
    p.info.driver = "xpad";
    p.info.usbInterface = iface;
    p.caps.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE,
                   BTN_THUMBL, BTN_THUMBR};
    for (uint16_t a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) p.caps.abs[a] = axis(-32768, 32767);
    p.caps.abs[ABS_Z] = axis(0, 255);
    p.caps.abs[ABS_RZ] = axis(0, 255);
    p.caps.abs[ABS_HAT0X] = axis(-1, 1);
    p.caps.abs[ABS_HAT0Y] = axis(-1, 1);
    p.caps.ff = {FF_RUMBLE};
    return p;
}

// A Bluetooth pad known by its own address, with gamepad.rst's codes and no motor.
inline Pad btPad(const std::string& address) {
    Pad p = xpad("0");
    p.info.name = "Pad " + address;
    p.info.phys = "a0:b1:c2:d3:e4:f6";
    p.info.uniq = address;
    p.info.bus = BUS_BLUETOOTH;
    p.info.vendor = 0x2dc8;
    p.info.product = 0x6006;
    p.info.driver = "";
    p.info.usbInterface = -1;
    p.caps.ff.clear();
    return p;
}

class SlotsHost : public padd::RouterHost {
 public:
    std::map<std::string, std::string> store;
    std::vector<std::string> calls;           // everything but the store's writes, in order
    std::vector<std::string> writes;          // "KEY=VALUE"
    std::vector<std::string> routes;          // the router's log lines
    std::map<int, Pad*> pads;                 // by id
    std::map<int, int> created, destroyed;    // player -> how often its device was made and taken away
    std::set<int> devices;                    // the other players' devices that stand
    std::set<int> refuse;                     // players whose device cannot be made
    std::map<int, int> lit;                   // pad id -> the player its LEDs show
    int lightCalls = 0;
    int reads = 0;                            // store reads
    std::function<void(const std::string&)> beforeRead;  // another process writing between two of padd's reads
    std::string slots, boot = "boot-1", table;
    bool saves = true;                        // the slots file can be written
    bool motorsPlay = true;
    // What each device shows: its keys down, its axes' values. Player 1 is Thimsy Gamepad.
    std::map<int, std::set<uint16_t>> down;
    std::map<int, std::map<uint16_t, int32_t>> axes;
    std::vector<std::string> tap;

    void padEvents(const std::vector<padd::OutEvent>& evs) override {
        for (const padd::OutEvent& e : evs) {
            if (e.dev == padd::Dev::Tap) {
                tap.push_back(fmt(e));
                continue;
            }
            if (e.dev == padd::Dev::Pad) show(1, e);
        }
        note("p1", evs);
    }
    void playerEvents(int player, const std::vector<padd::OutEvent>& evs) override {
        EXPECT_TRUE(devices.count(player)) << "events for player " << player << ", whose device does not stand";
        for (const padd::OutEvent& e : evs) {
            EXPECT_EQ(e.dev, padd::Dev::Pad) << "player " << player << " reached the tap or Thimsy Keys";
            show(player, e);
        }
        note("p" + std::to_string(player), evs);
    }
    bool createPlayer(int player, const padd::Layout& layout, std::string* eventNode) override {
        EXPECT_GE(player, 2);
        EXPECT_LE(player, 16);
        EXPECT_FALSE(devices.count(player)) << player;
        if (refuse.count(player)) {
            calls.push_back("refused p" + std::to_string(player));
            return false;
        }
        layouts[player] = layout;
        devices.insert(player);
        down[player].clear();
        axes[player].clear();
        ++created[player];
        calls.push_back("made p" + std::to_string(player));
        *eventNode = "event" + std::to_string(20 + player);
        return true;
    }
    void destroyPlayer(int player) override {
        EXPECT_TRUE(devices.count(player)) << player;
        EXPECT_TRUE(down[player].empty()) << "player " << player << "'s device goes with a button held";
        for (const auto& a : axes[player]) EXPECT_EQ(a.second, 0) << "player " << player << " axis " << a.first;
        devices.erase(player);
        ++destroyed[player];
        calls.push_back("gone p" + std::to_string(player));
    }
    void padMoved(int id, int player) override {
        calls.push_back("pad " + std::to_string(id) + " -> " + std::to_string(player));
        moved[id] = player;
    }
    bool padConnected(int id) override {
        auto it = pads.find(id);
        return it != pads.end() && it->second->connected;
    }
    bool buzz(int id) override {
        calls.push_back("buzz " + std::to_string(id));
        return motorsPlay;
    }
    std::string savedSlots() override { return slots; }
    bool saveSlots(const std::string& text) override {
        if (saves) slots = text;
        return saves;
    }
    std::string bootId() override { return boot; }
    std::string playersTable() override { return table; }
    bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) override {
        auto it = pads.find(id);
        if (it == pads.end()) return false;
        *keys = it->second->keys;
        *abs = it->second->abs;
        return true;
    }
    void lights(int id, int player) override {
        lit[id] = player;
        ++lightCalls;
    }
    std::string get(const std::string& key) override {
        ++reads;
        if (beforeRead) beforeRead(key);
        auto it = store.find(key);
        return it == store.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override {
        store[key] = value;
        writes.push_back(key + "=" + value);
    }
    void summonTap(int player, int which, int32_t) override {
        calls.push_back("summon " + std::to_string(which) + " player " + std::to_string(player));
    }
    void route(const std::string& what) override { routes.push_back(what); }
    void mouseDevice(bool on) override { calls.push_back(on ? "mouse made" : "mouse gone"); }

    bool called(const std::string& c) const { return std::find(calls.begin(), calls.end(), c) != calls.end(); }
    long at(const std::string& c) const {
        auto it = std::find(calls.begin(), calls.end(), c);
        return it == calls.end() ? -1 : static_cast<long>(it - calls.begin());
    }
    bool wrote(const std::string& key) const {
        for (const std::string& w : writes) {
            if (w.compare(0, key.size() + 1, key + "=") == 0) return true;
        }
        return false;
    }
    void clear() {
        calls.clear();
        writes.clear();
        routes.clear();
        tap.clear();
    }

    std::map<int, padd::Layout> layouts;
    std::map<int, int> moved;

 private:
    void note(const std::string& who, const std::vector<padd::OutEvent>& evs) {
        for (const padd::OutEvent& e : evs) {
            if (e.type == EV_SYN || e.type == EV_MSC) continue;
            const char* dev = e.dev == padd::Dev::Tap ? "tap" : e.dev == padd::Dev::Keys ? "keys" : who.c_str();
            calls.push_back(std::string(dev) + " " + padd::eventCodeName(e.type, e.code) + " " + std::to_string(e.value));
        }
    }
    void show(int player, const padd::OutEvent& e) {
        if (e.type == EV_KEY) {
            const bool was = down[player].count(e.code) > 0;
            EXPECT_NE(was, e.value != 0) << "player " << player << " " << padd::eventCodeName(EV_KEY, e.code)
                                         << (was ? " pressed twice" : " released twice");
            if (e.value) down[player].insert(e.code);
            else down[player].erase(e.code);
        } else if (e.type == EV_ABS) {
            EXPECT_NE(axes[player][e.code], e.value) << "player " << player << " sent an axis again";
            axes[player][e.code] = e.value;
        }
    }
};

// The ARC's pad standing under a Router, with pads to plug in. scanning: the pads plugged in before run()
// come in the first scan.
struct Bench {
    SlotsHost host;
    std::unique_ptr<padd::Router> router;
    int buttons = -1, home = -1;
    int64_t ms = 0;

    explicit Bench(const std::map<std::string, std::string>& store = {}, bool start = true) {
        host.store = store;
        host.table =
            "# a test table\n"
            "retro 8\n"
            "joey 4 standby=4\n"
            "yaba 2\n"
            "solo 1\n"
            "runner:one 1\n"
            "runner:two 2\n"
            "browser 1 menu\n";
        if (start) run();
    }
    void run(int64_t startMs = 0) {
        ms = startMs;
        begin();
        stand();
        router->settled(ms * kNsPerMs);
    }
    void begin() {
        padd::PadSpec s;
        std::string err;
        ASSERT_TRUE(padd::loadPadSpec(linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
        router.reset(new padd::Router(s, &host));
        buttons = s.sourceIndex("gpio-keys-control");
        home = s.sourceIndex("adc-keys-home");
        router->begin(ms * kNsPerMs, /*scanning=*/true);
    }
    void stand() {
        std::vector<std::optional<padd::SourceCaps>> caps(router->spec().sources.size());
        padd::SourceCaps b;
        b.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2, BTN_SELECT, BTN_START};
        caps[buttons] = b;
        padd::SourceCaps h;
        h.keys = {BTN_BACK};
        caps[home] = h;
        router->attachPad(caps);
        router->padReady("event9", ms * kNsPerMs);
    }
    // padd stops and another starts: the devices go, the store and the slots file stay.
    void restart() {
        for (auto& p : host.pads) p.second->id = -1;
        host.pads.clear();
        host.devices.clear();
        host.down.clear();
        host.axes.clear();
        router.reset();
    }
    void plug(Pad* p) {
        p->id = 0;
        while (host.pads.count(p->id)) ++p->id;
        host.pads[p->id] = p;
        router->padArrived(p->id, p->info, p->caps, ms * kNsPerMs);
    }
    void unplug(Pad* p) {
        const int id = p->id;
        router->padLeft(id, ms * kNsPerMs);
        host.pads.erase(id);
        host.lit.erase(id);
        p->id = -1;
        p->keys.clear();
        p->abs.clear();
    }
    void event(Pad* p, uint16_t type, uint16_t code, int32_t value) {
        if (type == EV_KEY && value == 1) p->keys.insert(code);
        if (type == EV_KEY && value == 0) p->keys.erase(code);
        if (type == EV_ABS) p->abs[code] = value;
        padd::SourceEvent e;
        e.type = type;
        e.code = code;
        e.value = value;
        router->externalEvent(p->id, e, ms * kNsPerMs);
        padd::SourceEvent syn;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router->externalEvent(p->id, syn, ms * kNsPerMs);
    }
    void press(Pad* p, uint16_t code) { event(p, EV_KEY, code, 1); }
    void release(Pad* p, uint16_t code) { event(p, EV_KEY, code, 0); }
    void tap(Pad* p, uint16_t code) {
        press(p, code);
        release(p, code);
    }
    // The handheld's own node: B is BTN_EAST there and BTN_SOUTH on Thimsy Gamepad.
    void own(int source, uint16_t type, uint16_t code, int32_t value) {
        padd::SourceEvent e;
        e.source = source;
        e.type = type;
        e.code = code;
        e.value = value;
        router->padEvent(e, ms * kNsPerMs);
        padd::SourceEvent syn;
        syn.source = source;
        syn.type = EV_SYN;
        syn.code = SYN_REPORT;
        router->padEvent(syn, ms * kNsPerMs);
    }
    void set(const std::string& k, const std::string& v) {
        host.store[k] = v;
        router->applySettings(ms * kNsPerMs);
    }
    void merge(bool on) { set(thimsy::padd::kMergeKey, on ? "1" : "0"); }
    // An app in front, as the session writes it; "" takes it away.
    void app(const std::string& pkg) {
        host.store[thimsy::padd::kGamePackageKey] = pkg;
        host.store[thimsy::padd::kGamePidKey] = pkg.empty() ? "" : "4242";
        router->applySettings(ms * kNsPerMs);
    }
    void assign(Pad* p, int player) {
        set(thimsy::padd::kAssignKey, thimsy::padd::assignValue(++seq, router->handleOf(p->id), player));
    }
    // Time passes: every timer that comes due runs.
    void wait(int64_t length) {
        const int64_t end = ms + length;
        for (int guard = 0; guard < 1000; ++guard) {
            const int64_t d = router->nextDeadlineNs();
            if (d < 0 || d > end * kNsPerMs) break;
            ms = std::max(ms, d / kNsPerMs);
            router->tick(d);
        }
        ms = end;
    }
    bool holds(int player, uint16_t code) { return host.down[player].count(code) > 0; }
    std::string slotsLine(int player) {
        const std::string want = "slot " + std::to_string(player) + " ";
        const size_t at = host.slots.find(want);
        if (at == std::string::npos) return "";
        return host.slots.substr(at + want.size(), host.slots.find('\n', at) - at - want.size());
    }
    long seq = 0;
};

}  // namespace padd_test
