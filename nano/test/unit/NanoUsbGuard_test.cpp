#include <gtest/gtest.h>

#include "NanoUsbGuard.h"

#include <cerrno>

#include <algorithm>
#include <utility>
#include <vector>

using namespace android;

namespace {

// Samples raw every 250 ms (usbModeTick's pace) from `from` to `to`, and returns the last state.
bool feed(usbguard::Cable& c, bool raw, bool hostLink, int64_t from, int64_t to) {
    bool on = c.on();
    for (int64_t t = from; t <= to; t += 250) on = c.update(raw, hostLink, t);
    return on;
}

constexpr int64_t kMiB = 1024 * 1024;

}  // namespace

TEST(UsbGuard, ABlipOfTheCableFlagIsNoUnplug) {
    usbguard::Cable c;
    c.reset(true, 0);
    // One sample at 0 (the charger manager typing the charger again), then back.
    EXPECT_TRUE(c.update(false, false, 250));
    EXPECT_TRUE(c.settling());
    EXPECT_TRUE(c.update(true, false, 500));
    EXPECT_FALSE(c.settling());
    // Down for less than kUnplugMs: still in.
    EXPECT_TRUE(feed(c, false, false, 750, 750 + usbguard::kUnplugMs - 250));
    EXPECT_TRUE(c.update(true, false, 750 + usbguard::kUnplugMs));
}

TEST(UsbGuard, AnUnplugCountsOnceItHolds) {
    usbguard::Cable c;
    c.reset(true, 0);
    EXPECT_TRUE(c.update(false, false, 1000));
    EXPECT_TRUE(feed(c, false, false, 1250, 1000 + usbguard::kUnplugMs - 250));
    EXPECT_FALSE(c.update(false, false, 1000 + usbguard::kUnplugMs));
    EXPECT_FALSE(c.on());
}

TEST(UsbGuard, AComputerStillOnTheLinkIsNoUnplug) {
    usbguard::Cable c;
    c.reset(true, 0);
    // The flag is down but the gadget is still configured: a charge step, not an unplug.
    EXPECT_TRUE(feed(c, false, true, 250, usbguard::kUnplugMaxMs - 250));
    // Down that long is an unplug whatever the link says (a state file that never changes).
    EXPECT_FALSE(c.update(false, true, 250 + usbguard::kUnplugMaxMs));
}

TEST(UsbGuard, APlugInCountsAfterASecond) {
    usbguard::Cable c;
    c.reset(false, 0);
    EXPECT_FALSE(c.update(true, false, 250));
    EXPECT_FALSE(feed(c, true, false, 500, 250 + usbguard::kPlugMs - 250));
    EXPECT_TRUE(c.update(true, false, 250 + usbguard::kPlugMs));
    // A blip up while out is no plug-in.
    usbguard::Cable d;
    d.reset(false, 0);
    EXPECT_FALSE(d.update(true, false, 250));
    EXPECT_FALSE(d.update(false, false, 500));
    EXPECT_FALSE(d.update(true, false, 750));
    EXPECT_FALSE(d.update(true, false, 1000));
}

TEST(UsbGuard, SamplesFarApartStartTheCountAgain) {
    usbguard::Cable c;
    c.reset(true, 0);
    EXPECT_TRUE(c.update(false, false, 250));
    // No samples while a mode was applied: the time between is not known to be "down".
    EXPECT_TRUE(c.update(false, false, 250 + usbguard::kGapMs + 1));
    EXPECT_TRUE(c.settling());
    const int64_t from = 250 + usbguard::kGapMs + 1;
    EXPECT_TRUE(feed(c, false, false, from + 250, from + usbguard::kUnplugMs - 250));
    EXPECT_FALSE(c.update(false, false, from + usbguard::kUnplugMs));
    // A clock that went back starts it again too.
    usbguard::Cable d;
    d.reset(true, 10000);
    EXPECT_TRUE(d.update(false, false, 10250));
    EXPECT_TRUE(d.update(false, false, 5000));
    EXPECT_TRUE(feed(d, false, false, 5250, 5000 + usbguard::kUnplugMs - 250));
    EXPECT_FALSE(d.update(false, false, 5000 + usbguard::kUnplugMs));
}

TEST(UsbGuard, TheWatchdogWantsTwoChecks) {
    usbguard::Watchdog w;
    EXPECT_EQ(w.check(true, true, false), usbguard::Watch::Ok);
    // The function link missing once (Android setting its functions again): wait.
    EXPECT_EQ(w.check(true, false, false), usbguard::Watch::Wait);
    EXPECT_EQ(w.check(true, true, false), usbguard::Watch::Ok);
    EXPECT_EQ(w.check(true, false, false), usbguard::Watch::Wait);
    EXPECT_EQ(w.check(true, false, false), usbguard::Watch::Apply);
    EXPECT_EQ(w.check(true, false, false), usbguard::Watch::Wait);   // counted again after an apply
    // The host process missing: the same.
    usbguard::Watchdog h;
    EXPECT_EQ(h.check(false, false, false), usbguard::Watch::Wait);
    EXPECT_EQ(h.check(true, true, false), usbguard::Watch::Ok);
    EXPECT_EQ(h.check(false, false, false), usbguard::Watch::Wait);
    EXPECT_EQ(h.check(false, false, false), usbguard::Watch::Apply);
    // A reset (a plug change, an apply) forgets a miss.
    usbguard::Watchdog r;
    EXPECT_EQ(r.check(true, false, false), usbguard::Watch::Wait);
    r.reset();
    EXPECT_EQ(r.check(true, false, false), usbguard::Watch::Wait);
}

TEST(UsbGuard, TheWatchdogLeavesAMovingTransferAlone) {
    usbguard::Watchdog w;
    // Files are moving: a sample without the link is a misread, never a reason to reset the gadget.
    for (int i = 0; i < 5; i++) EXPECT_EQ(w.check(true, false, true), usbguard::Watch::Ok) << i;
    // A host that is gone is gone, moving or not.
    EXPECT_EQ(w.check(false, false, true), usbguard::Watch::Wait);
    EXPECT_EQ(w.check(false, false, true), usbguard::Watch::Apply);
}

TEST(UsbGuard, ATransferIsActivity) {
    usbguard::Activity a;
    EXPECT_FALSE(a.update(true, 100, 0, 0));                 // the first look: nothing to compare with
    EXPECT_TRUE(a.update(true, 100, 8 * kMiB, 1000));        // 8 MiB in a second
    EXPECT_TRUE(a.update(true, 100, 16 * kMiB, 2000));
    // A pause between files: still in use for kActiveHoldMs.
    EXPECT_TRUE(a.update(true, 100, 16 * kMiB, 2000 + usbguard::kActiveHoldMs - 1));
    EXPECT_FALSE(a.update(true, 100, 16 * kMiB, 2000 + usbguard::kActiveHoldMs));
    EXPECT_FALSE(a.active());
}

TEST(UsbGuard, ASlowTransferIsActivityAndIdleBytesAreNot) {
    usbguard::Activity a;
    a.update(true, 100, 0, 0);
    // The media module's own reads (a few KiB a second) are no transfer.
    EXPECT_FALSE(a.update(true, 100, 16 * 1024, 1000));
    EXPECT_FALSE(a.update(true, 100, 32 * 1024, 2000));
    // A slow card write (300 KiB a second) is.
    EXPECT_TRUE(a.update(true, 100, 32 * 1024 + 300 * 1024, 3000));
    // Measured as a rate: 600 KiB over 3 s is below it.
    usbguard::Activity b;
    b.update(true, 100, 0, 0);
    EXPECT_FALSE(b.update(true, 100, 600 * 1024, 3000));
}

TEST(UsbGuard, ActivityEndsAtOnceWhenTheLinkGoes) {
    usbguard::Activity a;
    a.update(true, 100, 0, 0);
    EXPECT_TRUE(a.update(true, 100, 4 * kMiB, 1000));
    EXPECT_FALSE(a.update(false, 100, 4 * kMiB, 2000));   // unplugged: the wakelock goes at once
    // A link back at the next look, with the bytes still coming, is measured from the last look.
    EXPECT_TRUE(a.update(true, 100, 8 * kMiB, 3000));
}

TEST(UsbGuard, ANewHostOrNoCountStartsOver) {
    usbguard::Activity a;
    a.update(true, 100, 0, 0);
    EXPECT_TRUE(a.update(true, 100, 4 * kMiB, 1000));
    // The host restarted (its transfer died with it): its count is no delta of the old one.
    EXPECT_FALSE(a.update(true, 200, 1 * kMiB, 2000));
    EXPECT_TRUE(a.update(true, 200, 5 * kMiB, 3000));
    EXPECT_FALSE(a.update(true, 200, -1, 4000));   // unreadable (no access): never in use
    EXPECT_FALSE(a.update(true, 200, 9 * kMiB, 5000));
    EXPECT_FALSE(a.update(true, 0, 0, 6000));      // no host found
    // Looks far apart measure nothing (a suspended SoC, a stalled thread).
    usbguard::Activity b;
    b.update(true, 100, 0, 0);
    EXPECT_FALSE(b.update(true, 100, 100 * kMiB, usbguard::kActiveMaxGapMs + 1));
}

TEST(UsbGuard, TheClocksStayUpWhileMtpIsInUse) {
    EXPECT_STREQ(usbguard::screenOffClock(false, "max"), "powersave");
    EXPECT_STREQ(usbguard::screenOffClock(true, "max"), "max");
    EXPECT_STREQ(usbguard::screenOffClock(true, "stock"), "stock");
}

namespace {

// One look for the stuck-transfer watchdog, its detail read when the watchdog asks for it (as
// mtpActivityTick does).
bool look(usbguard::Stall& s, int64_t nowMs, int64_t bytes, std::vector<usbguard::OpenFile> files,
          bool pendingIo = false, bool up = true) {
    usbguard::StallLook l;
    l.up = up;
    l.bytes = bytes;
    if (up && s.needsDetail(bytes)) {
        l.detail = true;
        l.pendingIo = pendingIo;
        l.files = std::move(files);
    }
    return s.update(l, nowMs);
}

usbguard::OpenFile file(uint64_t key, int64_t size, int64_t ageMs) {
    usbguard::OpenFile f;
    f.key = key;
    f.size = size;
    f.ageMs = ageMs;
    return f;
}

// A copy to the Cube at 8 MiB a second from 0 to 5 s, then the flow stops at 6 s with the file
// (key 7) half written. Returns the host's byte count then.
int64_t copyThenStop(usbguard::Stall& s) {
    int64_t bytes = 0;
    EXPECT_FALSE(look(s, 0, bytes, {}));
    for (int64_t t = 1000; t <= 5000; t += 1000) {
        bytes += 8 * kMiB;
        EXPECT_FALSE(look(s, t, bytes, {}));
    }
    EXPECT_TRUE(s.armed());
    bytes += 100;   // the computer's last packet
    EXPECT_FALSE(look(s, 6000, bytes, {file(7, 40 * kMiB, 900), file(9, 4096, 600000)}));
    EXPECT_TRUE(s.watching());
    return bytes;
}

}  // namespace

