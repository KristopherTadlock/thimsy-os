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

// The Linux GameMenu seam (../GameMenu.cpp, platform/seams/GameMenu.h; parity item 21): the Quick
// Menu's "<Emulator> Menu" row asks thimsy-padd for the game's menu action on the input policy's tap
// connection. While the menu holds the pad the lease is given back first ("intercept off") and
// "action menu" follows on the same connection, in that order, so padd runs the action only once the
// menu has let the pad go. A stand-in for padd's tap reads the packets as padd's TapServer does.

#include "InputPolicy.h"

#include <cutils/properties.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "compat_test_util.h"
#include "platform/seams/GameMenu.h"
#include "platform/seams/MenuFeed.h"

using namespace nanolinux::input;

namespace {

// padd's TapRecord (linux/src/thimsy-padd/src/io/Control.h).
struct Record {
    uint16_t type, code;
    int32_t value;
};
static_assert(sizeof(Record) == 8, "padd's TapRecord is 8 bytes");

// padd's side of the tap: one client at a time, its request packets read one by one.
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
        dropClient();
        client_ = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
        return client_ >= 0;
    }
    // The next request packet, "" when none is waiting, "<eof>" once the client closed.
    std::string recv() {
        char buf[64];
        ssize_t n = ::recv(client_, buf, sizeof buf, MSG_DONTWAIT);
        if (n == 0) return "<eof>";
        if (n < 0) return "";
        return std::string(buf, static_cast<size_t>(n));
    }
    // A Quick Menu summon, as padd's TapServer::sendSummon packs it.
    bool summon() {
        const Record batch[] = {{kTapPadRecord, 1, 0}, {kTapSummonRecord, 1, 1}, {EV_SYN, SYN_REPORT, 0}};
        return ::send(client_, batch, sizeof batch, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof batch);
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

class GameMenuTest : public compat_test::StoreTest {
 protected:
    std::unique_ptr<LinuxInputPolicy> make() {
        Options o;
        o.tapPath = tapPath;
        return create(o);
    }
    std::string tapPath = dir_ / "padd-tap.sock";
};

const std::string kActionMenu = std::string(kTapActionRequest) + "menu";

}  // namespace

TEST(LinuxGameMenuKeys, PaddsRequestWord) {
    // libthimsy's padd_settings.d/router.inc, which thimsy-padd's Router reads too.
    EXPECT_STREQ(kTapActionRequest, "action ");
    EXPECT_EQ(kActionMenu, "action menu");
}

TEST_F(GameMenuTest, LinuxCanRunTheAction) {
    EXPECT_TRUE(nanoseam::gameMenuActionPresent());
}

// The Quick Menu's Mouse Mode row (CU-ARCD-PAD-MENUS-5): not over the browser, which has a pointer of
// its own; thimsy-padd refuses the same (Router::updateMouse).
TEST_F(GameMenuTest, MouseModeIsNotOfferedOverTheBrowser) {
    EXPECT_TRUE(nanoseam::mouseModeRowOffered());
    property_set("sys.thimsy.game.browser", "1");
    EXPECT_FALSE(nanoseam::mouseModeRowOffered());
    property_set("sys.thimsy.game.browser", "0");
    EXPECT_TRUE(nanoseam::mouseModeRowOffered());
}

// With Controller Bindings off padd runs no Mouse Mode, so a row set On would do nothing.
TEST_F(GameMenuTest, MouseModeIsNotOfferedWithControllerBindingsOff) {
    property_set("sys.gammaos.bindings.enabled", "0");
    EXPECT_FALSE(nanoseam::mouseModeRowOffered());
    property_set("sys.gammaos.bindings.enabled", "1");
    EXPECT_TRUE(nanoseam::mouseModeRowOffered());
}

TEST_F(GameMenuTest, TheLeaseGoesBackThenTheActionOnTheSameConnection) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->silenceGamePad(true);  // the Quick Menu over the game
    ASSERT_TRUE(p->silenced());
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), kTapLeaseOn);

    EXPECT_TRUE(nanoseam::runGameMenuAction());
    EXPECT_EQ(tap.recv(), kTapLeaseOff);  // first the lease
    EXPECT_EQ(tap.recv(), kActionMenu);   // then the action, same connection
    EXPECT_EQ(tap.recv(), "<eof>");       // no standby: closed, padd reads the requests first
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(p->tapFd(), -1);

    // The menu's own give-back that follows (NanoMenu::emuMenuOpenFromQuickMenu) sends nothing more.
    p->silenceGamePad(false);
    EXPECT_FALSE(p->silenced());
}

