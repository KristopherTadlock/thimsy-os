// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The thread behind the Syncthing screens. It reads the daemon's state every PERIOD while they are open
// and makes the player's changes, one after the other, so the menu never waits for the daemon: not for
// a change, and not when the screens or Nano close. It works on state it shares, never on the menu.
// Header only and plain C++ (the state is a template argument), for the unit tests.
#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace android {
namespace nanost {

template <typename Data>
class Worker {
public:
    // Reads the state, on the worker's thread. It ends early, with whatever it has, once wanted() is
    // false: a change waits, or the screens closed. It may use nothing that can go before the thread.
    using Fetch = std::function<void(Data& out, const std::function<bool()>& wanted)>;
    using Change = std::function<bool(std::string& err)>;                  // on the worker's thread
    using Then = std::function<void(bool ok, const std::string& err)>;     // on deliver()'s caller's

    // BEGIN (may be null) runs first on the thread.
    Worker(Fetch fetch, std::chrono::milliseconds period, std::function<void()> begin = nullptr)
        : mState(std::make_shared<State>()) {
        std::shared_ptr<State> s = mState;
        s->fetch = std::move(fetch);
        s->period = period;
        std::thread([s, begin] {
            if (begin) begin();
            run(*s);
        }).detach();
    }
    ~Worker() { stop(); }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    // Queues a change. What was read before it is not shown any more: the menu shows the change at once,
    // and the old value coming back for a moment would invite a second press.
    void post(Change change, Then then) {
        std::lock_guard<std::mutex> lk(mState->mu);
        mState->changes.push_back(Item{std::move(change), std::move(then), false, std::string()});
        mState->fresh = false;
        mState->wake.notify_all();
    }

    void refreshNow() {
        std::lock_guard<std::mutex> lk(mState->mu);
        mState->refresh = true;
        mState->wake.notify_all();
    }

    // The state, when it was read since the last take().
    bool fresh() const {
        std::lock_guard<std::mutex> lk(mState->mu);
        return mState->fresh;
    }
    bool take(Data& out) {
        std::lock_guard<std::mutex> lk(mState->mu);
        if (!mState->fresh) return false;
        out = std::move(mState->data);
        mState->data = Data();
        mState->fresh = false;
        return true;
    }

    // Tells the outcome of the first finished change. False when there is none.
    bool deliver() {
        Item it;
        {
            std::lock_guard<std::mutex> lk(mState->mu);
            if (mState->finished.empty()) return false;
            it = std::move(mState->finished.front());
            mState->finished.pop_front();
        }
        if (it.then) it.then(it.ok, it.err);
        return true;
    }

    // No change waits, runs or has an outcome to tell.
    bool idle() const {
        std::lock_guard<std::mutex> lk(mState->mu);
        return mState->changes.empty() && !mState->changing && mState->finished.empty();
    }

    // Whether every change asked for is made, waiting up to `ms`. The outcomes are still to be told, and
    // the thread goes on.
    bool waitMade(int ms) const {
        std::unique_lock<std::mutex> lk(mState->mu);
        return mState->over.wait_for(lk, std::chrono::milliseconds(ms),
                                     [this] { return mState->changes.empty() && !mState->changing; });
    }

    // Ends the thread once the changes asked for are made. Never waits.
    void stop() {
        std::lock_guard<std::mutex> lk(mState->mu);
        mState->stop = true;
        mState->wake.notify_all();
    }
    // Whether the thread has ended, waiting up to `ms`, after stop().
    bool waitEnded(int ms) const {
        std::unique_lock<std::mutex> lk(mState->mu);
        return mState->over.wait_for(lk, std::chrono::milliseconds(ms), [this] { return mState->ended; });
    }

private:
    struct Item {
        Change change;
        Then then;
        bool ok = false;
        std::string err;
    };
    struct State {
        std::mutex mu;
        std::condition_variable wake, over;
        Fetch fetch;
        std::chrono::milliseconds period{0};
        std::deque<Item> changes, finished;
        Data data{};
        bool fresh = false, refresh = true, changing = false, stop = false, ended = false;
    };

    static void run(State& s) {
        std::unique_lock<std::mutex> lk(s.mu);
        for (;;) {
            if (!s.changes.empty()) {
                Item it = std::move(s.changes.front());
                s.changes.pop_front();
                s.changing = true;
                lk.unlock();
                it.ok = it.change(it.err);
                lk.lock();
                s.changing = false;
                s.finished.push_back(std::move(it));
                s.over.notify_all();
                s.refresh = true;   // the outcome, as the daemon has it
                continue;
            }
            if (s.stop) break;
            s.wake.wait_for(lk, s.period, [&s] { return s.stop || s.refresh || !s.changes.empty(); });
            if (s.stop || !s.changes.empty()) continue;
            s.refresh = false;
            lk.unlock();
            Data read{};
            s.fetch(read, [&s] {
                std::lock_guard<std::mutex> look(s.mu);
                return !s.stop && s.changes.empty();
            });
            lk.lock();
            if (s.stop || !s.changes.empty()) continue;   // read before a change: it is made first
            s.data = std::move(read);
            s.fresh = true;
        }
        s.ended = true;
        s.over.notify_all();
    }

    std::shared_ptr<State> mState;
};

}  // namespace nanost
}  // namespace android
