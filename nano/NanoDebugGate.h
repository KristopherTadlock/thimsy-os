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

// Developer Options' USB Debugging and Wireless Debugging (adb_enabled, adb_wifi_enabled), shared by
// both builds (parity-14; docs/linux/design/parity-14-usb-debugging-typec.md):
//
// - The credential rule. Turning a switch on while root has no password or key of the user's own
//   (nanoseam::debug::passwordSet, always true on Android, where adbd asks per computer and per
//   network) holds the switch's write, and the keyboard asks for a password. The password is set on
//   a worker thread (nanoseam::debug::setPassword blocks: Linux's session runs thimsy-ssh-passwd),
//   and the menu thread's tick then runs the held write, or says the password was not set. No
//   confirm otherwise: Android's Nano asks none either.
// - A copy over MTP stops when USB Debugging changes: the port's functions change (adb beside MTP
//   on Android, NCM beside MTP on Linux), so the computer sees the device leave and come back.
//   Nano says so first when files are moving (nanoplat::Power::fileTransferActive).
//
// No Android code: host-tested (test/unit/NanoDebugGate_test.cpp).
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <utility>

namespace android {
namespace nanodebug {

constexpr const char* kUsbKey = "adb_enabled";
constexpr const char* kWifiKey = "adb_wifi_enabled";

inline bool isDebugKey(const std::string& key) { return key == kUsbKey || key == kWifiKey; }
inline bool isOn(const std::string& value) { return value == "1"; }

// True when changing KEY from OLD to NEW stops a copy in progress (USB Debugging on or off while
// files move over MTP).
inline bool stopsTransfer(const std::string& key, const std::string& oldValue, const std::string& newValue,
                          bool transferActive) {
    return transferActive && key == kUsbKey && isOn(oldValue) != isOn(newValue);
}

// The credential gate of the two switches. Everything but the worker runs on the menu thread.
class Gate {
 public:
    enum class Commit {
        Write,        // go ahead and write (not a debugging switch, turning off, a credential is
                      // set, or the gate's own replay of the write it held)
        AskPassword,  // the write is held: ask for a password and pass it to submit()
        Busy,         // a password is being set now: nothing is written, nothing asked
    };
    enum class Tick { Idle, Running, Applied, Failed };
    using Spawn = std::function<void(std::function<void()> job)>;
    using SetPassword = std::function<bool(const std::string& password)>;

    // KEY's value VAL is about to be written; APPLY writes it.
    Commit commit(const std::string& key, const std::string& val, bool passwordSet, std::function<void()> apply) {
        if (!isDebugKey(key) || !isOn(val) || replaying_) return Commit::Write;
        if (state_.load() != kIdle) return Commit::Busy;
        if (passwordSet) return Commit::Write;
        held_ = std::move(apply);
        return Commit::AskPassword;
    }

    // The keyboard's text: SPAWN runs a job that sets it with SET (on a thread of its own in Nano),
    // then calls DONE (Nano: a frame is due, so tick() runs). False when no write is held, a
    // password is being set already, or the text is empty.
    bool submit(const std::string& password, const Spawn& spawn, SetPassword set,
                std::function<void()> done = nullptr) {
        if (!held_ || password.empty()) return false;
        int idle = kIdle;
        if (!state_.compare_exchange_strong(idle, kRunning)) return false;
        // password's own copy, not const (a plain capture of the const reference would be): wiped below.
        spawn([this, password = std::string(password), set = std::move(set), done = std::move(done)]() mutable {
            const bool ok = set && set(password);
            for (char& c : password) c = '\0';
            state_.store(ok ? kOk : kFailed);
            if (done) done();
        });
        return true;
    }

    // Each frame: one atomic load while nothing runs. Applied: the held write ran (the gate lets
    // it through, as a replay). Failed: the password was not set, and the write is dropped.
    Tick tick() {
        const int s = state_.load();
        if (s == kIdle) return Tick::Idle;
        if (s == kRunning) return Tick::Running;
        state_.store(kIdle);
        std::function<void()> held = std::move(held_);
        held_ = nullptr;
        if (s == kFailed) return Tick::Failed;
        replaying_ = true;
        if (held) held();
        replaying_ = false;
        return Tick::Applied;
    }

    bool holding() const { return static_cast<bool>(held_); }
    bool running() const { return state_.load() == kRunning; }

 private:
    static constexpr int kIdle = 0, kRunning = 1, kOk = 2, kFailed = 3;
    std::atomic<int> state_{kIdle};   // written by the worker once, read by the menu thread
    std::function<void()> held_;      // the menu thread's only
    bool replaying_ = false;
};

}  // namespace nanodebug
}  // namespace android
