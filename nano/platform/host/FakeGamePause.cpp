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
#include <string>

#include "HostControl.h"

namespace nanohost {

namespace {

class FakeGamePause : public nanoplat::GamePause {
 public:
    void pause(const std::string& package, int pid, unsigned reasons) override {
        event("pause", "\"op\":\"pause\",\"package\":" + jsonQuote(package) + ",\"pid\":" +
                               std::to_string(pid) + ",\"reasons\":" + std::to_string(reasons));
    }
    void resume() override { event("pause", "\"op\":\"resume\""); }
    void abandon(bool exitKey) override {
        event("pause", std::string("\"op\":\"abandon\",\"exit_key\":") + (exitKey ? "true" : "false"));
    }
    void stopping() override { event("pause", "\"op\":\"stopping\""); }
    // Keep Running (KEEPRUN): recorded, and answered as the firmware answers (no stage to freeze the
    // app), so the host's keep paths stay Android's (the restart over the live app).
    bool park() override {
        event("pause", "\"op\":\"park\"");
        return false;
    }
    void resumeKept() override { event("pause", "\"op\":\"resume_kept\""); }
    bool letRun(int timeoutMs) override {
        event("pause", "\"op\":\"let_run\",\"timeout_ms\":" + std::to_string(timeoutMs));
        return true;
    }
    // Close asks first, as on both builds (DECISIONS.md OA-80).
    bool closeAsksFirst() const override { return true; }
    void closeGame(const std::string& package, int pid) override {
        event("pause", "\"op\":\"close_game\",\"package\":" + jsonQuote(package) + ",\"pid\":" +
                               std::to_string(pid));
    }
    void recover() override { event("pause", "\"op\":\"recover\""); }
};

}  // namespace

std::unique_ptr<nanoplat::GamePause> createFakeGamePause() {
    return std::unique_ptr<nanoplat::GamePause>(new FakeGamePause);
}

}  // namespace nanohost
