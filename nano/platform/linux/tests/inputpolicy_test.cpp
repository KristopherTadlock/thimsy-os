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

// The Linux input policy (InputPolicy.h) on a scratch property store, against a stand-in for
// padd's tap: a SOCK_SEQPACKET socket in the scratch directory that sends packets the way padd's
// TapServer does (8-byte {type, code, value} records, one packet per batch).

#include "InputPolicy.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <cutils/properties.h>

#include "NanoAbxy.h"
#include "compat_test_util.h"
#include "platform/seams/MenuFeed.h"

using namespace nanolinux::input;

namespace {

std::string intercept() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kInterceptKey, v, "<unset>");
    return v;
}

#pragma pack(push, 1)
struct Record {
    uint16_t type;
    uint16_t code;
    int32_t value;
};
#pragma pack(pop)
static_assert(sizeof(Record) == 8, "padd's TapRecord is 8 bytes");

// padd's side of the tap.
class Tap {
 public:
    explicit Tap(const std::string& path) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof addr.sun_path) return;
        memcpy(addr.sun_path, path.c_str(), path.size());
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (listen_ < 0) return;
        if (bind(listen_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 || listen(listen_, 4) != 0) {
            close(listen_);
            listen_ = -1;
        }
        path_ = path;
    }
    ~Tap() {
        dropClient();
        if (listen_ >= 0) {
            close(listen_);
            unlink(path_.c_str());
        }
    }
    bool ok() const { return listen_ >= 0; }
    bool accept() {
        client_ = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
        return client_ >= 0;
    }
    bool send(const std::vector<Record>& batch) {
        ssize_t n = ::send(client_, batch.data(), batch.size() * sizeof(Record), MSG_NOSIGNAL);
        return n == static_cast<ssize_t>(batch.size() * sizeof(Record));
    }
    bool sendRaw(const void* data, size_t size) {
        return ::send(client_, data, size, MSG_NOSIGNAL) == static_cast<ssize_t>(size);
    }
    // The next request packet from the client, "" when none is waiting (or "<eof>" once it closed).
    std::string recv() {
        char buf[64];
        ssize_t n = ::recv(client_, buf, sizeof buf, MSG_DONTWAIT);
        if (n == 0) return "<eof>";
        if (n < 0) return "";
        return std::string(buf, static_cast<size_t>(n));
    }
    void dropClient() {
        if (client_ >= 0) close(client_);
        client_ = -1;
    }

 private:
    std::string path_;
    int listen_ = -1;
    int client_ = -1;
};

class InputPolicyTest : public compat_test::StoreTest {
 protected:
    std::unique_ptr<LinuxInputPolicy> make() {
        Options o;
        o.tapPath = tapPath;
        return create(o);
    }
    std::string tapPath = dir_ / "padd-tap.sock";
};

TEST(LinuxInputPolicyKeys, PaddsNames) {
    // linux/src/thimsy-padd/src/io/Control.h's kInterceptKey and kDefaultTapPath.
    EXPECT_STREQ(kInterceptKey, "sys.thimsy.padd.intercept");
    EXPECT_STREQ(kDefaultTapPath, "/run/thimsy/padd-tap.sock");
}

TEST_F(InputPolicyTest, DevicesAreLeftAlone) {
    std::unique_ptr<LinuxInputPolicy> p = make();
    int fds[2];
    ASSERT_EQ(pipe(fds), 0);
    // Nothing is asked of the descriptor (a grab on a pipe would fail and log); nothing is set.
    p->deviceOpened(fds[0], "/dev/input/event0", nanoplat::InputPolicy::Opened::AtStart);
    p->deviceOpened(fds[0], "/dev/input/event0", nanoplat::InputPolicy::Opened::Hotplugged);
    p->deviceOpened(fds[0], "/dev/input/event0", nanoplat::InputPolicy::Opened::Swept);
    p->deviceClosing(fds[0]);
    EXPECT_EQ(fcntl(fds[0], F_GETFD), 0);  // still open, flags untouched
    EXPECT_EQ(intercept(), "<unset>");
    EXPECT_FALSE(p->silenced());
    close(fds[0]);
    close(fds[1]);
}

