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

#include <gtest/gtest.h>

#include <string.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoFontWorker.h"

using namespace android::nanofont;
using Answer = FontQueue::Answer;
using Outcome = FontQueue::Outcome;

namespace {

// The background reader only passes a font on, so here it is a mark that says how many are still held: the
// real one needs FreeType, and is NanoFontStream_test's.
struct Mark {
    explicit Mark(std::shared_ptr<std::atomic<int>> n) : alive(std::move(n)) { ++*alive; }
    ~Mark() { --*alive; }
    const std::shared_ptr<std::atomic<int>> alive;
};
std::shared_ptr<OpenedFont> marked(const std::shared_ptr<std::atomic<int>>& alive) {
    const auto mark = std::make_shared<Mark>(alive);
    return std::shared_ptr<OpenedFont>(mark, reinterpret_cast<OpenedFont*>(mark.get()));   // never looked into
}

uint8_t fileAt(uint32_t i) { return (uint8_t)(i * 13 + (i >> 8)); }

// A card whose reads can be held, fail, or come short. Outlives the worker: a read may still be going on.
class Card : public FontReader {
 public:
    int64_t size(const std::string& path) override {
        std::lock_guard<std::mutex> lk(mu);
        const auto it = sizes.find(path);
        return it == sizes.end() ? kNoFile : it->second;
    }
    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        std::unique_lock<std::mutex> lk(mu);
        reads.push_back(Range{off, n});
        started.notify_all();
        go.wait(lk, [this] { return !held; });
        if (fails && fails(Range{off, n})) return false;
        const auto it = files.find(path);
        for (uint32_t i = 0; i < n; i++)
            static_cast<uint8_t*>(dst)[i] = it != files.end() && off + i < it->second.size() ? it->second[off + i] : fileAt(off + i);
        return true;
    }
    void hold(bool h) {
        std::lock_guard<std::mutex> lk(mu);
        held = h;
        go.notify_all();
    }
    void failWhen(std::function<bool(const Range&)> f) {
        std::lock_guard<std::mutex> lk(mu);
        fails = std::move(f);
    }
    bool waitForRead(size_t n) {
        std::unique_lock<std::mutex> lk(mu);
        return started.wait_for(lk, std::chrono::seconds(20), [&] { return reads.size() >= n; });
    }
    size_t readCount() {
        std::lock_guard<std::mutex> lk(mu);
        return reads.size();
    }
    std::map<std::string, int64_t> sizes = {{"font", 1 << 24}};
    std::map<std::string, std::vector<uint8_t>> files;
    std::vector<Range> reads;

 private:
    std::mutex mu;
    std::condition_variable started, go;
    bool held = false;
    std::function<bool(const Range&)> fails;
};

struct Rig {
    std::shared_ptr<Card> card = std::make_shared<Card>();
    std::shared_ptr<std::atomic<int>> wakes = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<int64_t>> now = std::make_shared<std::atomic<int64_t>>(1000);
    std::shared_ptr<std::atomic<int>> alive = std::make_shared<std::atomic<int>>(0);
    FontWorker::Setup setup;
    std::unique_ptr<FontWorker> worker;
    int font = 0;

