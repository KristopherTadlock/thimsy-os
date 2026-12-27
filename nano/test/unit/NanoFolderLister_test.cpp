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

// nano/NanoFolderLister.h: a folder on a share whose server is gone holds up neither the other folders
// nor the end of the menu.

#include "NanoFolderLister.h"

#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include <gtest/gtest.h>

using android::FolderEntry;
using android::FolderLister;
using android::FolderListing;

namespace {

// The storage: a folder in `stuck` does not answer until it is taken out of it.
struct Disk {
    std::mutex mu;
    std::condition_variable cv;
    std::set<std::string> stuck;
    std::map<std::string, int> started, finished;

    void answer(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        stuck.erase(path);
        cv.notify_all();
    }
    bool waitFinished(const std::string& path, int times) {
        std::unique_lock<std::mutex> lk(mu);
        return cv.wait_for(lk, std::chrono::seconds(10), [&] { return finished[path] >= times; });
    }
    int startedCount(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        return started[path];
    }
    int finishedCount(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        return finished[path];
    }
};

// The menu: asks, and takes the answer once the lister wakes it.
struct Menu {
    std::shared_ptr<Disk> disk = std::make_shared<Disk>();
    std::unique_ptr<FolderLister> lister = std::make_unique<FolderLister>();

    void ask(const std::string& path) {
        std::shared_ptr<Disk> d = disk;
        lister->request(
            path,
            [d](const std::string& p, FolderListing* out) {
                std::unique_lock<std::mutex> lk(d->mu);
                d->started[p]++;
                d->cv.notify_all();
                d->cv.wait(lk, [&] { return d->stuck.count(p) == 0; });
                FolderEntry e;
                e.name = "in " + p;
                e.isDir = true;
                out->entries.push_back(e);
                out->ok = true;
                d->finished[p]++;
                d->cv.notify_all();
            },
            [d] {
                std::lock_guard<std::mutex> lk(d->mu);
                d->cv.notify_all();
            });
    }
    // The path of the next listing, "" when none comes in time.
    std::string next(int ms) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        for (;;) {
            FolderListing r;
            if (lister->take(&r)) {
                EXPECT_TRUE(r.ok);
                EXPECT_EQ(1u, r.entries.size());
                return r.path;
            }
            std::unique_lock<std::mutex> lk(disk->mu);
            if (std::chrono::steady_clock::now() >= end) return std::string();
            disk->cv.wait_for(lk, std::chrono::milliseconds(5));
        }
    }
};

}  // namespace

TEST(NanoFolderLister, AFolderThatDoesNotAnswerHoldsUpNoOther) {
    Menu m;
    m.disk->stuck.insert("/mnt/shares/nas");
    m.ask("/mnt/shares/nas");
    EXPECT_TRUE(m.lister->pending());
    m.ask("/storage/emulated/0");
    EXPECT_EQ("/storage/emulated/0", m.next(10000));
    EXPECT_FALSE(m.lister->pending());
    // Its late answer is for a folder no longer on screen.
    m.disk->answer("/mnt/shares/nas");
    ASSERT_TRUE(m.disk->waitFinished("/mnt/shares/nas", 1));
    EXPECT_EQ("", m.next(50));
}

TEST(NanoFolderLister, GoingBackToASlowFolderUsesTheReadOnItsWay) {
    Menu m;
    m.disk->stuck.insert("/mnt/shares/nas");
    m.ask("/mnt/shares/nas");
    m.ask("/storage/emulated/0");
    EXPECT_EQ("/storage/emulated/0", m.next(10000));
    m.ask("/mnt/shares/nas");
    EXPECT_TRUE(m.lister->pending());
    m.disk->answer("/mnt/shares/nas");
    EXPECT_EQ("/mnt/shares/nas", m.next(10000));
    EXPECT_EQ(1, m.disk->startedCount("/mnt/shares/nas"));
}

TEST(NanoFolderLister, AFolderAskedForAgainIsReadAgain) {
    Menu m;
    m.ask("/storage/emulated/0/ROMs");
    EXPECT_EQ("/storage/emulated/0/ROMs", m.next(10000));
    m.ask("/storage/emulated/0/ROMs");
    EXPECT_EQ("/storage/emulated/0/ROMs", m.next(10000));
    EXPECT_EQ(2, m.disk->startedCount("/storage/emulated/0/ROMs"));
}

TEST(NanoFolderLister, TheMenuEndsWhileAFolderDoesNotAnswer) {
    Menu m;
    m.disk->stuck.insert("/mnt/shares/nas");
    m.ask("/mnt/shares/nas");
    m.lister.reset();   // returns at once: the read is still stuck
    EXPECT_EQ(0, m.disk->finishedCount("/mnt/shares/nas"));
    m.disk->answer("/mnt/shares/nas");   // and its end touches nothing of the menu
    EXPECT_TRUE(m.disk->waitFinished("/mnt/shares/nas", 1));
}
