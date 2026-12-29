#include <gtest/gtest.h>

#include "NanoWriteBuffer.h"

#include <algorithm>
#include <functional>
#include <vector>

using namespace android;
using writebuf::kMiB;

namespace {

// A storage device as its stat and inflight files show it: what it wrote, how long it was busy
// (reads and writes), writes and reads in flight.
struct Disk {
    uint64_t dev = 0;
    writebuf::Kind kind = writebuf::Kind::Removable;
    writebuf::DiskStat st;
    Disk(uint64_t d, writebuf::Kind k) : dev(d), kind(k) {
        st.sectorsWritten = st.ioTicksMs = st.inFlight = st.writesInFlight = 0;
    }
    void run(int64_t bytes, int64_t busyMs, int inFlight = 0, int readsInFlight = 0) {
        st.sectorsWritten += bytes / writebuf::kSectorBytes;
        st.ioTicksMs += busyMs;
        st.inFlight = inFlight + readsInFlight;
        st.writesInFlight = inFlight;
    }
    writebuf::DeviceLook look() const {
        writebuf::DeviceLook l;
        l.dev = dev;
        l.kind = kind;
        l.stat = st;
        return l;
    }
};

// How a device takes data: bytes a second and how busy it is (percent), for what the buffer holds for it.
struct Model {
    std::function<int64_t(int64_t queued)> speed;
    std::function<int(int64_t queued)> util;
};

// The RG Cube's SD card in its fast mode (35-38 MB/s), which it keeps only with 10 MB or more to
// write; with less it writes 4-5 MB/s and waits for data in between (the owner's 8 MB runs).
Model fastCard() {
    return {[](int64_t q) { return q >= 10 * kMiB ? 36 * kMiB : 5 * kMiB; },
            [](int64_t q) { return q >= 10 * kMiB ? 100 : 50; }};
}
// The same card after a 4 GiB fill: 12 MB/s and busy all the time, whatever it is given.
Model slowCard() {
    return {[](int64_t) { return 12 * kMiB; }, [](int64_t) { return 100; }};
}
// Internal storage (UFS): about 240 MB/s with 20 MB or more to write, 60 with less.
Model ufs() {
    return {[](int64_t q) { return q >= 20 * kMiB ? 240 * kMiB : 60 * kMiB; },
            [](int64_t q) { return q >= 20 * kMiB ? 100 : 60; }};
}

// A writer that keeps the buffer full (a computer's copy, a fill from RAM), one or two devices, run in
// 100 ms steps against the controller, which looks when it asks to. The buffer is shared: each writer
// fills its device's share up to the cap that is set, and each device drains its own.
struct Sim {
    writebuf::Controller ctl;
    std::vector<Disk> disks;
    std::vector<Model> models;
    std::vector<bool> writing;
    std::vector<int64_t> queued;   // each device's share of the buffer
    int64_t t = 0, next = 0, writes = 0;
    std::vector<int64_t> caps;     // the cap after each look
    std::vector<int64_t> moved;    // bytes each device wrote

    void add(uint64_t dev, writebuf::Kind kind, Model m) {
        disks.emplace_back(dev, kind);
        models.push_back(m);
        writing.push_back(false);
        queued.push_back(0);
        moved.push_back(0);
    }
    int64_t cap() const { return ctl.applied() > 0 ? ctl.applied() : writebuf::kIdleCap; }
    int64_t dirty() const {
        int64_t d = 0;
        for (int64_t q : queued) d += q;
        return d;
    }
    writebuf::Step look() {
        std::vector<writebuf::DeviceLook> looks;
        for (const Disk& d : disks) looks.push_back(d.look());
        writebuf::Step s = ctl.look(looks, dirty(), t);
        if (s.cap >= 0) writes++;
        caps.push_back(ctl.applied());
        next = t + s.nextMs;
        return s;
    }
    // Runs until `until`, looking whenever the controller asked to; calls each look's step `seen`.
    void run(int64_t until, const std::function<void(const writebuf::Step&)>& seen = nullptr) {
        for (; t < until; t += 100) {
            if (t >= next) {
                writebuf::Step s = look();
                if (seen) seen(s);
            }
            // Writers top the buffer up while it is under the cap (the kernel throttles them above
            // it), each to an equal share of what is free.
            int writers = 0;
            for (size_t i = 0; i < disks.size(); i++) writers += writing[i] ? 1 : 0;
            const int64_t free = cap() - dirty();
            for (size_t i = 0; i < disks.size(); i++)
                if (writing[i] && free > 0) queued[i] += free / writers;
            for (size_t i = 0; i < disks.size(); i++) {
                const int64_t q = queued[i];
                if (q <= 0) {
                    disks[i].run(0, 0);
                    continue;
                }
                const int64_t out = std::min(q, models[i].speed(q) / 10);
                queued[i] -= out;
                moved[i] += out;
                disks[i].run(out, models[i].util(q), queued[i] > 0 ? 4 : 0);
            }
        }
    }
};

}  // namespace

