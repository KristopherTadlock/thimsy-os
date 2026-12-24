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
    if (onlyInPlace(dir)) return steps_.put(path, u).error;
    const std::string part = partPath(path);
    bool whole = false;
    const auto known = whole_.find(part);
    if (known != whole_.end()) {
        const bool same = u.content != 0 && u.content == known->second;
        uint64_t size = 0;
        const int r = steps_.look(same ? part : path, &size);
        if (r != 0 && r != -ENOENT) return r;
        if (same) {
            whole = r == 0 && size == u.size;   // else it has its name by now, and only the answer was lost
        } else if (r == -ENOENT) {
            // Newer content, and the part is all there is: the old file went for a rename that broke.
            const Answer earlier = steps_.moveOver(part, path);
            if (earlier.step == Step::Failed) return earlier.error;
        }
    }
    if (!whole) {
        whole_.erase(part);
        int result = 0;
        if (!putPart(path, part, u, &result)) return result;
        whole_[part] = u.content;
    }
    const Answer moved = steps_.moveOver(part, path);
    if (moved.step == Step::Done) {
        whole_.erase(part);
        left_.erase(dir);
    }
    if (moved.step != Step::Refused) return moved.error;
    Answer stored = steps_.put(path, u);
    if (stored.step == Step::NoRoom && steps_.drop(part).step == Step::Done) {
        // The old file is cut by now, and there was room for the part beside it: with that away the
        // content fits.
        whole_.erase(part);
        stored = steps_.put(path, u);
    }
    if (stored.step != Step::Done) return stored.error;
    whole_.erase(part);
    const Step dropped = steps_.drop(part).step;
    if (dropped == Step::Done) {
        left_.erase(dir);
    } else if (dropped == Step::Refused && isThere(part)) {
        Left& l = left_[dir];
        l.part = part;
        ++l.times;
    }
    return 0;
}

bool StoreBeside::putPart(const std::string& path, const std::string& part, const Upload& u, int* result) {
    for (bool again = false;; again = true) {
        const Answer a = steps_.put(part, u);
        *result = a.error;
        if (a.step == Step::Done) return true;
        if (a.step == Step::Failed) return false;
        if (a.step != Step::Refused) {
            steps_.drop(part);   // it would hold the room the next save needs
            return false;
        }
        uint64_t size = 0;
        const int there = steps_.look(part, &size);
        if (there == -ENOENT) break;
        if (there != 0) {
            *result = there;
            return false;
        }
        // Left from a store that broke, which some servers refuse to store onto, or what this one left.
        const Answer d = steps_.drop(part);
        if (d.step != Step::Done) {
            *result = d.step == Step::Failed ? d.error : -EBUSY;
            return false;
        }
        if (again) return false;
    }
    // Refused, and nothing is there: the name, or the content (a server that is full and takes away what
    // it could not finish)? An empty file under that name tells.
    Upload nothing = u;
    nothing.size = 0;
    nothing.content = 0;
    const Answer name = steps_.put(part, nothing);
    if (name.step == Step::Refused) {
        *result = steps_.put(path, u).error;
    } else if (name.step == Step::Done) {
        steps_.drop(part);
    } else {
        *result = name.error;
    }
    return false;
}

bool StoreBeside::onlyInPlace(const std::string& dir) {
    const auto l = left_.find(dir);
    if (l == left_.end() || l->second.times < kTimesLeft) return false;
    if (steps_.drop(l->second.part).step == Step::Refused && isThere(l->second.part)) return true;
    left_.erase(l);
    return false;
}

bool StoreBeside::isThere(const std::string& path) {
    uint64_t size = 0;
    return steps_.look(path, &size) == 0;
}

}  // namespace thimsysharefs