TEST(UsbGuard, AStuckReceiveIsResetOnce) {
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    // The file stays open at the same size, nothing waits on the card, the computer is quiet.
    int64_t t = 7000;
    for (; t < 6000 + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes + 12, {file(7, 40 * kMiB, t - 5000), file(9, 4096, 600000)})) << t;
    EXPECT_TRUE(look(s, t, bytes + 12, {file(7, 40 * kMiB, t - 5000), file(9, 4096, 600000)}));
    // Once: then nothing until files move again.
    EXPECT_FALSE(s.armed());
    for (t += 1000; t < 6000 + 3 * usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes + 12, {file(7, 40 * kMiB, t - 5000)})) << t;
}

TEST(UsbGuard, AJamAfterASlowCreateIsStillWatched) {
    // Test 44, small files to the card: the flow stops while MtpServer waits in D for a create (no file
    // open, the card busy). It is no ended transfer: the next file is opened, 16 KiB of it written, and
    // the host jams. That file is the one watched, and the stall is reset.
    usbguard::Stall s;
    int64_t bytes = 0;
    EXPECT_FALSE(look(s, 0, bytes, {}));
    for (int64_t t = 1000; t <= 5000; t += 1000) EXPECT_FALSE(look(s, t, bytes += 8 * kMiB, {}));
    EXPECT_TRUE(s.armed());
    int64_t t = 6000;
    for (; t < 16000; t += 1000) {   // ten seconds of waiting for the card, nothing open
        EXPECT_FALSE(look(s, t, bytes, {file(9, 4096, 600000)}, true)) << t;
        EXPECT_TRUE(s.armed()) << t;
        EXPECT_FALSE(s.watching());
    }
    const int64_t quiet = t;   // the first look with the new file: the watch starts here
    bytes += 49 * 1024;   // the new file's first packet, below the rate that counts as moving
    EXPECT_FALSE(look(s, t, bytes, {file(21, 16372, 500), file(9, 4096, 600000)}));
    EXPECT_FALSE(look(s, t += 1000, bytes, {file(21, 16372, 1500), file(9, 4096, 600000)}));
    EXPECT_TRUE(s.watching());
    for (t += 1000; t < quiet + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes, {file(21, 16372, t - quiet + 500)})) << t;
    EXPECT_TRUE(look(s, t, bytes, {file(21, 16372, 30000)}));
    // The card busy with the last file closed, then settling: the copy ended, nothing is watched.
    usbguard::Stall e;
    int64_t b = 0;
    look(e, 0, b, {});
    for (int64_t u = 1000; u <= 5000; u += 1000) look(e, u, b += 8 * kMiB, {});
    for (int64_t u = 6000; u < 12000; u += 1000) EXPECT_FALSE(look(e, u, b, {file(9, 4096, 600000)}, true)) << u;
    EXPECT_FALSE(look(e, 12000, b, {file(9, 4096, 600000)}, false));
    EXPECT_FALSE(e.armed());
    for (int64_t u = 13000; u < 120000; u += 1000) EXPECT_FALSE(look(e, u, b, {file(9, 4096, 600000)})) << u;
}

TEST(UsbGuard, ASlowCardIsNoStall) {
    usbguard::Stall s;
    int64_t bytes = copyThenStop(s);
    // The card still taking what was sent (a thread in D, or the kernel writing back): a minute of it.
    int64_t t = 7000;
    for (; t <= 67000; t += 1000) EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}, true)) << t;
    // Then a byte of the file every 20 s: still progress.
    int64_t size = 40 * kMiB;
    for (int i = 0; i < 6; i++) {
        for (int64_t end = t + 20000; t < end; t += 1000) EXPECT_FALSE(look(s, t, bytes, {file(7, size, 1000)})) << t;
        size++;
    }
    EXPECT_TRUE(s.watching());
    // Slow traffic from the computer (100 KiB a second) is no stall either, and needs no detail.
    usbguard::Stall slow;
    bytes = copyThenStop(slow);
    for (t = 7000; t <= 7000 + 3 * usbguard::kStallMs; t += 1000) {
        bytes += 100 * 1024;
        EXPECT_FALSE(slow.needsDetail(bytes));
        EXPECT_FALSE(look(slow, t, bytes, {file(7, 40 * kMiB, 60000)})) << t;
    }
}

TEST(UsbGuard, ACardThrottledCopyIsNotToldAsStopped) {
    // Test 48: GBs to the nearly full card at 6.6 MB/s, about 950 MB dirty. The card throttles the
    // writer (balance_dirty_pages): the host's threads move 8 MiB, then sit a second or more in write()
    // with nothing counted. Each pause is a watch (the Cube kept awake), but nothing stopped: a thread
    // waits on the card or the file grows. No reset and no "stopped" or "busy" notice, for 5 minutes.
    usbguard::Stall s;
    int64_t bytes = 0;
    EXPECT_FALSE(look(s, 0, bytes, {}));
    for (int64_t t = 1000; t <= 5000; t += 1000) EXPECT_FALSE(look(s, t, bytes += 8 * kMiB, {}));
    EXPECT_TRUE(s.armed());
    int64_t t = 5000, size = 40 * kMiB;
    int watches = 0, pauses = 0;
    while (t < 5000 + 300000) {
        EXPECT_FALSE(look(s, t += 1000, bytes += 8 * kMiB, {})) << t;   // the write() returned
        EXPECT_FALSE(s.takeStopNotice()) << t;
        EXPECT_FALSE(s.takeBusyNotice()) << t;
        size += 8 * kMiB;
        // Then 1 to 3 quiet looks; every 15th pause is 40 s long (the card's long stalls of device
        // evidence 2) with only the kernel's writeback to show for it.
        const int quiet = ++pauses % 15 == 0 ? 40 : 1 + pauses % 3;
        for (int i = 0; i < quiet; i++) {
            const bool wasWatching = s.watching();
            const bool cardBusy = quiet > 3 || i % 2 == 0;
            if (!cardBusy) size += 4096;   // a page of the file copied in, inside the long write()
            EXPECT_FALSE(look(s, t += 1000, bytes, {file(7, size, 200), file(9, 4096, 600000)}, cardBusy)) << t;
            EXPECT_FALSE(s.takeStopNotice()) << t;
            EXPECT_FALSE(s.takeBusyNotice()) << t;
            if (s.watching() && !wasWatching) watches++;
        }
    }
    EXPECT_TRUE(s.armed());
    EXPECT_EQ(watches, pauses);   // each pause logged "stopped" before
    EXPECT_GT(pauses, 40);
}

TEST(UsbGuard, AStopIsToldOnce) {
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);   // the watch starts at 6 s
    const int64_t quiet = 6000;
    EXPECT_FALSE(s.takeStopNotice());
    int notices = 0;
    int64_t t = 7000;
    // The file stays the same size, the card idle, the computer quiet: told kStallNoticeMs in.
    for (; t <= 14000; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) << t;
        const bool n = s.takeStopNotice();
        if (n) EXPECT_EQ(t, quiet + usbguard::kStallNoticeMs);
        notices += n;
    }
    EXPECT_EQ(notices, 1);
    // The card's writeback flickers once (another app's write): the count starts again, but it is
    // the same stop, not told again.
    EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}, true));
    notices += s.takeStopNotice();
    const int64_t flicker = t;
    bool reset = false;
    for (t += 1000; t <= flicker + usbguard::kStallMs && !reset; t += 1000) {
        reset = look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)});
        notices += s.takeStopNotice();
        EXPECT_EQ(reset, t == flicker + usbguard::kStallMs) << t;
    }
    EXPECT_TRUE(reset);
    EXPECT_EQ(notices, 1);
    EXPECT_FALSE(s.watching());
    EXPECT_FALSE(s.takeStopNotice());
    EXPECT_FALSE(s.takeBusyNotice());   // the card was idle: only the stop was told
}

TEST(UsbGuard, AStopAfterABigBacklogIsToldWhenTheCardIsDone) {
    // The computer stops while the card still has a big backlog to write (950 MB at card speed is
    // about 2.5 minutes): no stop is told or reset until the card goes idle, then the notice 5 s
    // later and the reset 25 s later. Meanwhile, a minute into the watch, that the card is still busy.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);   // the watch starts at 6 s
    int64_t t = 7000, busyAt = 0;
    for (; t <= 156000; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}, true)) << t;
        EXPECT_FALSE(s.takeStopNotice()) << t;
        if (s.takeBusyNotice()) {
            EXPECT_EQ(busyAt, 0) << t;
            busyAt = t;
        }
    }
    EXPECT_EQ(busyAt, 6000 + usbguard::kStallBusyNoticeMs);
    const int64_t idle = t - 1000;   // the last look with the card busy
    int64_t noticeAt = 0, resetAt = 0;
    for (; t <= idle + 2 * usbguard::kStallMs && !resetAt; t += 1000) {
        if (look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) resetAt = t;
        if (s.takeStopNotice()) {
            EXPECT_EQ(noticeAt, 0) << t;
            noticeAt = t;
        }
    }
    EXPECT_EQ(noticeAt, idle + usbguard::kStallNoticeMs);
    EXPECT_EQ(resetAt, idle + usbguard::kStallMs);
}