// The overlay runs beside a game, which may write to padd's pads (their force feedback): it reads
// them from the tap alone. The home reads every device.
TEST_F(InputPolicyTest, TheOverlayLeavesPaddsPadsAlone) {
    auto device = [this](const char* event, const char* phys) {
        const std::string d = dir_ / (std::string("sys/class/input/") + event + "/device");
        std::error_code ec;
        std::filesystem::create_directories(d, ec);
        ASSERT_FALSE(ec) << ec.message();
        FILE* f = fopen((d + "/phys").c_str(), "w");
        ASSERT_NE(f, nullptr);
        fprintf(f, "%s\n", phys);
        fclose(f);
    };
    device("event5", "thimsy-padd/p1");                       // Thimsy Gamepad
    device("event6", "thimsy-padd/p2");                       // Thimsy Player 2
    device("event16", "thimsy-padd/p16");                     // and the last one
    device("event7", "thimsy-padd/keys");
    device("event8", "thimsy-padd/mouse");
    device("event1", "gpio-keys/input0");
    Options o;
    o.tapPath = tapPath;
    o.sysDir = dir_ / "sys";
    o.overlay = true;
    std::unique_ptr<LinuxInputPolicy> overlay = create(o);
    EXPECT_FALSE(overlay->wantsDevice("/dev/input/event5"));
    EXPECT_FALSE(overlay->wantsDevice("/dev/input/event6"));
    EXPECT_FALSE(overlay->wantsDevice("/dev/input/event16"));
    EXPECT_TRUE(overlay->wantsDevice("/dev/input/event7"));
    EXPECT_TRUE(overlay->wantsDevice("/dev/input/event8"));
    EXPECT_TRUE(overlay->wantsDevice("/dev/input/event1"));
    EXPECT_TRUE(overlay->wantsDevice("/dev/input/event99"));   // no phys: a touchscreen, say
    o.overlay = false;
    std::unique_ptr<LinuxInputPolicy> home = create(o);
    EXPECT_TRUE(home->wantsDevice("/dev/input/event5"));
    EXPECT_TRUE(home->wantsDevice("/dev/input/event6"));
    EXPECT_TRUE(home->wantsDevice("/dev/input/event16"));
}

// The touchscreen's mounting for the DRM-direct home (W40-C10) comes from thimsy-prop's device keys
// for device.json's touch block. ro.* keys are written once, so one case per test.
TEST(LinuxInputPolicyKeys, TouchKeys) {
    EXPECT_STREQ(kTouchKey, "ro.thimsy.device.touch");
    EXPECT_STREQ(kTouchSwapKey, "ro.thimsy.device.touch.swap_xy");
    EXPECT_STREQ(kTouchInvertXKey, "ro.thimsy.device.touch.invert_x");
    EXPECT_STREQ(kTouchInvertYKey, "ro.thimsy.device.touch.invert_y");
}

TEST_F(InputPolicyTest, NoTouchscreenNoMount) {
    EXPECT_FALSE(make()->digitizerMount().known);
}

TEST_F(InputPolicyTest, ATouchscreenWithoutFlagsTurnsWithThePanel) {
    property_set(kTouchKey, "1");
    const nanotouch::DigitizerMount m = make()->digitizerMount();
    EXPECT_TRUE(m.known);
    EXPECT_TRUE(m.turnWithPanel);
    EXPECT_FALSE(m.swap || m.flipX || m.flipY);
}

TEST_F(InputPolicyTest, TheTouchBlocksFlagsAreTheCalibration) {
    property_set(kTouchKey, "1");
    property_set(kTouchSwapKey, "true");
    property_set(kTouchInvertYKey, "false");
    const nanotouch::DigitizerMount m = make()->digitizerMount();
    EXPECT_TRUE(m.known);
    EXPECT_FALSE(m.turnWithPanel);
    EXPECT_TRUE(m.swap);
    EXPECT_FALSE(m.flipX);
    EXPECT_FALSE(m.flipY);
}

