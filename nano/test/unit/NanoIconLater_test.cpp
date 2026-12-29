// NanoIconLater.h: icon textures whose pixels come after the menu that holds them. No GL here: a
// texture is a number, and a job's picture says which one it is.

#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <vector>

#include "NanoIconLater.h"

using android::iconlater::Later;
using android::iconlater::Made;
using android::iconlater::Make;
using android::iconlater::Pixels;

namespace {

Make picture(int id, std::atomic<int>* made = nullptr) {
    return [id, made](Pixels* p) {
        p[0].w = id;
        p[1].w = -id;
        if (made) made->fetch_add(1);
        return true;
    };
}

// next(), waited for: the workers are at it.
bool nextWithin(Later& later, Made* out, int ms = 5000) {
    for (int i = 0; i < ms; i++) {
        if (later.next(out)) return true;
        usleep(1000);
    }
    return false;
}

}  // namespace

TEST(IconLater, ADrawBeforeAnyWorkMakesItsOwnPictureOnly) {
    Later later;
    std::atomic<int> made{0};
    for (int i = 1; i <= 5; i++) later.add(i, 0, picture(i, &made));
    Made m;
    ASSERT_TRUE(later.take(3, &m));
    EXPECT_EQ(m.tex[0], 3u);
    EXPECT_EQ(m.px[0].w, 3);
    EXPECT_TRUE(m.ok);
    EXPECT_EQ(made.load(), 1);
    EXPECT_EQ(later.left(), 4u);
    EXPECT_FALSE(later.take(3, &m));    // it has its pixels
    EXPECT_FALSE(later.take(77, &m));   // no icon of these
    EXPECT_FALSE(later.take(0, &m));
}

TEST(IconLater, AnIconAndItsNormalMapComeTogether) {
    Later later;
    later.add(10, 11, picture(10));
    Made m;
    ASSERT_TRUE(later.take(11, &m));   // the glass is drawn first
    EXPECT_EQ(m.tex[0], 10u);
    EXPECT_EQ(m.tex[1], 11u);
    EXPECT_EQ(m.px[1].w, -10);
    EXPECT_FALSE(later.any());
}

TEST(IconLater, WorkersMakeAllOfThem) {
    Later later;
    std::atomic<int> made{0};
    constexpr int kIcons = 60;   // more than may wait for their upload at once
    for (int i = 1; i <= kIcons; i++) later.add(i, 0, picture(i, &made));
    later.start();
    ASSERT_TRUE(later.working());
    std::vector<bool> seen(kIcons + 1);
    Made m;
    for (int i = 0; i < kIcons; i++) {
        ASSERT_TRUE(nextWithin(later, &m)) << i;
        ASSERT_EQ(m.px[0].w, (int)m.tex[0]);
        EXPECT_FALSE(seen[m.tex[0]]);
        seen[m.tex[0]] = true;
        m = Made();
    }
    EXPECT_FALSE(later.any());
    EXPECT_EQ(made.load(), kIcons);
    later.stop();
    EXPECT_FALSE(later.working());
}

TEST(IconLater, WithoutUploadsTheWorkersStopAtTheirLimit) {
    Later later;
    std::atomic<int> made{0};
    for (int i = 1; i <= 100; i++) later.add(i, 0, picture(i, &made));
    later.start();
    for (int i = 0; i < 5000 && made.load() < Later::kMostDone; i++) usleep(1000);
    usleep(50000);
    EXPECT_GE(made.load(), Later::kMostDone);
    EXPECT_LE(made.load(), Later::kMostDone + Later::kWorkers);   // each may be at one more
    Made m;
    ASSERT_TRUE(later.take(100, &m));   // a draw of the last one waits for none of the others
    EXPECT_EQ(m.px[0].w, 100);
}

TEST(IconLater, ADrawWaitsForAWorkerThatIsAtIt) {
    Later later;
    std::atomic<bool> begun{false}, go{false};
    later.add(1, 0, [&](Pixels* p) {
        begun = true;
        while (!go) usleep(1000);
        p[0].w = 42;
        return true;
    });
    later.start(1);
    while (!begun) usleep(1000);
    Made m;
    EXPECT_FALSE(later.next(&m));   // an upload does not wait
    go = true;
    ASSERT_TRUE(later.take(1, &m));
    EXPECT_EQ(m.px[0].w, 42);
}