TEST(WriteBuffer, ReadsTheStatFile) {
    writebuf::DiskStat s;
    // 5.4's 15 fields: reads, merged, sectors, ms; writes, merged, sectors, ms; in flight, io_ticks, ...
    ASSERT_TRUE(writebuf::parseDiskStat("    1200       30    96000     4100     5300      700  8388608    99000"
                                        "        3    51200   103000        0        0        0        0\n", s));
    EXPECT_EQ(s.sectorsWritten, 8388608);
    EXPECT_EQ(s.inFlight, 3);
    EXPECT_EQ(s.ioTicksMs, 51200);
    ASSERT_TRUE(writebuf::parseDiskStat("1 2 3 4 5 6 7 8 9 10 11", s));   // the 11 fields of older kernels
    EXPECT_EQ(s.sectorsWritten, 7);
    EXPECT_FALSE(writebuf::parseDiskStat("1 2 3 4 5 6 7 8 9", s));      // no io_ticks
    EXPECT_EQ(s.sectorsWritten, -1);
    EXPECT_FALSE(writebuf::parseDiskStat("", s));
    EXPECT_FALSE(writebuf::parseDiskStat(nullptr, s));
    // The inflight file: reads, then writes.
    ASSERT_TRUE(writebuf::parseInflight("       5        2\n", s));
    EXPECT_EQ(s.writesInFlight, 2);
    EXPECT_FALSE(writebuf::parseInflight("5", s));
    EXPECT_EQ(s.writesInFlight, -1);
    EXPECT_FALSE(writebuf::parseInflight(nullptr, s));
}

TEST(WriteBuffer, StartsAndSteps) {
    EXPECT_EQ(writebuf::startCap(writebuf::Kind::Internal), 32 * kMiB);
    EXPECT_EQ(writebuf::startCap(writebuf::Kind::Removable), 4 * kMiB);
    EXPECT_EQ(writebuf::roundUpStep(1), 4 * kMiB);
    EXPECT_EQ(writebuf::roundUpStep(6 * kMiB), 8 * kMiB);
    EXPECT_EQ(writebuf::roundUpStep(8 * kMiB), 8 * kMiB);
    EXPECT_EQ(writebuf::roundUpStep(0), 0);
    EXPECT_EQ(writebuf::clampCap(0), 4 * kMiB);
    EXPECT_EQ(writebuf::clampCap(120 * kMiB), 64 * kMiB);
    EXPECT_EQ(writebuf::clampCap(20 * kMiB), 20 * kMiB);
}

TEST(WriteBuffer, TheFirstLookAsksFor32MB) {
    // A Nano that died mid-write may have left 4 MB: the first look writes 32 MB, whatever is set.
    writebuf::Controller c;
    Disk data(1, writebuf::Kind::Internal);
    writebuf::Step s = c.look({data.look()}, 0, 1000);
    EXPECT_EQ(s.cap, 32 * kMiB);
    EXPECT_EQ(s.nextMs, writebuf::kLightLookMs);
    EXPECT_FALSE(c.fast());
    // Nothing written: once a second, nothing written again.
    for (int64_t t = 2000; t <= 60000; t += 1000) {
        data.run(4096, 2);   // a log line or a database page now and then
        s = c.look({data.look()}, 64 * 1024, t);
        EXPECT_EQ(s.cap, -1) << t;
        EXPECT_EQ(s.nextMs, writebuf::kLightLookMs) << t;
        EXPECT_TRUE(s.started.empty()) << t;
    }
    // A failed write is tried again at the next look.
    c.writeFailed();
    EXPECT_EQ(c.look({data.look()}, 0, 61000).cap, 32 * kMiB);
    EXPECT_EQ(c.look({data.look()}, 0, 62000).cap, -1);
}

TEST(WriteBuffer, AFastCardGrowsQuicklyFromFourAndSettles) {
    // The card in its fast mode: from 4 MB it waits for data (busy 50 %, the buffer full), so the
    // cap grows 4 MB a look until the card keeps its fast mode, and then stays there.
    Sim sim;
    sim.add(179 << 8 | 97, writebuf::Kind::Removable, fastCard());
    sim.run(5000);
    EXPECT_EQ(sim.ctl.applied(), 32 * kMiB);
    sim.writing[0] = true;
    int started = 0;
    int64_t startCap = 0;
    sim.run(6100, [&](const writebuf::Step& s) {
        if (!s.started.empty()) {
            started++;
            startCap = s.cap;
        }
    });
    EXPECT_EQ(started, 1);
    EXPECT_EQ(startCap, 4 * kMiB);   // scaling starts at the card's start, at once
    EXPECT_TRUE(sim.ctl.fast());
    // Within a second it is at the size the card's fast mode wants.
    sim.run(7100);
    EXPECT_GE(sim.ctl.applied(), 12 * kMiB);
    // And it settles: 30 s later it is within 8..24 MB, and the card wrote at least 80 % of its fast
    // rate (with a fixed 8 MB it would be 5 of 36 MB/s).
    const int64_t before = sim.moved[0];
    const size_t from = sim.caps.size();
    sim.run(37100);
    for (size_t i = from; i < sim.caps.size(); i++) {
        EXPECT_GE(sim.caps[i], 8 * kMiB) << i;
        EXPECT_LE(sim.caps[i], 24 * kMiB) << i;
    }
    EXPECT_GE((sim.moved[0] - before) / 30, 36 * kMiB * 8 / 10);
}

