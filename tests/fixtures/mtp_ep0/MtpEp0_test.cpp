// The MTP control thread (MtpFfsEp0.h) and the bulk-out read-ahead (MtpUsbReadAhead.h), from the
// Thimsy patch, built on the host by tests/unit/test_mtp_ep0.py against tests/fixtures/nano_gtest.
// ep0 and the bulk-out endpoint are SOCK_SEQPACKET pairs, one record per USB transfer piece: a
// read takes at most one record (and drops what doesn't fit), an empty record is a zero-length
// packet, and a full send buffer holds the host back as a NAKed endpoint does.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>

#include "MtpFfsEp0.h"
#include "MtpUsbReadAhead.h"

using namespace android;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

namespace {

long long msSince(steady_clock::time_point t) {
    return std::chrono::duration_cast<milliseconds>(steady_clock::now() - t).count();
}

// dev: the handle's end; host: the test's end.
struct Pair {
    int dev = -1;
    int host = -1;
    explicit Pair(int sendBuffer = 0, int sendTimeoutMs = 5000) {
        int fd[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fd) != 0) abort();
        dev = fd[0];
        host = fd[1];
        struct timeval rcv = {5, 0};
        struct timeval snd = {sendTimeoutMs / 1000, (sendTimeoutMs % 1000) * 1000};
        setsockopt(host, SOL_SOCKET, SO_RCVTIMEO, &rcv, sizeof(rcv));
        setsockopt(host, SOL_SOCKET, SO_SNDTIMEO, &snd, sizeof(snd));
        if (sendBuffer) setsockopt(host, SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof(sendBuffer));
    }
    ~Pair() {
        close(dev);
        close(host);
    }
    bool sendRecord(const void* data, size_t n) {
        return send(host, data, n, MSG_NOSIGNAL) == static_cast<ssize_t>(n);
    }
    bool sendRecord(const std::vector<char>& data) { return sendRecord(data.data(), data.size()); }
    // A record waiting on the handle's end, nobody's read having taken it.
    ssize_t waiting() {
        char buf[65536];
        return recv(dev, buf, sizeof(buf), MSG_PEEK | MSG_DONTWAIT);
    }
};

usb_ctrlrequest setup(uint8_t type, uint8_t request, uint16_t length, uint16_t value = 0, uint16_t index = 0) {
    usb_ctrlrequest s = {};
    s.bRequestType = type;
    s.bRequest = request;
    s.wValue = htole16(value);
    s.wIndex = htole16(index);
    s.wLength = htole16(length);
    return s;
}

constexpr uint8_t kClassIn = USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_INTERFACE;
constexpr uint8_t kClassOut = USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE;

// An MtpEp0 on a pair, with what it logged and how often it woke the MTP thread. The thread
// (ep0, last) ends before what its callbacks use.
struct Ep0 {
    Pair pair;
    std::mutex lock;
    std::vector<std::string> lines;
    std::atomic<int> notified{0};
    mtpep0::MtpEp0 ep0;

    Ep0() {
        ep0.start(pair.dev, [this] { notified++; },
                  [this](mtpep0::MtpEp0::Level, const std::string& text) {
                      std::lock_guard<std::mutex> g(lock);
                      lines.push_back(text);
                  });
    }

    void sendSetup(const usb_ctrlrequest& s) {
        usb_functionfs_event event = {};
        event.type = FUNCTIONFS_SETUP;
        event.u.setup = s;
        pair.sendRecord(&event, sizeof(event));
    }

    void sendEvent(uint8_t type) {
        usb_functionfs_event event = {};
        event.type = type;
        pair.sendRecord(&event, sizeof(event));
    }

    // Get Device Status: the reply, which must come within 500 ms.
    std::vector<uint8_t> status(uint16_t length = 4) {
        sendSetup(setup(kClassIn, 0x67, length));
        auto t = steady_clock::now();
        std::vector<uint8_t> reply(64);
        ssize_t n = recv(pair.host, reply.data(), reply.size(), 0);
        EXPECT_LT(msSince(t), 500);
        reply.resize(n < 0 ? 0 : n);
        return reply;
    }

    int statusCode() {
        std::vector<uint8_t> r = status();
        if (r.size() != 4) return -1;
        return r[2] | r[3] << 8;
    }