// The RG ARC-D's: three written flags, all false, are a calibration too, not "nothing written": the
// kernel reports the picture's axes, and turning them back with the panel would be a quarter turn off.
TEST_F(InputPolicyTest, ThreeFalseFlagsAreTheUnturnedPicture) {
    property_set(kTouchKey, "1");
    property_set(kTouchSwapKey, "false");
    property_set(kTouchInvertXKey, "false");
    property_set(kTouchInvertYKey, "false");
    const nanotouch::DigitizerMount m = make()->digitizerMount();
    EXPECT_TRUE(m.known);
    EXPECT_FALSE(m.turnWithPanel);
    EXPECT_FALSE(m.swap || m.flipX || m.flipY);
}

// Dual Screen's menus over a game are touch-only only where a touchscreen can work them: thimsy-prop writes
// the key for touch.present true alone, so the RG ARC-S (false) has none and keeps the controller's menu.
TEST_F(InputPolicyTest, NoTouchKeyIsNoTouchscreen) {
    EXPECT_FALSE(make()->hasTouchscreen());
}

TEST_F(InputPolicyTest, TheTouchKeyIsATouchscreen) {
    property_set(kTouchKey, "1");
    EXPECT_TRUE(make()->hasTouchscreen());
}

TEST_F(InputPolicyTest, OnlyTheFirstTouchIsAskedFor) {
    std::unique_ptr<LinuxInputPolicy> p = make();
    EXPECT_TRUE(p->wantsTouchPress());
    p->touchPressed(10, 20, 10.0f, 20.0f);
    EXPECT_FALSE(p->wantsTouchPress());
}

// The intercept is a lease on the tap connection (CU-W40-D3-1): sys.thimsy.padd.intercept is padd's
// mirror and Nano never writes it, at start, while silenced or at the end.
TEST_F(InputPolicyTest, CreateLeavesTheMirrorAlone) {
    property_set(kInterceptKey, "1");  // padd's mirror of another client's lease: not ours to clear
    std::unique_ptr<LinuxInputPolicy> p = make();
    EXPECT_EQ(intercept(), "1");
    EXPECT_FALSE(p->silenced());
}

TEST_F(InputPolicyTest, SilenceAsksForTheLeaseOnTheTap) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    EXPECT_TRUE(p->silenced());
    EXPECT_GE(p->tapFd(), 0);
    EXPECT_EQ(nanoseam::menuFeedFd(), p->tapFd());
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), kTapLeaseOn);  // one packet, on the connection the menu reads
    EXPECT_EQ(tap.recv(), "");
    EXPECT_EQ(intercept(), "<unset>");  // the mirror is padd's to write

    p->silenceGamePad(true);  // again: nothing changes
    EXPECT_EQ(tap.recv(), "");

    p->silenceGamePad(false);
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);  // given back, then closed
    EXPECT_EQ(tap.recv(), "<eof>");
    EXPECT_EQ(intercept(), "<unset>");
}

TEST_F(InputPolicyTest, NoTapLeavesThePadToTheGame) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->silenceGamePad(true);
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
    std::vector<struct input_event> evs;
    EXPECT_EQ(p->readTap(&evs), 0u);
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
}

// padd not there at the moment the menu takes the pad (the session restarting it): the shared menu
// asks once, when drop_input changes, and is not told the lease failed. The menu feed's next reads
// ask again, so the menu gets its pad once padd is back (stack review round 2, I3).
TEST_F(InputPolicyTest, ALeaseNotTakenIsAskedAgainAtTheNextRead) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->silenceGamePad(true);
    EXPECT_FALSE(p->silenced());
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);  // asked again: still nobody
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);

    Tap tap(tapPath);  // padd is back
    ASSERT_TRUE(tap.ok());
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_TRUE(p->silenced());
    EXPECT_GE(p->tapFd(), 0);
    EXPECT_EQ(nanoseam::menuFeedFd(), p->tapFd());
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    EXPECT_EQ(tap.recv(), "");  // asked once

    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_KEY, BTN_START, 1}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 2u);  // the feed, as after a lease taken at once
    ASSERT_EQ(evs.size(), 2u);
    EXPECT_EQ(evs[0].code, BTN_START);

    p->silenceGamePad(false);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(tap.recv(), "<eof>");
}

