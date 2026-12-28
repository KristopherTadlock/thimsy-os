// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// nano/NanoSyncthingWorker.h: the thread behind the Syncthing screens, with a daemon that is slow or
// does not answer at all.

#include "NanoSyncthingWorker.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using android::nanost::Worker;

namespace {

// A daemon with one setting. `hold` keeps the next read waiting, as one that accepts and stalls.
struct Daemon {
    std::atomic<int> value{0}, reads{0}, changes{0};
    std::atomic<bool> hold{false};
};
using Wanted = std::function<bool()>;

bool within5s(const std::function<bool()>& done) {
    for (int i = 0; i < 1000; i++) {
        if (done()) return true;   // asked once only: take() and deliver() say yes one time
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

Worker<int>::Fetch readsOf(const std::shared_ptr<Daemon>& d) {
    return [d](int& out, const Wanted&) {
        out = d->value;
        d->reads++;
        while (d->hold) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
}
Worker<int>::Change sets(const std::shared_ptr<Daemon>& d, int value) {
    return [d, value](std::string&) {
        d->value = value;
        d->changes++;
        return true;
    };
}

constexpr std::chrono::milliseconds kOften{5}, kNever{std::chrono::hours(1)};

}  // namespace

TEST(NanoSyncthingWorker, ReadsAtOnceAndThenEveryPeriod) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w(readsOf(d), kOften);
    EXPECT_TRUE(within5s([&] { return d->reads >= 3; }));
}

TEST(NanoSyncthingWorker, TellsARefusedChangeOnTheCallersThread) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w(readsOf(d), kNever);
    std::string told;
    std::thread::id where;
    w.post([](std::string& err) { err = "folder path missing"; return false; },
           [&](bool ok, const std::string& err) { told = (ok ? "made" : "refused: ") + err; where = std::this_thread::get_id(); });
    EXPECT_FALSE(w.idle());
    ASSERT_TRUE(within5s([&] { return w.deliver(); }));
    EXPECT_EQ("refused: folder path missing", told);
    EXPECT_EQ(std::this_thread::get_id(), where);
    EXPECT_TRUE(w.idle());
    EXPECT_FALSE(w.deliver());
}

// A toggle must not jump back: what was read before the change is never shown after it.
TEST(NanoSyncthingWorker, WhatWasReadBeforeAChangeIsNotShown) {
    auto d = std::make_shared<Daemon>();
    d->hold = true;
    Worker<int> w(readsOf(d), kNever);
    ASSERT_TRUE(within5s([&] { return d->reads == 1; }));   // has read 0
    w.post(sets(d, 1), nullptr);
    d->hold = false;
    int shown = -1;
    ASSERT_TRUE(within5s([&] { return w.take(shown); }));
    EXPECT_EQ(1, shown);
}

TEST(NanoSyncthingWorker, AReadNotYetShownGoesWithAChange) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w(readsOf(d), kNever);
    ASSERT_TRUE(within5s([&] { return w.fresh(); }));
    d->hold = true;   // the read after the change waits, so only the old one could be shown
    w.post(sets(d, 1), nullptr);
    EXPECT_FALSE(w.fresh());
    d->hold = false;
    int shown = -1;
    ASSERT_TRUE(within5s([&] { return w.take(shown); }));
    EXPECT_EQ(1, shown);
}

// Leaving the screens, or Nano itself, with a daemon that does not answer.
TEST(NanoSyncthingWorker, StoppingDoesNotWaitForTheDaemon) {
    auto d = std::make_shared<Daemon>();
    d->hold = true;
    auto w = std::make_unique<Worker<int>>(readsOf(d), kNever);
    ASSERT_TRUE(within5s([&] { return d->reads == 1; }));
    w->stop();
    EXPECT_FALSE(w->waitEnded(1));
    w.reset();   // returns although the read has not
    d->hold = false;
}

TEST(NanoSyncthingWorker, AChangeAskedForIsMadeAfterStop) {
    auto d = std::make_shared<Daemon>();
    d->hold = true;
    Worker<int> w(readsOf(d), kNever);
    ASSERT_TRUE(within5s([&] { return d->reads == 1; }));
    w.post(sets(d, 1), nullptr);
    w.post(sets(d, 2), nullptr);
    w.stop();
    d->hold = false;
    EXPECT_TRUE(w.waitEnded(5000));
    EXPECT_EQ(2, d->changes.load());
    EXPECT_EQ(2, d->value.load());
}

// A read of many folders gives way: the change does not wait for the rest of them.
TEST(NanoSyncthingWorker, AReadStopsForAChange) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w([d](int&, const Wanted& wanted) {
        d->reads++;
        while (wanted()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }, kNever);
    ASSERT_TRUE(within5s([&] { return d->reads == 1; }));
    w.post(sets(d, 1), nullptr);
    EXPECT_TRUE(within5s([&] { return d->changes == 1; }));
}

// The media libraries' writer before a sleep or a game: what was asked for is on the drive, and the writer
// goes on for the next change.
TEST(NanoSyncthingWorker, WaitMadeWaitsForEveryChangeAndTheThreadGoesOn) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w(readsOf(d), kNever);
    EXPECT_TRUE(w.waitMade(5000));   // nothing asked for
    auto slow = [d](std::string&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        d->changes++;
        return true;
    };
    w.post(slow, nullptr);
    w.post(slow, nullptr);
    EXPECT_TRUE(w.waitMade(5000));
    EXPECT_EQ(2, d->changes.load());
    EXPECT_FALSE(w.idle());          // the outcomes are still to be told
    w.post(slow, nullptr);
    EXPECT_TRUE(w.waitMade(5000));
    EXPECT_EQ(3, d->changes.load());
}

TEST(NanoSyncthingWorker, WaitMadeGivesUpOnAChangeThatHangs) {
    auto d = std::make_shared<Daemon>();
    Worker<int> w(readsOf(d), kNever);
    d->hold = true;
    w.post([d](std::string&) {
        while (d->hold) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return true;
    }, nullptr);
    EXPECT_FALSE(w.waitMade(20));
    d->hold = false;
    EXPECT_TRUE(w.waitMade(5000));
}
