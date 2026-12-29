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

#define LOG_TAG "GammaOSNano"

#include "NanoFontWorker.h"

#include <errno.h>
#include <log/log.h>
#include <pthread.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <iterator>
#include <mutex>
#include <utility>

#include "NanoThreadPriority.h"

namespace android {
namespace nanofont {

// The thread's and the owner's; the last of them lets it go.
struct FontWorker::State {
    explicit State(Setup s) : setup(std::move(s)) {}

    const Setup setup;
    std::atomic<bool> arrived{false};
    mutable std::mutex mu;   // never held over a read
    std::condition_variable more;
    FontQueue queue;
    std::vector<std::string> files;
    std::vector<Result> results;
    bool thread = false;
    bool busy = false;
    bool closing = false;

    std::vector<Result> work(const std::vector<Ask>& asks, const std::string& path, std::string* why);
    Result bytes(const std::vector<Ask>& asks, const std::string& path);
    void run();
    static void* enter(void* arg);
    static int start(std::shared_ptr<State> state);
};

FontWorker::Result FontWorker::State::bytes(const std::vector<Ask>& asks, const std::string& path) {
    Result r;
    r.asks = asks;
    std::vector<Range> want;
    for (const Ask& a : asks) want.push_back(Range{a.a, a.b});
    want = joined(std::move(want), 0);
    if (want.empty()) {
        r.how = FontQueue::Outcome::Gone;
        return r;
    }
    // One read over all of them; the bytes between are not kept.
    const uint32_t from = want.front().off;
    std::vector<uint8_t> all(want.back().end() - from);
    if (!setup.reader->read(path, from, all.data(), (uint32_t)all.size())) return r;
    r.block = FontBlock::read(want, [&](const Range& range, uint8_t* dst) {
        memcpy(dst, all.data() + (range.off - from), range.len);
        return true;
    });
    if (r.block) r.how = FontQueue::Outcome::Ok;
    return r;
}

std::vector<FontWorker::Result> FontWorker::State::work(const std::vector<Ask>& asks, const std::string& path,
                                                        std::string* why) {
    std::vector<Result> out;
    Result r;
    r.asks = asks;
    const Ask& a = asks[0];
    switch (a.kind) {
        case Ask::Kind::Open: {
            bool never = false;
            r.font = setup.open(setup.reader, path, (int)a.a, a.b != 0, &never, why);
            r.how = r.font ? FontQueue::Outcome::Ok : never ? FontQueue::Outcome::Gone : FontQueue::Outcome::Failed;
            break;
        }
        case Ask::Kind::Part: {
            bool damaged = true;
            if (setup.index && a.a < setup.index->parts().size())
                r.block = readPart(*setup.reader, setup.pack, setup.index->parts()[a.a], &damaged);
            r.how = r.block ? FontQueue::Outcome::Ok : damaged ? FontQueue::Outcome::Gone : FontQueue::Outcome::Failed;
            if (!r.block)
                *why = "part " + std::to_string(a.a) + " of " + setup.pack +
                       (damaged ? " is missing or damaged: its letters are read from the font" : " was not read");
            break;
        }
        case Ask::Kind::Bytes: {
            r = bytes(asks, path);
            if (r.how != FontQueue::Outcome::Failed || asks.size() == 1) break;
            // One bad place must not take its neighbours with it. Each by itself, until the card has failed three
            // times in a row: then it is the card, and every read of it may take seconds to fail.
            int failed = 0;
            for (const Ask& one : asks) {
                Result alone;
                alone.asks = {one};
                if (failed < 3) alone = bytes({one}, path);
                failed = alone.how == FontQueue::Outcome::Ok ? 0 : failed + 1;
                out.push_back(std::move(alone));
            }
            return out;
        }
    }
    out.push_back(std::move(r));
    return out;
}

void FontWorker::State::run() {
    std::unique_lock<std::mutex> lk(mu);
    while (true) {
        more.wait(lk, [this] { return closing || !queue.idle(); });
        if (closing) return;
        const std::vector<Ask> asks = queue.take();
        const std::string path = files[(size_t)asks[0].file];
        busy = true;
        lk.unlock();
        std::string why;
        std::vector<Result> got = work(asks, path, &why);
        for (const Result& r : got)
            if (why.empty() && r.how != FontQueue::Outcome::Ok) why = "not read";
        if (!why.empty()) ALOGW("NanoMenu: font %s: %s", path.c_str(), why.c_str());
        lk.lock();
        busy = false;
        if (closing) {
            // What was opened goes here, on this thread; the menu that wanted it is gone.
            lk.unlock();
            got.clear();
            return;
        }
        const int64_t now = setup.nowMs();
        for (Result& r : got) {
            for (const Ask& a : r.asks) queue.done(a, r.how, now);
            results.push_back(std::move(r));
        }
        arrived.store(true, std::memory_order_release);
        if (setup.wake) setup.wake();   // under the lock, so none comes after ~FontWorker
    }
}

void* FontWorker::State::enter(void* arg) {
    const std::unique_ptr<std::shared_ptr<State>> state(static_cast<std::shared_ptr<State>*>(arg));
    nanoThreadNormalPriority();   // not the render thread's SCHED_FIFO
    (*state)->run();
    return nullptr;
}

// 0, or why there is no thread.
int FontWorker::State::start(std::shared_ptr<State> state) {
    auto* arg = new std::shared_ptr<State>(std::move(state));
    int rc = EINVAL;
    // A small stack, as it is locked in memory too; the larger sizes are for glibc, as in NanoPageLock.h.
    for (const size_t stack : {(size_t)256 * 1024, (size_t)1024 * 1024, (size_t)0}) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (stack != 0) pthread_attr_setstacksize(&attr, stack);
        pthread_t t;
        rc = pthread_create(&t, &attr, enter, arg);
        pthread_attr_destroy(&attr);
        if (rc == 0) return 0;
    }
    delete arg;
    return rc;
}

FontWorker::FontWorker(Setup setup) : mState(std::make_shared<State>(std::move(setup))) {}

FontWorker::~FontWorker() {
    std::vector<Result> untaken;
    {
        std::lock_guard<std::mutex> lk(mState->mu);
        mState->closing = true;
        untaken.swap(mState->results);
    }
    mState->more.notify_all();
}

int FontWorker::file(const std::string& path) {
    std::lock_guard<std::mutex> lk(mState->mu);
    std::vector<std::string>& files = mState->files;
    const auto it = std::find(files.begin(), files.end(), path);
    if (it != files.end()) return (int)(it - files.begin());
    files.push_back(path);
    return (int)files.size() - 1;
}

FontQueue::Answer FontWorker::ask(const Ask& ask, Want want) {
    std::lock_guard<std::mutex> lk(mState->mu);
    if (ask.file < 0 || (size_t)ask.file >= mState->files.size()) return FontQueue::Answer::Gone;
    if (!mState->thread) {
        const int rc = State::start(mState);
        if (rc != 0) {
            ALOGW("NanoMenu: no thread to read the fonts: %s", strerror(rc));
            return FontQueue::Answer::Later;   // the next text tries again
        }
        mState->thread = true;
    }
    const FontQueue::Answer a = mState->queue.ask(ask, want, mState->setup.nowMs());
    if (a == FontQueue::Answer::Queued) mState->more.notify_one();
    return a;
}

bool FontWorker::arrived() const { return mState->arrived.load(std::memory_order_relaxed); }

std::vector<FontWorker::Result> FontWorker::take() {
    std::vector<Result> out;
    std::lock_guard<std::mutex> lk(mState->mu);
    out.swap(mState->results);
    mState->arrived.store(false, std::memory_order_relaxed);
    return out;
}

int64_t FontWorker::nextTry() const {
    std::lock_guard<std::mutex> lk(mState->mu);
    return mState->queue.nextTry(mState->setup.nowMs());
}

void FontWorker::refuseAhead(bool refuse) {
    std::lock_guard<std::mutex> lk(mState->mu);
    mState->queue.refuseAhead(refuse);
}

bool FontWorker::idle() const {
    std::lock_guard<std::mutex> lk(mState->mu);
    return mState->queue.idle() && !mState->busy && mState->results.empty();
}

}  // namespace nanofont
}  // namespace android
