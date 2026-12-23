// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// When padd looks for input nodes again, apart from the wake a new node's creation gives it.
//
// That wake alone misses a pad unplugged and plugged in again under the same number while padd was not
// running (a dock's pads after sleep): both changes are waiting when it runs, the scan the new node asks
// for skips that number because the old node still holds it, and only then is the old node found gone.
// So a node that went makes a scan due once the events in hand are done. A node that failed a read
// while its device stayed is tried again after kRetryNs instead, so one that keeps failing cannot spin
// the loop.
#pragma once

#include <cstdint>
#include <iterator>
#include <map>
#include <string>

namespace padd {

class ScanPlan {
 public:
    static constexpr int64_t kRetryNs = 1000 * 1000000LL;

    // A node padd held went: another device may have its number already.
    void gone() { due_ = true; }
    // A node padd held failed a read, its device still there.
    void failed(const std::string& event, int64_t nowNs) { waiting_[event] = nowNs + kRetryNs; }
    // Whether scans leave this node alone for now.
    bool waits(const std::string& event) const { return waiting_.count(event) > 0; }

    bool due() const { return due_; }
    // A scan starts: it sees every node that went before it.
    void scanning() { due_ = false; }

    // The nodes whose wait is over may be taken again.
    void expire(int64_t nowNs) {
        for (auto it = waiting_.begin(); it != waiting_.end();) {
            it = it->second <= nowNs ? waiting_.erase(it) : std::next(it);
        }
    }
    // When the next wait is over; -1 none.
    int64_t nextNs() const {
        int64_t next = -1;
        for (const auto& w : waiting_) {
            if (next < 0 || w.second < next) next = w.second;
        }
        return next;
    }

 private:
    bool due_ = false;
    std::map<std::string, int64_t> waiting_;  // eventN -> when it may be taken again
};

}  // namespace padd
