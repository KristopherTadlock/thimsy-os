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

// The host's clock and time zone (FakeSys.h): recorded; the host's clock is never changed.

#include <atomic>
#include <string>

#include "FakeSys.h"
#include "platform/seams/Clock.h"

namespace nanohost {

namespace {

std::atomic<bool> gInternetTime{true};

}  // namespace

void setFakeInternetTime(bool ok) {
    gInternetTime.store(ok);
}

}  // namespace nanohost

namespace nanoseam {
namespace sysclock {

void setTimeManually(long long epochMs) {
    if (epochMs <= 0) return;
    nanohost::recordSys("time set " + std::to_string(epochMs));
}

bool setFromInternet() {
    nanohost::recordSys("time sync");
    return nanohost::gInternetTime.load();
}

void setTimeZoneManually(const std::string& tz) {
    nanohost::recordSys("zone manual " + tz);
}

void setAutoTimeZone(const std::string& olson) {
    nanohost::recordSys("zone auto " + olson);
}

void setTimeZone(const std::string& tz) {
    nanohost::recordSys("zone " + tz);
}

}  // namespace sysclock
}  // namespace nanoseam
