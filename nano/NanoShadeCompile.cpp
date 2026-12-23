/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

#define LOG_TAG "GammaOSNano"

#include "NanoShadeCompile.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <utils/Log.h>

#include "NanoFrameFlag.h"
#include "NanoFeatures.gen.h"
#include "NanoPlatform.h"
#include "platform/seams/ShaderCompile.h"

namespace nanoshade {

namespace {

constexpr auto kPeriod = std::chrono::milliseconds(500);

// Never destroyed: the thread is detached and runs until the process exits.
struct State {
    std::mutex lock;
    std::condition_variable wake;
    bool nudged = false;
    bool picked = false;                  // picked(): the driver looks the preset up at its next tick
    bool rootsNew = false;                // picked() brought the roots as they are now
    std::vector<std::string> roots;
    bool started = false;
    std::atomic<bool> running{false};
    std::atomic<unsigned long> ends{0};
    thimsy::shade::ShadeShown shown;
};

State& st() {
    static State* s = new State;
    return *s;
}

void loop(thimsy::shade::ShadeIo* io, thimsy::shade::ShadeConfig cfg) {
    State& s = st();
    thimsy::shade::ShadeDriver driver(*io, std::move(cfg));
    bool claimed = false;
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(s.lock);
            s.wake.wait_for(lk, kPeriod, [&s] { return s.nudged; });
            s.nudged = false;
            if (s.rootsNew) driver.setRoots(s.roots);
            if (s.picked) driver.picked();
            s.rootsNew = s.picked = false;
        }
        if (!claimed) {
            if constexpr (feature::kGlobalShaders) claimed = nanoseam::shadercompile::claim();
            if (!claimed) continue;   // the other Nano drives; try again
            ALOGI("shader compile: this process drives custom shader compiles");
        }
        const bool changed = driver.tick();
        s.ends.store(driver.ends());
        if (!changed) continue;
        {
            std::lock_guard<std::mutex> lk(s.lock);
            s.shown = driver.shown();
        }
        android::FrameFlag::wake();
    }
}

}  // namespace

void start(const std::vector<std::string>& roots) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.lock);
        if (s.started) return;
        s.started = true;
    }
    if (!nanoplat::get().has(nanoplat::Cap::CustomShaders)) return;
    if constexpr (feature::kGlobalShaders) {
    thimsy::shade::ShadeIo* io = nanoseam::shadercompile::io();
    if (io == nullptr) return;
    thimsy::shade::ShadeConfig cfg = nanoseam::shadercompile::config();
    cfg.roots = roots;   // each compile resolves them then (ShadeLauncher::start)
    s.running.store(true);
    std::thread(loop, io, std::move(cfg)).detach();
    }   // feature::kGlobalShaders
}

void picked(const std::vector<std::string>& roots) {
    State& s = st();
    if (!s.running.load()) return;
    {
        std::lock_guard<std::mutex> lk(s.lock);
        s.roots = roots;
        s.rootsNew = true;
        s.picked = true;
        s.nudged = true;
    }
    s.wake.notify_one();
}

bool running() { return st().running.load(); }

thimsy::shade::ShadeShown shown() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.lock);
    return s.shown;
}

unsigned long ends() { return st().ends.load(); }

}  // namespace nanoshade