// GL gives a deleted texture's name to the next one: the old icon must not land in it.
TEST(IconLater, ADeletedTextureGetsNoPicture) {
    Later later;
    std::atomic<int> made{0};
    later.add(1, 0, picture(1, &made));
    later.add(2, 3, picture(2, &made));
    later.cancel(1);
    later.cancel(3);
    later.cancel(99);
    EXPECT_EQ(later.left(), 1u);
    Made m;
    EXPECT_FALSE(later.take(1, &m));
    ASSERT_TRUE(later.take(2, &m));   // its icon is still there
    EXPECT_EQ(m.tex[0], 2u);
    EXPECT_EQ(m.tex[1], 0u);
    EXPECT_EQ(made.load(), 1);
}

TEST(IconLater, DeletedWhileAWorkerIsAtIt) {
    Later later;
    std::atomic<bool> begun{false}, go{false};
    later.add(1, 0, [&](Pixels*) {
        begun = true;
        while (!go) usleep(1000);
        return true;
    });
    later.start(1);
    while (!begun) usleep(1000);
    later.cancel(1);
    EXPECT_FALSE(later.any());
    later.add(1, 0, picture(7));   // the same name again, for another picture
    go = true;
    Made m;
    ASSERT_TRUE(nextWithin(later, &m));
    EXPECT_EQ(m.px[0].w, 7);
    EXPECT_FALSE(later.any());
}

TEST(IconLater, StoppedWorkersLeaveTheRestToTheRenderThread) {
    Later later;
    std::atomic<int> made{0};
    for (int i = 1; i <= 40; i++) later.add(i, 0, picture(i, &made));
    later.start();
    later.stop();
    Made m;
    int got = 0;
    while (later.next(&m)) got++;   // done ones, then made here
    EXPECT_EQ(got, 40);
    EXPECT_EQ(made.load(), 40);
}

// RAM runs short with work waiting: no more is made, what was made is given back, and a draw still gets
// its picture.
TEST(IconLater, StoppedWithWorkWaitingHoldsNoPictures) {
    Later later;
    std::atomic<int> made{0};
    constexpr int kIcons = 60;
    for (int i = 1; i <= kIcons; i++) later.add(i, 100 + i, picture(i, &made));
    later.start();
    for (int i = 0; i < 5000 && later.made() < Later::kMostDone; i++) usleep(1000);
    later.stop();
    EXPECT_FALSE(later.working());
    EXPECT_GE(later.made(), Later::kMostDone);
    later.forgetMade();
    EXPECT_EQ(later.made(), 0);
    EXPECT_EQ(later.left(), (size_t)kIcons);   // none of them is lost
    const int before = made.load();
    usleep(20000);
    EXPECT_EQ(made.load(), before);
    Made m;
    ASSERT_TRUE(later.take(1, &m));            // one that was made and given back
    EXPECT_EQ(m.px[0].w, 1);
    ASSERT_TRUE(later.take(100 + kIcons, &m)); // one that never was
    EXPECT_EQ(m.px[1].w, -kIcons);
    EXPECT_EQ(made.load(), before + 2);
    later.start();                             // a press: the rest after all
    for (int i = 0; i < kIcons - 2; i++) ASSERT_TRUE(nextWithin(later, &m)) << i;
    EXPECT_FALSE(later.any());
}

// A game starts: nothing waits for the worker, which makes no other picture.
TEST(IconLater, LetGoDoesNotWait) {
    Later later;
    std::atomic<bool> begun{false}, go{false};
    std::atomic<int> made{0};
    later.add(1, 0, [&](Pixels* p) {
        begun = true;
        while (!go) usleep(1000);
        p[0].w = 1;
        return true;
    });
    for (int i = 2; i <= 5; i++) later.add(i, 0, picture(i, &made));
    later.start(1);
    while (!begun) usleep(1000);
    later.letGo();        // returns with the worker still at it, or this test hangs
    later.letGo();
    go = true;
    usleep(20000);
    EXPECT_EQ(made.load(), 0);
    Made m;
    ASSERT_TRUE(later.take(3, &m));
    EXPECT_EQ(m.px[0].w, 3);
    later.start(2);       // the launch came to nothing: on again
    for (int i = 0; i < 4; i++) ASSERT_TRUE(nextWithin(later, &m)) << i;
    EXPECT_FALSE(later.any());
}

TEST(IconLater, AnUnreadablePictureIsSaidSo) {
    Later later;
    later.add(5, 0, [](Pixels*) { return false; });
    Made m;
    ASSERT_TRUE(later.next(&m));
    EXPECT_FALSE(m.ok);
    EXPECT_EQ(m.tex[0], 5u);
    EXPECT_FALSE(later.any());
}

TEST(IconLater, EndsWithWorkLeft) {
    std::atomic<int> made{0};
    Later later;
    for (int i = 1; i <= 100; i++) later.add(i, 0, picture(i, &made));
    later.start();
    // The destructor joins the workers; ASan and the test's timeout see to the rest.
}
