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

// The firmware's SystemLocale (platform/seams/SystemLocale.h): Settings.System system_locales through the
// `settings` tool, on one worker thread.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/SystemLocale.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoLaunch.h"   // shellQuote
#include "NanoLocaleCode.h"
#include "NanoThreadPriority.h"
#include "platform/firmware/SystemLocale.h"

namespace {

struct Work {
    std::mutex lock;
    std::condition_variable ended;
    std::string wanted;     // the latest pick, until the worker takes it
    bool running = false;
};

// Never destroyed: the worker may still run while the process ends.
Work& work() {
    static Work* w = new Work;
    return *w;
}

bool androidUp() {
    return property_get_bool("sys.boot_completed", false);
}

// Android's list; empty when it was never set. False when it could not be read.
bool readList(std::string* list) {
    FILE* f = popen("settings get system system_locales 2>/dev/null", "r");
    if (!f) return false;
    std::string out;
    char buf[256];
    while (fgets(buf, sizeof(buf), f)) out += buf;
    if (pclose(f) != 0) return false;
    out.erase(out.find_last_not_of(" \r\n") + 1);
    *list = out == "null" ? std::string() : out;
    return true;
}

void bringInLine(const std::string& locale) {
    std::string list;
    if (!readList(&list)) {
        ALOGW("NanoMenu: Android's languages could not be read; its apps may not follow %s", locale.c_str());
        return;
    }
    const std::string want = android::nanolocale::localeListFor(list, locale);
    if (want == list) {
        ALOGI("NanoMenu: Android's languages stay [%s]", list.c_str());
        return;
    }
    const std::string cmd = "settings put system system_locales " + nanolaunch::shellQuote(want) + " 2>/dev/null";
    if (system(cmd.c_str()) != 0) {
        ALOGW("NanoMenu: Android's languages were not stored; its apps stay with [%s]", list.c_str());
        return;
    }
    ALOGI("NanoMenu: Android's languages are [%s], were [%s]", want.c_str(), list.c_str());
}

void run() {
    android::nanoThreadNormalPriority();
    // The setup wizard and the home are there before Android's settings are (3 minutes at most, then a try).
    for (int i = 0; i < 360 && !androidUp(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(500));
    Work& w = work();
    std::unique_lock<std::mutex> l(w.lock);
    while (!w.wanted.empty()) {
        std::string locale;
        locale.swap(w.wanted);
        l.unlock();
        bringInLine(locale);
        l.lock();
    }
    w.running = false;
    w.ended.notify_all();
}

}  // namespace

void nanoseam::syslocale::languagePicked(const std::string& locale) {
    if (locale.empty()) return;
    Work& w = work();
    std::lock_guard<std::mutex> l(w.lock);
    w.wanted = locale;
    if (w.running) return;   // the worker takes it before it ends
    w.running = true;
    std::thread(run).detach();
}

bool nanofirmware::finishLanguageList(int maxMs) {
    Work& w = work();
    std::unique_lock<std::mutex> l(w.lock);
    if (!w.running) return true;
    if (!androidUp()) return false;
    return w.ended.wait_for(l, std::chrono::milliseconds(maxMs), [&w] { return !w.running; });
}
