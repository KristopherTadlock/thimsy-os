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

// Linux's UsbTransfer seam (platform/seams/UsbTransfer.h; W40-D8b, CU-W40-D8-2): thimsy-session owns
// the gadget, so Nano applies nothing, and File Transfer is the session's idempotent usb:transfer:on.
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "SysSeams.h"
#include "compat_test_util.h"
#include "platform/seams/UsbTransfer.h"

using compat_test::ScratchDir;
namespace sysseams = nanolinux::sysseams;

namespace {

class LinuxUsbTransfer : public ::testing::Test {
 protected:
    ScratchDir dir;
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    }
    void TearDown() override { sysseams::setHooksForTest(sysseams::Hooks()); }
};

}  // namespace

TEST_F(LinuxUsbTransfer, NanoNeverSetsTheGadgetUp) {
    EXPECT_FALSE(nanoseam::usbtransfer::nanoSetsGadget());
}

TEST_F(LinuxUsbTransfer, EnsureOnAsksTheSession) {
    std::vector<std::string> requests;
    sysseams::Hooks h;
    h.sessionRequest = [&requests](const std::string& verb) { requests.push_back(verb); };
    sysseams::setHooksForTest(h);
    nanoseam::usbtransfer::ensureOn();
    nanoseam::usbtransfer::ensureOn();   // asked again: the same request, which the session keeps idempotent
    EXPECT_EQ(requests, (std::vector<std::string>{"usb:transfer:on", "usb:transfer:on"}));
}

// Without hooks the request goes through the control keys' sequence to the session's request key.
TEST_F(LinuxUsbTransfer, TheRequestIsWrittenToTheSessionKey) {
    std::vector<std::string> written;
    const int id = nanocompat::addPropertyObserver(
        sysseams::kRequestKey, [&written](std::string_view, std::string_view v) { written.emplace_back(v); });
    nanoseam::usbtransfer::ensureOn();
    nanocompat::removePropertyObserver(id);
    ASSERT_EQ(written.size(), 1u);
    const std::string& w = written[0];
    ASSERT_NE(w.find(':'), std::string::npos);
    EXPECT_EQ(w.substr(w.find(':') + 1), "usb:transfer:on");
}

// The transfer watch's responder (OA-81, mtp_plan.md 4.6): the session's umtprd, only while the
// session says a computer is connected.
TEST_F(LinuxUsbTransfer, TheResponderIsTheSessionsWhileConnected) {
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);   // nothing published
    property_set("sys.thimsy.usb.responder", "4242");
    property_set("sys.thimsy.usb.state", "connecting");
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);   // not configured yet: nothing moves
    property_set("sys.thimsy.usb.state", "connected");
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 4242);
    property_set("sys.thimsy.usb.responder", "");
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);   // the responder ended
    for (const char* bad : {"-5", "0", "42x", "x", "99999999999"}) {
        property_set("sys.thimsy.usb.responder", bad);
        EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0) << bad;
    }
    property_set("sys.thimsy.usb.responder", "4242");
    property_set("sys.thimsy.usb.state", "unplugged");
    EXPECT_EQ(nanoseam::usbtransfer::responderPid(), 0);   // a pid left behind is not measured
}