TEST(UsbGuard, AStopTheCardKeepsBusyIsToldOnceAsBusy) {
    // The computer stops, and the card never goes idle: a hung card with MtpServer in D, or another
    // writer keeping the system-wide writeback over kPendingKb. Never told as stopped, never reset,
    // but the watch keeps the Cube awake for as long as it lasts: told once, a minute in, that the
    // file is half received and the card still busy, so the log says why.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);   // the watch starts at 6 s
    int64_t busyAt = 0;
    for (int64_t t = 7000; t <= 6000 + 10 * 60000; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}, true)) << t;
        EXPECT_FALSE(s.takeStopNotice()) << t;
        if (s.takeBusyNotice()) {
            EXPECT_EQ(busyAt, 0) << t;
            busyAt = t;
        }
        EXPECT_TRUE(s.watching()) << t;
    }
    EXPECT_EQ(busyAt, 6000 + usbguard::kStallBusyNoticeMs);
    // A copy the card crawls through: the file grows a page every 30 s, the card busy between. It
    // is moving, so no "busy" notice however long it lasts.
    usbguard::Stall crawl;
    int64_t size = 40 * kMiB;
    const int64_t b = copyThenStop(crawl);
    for (int64_t t = 7000; t <= 6000 + 10 * 60000; t += 1000) {
        if (t % 30000 == 0) size += 4096;
        EXPECT_FALSE(look(crawl, t, b, {file(7, size, 200)}, true)) << t;
        EXPECT_FALSE(crawl.takeStopNotice()) << t;
        EXPECT_FALSE(crawl.takeBusyNotice()) << t;
        EXPECT_TRUE(crawl.watching()) << t;
    }
}

TEST(UsbGuard, ASlowCopyUnderASmallWriteBufferIsNoStall) {
    // The write buffer scaled down to 4 MB for a slow card (NanoWriteBuffer.h): the kernel's backlog
    // stays under kPendingKb, and MTP's thread is not in D at the looks (it waits between them), yet
    // the card works through what it took all along: busy at the write buffer's looks. The file
    // grows a page every 40 s, slower than kStallMs. Never told as stopped, never reset.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    int64_t size = 40 * kMiB;
    for (int64_t t = 7000; t <= 6000 + 5 * 60000; t += 1000) {
        if (t % 40000 == 0) size += 4096;
        const bool pending = usbguard::storagePending(false, 2000, true);
        EXPECT_FALSE(look(s, t, bytes, {file(7, size, 200)}, pending)) << t;
        EXPECT_FALSE(s.takeStopNotice()) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    // Without the card's own busy, the small backlog alone said idle: told as stopped and reset,
    // though the card was still writing.
    usbguard::Stall before;
    const int64_t b = copyThenStop(before);
    size = 40 * kMiB;
    bool reset = false, told = false;
    for (int64_t t = 7000; t <= 6000 + 5 * 60000 && !reset; t += 1000) {
        if (t % 40000 == 0) size += 4096;
        reset = look(before, t, b, {file(7, size, 200)}, usbguard::storagePending(false, 2000, false));
        told = told || before.takeStopNotice();
    }
    EXPECT_TRUE(told);
    EXPECT_TRUE(reset);
    // What counts as pending: an MTP thread in D, kPendingKb or more to write back, or the storage busy.
    EXPECT_TRUE(usbguard::storagePending(true, 0, false));
    EXPECT_TRUE(usbguard::storagePending(false, usbguard::kPendingKb, false));
    EXPECT_FALSE(usbguard::storagePending(false, usbguard::kPendingKb - 1, false));
    EXPECT_FALSE(usbguard::storagePending(false, -1, false));
    EXPECT_TRUE(usbguard::storagePending(false, -1, true));
}

TEST(UsbGuard, AStopIsResetThoughOtherStorageIsBusy) {
    // A copy to the card (device 2) stops for good, while internal storage (device 1) is busy all
    // along (an app update, a game's shader cache, dex2oat). The storage busy the stall watch asks
    // about is the copy's own (Stall::copyDevs): the watched file's card, however long ago the file
    // was last written. Internal storage's writes do not hold the reset off.
    auto onDev = [](usbguard::OpenFile f, uint64_t dev) {
        f.dev = dev;
        return f;
    };
    // writebuf::storageBusy with only internal storage busy: a listed device, or any with none listed.
    auto internalBusy = [](const std::vector<uint64_t>& devs) {
        return devs.empty() || std::find(devs.begin(), devs.end(), 1u) != devs.end();
    };
    // An update's writes to internal storage with the buffer scaled up for it: 24 MB to write back.
    constexpr int64_t kInternalBacklogKb = 24 * 1024;
    usbguard::Stall s;
    int64_t bytes = 0;
    EXPECT_FALSE(look(s, 0, bytes, {}));
    for (int64_t t = 1000; t <= 5000; t += 1000) EXPECT_FALSE(look(s, t, bytes += 8 * kMiB, {})) << t;
    bytes += 100;
    auto files = [&](int64_t t) {
        return std::vector<usbguard::OpenFile>{onDev(file(7, 40 * kMiB, t - 5100), 2),
                                               onDev(file(9, 4096, 600000), 1)};   // another app's, all along
    };
    // The first quiet look: no watch yet, so the devices of the files written lately (what it watches).
    EXPECT_EQ(s.copyDevs(files(6000)), std::vector<uint64_t>{2});
    EXPECT_FALSE(look(s, 6000, bytes, files(6000), internalBusy(s.copyDevs(files(6000)))));
    ASSERT_TRUE(s.watching());
    int64_t t = 7000;
    bool aged = false;
    for (; t < 6000 + usbguard::kStallMs; t += 1000) {
        const std::vector<usbguard::OpenFile> f = files(t);
        EXPECT_EQ(s.copyDevs(f), std::vector<uint64_t>{2}) << t;
        // By the files' age alone no device was left 15 s in, and then any storage counted.
        aged = aged || f[0].ageMs > usbguard::kStallFreshMs;
        // Internal storage's writes keep the whole system's backlog over kPendingKb all along.
        const bool pending = usbguard::storagePending(false, kInternalBacklogKb, internalBusy(s.copyDevs(f)),
                                                      !s.copyDevs(f).empty());
        EXPECT_FALSE(pending) << t;
        EXPECT_FALSE(look(s, t, bytes, f, pending)) << t;
    }
    EXPECT_TRUE(aged);
    EXPECT_TRUE(look(s, t, bytes, files(t),
                     usbguard::storagePending(false, kInternalBacklogKb, internalBusy(s.copyDevs(files(t))),
                                              !s.copyDevs(files(t)).empty())));
    // No file known (a create in flight): no device, so any storage device's busy keeps the watch
    // armed for the next file; nothing half received, so nothing is reset either way.
    // The whole system's backlog counts only then: internal storage's writes keep it over kPendingKb.
    EXPECT_FALSE(usbguard::storagePending(false, kInternalBacklogKb, false, true));
    EXPECT_TRUE(usbguard::storagePending(false, kInternalBacklogKb, false, false));
    usbguard::Stall n;
    EXPECT_TRUE(n.copyDevs({}).empty());
    EXPECT_TRUE(n.copyDevs({onDev(file(9, 4096, 600000), 1)}).empty());
}

TEST(UsbGuard, AFinishedCopyIsNoStall) {
    // The file closed when the copy ended: nothing is reset, however long the cable stays in.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    EXPECT_FALSE(look(s, 7000, bytes, {file(9, 4096, 600000)}));
    EXPECT_FALSE(s.armed());
    for (int64_t t = 8000; t < 120000; t += 1000) EXPECT_FALSE(look(s, t, bytes, {file(9, 4096, 600000)})) << t;
    // A copy from the Cube to the computer: no file written lately when it stopped. Another app's
    // file open for writing all along (an emulator's save) is not the transfer.
    usbguard::Stall r;
    int64_t b = 0;
    look(r, 0, b, {});
    for (int64_t t = 1000; t <= 5000; t += 1000) look(r, t, b += 8 * kMiB, {});
    EXPECT_FALSE(look(r, 6000, b, {file(9, 4096, 600000)}));
    EXPECT_FALSE(r.armed());
    for (int64_t t = 7000; t < 120000; t += 1000) EXPECT_FALSE(look(r, t, b, {file(9, 4096, 600000)})) << t;
    // Nothing moved since the plug-in: never armed.
    usbguard::Stall n;
    for (int64_t t = 0; t < 120000; t += 1000) EXPECT_FALSE(look(n, t, 1000, {file(7, 10, 0)})) << t;
}

TEST(UsbGuard, AStallNeedsTheLinkAndOneHost) {
    // Unplugged (or the link down) mid-stall: nothing to reset.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    EXPECT_FALSE(look(s, 7000, bytes, {file(7, 40 * kMiB, 2000)}, false, false));
    EXPECT_FALSE(s.armed());
    for (int64_t t = 8000; t < 60000; t += 1000) EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, 2000)})) << t;
    // The host restarted (its count starts again): its transfer died with it.
    usbguard::Stall h;
    copyThenStop(h);
    EXPECT_FALSE(look(h, 7000, 5 * kMiB, {file(7, 40 * kMiB, 2000)}));
    EXPECT_FALSE(h.armed());
    // Looks far apart: nothing is known about the time between, so files must move again first.
    usbguard::Stall g;
    const int64_t gb = copyThenStop(g);
    EXPECT_FALSE(look(g, 7000 + usbguard::kActiveMaxGapMs + 1, gb, {file(7, 40 * kMiB, 2000)}));
    EXPECT_FALSE(g.watching());
    EXPECT_FALSE(g.armed());
}

TEST(UsbGuard, AResetIsNotRepeatedSoon) {
    usbguard::Stall s;
    int64_t bytes = copyThenStop(s);
    int64_t t = 7000;
    while (!look(s, t, bytes, {file(7, 40 * kMiB, 1000)}) && t < 60000) t += 1000;
    const int64_t resetAt = t;
    EXPECT_LT(resetAt, 60000);
    // The copy goes on, and stops again: not reset within kStallRetryMs, reset after it.
    auto again = [&](bool expectReset) {
        for (int i = 0; i < 3; i++) look(s, t += 1000, bytes += 8 * kMiB, {});
        look(s, t += 1000, bytes, {file(8, 1 * kMiB, 500)});
        bool reset = false;
        for (int i = 0; i < 40 && !reset; i++) reset = look(s, t += 1000, bytes, {file(8, 1 * kMiB, 500)});
        EXPECT_EQ(reset, expectReset) << t;
    };
    again(false);
    while (t < resetAt + usbguard::kStallRetryMs) t += 1000;
    again(true);
}

