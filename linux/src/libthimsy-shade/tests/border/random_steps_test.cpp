// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Android's ThimsyBorderGrid and the C port in step through random sequences: pictures with and without a
// ring, messages, new generations and regions, the other kind of shader, the reader switched off and on,
// readbacks lost, swapped, damaged, late and from before the counters wrapped, and compositions without a
// new frame. Android's own tests are scripts; a rule that none of them reaches could differ unseen
// (PR 215's review found three). Nothing here says what is right, only that the two decide the same:
// ThimsyBorderGrid.h of this folder compares them after every step. The frames and the caller are the
// ones of Android's test file, which this includes and whose tests run in the other program.

#include <gtest/gtest.h>
#undef TEST
#define TEST(suite, name) [[maybe_unused]] static void unused_##suite##_##name()
#include "ThimsyBorderGrid_test.cpp"
#undef TEST

namespace android::renderengine::skia::pixelgrid {
namespace {

void inStep() {
    constexpr int kSide = 240;
    std::vector<Image> pictures;
    auto add = [&](int fw, int fh, Placed at, int times, uint32_t seed) {
        Image f = art(fw, fh, seed);
        if (times > 1) f = enlarged(f, fw * times, fh * times, times, 0, times, 0);
        pictures.push_back(shot(f, at, kSide, kSide));
    };
    Placed bare{0, 12, 240, 216};
    bare.ring = false;
    add(107, 96, {0, 12, 240, 216}, 1, 1);
    add(107, 96, {0, 12, 240, 216}, 1, 2);
    add(107, 96, bare, 1, 1);
    add(213, 160, {0, 30, 240, 180}, 1, 3);  // a fine grid: the detail case
    add(213, 160, {0, 30, 240, 180}, 1, 4);
    add(80, 60, {0, 30, 240, 180}, 2, 5);
    add(80, 60, {0, 30, 240, 180}, 2, 6);
    add(120, 90, {0, 30, 240, 180}, 2, 7);  // same size, doubled
    add(120, 90, {0, 30, 240, 180}, 2, 8);
    add(240, 180, {0, 30, 240, 180}, 1, 9);
    add(480, 360, {0, 30, 240, 180}, 1, 10);  // larger than its viewport
    add(320, 107, {0, 30, 240, 180}, 1, 11);  // on one axis
    add(90, 60, {30, 0, 240, 180, 1, true}, 1, 12);
    pictures.push_back(Image(kSide, kSide));
    for (size_t i : {0u, 5u, 7u}) {
        pictures.push_back(pictures[i]);
        message(pictures.back(), 0, 40, 130, 80);
    }
    const int seeds = std::getenv("THIMSY_BORDER_STEPS_SEEDS") ? std::atoi(std::getenv("THIMSY_BORDER_STEPS_SEEDS")) : 24;
    long seen[4] = {0, 0, 0, 0}, steps = 0;
    for (int seed = 1; seed <= seeds && ::testing::failures() == 0; seed++) {
        std::mt19937 rng(static_cast<uint32_t>(seed));
        auto below = [&](int n) { return static_cast<int>(rng() % static_cast<uint32_t>(n)); };
        auto picture = [&] { return static_cast<size_t>(below(static_cast<int>(pictures.size()))); };
        Sim s(kSide, kSide);
        if (seed % 5 == 0) s.buffer.generation = 0xFFFFFFFDu;
        s.latency = below(5);
        size_t now = picture();
        for (int i = 0; i < 400; i++, steps++) {
            switch (below(300)) {
                case 0: case 1: case 2: case 3: now = picture(); break;
                case 4: s.custom = !s.custom; break;
                case 5:
                    s.readBorder = !s.readBorder;
                    s.begin(kSide, kSide, {0, 0, kSide, kSide}, below(2) != 0);
                    break;
                case 6: {
                    const int left = below(3) * 5, top = below(3) * 6;
                    s.begin(kSide, kSide, {left, top, kSide, kSide - below(2) * 7}, below(2) != 0);
                    break;
                }
                case 7: s.failLines = !s.failLines; break;
                case 8: s.latency = below(6); break;
                case 9:  // lost
                    if (s.flight.empty()) break;
                    if (s.flight.front().lines) {
                        s.linesInFlight--;
                        s.lost = true;
                    }
                    s.flight.pop_front();
                    break;
                case 10:
                    if (s.flight.size() > 1) std::swap(s.flight.front(), s.flight.back());
                    break;
                case 11:  // damaged
                    for (Sim::Flight& f : s.flight) {
                        for (int k = 0; k < 50 && f.lines; k++) f.pixels[rng() % f.pixels.size()] = static_cast<uint8_t>(rng());
                    }
                    break;
                case 12: s.frame = 0xFFFFFFF0u; break;
                case 13:
                    if (!s.flight.empty()) s.flight.front().frame -= static_cast<uint32_t>(below(20));
                    break;
                default: break;
            }
            // Pictures of one game follow each other.
            const bool two = now == 0 || now == 3 || now == 5 || now == 7;
            s.step(pictures[now + (two ? static_cast<size_t>(below(2)) : 0)], below(8) != 0);
            s.state();
            formatBorder(s.published.border);
            s.worker.readerState();
            seen[static_cast<int>(s.use())]++;
        }
        EXPECT_EQ(::testing::failures(), 0) << "seed " << seed;
    }
    std::printf("%ld steps: no border %ld, same size %ld, detail %ld, held %ld\n", steps, seen[0], seen[1], seen[2], seen[3]);
    for (const long n : seen) EXPECT_GT(n, steps / 50);
}

const ::testing::Registrar kInStep("ThimsyBorderGrid.RandomStepsInStep", inStep);

}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
