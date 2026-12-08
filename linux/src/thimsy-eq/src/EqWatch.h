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

// The EQ's keys, followed in the config store (FEATURE-GAPS S-15; DECISIONS.md CU-EQ-5).
//
// libthimsy's store reader (thimsy/config.h) with its watcher: one thread per process, asleep in
// inotify, wakes when a key file or the persist file changes. Its observers on the EQ's keys
// (EqProps.h) build a new Snapshot and bump a generation counter. The audio thread reads that
// counter once per period (one atomic load) and takes the new snapshot only when it moved, with a
// try-lock it never waits on. So nothing reads a key or a file on the audio thread, and a period
// costs the same with the EQ off as before the EQ existed, but for the plain copy.
//
// One watch per process, shared by every open EQ PCM (acquire): it starts with the first and stops
// with the last, so no thread outlives the plugin's last stream (alsa-lib may unload the plugin
// after that; the plugin is also linked with -z nodelete).
#pragma once

#include <stdint.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include "EqProps.h"
#include "thimsy/config.h"
#include "thimsy/watch.h"

namespace thimsyeq {

class EqWatch {
 public:
    struct Options {
        // ConfigStore::defaultRoots() on a device (THIMSY_PERSIST_FILE and THIMSY_RUN_DIR override).
        thimsy::ConfigStore::Roots roots;
        // nullptr: inotify (Watcher::createInotify). Tests pass a FakeWatcher.
        std::unique_ptr<thimsy::Watcher> watcher;
    };

    // The process's watch, started by the first caller and kept while any caller holds it.
    static std::shared_ptr<EqWatch> acquire();

    explicit EqWatch(Options opts);
    ~EqWatch();
    EqWatch(const EqWatch&) = delete;
    EqWatch& operator=(const EqWatch&) = delete;

    // The store opened. When it did not (no store on this system, or no permission), the snapshot is
    // empty and stays so: the EQ is off.
    bool storeOpen() const { return store_ != nullptr; }
    // The watcher runs. When it does not, the snapshot is the one taken at the start.
    bool watching() const;

    // Bumped on every change of a key the EQ reads. Any thread; one atomic load.
    uint32_t generation() const { return gen_.load(std::memory_order_acquire); }

    // The newest snapshot and its generation, unless the lock is held this instant (then false and
    // nothing changes: the audio thread tries again at its next period).
    bool tryLatest(std::shared_ptr<const Snapshot>* out, uint32_t* gen) const;
    // The same, waiting for the lock (stream set-up, tests).
    std::shared_ptr<const Snapshot> latest(uint32_t* gen = nullptr) const;

 private:
    void rebuild();

    std::unique_ptr<thimsy::ConfigStore> store_;
    std::vector<int> observers_;
    std::mutex rebuildMu_;   // one rebuild at a time, so an older snapshot never replaces a newer one
    mutable std::mutex mu_;  // guards snap_ and the generation's step
    std::shared_ptr<const Snapshot> snap_;
    std::atomic<uint32_t> gen_{0};
};

}  // namespace thimsyeq