TEST(UsbGuard, TheCubeStaysAwakeThroughAStallToItsReset) {
    // mtpActivityTick's looks, once a second: Activity and Stall on the same counts. A copy to the
    // Cube at 8 MiB a second, then the flow stops with the file half written and stays stuck.
    usbguard::Activity a;
    usbguard::Stall s;
    int64_t bytes = 0;
    a.update(true, 100, bytes, 0);
    look(s, 0, bytes, {});
    for (int64_t t = 1000; t <= 5000; t += 1000) {
        bytes += 8 * kMiB;
        EXPECT_TRUE(usbguard::mtpInUse(a.update(true, 100, bytes, t), s.watching())) << t;
        look(s, t, bytes, {});
    }
    bool activityLapsed = false, reset = false;
    int64_t t = 6000;
    for (; t <= 5000 + 3 * usbguard::kStallMs && !reset; t += 1000) {
        const bool active = a.update(true, 100, bytes, t);
        reset = look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)});
        if (!active && s.watching()) activityLapsed = true;
        // Held up to the reset: Activity alone ends kActiveHoldMs after the flow, before kStallMs.
        if (!reset) {
            EXPECT_TRUE(usbguard::mtpInUse(active, s.watching())) << t;
        }
    }
    EXPECT_TRUE(reset);
    EXPECT_TRUE(activityLapsed);
    static_assert(usbguard::kActiveHoldMs < usbguard::kStallMs, "the watch is what holds the Cube up");
    // After the reset nothing holds it: the files moved long ago, and the watch is over.
    EXPECT_FALSE(usbguard::mtpInUse(a.update(true, 100, bytes, t), s.watching()));
    // A copy that ends (the file closed) is not held past Activity.
    usbguard::Stall e;
    const int64_t eb = copyThenStop(e);
    look(e, 7000, eb, {});
    EXPECT_FALSE(e.watching());
    EXPECT_FALSE(usbguard::mtpInUse(false, e.watching()));
}

TEST(UsbGuard, MtpsThreadsAreReadOnlyNearALink) {
    EXPECT_TRUE(usbguard::readMtpThreads(true, 0, 1000));
    EXPECT_FALSE(usbguard::readMtpThreads(false, 0, 1000));   // never up since Nano started
    // The link gone for a moment: still read, so a link back is measured over the whole time.
    EXPECT_TRUE(usbguard::readMtpThreads(false, 50000, 50000 + usbguard::kLinkGraceMs - 1));
    // Gone longer (the cable out): not read any more.
    EXPECT_FALSE(usbguard::readMtpThreads(false, 50000, 50000 + usbguard::kLinkGraceMs));
    EXPECT_FALSE(usbguard::readMtpThreads(false, 50000, 50000 + 3600000));
    EXPECT_FALSE(usbguard::readMtpThreads(false, 50000, 40000));   // a clock that went back
}

TEST(UsbGuard, CardScansWaitWhileAComputerWrites) {
    usbguard::Writing w;
    EXPECT_FALSE(w.update(true, 100, 0, false, 0));
    EXPECT_TRUE(w.update(true, 100, 8 * kMiB, false, 1000));      // 8 MiB written in a second
    // Held for kWriteHoldMs after the last write.
    EXPECT_TRUE(w.update(true, 100, 8 * kMiB, false, 1000 + usbguard::kWriteHoldMs - 1));
    EXPECT_FALSE(w.update(true, 100, 8 * kMiB, false, 1000 + usbguard::kWriteHoldMs));
    // A file half received keeps it, however long (until the watchdog resets it, or it closes).
    usbguard::Writing r;
    r.update(true, 100, 0, false, 0);
    EXPECT_TRUE(r.update(true, 100, 4 * kMiB, false, 1000));
    for (int64_t t = 2000; t <= 120000; t += 1000) EXPECT_TRUE(r.update(true, 100, 4 * kMiB, true, t)) << t;
    // Closed: the scans still wait kWriteHoldMs from there.
    EXPECT_TRUE(r.update(true, 100, 4 * kMiB, false, 120000 + usbguard::kWriteHoldMs - 1));
    EXPECT_FALSE(r.update(true, 100, 4 * kMiB, false, 120000 + usbguard::kWriteHoldMs));
    // Receiving alone, with nothing written, never starts it; nor does an unplug keep it.
    usbguard::Writing n;
    n.update(true, 100, 0, false, 0);
    EXPECT_FALSE(n.update(true, 100, 16 * 1024, true, 1000));
    EXPECT_TRUE(n.update(true, 100, 4 * kMiB, false, 2000));
    EXPECT_FALSE(n.update(false, 100, 4 * kMiB, true, 3000));
    // A new host or no count: not writing.
    EXPECT_FALSE(n.update(true, 200, 9 * kMiB, false, 4000));
    EXPECT_FALSE(n.update(true, 200, -1, false, 5000));
}

namespace {

usbguard::ThreadIo threadIo(int tid, const char* comm, int64_t rchar, int64_t wchar) {
    usbguard::ThreadIo t;
    t.tid = tid;
    t.comm = comm;
    t.rchar = rchar;
    t.wchar = wchar;
    return t;
}

}  // namespace

TEST(UsbGuard, OnlyMtpsThreadsCount) {
    EXPECT_TRUE(usbguard::isMtpThread("MtpServer"));
    EXPECT_TRUE(usbguard::isMtpThread("AsyncIO work"));
    EXPECT_TRUE(usbguard::isMtpThread("MtpUsbRd"));   // the compat handle's USB reads (build 45)
    EXPECT_FALSE(usbguard::isMtpThread("MtpEp0"));   // the control endpoint: a few bytes, no data
    EXPECT_FALSE(usbguard::isMtpThread("FuseDaemonThrea"));   // the FUSE daemon (its name cut at 15)
    EXPECT_FALSE(usbguard::isMtpThread("binder:1234_2"));
    EXPECT_FALSE(usbguard::isMtpThread(""));
    EXPECT_FALSE(usbguard::isMtpThread(nullptr));
    // A copy to the Cube: the AsyncIO worker of each file writes it, then ends with the file.
    usbguard::MtpCount c;
    EXPECT_EQ(c.moved(), -1);
    c.update(100, true, {threadIo(101, "MtpServer", 5000, 300)});
    EXPECT_EQ(c.moved(), 0);   // measured from the first look on
    c.update(100, true, {threadIo(101, "MtpServer", 5100, 300), threadIo(140, "AsyncIO work", 0, 6 * kMiB)});
    EXPECT_EQ(c.moved(), 100 + 6 * kMiB);
    EXPECT_EQ(c.written(), 6 * kMiB);
    c.update(100, true, {threadIo(101, "MtpServer", 5200, 300), threadIo(140, "AsyncIO work", 0, 14 * kMiB)});
    EXPECT_EQ(c.written(), 14 * kMiB);
    // The first file done (its worker gone), the next one's worker: the totals keep growing.
    c.update(100, true, {threadIo(101, "MtpServer", 5300, 300), threadIo(141, "AsyncIO work", 0, 2 * kMiB)});
    EXPECT_EQ(c.written(), 16 * kMiB);
    EXPECT_EQ(c.moved(), 300 + 16 * kMiB);
    // An id used again by a new worker (lower counts): all of its counts.
    c.update(100, true, {threadIo(101, "MtpServer", 5300, 300), threadIo(141, "AsyncIO work", 0, kMiB)});
    EXPECT_EQ(c.written(), 17 * kMiB);
    // A new host starts again; an unreadable task list says nothing.
    c.update(200, true, {threadIo(201, "MtpServer", 9 * kMiB, 0)});
    EXPECT_EQ(c.moved(), 0);
    c.update(200, false, {});
    EXPECT_EQ(c.moved(), -1);
    EXPECT_EQ(c.written(), -1);
    c.update(0, true, {});
    EXPECT_EQ(c.moved(), -1);
}

// Linux's umtprd (mtp_plan.md 4.6, OA-81): its io_thread moves the data, its other threads a few
// bytes; the same Activity rule then says when files move.
TEST(UsbGuard, TheResponderCountsItsIoThreadOnly) {
    EXPECT_TRUE(usbguard::isResponderThread("io_thread"));
    EXPECT_FALSE(usbguard::isResponderThread("umtprd"));          // ep0
    EXPECT_FALSE(usbguard::isResponderThread("msgqueue_thread"));  // the session's mount: messages
    EXPECT_FALSE(usbguard::isResponderThread("inotify_thread"));
    EXPECT_FALSE(usbguard::isResponderThread("MtpServer"));        // Android's names are not umtprd's
    EXPECT_FALSE(usbguard::isResponderThread(""));
    EXPECT_FALSE(usbguard::isResponderThread(nullptr));
    usbguard::MtpCount c(usbguard::isResponderThread);
    usbguard::Activity a;
    c.update(300, true, {threadIo(300, "umtprd", 10, 10), threadIo(301, "io_thread", 4096, 4096),
                         threadIo(302, "msgqueue_thread", 64, 0)});
    EXPECT_EQ(c.moved(), 0);
    EXPECT_FALSE(a.update(true, 300, c.moved(), 0));
    // A copy to the handheld: the endpoint reads and the file writes, a MiB a second each.
    c.update(300, true, {threadIo(300, "umtprd", 20, 20), threadIo(301, "io_thread", 4096 + kMiB, 4096 + kMiB),
                         threadIo(302, "msgqueue_thread", 128, 0)});
    EXPECT_EQ(c.moved(), 2 * kMiB);
    EXPECT_EQ(c.written(), kMiB);
    EXPECT_TRUE(a.update(true, 300, c.moved(), 1000));
    // Android's names count nothing here.
    usbguard::MtpCount d(usbguard::isResponderThread);
    d.update(300, true, {threadIo(310, "AsyncIO work", 0, 0)});
    d.update(300, true, {threadIo(310, "AsyncIO work", 0, 8 * kMiB)});
    EXPECT_EQ(d.moved(), 0);
}

// Counts the kernel refuses (umtprd under another user than Nano, or not dumpable) are not "idle":
// the idle sleep waits while that responder is connected, and no longer.
TEST(UsbGuard, AResponderWhoseCountsAreRefusedIsInUseWhileConnected) {
    EXPECT_TRUE(usbguard::countsRefused(EACCES));
    EXPECT_TRUE(usbguard::countsRefused(EPERM));
    EXPECT_FALSE(usbguard::countsRefused(ENOENT));   // the thread ended meanwhile
    EXPECT_FALSE(usbguard::countsRefused(ESRCH));
    EXPECT_FALSE(usbguard::countsRefused(0));
    // What mtpResponderLook does with a refusal: the counts are not read, so nothing moved...
    usbguard::MtpCount c(usbguard::isResponderThread);
    usbguard::Activity a;
    c.update(300, false, {});
    const bool active = a.update(true, 300, c.moved(), 0);
    EXPECT_FALSE(active);
    // ...and the rule keeps the device awake all the same, until the computer is gone.
    EXPECT_TRUE(usbguard::responderInUse(true, true, active));
    EXPECT_FALSE(usbguard::responderInUse(false, true, false));
    // Counts that can be read decide by themselves.
    EXPECT_FALSE(usbguard::responderInUse(true, false, false));
    EXPECT_TRUE(usbguard::responderInUse(true, false, true));
    EXPECT_TRUE(usbguard::responderInUse(false, false, true));   // Activity's hold after the link went
}