    void cancel(uint32_t tid) {
        sendSetup(setup(kClassOut, 0x64, 6));
        uint8_t data[6] = {0x01, 0x40, static_cast<uint8_t>(tid), static_cast<uint8_t>(tid >> 8),
                           static_cast<uint8_t>(tid >> 16), static_cast<uint8_t>(tid >> 24)};
        pair.sendRecord(data, sizeof(data));
    }

    bool logged(const std::string& needle) {
        std::lock_guard<std::mutex> g(lock);
        for (const auto& l : lines)
            if (l.find(needle) != std::string::npos) return true;
        return false;
    }
};

}  // namespace

// ---- MtpFfsEp0.h

TEST(MtpEp0, OnlyTheMtpClassRequestsAreAnswered) {
    using mtpep0::Action;
    EXPECT_TRUE(mtpep0::classify(setup(kClassOut, 0x64, 6)) == Action::kCancel);
    EXPECT_TRUE(mtpep0::classify(setup(kClassOut, 0x66, 0)) == Action::kReset);
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x67, 4)) == Action::kStatus);
    // The wrong direction, another interface, a wValue, Get Extended Event Data, vendor, standard.
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x64, 6)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x66, 0)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(kClassOut, 0x67, 0)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x67, 4, 0, 1)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x67, 4, 1, 0)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(kClassIn, 0x65, 8)) == Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_INTERFACE, 0x67, 4)) ==
                Action::kStall);
    EXPECT_TRUE(mtpep0::classify(setup(USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_INTERFACE, 0x67, 4)) ==
                Action::kStall);
}

TEST(MtpEp0, TheStatusIsFourBytesCutToTheHostsLength) {
    uint8_t out[8];
    EXPECT_EQ(mtpep0::statusReply(out, 4, mtpep0::kResponseOk, nullptr), 4u);
    EXPECT_EQ(out[0], 4);
    EXPECT_EQ(out[1], 0);
    EXPECT_EQ(out[2], 0x01);
    EXPECT_EQ(out[3], 0x20);
    EXPECT_EQ(mtpep0::statusReply(out, 2, mtpep0::kResponseDeviceBusy, nullptr), 2u);
    EXPECT_EQ(out[0], 4);
    EXPECT_EQ(mtpep0::statusReply(out, 64, mtpep0::kResponseDeviceBusy, nullptr), 4u);
    EXPECT_EQ(out[2], 0x19);
    EXPECT_EQ(out[3], 0x20);
    EXPECT_EQ(mtpep0::statusReply(out, 0, mtpep0::kResponseOk, nullptr), 0u);
    // After a cancel the device made: its two bulk endpoints follow (MtpFfsHandle's layout).
    const uint16_t eps[2] = {0x81, 0x01};
    EXPECT_EQ(mtpep0::statusReply(out, 64, mtpep0::kResponseTransactionCancelled, eps), 8u);
    EXPECT_EQ(out[0], 8);
    EXPECT_EQ(out[2], 0x1f);
    EXPECT_EQ(out[4], 0x81);
    EXPECT_EQ(out[6], 0x01);
}

TEST(MtpEp0, ACancelIsTakenOnce) {
    mtpep0::State s;
    uint32_t tid = 0;
    EXPECT_FALSE(mtpep0::takeCancel(s, &tid));
    s.cancelTid = 9;
    s.cancelPending = true;
    EXPECT_TRUE(mtpep0::takeCancel(s, &tid));
    EXPECT_EQ(tid, 9u);
    EXPECT_FALSE(mtpep0::takeCancel(s, &tid));
}

TEST(MtpEp0, GetDeviceStatusIsAnsweredAtOnce) {
    Ep0 e;
    EXPECT_EQ(e.statusCode(), 0x2001);
    EXPECT_EQ(e.status(2).size(), 2u);
    EXPECT_EQ(e.status(64).size(), 4u);
    e.ep0.stop();
    EXPECT_TRUE(e.logged("Mtp ep0: Get Device Status bmRequestType=0xa1 bRequest=0x67 wValue=0x0000 "
                         "wIndex=0 wLength=4: OK in "));
    EXPECT_EQ(e.notified.load(), 0);
}

