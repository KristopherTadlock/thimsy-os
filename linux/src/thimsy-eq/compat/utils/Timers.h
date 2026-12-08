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

/*
 * thimsy-eq's <utils/Timers.h>: libutils' nanosecond type, systemTime() and seconds(), which
 * nano/GammaEqDsp.h's once-a-second reload helpers name. The plugin does not call those helpers
 * (it loads the stages when a key changes, src/EqChain.h), but the header must still compile.
 */
#ifndef THIMSYEQ_UTILS_TIMERS_H
#define THIMSYEQ_UTILS_TIMERS_H

#include <stdint.h>
#include <time.h>

typedef int64_t nsecs_t; /* nano-seconds */

enum {
    SYSTEM_TIME_REALTIME = 0,  /* system-wide realtime clock */
    SYSTEM_TIME_MONOTONIC = 1, /* monotonic time since unspecified starting point */
    SYSTEM_TIME_PROCESS = 2,   /* high-resolution per-process clock */
    SYSTEM_TIME_THREAD = 3,    /* high-resolution per-thread clock */
    SYSTEM_TIME_BOOTTIME = 4,  /* same as SYSTEM_TIME_MONOTONIC, but including CPU suspend time */
};

static constexpr inline nsecs_t seconds_to_nanoseconds(nsecs_t secs) { return secs * 1000000000; }
static constexpr inline nsecs_t milliseconds_to_nanoseconds(nsecs_t ms) { return ms * 1000000; }
static constexpr inline nsecs_t s2ns(nsecs_t v) { return v * 1000000000; }
static constexpr inline nsecs_t ms2ns(nsecs_t v) { return v * 1000000; }
static constexpr inline nsecs_t seconds(nsecs_t v) { return s2ns(v); }
static constexpr inline nsecs_t milliseconds(nsecs_t v) { return ms2ns(v); }

/* The time of the given clock in nanoseconds; 0 for an unknown clock. */
static inline nsecs_t systemTime(int clock = SYSTEM_TIME_MONOTONIC) {
    clockid_t id;
    switch (clock) {
    case SYSTEM_TIME_REALTIME: id = CLOCK_REALTIME; break;
    case SYSTEM_TIME_MONOTONIC: id = CLOCK_MONOTONIC; break;
    case SYSTEM_TIME_PROCESS: id = CLOCK_PROCESS_CPUTIME_ID; break;
    case SYSTEM_TIME_THREAD: id = CLOCK_THREAD_CPUTIME_ID; break;
    case SYSTEM_TIME_BOOTTIME: id = CLOCK_BOOTTIME; break;
    default: return 0;
    }
    struct timespec t = {0, 0};
    clock_gettime(id, &t);
    return static_cast<nsecs_t>(t.tv_sec) * 1000000000 + t.tv_nsec;
}

#endif /* THIMSYEQ_UTILS_TIMERS_H */