TEST(UsbGuard, AppsStorageTrafficIsNoTransfer) {
    // The MTP host's process is also the FUSE daemon: an app loading ROMs at 20 MiB/s through it,
    // with File Transfer up, neither keeps the Cube awake, nor holds the card scans, nor arms the
    // stuck-transfer reset, even with an app's file kept open at the same size afterwards.
    usbguard::MtpCount c;
    usbguard::Activity a;
    usbguard::Stall s;
    usbguard::Writing w;
    int64_t fuse = 0;
    for (int64_t t = 0; t <= 60000; t += 1000) {
        fuse += 20 * kMiB;
        c.update(100, true, {threadIo(101, "MtpServer", 5000, 300), threadIo(120, "FuseDaemonThrea", fuse, fuse / 4)});
        EXPECT_EQ(c.moved(), 0) << t;
        EXPECT_FALSE(a.update(true, 100, c.moved(), t)) << t;
        EXPECT_FALSE(w.update(true, 100, c.written(), false, t)) << t;
        usbguard::StallLook l;
        l.up = true;
        l.bytes = c.moved();
        if (s.needsDetail(l.bytes)) {
            l.detail = true;
            l.files = {file(30, 4096, 500)};
        }
        EXPECT_FALSE(s.update(l, t)) << t;
        EXPECT_FALSE(s.armed()) << t;
    }
    // The same through MTP's own worker is a transfer.
    c.update(100, true, {threadIo(101, "MtpServer", 5000, 300), threadIo(150, "AsyncIO work", 0, 8 * kMiB)});
    EXPECT_TRUE(a.update(true, 100, c.moved(), 61000));
    EXPECT_TRUE(w.update(true, 100, c.written(), false, 61000));
}

TEST(UsbGuard, ReadsTheProcFiles) {
    EXPECT_EQ(usbguard::statState("1234 (MtpServer) S 1 1234 0 0"), 'S');
    EXPECT_EQ(usbguard::statState("1235 (fuse) daemon) D 1 1235"), 'D');   // a bracket in the name
    EXPECT_EQ(usbguard::statState("garbled"), 0);
    EXPECT_EQ(usbguard::statState(nullptr), 0);
    const char* meminfo = "MemTotal:        3870000 kB\nDirty:              20 kB\nWriteback:           4 kB\n"
                          "WritebackTmp:      999 kB\n";
    EXPECT_EQ(usbguard::meminfoPendingKb(meminfo), 24);
    EXPECT_EQ(usbguard::meminfoPendingKb("Dirty: 70000 kB\n"), 70000);
    EXPECT_EQ(usbguard::meminfoPendingKb("MemTotal: 1 kB\n"), -1);
    EXPECT_TRUE(usbguard::isStoragePath("/mnt/media_rw/1234-ABCD/Android Games/Bully.apk"));
    EXPECT_TRUE(usbguard::isStoragePath("/data/media/0/Download/a.zip"));
    EXPECT_TRUE(usbguard::isStoragePath("/mnt/pass_through/0/emulated/0/a.zip"));
    // The media module's own names: /storage is below FUSE in its mount namespace.
    EXPECT_TRUE(usbguard::isStoragePath("/storage/1234-ABCD/a.apk"));
    EXPECT_TRUE(usbguard::isStoragePath("/storage/emulated/0/Download/a.zip"));
    // The FUSE mount (a stat could wait on the stuck host), the host's own databases, and the rest: never.
    EXPECT_FALSE(usbguard::isStoragePath("/mnt/user/0/emulated/0/a.zip"));
    EXPECT_FALSE(usbguard::isStoragePath("/storagex/a.zip"));
    EXPECT_FALSE(usbguard::isStoragePath("/data/user/0/com.android.providers.media.module/databases/external.db"));
    EXPECT_FALSE(usbguard::isStoragePath("socket:[1234]"));
}

namespace {

usbguard::HostCandidate candidate(int pid, const char* name, bool endpoints) {
    usbguard::HostCandidate c;
    c.pid = pid;
    c.name = name;
    c.endpoints = endpoints;
    return c;
}

}  // namespace

TEST(UsbGuard, TheMtpHostHasTheEndpointsOpen) {
    // FunctionFS's data endpoints and the kernel MTP function's device are MtpServer's.
    EXPECT_TRUE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep1"));
    EXPECT_TRUE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep2"));
    EXPECT_TRUE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep3"));
    EXPECT_TRUE(usbguard::isMtpEndpoint("/dev/mtp_usb"));
    // ep0 is the control endpoint, which system_server keeps open too; adb's and PTP's are not MTP.
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep0"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/usb-ffs/adb/ep1"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/usb-ffs/ptp/ep1"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/usb-ffs/mtp/ep1 (deleted)"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/dev/mtp_usb2"));
    EXPECT_FALSE(usbguard::isMtpEndpoint("/storage/emulated/0/a.zip"));
    EXPECT_FALSE(usbguard::isMtpEndpoint(""));
    EXPECT_FALSE(usbguard::isMtpEndpoint(nullptr));
    // The names as /proc/<pid>/cmdline has them on the Cube: another spelling would find no host by name.
    const char* const kApp = "android.process.media";
    const char* const kModule = "com.android.providers.media.module";
    // The RG Cube in test 43: the module runs (the FUSE daemon) without the endpoints, MtpServer runs
    // in android.process.media with them open. Its process is the host, whatever the order.
    EXPECT_EQ(usbguard::pickMtpHost({candidate(1909, kModule, false),
                                     candidate(2172, kApp, true)}), 2172);
    EXPECT_EQ(usbguard::pickMtpHost({candidate(2172, kApp, true),
                                     candidate(1909, kModule, false)}), 2172);
    // A build whose module runs MtpServer: the module.
    EXPECT_EQ(usbguard::pickMtpHost({candidate(2172, kApp, false),
                                     candidate(1909, kModule, true)}), 1909);
    // Before MtpServer opens them: android.process.media, else the module.
    EXPECT_EQ(usbguard::pickMtpHost({candidate(1909, kModule, false),
                                     candidate(2172, kApp, false)}), 2172);
    EXPECT_EQ(usbguard::pickMtpHost({candidate(1909, kModule, false)}), 1909);
    // A process of another name counts only with the endpoints open (another device's MTP app).
    EXPECT_EQ(usbguard::pickMtpHost({candidate(2172, kApp, false),
                                     candidate(3001, "com.vendor.mtp", true)}), 3001);
    EXPECT_EQ(usbguard::pickMtpHost({candidate(3001, "system_server", false)}), 0);
    EXPECT_EQ(usbguard::pickMtpHost({}), 0);
    EXPECT_EQ(usbguard::pickMtpHost({candidate(0, kApp, true)}), 0);
}

// PR 160's review: the watchdog searched all of /proc on the render thread every 3 s.
TEST(UsbGuard, TheWatchdogKeepsTheHostItKnows) {
    EXPECT_FALSE(usbguard::watchSearchDue(true, true, 3000));
    EXPECT_FALSE(usbguard::watchSearchDue(true, true, usbguard::kHostScanMs - 1));
    EXPECT_TRUE(usbguard::watchSearchDue(true, true, usbguard::kHostScanMs));
    // Known only by its name: the process that opens the endpoints may be another one.
    EXPECT_FALSE(usbguard::watchSearchDue(true, false, 3000));
    EXPECT_TRUE(usbguard::watchSearchDue(true, false, usbguard::kHostFindMs));
    // Ended, or none known: at every check, so a host Android restarted is found before the second one.
    EXPECT_TRUE(usbguard::watchSearchDue(false, true, 0));
    EXPECT_TRUE(usbguard::watchSearchDue(false, false, 3000));
    // A mode was applied since the last search.
    EXPECT_TRUE(usbguard::watchSearchDue(true, true, -1));
}

TEST(UsbGuard, AFailingSetupIsTriedLessAndLess) {
    EXPECT_EQ(usbguard::applyRetryMs(0), 5000);
    EXPECT_EQ(usbguard::applyRetryMs(1), 5000);
    EXPECT_EQ(usbguard::applyRetryMs(2), 10000);
    EXPECT_EQ(usbguard::applyRetryMs(4), 40000);
    EXPECT_EQ(usbguard::applyRetryMs(7), 300000);
    EXPECT_EQ(usbguard::applyRetryMs(1000000), 300000);
}

TEST(UsbGuard, TheMtpHostIsLookedForSparingly) {
    usbguard::HostSearch s;
    // None known: the first look at once, with every process's open files.
    EXPECT_TRUE(s.due(false, false, 1000));
    EXPECT_TRUE(s.scanDue(1000));
    s.looked(true, 1000);
    // None found: again after kHostFindMs, the full scan only after kHostScanMs.
    EXPECT_FALSE(s.due(false, false, 1000 + usbguard::kHostFindMs - 1));
    EXPECT_TRUE(s.due(false, false, 1000 + usbguard::kHostFindMs));
    EXPECT_FALSE(s.scanDue(1000 + usbguard::kHostFindMs));
    s.looked(false, 1000 + usbguard::kHostFindMs);
    EXPECT_TRUE(s.scanDue(1000 + usbguard::kHostScanMs));
    // Found by its name only: looked for again every kHostFindMs, so the measure moves to the
    // process that opens the endpoints.
    s.looked(false, 40000);
    EXPECT_FALSE(s.due(true, false, 42000));
    EXPECT_TRUE(s.due(true, false, 40000 + usbguard::kHostFindMs));
    // Found by its endpoints: kept, not looked for again.
    EXPECT_FALSE(s.due(true, true, 40000 + usbguard::kHostFindMs));
    EXPECT_FALSE(s.due(true, true, 10 * 60 * 1000));
    // A clock that went back looks at once.
    EXPECT_TRUE(s.due(false, false, 500));
    EXPECT_TRUE(s.scanDue(500));
    s.reset();
    EXPECT_TRUE(s.due(true, false, 40001));
}

