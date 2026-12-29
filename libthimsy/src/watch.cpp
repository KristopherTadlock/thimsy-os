// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Watcher::createInotify over rust/crates/thimsy-base/src/watch.rs, and the fake that C++'s tests push events into.
#include "thimsy/watch.h"

#include <chrono>

#include "ffi.h"

namespace thimsy {
namespace {

void takeEvent(void* context, ThimsyText dir, ThimsyText name, uint32_t what) {
    static_cast<std::vector<Watcher::Event>*>(context)->push_back(
        Watcher::Event{std::string(ffi::view(dir)), std::string(ffi::view(name)), what});
}

class InotifyWatcher : public Watcher {
 public:
    explicit InotifyWatcher(ThimsyInotify* w) : w_(w) {}
    ~InotifyWatcher() override { thimsy_inotify_free(w_); }
    bool addDir(const std::string& dir) override { return thimsy_inotify_add_dir(w_, ffi::text(dir)); }
    bool wait(std::vector<Event>* out, int timeoutMs) override { return thimsy_inotify_wait(w_, timeoutMs, takeEvent, out); }
    void wake() override { thimsy_inotify_wake(w_); }

 private:
    ThimsyInotify* w_;
};

}  // namespace

std::unique_ptr<Watcher> Watcher::createInotify() {
    ThimsyInotify* w = thimsy_inotify_new();
    return w ? std::unique_ptr<Watcher>(new InotifyWatcher(w)) : nullptr;
}

bool FakeWatcher::addDir(const std::string& dir) {
    std::lock_guard<std::mutex> lock(mu_);
    dirs_.push_back(dir);
    return true;
}

bool FakeWatcher::wait(std::vector<Event>* out, int timeoutMs) {
    std::unique_lock<std::mutex> lock(mu_);
    auto ready = [this] { return !queue_.empty() || woken_; };
    if (timeoutMs < 0) {
        cv_.wait(lock, ready);
    } else {
        cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), ready);
    }
    woken_ = false;
    while (!queue_.empty()) {
        out->push_back(std::move(queue_.front()));
        queue_.pop_front();
    }
    return true;
}

void FakeWatcher::wake() {
    std::lock_guard<std::mutex> lock(mu_);
    woken_ = true;
    cv_.notify_all();
}

void FakeWatcher::push(Event e) {
    std::lock_guard<std::mutex> lock(mu_);
    queue_.push_back(std::move(e));
    cv_.notify_all();
}

std::vector<std::string> FakeWatcher::dirs() const {
    std::lock_guard<std::mutex> lock(mu_);
    return dirs_;
}

}  // namespace thimsy