TEST(MtpEp0, ACancelIsBusyUntilTheMtpThreadTakesIt) {
    Ep0 e;
    e.cancel(0x01020304);
    EXPECT_EQ(e.statusCode(), 0x2019);
    EXPECT_EQ(e.notified.load(), 1);
    uint32_t tid = 0;
    EXPECT_TRUE(mtpep0::takeCancel(e.ep0.state(), &tid));
    EXPECT_EQ(tid, 0x01020304u);
    EXPECT_EQ(e.statusCode(), 0x2001);
    e.ep0.stop();
    EXPECT_TRUE(e.logged("Mtp ep0: Cancel bmRequestType=0x21 bRequest=0x64 wValue=0x0000 wIndex=0 wLength=6: "
                         "cancel pending, transaction 16909060 in "));
}

TEST(MtpEp0, ADeviceResetCancelsToo) {
    Ep0 e;
    e.sendSetup(setup(kClassOut, 0x66, 0));
    e.pair.sendRecord("", 0);   // its status stage
    EXPECT_EQ(e.statusCode(), 0x2019);
    uint32_t tid = 1;
    EXPECT_TRUE(mtpep0::takeCancel(e.ep0.state(), &tid));
    EXPECT_EQ(tid, 0u);
    EXPECT_EQ(e.statusCode(), 0x2001);
}

TEST(MtpEp0, EverythingElseIsStalledAndCancelsNothing) {
    Ep0 e;
    e.sendSetup(setup(USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_INTERFACE, 0x01, 8));
    e.pair.sendRecord("", 0);   // what the stalling read takes
    e.sendSetup(setup(kClassIn, 0x64, 6));
    e.pair.sendRecord("", 0);
    e.sendSetup(setup(USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_INTERFACE, 0x02, 3));
    char buf[16];
    EXPECT_EQ(recv(e.pair.host, buf, sizeof(buf), 0), 1);   // the stalling write; its data stays unread
    e.sendSetup(setup(kClassOut, 0x67, 0));
    EXPECT_EQ(recv(e.pair.host, buf, sizeof(buf), 0), 1);
    EXPECT_EQ(e.statusCode(), 0x2001);
    EXPECT_FALSE(e.ep0.state().cancelPending.load());
    e.ep0.stop();
    EXPECT_TRUE(e.logged("bRequest=0x01 wValue=0x0000 wIndex=0 wLength=8: stalled in "));
}

TEST(MtpEp0, ADisabledFunctionEndsTheSession) {
    Ep0 e;
    e.sendEvent(FUNCTIONFS_ENABLE);
    e.sendEvent(FUNCTIONFS_SUSPEND);
    e.sendEvent(FUNCTIONFS_RESUME);
    EXPECT_EQ(e.statusCode(), 0x2001);
    EXPECT_FALSE(e.ep0.state().shutdown.load());
    e.sendEvent(FUNCTIONFS_DISABLE);
    EXPECT_EQ(e.statusCode(), 0x2001);
    EXPECT_TRUE(e.ep0.state().shutdown.load());
    EXPECT_EQ(e.notified.load(), 1);
    e.ep0.stop();
    EXPECT_TRUE(e.logged("Mtp ep0: function disabled"));
    EXPECT_TRUE(e.logged("Mtp ep0: suspend"));
}

// File Transfer switched off: an UNBIND not yet read replaces the DISABLE before it (f_fs keeps
// only the newest of them), so UNBIND alone ends the session too.
TEST(MtpEp0, AnUnboundFunctionEndsTheSession) {
    Ep0 e;
    e.sendEvent(FUNCTIONFS_UNBIND);
    EXPECT_EQ(e.statusCode(), 0x2001);   // the event before it was handled
    EXPECT_TRUE(e.ep0.state().shutdown.load());
    EXPECT_EQ(e.notified.load(), 1);
}