TEST_F(GameMenuTest, TheStandbyConnectionIsKeptAfterTheAction) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    nanoseam::menuFeedStandby(true);  // the parked overlay
    ASSERT_TRUE(tap.accept());
    const int standbyFd = p->tapFd();
    ASSERT_GE(standbyFd, 0);
    p->silenceGamePad(true);
    EXPECT_EQ(tap.recv(), kTapLeaseOn);

    EXPECT_TRUE(nanoseam::runGameMenuAction());
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(tap.recv(), kActionMenu);
    EXPECT_EQ(tap.recv(), "");  // still connected, for the next summon
    EXPECT_FALSE(p->silenced());
    EXPECT_EQ(p->tapFd(), standbyFd);
    nanoseam::menuFeedStandby(false);
}

// The function button pressed while the Quick Menu closes for the row: padd's summon waits on the
// connection as the action is asked, and the overlay is raised again at once. The menu must have the pad.
TEST_F(GameMenuTest, AMenuRaisedAgainAtOnceTakesThePadAgain) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    nanoseam::menuFeedStandby(true);
    ASSERT_TRUE(tap.accept());
    p->silenceGamePad(true);
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    ASSERT_TRUE(tap.summon());

    EXPECT_TRUE(nanoseam::runGameMenuAction());
    p->silenceGamePad(false);
    EXPECT_EQ(tap.recv(), kTapLeaseOff);
    EXPECT_EQ(tap.recv(), kActionMenu);

    p->silenceGamePad(true);  // the raise
    EXPECT_EQ(tap.recv(), kTapLeaseOn);
    std::vector<struct input_event> evs;
    for (int pass = 0; pass < 3; ++pass) {
        EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);  // the old summon is dropped, not answered
        EXPECT_TRUE(p->silenced());
        EXPECT_EQ(tap.recv(), "");  // and the lease is not given back for it
    }
    nanoseam::menuFeedStandby(false);
}

// The row chosen by touch while padd restarts: the menu wanted the pad and never got it. The action goes
// to the padd that is back, and once the menu has let go nothing takes the pad from the game later.
TEST_F(GameMenuTest, AnActionAfterALeaseThatWasNeverTakenLeavesThePadToTheGame) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    p->silenceGamePad(true);
    EXPECT_FALSE(p->silenced());
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    EXPECT_TRUE(nanoseam::runGameMenuAction());
    p->silenceGamePad(false);
    ASSERT_TRUE(tap.accept());
    EXPECT_EQ(tap.recv(), kActionMenu);
    EXPECT_EQ(tap.recv(), "<eof>");
    std::vector<struct input_event> evs;
    EXPECT_EQ(nanoseam::readMenuFeed(&evs), 0u);
    EXPECT_FALSE(p->silenced());
    EXPECT_FALSE(tap.accept());  // no new connection, so no lease
}

TEST_F(GameMenuTest, NotSilencedTheActionGoesOnTheStandbyConnection) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    p->standby(true);
    ASSERT_TRUE(tap.accept());
    EXPECT_TRUE(p->requestGameAction("menu"));
    EXPECT_EQ(tap.recv(), kActionMenu);  // no lease to give back
    EXPECT_EQ(tap.recv(), "");
    EXPECT_GE(p->tapFd(), 0);
    p->standby(false);
}

TEST_F(GameMenuTest, WithNoConnectionANewOneCarriesTheAction) {
    Tap tap(tapPath);
    ASSERT_TRUE(tap.ok());
    std::unique_ptr<LinuxInputPolicy> p = make();
    EXPECT_TRUE(nanoseam::runGameMenuAction());
    ASSERT_TRUE(tap.accept());  // the connection made for it, already closed
    EXPECT_EQ(tap.recv(), kActionMenu);
    EXPECT_EQ(tap.recv(), "<eof>");
    EXPECT_EQ(p->tapFd(), -1);
}

TEST_F(GameMenuTest, NoPaddNothingAsked) {
    std::unique_ptr<LinuxInputPolicy> p = make();  // nothing listens at tapPath
    EXPECT_FALSE(nanoseam::runGameMenuAction());
    EXPECT_FALSE(p->silenced());
}

TEST_F(GameMenuTest, NoInputPolicyNothingAsked) {
    {
        std::unique_ptr<LinuxInputPolicy> p = make();
    }
    EXPECT_EQ(active(), nullptr);
    EXPECT_FALSE(nanoseam::runGameMenuAction());
}