TEST(UsbGuard, TheMtpAppsProcessIsMeasured) {
    // android.process.media also runs the Downloads provider. Its threads' traffic is no transfer;
    // MtpServer's and its AsyncIO worker's is, and holds the card scans while it writes.
    usbguard::MtpCount c;
    usbguard::Activity a;
    usbguard::Writing w;
    int64_t dl = 0, mtp = 0;
    for (int64_t t = 0; t <= 10000; t += 1000) {
        dl += 8 * kMiB;
        c.update(2172, true, {threadIo(3572, "MtpServer", 5000, 300), threadIo(2201, "Thread-12", dl, dl)});
        EXPECT_FALSE(a.update(true, 2172, c.moved(), t)) << t;
        EXPECT_FALSE(w.update(true, 2172, c.written(), false, t)) << t;
    }
    for (int64_t t = 11000; t <= 20000; t += 1000) {
        mtp += 6 * kMiB;
        c.update(2172, true, {threadIo(3572, "MtpServer", 5000, 300), threadIo(3600, "AsyncIO work", 0, mtp)});
        EXPECT_TRUE(a.update(true, 2172, c.moved(), t)) << t;
        EXPECT_TRUE(w.update(true, 2172, c.written(), false, t)) << t;
    }
}

TEST(UsbGuard, StallFilesAreLookedAtBelowFuse) {
    std::string lower;
    // android.process.media's /storage is FUSE: looked at by the path below it.
    EXPECT_TRUE(usbguard::storageLookPath("/storage/emulated/0/Download/a.zip", lower));
    EXPECT_EQ(lower, "/data/media/0/Download/a.zip");
    EXPECT_TRUE(usbguard::storageLookPath("/storage/emulated/10/Roms/b c.iso", lower));
    EXPECT_EQ(lower, "/data/media/10/Roms/b c.iso");
    EXPECT_TRUE(usbguard::storageLookPath("/storage/1234-ABCD/Roms/psx/a.chd", lower));
    EXPECT_EQ(lower, "/mnt/media_rw/1234-ABCD/Roms/psx/a.chd");
    EXPECT_TRUE(usbguard::storageLookPath("/storage/00000000-0000-0000-0000-000000000001/a.zip", lower));
    EXPECT_EQ(lower, "/mnt/media_rw/00000000-0000-0000-0000-000000000001/a.zip");
    // Below FUSE already: through the fd link itself.
    EXPECT_TRUE(usbguard::storageLookPath("/mnt/media_rw/1234-ABCD/a.zip", lower));
    EXPECT_EQ(lower, "");
    EXPECT_TRUE(usbguard::storageLookPath("/data/media/0/a.zip", lower));
    EXPECT_EQ(lower, "");
    EXPECT_TRUE(usbguard::storageLookPath("/mnt/pass_through/0/emulated/0/a.zip", lower));
    EXPECT_EQ(lower, "");
    // No file below a volume, a user that is no number, and what is not storage: none.
    EXPECT_FALSE(usbguard::storageLookPath("/storage/emulated/0", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/storage/emulated/0/", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/storage/emulated/obb/a", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/storage/self/primary/a.zip", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/storage/1234-ABCD", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/storage//a.zip", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/mnt/user/0/emulated/0/a.zip", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/mnt/androidwritable/0/emulated/0/a.zip", lower));
    EXPECT_FALSE(usbguard::storageLookPath("/dev/usb-ffs/mtp/ep1", lower));
    EXPECT_FALSE(usbguard::storageLookPath(nullptr, lower));
    EXPECT_EQ(lower, "");
    // The freezer's cgroup, for the log (test 43: android.process.media frozen, MtpServer in it).
    EXPECT_EQ(usbguard::cgroupV2Path("4:memory:/\n3:cpuset:/background\n0::/uid_10029/pid_2172\n"),
              "/uid_10029/pid_2172");
    EXPECT_EQ(usbguard::cgroupV2Path("0::/uid_10029/pid_2172"), "/uid_10029/pid_2172");
    EXPECT_EQ(usbguard::cgroupV2Path("4:memory:/\n"), "");
    EXPECT_EQ(usbguard::cgroupV2Path("10::/x\n"), "");
    EXPECT_EQ(usbguard::cgroupV2Path(""), "");
    EXPECT_EQ(usbguard::cgroupV2Path(nullptr), "");
}

TEST(UsbGuard, FunctionsWaitForASteadyDevicePort) {
    usbguard::DeviceRole r;
    // A computer: the port a device, the gadget there, for kDeviceSteadyMs.
    EXPECT_FALSE(r.update(true, false, 0));
    EXPECT_FALSE(r.update(true, false, 250));
    for (int64_t t = 500; t < usbguard::kDeviceSteadyMs; t += 250) EXPECT_FALSE(r.update(true, false, t)) << t;
    EXPECT_TRUE(r.update(true, false, usbguard::kDeviceSteadyMs));
    EXPECT_FALSE(r.takeBackFromHost());
    // A plug-in starts the count again: a port that was a device with nothing in it says nothing
    // about a dock that swaps roles a moment after it attaches.
    r.plugged();
    for (int64_t t = 10000; t < 10000 + usbguard::kDeviceSteadyMs; t += 250) EXPECT_FALSE(r.update(true, false, t)) << t;
    EXPECT_TRUE(r.update(true, false, 10000 + usbguard::kDeviceSteadyMs));
    // A dock: attached as a device, then a data role swap within the wait. Nothing is applied.
    usbguard::DeviceRole d;
    EXPECT_FALSE(d.update(true, false, 0));
    EXPECT_FALSE(d.update(true, false, 1000));
    EXPECT_FALSE(d.update(false, true, 1250));   // the swap: the gadget goes, the port is the host
    for (int64_t t = 1500; t <= 60000; t += 250) EXPECT_FALSE(d.update(false, true, t)) << t;
    // Undocked and a computer plugged in: the port a device again; the functions are set up again once.
    for (int64_t t = 60250; t < 60250 + usbguard::kDeviceSteadyMs; t += 250) EXPECT_FALSE(d.update(true, false, t)) << t;
    EXPECT_FALSE(d.takeBackFromHost());
    EXPECT_TRUE(d.update(true, false, 60250 + usbguard::kDeviceSteadyMs));
    EXPECT_TRUE(d.takeBackFromHost());
    EXPECT_FALSE(d.takeBackFromHost());
    // The gadget gone without a host role is no device either.
    EXPECT_FALSE(d.update(false, false, 63500));
    // Samples far apart start the count again; a ready port stays ready over one (a mode applied).
    usbguard::DeviceRole g;
    g.update(true, false, 0);
    const int64_t from = usbguard::kGapMs + 1;
    EXPECT_FALSE(g.update(true, false, from));
    for (int64_t t = from + 250; t < from + usbguard::kDeviceSteadyMs; t += 250) EXPECT_FALSE(g.update(true, false, t)) << t;
    EXPECT_TRUE(g.update(true, false, from + usbguard::kDeviceSteadyMs));
    EXPECT_TRUE(g.update(true, false, 60000));
}

TEST(UsbGuard, AdbsUsbSideWaitsWhileDocked) {
    // A dock: attached as a device, then the swap. adbd's USB side waits once there has been no
    // gadget for kAdbPauseMs, and stays waiting while docked.
    usbguard::AdbUsbPause p;
    p.reset(false, 0);
    EXPECT_FALSE(p.paused());
    EXPECT_FALSE(p.update(false, 500));
    EXPECT_FALSE(p.update(true, 1000));   // the swap: the port is the host, the gadget is gone
    for (int64_t t = 1500; t < 1000 + usbguard::kAdbPauseMs; t += 500) EXPECT_FALSE(p.update(true, t)) << t;
    EXPECT_TRUE(p.update(true, 1000 + usbguard::kAdbPauseMs));
    for (int64_t t = 3500; t <= 120000; t += 500) EXPECT_TRUE(p.update(true, t)) << t;
    // Undocked: back at once, so a computer plugged in next finds adb.
    EXPECT_FALSE(p.update(false, 120500));
    EXPECT_FALSE(p.paused());
    // A role swap shorter than kAdbPauseMs (a dock's attach, a computer's port) changes nothing.
    EXPECT_FALSE(p.update(true, 130000));
    EXPECT_FALSE(p.update(true, 130000 + usbguard::kAdbPauseMs - 1));
    EXPECT_FALSE(p.update(false, 130000 + usbguard::kAdbPauseMs));
    EXPECT_FALSE(p.update(true, 140000));   // the count starts again
    EXPECT_FALSE(p.update(true, 141000));
    EXPECT_TRUE(p.update(true, 140000 + usbguard::kAdbPauseMs));
    // A Nano that starts while docked (it took the USB-C thread over) waits at once; one that starts
    // undocked does not.
    usbguard::AdbUsbPause d;
    d.reset(true, 5000);
    EXPECT_TRUE(d.paused());
    EXPECT_TRUE(d.update(true, 5500));
    EXPECT_FALSE(d.update(false, 6000));
    usbguard::AdbUsbPause u;
    u.reset(false, 5000);
    EXPECT_FALSE(u.update(true, 5500));
    // A clock that went back starts the count again.
    EXPECT_FALSE(u.update(true, 4000));
    EXPECT_FALSE(u.update(true, 4000 + usbguard::kAdbPauseMs - 1));
    EXPECT_TRUE(u.update(true, 4000 + usbguard::kAdbPauseMs));
}

TEST(UsbGuard, ADockWakesTheCube) {
    EXPECT_FALSE(usbguard::docked(false, false, false));
    EXPECT_TRUE(usbguard::docked(true, false, false));
    EXPECT_TRUE(usbguard::docked(false, true, false));
    EXPECT_TRUE(usbguard::docked(false, false, true));
    // Kept awake asleep on a dock with outside power only.
    EXPECT_TRUE(usbguard::holdDockAwake(true, true, true));
    EXPECT_FALSE(usbguard::holdDockAwake(true, true, false));
    EXPECT_FALSE(usbguard::holdDockAwake(true, false, true));
    EXPECT_FALSE(usbguard::holdDockAwake(false, true, true));
    // gammapad wakes it on a button while the wakelock is held, outside Nano's own sleep loop.
    EXPECT_TRUE(usbguard::dockPadWake(true, false));
    EXPECT_FALSE(usbguard::dockPadWake(true, true));
    EXPECT_FALSE(usbguard::dockPadWake(false, false));
    EXPECT_FALSE(usbguard::dockPadWake(false, true));
    // A connection while asleep wakes it once; one that was there at the start of the sleep does not.
    usbguard::DockWake w;
    w.sleep(false);
    EXPECT_FALSE(w.update(false));
    EXPECT_TRUE(w.update(true));
    EXPECT_FALSE(w.update(true));
    EXPECT_FALSE(w.update(false));
    EXPECT_TRUE(w.update(true));
    usbguard::DockWake d;
    d.sleep(true);
    EXPECT_FALSE(d.update(true));
}

TEST(UsbGuard, ADockOrMonitorChangeIsADisplayChange) {
    usbguard::DockSettle s;
    EXPECT_FALSE(s.look(true, true, true));    // the first look: what was there before
    EXPECT_FALSE(s.look(true, true, true));
    usbguard::DockSettle t;
    EXPECT_FALSE(t.look(false, false, false));
    // Test 47: the dock's USB first (docked), the alternate mode, then the monitor's link, each later.
    EXPECT_TRUE(t.look(true, false, false));
    EXPECT_FALSE(t.look(true, false, false));
    EXPECT_TRUE(t.look(true, false, true));
    EXPECT_TRUE(t.look(true, true, true));
    EXPECT_FALSE(t.look(true, true, true));
    // Unplugged: a change too (the monitor goes, the panel comes back).
    EXPECT_TRUE(t.look(false, false, false));
}

// dockghost52: what Nano tells system_server about the DisplayPort alternate mode.
TEST(UsbGuard, TheAlternateModeFlagIsPublishedWhenItChanges) {
    EXPECT_STREQ("sys.gammaos.dock.dpalt", usbguard::kDpAltProp);
    usbguard::DpAltFlag f;
    EXPECT_EQ("1@5000", f.look(true, 5000));      // the first look always says it
    EXPECT_EQ("", f.look(true, 6000));            // unchanged: nothing, the time stays the change's
    EXPECT_EQ("0@7000", f.look(false, 7000));     // the dock unplugged: when it changed
    EXPECT_EQ("", f.look(false, 9000));
    EXPECT_EQ("1@12000", f.look(true, 12000));
    usbguard::DpAltFlag g;
    EXPECT_EQ("0@100", g.look(false, 100));       // no monitor at the first look: says 0, not nothing
    EXPECT_EQ("0@123456789012", usbguard::dpAltValue(false, 123456789012LL));
    // Review 52: a monitor on the alternate mode is 2, so a dock alone (1) never brings a gone monitor back.
    usbguard::DpAltFlag m;
    EXPECT_EQ("1@1000", m.look(true, 1000, false));   // the dock, no monitor
    EXPECT_EQ("2@2000", m.look(true, 2000, true));    // a monitor plugged into it
    EXPECT_EQ("", m.look(true, 3000, true));
    EXPECT_EQ("0@4000", m.look(false, 4000, true));   // a connector still reading connected counts for nothing
    EXPECT_EQ("2@5000", usbguard::dpAltValue(true, 5000, true));
    // The dock back with the connector's status still cached as connected (it never read disconnected
    // since the loss): the dock alone, not a monitor.
    EXPECT_EQ("1@6000", m.look(true, 6000, true));
    EXPECT_EQ("", m.look(true, 7000, true));
    EXPECT_EQ("", m.look(true, 8000, false));          // the connector catches up: still the dock alone
    EXPECT_EQ("2@9000", m.look(true, 9000, true));     // a monitor plugged in after it read disconnected
    // A drop with the connector reading disconnected meanwhile (unplugged awake): the monitor counts at once.
    EXPECT_EQ("0@10000", m.look(false, 10000, false));
    EXPECT_EQ("2@11000", m.look(true, 11000, true));
    // A monitor's own standby (its hot-plug line drops, the alternate mode stays): 2 -> 1 -> 2.
    EXPECT_EQ("1@12000", m.look(true, 12000, false));
    EXPECT_EQ("2@13000", m.look(true, 13000, true));
}

TEST(UsbGuard, AControllerWakesADockedCube) {
    constexpr int kEvKey = 1, kEvAbs = 3, kEvRel = 2;
    EXPECT_TRUE(usbguard::dockWakeInput(kEvKey, 0x130, 1, true));    // BTN_SOUTH pressed
    EXPECT_TRUE(usbguard::dockWakeInput(kEvKey, 0x13b, 1, true));    // BTN_START
    EXPECT_TRUE(usbguard::dockWakeInput(kEvKey, 115, 1, true));      // KEY_VOLUMEUP
    EXPECT_FALSE(usbguard::dockWakeInput(kEvKey, 0x130, 0, true));   // a release
    EXPECT_FALSE(usbguard::dockWakeInput(kEvKey, 0x130, 2, true));   // a repeat
    EXPECT_FALSE(usbguard::dockWakeInput(kEvKey, 0x14a, 1, true));   // BTN_TOUCH
    EXPECT_FALSE(usbguard::dockWakeInput(kEvKey, 0x140, 1, true));   // BTN_TOOL_PEN
    EXPECT_TRUE(usbguard::dockWakeInput(kEvAbs, 0x10, -1, true));    // ABS_HAT0X left
    EXPECT_TRUE(usbguard::dockWakeInput(kEvAbs, 0x11, 1, true));     // ABS_HAT0Y down
    EXPECT_FALSE(usbguard::dockWakeInput(kEvAbs, 0x10, 0, true));    // the hat back
    EXPECT_FALSE(usbguard::dockWakeInput(kEvAbs, 0x00, 32767, true));   // a stick
    EXPECT_FALSE(usbguard::dockWakeInput(kEvRel, 0x00, 5, true));    // a mouse moved
    // Undocked: only the power button and the lid wake it (enterDrmSleep).
    EXPECT_FALSE(usbguard::dockWakeInput(kEvKey, 0x130, 1, false));
    EXPECT_FALSE(usbguard::dockWakeInput(kEvAbs, 0x10, -1, false));
}

// PR 160's review: a thread that one look misses came back as a new one, and all it ever moved counted
// again: a transfer that never was.
TEST(UsbGuard, AThreadOneLookMissedIsNotCountedTwice) {
    constexpr int64_t kLife = 900 * kMiB;   // what MtpServer has moved since it started
    usbguard::MtpCount c;
    usbguard::Activity a;
    usbguard::Writing w;
    c.update(100, true, {threadIo(101, "MtpServer", kLife, kLife)});
    EXPECT_FALSE(a.update(true, 100, c.moved(), 0));
    EXPECT_FALSE(w.update(true, 100, c.written(), false, 0));
    c.update(100, true, {});   // its io file could not be read
    EXPECT_EQ(c.moved(), 0);
    EXPECT_FALSE(a.update(true, 100, c.moved(), 1000));
    EXPECT_FALSE(w.update(true, 100, c.written(), false, 1000));
    c.update(100, true, {threadIo(101, "MtpServer", kLife + 500, kLife + 24)});
    EXPECT_EQ(c.moved(), 524);
    EXPECT_EQ(c.written(), 24);
    EXPECT_FALSE(a.update(true, 100, c.moved(), 2000));
    EXPECT_FALSE(w.update(true, 100, c.written(), false, 2000));
    // A file's worker missed in the middle of its file: what it moved meanwhile counts, once.
    usbguard::MtpCount m;
    m.update(100, true, {threadIo(101, "MtpServer", kLife, 0)});
    m.update(100, true, {threadIo(101, "MtpServer", kLife, 0), threadIo(140, "AsyncIO work", 0, 6 * kMiB)});
    m.update(100, true, {threadIo(101, "MtpServer", kLife, 0)});
    m.update(100, true, {threadIo(101, "MtpServer", kLife, 0), threadIo(140, "AsyncIO work", 0, 14 * kMiB)});
    EXPECT_EQ(m.written(), 14 * kMiB);
    // A worker that ended is forgotten after a while: its id used again is another thread, all new.
    for (int i = 0; i <= usbguard::kThreadKeepLooks; i++) m.update(100, true, {threadIo(101, "MtpServer", kLife, 0)});
    EXPECT_EQ(m.written(), 14 * kMiB);
    m.update(100, true, {threadIo(101, "MtpServer", kLife, 0), threadIo(140, "AsyncIO work", 0, 20 * kMiB)});
    EXPECT_EQ(m.written(), 34 * kMiB);
}

// PR 160's review: with the flag down and the computer on the link, the first look that found the link
// down was an unplug, and the gadget was reset under the copy.
TEST(UsbGuard, ABlipOfTheLinkWhileTheFlagIsDownIsNoUnplug) {
    usbguard::Cable c;
    c.reset(true, 0);
    EXPECT_TRUE(feed(c, false, true, 250, 5000));
    EXPECT_TRUE(c.update(false, false, 5250));   // the computer sets the link up again
    EXPECT_TRUE(c.update(false, true, 5500));
    EXPECT_TRUE(c.update(true, false, 5750));
    EXPECT_FALSE(c.settling());
    // A link that stays down is an unplug kUnplugMs after the computer was last on it.
    usbguard::Cable d;
    d.reset(true, 0);
    EXPECT_TRUE(feed(d, false, true, 250, 3000));
    EXPECT_TRUE(feed(d, false, false, 3250, 3000 + usbguard::kUnplugMs - 250));
    EXPECT_FALSE(d.update(false, false, 3000 + usbguard::kUnplugMs));
}

// PR 160's review, the stuck-transfer watchdog with more than one file, files it cannot see, and gaps.

TEST(UsbGuard, AStuckCopyIsResetThoughAnotherFileCloses) {
    // Another file of the host's process (a download) is open beside the stuck one, and closes: that
    // ended the watch, and the computer never saw the Cube again until a replug.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);   // file 7
    int64_t t = 7000;
    for (; t <= 10000; t += 1000)
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000), file(8, 100, t - 6500)})) << t;
    const int64_t closed = t;
    for (; t < closed + usbguard::kStallMs; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    EXPECT_TRUE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}));
    // Both closed: the transfer ended.
    usbguard::Stall e;
    const int64_t b = copyThenStop(e);
    EXPECT_FALSE(look(e, 7000, b, {file(7, 40 * kMiB, 2000), file(8, 100, 500)}));
    EXPECT_FALSE(look(e, 8000, b, {file(8, 100, 1500)}));
    EXPECT_FALSE(look(e, 9000, b, {}));
    EXPECT_FALSE(e.armed());
}