// ep0 closing without a DISABLE or UNBIND read first (f_fs leaving FFS_ACTIVE): nothing answers it
// any more, so the session ends and the MTP thread is woken, as for DISABLE.
TEST(MtpEp0, AControlEndpointThatClosesEndsTheSession) {
    Ep0 e;
    EXPECT_EQ(e.statusCode(), 0x2001);
    EXPECT_FALSE(e.ep0.state().shutdown.load());
    close(e.pair.host);
    e.pair.host = -1;
    for (int i = 0; i < 400 && !e.notified.load(); i++) std::this_thread::sleep_for(milliseconds(5));   // told last
    EXPECT_TRUE(e.ep0.state().shutdown.load());
    EXPECT_EQ(e.notified.load(), 1);
    e.ep0.stop();
    EXPECT_TRUE(e.logged("Mtp ep0: the control endpoint closed"));
}

TEST(MtpEp0, StopEndsTheThreadAtOnce) {
    Ep0 e;
    EXPECT_EQ(e.statusCode(), 0x2001);
    auto t = steady_clock::now();
    e.ep0.stop();
    EXPECT_LT(msSince(t), 200);
    e.ep0.stop();   // again: nothing
}

// A Cancel whose data stage never comes: stop() gives up after its wait and leaves the thread
// behind; when the data does come, the handle's callbacks are not called any more.
TEST(MtpEp0, AStuckDataStageIsLeftBehind) {
    Ep0 e;
    e.sendSetup(setup(kClassOut, 0x64, 6));
    std::this_thread::sleep_for(milliseconds(100));
    auto t = steady_clock::now();
    e.ep0.stop(milliseconds(200));
    EXPECT_GE(msSince(t), 150);
    EXPECT_LT(msSince(t), 1000);
    const uint8_t data[6] = {0x01, 0x40, 5, 0, 0, 0};
    e.pair.sendRecord(data, sizeof(data));
    std::this_thread::sleep_for(milliseconds(200));
    EXPECT_EQ(e.notified.load(), 0);
    EXPECT_TRUE(e.logged("Mtp ep0: the control thread is stuck in a request; left behind"));
}

// ---- MtpUsbReadAhead.h

namespace {

constexpr size_t kPiece = 16384;

// Test data in which no two pieces are the same (i * 31 alone repeats every 256 bytes), so a piece
// lost, doubled or out of order shows.
std::vector<char> bytes(size_t n, int seed) {
    std::vector<char> v(n);
    for (size_t i = 0; i < n; i++) v[i] = static_cast<char>(i * 31 + i / kPiece * 7 + seed);
    return v;
}

struct Reader {
    Pair pair;
    std::mutex lock;
    std::vector<std::string> lines;
    mtpusb::ReadAhead ra;
    std::atomic<int> stop{0};   // what check() returns

    // SIGNO and ENABLED: setInterruptSignal and setEnabledProbe.
    explicit Reader(size_t maxQueued = 32 << 20, int sendBuffer = 0, int sendTimeoutMs = 5000, int signo = 0,
                    std::function<bool(int)> enabled = nullptr)
        : pair(sendBuffer, sendTimeoutMs),
          ra(kPiece, maxQueued, [this](mtpusb::ReadAhead::Level, const std::string& text) {
              std::lock_guard<std::mutex> g(lock);
              lines.push_back(text);
          }) {
        ra.setInterruptSignal(signo);
        if (enabled) ra.setEnabledProbe(std::move(enabled));
        ra.start();
    }

    int read(void* data, size_t len) {
        return ra.read(pair.dev, data, len, [this] { return stop.load(); });
    }

    std::vector<char> readVec(size_t len) {
        std::vector<char> v(len);
        int n = read(v.data(), len);
        v.resize(n < 0 ? 0 : n);
        return v;
    }

    bool logged(const std::string& needle) {
        std::lock_guard<std::mutex> g(lock);
        for (const auto& l : lines)
            if (l.find(needle) != std::string::npos) return true;
        return false;
    }
};

std::vector<char> command(uint16_t code) {
    std::vector<char> c = {12, 0, 0, 0, 1, 0, static_cast<char>(code & 0xff), static_cast<char>(code >> 8),
                           1, 0, 0, 0};
    return c;
}

}  // namespace

TEST(MtpReadAhead, ACommandContainerIsKnown) {
    std::vector<char> c = command(0x1001);
    EXPECT_TRUE(mtpusb::isCommand(c.data(), c.size()));
    EXPECT_FALSE(mtpusb::isCommand(c.data(), 11));
    c[4] = 2;   // a data container
    EXPECT_FALSE(mtpusb::isCommand(c.data(), c.size()));
    c[4] = 1;
    c[0] = 16;  // longer than what was read
    EXPECT_FALSE(mtpusb::isCommand(c.data(), c.size()));
}

