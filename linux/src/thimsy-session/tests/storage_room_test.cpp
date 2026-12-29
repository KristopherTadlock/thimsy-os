// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The StorageRoom module (modules/StorageRoom.h): storage_low and storage_full, once each, not over a game.
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Battery.h"
#include "modules/StorageRoom.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using namespace storageroom;

namespace {

constexpr uint64_t kMiB = 1024 * 1024;
const char kToastPath[] = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";

struct Card {
    Room room{4096 * kMiB, 2000 * kMiB};
    std::unique_ptr<Module> module() {
        return makeStorageRoomModule([this](const std::string&, Room* r) {
            *r = room;
            return true;
        });
    }
};

// Lets a module hold Nano for a launch.
class LaunchServices : public FakeServices {
 public:
    std::string holdNanoForLaunch() override { return ""; }
};

// Holds Nano for a launch and ends it, as the Launch module does.
class Launcher : public Module {
 public:
    const char* name() const override { return "Launch"; }
    bool start(Context& ctx) override {
        ctx_ = &ctx;
        return true;
    }
    Context* ctx_ = nullptr;
};

}  // namespace

TEST(StorageRoom, TheLimits) {
    EXPECT_EQ(lowLimit(244 * kMiB), 16 * kMiB);        // a card in use: 5 % would be 12
    EXPECT_EQ(lowLimit(4000 * kMiB), 200 * kMiB);
    EXPECT_EQ(lowLimit(100000 * kMiB), 500 * kMiB);    // Android's most
    EXPECT_EQ(stateOf({244 * kMiB, 16 * kMiB}), State::Ok);
    EXPECT_EQ(stateOf({244 * kMiB, 16 * kMiB - 1}), State::Low);
    EXPECT_EQ(stateOf({244 * kMiB, kMiB}), State::Full);
    EXPECT_EQ(stateOf({244 * kMiB, 0}), State::Full);
}

TEST(StorageRoom, SaysNothingWithRoom) {
    Rig rig;
    Card card;
    rig.start(card.module());
    ASSERT_TRUE(rig.running("StorageRoom"));
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}

TEST(StorageRoom, SaysLowThenFullOnceEach) {
    Rig rig;
    Card card;
    rig.start(card.module());
    card.room.available = 100 * kMiB;
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "storage_low", "", 10000));
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    card.room.available = 0;
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(2, "storage_full", "", 10000));
    card.room.available = 100 * kMiB;   // low again, on the way down from full: said already
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "2");
}

// A few files deleted and written again at the limit do not repeat it; room in between does.
TEST(StorageRoom, SaysItAgainOnlyAfterThereWasRoom) {
    Rig rig;
    Card card;
    card.room.available = 199 * kMiB;   // the limit is 204
    rig.start(card.module());
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    for (uint64_t mib : {250, 199, 300, 199}) {
        card.room.available = mib * kMiB;
        rig.advance(kPollMs);
    }
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
    card.room.available = 310 * kMiB;
    rig.advance(kPollMs);
    card.room.available = 199 * kMiB;
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "2");
}

TEST(StorageRoom, ASessionStartedAgainDoesNotRepeatIt) {
    Rig rig;
    Card card;
    card.room.available = 0;
    ASSERT_TRUE(rig.svc.write(kToldFile, "full"));
    rig.start(card.module());
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}

TEST(StorageRoom, WaitsForTheGamesEnd) {
    LaunchServices svc;
    Card card;
    std::vector<std::unique_ptr<Module>> mods;
    Launcher* launcher = new Launcher();
    mods.push_back(std::unique_ptr<Module>(launcher));
    mods.push_back(card.module());
    ModuleHost host(std::move(mods));
    host.start(svc);
    EXPECT_EQ(launcher->ctx_->holdNanoForLaunch(), "");
    svc.gamePgidValue = 900;
    card.room.available = 0;
    svc.clock += kPollMs;
    host.tick();
    svc.store().set(kWriteFailedKey, "1");
    host.keyChanged(kWriteFailedKey);
    EXPECT_EQ(svc.store().get(kToastKey), "");
    svc.gamePgidValue = 0;
    launcher->ctx_->launchEnded();
    EXPECT_EQ(svc.store().get(kToastKey), "");
    svc.clock += kAfterLaunchMs;
    host.tick();
    EXPECT_EQ(svc.read(kToastPath), noticeJson(1, "storage_full", "", 10000));
    EXPECT_EQ(svc.store().get(kWriteFailedKey), "");
    host.stop();
}

// A setting that could not be saved says so at once, also where root's reserve or an inode, not the free
// room, is what ran out.
TEST(StorageRoom, AFailedSettingSaysFullAtOnce) {
    Rig rig;
    Card card;
    rig.start(card.module());
    rig.setKey(kWriteFailedKey, "1");
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "storage_full", "", 10000));
    EXPECT_EQ(rig.svc.store().get(kWriteFailedKey), "");   // heard: the next failure is a change again
}

TEST(StorageRoom, NothingOnATmpfs) {
    Rig rig;
    Card card;
    card.room.available = 0;
    ASSERT_TRUE(rig.svc.write("/proc/mounts", "tmpfs /storage tmpfs rw 0 0\n"));
    rig.start(card.module());
    rig.setKey(kWriteFailedKey, "1");
    rig.advance(kPollMs);
    EXPECT_EQ(rig.svc.store().get(kToastKey), "");
}

// No room for a new file: the notice goes into the one that is there. The folder without write access
// stands for the full disk.
TEST(StorageRoom, TheNoticeIsWrittenOnAFullDisk) {
    if (geteuid() == 0) GTEST_SKIP() << "root writes anyway";
    Rig rig;
    Card card;
    ASSERT_TRUE(rig.svc.write(kToastPath, std::string(300, 'x')));
    const std::string file = rig.svc.root() + kToastPath;
    const std::string dir = file.substr(0, file.rfind('/'));
    ASSERT_EQ(chmod(dir.c_str(), 0555), 0);
    card.room.available = 0;
    rig.start(card.module());
    ASSERT_EQ(chmod(dir.c_str(), 0755), 0);
    EXPECT_EQ(rig.svc.read(kToastPath), noticeJson(1, "storage_full", "", 10000));
    EXPECT_EQ(rig.svc.store().get(kToastKey), "1");
}
