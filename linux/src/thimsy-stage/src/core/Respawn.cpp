// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Respawn.h"

#include <utility>

namespace thimsy {
namespace stage {

Respawner::Respawner(RespawnConfig config) : config_(std::move(config)) {
    if (config_.delays.empty()) config_.delays.push_back(1000);
    if (config_.maxCrashes < 1) config_.maxCrashes = 1;
}

void Respawner::starting(Ms /*now*/) {
    starting_ = true;
    restartAt_ = kNever;
}

void Respawner::started(Ms now, int pid) {
    starting_ = false;
    if (pid > 0) {
        pid_ = pid;
        return;
    }
    pid_ = 0;
    if (!stopped_ && !parked_) crashed(now, -1);
}

int Respawner::crashesInWindow(Ms now) const {
    int n = 0;
    for (Ms t : crashes_) {
        if (now - t < config_.windowMs) n++;
    }
    return n;
}

bool Respawner::crashed(Ms now, Ms delayOverride) {
    while (!crashes_.empty() && now - crashes_.front() >= config_.windowMs) crashes_.pop_front();
    crashes_.push_back(now);
    const int n = static_cast<int>(crashes_.size());
    if (n >= config_.maxCrashes) {
        gaveUp_ = true;
        restartAt_ = kNever;
        return false;
    }
    Ms delay = delayOverride;
    if (delay < 0) {
        size_t i = static_cast<size_t>(n - 1);
        if (i >= config_.delays.size()) i = config_.delays.size() - 1;
        delay = config_.delays[i];
    }
    restartAt_ = now + delay;
    return true;
}

bool Respawner::exited(Ms now, bool deliberate) {
    pid_ = 0;
    starting_ = false;
    if (parked_) {   // stopped for a park: no crash, started again at the unpark
        restartAt_ = kNever;
        return false;
    }
    if (stopped_ || gaveUp_) {
        restartAt_ = kNever;
        return false;
    }
    return crashed(now, deliberate ? 0 : -1);
}

void Respawner::startNow(Ms now) {
    if (pid_ > 0 || starting_ || parked_ || stopped_) return;
    if (gaveUp_) crashes_.clear();
    gaveUp_ = false;
    restartAt_ = now;
}

void Respawner::stop() {
    stopped_ = true;
    restartAt_ = kNever;
}

bool Respawner::due(Ms now) const {
    return !held_ && !parked_ && !stopped_ && !gaveUp_ && !starting_ && pid_ == 0 && restartAt_ != kNever &&
           now >= restartAt_;
}

}  // namespace stage
}  // namespace thimsy
