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

// Reads folders for the folder browser and the File Explorer away from the render thread. A folder on a
// network share whose server is gone can take minutes to answer, or never do it, so:
//  - each folder is read on a thread of its own: one that hangs holds up no other folder;
//  - only the folder asked for last is handed over: a late answer never replaces what is on screen;
//  - nothing is joined: the threads keep what they need themselves, so the menu can go while one hangs.
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace android {

struct FolderEntry {
    std::string name;
    bool isDir = false;
    long long size = 0;
};

struct FolderListing {
    std::string path;
    std::vector<FolderEntry> entries;
    bool ok = false;   // the folder could be opened
};

class FolderLister {
  public:
    // Both run on the reading thread and must not use the menu: it may be gone by then.
    using Read = std::function<void(const std::string& path, FolderListing* out)>;
    using Wake = std::function<void()>;

    // Asks for path; never waits. A read of it that is still on its way is used, not started again.
    void request(const std::string& path, const Read& read, const Wake& wake) {
        std::shared_ptr<State> s = mState;
        {
            std::lock_guard<std::mutex> lk(s->mu);
            s->wanted = path;
            s->waiting = true;
            s->ready = false;
            if (!s->running.insert(path).second) return;
        }
        std::thread([s, path, read, wake] {
            FolderListing r;
            r.path = path;
            read(path, &r);
            {
                std::lock_guard<std::mutex> lk(s->mu);
                s->running.erase(path);
                if (!s->waiting || s->wanted != path) return;   // another folder was asked for since
                s->done = std::move(r);
                s->waiting = false;
                s->ready = true;
            }
            wake();
        }).detach();
    }

    // The listing of the folder asked for last, once it is there.
    bool take(FolderListing* out) {
        std::lock_guard<std::mutex> lk(mState->mu);
        if (!mState->ready) return false;
        *out = std::move(mState->done);
        mState->ready = false;
        return true;
    }

    // Whether the folder asked for last has not been taken yet.
    bool pending() const {
        std::lock_guard<std::mutex> lk(mState->mu);
        return mState->waiting || mState->ready;
    }

  private:
    struct State {
        std::mutex mu;
        std::string wanted;
        std::set<std::string> running;   // being read now
        bool waiting = false, ready = false;
        FolderListing done;
    };
    std::shared_ptr<State> mState = std::make_shared<State>();
};

}  // namespace android
