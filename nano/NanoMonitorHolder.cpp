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

// NanoMonitorHolder.h: nano-144's DisplayManagerService monitor-mode methods, in the same order and
// with the same answers. Each method names the Java it follows.

#define LOG_TAG "NanoMonitorHolder"

#include "NanoMonitorHolder.h"

#include <log/log.h>

#include <chrono>
#include <sstream>

namespace android {
namespace monhold {

using monpolicy::Choice;

Holder::Holder(Platform* platform) : platform_(platform) {}

// gammaosSettleApplyingLocked, with Linux's one kind of end: clean or not.
void Holder::start(bool cleanEnd) {
    std::lock_guard<std::mutex> lk(mu_);
    if (started_) return;
    started_ = true;
    store_ = monpolicy::Store::parse(platform_->readStore());
    if (store_.applying.empty() && store_.crashKept.empty()) return;
    if (!store_.applying.empty() && cleanEnd) {
        ALOGI("the last run ended cleanly; the monitor modes it was applying are kept");
    }
    for (const std::string& key : store_.settle(cleanEnd, false)) {
        ALOGW("monitor %s didn't get through its mode before the last run ended; its stored mode is "
              "dropped and its Auto skips the native step",
              key.c_str());
    }
    saveLocked();
}

// gammaosStoredModeLocked
const Mode* Holder::storedLocked() {
    if (!connected_) return nullptr;
    if (!monitor_.key.empty()) {
        const auto it = store_.modes.find(monitor_.key);
        return it == store_.modes.end() ? nullptr : &it->second;
    }
    const auto it = sessionModes_.find(monitor_.uniqueId);
    return it == sessionModes_.end() ? nullptr : &it->second;
}

// gammaosChoiceLocked (LocalDisplayAdapter.gammaosChoice with gammaosMonitorAutoNativeLocked), and Auto
// takes a 1366 x 768 panel's own mode (roundedNativeMode).
Choice Holder::choiceLocked(const Mode* trial, const Mode* stored) {
    const bool noNative = !monitor_.key.empty() && store_.noNative.count(monitor_.key) > 0;
    const int width = noNative ? 0 : monitor_.nativeWidth, height = noNative ? 0 : monitor_.nativeHeight;
    const bool dual = platform_->dual(), uhd = platform_->uhd();
    Choice c = monpolicy::monitorMode(monitor_.modes, monitor_.atConnect, trial, stored, dual, uhd, width, height);
    if (c.why == monpolicy::kWhyAuto) {
        const int own = monpolicy::roundedNativeMode(monitor_.modes, dual, uhd, width, height);
        if (own >= 0) c.index = own;
    }
    return c;
}

// gammaosHeldMode
const Mode* Holder::heldModeLocked(const Choice& c) {
    if (c.index < 0 || c.index >= (int)monitor_.modes.size()) return nullptr;
    return &monitor_.modes[(size_t)c.index];
}

static std::string modeText(const Mode* m) { return m == nullptr ? "null" : monpolicy::text(*m); }

// gammaosHeldTextLocked
std::string Holder::heldTextLocked() {
    const Mode* trial = trialOn_ ? &trial_.mode : nullptr;
    return std::string(trial != nullptr ? "trial " : "") + modeText(heldModeLocked(choiceLocked(trial, storedLocked())));
}

// gammaosIsActiveLocked
bool Holder::isActiveLocked(const Mode& m) {
    if (!connected_ || active_ < 0 || active_ >= (int)monitor_.modes.size()) return false;
    const Mode& a = monitor_.modes[(size_t)active_];
    return m.matches(a.width, a.height, a.hz);
}

// gammaosApplyMonitorChoiceLocked
void Holder::applyChoiceLocked() {
    held_ = heldTextLocked();
    platform_->apply();
    publishLocked();
    updateApplyingLocked();
}

// gammaosPublishMonitorModeLocked
void Holder::publishLocked() {
    std::string value;
    if (connected_) {
        const Choice c = choiceLocked(trialOn_ ? &trial_.mode : nullptr, storedLocked());
        value = monpolicy::propValue(heldModeLocked(c), c.why);
    }
    if (propSet_ && value == prop_) return;
    propSet_ = true;
    prop_ = value;
    platform_->publish(value);
}

// gammaosSaveMonitorModesLocked. False: not written. Nano reads the store again after every game, so a
// verb that changes a stored mode must not say it did then.
bool Holder::saveLocked() { return platform_->writeStore(store_.format()); }

// gammaosMonitorConnectedLocked, after the listener's removal of the monitor before.
void Holder::connected(const Monitor& monitor) {
    std::lock_guard<std::mutex> lk(mu_);
    if (connected_) removedLocked();
    connected_ = true;
    monitor_ = monitor;
    if (monitor_.atConnect >= (int)monitor_.modes.size()) monitor_.atConnect = -1;
    active_ = -1;
    if (!monitor_.key.empty() && store_.noNative.count(monitor_.key) > 0) {
        ALOGI("monitor %s: Auto skips the native step", monitor_.key.c_str());
    }
    markApplyingLocked();
    held_ = heldTextLocked();
    publishLocked();
    changed_.notify_all();
}

void Holder::removed() {
    std::lock_guard<std::mutex> lk(mu_);
    removedLocked();
    publishLocked();
    changed_.notify_all();
}

// gammaosDisplayDeviceRemovedLocked
void Holder::removedLocked() {
    if (!connected_) return;
    sessionModes_.erase(monitor_.uniqueId);
    held_.clear();
    if (applying_ != nullptr && store_.unplugged(applying_->key)) {
        ALOGI("monitor %s unplugged while its mode was applying; nothing is dropped", applying_->key.c_str());
        saveLocked();
    }
    applying_.reset();
    applyingDueMs_ = -1;
    if (trialOn_) {
        ALOGI("monitor unplugged during the trial of %s", monpolicy::text(trial_.mode).c_str());
        trialOn_ = false;
        trialGeneration_++;
    }
    connected_ = false;
    monitor_ = Monitor();
    active_ = -1;
}

// The device's mode changed: gammaosHeldChangedLocked and gammaosUpdateApplyingLocked, and the
// trial's wait (gammaosTryMonitorMode) sees it.
void Holder::activeChanged(int index) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!connected_) return;
    active_ = index >= 0 && index < (int)monitor_.modes.size() ? index : -1;
    heldChangedLocked();
    updateApplyingLocked();
    changed_.notify_all();
}