TEST(WriteBuffer, ASlowCardShrinksStraightToHalfASecondOfItsRate) {
    // The card grown to 20 MB in its fast mode (48 MB/s, which keeps it busy only with 20 MB to
    // write), then it slows to 12 MB/s (busy all the time): within a second the cap is down at half
    // a second of that, 8 MB (6 MB rounded up to 4 MB steps).
    Sim sim;
    sim.add(179 << 8 | 97, writebuf::Kind::Removable, fastCard());
    sim.models[0] = {[](int64_t) { return 48 * kMiB; }, [](int64_t q) { return q >= 20 * kMiB ? 100 : 50; }};
    sim.run(3000);
    sim.writing[0] = true;
    sim.run(8000);
    EXPECT_EQ(sim.ctl.applied(), 20 * kMiB);
    sim.models[0] = slowCard();
    sim.run(9000);
    EXPECT_EQ(sim.ctl.applied(), 8 * kMiB);
    // And it never goes back up while the card stays slow (busy all the time: no grow).
    for (int64_t until = 10000; until <= 60000; until += 1000) {
        sim.run(until);
        EXPECT_EQ(sim.ctl.applied(), 8 * kMiB) << until;
    }
    // Slower still (2 MB/s): straight to 4 MB, never below.
    sim.models[0] = {[](int64_t) { return 2 * kMiB; }, [](int64_t) { return 100; }};
    sim.run(63000);
    EXPECT_EQ(sim.ctl.applied(), 4 * kMiB);
}

TEST(WriteBuffer, AStarvedCardAtFourGrows) {
    // The card at 4 MB, waiting for data (busy 40 %) while the buffer is full: 4 MB more each look.
    writebuf::Controller c;
    Disk card(5, writebuf::Kind::Removable);
    c.look({card.look()}, 0, 0);
    card.run(30 * kMiB, 1000, 1);
    c.look({card.look()}, 24 * kMiB, 1000);   // a copy starts with 32 MB set: 30 MB in that second
    ASSERT_TRUE(c.fast());
    EXPECT_EQ(c.applied(), 4 * kMiB);
    int64_t t = 1000;
    // Then 4 MB/s (0.4 MB a look), busy 40 %: it stays written, and grows.
    for (int64_t want = 8 * kMiB; want <= 20 * kMiB; want += 4 * kMiB) {
        card.run(kMiB * 4 / 10, 40, 1);
        c.look({card.look()}, c.applied(), t += 100);
        EXPECT_EQ(c.applied(), want) << t;
    }
    // The buffer under half full: the card is not waiting on the cap, nothing changes.
    card.run(kMiB * 4 / 10, 40, 1);
    const int64_t at = c.applied();
    EXPECT_EQ(c.look({card.look()}, at / 2 - kMiB, t += 100).cap, -1);
    EXPECT_EQ(c.applied(), at);
}

TEST(WriteBuffer, ACardInAStallIsGivenNoMoreData) {
    // A copy to a nearly full card at 8 MB/s; then the card completes nothing for 3 s with its writes in
    // flight, 5.4 counts no io_ticks for it, and the copy keeps the buffer full. The cap may take the one
    // step a single empty look allows, not climb to 64 MB with a game's save waiting behind all of it.
    writebuf::Controller c;
    Disk card(5, writebuf::Kind::Removable);
    c.look({card.look()}, 0, 0);
    int64_t t = 1000;
    card.run(8 * kMiB, 1000, 4);
    c.look({card.look()}, 4 * kMiB, t);
    while (t < 6000) {
        card.run(800 * 1024, 100, 4);
        c.look({card.look()}, c.applied(), t += 100);
    }
    const int64_t before = c.applied();
    EXPECT_LE(before, 8 * kMiB);
    while (t < 9000) {
        card.run(0, 0, 4);
        c.look({card.look()}, c.applied(), t += 100);
        EXPECT_TRUE(c.device(5)->written(t)) << t;
        EXPECT_LE(c.applied(), before + writebuf::kStep) << t;
    }
    // It goes on, now waiting for data: it grows again at once.
    const int64_t stalled = c.applied();
    card.run(kMiB / 2, 40, 1);
    c.look({card.look()}, c.applied(), t += 100);
    EXPECT_EQ(c.applied(), stalled + writebuf::kStep);
}

