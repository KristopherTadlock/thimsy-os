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

// The host's fake game pause (FakeGamePause.h).

#define LOG_TAG "NanoHost"

#include "FakeGamePause.h"

#include <memory>
#include <mutex>
#include <string>

#include "HostControl.h"

namespace nanohost {

namespace {

std::mutex gRecordMu;
GamePauseRecord gRecord;  // guarded by gRecordMu

class FakeGamePause : public nanoplat::GamePause {
 public:
    FakeGamePause() {
        std::lock_guard<std::mutex> lock(gRecordMu);
        gRecord = GamePauseRecord();
    }

    void pause(const std::string& package) override {
        {
            std::lock_guard<std::mutex> lock(gRecordMu);
            gRecord.pauses++;
            gRecord.package = package;
        }
        event("pause", "\"op\":\"pause\",\"package\":" + jsonQuote(package));
    }

    void resume() override {
        {
            std::lock_guard<std::mutex> lock(gRecordMu);
            gRecord.resumes++;
        }
        event("pause", "\"op\":\"resume\"");
    }

    void abandon(bool exitKey) override {
        {
            std::lock_guard<std::mutex> lock(gRecordMu);
            gRecord.abandons++;
            gRecord.lastExitKey = exitKey;
        }
        event("pause", std::string("\"op\":\"abandon\",\"exit_key\":") + (exitKey ? "true" : "false"));
    }

    void resumeKept() override {
        {
            std::lock_guard<std::mutex> lock(gRecordMu);
            gRecord.keptResumes++;
        }
        event("pause", "\"op\":\"resume_kept\"");
    }

    void recover() override {
        {
            std::lock_guard<std::mutex> lock(gRecordMu);
            gRecord.recovers++;
        }
        event("pause", "\"op\":\"recover\"");
    }
};

}  // namespace

std::unique_ptr<nanoplat::GamePause> createFakeGamePause() {
    return std::unique_ptr<nanoplat::GamePause>(new FakeGamePause);
}

GamePauseRecord gamePauseRecord() {
    std::lock_guard<std::mutex> lock(gRecordMu);
    return gRecord;
}

}  // namespace nanohost
