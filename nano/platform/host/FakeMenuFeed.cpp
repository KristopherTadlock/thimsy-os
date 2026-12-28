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

// The host's menu feed (FakeMenuFeed.h): a pipe the runner's `feed` lines fill, read by Nano as
// Linux's padd tap (CU-W40-D3-6).

#define LOG_TAG "NanoHost"

#include "FakeMenuFeed.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "FakeInput.h"
#include "HostControl.h"
#include "NanoPadTransform.h"
#include "platform/seams/MenuFeed.h"

namespace nanohost {

namespace {

std::mutex gMu;
int gRead = -1;          // guarded by gMu
int gWrite = -1;         // guarded by gMu
MenuFeedRecord gRecord;  // guarded by gMu

// Every whole event the pipe holds now. gMu held.
void drainLocked(std::vector<struct input_event>* into) {
    struct input_event ev;
    for (;;) {
        const ssize_t n = ::read(gRead, &ev, sizeof(ev));
        if (n != (ssize_t)sizeof(ev)) break;   // EAGAIN: empty (the writer writes whole events)
        into->push_back(ev);
    }
}

}  // namespace

bool installMenuFeed() {
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gRecord.installed) return true;
        int fds[2];
        if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) {
            ALOGE("fake menu feed: pipe: %s", strerror(errno));
            return false;
        }
        gRead = fds[0];
        gWrite = fds[1];
        gRecord.installed = true;
    }
    setFeedHandler([](uint16_t type, uint16_t code, int32_t value) { return feedEvent(type, code, value); });
    return true;
}

bool feedEvent(uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ev.input_event_sec = ts.tv_sec;
    ev.input_event_usec = ts.tv_nsec / 1000;
    ev.type = type;
    ev.code = code;
    ev.value = value;
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gWrite < 0 || ::write(gWrite, &ev, sizeof(ev)) != (ssize_t)sizeof(ev)) return false;
        gRecord.written++;
    }
    event("feed", "\"type\":" + std::to_string(type) + ",\"code\":" + std::to_string(code) +
                      ",\"value\":" + std::to_string(value));
    return true;
}

MenuFeedRecord menuFeedRecord() {
    std::lock_guard<std::mutex> lock(gMu);
    return gRecord;
}

void resetMenuFeedForTest() {
    setFeedHandler(nullptr);
    std::lock_guard<std::mutex> lock(gMu);
    if (gRead >= 0) ::close(gRead);
    if (gWrite >= 0) ::close(gWrite);
    gRead = gWrite = -1;
    gRecord = MenuFeedRecord();
}

}  // namespace nanohost

namespace nanoseam {

bool menuFeedPresent() { return true; }

void menuFeedStandby(bool on) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(nanohost::gMu);
        nanohost::gRecord.standbyCalls++;
        changed = nanohost::gRecord.standby != on;
        nanohost::gRecord.standby = on;
    }
    if (changed) nanohost::event("input", std::string("\"op\":\"standby\",\"on\":") + (on ? "true" : "false"));
}

int menuFeedFd() {
    if (!nanohost::inputRecord().silenced) return -1;
    std::lock_guard<std::mutex> lock(nanohost::gMu);
    return nanohost::gRead;
}

int menuFeedSummonSeq() { return property_get_int32("sys.thimsy.padd.summon_seq", 0); }

size_t readMenuFeed(std::vector<struct input_event>* out, std::vector<int>* ruleCodes) {
    const bool silenced = nanohost::inputRecord().silenced;
    std::vector<struct input_event> got;
    std::lock_guard<std::mutex> lock(nanohost::gMu);
    if (nanohost::gRead < 0) return 0;
    nanohost::drainLocked(&got);
    if (!silenced || out == nullptr) {
        nanohost::gRecord.dropped += got.size();
        return 0;
    }
    nanohost::gRecord.delivered += got.size();
    out->insert(out->end(), got.begin(), got.end());
    // The runner writes gamepad.rst codes and nothing reads them by a print on the host, so a key's
    // stored code is its position in gammapad's numbering, as the menu's capture took it before I1.
    if (ruleCodes) {
        for (const struct input_event& ev : got)
            ruleCodes->push_back(ev.type == EV_KEY ? android::padxform::ruleFromStandard(ev.code) : ev.code);
    }
    return got.size();
}

}  // namespace nanoseam