TEST(WriteBuffer, ASlowCardWithAnEmptyLookNowAndThenGrowsAtEveryLook) {
    // A healthy card the small cap starves, writing in large requests: every other look sees none complete.
    // It gets its 4 MB at each look all the same, so it is at 20 MB as soon as one that completes at every look.
    writebuf::Controller c;
    Disk card(5, writebuf::Kind::Removable);
    c.look({card.look()}, 0, 0);
    card.run(30 * kMiB, 1000, 1);
    c.look({card.look()}, 24 * kMiB, 1000);
    ASSERT_EQ(c.applied(), 4 * kMiB);
    int64_t t = 1000;
    bool empty = false;
    for (int64_t want = 8 * kMiB; want <= 20 * kMiB; want += 4 * kMiB) {
        card.run(empty ? 0 : kMiB, empty ? 0 : 40, 1);
        empty = !empty;
        c.look({card.look()}, c.applied(), t += 100);
        EXPECT_EQ(c.applied(), want) << t;
    }
}

TEST(WriteBuffer, InternalStorageStartsAt32AndStays32To64) {
    // A 4 GiB fill from RAM to UFS: it starts at 32 MB, and half a second of ~240 MB/s is far over
    // 32, so the shrink never bites; it stays within 32..64 MB the whole time.
    Sim sim;
    sim.add(253 << 8 | 5, writebuf::Kind::Internal, ufs());
    sim.run(3000);
    sim.writing[0] = true;
    int64_t startCap = 0;
    sim.run(4100, [&](const writebuf::Step& s) {
        if (!s.started.empty()) startCap = sim.ctl.applied();
    });
    EXPECT_EQ(startCap, 32 * kMiB);
    const size_t from = sim.caps.size();
    sim.run(4100 + 4096 * kMiB / (240 * kMiB) * 1000);
    for (size_t i = from; i < sim.caps.size(); i++) {
        EXPECT_GE(sim.caps[i], 32 * kMiB) << i;
        EXPECT_LE(sim.caps[i], 64 * kMiB) << i;
    }
    // A UFS that waits for data (busy 60 %) with the buffer full grows, to 64 at most.
    writebuf::Controller c;
    Disk data(2, writebuf::Kind::Internal);
    c.look({data.look()}, 0, 0);
    data.run(200 * kMiB, 600, 2);
    c.look({data.look()}, 32 * kMiB, 1000);
    ASSERT_TRUE(c.fast());
    for (int64_t t = 1100; t <= 3000; t += 100) {
        data.run(20 * kMiB, 60, 2);
        c.look({data.look()}, c.applied(), t);
        EXPECT_LE(c.applied(), 64 * kMiB) << t;
    }
    EXPECT_EQ(c.applied(), 64 * kMiB);
}

TEST(WriteBuffer, TheCapStaysWithin4And64) {
    writebuf::Device d(writebuf::Kind::Removable);
    writebuf::DiskStat s;
    s.sectorsWritten = s.ioTicksMs = s.inFlight = s.writesInFlight = 0;
    d.look(s, false, 0, true, 0);
    int64_t t = 0;
    // Waiting for data with the buffer full, for a long time: 64 MB and no more.
    for (int i = 0; i < 40; i++) {
        s.sectorsWritten += 2 * kMiB / 512;   // 20 MB/s
        s.ioTicksMs += 30;
        d.look(s, false, 100 * kMiB, true, t += 100);
        EXPECT_LE(d.cap(), 64 * kMiB);
        EXPECT_GE(d.cap(), 4 * kMiB);
    }
    EXPECT_EQ(d.cap(), 64 * kMiB);
    // Busy all the time and writing next to nothing (a card in a long internal stall): 4 MB, no less.
    for (int i = 0; i < 40; i++) {
        s.sectorsWritten += 8;
        s.ioTicksMs += 100;
        s.inFlight = s.writesInFlight = 1;
        d.look(s, false, 64 * kMiB, true, t += 100);
        EXPECT_GE(d.cap(), 4 * kMiB);
    }
    EXPECT_EQ(d.cap(), 4 * kMiB);
}

TEST(WriteBuffer, TheSysctlsAreWrittenOnlyWhenTheCapChanges) {
    // UFS writing steadily at 32 MB: after the first look nothing is written, look after look.
    Sim sim;
    sim.add(1, writebuf::Kind::Internal, ufs());
    sim.run(2000);
    EXPECT_EQ(sim.writes, 1);   // the first look's 32 MB
    sim.writing[0] = true;
    sim.run(30000);
    EXPECT_TRUE(sim.ctl.fast());
    EXPECT_EQ(sim.writes, 1);
    // Every write is a change: no two in a row with the same cap.
    Sim card;
    card.add(2, writebuf::Kind::Removable, fastCard());
    card.run(2000);
    card.writing[0] = true;
    int64_t last = 32 * kMiB;
    card.run(30000, [&](const writebuf::Step& s) {
        if (s.cap < 0) return;
        EXPECT_NE(s.cap, last);
        last = s.cap;
    });
}