// A read asks for what the handle asked for: a 1000-byte packet read with 500 gives 500 bytes,
// and the next read starts at the next record (a request of 16 KiB would have kept the rest).
TEST(MtpReadAhead, OnDemandReadsAreTheHandlesOwnSizes) {
    Reader r;
    std::vector<char> a = bytes(1000, 1);
    r.pair.sendRecord(a);
    r.pair.sendRecord("abc", 3);
    std::vector<char> got = r.readVec(500);
    EXPECT_EQ(got.size(), 500u);
    EXPECT_TRUE(std::equal(got.begin(), got.end(), a.begin()));
    EXPECT_EQ(r.readVec(500).size(), 3u);
}

TEST(MtpReadAhead, AShortPacketEndsARead) {
    Reader r;
    std::vector<char> data = bytes(3 * kPiece + 10, 2);
    for (size_t off = 0; off < data.size(); off += kPiece)
        r.pair.sendRecord(data.data() + off, std::min(kPiece, data.size() - off));
    r.pair.sendRecord("N", 1);
    EXPECT_TRUE(r.readVec(10 * kPiece) == data);
    EXPECT_EQ(r.readVec(kPiece).size(), 1u);
}

TEST(MtpReadAhead, AZeroLengthPacketIsReadAsNothing) {
    Reader r;
    r.pair.sendRecord(bytes(kPiece, 3));
    r.pair.sendRecord("", 0);
    EXPECT_EQ(r.readVec(kPiece).size(), kPiece);
    EXPECT_EQ(r.readVec(kPiece).size(), 0u);
}

TEST(MtpReadAhead, AnErrorIsPassedOn) {
    Reader r;
    char buf[16];
    errno = 0;
    EXPECT_EQ(r.ra.read(-1, buf, sizeof(buf), nullptr), -1);
    EXPECT_EQ(errno, EBADF);
}

// The point of it: the host's data phase is taken while the MTP thread waits for storage, in the
// same requests, and nothing of the next transfer is read.
TEST(MtpReadAhead, TheDataPhaseIsTakenWhileTheMtpThreadIsBusy) {
    Reader r(32 << 20, 32768, 1000);
    std::vector<char> data = bytes(40 * kPiece + 700, 4);
    std::atomic<bool> hostOk{true};
    r.ra.readAhead(r.pair.dev, data.size());
    std::thread host([&] {
        for (size_t off = 0; off < data.size(); off += kPiece)
            if (!r.pair.sendRecord(data.data() + off, std::min(kPiece, data.size() - off))) hostOk = false;
        if (!r.pair.sendRecord("N", 1)) hostOk = false;
    });
    std::this_thread::sleep_for(milliseconds(1500));   // the create
    host.join();
    EXPECT_TRUE(hostOk.load());
    EXPECT_EQ(r.pair.waiting(), 1);   // "N" is still the endpoint's
    EXPECT_TRUE(r.readVec(data.size()) == data);
    EXPECT_GE(r.ra.endReadAhead(r.pair.dev), data.size());
    EXPECT_EQ(r.readVec(kPiece).size(), 1u);
}

// Without it the host is held back, and a host that waits 1 s gives up (test 44).
TEST(MtpReadAhead, WithoutItTheHostIsHeldBack) {
    Reader r(32 << 20, 32768, 1000);
    std::vector<char> data = bytes(40 * kPiece, 5);
    std::atomic<bool> hostOk{true};
    std::thread host([&] {
        for (size_t off = 0; off < data.size() && hostOk; off += kPiece)
            if (!r.pair.sendRecord(data.data() + off, kPiece)) hostOk = false;
    });
    std::this_thread::sleep_for(milliseconds(1500));
    host.join();
    EXPECT_FALSE(hostOk.load());
}

