// Checks the frame that grid_replay gives each profiles' record of a recording, which holds none
// (tests/unit/test_thimsy_pixel_grid.py). LayerGrids compares it with the lines' frames.
#define main grid_replay_main
#include "../../../tools/pixel_grid/grid_replay.cpp"
#undef main

#include <gtest/gtest.h>

namespace {

struct Event {
    bool lines;      // the line pass's readback, else Pass A's
    int ms;          // when it was issued
    uint32_t frame;  // the lines' frame
    bool still;      // the lines were read again on a composition without a new frame
};
Event lines(int ms, uint32_t frame, bool still = false) { return {true, ms, frame, still}; }
Event profiles(int ms) { return {false, ms, 0, false}; }

// The frames given to the profiles of a recording of `events`.
std::vector<uint32_t> numbersOf(const std::vector<Event>& events) {
    const char* path = "replay_frames.tgr";
    record::Writer w;
    EXPECT_TRUE(w.open(path, 1));
    for (const Event& e : events) {
        if (e.lines) {
            record::Lines l;
            l.timeNs = e.ms * int64_t{1'000'000};
            l.buffer.generation = 1;
            l.buffer.imageW = l.buffer.imageH = kSize;
            l.buffer.region = {0, 0, kSize, kSize};
            l.frame = e.frame;
            l.plan.still = e.still ? 1 : 0;
            l.rowBytes = 4 * kSize;
            EXPECT_TRUE(w.write(l));
        } else {
            record::Frame f;
            f.timeNs = e.ms * int64_t{1'000'000};
            f.generation = 1;
            f.width = f.height = kSize;
            f.rows = 4;
            f.rowBytes = 8 * kSize;
            f.unpacked = true;
            f.pixels.assign(static_cast<size_t>(f.rowBytes) * 4, 0);
            EXPECT_TRUE(w.write(f));
        }
    }
    w.close();
    std::vector<uint32_t> numbers;
    Session s(path);
    EXPECT_TRUE(s.open());
    for (Session::Step step; (step = s.next()) != Session::Step::End;) {
        if (step == Session::Step::Profiles) numbers.push_back(s.number);
    }
    return numbers;
}

TEST(ReplayFrames, AStallBetweenTheFirstFramesReadbacks) {
    // As when the driver builds the line pass's shader. The frames after it are in step again.
    const std::vector<uint32_t> want{1, 2, 3};
    EXPECT_TRUE(numbersOf({lines(0, 1), profiles(20), lines(21, 2), profiles(22), lines(37, 3),
                           profiles(38)}) == want);
}

TEST(ReplayFrames, AStallWithLinesOnEvery8thFrame) {
    // Frame 1's profiles may be frame 2's for all the record says; from the next lines on all is known.
    std::vector<Event> events{lines(0, 1), profiles(10)};
    for (int frame = 2; frame <= 8; frame++) events.push_back(profiles(17 * (frame - 1) + 1));
    events.insert(events.end(), {lines(136, 9), profiles(137), profiles(154)});
    const std::vector<uint32_t> numbers = numbersOf(events);
    ASSERT_EQ(numbers.size(), 10u);
    EXPECT_EQ(numbers[7], 8u);
    EXPECT_EQ(numbers[8], 9u);
    EXPECT_EQ(numbers[9], 10u);
}

TEST(ReplayFrames, LinesReadAgainWithoutANewFrame) {
    // Frame 2's lines weren't due with its profiles, and were read on the next composition, which showed
    // frame 2 still.
    const std::vector<uint32_t> want{1, 2, 3};
    EXPECT_TRUE(numbersOf({lines(0, 1), profiles(1), profiles(18), lines(26, 2, true), profiles(35)}) ==
                want);
}

TEST(ReplayFrames, AFrameWithoutItsProfiles) {
    // Frame 1's came late and were not recorded.
    const std::vector<uint32_t> want{2, 3};
    EXPECT_TRUE(numbersOf({lines(0, 1), profiles(18), lines(34, 3), profiles(35)}) == want);
}

}  // namespace