// gammaosHeldChangedLocked
void Holder::heldChangedLocked() {
    const std::string now = heldTextLocked();
    const std::string before = held_;
    held_ = now;
    if (before.empty() || before == now || before.rfind("trial ", 0) == 0 || now.rfind("trial ", 0) == 0 ||
        applying_ != nullptr) {
        return;
    }
    ALOGI("monitor held at %s now (was %s)", now.c_str(), before.c_str());
    markApplyingLocked();
}

// gammaosMarkApplyingLocked
void Holder::markApplyingLocked() {
    if (!connected_ || monitor_.key.empty() || trialOn_) return;
    const Mode* stored = storedLocked();
    const Choice choice = choiceLocked(nullptr, stored);
    std::string what;
    if (choice.why == monpolicy::kWhyUser) {
        what = "its stored mode " + modeText(stored);
    } else if (choice.index >= 0 &&
               choice.index != monpolicy::monitorMode(monitor_.modes, monitor_.atConnect, nullptr, stored,
                                                      platform_->dual(), platform_->uhd(), 0, 0)
                                       .index) {
        what = "Auto's native pick " + modeText(heldModeLocked(choice));
    } else {
        return;
    }
    ALOGI("monitor %s runs at %s", monitor_.key.c_str(), what.c_str());
    store_.applying.insert(monitor_.key);
    saveLocked();
    applying_.reset(new monpolicy::Applying());
    applying_->key = monitor_.key;
    applyingDueMs_ = -1;
    updateApplyingLocked();
}