TEST(WriteBuffer, AllWritingEndedIs32Again) {
    // The copy to the card ends: 3 s later the looks are light again and the cap is 32 MB, said
    // once, with the range used.
    Sim sim;
    sim.add(7, writebuf::Kind::Removable, fastCard());
    sim.run(2000);
    sim.writing[0] = true;
    sim.run(20000);
    EXPECT_LT(sim.ctl.applied(), 32 * kMiB);
    sim.writing[0] = false;
    int ended = 0;
    int64_t endedAt = 0, usedMin = 0, usedMax = 0, emptyAt = 0;
    sim.run(40000, [&](const writebuf::Step& s) {
        if (emptyAt == 0 && sim.queued[0] == 0) emptyAt = sim.t;
        // No device written (the card wrote its backlog): 32 MB at once, the end said once later.
        if (emptyAt != 0 && sim.t >= emptyAt + writebuf::kWrittenHoldMs + 100) EXPECT_EQ(sim.ctl.applied(), 32 * kMiB);
        if (!s.ended) return;
        ended++;
        endedAt = sim.t;
        usedMin = s.usedMin;
        usedMax = s.usedMax;
        EXPECT_EQ(s.nextMs, writebuf::kLightLookMs);
    });
    EXPECT_EQ(ended, 1);
    EXPECT_GE(endedAt, emptyAt + writebuf::kIdleBackMs);
    EXPECT_LE(endedAt, emptyAt + writebuf::kWrittenHoldMs + writebuf::kIdleBackMs + 200);
    EXPECT_EQ(usedMin, 4 * kMiB);
    EXPECT_GE(usedMax, 12 * kMiB);
    EXPECT_LE(usedMax, 24 * kMiB);
    EXPECT_EQ(sim.ctl.applied(), 32 * kMiB);
    EXPECT_FALSE(sim.ctl.fast());
    // The next copy starts from the card's start again.
    sim.writing[0] = true;
    int64_t startCap = 0;
    sim.run(42000, [&](const writebuf::Step& s) {
        if (!s.started.empty()) startCap = sim.ctl.applied();
    });
    EXPECT_EQ(startCap, 4 * kMiB);
}

TEST(WriteBuffer, LooksAreLightUntilSomethingIsWritten) {
    writebuf::Controller c;
    Disk data(1, writebuf::Kind::Internal), card(2, writebuf::Kind::Removable);
    int64_t t = 0;
    auto look = [&](int64_t dirty) { return c.look({data.look(), card.look()}, dirty, t); };
    EXPECT_EQ(look(0).nextMs, 1000);
    // A save on the card (a few KB and its fsync, busy a quarter of a second) and a database's pages:
    // under 1 MB in a second, no buffer growth. Light looks go on, nothing is written.
    t += 1000;
    card.run(16 * 1024, 250);
    data.run(256 * 1024, 20);
    writebuf::Step s = look(512 * 1024);
    EXPECT_EQ(s.nextMs, 1000);
    EXPECT_EQ(s.cap, -1);
    EXPECT_TRUE(s.started.empty());
    // Data left dirty for the kernel's expiry wakes nothing either: only the buffer's growth does.
    t += 1000;
    EXPECT_EQ(look(3 * kMiB).nextMs, 1000);
    t += 1000;
    EXPECT_EQ(look(3 * kMiB).nextMs, 1000);
    t += 1000;
    EXPECT_EQ(look(8 * kMiB).nextMs, 100);   // grew 5 MB: a writer ahead of the writeback
    EXPECT_TRUE(c.fast());
    // Nothing written after all (no device's count moves): light again kIdleBackMs later, silently.
    const int64_t woke = t;
    while (c.fast()) {
        t += 100;
        s = look(8 * kMiB);
        EXPECT_FALSE(s.ended);
        EXPECT_EQ(s.cap, -1);
    }
    EXPECT_EQ(t - woke, writebuf::kIdleBackMs);
    EXPECT_EQ(s.nextMs, 1000);
    // A device writing 1 MB or more in a second wakes them; they stay at 100 ms while it writes.
    t += 1000;
    data.run(64 * kMiB, 300, 4);
    s = look(16 * kMiB);
    EXPECT_EQ(s.nextMs, 100);
    ASSERT_EQ(s.started.size(), 1u);
    EXPECT_EQ(s.started[0], 1u);
    for (int i = 0; i < 50; i++) {
        t += 100;
        data.run(20 * kMiB, 100, 4);
        EXPECT_EQ(look(32 * kMiB).nextMs, 100) << t;
    }
}

