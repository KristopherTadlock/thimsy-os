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

// How new content takes a file's place on a server without the old content being lost on the way,
// for both protocols: which step comes next, and when the old file may be written over after all.
// The requests are the backends' own (StoreSteps), so the host tests drive this with a fake server.
//
// The content goes to partPath() beside the old file and takes its name when it is whole. The old
// file is stored over only where nothing else can work:
//   - the server takes no other name: it refuses the part, even an empty one, and none is there. One
//     that is there and cannot be removed is in use (Windows servers, while the connection that broke
//     is still open to them): busy, tried again.
//   - it renames nothing. The whole content stays beside until the store in place has worked, unless
//     the part takes the room that store needs.
// Never for want of room: a server with snapshots gets none back from the file it empties.
//
// A part that is whole is used again when the same content is sent again: by then it can be the only
// whole copy on the server. For the same reason it gets its name before newer content is stored, when
// the old file is gone.
#pragma once

#include <stdint.h>

#include <map>
#include <string>

#include "Backend.h"

namespace thimsysharefs {

enum class Step {
    Done,
    Failed,     // no answer, or not now: what the server has is not known, or it is tried again later
    Refused,    // for good, without a change
    CutShort,   // a store the server ended itself: a part of it can be there
    NoRoom,
};

struct Answer {
    Step step;
    int error;   // 0 for Done, else a negative errno
};

class StoreSteps {
 public:
    virtual ~StoreSteps() = default;
    // Stores the content under a name, over what is there.
    virtual Answer put(const std::string& path, const Upload& u) = 0;
    // Renames a file, over one that is there. Refused when the server answered but did not do it.
    virtual Answer moveOver(const std::string& from, const std::string& to) = 0;
    virtual Answer drop(const std::string& path) = 0;
    // 0 with *size when a file is there, -ENOENT when none is, else why that is not known.
    virtual int look(const std::string& path, uint64_t* size) = 0;
};

class StoreBeside {
 public:
    explicit StoreBeside(StoreSteps& steps) : steps_(steps) {}

    // 0 or a negative errno.
    int store(const std::string& path, const Upload& u);

 private:
    // Parts that could neither be renamed nor deleted, one store after the other: a virus scanner that
    // has a new file open does that once or twice, a server that allows neither does it every time.
    struct Left {
        std::string part;   // the last of them
        int times = 0;
    };
    static constexpr int kTimesLeft = 2;

    // Stores the part. True: it is there whole. False: nothing is left to do, *result says how it ended.
    bool putPart(const std::string& path, const std::string& part, const Upload& u, int* result);
    // Whether a part would stay beside every file of the folder. Asked of the server each time, by the
    // part that was left there: once it can be deleted, the safe way is taken again.
    bool onlyInPlace(const std::string& dir);
    bool isThere(const std::string& path);

    StoreSteps& steps_;
    std::map<std::string, uint64_t> whole_;   // parts stored whole and not renamed yet, and their content
    std::map<std::string, Left> left_;        // by folder
};

}  // namespace thimsysharefs