TEST(UsbGuard, ASlowCopyOfSmallFilesIsNoStallUntilOneSticks) {
    // A new small file at each look, too slow to count as moving, beside another program's file (8)
    // that stays open at the same size: never reset while files come and go.
    usbguard::Stall s;
    int64_t bytes = copyThenStop(s);
    int64_t t = 7000;
    for (; t <= 127000; t += 1000) {
        bytes += 100;
        EXPECT_FALSE(look(s, t, bytes, {file(static_cast<uint64_t>(t), 100, 300), file(8, 100, t - 6500)})) << t;
        EXPECT_FALSE(s.takeStopNotice()) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    // The last of them sticks.
    const int64_t last = 127000;
    for (; t < last + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes, {file(127000, 100, t - last + 300), file(8, 100, t - 6500)})) << t;
    EXPECT_TRUE(look(s, t, bytes, {file(127000, 100, t - last + 300), file(8, 100, t - 6500)}));
}

TEST(UsbGuard, ASlowComputerIsNoStall) {
    // A computer that sends 40 KiB a second (it reads from a slow network itself): the host writes the
    // file only once it has a piece of 3 MiB, so the size stands still for over a minute.
    usbguard::Stall s;
    int64_t bytes = copyThenStop(s);
    int64_t t = 7000;
    for (; t <= 76000; t += 1000) {
        bytes += 40 * 1024;
        EXPECT_TRUE(s.needsDetail(bytes)) << t;
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) << t;
        EXPECT_FALSE(s.takeStopNotice()) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    // Then it stops for good. A few bytes a look are no copy.
    const int64_t last = 76000;
    for (; t < last + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes += 12, {file(7, 40 * kMiB, t - 5000)})) << t;
    EXPECT_TRUE(look(s, t, bytes += 12, {file(7, 40 * kMiB, t - 5000)}));
}