TEST(WriteBuffer, TwoDevicesFollowTheSlowest) {
    // UFS and the card written at once (kernel 5.4: one limit): the cap is the card's, the slower
    // (the smaller cap its controller wants).
    Sim sim;
    sim.add(1, writebuf::Kind::Internal, ufs());
    sim.add(2, writebuf::Kind::Removable, slowCard());
    sim.run(2000);
    sim.writing[0] = sim.writing[1] = true;
    uint64_t slowest = 0;
    sim.run(10000, [&](const writebuf::Step& s) { slowest = s.slowest; });
    EXPECT_EQ(slowest, 2u);
    EXPECT_EQ(sim.ctl.applied(), sim.ctl.device(2)->cap());
    EXPECT_LE(sim.ctl.applied(), 8 * kMiB);   // at most half a second of the card's 12 MB/s
    EXPECT_GE(sim.ctl.device(1)->cap(), 32 * kMiB);   // UFS's own controller keeps its size
    // The card is done: within kWrittenHoldMs and a look it no longer counts, and the cap is UFS's.
    sim.writing[1] = false;
    sim.run(10000 + writebuf::kWrittenHoldMs + 500, [&](const writebuf::Step& s) { slowest = s.slowest; });
    EXPECT_EQ(slowest, 1u);
    EXPECT_EQ(sim.ctl.applied(), sim.ctl.device(1)->cap());
    EXPECT_GE(sim.ctl.applied(), 32 * kMiB);
    // The card again, after its controller started over (kIdleBackMs): it starts at 4 MB, the
    // smallest cap wanted, so the cap follows it at once.
    sim.run(sim.t + writebuf::kIdleBackMs);
    EXPECT_FALSE(sim.ctl.device(2)->started());
    EXPECT_EQ(sim.ctl.device(2)->cap(), 4 * kMiB);
    sim.writing[1] = true;
    int64_t restartCap = 0;
    sim.run(sim.t + 3000, [&](const writebuf::Step& s) {
        slowest = s.slowest;
        for (uint64_t d : s.started)
            if (d == 2) restartCap = sim.ctl.applied();
    });
    EXPECT_EQ(restartCap, 4 * kMiB);
    EXPECT_EQ(slowest, 2u);
    EXPECT_EQ(sim.ctl.applied(), sim.ctl.device(2)->cap());
    EXPECT_LE(sim.ctl.applied(), 8 * kMiB);
}

TEST(WriteBuffer, ASaveOnTheCardDoesNotHoldTheCap) {
    // UFS filling at 64 MB/s-plus, the card idle but for a game's save (16 KB and an fsync that keeps
    // it busy 250 ms) every 5 s: the card never counts as written, the cap stays UFS's.
    writebuf::Controller c;
    Disk data(1, writebuf::Kind::Internal), card(2, writebuf::Kind::Removable);
    int64_t t = 0;
    c.look({data.look(), card.look()}, 0, t);
    t = 1000;
    data.run(240 * kMiB, 1000, 8);
    c.look({data.look(), card.look()}, 32 * kMiB, t);
    ASSERT_TRUE(c.fast());
    for (; t < 30000; t += 100) {
        data.run(24 * kMiB, 100, 8);
        const bool save = t % 5000 < 300;
        card.run(save && t % 5000 == 0 ? 16 * 1024 : 0, save ? 80 : 0, save ? 1 : 0);
        const writebuf::Step s = c.look({data.look(), card.look()}, 32 * kMiB, t);
        EXPECT_TRUE(s.slowest == 0 || s.slowest == 1u) << t;
        EXPECT_FALSE(c.device(2)->written(t)) << t;
        EXPECT_GE(c.applied(), 32 * kMiB) << t;
    }
}

TEST(WriteBuffer, StorageReadHardWhileItWritesALittleDoesNotSteer) {
    // io_ticks and in_flight count reads too. A copy to the card at 8 MB/s, busy all the time; then
    // internal storage is read hard (a game or an app loading, dexopt: 60 % and then 95 % busy,
    // reads in flight) while Android writes 8 KB a look to it (logs, databases). Internal storage is
    // not being written, and the cap stays the card's: it neither follows internal storage nor grows.
    writebuf::Controller c;
    Disk data(1, writebuf::Kind::Internal), card(2, writebuf::Kind::Removable);
    int64_t t = 0;
    auto look = [&]() { return c.look({data.look(), card.look()}, c.applied(), t); };
    look();
    t = 1000;
    card.run(8 * kMiB, 1000, 4);
    look();
    while (t < 6000) {
        t += 100;
        card.run(800 * 1024, 100, 4);
        look();
    }
    ASSERT_TRUE(c.device(2)->written(t));
    EXPECT_LE(c.applied(), 8 * kMiB);   // half a second of 8 MB/s, rounded up
    for (int util : {60, 95}) {
        for (const int64_t end = t + 20000; t < end;) {
            t += 100;
            card.run(800 * 1024, 100, 4);
            data.run(8 * 1024, util, 0, 6);
            const writebuf::Step s = look();
            EXPECT_FALSE(c.device(1)->written(t)) << util << " " << t;
            EXPECT_EQ(s.slowest, 2u) << util << " " << t;
            EXPECT_EQ(c.applied(), c.device(2)->cap()) << util << " " << t;
            EXPECT_LE(c.applied(), 8 * kMiB) << util << " " << t;
        }
    }
    // Read hard and written 2 MB/s as well (an install's files next to the reads): written, but
    // the cap is still the smallest one wanted, never over the card's.
    for (const int64_t end = t + 10000; t < end;) {
        t += 100;
        card.run(800 * 1024, 100, 4);
        data.run(200 * 1024, 95, 2, 6);
        look();
        EXPECT_EQ(c.applied(), std::min(c.device(1)->cap(), c.device(2)->cap())) << t;
        EXPECT_LE(c.applied(), c.device(2)->cap()) << t;
    }
    EXPECT_TRUE(c.device(1)->written(t));
}