TEST(MtpReadAhead, UpToAShortPacketForAnUnknownLength) {
    Reader r;
    std::vector<char> data = bytes(3 * kPiece + 100, 6);
    r.ra.readAhead(r.pair.dev, mtpusb::kUntilShort);
    for (size_t off = 0; off < data.size(); off += kPiece)
        r.pair.sendRecord(data.data() + off, std::min(kPiece, data.size() - off));
    r.pair.sendRecord("N", 1);
    std::this_thread::sleep_for(milliseconds(300));
    EXPECT_EQ(r.pair.waiting(), 1);
    EXPECT_TRUE(r.readVec(64 * kPiece) == data);
    r.ra.endReadAhead(r.pair.dev);
    EXPECT_EQ(r.readVec(kPiece).size(), 1u);
}

// What is held is bounded: past it the host is held back again.
TEST(MtpReadAhead, WhatIsHeldIsBounded) {
    Reader r(4 * kPiece, 32768, 300);
    std::vector<char> data = bytes(30 * kPiece, 7);
    std::atomic<bool> hostOk{true};
    r.ra.readAhead(r.pair.dev, data.size());
    std::thread host([&] {
        for (size_t off = 0; off < data.size() && hostOk; off += kPiece)
            if (!r.pair.sendRecord(data.data() + off, kPiece)) hostOk = false;
    });
    std::this_thread::sleep_for(milliseconds(1000));
    host.join();
    EXPECT_FALSE(hostOk.load());
    std::vector<char> got = r.readVec(4 * kPiece);
    EXPECT_EQ(got.size(), 4 * kPiece);
    EXPECT_TRUE(std::equal(got.begin(), got.end(), data.begin()));
    r.ra.stop(milliseconds(100));   // its read may wait for a host that gave up
}

// A read that never returns (a host gone, the endpoint still up): stop() leaves it behind
// instead of hanging the MTP thread's close().
TEST(MtpReadAhead, AReadThatNeverReturnsIsLeftBehind) {
    Reader r;
    r.ra.readAhead(r.pair.dev, 10 * kPiece);
    std::this_thread::sleep_for(milliseconds(100));
    auto t = steady_clock::now();
    EXPECT_FALSE(r.ra.stop(milliseconds(200)));
    EXPECT_LT(msSince(t), 1000);
    EXPECT_TRUE(r.logged("Mtp: a USB read never returned; its thread is left behind"));
}

// A host cancel ends the read, drops what was read ahead of the canceled transfer, and the next
// command arrives whole.
TEST(MtpReadAhead, ACancelDropsUpToTheNextCommand) {
    Reader r;
    std::vector<char> data = bytes(10 * kPiece, 8);
    r.ra.readAhead(r.pair.dev, data.size());
    for (int i = 0; i < 3; i++) r.pair.sendRecord(data.data() + i * kPiece, kPiece);
    EXPECT_EQ(r.readVec(kPiece).size(), kPiece);
    std::this_thread::sleep_for(milliseconds(200));   // two more pieces held
    r.stop = ECANCELED;
    errno = 0;
    char buf[512];
    EXPECT_EQ(r.read(buf, sizeof(buf)), -1);
    EXPECT_EQ(errno, ECANCELED);
    r.stop = 0;
    r.pair.sendRecord(bytes(5000, 9));   // more of the canceled transfer, then a command
    r.pair.sendRecord(command(0x1002));
    std::vector<char> got = r.readVec(512);
    EXPECT_TRUE(got == command(0x1002));
    EXPECT_TRUE(r.logged("Mtp: dropped " + std::to_string(2 * kPiece + 5000) +
                         " bytes of an unfinished data phase before the next command"));
}

// A copy to the PC that the host cancels ends in a write, not in a read: nothing is held and the
// host owes no data. The next command and the data phase after it (a copy to the device) are whole.
TEST(MtpReadAhead, ACancelInAWriteTakesNothingOfTheNextTransfer) {
    Reader r;
    r.ra.canceled(r.pair.dev);
    r.pair.sendRecord(command(0x100C));
    EXPECT_TRUE(r.readVec(512) == command(0x100C));
    std::vector<char> data = bytes(kPiece + 600, 19);
    r.pair.sendRecord(data.data(), kPiece);
    r.pair.sendRecord(data.data() + kPiece, 600);
    EXPECT_TRUE(r.readVec(2 * kPiece) == data);
}