// gammaosUpdateApplyingLocked; the handler's delayed check is applyingDueMs_, which tick() runs.
void Holder::updateApplyingLocked() {
    if (applying_ == nullptr) return;
    if (store_.applying.count(applying_->key) == 0) {
        applying_.reset();
        applyingDueMs_ = -1;
        return;
    }
    const Mode* held = heldModeLocked(choiceLocked(nullptr, storedLocked()));
    const bool atMode = !trialOn_ && held != nullptr && isActiveLocked(*held);
    const int64_t now = platform_->nowMs();
    const int64_t wait = applying_->update(atMode, now);
    if (wait == 0) {
        ALOGI("monitor %s got through its mode", applying_->key.c_str());
        store_.applying.erase(applying_->key);
        applying_.reset();
        applyingDueMs_ = -1;
        saveLocked();
    } else {
        applyingDueMs_ = wait > 0 ? now + wait : -1;
    }
}

// gammaosEndTrialLocked
void Holder::endTrialLocked(const std::string& why) {
    if (!trialOn_) return;
    ALOGI("monitor mode trial of %s ended: %s", monpolicy::text(trial_.mode).c_str(), why.c_str());
    trialOn_ = false;
    trialGeneration_++;
    if (connected_) {
        applyChoiceLocked();
    } else {
        publishLocked();
    }
    changed_.notify_all();
}

// The handler's posts: gammaosVerifyTrial at VERIFY_MS, gammaosTrialTimedOut at TRIAL_MS and the
// applying check.
void Holder::tick() {
    std::lock_guard<std::mutex> lk(mu_);
    const int64_t now = platform_->nowMs();
    if (trialOn_ && trial_.verifyMs >= 0 && now >= trial_.verifyMs) {
        trial_.verifyMs = -1;   // once
        if (!isActiveLocked(trial_.mode)) {
            trialFailure_ = "the monitor didn't switch to " + monpolicy::text(trial_.mode) + " within " +
                            std::to_string(monpolicy::kVerifyMs / 1000) + " s";
            endTrialLocked(trialFailure_);
        }
    }
    if (trialOn_ && now >= trial_.endsMs) endTrialLocked("not kept in time");
    if (applyingDueMs_ >= 0 && now >= applyingDueMs_) {
        applyingDueMs_ = -1;
        updateApplyingLocked();
    }
}

int Holder::heldIndex() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!connected_) return -1;
    return choiceLocked(trialOn_ ? &trial_.mode : nullptr, storedLocked()).index;
}

std::string Holder::propValue() {
    std::lock_guard<std::mutex> lk(mu_);
    return prop_;
}

// gammaosListMonitorModes; "" with no monitor.
std::string Holder::listLocked() {
    if (!connected_) return std::string();
    const Mode* stored = storedLocked();
    const Mode* trial = trialOn_ ? &trial_.mode : nullptr;
    const Choice held = choiceLocked(trial, stored);
    monpolicy::ListFacts f;
    f.monitor = monitor_.uniqueId;
    f.key = monitor_.key;
    if (const Mode* m = heldModeLocked(held)) f.held = *m;
    f.why = held.why;
    if (active_ >= 0) f.active = monitor_.modes[(size_t)active_];
    if (const Mode* m = heldModeLocked(choiceLocked(nullptr, nullptr))) f.autoMode = *m;
    int nw = 0, nh = 0;
    if (monpolicy::nativeSize(monitor_.nativeWidth, monitor_.nativeHeight, &nw, &nh)) {
        const bool rounded = monpolicy::roundedNativeMode(monitor_.modes, platform_->dual(), platform_->uhd(),
                                                          monitor_.nativeWidth, monitor_.nativeHeight) >= 0;
        f.nativeWidth = rounded ? monitor_.nativeWidth : nw;
        f.nativeHeight = nh;
    }
    f.nativeAuto = !(!monitor_.key.empty() && store_.noNative.count(monitor_.key) > 0);
    f.stored = stored;
    if (const Mode* m = heldModeLocked(choiceLocked(nullptr, stored))) f.revert = *m;
    f.trial = trial;
    if (trial != nullptr) f.trialLeftMs = std::max<int64_t>(0, trial_.endsMs - platform_->nowMs());
    for (int i : monpolicy::listOrder(monitor_.modes, platform_->dual(), platform_->uhd())) {
        f.modes.push_back(monitor_.modes[(size_t)i]);
    }
    return monpolicy::listText(f);
}