TEST(UsbGuard, FilesThatCannotBeLookedAtAreNotClosed) {
    EXPECT_TRUE(usbguard::lookFailed(EMFILE));
    EXPECT_TRUE(usbguard::lookFailed(ENOMEM));
    EXPECT_FALSE(usbguard::lookFailed(ENOENT));   // closed or deleted meanwhile
    EXPECT_FALSE(usbguard::lookFailed(EACCES));   // refused, now and always
    EXPECT_FALSE(usbguard::lookFailed(0));
    usbguard::StallLook unread;
    unread.up = unread.detail = unread.filesUnread = true;
    // In the middle of a watch: the watch goes on, and its count starts again.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    int64_t t = 7000;
    for (; t <= 16000; t += 1000) EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) << t;
    unread.bytes = bytes;
    EXPECT_FALSE(s.update(unread, t));
    EXPECT_TRUE(s.watching());
    const int64_t from = t;
    for (t += 1000; t < from + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)})) << t;
    EXPECT_TRUE(look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)}));
    // At the first quiet look: not taken for the end of the transfer.
    usbguard::Stall f;
    int64_t b = 0;
    look(f, 0, b, {});
    for (int64_t u = 1000; u <= 5000; u += 1000) look(f, u, b += 8 * kMiB, {});
    unread.bytes = b;
    EXPECT_FALSE(f.update(unread, 6000));
    EXPECT_TRUE(f.armed());
    EXPECT_FALSE(look(f, 7000, b, {file(7, 40 * kMiB, 2000)}));
    EXPECT_TRUE(f.watching());
}

TEST(UsbGuard, AnArmedResetEndsWithAGap) {
    // A copy, then no look for a while (the thread stalled). Whatever is written after that may be
    // another program's: no reset for it until files move again.
    usbguard::Stall s;
    int64_t bytes = 0;
    look(s, 0, bytes, {});
    for (int64_t t = 1000; t <= 5000; t += 1000) look(s, t, bytes += 8 * kMiB, {});
    ASSERT_TRUE(s.armed());
    int64_t t = 5000 + usbguard::kActiveMaxGapMs + 1;
    const int64_t from = t;
    for (; t <= from + 2 * usbguard::kStallMs; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(30, 4096, t - from + 100)})) << t;
        EXPECT_FALSE(s.watching()) << t;
    }
    EXPECT_FALSE(look(s, t, bytes += 8 * kMiB, {}));
    EXPECT_TRUE(s.armed());
}

TEST(UsbGuard, AJamAfterTheWatchedFileClosedIsStillWatched) {
    // Test 44's jam, one file later: the watched file closes while the card is busy, the next file's
    // create waits for the card, and the host jams with that file open.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    int64_t t = 7000;
    for (; t <= 12000; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(9, 4096, 600000)}, true)) << t;
        EXPECT_FALSE(s.watching()) << t;
        EXPECT_TRUE(s.armed()) << t;
    }
    const int64_t quiet = t;   // the next file, open and stuck
    for (; t < quiet + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(s, t, bytes, {file(21, 16372, t - quiet + 500)})) << t;
    EXPECT_TRUE(look(s, t, bytes, {file(21, 16372, t - quiet + 500)}));
}

// PR 160's review: what a Nano knew of a lost monitor went with its process, and the first game of a boot
// starts another one. With the dock back alone and its connector still reading connected, the new one said a
// monitor was there, and system_server added the gone monitor again.
TEST(UsbGuard, ANewNanoTakesOverWhatIsKnownOfALostMonitor) {
    // The dock unplugged asleep and put back alone, then a game starts.
    usbguard::DpAltFlag home;
    EXPECT_EQ("2@1000", home.look(true, 1000, true));
    EXPECT_EQ("0@2000", home.look(false, 2000, true));
    EXPECT_EQ("1@3000", home.look(true, 3000, true));
    usbguard::DpAltFlag overlay;
    overlay.carryOn("1@3000");
    EXPECT_EQ("1@4000", overlay.look(true, 4000, true));
    EXPECT_EQ("", overlay.look(true, 5000, false));          // the connector catches up
    EXPECT_EQ("2@6000", overlay.look(true, 6000, true));     // a monitor plugged into the dock
    // The dock put back while no Nano ran: the one before said it was gone.
    usbguard::DpAltFlag back;
    back.carryOn("0@2000");
    EXPECT_EQ("1@4000", back.look(true, 4000, true));
    // The new Nano's first look finds the dock gone, whatever the one before said; then it comes back alone.
    usbguard::DpAltFlag gone;
    gone.carryOn("2@1000");
    EXPECT_EQ("0@2000", gone.look(false, 2000, true));
    EXPECT_EQ("1@3000", gone.look(true, 3000, true));
    // A monitor that stayed on through the change, and one that is there at the boot, count at once.
    usbguard::DpAltFlag stayed;
    stayed.carryOn("2@1000");
    EXPECT_EQ("2@2000", stayed.look(true, 2000, true));
    usbguard::DpAltFlag boot;
    boot.carryOn("");
    EXPECT_EQ("2@2000", boot.look(true, 2000, true));
    // Undocked at the start, the connector reading disconnected: a monitor plugged in later counts at once.
    usbguard::DpAltFlag undocked;
    undocked.carryOn("0@1000");
    EXPECT_EQ("0@2000", undocked.look(false, 2000, false));
    EXPECT_EQ("2@3000", undocked.look(true, 3000, true));
}

TEST(UsbGuard, AnAlternateModeFlagThatCouldNotBeSetIsSaidAgain) {
    usbguard::DpAltFlag f;
    EXPECT_EQ("2@1000", f.look(true, 1000, true));
    EXPECT_EQ("0@2000", f.look(false, 2000, true));
    f.notSet();
    EXPECT_EQ("0@2000", f.look(false, 3000, true));   // with the time of the unplug
    EXPECT_EQ("", f.look(false, 4000, true));
    f.notSet();
    EXPECT_EQ("1@5000", f.look(true, 5000, true));    // changed meanwhile: the new value, still no monitor
}

// PR 160's review: a reset that was due and not done was forgotten. The stuck copy never moves files
// again, so the watchdog was not armed again either, and only a replug helped.

TEST(UsbGuard, ACopyStuckAgainIsResetWhenTheWaitIsOver) {
    // Reset once; the computer goes on copying and the next file sticks at once.
    auto stuckAgain = [](usbguard::Stall& s, int64_t& bytes, int64_t& t) {
        bytes = copyThenStop(s);
        for (t = 7000; t < 60000 && !look(s, t, bytes, {file(7, 40 * kMiB, t - 5000)});) t += 1000;
        const int64_t resetAt = t;
        EXPECT_LT(resetAt, 60000);
        EXPECT_FALSE(look(s, t += 1000, bytes += 8 * kMiB, {}));
        EXPECT_FALSE(look(s, t += 1000, bytes, {file(8, kMiB, 500)}));
        EXPECT_TRUE(s.watching());
        t += 1000;
        return resetAt + usbguard::kStallRetryMs;   // no reset before this
    };
    int64_t bytes = 0, t = 0;
    usbguard::Stall s;
    const int64_t due = stuckAgain(s, bytes, t);
    for (; t < due; t += 1000) {
        EXPECT_FALSE(look(s, t, bytes, {file(8, kMiB, 20000)})) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    EXPECT_TRUE(look(s, t, bytes, {file(8, kMiB, 20000)}));
    EXPECT_FALSE(s.armed());
    // It goes on by itself shortly before: the wait's end is no reason to reset it.
    usbguard::Stall g;
    const int64_t gdue = stuckAgain(g, bytes, t);
    for (; t < gdue - 5000; t += 1000) EXPECT_FALSE(look(g, t, bytes, {file(8, kMiB, 20000)})) << t;
    const int64_t grew = t;
    for (; t < grew + usbguard::kStallMs; t += 1000)
        EXPECT_FALSE(look(g, t, bytes, {file(8, kMiB + 1, 20000)})) << t;
    EXPECT_TRUE(look(g, t, bytes, {file(8, kMiB + 1, 20000)}));
    // The file closes while the reset waits (the computer canceled): nothing is left to reset.
    usbguard::Stall c;
    const int64_t cdue = stuckAgain(c, bytes, t);
    for (; t < cdue - 5000; t += 1000) EXPECT_FALSE(look(c, t, bytes, {file(8, kMiB, 20000)})) << t;
    for (; t < cdue + 2 * usbguard::kStallMs; t += 1000) EXPECT_FALSE(look(c, t, bytes, {})) << t;
    EXPECT_FALSE(c.armed());
}

TEST(UsbGuard, AResetWaitsUntilItCanBeDone) {
    // A Nano started again in the middle of a copy watches it at once, but knows the cable and the port
    // only when its render loop runs, after its first reads of the card.
    usbguard::Stall s;
    const int64_t bytes = copyThenStop(s);
    auto lookNow = [&](int64_t t, bool canReset) {
        usbguard::StallLook l;
        l.up = true;
        l.bytes = bytes;
        l.detail = s.needsDetail(bytes);
        l.files = {file(7, 40 * kMiB, t - 5000)};
        l.canReset = canReset;
        return s.update(l, t);
    };
    int64_t t = 7000;
    for (; t <= 90000; t += 1000) {
        EXPECT_FALSE(lookNow(t, false)) << t;
        EXPECT_TRUE(s.watching()) << t;
    }
    EXPECT_TRUE(lookNow(t, true));
    EXPECT_FALSE(s.armed());
}
