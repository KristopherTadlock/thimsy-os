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

// Linux's SetupInstall (platform/seams/SetupInstall.h; parity-01): the wizard's installing step
// waits for root's deferred boot work (rcD's deferred-done breadcrumb, BootMarks.h) and shows
// D60firstboot's step lines. The class takes the breadcrumb folder so tests point it at a temp
// dir; the seam's free functions use one with the image's folder.
#pragma once

#include <atomic>
#include <string>

namespace nanolinux {

class SetupInstall {
 public:
    explicit SetupInstall(std::string bootDir = "/run/thimsy/boot")
        : bootDir_(std::move(bootDir)) {}

    // The deferred boot work has ended (deferred-done is there). A missing folder is not
    // ready: S00base makes it at every boot, so its absence means rcD has not run yet, and
    // the wizard's shared 120 s cap bounds the wait either way.
    bool ready() const;
    // Nothing to start: D60firstboot did the work as root, wizard or no wizard.
    void start() { started_.store(true); }
    bool done() const { return started_.load(); }
    // D60firstboot's user-facing step lines, beside the breadcrumbs.
    std::string logPath() const { return bootDir_ + "/setup.log"; }

 private:
    std::string bootDir_;
    std::atomic<bool> started_{false};
};

}  // namespace nanolinux