// gammaosTryMonitorMode
std::string Holder::tryMode(const Mode& want) {
    std::unique_lock<std::mutex> lk(mu_);
    if (!connected_) return "error: no monitor";
    const std::string refusal = monpolicy::tryRefusal(monitor_.modes, want, platform_->dual(), platform_->uhd());
    if (!refusal.empty()) return "error: " + monpolicy::text(want) + ": " + refusal;
    endTrialLocked("another trial started");
    const int found = monpolicy::find(monitor_.modes, want);
    if (found < 0) return "error: " + monpolicy::text(want) + ": not one of the monitor's modes";
    trial_.mode = monitor_.modes[(size_t)found];
    const int64_t now = platform_->nowMs();
    trial_.endsMs = now + monpolicy::kTrialMs;
    trial_.verifyMs = now + monpolicy::kVerifyMs;
    trialFailure_.clear();
    trialOn_ = true;
    const int generation = ++trialGeneration_;
    trial_.generation = generation;
    ALOGI("monitor mode trial of %s", monpolicy::text(trial_.mode).c_str());
    applyChoiceLocked();
    const int64_t end = now + monpolicy::kVerifyMs + 500;
    while (true) {
        if (generation != trialGeneration_) {
            return "error: " + (trialFailure_.empty() ? std::string("the trial ended") : trialFailure_) +
                   "; back at " + prop_;
        }
        if (isActiveLocked(trial_.mode)) {
            const int64_t left = std::max<int64_t>(0, trial_.endsMs - platform_->nowMs());
            return monpolicy::trialText(trial_.mode, left, [&] {
                const Mode* m = heldModeLocked(choiceLocked(nullptr, storedLocked()));
                return m != nullptr ? *m : Mode();
            }());
        }
        if (platform_->nowMs() >= end) return "error: the monitor didn't switch to " + monpolicy::text(trial_.mode);
        changed_.wait_for(lk, std::chrono::milliseconds(100));
    }
}

// gammaosKeepMonitorMode
std::string Holder::keepLocked() {
    if (!trialOn_) return "error: no trial is running";
    if (!connected_ || !isActiveLocked(trial_.mode)) return "error: " + monpolicy::text(trial_.mode) + " isn't active";
    const Mode kept = trial_.mode;
    const std::string key = monitor_.key;
    if (!key.empty()) {
        const monpolicy::Store before = store_;
        store_.modes[key] = kept;
        store_.applying.erase(key);
        if (!saveLocked()) {
            store_ = before;
            endTrialLocked("it could not be saved");
            return "error: " + monpolicy::text(kept) + " could not be saved; back at " + prop_;
        }
    } else {
        sessionModes_[monitor_.uniqueId] = kept;
    }
    ALOGI("monitor %s keeps %s", key.empty() ? "null" : key.c_str(), monpolicy::text(kept).c_str());
    trialOn_ = false;
    trialGeneration_++;
    applyChoiceLocked();
    changed_.notify_all();
    return "kept " + monpolicy::text(kept) + (key.empty() ? " until unplugged" : "");
}

// gammaosRevertMonitorMode
std::string Holder::revertLocked() {
    if (!trialOn_) return "no trial";
    endTrialLocked("reverted");
    return "reverted to " + prop_;
}