// The silence no longer wanted (the menu closed before padd came back): nothing is asked later.
TEST_F(InputPolicyTest, ALeaseNoLongerWantedIsNotAskedAgain) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->silenceGamePad(true);
    p->silenceGamePad(false);
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_FALSE(tap.accept());  // never connected
}

// The parked overlay's standby connection made after the failed try (it is tried once a second):
// the next read asks for the lease on it, and a summon's record waiting there gives nothing back.
TEST_F(InputPolicyTest, ALeaseNotTakenIsAskedAgainOnTheStandbyConnection) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->silenceGamePad(true);
    EXPECT_FALSE(p->silenced());
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    p->standby(true);
    ASSERT_TRUE(tap.accept());
    const int standbyFd = p->tapFd();
    ASSERT_GE(standbyFd, 0);
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 1}, {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_TRUE(p->silenced());
    EXPECT_EQ(p->tapFd(), standbyFd);
    EXPECT_EQ(tap.recv(), kTapLeaseOn);  // asked, not given back
    EXPECT_EQ(tap.recv(), "");
}

TEST_F(InputPolicyTest, ReadTapTurnsPacketsIntoEvents) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());

    std::vector<struct input_event> evs;
    EXPECT_EQ(p->readTap(&evs), 0u);  // nothing yet; never blocks

    ASSERT_TRUE(tap.send({{EV_KEY, BTN_SOUTH, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{EV_ABS, ABS_HAT0Y, -1}, {EV_KEY, BTN_SOUTH, 0}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_EQ(p->readTap(&evs), 5u);
    ASSERT_EQ(evs.size(), 5u);
    EXPECT_EQ(evs[0].type, EV_KEY);
    EXPECT_EQ(evs[0].code, BTN_SOUTH);
    EXPECT_EQ(evs[0].value, 1);
    EXPECT_EQ(evs[1].type, EV_SYN);
    EXPECT_EQ(evs[1].code, SYN_REPORT);
    EXPECT_EQ(evs[2].type, EV_ABS);
    EXPECT_EQ(evs[2].code, ABS_HAT0Y);
    EXPECT_EQ(evs[2].value, -1);
    EXPECT_EQ(evs[3].value, 0);
    EXPECT_EQ(evs[4].type, EV_SYN);
    EXPECT_GT(evs[0].input_event_sec, 0);  // stamped when read
    // CLOCK_MONOTONIC, the rescue core's clock (as Android's evdev fds are,
    // EVIOCSCLOCKID in nano_rescue.cpp), not realtime, so forMenu compares
    // like with like. The stamp is the read time and the tap is leased only
    // from the open, so forMenu's before-the-open check does not fire on
    // Linux; the opening press's release is refused because the decoder
    // never saw its press.
    struct timespec mono, real;
    clock_gettime(CLOCK_MONOTONIC, &mono);
    clock_gettime(CLOCK_REALTIME, &real);
    EXPECT_LE(evs[0].input_event_sec, mono.tv_sec);
    EXPECT_LT(evs[0].input_event_sec, real.tv_sec - 1000000);

    // Appends; a record cut short at the packet's end is dropped.
    const Record whole[2] = {{EV_KEY, BTN_EAST, 1}, {EV_SYN, SYN_REPORT, 0}};
    unsigned char raw[sizeof whole + 3];
    memcpy(raw, whole, sizeof whole);
    memset(raw + sizeof whole, 0x7f, 3);
    ASSERT_TRUE(tap.sendRaw(raw, sizeof raw));
    EXPECT_EQ(p->readTap(&evs), 2u);
    ASSERT_EQ(evs.size(), 7u);
    EXPECT_EQ(evs[5].code, BTN_EAST);
}

TEST_F(InputPolicyTest, NotSilencedReadsNothing) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    std::vector<struct input_event> evs;
    EXPECT_EQ(p->readTap(&evs), 0u);
    EXPECT_FALSE(tap.accept());  // never connected
}

TEST_F(InputPolicyTest, ReconnectsWhenPaddComesBack) {
    std::unique_ptr<Tap> tap(new Tap(tapPath));
    ASSERT_TRUE(tap->ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap->accept());

    tap.reset();  // padd exits: the client sees the end of the stream
    std::vector<struct input_event> evs;
    EXPECT_EQ(p->readTap(&evs), 0u);
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_TRUE(p->silenced());  // still wanted
    EXPECT_EQ(p->readTap(&evs), 0u);  // still no padd: nothing, no error

    tap.reset(new Tap(tapPath));  // a restarted padd: it holds no lease for us
    ASSERT_TRUE(tap->ok());
    EXPECT_EQ(p->readTap(&evs), 0u);  // reconnects
    EXPECT_GE(p->tapFd(), 0);
    ASSERT_TRUE(tap->accept());
    EXPECT_EQ(tap->recv(), kTapLeaseOn);  // and asks again
    ASSERT_TRUE(tap->send({{EV_KEY, BTN_START, 1}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(p->readTap(&evs), 2u);
}

TEST_F(InputPolicyTest, DestroyClosesTheLeasedTap) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    {
        std::unique_ptr<LinuxInputPolicy> p = make();
        p->silenceGamePad(true);
        ASSERT_TRUE(tap.accept());
        ASSERT_EQ(tap.recv(), kTapLeaseOn);
    }
    EXPECT_EQ(tap.recv(), "<eof>");  // a closed connection: padd gives the lease back
    EXPECT_EQ(intercept(), "<unset>");
}

TEST_F(InputPolicyTest, ATooLongTapPathFails) {
    Options o;
    o.tapPath = std::string(200, 'x');
    std::unique_ptr<LinuxInputPolicy> p = create(o);
    p->silenceGamePad(true);
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(intercept(), "<unset>");
}

}  // namespace

TEST_F(InputPolicyTest, PadRecordsNameThePlayerAndReadItsPrint) {
    property_set("persist.gammaos.gamepad.abxy_swap", "0");
    nanoabxy::forget(nanoabxy::tapKey(1));
    nanoabxy::forget(nanoabxy::tapKey(2));
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());

    // The ARC (player 1, a Nintendo print, tag 1): printed A sits right, so padd sends BTN_EAST, and
    // the menu reads A. An Xbox pad (player 2, tag 2): its bottom button is A as sent. A summon
    // record passes through for the overlay.
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_EAST, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 2, 0}, {EV_MSC, MSC_SERIAL, 2}, {EV_KEY, BTN_SOUTH, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {kTapSummonRecord, 1, 7}, {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    std::vector<int> players;
    ASSERT_EQ(p->readTap(&evs, &players), 8u);
    EXPECT_EQ(players, (std::vector<int>{1, 1, 1, 2, 2, 2, 1, 1}));
    EXPECT_EQ(evs[1].code, BTN_A);
    EXPECT_EQ(evs[4].code, BTN_A);
    EXPECT_EQ(evs[6].type, kTapSummonRecord);
    EXPECT_EQ(evs[6].code, 1);
    EXPECT_EQ(evs[6].value, 7);

    // A release gets the code its press got, per pad.
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_EAST, 0}, {EV_SYN, SYN_REPORT, 0}}));
    evs.clear();
    ASSERT_EQ(p->readTap(&evs), 3u);
    EXPECT_EQ(evs[1].code, BTN_A);
    EXPECT_EQ(evs[1].value, 0);
}