// The server ends a data phase it didn't take (a failed create): the rest is read and dropped, so
// the host's transfer ends, and the next command comes through.
TEST(MtpReadAhead, AnUntakenDataPhaseIsDrained) {
    Reader r(32 << 20, 32768, 1000);
    std::vector<char> data = bytes(200 * kPiece + 5, 10);
    std::atomic<bool> hostOk{true};
    r.ra.readAhead(r.pair.dev, data.size());
    std::thread host([&] {
        for (size_t off = 0; off < data.size() && hostOk; off += kPiece)
            if (!r.pair.sendRecord(data.data() + off, std::min(kPiece, data.size() - off))) hostOk = false;
    });
    EXPECT_EQ(r.readVec(kPiece).size(), kPiece);
    r.ra.endReadAhead(r.pair.dev);
    host.join();
    EXPECT_TRUE(hostOk.load());
    r.pair.sendRecord(command(0x1003));
    EXPECT_TRUE(r.readVec(512) == command(0x1003));
}

// Nothing left of the phase: nothing is dropped, and nothing is read before it's asked for.
TEST(MtpReadAhead, AFinishedDataPhaseDropsNothing) {
    Reader r;
    std::vector<char> data = bytes(2 * kPiece, 11);
    r.ra.readAhead(r.pair.dev, data.size());
    r.pair.sendRecord(data.data(), kPiece);
    r.pair.sendRecord(data.data() + kPiece, kPiece);
    EXPECT_TRUE(r.readVec(data.size()) == data);
    r.ra.endReadAhead(r.pair.dev);
    r.pair.sendRecord("N", 1);
    std::this_thread::sleep_for(milliseconds(200));
    EXPECT_EQ(r.pair.waiting(), 1);
    EXPECT_EQ(r.readVec(kPiece).size(), 1u);
}

// Another thread (the control thread) ends a read that waits: a disabled function.
TEST(MtpReadAhead, WakeEndsAWaitingRead) {
    Reader r;
    std::thread other([&] {
        std::this_thread::sleep_for(milliseconds(200));
        r.stop = ESHUTDOWN;
        r.ra.wake();
    });
    auto t = steady_clock::now();
    char buf[512];
    errno = 0;
    EXPECT_EQ(r.read(buf, sizeof(buf)), -1);
    EXPECT_EQ(errno, ESHUTDOWN);
    EXPECT_LT(msSince(t), 1000);
    other.join();
    r.pair.sendRecord("x", 1);   // ends the read in flight
    EXPECT_TRUE(r.ra.stop());
}

// A host that aborts a transfer part-way (a canceled copy) leaves whole packets of it in the
// request in flight, and its next command, a short packet, ends that same request. The command is
// found at the read's end on a packet boundary, and only there.
TEST(MtpReadAhead, ACommandThatEndsAReadIsFound) {
    std::vector<char> c = command(0x1001);
    std::vector<char> v = bytes(3 * 512, 12);
    v.insert(v.end(), c.begin(), c.end());
    EXPECT_EQ(mtpusb::findCommand(v.data(), v.size(), 0), 3 * 512u);
    EXPECT_EQ(mtpusb::findCommand(v.data(), v.size(), 512), 3 * 512u);   // after what was taken
    EXPECT_EQ(mtpusb::findCommand(v.data(), v.size(), 3 * 512 + 1), mtpusb::kNotFound);
    EXPECT_EQ(mtpusb::findCommand(c.data(), c.size(), 0), 0u);
    std::vector<char> odd = bytes(3 * 512 + 4, 12);   // not on a packet boundary
    odd.insert(odd.end(), c.begin(), c.end());
    EXPECT_EQ(mtpusb::findCommand(odd.data(), odd.size(), 0), mtpusb::kNotFound);
    std::vector<char> data = bytes(3 * 512 + 12, 13);   // the short end of a data phase
    EXPECT_EQ(mtpusb::findCommand(data.data(), data.size(), 0), mtpusb::kNotFound);
    std::vector<char> five = command(0x100C);   // five parameters: 32 bytes
    five[0] = 32;
    five.resize(32, 0);
    std::vector<char> w = bytes(2 * 512, 14);
    w.insert(w.end(), five.begin(), five.end());
    EXPECT_EQ(mtpusb::findCommand(w.data(), w.size(), 0), 2 * 512u);
    five[0] = 36;   // no command is that long
    five.resize(36, 0);
    w = bytes(2 * 512, 14);
    w.insert(w.end(), five.begin(), five.end());
    EXPECT_EQ(mtpusb::findCommand(w.data(), w.size(), 0), mtpusb::kNotFound);
}