TEST(WriteBuffer, ACardOnlyReadAfterItsCopyIsWrittenNoMore) {
    // A copy to the card, then the card only read (a game streaming its disc image, a scan of the
    // new files), busy 95 % or 40 % with reads in flight. Writes still in flight keep a card counted
    // as written through an internal stall, but reads never do: it stops counting kWrittenHoldMs
    // after its last write, all writing ends kIdleBackMs later (32 MB, light looks), and an install
    // to internal storage meanwhile gets internal storage's cap.
    for (int util : {95, 40}) {
        writebuf::Controller c;
        Disk data(1, writebuf::Kind::Internal), card(2, writebuf::Kind::Removable);
        int64_t t = 0;
        auto look = [&](int64_t dirty) { return c.look({data.look(), card.look()}, dirty, t); };
        look(0);
        t = 1000;
        card.run(8 * kMiB, 1000, 4);
        look(4 * kMiB);
        while (t < 7000) {
            t += 100;
            card.run(800 * 1024, 100, 4);
            look(c.applied());
        }
        // An internal stall of 3 s: nothing completes, the writes stay in flight. Still written.
        for (const int64_t end = t + 3000; t < end;) {
            t += 100;
            card.run(0, 100, 4);
            look(c.applied());
            EXPECT_TRUE(c.device(2)->written(t)) << util << " " << t;
        }
        const int64_t stop = t;
        bool ended = false;
        for (; t < stop + 10000;) {
            t += 100;
            card.run(0, util, 0, 8);
            const writebuf::Step s = look(0);
            ended = ended || s.ended;
            if (t >= stop + writebuf::kWrittenHoldMs) EXPECT_FALSE(c.device(2)->written(t)) << util << " " << t;
        }
        EXPECT_TRUE(ended) << util;
        EXPECT_FALSE(c.fast()) << util;
        EXPECT_EQ(c.applied(), 32 * kMiB) << util;
        // An app install to internal storage while the card is still read: internal storage's cap.
        uint64_t slowest = 0;
        for (const int64_t end = t + 10000; t < end;) {
            t += 100;
            card.run(0, util, 0, 8);
            data.run(20 * kMiB, 100, 8);
            slowest = look(32 * kMiB).slowest;
        }
        EXPECT_EQ(slowest, 1u) << util;
        EXPECT_FALSE(c.device(2)->written(t)) << util;
        EXPECT_GE(c.applied(), 32 * kMiB) << util;
    }
}

TEST(WriteBuffer, TheStallWatchHearsABusyCard) {
    // A slow copy to the card under a 4 MB cap: less than kPendingKb dirty, yet the card is busy all
    // along (usbguard::storagePending takes it as storage still pending).
    writebuf::Controller c;
    Disk data(1, writebuf::Kind::Internal), card(2, writebuf::Kind::Removable);
    int64_t t = 0;
    c.look({data.look(), card.look()}, 0, t);
    t = 1000;
    card.run(2 * kMiB, 1000, 2);
    c.look({data.look(), card.look()}, 3 * kMiB, t);
    for (; t < 20000; t += 100) {
        card.run(200 * 1024, 100, 2);
        c.look({data.look(), card.look()}, 3 * kMiB, t);
        const std::vector<writebuf::BusyMark> marks = c.busyMarks();
        EXPECT_TRUE(writebuf::storageBusy(marks, {2}, t)) << t;
        EXPECT_TRUE(writebuf::storageBusy(marks, {}, t)) << t;   // no file known: any device
        EXPECT_FALSE(writebuf::storageBusy(marks, {1}, t)) << t; // internal storage is idle
    }
    // A card in a long internal stall: nothing completes and 5.4 counts no io_ticks, but its
    // requests stay in flight. Busy from half a second on.
    const int64_t stall = t;
    for (; t < stall + 5000; t += 100) {
        card.run(0, 0, 1);
        c.look({data.look(), card.look()}, 3 * kMiB, t);
        EXPECT_TRUE(writebuf::storageBusy(c.busyMarks(), {2}, t)) << t;
    }
    // Done: busy no more kBusyHoldMs later.
    const int64_t done = t;
    for (; t < done + 4000; t += 100) {
        card.run(0, 0, 0);
        c.look({data.look(), card.look()}, 0, t);
        EXPECT_EQ(writebuf::storageBusy(c.busyMarks(), {2}, t), t - (done - 100) < writebuf::kBusyHoldMs) << t;
    }
    // Background writes to internal storage (a database's short fsyncs) never count as busy.
    for (; t < done + 30000; t += 100) {
        data.run(t % 700 == 0 ? 64 * 1024 : 0, t % 700 == 0 ? 30 : 0, t % 1300 == 0 ? 1 : 0);
        c.look({data.look(), card.look()}, 0, t);
        EXPECT_FALSE(writebuf::storageBusy(c.busyMarks(), {1}, t)) << t;
    }
}

