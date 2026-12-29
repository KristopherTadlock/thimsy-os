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

// The one thread that reads the fonts from the card, for the thread that draws: that one asks, goes on drawing,
// and takes what has come at the top of a frame. A card that answers slowly, or never, holds up this thread
// alone. Nothing here ends it by force: a read that hangs in the kernel cannot be ended, so its state is its
// own, and the menu goes on, changes its language or ends without waiting for it.
//
// Knows nothing of FreeType: what opens a font is given to it (NanoFontStream.h's fontOpener).
#pragma once

#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "NanoFontQueue.h"
#include "NanoFontReader.h"
#include "NanoFontStore.h"

namespace android {
namespace nanofont {

class FontWorker {
 public:
    struct Setup {
        std::shared_ptr<FontReader> reader;       // used on this thread alone
        std::shared_ptr<const FontIndex> index;   // may be null
        std::string pack;                         // nano-fonts.pack
        OpenFontFn open;                          // Ask::open
        std::function<void()> wake;               // something has come; never called once ~FontWorker has begun
        std::function<int64_t()> nowMs;
    };
    struct Result {
        std::vector<Ask> asks;   // several only of Kind::Bytes: one block has them all
        FontQueue::Outcome how = FontQueue::Outcome::Failed;
        std::shared_ptr<const FontBlock> block;   // Kind::Part and Kind::Bytes
        std::shared_ptr<OpenedFont> font;         // Kind::Open
    };

    explicit FontWorker(Setup setup);
    ~FontWorker();   // does not wait for a read
    FontWorker(const FontWorker&) = delete;
    FontWorker& operator=(const FontWorker&) = delete;

    // The number of a font file in what is asked for.
    int file(const std::string& path);

    // Any thread. The first one starts the thread.
    FontQueue::Answer ask(const Ask& ask, Want want);

    // Whether take() has something: one load without a lock, for every frame.
    bool arrived() const;
    // What has come, in the order it did.
    std::vector<Result> take();

    // FontQueue's.
    int64_t nextTry() const;
    void refuseAhead(bool refuse);
    // Nothing is wanted, being read or waiting to be taken.
    bool idle() const;

 private:
    struct State;
    std::shared_ptr<State> mState;
};

}  // namespace nanofont
}  // namespace android