    Rig() {
        setup.reader = card;
        setup.wake = [w = wakes] { ++*w; };
        setup.nowMs = [n = now] { return n->load(); };
        setup.open = [a = alive](std::shared_ptr<FontReader> r, const std::string& path, int, bool, bool* never,
                                           std::string* why) -> std::shared_ptr<OpenedFont> {
            uint8_t b = 0;
            *never = r->size(path) == FontReader::kNoFile;
            if (*never || !r->read(path, 0, &b, 1)) {
                *why = "not opened";
                return nullptr;
            }
            return marked(a);
        };
    }
    void start() {
        worker = std::make_unique<FontWorker>(setup);
        font = worker->file("font");
    }
    // What comes until `n` asks are answered; 20 s at most.
    std::vector<FontWorker::Result> wait(size_t n) {
        std::vector<FontWorker::Result> out;
        size_t got = 0;
        for (int i = 0; i < 20000 && got < n; i++) {
            if (!worker->arrived()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            for (auto& r : worker->take()) {
                got += r.asks.size();
                out.push_back(std::move(r));
            }
        }
        EXPECT_EQ(got, n);
        return out;
    }
    template <class Done>
    static bool until(Done done) {
        for (int i = 0; i < 20000; i++) {
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
};

bool right(const FontBlock& b, uint32_t off, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t have = 0;
        const uint8_t* p = b.at(off + i, &have);
        if (!p || *p != fileAt(off + i)) return false;
    }
    return true;
}

// An index with one part, and the pack that has it.
std::shared_ptr<const FontIndex> withPart(std::vector<uint8_t>* pack) {
    const auto block = FontBlock::read({{100, 50}, {400, 20}}, [](const Range& r, uint8_t* to) {
        for (uint32_t i = 0; i < r.len; i++) to[i] = fileAt(r.off + i);
        return true;
    });
    pack->assign(16, 0);
    pack->insert(pack->end(), block->memory().begin(), block->memory().end());
    IndexMaker m;
    IndexMaker::Font f;
    f.name = "font";
    f.size = 1 << 24;
    f.headLen = 12;
    f.faces.emplace_back();
    f.faces[0].runs = IndexMaker::runsOf({{0x4E00, 1000}});
    m.fonts.push_back(f);
    m.parts.push_back({PartKind::Japanese, 0, 1, 16, (uint32_t)block->memory().size(),
                       crc32Of(block->memory().data(), block->memory().size()), {0x4E00}});
    return FontIndex::parse(m.bytes());
}

}  // namespace

TEST(NanoFontWorker, NothingAskedIsNothingDone) {
    Rig r;
    r.start();
    EXPECT_FALSE(r.worker->arrived());
    EXPECT_TRUE(r.worker->take().empty());
    EXPECT_TRUE(r.worker->idle());
    EXPECT_EQ(r.worker->file("font"), r.font);
    EXPECT_NE(r.worker->file("other"), r.font);
    EXPECT_TRUE(r.worker->ask(Ask::bytes(99, 0, 1), Want::Screen) == Answer::Gone);
}

TEST(NanoFontWorker, BringsBytesAFontAndAPart) {
    Rig r;
    std::vector<uint8_t> pack;
    r.setup.index = withPart(&pack);
    ASSERT_TRUE(r.setup.index != nullptr);
    r.setup.pack = "pack";
    r.card->files["pack"] = pack;
    r.card->sizes["pack"] = (int64_t)pack.size();
    r.start();
    EXPECT_TRUE(r.worker->ask(Ask::bytes(r.font, 5000, 300), Want::Screen) == Answer::Queued);
    EXPECT_TRUE(r.worker->ask(Ask::open(r.font, 0), Want::Screen) == Answer::Queued);
    EXPECT_TRUE(r.worker->ask(Ask::part(r.font, 0), Want::Screen) == Answer::Queued);
    for (const auto& got : r.wait(3)) {
        EXPECT_TRUE(got.how == Outcome::Ok);
        switch (got.asks[0].kind) {
            case Ask::Kind::Bytes: EXPECT_TRUE(got.block && right(*got.block, 5000, 300)); break;
            case Ask::Kind::Part: EXPECT_TRUE(got.block && right(*got.block, 400, 20)); break;
            case Ask::Kind::Open: EXPECT_TRUE(got.font != nullptr); break;
        }
    }
    EXPECT_GE(r.wakes->load(), 1);
    EXPECT_TRUE(r.worker->idle());
}

TEST(NanoFontWorker, NearAsksAreOneReadAndTheBytesBetweenAreNotKept) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::bytes(r.font, 1 << 20, 10), Want::Screen);
    ASSERT_TRUE(r.card->waitForRead(1));
    r.worker->ask(Ask::bytes(r.font, 1000, 100), Want::Screen);
    r.worker->ask(Ask::bytes(r.font, 1050, 100), Want::Screen);   // over the first
    r.worker->ask(Ask::bytes(r.font, 9000, 100), Want::Screen);
    r.card->hold(false);
    const auto got = r.wait(4);
    ASSERT_EQ(got.size(), 2u);
    ASSERT_EQ(got[1].asks.size(), 3u);
    EXPECT_TRUE(right(*got[1].block, 1000, 150));
    EXPECT_TRUE(right(*got[1].block, 9000, 100));
    EXPECT_EQ(got[1].block->count(), 2u);
    EXPECT_LT(got[1].block->memory().size(), 300u);
    EXPECT_EQ(r.card->readCount(), 2u);
}