// A cancel in the middle of a data phase: the read in flight ends with the host's next command
// after packets of the aborted transfer. The packets are dropped and the command comes through.
TEST(MtpReadAhead, ACancelMidTransferKeepsTheCommandThatEndsARead) {
    Reader r;
    r.ra.readAhead(r.pair.dev, 10 * kPiece);
    r.pair.sendRecord(bytes(kPiece, 15));
    EXPECT_EQ(r.readVec(kPiece).size(), kPiece);
    r.stop = ECANCELED;
    char buf[512];
    errno = 0;
    EXPECT_EQ(r.read(buf, sizeof(buf)), -1);
    EXPECT_EQ(errno, ECANCELED);
    r.stop = 0;
    std::vector<char> c = command(0x1004);
    std::vector<char> request = bytes(5 * 512, 16);
    request.insert(request.end(), c.begin(), c.end());
    r.pair.sendRecord(request);
    EXPECT_TRUE(r.readVec(512) == c);
    EXPECT_TRUE(r.logged("Mtp: dropped 2560 bytes of an unfinished data phase before the next command"));
}

// The same in a read already held when the cancel is taken.
TEST(MtpReadAhead, ACancelKeepsAHeldCommandThatEndsARead) {
    Reader r;
    r.ra.readAhead(r.pair.dev, 10 * kPiece);
    r.pair.sendRecord(bytes(kPiece, 17));
    std::vector<char> c = command(0x1005);
    std::vector<char> request = bytes(2 * 512, 18);
    request.insert(request.end(), c.begin(), c.end());
    r.pair.sendRecord(request);
    std::this_thread::sleep_for(milliseconds(200));   // both held
    r.stop = ECANCELED;
    char buf[512];
    errno = 0;
    EXPECT_EQ(r.read(buf, sizeof(buf)), -1);
    EXPECT_EQ(errno, ECANCELED);
    r.stop = 0;
    EXPECT_TRUE(r.readVec(512) == c);
    EXPECT_TRUE(r.logged("Mtp: dropped " + std::to_string(kPiece + 1024) +
                         " bytes of an unfinished data phase before the next command"));
}

// stop() interrupts a read in flight (f_fs dequeues it), so no read is left on the endpoint to
// hold it and take the next session's first packet.
TEST(MtpReadAhead, StopInterruptsAReadInFlight) {
    Reader r(32 << 20, 0, 5000, SIGURG);
    r.ra.readAhead(r.pair.dev, 10 * kPiece);
    std::this_thread::sleep_for(milliseconds(100));
    auto t = steady_clock::now();
    EXPECT_TRUE(r.ra.stop(milliseconds(2000)));
    EXPECT_LT(msSince(t), 1000);
    EXPECT_FALSE(r.logged("left behind"));
    r.pair.sendRecord(command(0x1002));
    EXPECT_EQ(r.pair.waiting(), 12);   // still the endpoint's
}

// A non-blocking f_fs read fails with EAGAIN while another read holds the endpoint. With the
// endpoint up it is tried again until the transfer comes; a disabled endpoint's EAGAIN is passed on.
TEST(MtpReadAhead, AnEndpointHeldByAnotherReadIsWaitedOut) {
    std::atomic<bool> up{true};
    Reader r(32 << 20, 0, 5000, 0, [&up](int) { return up.load(); });
    fcntl(r.pair.dev, F_SETFL, fcntl(r.pair.dev, F_GETFL) | O_NONBLOCK);   // EAGAIN until a record comes
    std::thread host([&] {
        std::this_thread::sleep_for(milliseconds(200));
        r.pair.sendRecord("x", 1);
    });
    EXPECT_EQ(r.readVec(512).size(), 1u);
    host.join();
    EXPECT_TRUE(r.logged("Mtp: another read holds the USB endpoint; waiting for it"));
    up = false;
    char buf[512];
    errno = 0;
    EXPECT_EQ(r.read(buf, sizeof(buf)), -1);
    EXPECT_EQ(errno, EAGAIN);
}
