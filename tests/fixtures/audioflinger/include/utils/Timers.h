// A clock the test moves.
#pragma once

#include <cstdint>

typedef int64_t nsecs_t;
enum { SYSTEM_TIME_MONOTONIC = 1 };

inline nsecs_t& fakeNow() {
    static nsecs_t now = 0;
    return now;
}

inline nsecs_t systemTime(int /*clock*/) { return fakeNow(); }