// ABXY Swap is player 1's alone (owner56-1; OA-86): padd swaps only Thimsy Gamepad, so its swap is undone
// for player 1's records and no other's. An Xbox print (tag 2) for both: the swapped bottom button (A)
// comes as BTN_EAST from player 1; from another player BTN_EAST is the right button (B).
TEST_F(InputPolicyTest, TheSwapIsUndoneForPlayerOneOnly) {
    property_set("persist.gammaos.gamepad.abxy_swap", "1");
    nanoabxy::forget(nanoabxy::tapKey(1));
    nanoabxy::forget(nanoabxy::tapKey(2));
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());
    for (int player : {1, 2})
        ASSERT_TRUE(tap.send({{kTapPadRecord, (uint16_t)player, 0}, {EV_MSC, MSC_SERIAL, 2}, {EV_KEY, BTN_EAST, 1},
                              {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    ASSERT_EQ(p->readTap(&evs), 6u);
    EXPECT_EQ(evs[1].code, BTN_SOUTH);
    EXPECT_EQ(evs[4].code, BTN_EAST);
    property_set("persist.gammaos.gamepad.abxy_swap", "0");
}

TEST_F(InputPolicyTest, PadRecordsCarryEachPadsCodeFamily) {
    // OA-76 Q10: the pad record's value is the pad's code family (NanoPadStandard.h's PadCodes). The
    // ARC's top button (printed X, BTN_NORTH: Standard, 0) and an Xbox pad's (Y, 308 from xpad:
    // XInput, 1) both read as BTN_NORTH; the Xbox pad's left button (X, 307) as BTN_WEST.
    property_set("persist.gammaos.gamepad.abxy_swap", "0");
    nanoabxy::forget(nanoabxy::tapKey(1));
    nanoabxy::forget(nanoabxy::tapKey(2));
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_NORTH, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 2, 1}, {EV_MSC, MSC_SERIAL, 2}, {EV_KEY, 308, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 2, 1}, {EV_MSC, MSC_SERIAL, 2}, {EV_KEY, 307, 1}, {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    ASSERT_EQ(p->readTap(&evs), 9u);
    EXPECT_EQ(evs[1].code, BTN_NORTH);
    EXPECT_EQ(evs[4].code, BTN_NORTH);
    EXPECT_EQ(evs[7].code, BTN_WEST);
}

// padd could not send everything while Nano stood still, and says so as the kernel does (padd's
// TapServer::tellMissed). pollInput must get it as it came, to let go what the feed held; a button still
// down through it is let go later as the one it was pressed as.
TEST_F(InputPolicyTest, WhatPaddCouldNotSendIsToldToTheMenu) {
    property_set("persist.gammaos.gamepad.abxy_swap", "0");
    nanoabxy::forget(nanoabxy::tapKey(1));
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_EAST, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 0, 0}, {EV_SYN, SYN_DROPPED, 0}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_EAST, 0}, {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    ASSERT_EQ(nanoseam::readMenuFeed(&evs), 8u);
    EXPECT_EQ(evs[1].code, BTN_A);
    EXPECT_EQ(evs[3].type, EV_SYN);
    EXPECT_EQ(evs[3].code, SYN_DROPPED);
    EXPECT_EQ(evs[4].type, EV_SYN);
    EXPECT_EQ(evs[4].code, SYN_REPORT);
    EXPECT_EQ(evs[6].code, BTN_A);
    EXPECT_EQ(evs[6].value, 0);
}

// The menu's feed while silenced (nanoseam::readMenuFeed): the tap's events, a
// keyboard's keys as read (player 0, no pad state) and padd's summons as kMenuSummonEvent records.
TEST_F(InputPolicyTest, TheMenuFeedCarriesKeyboardsAndSummons) {
    static_assert(nanoseam::kMenuSummonEvent == kTapSummonRecord, "one number on both sides");
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());

    std::vector<struct input_event> evs;
    // A keyboard's batch: player 0. KEY_ENTER is not a face button, and BTN_SOUTH from player 0
    // is passed as read (no pad's print to read it by).
    ASSERT_TRUE(tap.send({{kTapPadRecord, 0, 0}, {EV_KEY, KEY_ENTER, 1}, {EV_KEY, BTN_SOUTH, 1},
                          {EV_SYN, SYN_REPORT, 0}}));
    std::vector<int> players;
    ASSERT_EQ(p->readTap(&evs, &players), 3u);
    EXPECT_EQ(evs[0].code, KEY_ENTER);
    EXPECT_EQ(evs[1].code, BTN_SOUTH);
    EXPECT_EQ(players, (std::vector<int>{0, 0, 0}));

    // A summon: the Applications view (code 2), seq 7.
    evs.clear();
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 2, 7}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_EQ(nanoseam::readMenuFeed(&evs), 2u);  // the seam reads the newest policy made
    EXPECT_EQ(evs[0].type, nanoseam::kMenuSummonEvent);
    EXPECT_EQ(evs[0].code, 2);
    EXPECT_EQ(evs[0].value, 7);
}

