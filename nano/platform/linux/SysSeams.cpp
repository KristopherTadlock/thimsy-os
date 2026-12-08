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

// What Linux's system seams share (SysSeams.h).

#define LOG_TAG "ThimsySysSeams"

#include "SysSeams.h"

#include <errno.h>
#include <time.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "ControlKeys.h"

namespace nanolinux {
namespace sysseams {

namespace {

// How often requestAndWait looks at the answer key. Only on the caller's worker thread, only while
// it waits: nothing is polled otherwise.
constexpr int kPollMs = 100;

std::mutex gHooksMu;
Hooks gHooks;   // guarded by gHooksMu

std::string getProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// The request this thread writes, seen through the store's observer: controlkeys' default request
// writes the key on the caller's thread, and the store calls observers on the writing thread, so a
// request another thread writes at the same moment is never taken for this one.
struct SeenRequest {
    std::mutex mu;
    std::string value;   // guarded by mu: "<seq>:<verb>", or "" before it is written
};

}  // namespace

void setHooksForTest(Hooks h) {
    std::lock_guard<std::mutex> lock(gHooksMu);
    gHooks = std::move(h);
}

Hooks hooks() {
    std::lock_guard<std::mutex> lock(gHooksMu);
    return gHooks;
}

nanoplat::SystemActions* actions() {
    Hooks h = hooks();
    if (h.actions != nullptr) return h.actions;
    return nanoplat::get().actions.get();
}

void sleepMs(int ms) {
    if (ms <= 0) return;
    Hooks h = hooks();
    if (h.sleepMs) {
        h.sleepMs(ms);
        return;
    }
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

void request(const std::string& verb) {
    Hooks h = hooks();
    if (h.sessionRequest) {
        h.sessionRequest(verb);
        return;
    }
    controlkeys::sessionRequest(verb);
}

Answer requestAndWait(const std::string& verb, int timeoutMs) {
    Hooks h = hooks();
    if (h.sessionRequest) {
        h.sessionRequest(verb);
        return Answer::Unanswered;
    }
    auto seen = std::make_shared<SeenRequest>();
    const std::thread::id me = std::this_thread::get_id();
    const std::string suffix = ":" + verb;
    const int id = nanocompat::addPropertyObserver(
        kRequestKey, [seen, me, suffix](std::string_view, std::string_view value) {
            if (std::this_thread::get_id() != me) return;
            if (value.size() <= suffix.size() ||
                value.compare(value.size() - suffix.size(), suffix.size(), suffix) != 0)
                return;
            std::lock_guard<std::mutex> lock(seen->mu);
            if (seen->value.empty()) seen->value = std::string(value);
        });
    controlkeys::sessionRequest(verb);
    nanocompat::removePropertyObserver(id);

    std::string written;
    {
        std::lock_guard<std::mutex> lock(seen->mu);
        written = seen->value;
    }
    const std::string seq = written.empty() ? std::string() : written.substr(0, written.size() - suffix.size());
    if (!allDigits(seq)) {
        ALOGW("session request %s: its sequence number was not seen; not waiting for the answer", verb.c_str());
        return Answer::Unanswered;
    }
    const std::string prefix = seq + ":";
    for (int waited = 0;; waited += kPollMs) {
        const std::string done = getProp(kDoneKey);
        if (done.compare(0, prefix.size(), prefix) == 0) {
            if (done.compare(prefix.size(), std::string::npos, "ok") == 0) return Answer::Ok;
            ALOGW("session request %s: %s", verb.c_str(), done.c_str());
            return Answer::Error;
        }
        if (waited >= timeoutMs) {
            ALOGW("session request %s: no answer in %d ms", verb.c_str(), timeoutMs);
            return Answer::Unanswered;
        }
        sleepMs(kPollMs);
    }
}

}  // namespace sysseams
}  // namespace nanolinux
