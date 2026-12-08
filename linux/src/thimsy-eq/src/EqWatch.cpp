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

// The EQ's keys followed in the config store (EqWatch.h).

#include "EqWatch.h"

#include <string>
#include <string_view>
#include <utility>

namespace thimsyeq {

std::shared_ptr<EqWatch> EqWatch::acquire() {
    static std::mutex mu;
    static std::weak_ptr<EqWatch> current;
    std::lock_guard<std::mutex> lock(mu);
    std::shared_ptr<EqWatch> w = current.lock();
    if (!w) {
        Options o;
        o.roots = thimsy::ConfigStore::defaultRoots();
        w = std::make_shared<EqWatch>(std::move(o));
        current = w;
    }
    return w;
}

EqWatch::EqWatch(Options opts) {
    std::string err;
    store_ = thimsy::ConfigStore::open(opts.roots, &err);
    if (store_) {
        for (size_t i = 0; i < kEqKeyCount; i++) {
            observers_.push_back(
                store_->addObserver(kEqKeys[i], [this](std::string_view, std::string_view) { rebuild(); }));
        }
    }
    rebuild();   // the first snapshot (empty without a store)
    if (store_) {
        std::unique_ptr<thimsy::Watcher> w = opts.watcher ? std::move(opts.watcher) : thimsy::Watcher::createInotify();
        // Without a watcher the EQ keeps this first snapshot: a change applies from the next stream.
        if (w) store_->startWatching(std::move(w));
    }
}

EqWatch::~EqWatch() {
    if (!store_) return;
    store_->stopWatching();   // joins the watcher thread: no observer runs after this
    for (int id : observers_) store_->removeObserver(id);
}

bool EqWatch::watching() const { return store_ != nullptr && store_->watching(); }

void EqWatch::rebuild() {
    std::lock_guard<std::mutex> one(rebuildMu_);
    std::shared_ptr<Snapshot> s = std::make_shared<Snapshot>();
    if (store_) {
        for (size_t i = 0; i < kEqKeyCount; i++) {
            // While watching, get() reads the store's cache: no file is read here either.
            std::string v = store_->get(kEqKeys[i]);
            if (!v.empty()) s->values.emplace(kEqKeys[i], std::move(v));
        }
    }
    s->routeCard = parseCardIndex(s->find(kKeyAudioCard));
    std::lock_guard<std::mutex> lock(mu_);
    snap_ = std::move(s);
    gen_.fetch_add(1, std::memory_order_acq_rel);
}

bool EqWatch::tryLatest(std::shared_ptr<const Snapshot>* out, uint32_t* gen) const {
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (!lock.owns_lock()) return false;
    *out = snap_;
    if (gen != nullptr) *gen = gen_.load(std::memory_order_relaxed);
    return true;
}

std::shared_ptr<const Snapshot> EqWatch::latest(uint32_t* gen) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (gen != nullptr) *gen = gen_.load(std::memory_order_relaxed);
    return snap_;
}

}  // namespace thimsyeq