TEST(NanoFontWorker, ASlowCardHoldsUpNobody) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::bytes(r.font, 0, 10), Want::Screen);
    ASSERT_TRUE(r.card->waitForRead(1));
    const auto t0 = std::chrono::steady_clock::now();
    for (uint32_t i = 1; i <= 200; i++) {
        EXPECT_FALSE(r.worker->arrived());
        r.worker->ask(Ask::bytes(r.font, i * 100000, 10), Want::Ahead);
        EXPECT_TRUE(r.worker->take().empty());
    }
    EXPECT_FALSE(r.worker->idle());
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(5));
    r.card->hold(false);
    r.wait(201);
}

TEST(NanoFontWorker, ACardThatNeverAnswersDoesNotKeepTheMenuFromEnding) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::open(r.font, 0), Want::Screen);
    ASSERT_TRUE(r.card->waitForRead(1));
    r.worker.reset();   // returns with the read still going on
    EXPECT_EQ(r.wakes->load(), 0);
    // The card answers after all: the font is closed there, and nobody is woken.
    const std::weak_ptr<Card> card = r.card;
    r.card->hold(false);
    r.setup = {};
    r.card.reset();
    EXPECT_TRUE(Rig::until([&] { return card.expired(); }));
    EXPECT_EQ(r.wakes->load(), 0);
    EXPECT_EQ(r.alive->load(), 0);
}

TEST(NanoFontWorker, WhatNobodyTookIsLetGoWithIt) {
    Rig r;
    r.start();
    r.worker->ask(Ask::open(r.font, 0), Want::Screen);
    EXPECT_TRUE(Rig::until([&] { return r.worker->arrived(); }));
    EXPECT_EQ(r.alive->load(), 1);
    r.worker.reset();
    EXPECT_TRUE(Rig::until([&] { return r.alive->load() == 0; }));
}

TEST(NanoFontWorker, FailsThenWorks) {
    Rig r;
    r.card->failWhen([](const Range&) { return true; });
    r.start();
    r.worker->ask(Ask::bytes(r.font, 100, 10), Want::Screen);
    auto got = r.wait(1);
    EXPECT_TRUE(got[0].how == Outcome::Failed);
    EXPECT_TRUE(got[0].block == nullptr);
    EXPECT_TRUE(r.worker->ask(Ask::bytes(r.font, 100, 10), Want::Screen) == Answer::Later);
    EXPECT_EQ(r.worker->nextTry(), 1000 + 5000);
    r.card->failWhen(nullptr);
    *r.now = 6000;
    EXPECT_TRUE(r.worker->ask(Ask::bytes(r.font, 100, 10), Want::Screen) == Answer::Queued);
    got = r.wait(1);
    EXPECT_TRUE(got[0].how == Outcome::Ok);
}

TEST(NanoFontWorker, OneBadPlaceDoesNotTakeItsNeighboursWithIt) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::bytes(r.font, 1 << 20, 10), Want::Screen);
    ASSERT_TRUE(r.card->waitForRead(1));
    for (uint32_t i = 0; i < 5; i++) r.worker->ask(Ask::bytes(r.font, i * 1000, 10), Want::Screen);
    r.card->failWhen([](const Range& a) { return a.off <= 2005 && a.end() > 2005; });
    r.card->hold(false);
    int ok = 0, failed = 0;
    for (const auto& got : r.wait(6)) {
        (got.how == Outcome::Ok ? ok : failed)++;
        if (got.how != Outcome::Ok) EXPECT_EQ(got.asks[0].a, 2000u);
    }
    EXPECT_EQ(ok, 5);
    EXPECT_EQ(failed, 1);
}

TEST(NanoFontWorker, ADeadCardIsNotAskedForEveryPlace) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::bytes(r.font, 1 << 20, 10), Want::Screen);
    ASSERT_TRUE(r.card->waitForRead(1));
    for (uint32_t i = 0; i < 100; i++) r.worker->ask(Ask::bytes(r.font, i * 100, 10), Want::Screen);
    r.card->failWhen([](const Range&) { return true; });
    r.card->hold(false);
    for (const auto& got : r.wait(101)) EXPECT_TRUE(got.how == Outcome::Failed);
    EXPECT_EQ(r.card->readCount(), 1u + 1 + 3);
}