// gammaosAutoMonitorMode
std::string Holder::autoLocked() {
    endTrialLocked("auto");
    if (!connected_) return "error: no monitor";
    if (!monitor_.key.empty()) {
        const monpolicy::Store before = store_;
        const bool hadMode = store_.modes.erase(monitor_.key) > 0;
        const bool hadMarker = store_.applying.erase(monitor_.key) > 0;
        if ((hadMode || hadMarker) && !saveLocked() && hadMode) {
            store_ = before;
            return "error: the change could not be saved; still at " + prop_;
        }
    }
    sessionModes_.erase(monitor_.uniqueId);
    applyChoiceLocked();
    markApplyingLocked();
    return "auto " + prop_;
}

// gammaosForgetMonitorModes
std::string Holder::forgetLocked() {
    endTrialLocked("forget");
    const monpolicy::Store before = store_;
    const size_t n = store_.modes.size();
    store_.modes.clear();
    store_.applying.clear();
    // None in memory is not enough: after a crash on a full card start() dropped a mode that the file still
    // holds, and the next Nano reads the file.
    if (!saveLocked() && (n > 0 || !monpolicy::Store::parse(platform_->readStore()).modes.empty())) {
        store_ = before;
        return "error: the change could not be saved";
    }
    sessionModes_.clear();
    if (connected_) {
        applyChoiceLocked();
        markApplyingLocked();
    }
    publishLocked();
    return "forgot " + std::to_string(n) + (n == 1 ? " monitor" : " monitors");
}

// DisplayManagerShellCommand.gammaosMonitorMode: the answer as the shell command prints it.
std::string Holder::command(const std::string& args, int* status) {
    std::istringstream in(args);
    std::vector<std::string> a;
    for (std::string w; in >> w;) a.push_back(w);
    const std::string verb = a.empty() ? std::string() : a[0];
    auto arg = [&](size_t i) { return i < a.size() ? a[i] : std::string(); };
    std::string result;
    if (verb == "list") {
        std::lock_guard<std::mutex> lk(mu_);
        result = listLocked();
        if (result.empty()) result = "error: no monitor";
    } else if (verb == "try") {
        Mode want;
        if (!monpolicy::of(arg(1), arg(2), arg(3), &want)) {
            *status = 1;
            return "Error: try takes a width, a height and a refresh rate, e.g. try 2560 1440 60\n";
        }
        result = tryMode(want);
    } else if (verb == "keep") {
        std::lock_guard<std::mutex> lk(mu_);
        result = keepLocked();
    } else if (verb == "revert") {
        std::lock_guard<std::mutex> lk(mu_);
        result = revertLocked();
    } else if (verb == "auto") {
        std::lock_guard<std::mutex> lk(mu_);
        result = autoLocked();
    } else if (verb == "forget") {
        std::lock_guard<std::mutex> lk(mu_);
        result = forgetLocked();
    } else {
        *status = 1;
        return "Error: gammaos-monitor-mode takes list, try WIDTH HEIGHT REFRESH-RATE, keep, revert, auto or "
               "forget\n";
    }
    if (result.rfind("error: ", 0) == 0) {
        *status = 1;
        return "Error: " + result.substr(7) + "\n";
    }
    *status = 0;
    if (result.empty() || result.back() != '\n') result += '\n';
    return result;
}

bool Holder::timersPending() {
    std::lock_guard<std::mutex> lk(mu_);
    return trialOn_ || applyingDueMs_ >= 0;
}

std::map<std::string, Mode> Holder::sessionModes() {
    std::lock_guard<std::mutex> lk(mu_);
    return sessionModes_;
}

void Holder::setSessionModes(const std::map<std::string, Mode>& modes) {
    std::lock_guard<std::mutex> lk(mu_);
    sessionModes_ = modes;
}

}  // namespace monhold
}  // namespace android