// The parked overlay's standby (CU-W40-D3-1, overlay.md 4.4): the tap stays connected with no lease,
// so padd's summon gives this Nano the lease at the chord; a lease it did not take is given back.
TEST_F(InputPolicyTest, StandbyKeepsTheTapWithoutALease) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    nanoseam::menuFeedStandby(true);
    EXPECT_FALSE(p->silenced());
    EXPECT_GE(p->tapFd(), 0);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);  // no feed while the game has the pad
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), "");  // connected, nothing asked

    // A summon while parked: padd's lease and record; then a batch sent under that lease, before
    // the menu took the pad. Both are dropped when it does, and the lease is asked on the same
    // connection.
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_KEY, BTN_SOUTH, 1}, {EV_SYN, SYN_REPORT, 0}}));
    const int standbyFd = p->tapFd();
    p->silenceGamePad(true);
    EXPECT_TRUE(p->silenced());
    EXPECT_EQ(p->tapFd(), standbyFd);
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);

    // Off: the lease given back, the connection kept for the next summon.
    p->silenceGamePad(false);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(tap.recv(), "");
    EXPECT_EQ(p->tapFd(), standbyFd);

    nanoseam::menuFeedStandby(false);
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_EQ(tap.recv(), "<eof>");
}

TEST_F(InputPolicyTest, StandbyGivesBackALeaseNotTaken) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->standby(true);
    ASSERT_TRUE(tap.accept());
    std::vector<struct input_event> evs;
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_KEY, BTN_SOUTH, 1}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);  // dropped; no summon, nothing to give back
    EXPECT_EQ(tap.recv(), "");
    // The menu came up touch-only (drop_input not set): the summon's lease is given back, at the
    // read after the one that found it (I4: that read can come before the overlay saw its show key).
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 2, 4}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_TRUE(evs.empty());
    EXPECT_EQ(tap.recv(), "");  // held for one more read
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_TRUE(evs.empty());
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_GE(p->tapFd(), 0);
    // Given back once: later reads with nothing waiting send nothing.
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(tap.recv(), "");
}