TEST(NanoFontWorker, ADamagedPartIsGoneAndAFailedOneIsNot) {
    Rig r;
    std::vector<uint8_t> pack;
    r.setup.index = withPart(&pack);
    ASSERT_TRUE(r.setup.index != nullptr);
    r.setup.pack = "pack";
    pack.back() ^= 1;
    r.card->files["pack"] = pack;
    r.card->sizes["pack"] = (int64_t)pack.size();
    r.start();
    r.card->failWhen([](const Range&) { return true; });
    r.worker->ask(Ask::part(r.font, 0), Want::Screen);
    EXPECT_TRUE(r.wait(1)[0].how == Outcome::Failed);
    r.card->failWhen(nullptr);
    *r.now = 100000;
    r.worker->ask(Ask::part(r.font, 0), Want::Screen);
    EXPECT_TRUE(r.wait(1)[0].how == Outcome::Gone);
    EXPECT_TRUE(r.worker->ask(Ask::part(r.font, 0), Want::Screen) == Answer::Gone);
    EXPECT_TRUE(r.worker->ask(Ask::bytes(r.font, 100, 50), Want::Screen) == Answer::Queued);   // from the font instead
    EXPECT_TRUE(r.wait(1)[0].how == Outcome::Ok);
}

TEST(NanoFontWorker, NoPackCutShortOrNoIndexIsGone) {
    for (const int how : {0, 1, 2}) {
        Rig r;
        std::vector<uint8_t> pack;
        const auto index = withPart(&pack);
        if (how != 2) r.setup.index = index;
        r.setup.pack = "pack";
        if (how == 1) r.card->sizes["pack"] = 40;
        r.start();
        r.worker->ask(Ask::part(r.font, 0), Want::Screen);
        EXPECT_TRUE(r.wait(1)[0].how == Outcome::Gone) << how;
    }
}

TEST(NanoFontWorker, NoFontAtAll) {
    Rig r;
    r.start();
    const int none = r.worker->file("none");
    r.worker->ask(Ask::open(none, 0), Want::Screen);
    EXPECT_TRUE(r.wait(1)[0].how == Outcome::Gone);
    EXPECT_TRUE(r.worker->ask(Ask::open(none, 0), Want::Screen) == Answer::Gone);
}

// The menu's language changed while the card was slow, and back: the first language's font comes once, the
// other one's too, and whoever no longer wants it lets it go.
TEST(NanoFontWorker, TheLanguageChangedInTheMiddleOfAReadAndBack) {
    Rig r;
    r.card->hold(true);
    r.start();
    r.worker->ask(Ask::open(r.font, 0), Want::Language);
    ASSERT_TRUE(r.card->waitForRead(1));
    r.worker->ask(Ask::open(r.font, 2), Want::Language);
    EXPECT_TRUE(r.worker->ask(Ask::open(r.font, 0), Want::Language) == Answer::Already);
    r.card->hold(false);
    {
        auto got = r.wait(2);
        ASSERT_EQ(got.size(), 2u);
        EXPECT_EQ(got[0].asks[0].a, 0u);
        EXPECT_EQ(got[1].asks[0].a, 2u);
        EXPECT_EQ(r.alive->load(), 2);
        got.pop_back();
        EXPECT_EQ(r.alive->load(), 1);
    }
    EXPECT_EQ(r.alive->load(), 0);
}

TEST(NanoFontWorker, ManyWorkersBegunAndEndedInTheMiddleOfReads) {
    for (int i = 0; i < 50; i++) {
        Rig r;
        r.start();
        for (uint32_t k = 0; k < 20; k++) r.worker->ask(Ask::bytes(r.font, k * 100000, 10), Want::Ahead);
        r.worker->ask(Ask::open(r.font, 0), Want::Screen);
        if (i % 3 == 0) EXPECT_TRUE(Rig::until([&] { return r.worker->arrived(); }));
        r.worker.reset();
        const std::weak_ptr<Card> card = r.card;
        r.setup = {};
        r.card.reset();
        EXPECT_TRUE(Rig::until([&] { return card.expired(); }));
    }
}
