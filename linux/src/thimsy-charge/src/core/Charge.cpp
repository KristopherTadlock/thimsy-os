// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Charge.h"

#include <algorithm>

namespace thimsy {
namespace charge {

const char* toString(Exit e) {
    switch (e) {
        case Exit::None: return "none";
        case Exit::Boot: return "boot";
        case Exit::PowerOff: return "poweroff";
    }
    return "?";
}

void ChargeCore::light(Ms now, Output* out) {
    if (!screenOn_) {
        screenOn_ = true;
        out->screenChanged = true;
    }
    out->screenOn = true;
    out->redraw = true;
    offAt_ = now + config_.screenOnMs;
}

Ms ChargeCore::pollPeriod(Ms now) const {
    if (!knownSeen_ && now - startAt_ < config_.searchForMs) return config_.searchMs;
    return config_.pollMs;
}

Output ChargeCore::end(Exit e) {
    exit_ = e;
    Output out;
    out.exit = e;
    out.screenOn = screenOn_;
    return out;
}

Output ChargeCore::start(Ms now, const Reading& r) {
    Output out;
    started_ = true;
    startAt_ = now;
    reading_ = r;
    knownSeen_ = r.known();
    light(now, &out);
    // Started with no charger in (pulled while the system came up): the same as an unplug.
    if (!r.online) unplugAt_ = now + config_.unplugMs;
    pollAt_ = now + pollPeriod(now);
    return out;
}

Output ChargeCore::powerKey(Ms now, bool down) {
    Output out;
    out.screenOn = screenOn_;
    if (!started_ || exit_ != Exit::None) return out;
    if (down) {
        if (keyDown_) return out;   // a second press without a release: the first one counts
        keyDown_ = true;
        holdAt_ = now + config_.holdMs;
        light(now, &out);
        return out;
    }
    if (!keyDown_) return out;   // a release whose press was not seen
    keyDown_ = false;
    holdAt_ = kNever;
    // The screen stays on screenOnMs from the release, as from a short press.
    if (screenOn_) offAt_ = now + config_.screenOnMs;
    return out;
}

Output ChargeCore::supply(Ms now, const Reading& r) {
    Output out;
    out.screenOn = screenOn_;
    if (!started_ || exit_ != Exit::None) return out;
    const Reading old = reading_;
    reading_ = r;
    const bool becameKnown = !knownSeen_ && r.known();
    if (r.known()) knownSeen_ = true;
    pollAt_ = now + pollPeriod(now);
    if (old.online != r.online) {
        unplugAt_ = r.online ? kNever : now + config_.unplugMs;
        light(now, &out);
    } else if (becameKnown) {
        // The battery's driver came after the start: the level replaces the "?" once.
        light(now, &out);
    } else if (screenOn_ && old != r) {
        out.redraw = true;
    }
    // Still out when the unplug deadline came: power off.
    if (!r.online && unplugAt_ != kNever && now >= unplugAt_) return end(Exit::PowerOff);
    return out;
}

Output ChargeCore::tick(Ms now) {
    Output out;
    out.screenOn = screenOn_;
    if (!started_ || exit_ != Exit::None) return out;
    if (keyDown_ && now >= holdAt_) return end(Exit::Boot);
    if (screenOn_ && now >= offAt_) {
        screenOn_ = false;
        offAt_ = kNever;
        out.screenChanged = true;
        out.screenOn = false;
    }
    // A fresh reading decides the unplug (supply() powers off when it is still out).
    if (now >= pollAt_ || (unplugAt_ != kNever && now >= unplugAt_)) {
        out.readSupplies = true;
        pollAt_ = now + pollPeriod(now);
    }
    return out;
}

Ms ChargeCore::nextDeadline() const {
    if (!started_ || exit_ != Exit::None) return kNever;
    Ms d = pollAt_;
    if (keyDown_) d = std::min(d, holdAt_);
    if (screenOn_) d = std::min(d, offAt_);
    d = std::min(d, unplugAt_);
    return d;
}

bool ChargeCore::shouldSuspend() const {
    return config_.suspend && started_ && exit_ == Exit::None && !screenOn_ && !keyDown_ && unplugAt_ == kNever &&
           reading_.online && knownSeen_;
}

}  // namespace charge
}  // namespace thimsy