// Stack review round 2, I4: padd writes the show key, then sends the summon's record; the parked
// overlay reads the show key, then the feed. A summon between the two reads is found on the feed
// before the overlay knows of it. The lease stays with this Nano until its next pass, where the
// overlay shows and silences the pad: the lease is asked on the same connection and never given
// back in between, so the game never gets the pad for that pass.
TEST_F(InputPolicyTest, ASummonFoundBeforeTheShowKeyKeepsItsLease) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->standby(true);
    ASSERT_TRUE(tap.accept());
    const int standbyFd = p->tapFd();
    std::vector<struct input_event> evs;
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 9}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);  // the pass whose show key read 0
    EXPECT_EQ(tap.recv(), "");                     // nothing given back
    p->silenceGamePad(true);                       // the next pass: the overlay shows
    EXPECT_TRUE(p->silenced());
    EXPECT_EQ(p->tapFd(), standbyFd);
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    EXPECT_EQ(tap.recv(), "");
    // The menu closes: the lease given back once, by the hide, and nothing held over to the
    // reads that follow.
    p->silenceGamePad(false);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(tap.recv(), "");
}

// A second summon at the read that would give the first one's lease back holds it for one more read,
// and a connection that closes with a lease held gives it back by closing.
TEST_F(InputPolicyTest, AHeldSummonLeaseWaitsForAReadWithNoNewSummon) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->standby(true);
    ASSERT_TRUE(tap.accept());
    std::vector<struct input_event> evs;
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 1}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 2}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(tap.recv(), "");
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);

    // Held, then the standby connection closed (the overlay stopped standing by): closing is what
    // gives that lease back.
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 1, 3}, {EV_SYN, SYN_REPORT, 0}}));
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    p->standby(false);
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_EQ(tap.recv(), "<eof>");
}

// The home asks for no standby at every input poll (NanoMenu::menuFeedPoll), also while it holds the pad:
// that must not close the lease's connection under it.
TEST_F(InputPolicyTest, NoStandbyLeavesAHeldLeaseAlone) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    nanoseam::menuFeedStandby(false);
    EXPECT_TRUE(p->silenced());
    EXPECT_GE(p->tapFd(), 0);
    EXPECT_EQ(tap.recv(), "");  // open, and nothing given back
    p->silenceGamePad(false);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(tap.recv(), "<eof>");
}

