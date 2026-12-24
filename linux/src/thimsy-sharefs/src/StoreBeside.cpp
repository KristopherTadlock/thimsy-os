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

#include "StoreBeside.h"

#include <errno.h>

#include "Url.h"

namespace thimsysharefs {

int StoreBeside::store(const std::string& path, const Upload& u) {
    const std::string dir = parentPath(path);
    if (inPlaceIn_.count(dir) != 0) return steps_.put(path, u).error;
    const std::string part = partPath(path);
    bool whole = false;
    if (u.content != 0 && u.content == wholeContent_ && part == wholePart_) {
        uint64_t size = 0;
        const int r = steps_.look(part, &size);
        if (r != 0 && r != -ENOENT) return r;
        whole = r == 0 && size == u.size;   // else it has its name by now, and only the answer was lost
    }
    if (!whole) {
        wholePart_.clear();
        int result = 0;
        if (!putPart(path, part, u, &result)) return result;
        wholePart_ = part;
        wholeContent_ = u.content;
    }
    const Answer moved = steps_.moveOver(part, path);
    if (moved.step == Step::Done) wholePart_.clear();
    if (moved.step != Step::Refused) return moved.error;
    const Answer stored = steps_.put(path, u);
    if (stored.step != Step::Done) return stored.error;
    wholePart_.clear();
    if (steps_.drop(part).step == Step::Refused) inPlaceIn_.insert(dir);
    return 0;
}

bool StoreBeside::putPart(const std::string& path, const std::string& part, const Upload& u, int* result) {
    const bool fits = u.size <= u.oldSize;
    uint64_t before = 0;
    for (bool again = false;; again = true) {
        const Answer a = steps_.put(part, u);
        *result = a.error;
        if (a.step == Step::Done) return true;
        if (a.step == Step::Failed) return false;
        uint64_t size = 0;
        const int there = steps_.look(part, &size);
        if (there != 0 && there != -ENOENT) {
            *result = there;
            return false;
        }
        if (there == 0) {
            // Left from a store that broke, which some servers refuse to store onto, or what this one
            // left: it would hold the room the next save needs.
            const Answer d = steps_.drop(part);
            if (d.step == Step::Failed) {
                *result = d.error;
                return false;
            }
            if (d.step != Step::Done && a.step == Step::Refused) {
                *result = -EBUSY;
                return false;
            }
        } else if (a.step == Step::Refused) {
            *result = steps_.put(path, u).error;
            return false;
        }
        if (a.step == Step::NoRoom || (again && there == 0 && size == before)) {
            *result = fits ? steps_.put(path, u).error : -ENOSPC;
            return false;
        }
        // Once more, but for what could not be stored in place either.
        if (again || there != 0 || (a.step == Step::CutShort && !fits)) return false;
        before = size;
    }
}

}  // namespace thimsysharefs
