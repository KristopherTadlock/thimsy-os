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

// nanoThreadNormalPriority, on its own so platform files reach it without NanoMenu.h (which includes
// it for the rest of Nano).
#pragma once

#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace android {
// GammaOS: a std::thread started from the SCHED_FIFO 80 / nice -20 render thread
// inherits that policy, priority and nice, and so does every process it then
// popen()s or system()s: a "settings get" child ran at FIFO 80 and its
// system_server binder thread at nice -20, above every other system_server
// thread. Under the nano startup load that stalled system_server for tens of
// seconds (measured on the RG DS Plus), and the render thread waiting on such a
// child tripped its own watchdog. Call this first in any helper thread that is
// not itself latency critical.
static inline void nanoThreadNormalPriority() {
    sched_param sp = {};
    sp.sched_priority = 0;
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    setpriority(PRIO_PROCESS, (int)syscall(SYS_gettid), 0);
}

// Starts fn(arg) on a joinable thread with a small stack: Nano's memory is locked, stacks too. glibc
// refuses a size its thread_local variables do not fit in (NanoPageLock.h), so the system's own size
// comes last. 0, or why there is no thread.
static inline int nanoSmallThread(pthread_t* thread, void* (*fn)(void*), void* arg) {
    int rc = 0;
    const size_t stacks[] = {512 * 1024, 1024 * 1024, 0};
    for (const size_t stack : stacks) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        if (stack != 0) pthread_attr_setstacksize(&attr, stack);
        rc = pthread_create(thread, &attr, fn, arg);
        pthread_attr_destroy(&attr);
        if (rc == 0) return 0;
    }
    return rc;
}
} // namespace android
