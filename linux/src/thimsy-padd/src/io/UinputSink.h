// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The virtual devices through /dev/uinput: the "Thimsy Gamepad", "Thimsy Keys" (always, since
// PADD-ROUTER: the hotkey router's keys and the overlay's key requests, plus device.json's KEY_*
// buttons), each external pad's mirror (docs/linux/controls.md 4.2),
// with UI_DEV_SETUP and UI_ABS_SETUP (uinput 5, kernel 4.5 and later), and the force-feedback
// requests a game sends to them.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/Calibrate.h"
#include "core/Merger.h"
#include "core/PadSpec.h"
#include "core/Rumble.h"

struct ff_effect;

namespace padd {

struct DeviceSetup {
    std::string name;
    uint16_t bus = 0, vendor = 0, product = 0, version = 0;
    std::string phys;                 // UI_SET_PHYS; empty: none
    std::set<uint16_t> keys;
    std::map<uint16_t, AbsInfo> abs;  // each axis's value is its value at creation (its rest)
    std::set<uint16_t> props;         // INPUT_PROP_* (UI_SET_PROPBIT)
    std::set<uint16_t> rels;          // REL_* (UI_SET_RELBIT): Thimsy Virtual Mouse
    bool msc = false;                 // EV_MSC MSC_SERIAL: the face-button source tag
    bool ff = false;                  // FF_RUMBLE and FF_GAIN (the built-in pad)
    std::set<uint16_t> ffBits;        // a mirror's FF_* bits, passed through; used instead of ff
    int ffEffectsMax = 16;
};

// The pad and keyboard devices for a layout (identity: decision I13). The pad's phys is
// "thimsy-padd/p1" and the keyboard's "thimsy-padd/keys" (core/PadClass.h's prefix).
DeviceSetup padSetup(const Layout& l, int ffEffectsMax);
DeviceSetup keysSetup(const Layout& l);
// Thimsy Keys as the daemon makes it: keysSetup's keys, every key the hotkey router can send
// (core/HotkeyRouter.h's routerKeys: F1-F12, Page Up and Down, Space, the letters, Ctrl and Alt and
// the rest of its names) and every key a button action can tap (ButtonActions::actionKeys: Nano's
// Keys & Media list, Power, Volume, Back, Home and the media keys among them, CU-W40-D5-7), so it
// always stands, and a profile's key, an overlay's key request or an action's key always reaches the
// game. With Power and Volume on it, the session reads it as it reads the device's own keys.
DeviceSetup thimsyKeysSetup(const Layout& l);
// Thimsy Virtual Mouse (core/MouseMode.h), made while Mouse Mode is on: the left, right and middle
// buttons, REL_X and REL_Y, the wheel and the horizontal wheel; phys "thimsy-padd/mouse", so no
// classifier takes it for a pad.
DeviceSetup mouseSetup();
// An external pad's mirror: its name, bus, vendor, product and version, keys, axes (ranges kept,
// each at its rest value, core/Mirror.h), input properties and FF bits with its ff_effects_max,
// the source tag when tag is not 0, and core/PadClass.h's mirrorPhys.
DeviceSetup mirrorSetup(const NodeInfo& info, const SourceCaps& caps, int player, int tag, int ffEffectsMax);

class UinputSink {
 public:
    // The test seam: every ioctl goes through this. Integer arguments arrive cast to void*.
    using IoctlFn = std::function<int(int fd, unsigned long request, void* arg)>;

    static std::unique_ptr<UinputSink> create(const std::string& uinputPath, const DeviceSetup& setup,
                                              std::string* err);
    // Sets up a device on an fd that is already open; takes the fd.
    static std::unique_ptr<UinputSink> createOnFd(int fd, const DeviceSetup& setup, IoctlFn ioctlFn,
                                                  std::string* err);
    ~UinputSink();  // UI_DEV_DESTROY, close
    UinputSink(const UinputSink&) = delete;
    UinputSink& operator=(const UinputSink&) = delete;

    int fd() const { return fd_; }

    // Writes the events meant for dev, in one write.
    bool write(const std::vector<OutEvent>& events, Dev dev);

    // What a game asks of the pad's force feedback.
    class FfHandler {
     public:
        virtual ~FfHandler() = default;
        virtual int upload(const RumbleEffect& e) = 0;  // 0 or -errno
        virtual int erase(int id) = 0;
        virtual void play(int id, int count) = 0;
        virtual void gain(uint16_t gain) = 0;
    };
    // Reads what is queued on the uinput fd (non-blocking, 64 requests a call) and answers upload and erase
    // requests (UI_BEGIN_FF_UPLOAD .. UI_END_FF_UPLOAD). False when the fd failed. Only FF_RUMBLE
    // effects reach h; any other type is refused with -EINVAL.
    bool handleRequests(FfHandler* h);

    // A mirror's force feedback, passed through to its pad whole (controls.md 4.4).
    class FfPassHandler {
     public:
        virtual ~FfPassHandler() = default;
        // effect->id is the mirror's id for it. 0 or -errno.
        virtual int upload(const struct ff_effect& effect) = 0;
        virtual int erase(int id) = 0;
        virtual void play(int id, int count) = 0;
        virtual void gain(uint16_t gain) = 0;
        virtual void autocenter(uint16_t value) = 0;
    };
    bool handleRequests(FfPassHandler* h);

    // The device's sysfs name ("input12", UI_GET_SYSNAME), "" when unknown.
    std::string sysName();

 private:
    UinputSink(int fd, IoctlFn fn) : fd_(fd), ioctl_(std::move(fn)) {}
    int fd_ = -1;
    IoctlFn ioctl_;
    bool created_ = false;
};

}  // namespace padd