TEST(WriteBuffer, APartitionWhoseIoTicksStayStillUsesItsDisk) {
    // A kernel that counts io_ticks only on the whole disk: the partition writes with its own io_ticks
    // at 0, so after three such looks its disk's are read, and the card is measured busy again.
    writebuf::Controller c;
    Disk part(2, writebuf::Kind::Removable);
    writebuf::DiskStat disk;
    disk.sectorsWritten = disk.ioTicksMs = disk.inFlight = 0;
    auto look = [&](int64_t t) {
        writebuf::DeviceLook l = part.look();
        if (c.parentWanted(2)) l.parent = disk;
        return c.look({l}, 8 * kMiB, t);
    };
    look(0);
    int64_t t = 1000;
    part.run(30 * kMiB, 0, 1);
    disk.sectorsWritten += 30 * kMiB / 512;
    disk.ioTicksMs += 1000;
    look(t);   // the first of the three
    for (int i = 0; i < 2; i++) {
        EXPECT_FALSE(c.parentWanted(2));
        part.run(3 * kMiB, 0, 1);
        disk.ioTicksMs += 100;
        look(t += 100);
    }
    EXPECT_TRUE(c.parentWanted(2));
    for (int i = 0; i < 5; i++) {
        part.run(3 * kMiB, 0, 1);
        disk.ioTicksMs += 100;
        look(t += 100);
    }
    EXPECT_EQ(c.device(2)->utilPct(), 100);
    // A partition whose io_ticks move keeps its own.
    writebuf::Controller own;
    Disk p(3, writebuf::Kind::Removable);
    own.look({p.look()}, 0, 0);
    for (int64_t u = 1000; u < 3000; u += 100) {
        p.run(3 * kMiB, 100, 1);
        own.look({p.look()}, 8 * kMiB, u);
    }
    EXPECT_FALSE(own.parentWanted(3));
}

TEST(WriteBuffer, ARemovedCardIsForgotten) {
    // The card pulled during its copy: no longer listed, so no longer the slowest; UFS's cap rules.
    Sim sim;
    sim.add(1, writebuf::Kind::Internal, ufs());
    sim.add(2, writebuf::Kind::Removable, slowCard());
    sim.run(2000);
    sim.writing[0] = sim.writing[1] = true;
    sim.run(8000);
    EXPECT_LE(sim.ctl.applied(), 8 * kMiB);
    sim.disks.pop_back();
    sim.models.pop_back();
    sim.writing.pop_back();
    sim.queued.pop_back();
    sim.moved.pop_back();
    sim.run(8200);
    EXPECT_EQ(sim.ctl.device(2), nullptr);
    EXPECT_GE(sim.ctl.applied(), 32 * kMiB);
    // Put back (the same number), it starts over: a new device, measured from its first look.
    sim.add(2, writebuf::Kind::Removable, slowCard());
    sim.writing[1] = true;
    sim.run(12000);
    EXPECT_EQ(sim.ctl.applied(), sim.ctl.device(2)->cap());
    EXPECT_LE(sim.ctl.applied(), 8 * kMiB);
}

TEST(WriteBuffer, LooksFarApartMeasureNothing) {
    // A suspend between two looks: the counts moved a lot, but nothing is known about the time
    // between, so nothing wakes and nothing is scaled.
    writebuf::Controller c;
    Disk card(2, writebuf::Kind::Removable);
    c.look({card.look()}, 0, 0);
    card.run(500 * kMiB, 60000, 0);
    const writebuf::Step s = c.look({card.look()}, 0, 600000);
    EXPECT_FALSE(c.fast());
    EXPECT_EQ(s.nextMs, 1000);
    EXPECT_FALSE(c.device(2)->written(600000));
    EXPECT_FALSE(c.device(2)->busy(600000));
}
