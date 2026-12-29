// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The CardNotice module (modules/CardNotice.h): one wrong_table notice for each time a card or drive that
// volumes.json names in wrong_table is put in. Which disks are named is volume_policy_test's. And the notice for
// an NTFS drive that is read-only for what Windows left on it (CU-DRIVERS-4).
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

const char kUnclean[] = R"({"version": 1, "volumes": [{"dev": "/dev/sda1", "id": "01D7A5B2C3E4F506",
  "state": "mounted", "read_only": true, "read_only_why": "unclean"}]})";
const char kHibernated[] = R"({"version": 1, "volumes": [{"dev": "/dev/sda1", "id": "01D7A5B2C3E4F506",
  "state": "mounted", "read_only": true, "read_only_why": "hibernated"}]})";

// With the folder Session::init makes.
struct CardRig : Rig {
    CardRig() { EXPECT_TRUE(makeDirs(svc.root() + "/run/thimsy/session")); }
};

// The session's publishVolumes.
void publish(Rig* rig, const std::string& volumes) {
    static int serial = 0;
    ASSERT_TRUE(rig->svc.write(usb::kVolumesJson, volumes));
    rig->setKey(usb::kVolumesSerialKey, std::to_string(++serial));
}

std::string notices(Rig* rig) { return rig->svc.store().get(kToastKey); }

}  // namespace

TEST(CardNotice, SaysItOnceForACardThatIsPutIn) {
    CardRig rig;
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
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);   // the left-over partition is announced first
    rig.advance(1500);
    publish(&rig, R"({"version": 1, "volumes": [{"id": "9602-C755", "state": "mounted"}]})");
    rig.advance(60000);
    EXPECT_EQ(notices(&rig), "");
}

TEST(CardNotice, PutInAgainSaysItAgain) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    rig.svc.store().set(cardnotice::kShownKey, "1");   // Nano showed it
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "1");   // and may still be showing it
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "2");
}

TEST(CardNotice, TwoAtOnceAreOneNoticeAndASecondLaterIsAnother) {
    CardRig both;
    both.start(makeCardNoticeModule());
    publish(&both, kCardAndUsb);
    both.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&both), "1");

    CardRig later;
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
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    ASSERT_EQ(notices(&rig), "1");
    ASSERT_EQ(rig.svc.read(cardnotice::kToldFile), "mmcblk2\n");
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

TEST(CardNotice, AnNtfsDriveThatIsReadOnlySaysWhyOnce) {
    for (const auto& c : {std::make_pair(kUnclean, "drive_unclean"), std::make_pair(kHibernated, "drive_hibernated")}) {
        CardRig rig;
        rig.start(makeCardNoticeModule());
        publish(&rig, c.first);
        rig.advance(cardnotice::kStillMs);
        EXPECT_EQ(notices(&rig), "1");
        EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, c.second, "", 10000));
        rig.svc.store().set(cardnotice::kShownKey, "1");
        rig.host->stop();
        rig.start(makeCardNoticeModule());   // a session started again does not repeat it
        publish(&rig, c.first);
        rig.advance(60000);
        EXPECT_EQ(notices(&rig), "1");
        publish(&rig, kNothing);             // taken out, and put in again
        rig.advance(cardnotice::kStillMs);
        EXPECT_EQ(notices(&rig), "1");
        publish(&rig, c.first);
        rig.advance(cardnotice::kStillMs);
        EXPECT_EQ(notices(&rig), "2");
    }
}

TEST(CardNotice, AReadOnlyDriveWithNoReasonOrNotMountedSaysNothing) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    // A stick with a write-protect switch, a reason this build does not know, and a drive that did not mount.
    for (const char* v : {R"("state": "mounted", "read_only": true)",
                          R"("state": "mounted", "read_only": true, "read_only_why": "else")",
                          R"("state": "mount_failed", "read_only": true, "read_only_why": "unclean")"}) {
        publish(&rig, std::string(R"({"version": 1, "volumes": [{"dev": "/dev/sda1", )") + v + "}]}");
        rig.advance(60000);
        EXPECT_EQ(notices(&rig), "") << v;
    }
}

TEST(CardNotice, AReadOnlyDriveNobodyWasToldOfGoesWithItsNotice) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kUnclean);
    rig.advance(cardnotice::kStillMs);
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "1|hide");
}

TEST(CardNotice, AWrongTableAndAReadOnlyDriveAreSaidOneAfterTheOther) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    std::string both = kUnclean;
    both.insert(both.size() - 1, R"(, "wrong_table": ["mmcblk2"])");
    publish(&rig, both);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "wrong_table", "", 10000));
    rig.advance(cardnotice::kShownMs - 1);
    EXPECT_EQ(notices(&rig), "1");
    rig.advance(1);
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(2, "drive_unclean", "", 10000));
}

// Written while no Nano looked (a game was starting): the home would find it at its next start.
TEST(CardNotice, OneThatNobodySawGoesWithItsCard) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCardAndUsb);
    rig.advance(cardnotice::kStillMs);
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "1");   // one of the two is still in
    rig.host->stop();
    rig.start(makeCardNoticeModule());   // also when the session was started again meanwhile
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "1|hide");
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "2");
}

TEST(CardNotice, AnotherNoticeWrittenSinceStays) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    publish(&rig, kCard);
    rig.advance(cardnotice::kStillMs);
    ASSERT_TRUE(rig.svc.write(kToastPath, noticeJson(2, "battery_low", "20", 4000)));
    rig.svc.store().set(kToastKey, "2");
    publish(&rig, kNothing);
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "2");
}

TEST(CardNotice, NothingFromAListThatIsMissingOrBroken) {
    CardRig rig;
    rig.start(makeCardNoticeModule());
    rig.setKey(usb::kVolumesSerialKey, "900001");
    rig.advance(cardnotice::kStillMs);
    publish(&rig, "{\"wrong_table\": [");
    rig.advance(cardnotice::kStillMs);
    EXPECT_EQ(notices(&rig), "");
}
