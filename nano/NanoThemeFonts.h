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

// The font files an ES-DE theme writes with, read whole by the threads that build the theme, for the thread that
// draws: it finds them in memory and never reads the card for one, a card that fails included. Two threads can
// build for the same theme at once; each file is read by one of them, and both wait until it is there.
//
// Any thread. No FreeType (host-tested).
#pragma once

#include <stdint.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoFontReader.h"

namespace android {
namespace nanofont {

class ThemeFonts {
 public:
    using Bytes = std::shared_ptr<const std::vector<uint8_t>>;
    static constexpr uint32_t kLargest = 32 * 1024 * 1024;

    // Reads those that are not here; one that could not be read is tried again. Returns once all of them have been
    // read, or forget() or stop() has been called. `reader`: this thread's own.
    void read(FontReader& reader, const std::set<std::string>& paths) {
        std::unique_lock<std::mutex> lk(mMu);
        const uint64_t round = mRound;
        for (const std::string& path : paths) {
            if (mStop || mRound != round) return;
            One& one = mFonts[path];
            if (one.is == Is::Reading || one.is == Is::Here || one.is == Is::Taken) continue;
            one.is = Is::Reading;
            lk.unlock();
            auto bytes = std::make_shared<std::vector<uint8_t>>();
            const bool ok = readAll(reader, path, kLargest, bytes.get());
            lk.lock();
            if (mRound != round) return;   // for the last theme
            One& now = mFonts[path];
            now.is = ok ? Is::Here : Is::Failed;
            if (ok) now.bytes = std::move(bytes);
            mCv.notify_all();
        }
        mCv.wait(lk, [&] {
            if (mStop || mRound != round) return true;
            for (const std::string& path : paths)
                if (mFonts[path].is == Is::Reading) return false;
            return true;
        });
    }

    // false: no theme said it writes with this file, or it is being read, or was taken. true: *bytes is the file;
    // nullptr when it could not be read, and reading it here would only wait for the card again.
    bool take(const std::string& path, Bytes* bytes) {
        std::lock_guard<std::mutex> lk(mMu);
        const auto it = mFonts.find(path);
        if (it == mFonts.end() || (it->second.is != Is::Here && it->second.is != Is::Failed)) return false;
        *bytes = nullptr;
        if (it->second.is == Is::Here) {
            bytes->swap(it->second.bytes);
            it->second.is = Is::Taken;
        }
        return true;
    }

    // Another theme comes: its files may be others under the same names.
    void forget() {
        std::lock_guard<std::mutex> lk(mMu);
        mFonts.clear();
        mRound++;
        mCv.notify_all();
    }
    // read() returns after the file it is at.
    void stop() {
        std::lock_guard<std::mutex> lk(mMu);
        mStop = true;
        mCv.notify_all();
    }

 private:
    enum class Is : uint8_t { Not, Reading, Here, Taken, Failed };
    struct One {
        Is is = Is::Not;
        Bytes bytes;
    };
    std::mutex mMu;
    std::condition_variable mCv;
    std::map<std::string, One> mFonts;
    uint64_t mRound = 0;
    bool mStop = false;
};

}  // namespace nanofont
}  // namespace android
