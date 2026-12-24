// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The CardNotice module (modules/CardNotice.h): one wrong_table notice for each time a card or drive that
// volumes.json names in wrong_table is put in. Which disks are named is volume_policy_test's.
#include <string>

#include "core/UsbGadget.h"
#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "modules/CardNotice.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

const char kToastPath[] = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
const char kNothing[] = R"({"version": 1, "volumes": []})";
const char kCard[] = R"({"version": 1, "volumes": [], "wrong_table": ["mmcblk2"]})";
const char kCardAndUsb[] = R"({"version": 1, "volumes": [], "wrong_table": ["mmcblk2", "sda"]})";

// The session's publishVolumes.
void publish(Rig* rig, const std::string& volumes) {
    static int serial = 0;
    ASSERT_TRUE(rig->svc.write(usb::kVolumesJson, volumes));
    rig->setKey(usb::kVolumesSerialKey, std::to_string(++serial));
}

std::string notices(Rig* rig) { return rig->svc.store().get(kToastKey); }

}  // namespace

TEST(CardNotice, SaysItOnceForACardThatIsPutIn) {
    Rig rig;
    rig.start(makeCardNoticeModule());
    ASSERT_TRUE(rig.running("CardNotice"));
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "");
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs - 1);
    EXPECT_EQ(notices(&rig), "");
    rig.advance(1);
    EXPECT_EQ(notices(&rig), "1");
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "wrong_table", "", 10000));
    // The list changes for something else while the card stays in.
    publish(&rig, R"({"version": 1, "volumes": [{"id": "9602-C755", "state": "mounted"}], "wrong_table": ["mmcblk2"]})");
    rig.advance(60000);
    EXPECT_EQ(notices(&rig), "1");
}

TEST(CardNotice, ADriveThatTurnsUpAMomentLaterMakesItNothing) {
    Rig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);   // the left-over partition is announced first
    rig.advance(1500);
    publish(&rig, R"({"version": 1, "volumes": [{"id": "9602-C755", "state": "mounted"}]})");
    rig.advance(60000);
    EXPECT_EQ(notices(&rig), "");
}

TEST(CardNotice, PutInAgainSaysItAgain) {
    Rig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "1");
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "2");
}

TEST(CardNotice, TwoAtOnceAreOneNoticeAndASecondLaterIsAnother) {
    Rig both;
    both.start(makeCardNoticeModule());
    publish(&both, kCardAndUsb);
    both.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&both), "1");

    Rig later;
    later.start(makeCardNoticeModule());
    publish(&later, kCard);
    later.advance(cardnotice::kStillMs);
    publish(&later, kCardAndUsb);
    later.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&later), "2");
    publish(&later, kCard);   // the USB drive is out, the card is still the one told of
    later.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&later), "2");
}

TEST(CardNotice, ASessionStartedAgainDoesNotRepeatIt) {
    Rig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    ASSERT_EQ(notices(&rig), "1");
    rig.host->stop();
    rig.start(makeCardNoticeModule());
    publish(&rig, kNothing);   // before its scan, in the same turn (Session::init)
    publish(&rig, kCard);
    rig.advance(60000);
    EXPECT_EQ(notices(&rig), "1");
    publish(&rig, kCardAndUsb);   // a drive put in since is still told of
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "2");
}

TEST(CardNotice, NothingFromAListThatIsMissingOrBroken) {
    Rig rig;
    rig.start(makeCardNoticeModule());
    rig.setKey(usb::kVolumesSerialKey, "900001");
    rig.advance(cardnotice::kStillMs);
    publish(&rig, "{\"wrong_table\": [");
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "");
}
