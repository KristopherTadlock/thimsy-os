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

// The start-up lock of the home's pages in memory (threadLoop), done on a thread of its own. Since
// CU-MENU-MEMORY-1 it is the program's alone (NanoMenuMemory.h lockProgram); the default here is the full
// one of before, persist.gammaos.nano.lock_all. mlockall reads in every file Nano has mapped before it
// returns: 1.4 s on the RG ARC-D (its first starts, 2026-12-26), all of it on the render thread
// between the splash and the menu. Locking is per process, so any thread can do it, and the other
// threads go on meanwhile: the kernel lets go of the process's memory map while it reads.
#pragma once

#include <errno.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <utility>

#include "NanoThreadPriority.h"

namespace nanopagelock {

// How long the thread waits first, so that the menu's first pictures do not share the card with it.
static constexpr int kAfterMenuMs = 1000;

struct Calls {   // the tests replace these
    std::function<int()> lock = [] { return mlockall(MCL_CURRENT | MCL_FUTURE); };
    std::function<void(int ms)> wait = [](int ms) { usleep((useconds_t)ms * 1000); };
    int (*create)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*) = pthread_create;
};

struct Job {
    int delayMs;
    std::function<void(int err, long tookMs)> done;
    Calls calls;
};

inline void* run(void* arg) {
    std::unique_ptr<Job> job(static_cast<Job*>(arg));
    android::nanoThreadNormalPriority();   // not the render thread's SCHED_FIFO
    auto nowMs = [] {
        timespec ts = {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (long)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
    };
    job->calls.wait(job->delayMs);
    const long t0 = nowMs();
    const int err = job->calls.lock() == 0 ? 0 : errno;
    job->done(err, nowMs() - t0);
    return nullptr;
}

// Locks after `delayMs` on a thread of its own, then runs `done` there (err 0: locked). 0, or why no
// thread could be made: nothing is locked then, and the caller leaves it so (the lock keeps frame
// times even, and is never worth holding the menu back for). For the home only: the overlay unlocks
// as soon as it parks (threadLoop), and a lock that came after that would stay.
inline int lockLater(int delayMs, std::function<void(int err, long tookMs)> done, Calls calls = Calls()) {
    const auto create = calls.create;   // not from the job: a thread made has it, and may be done with it
    auto* job = new Job{delayMs, std::move(done), std::move(calls)};
    // A small stack, as it is locked in memory too. glibc cuts the program's thread_local variables out
    // of it and refuses (EINVAL) one they do not fit in: with 384 KB of them (NanoFileJob.cpp's copy
    // buffers, since moved) 256 KB was refused on the RG ARC-D. So a refused size is not the end: the
    // system's own (0) comes last.
    int rc = EINVAL;
    for (const size_t stack : {(size_t)256 * 1024, (size_t)1024 * 1024, (size_t)0}) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (stack != 0) pthread_attr_setstacksize(&attr, stack);
        pthread_t t;
        rc = create(&t, &attr, run, job);
        pthread_attr_destroy(&attr);
        if (rc == 0) return 0;
    }
    delete job;
    return rc;
}

}  // namespace nanopagelock