TEST_F(InputPolicyTest, StandbyWithoutPaddIsQuiet) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->standby(true);
    EXPECT_EQ(p->tapFd(), -1);
    EXPECT_EQ(p->readStandby(), 0u);
    p->silenceGamePad(true);  // still tries the tap itself
    EXPECT_FALSE(p->silenced());
}

TEST_F(InputPolicyTest, TheSeamsReachTheNewestPolicy) {
    EXPECT_TRUE(nanoseam::menuFeedPresent());  // Linux has a feed whatever the policy: NanoMenu polls it
    std::unique_ptr<LinuxInputPolicy> a = make();
    EXPECT_EQ(active(), a.get());
    {
        std::unique_ptr<LinuxInputPolicy> b = make();
        EXPECT_EQ(active(), b.get());
    }
    EXPECT_EQ(active(), nullptr);  // the newest was destroyed: none, never a stale one
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_EQ(nanoseam::menuFeedFd(), -1);
    nanoseam::menuFeedStandby(true);  // a no-op
}

// Round 2's I1 (DECISIONS.md CU-REVIEW-45): beside each event, readTap gives the code a Custom
// Button Actions capture stores for it, from the key as padd sent it (after ABXY Swap and the pad's
// remap, as Thimsy Gamepad has it) and the pad's code family, not from the print the menu reads. With
// ABXY Swap on, the print and the sent key differ, and the capture stored the wrong button.
TEST_F(InputPolicyTest, TapEventsCarryTheCodeACaptureStores) {
    property_set("persist.gammaos.gamepad.abxy_swap", "1");
    nanoabxy::forget(nanoabxy::tapKey(1));
    nanoabxy::forget(nanoabxy::tapKey(2));
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);
    ASSERT_TRUE(tap.accept());

    // Player 1 (Standard family) sends the left and right buttons; player 2 (an xpad pad, XInput
    // family 1) sends 307, its left button; a keyboard (player 0) and a summon pass as read.
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_WEST, 1},
                          {EV_KEY, BTN_EAST, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 2, 1}, {EV_MSC, MSC_SERIAL, 2}, {EV_KEY, 307, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapPadRecord, 0, 0}, {EV_KEY, KEY_ENTER, 1}, {EV_SYN, SYN_REPORT, 0}}));
    ASSERT_TRUE(tap.send({{kTapSummonRecord, 2, 7}, {EV_SYN, SYN_REPORT, 0}}));
    std::vector<struct input_event> evs;
    std::vector<int> rules;
    ASSERT_EQ(p->readTap(&evs, nullptr, &rules), 11u);
    ASSERT_EQ(rules.size(), evs.size());
    // gammapad's codes: the left button is 307, the top 308, the others as gamepad.rst names them.
    EXPECT_EQ(rules[1], 307);      // player 1's BTN_WEST
    EXPECT_EQ(rules[2], BTN_EAST);
    EXPECT_EQ(rules[5], 307);      // player 2's left button, as XInput sends it
    EXPECT_EQ(rules[7], KEY_ENTER);
    EXPECT_EQ(rules[9], 2);        // the summon record's own code
    EXPECT_EQ(rules[0], evs[0].code);  // a pad record's MSC_SERIAL: as read
    // ABXY Swap moves the print of the left button to the top, so the old reading of the print
    // (ruleFromStandard of it) stored the top button's code: I1.
    EXPECT_EQ(evs[1].code, BTN_NORTH);
    EXPECT_NE(nanoabxy::ruleFromStandard(evs[1].code), rules[1]);

    // The seam passes the same codes through.
    ASSERT_TRUE(tap.send({{kTapPadRecord, 1, 0}, {EV_MSC, MSC_SERIAL, 1}, {EV_KEY, BTN_WEST, 0}, {EV_SYN, SYN_REPORT, 0}}));
    evs.clear();
    rules.clear();
    ASSERT_EQ(nanoseam::readMenuFeed(&evs, &rules), 3u);
    ASSERT_EQ(rules.size(), 3u);
    EXPECT_EQ(rules[1], 307);
    property_set("persist.gammaos.gamepad.abxy_swap", "0");
}
