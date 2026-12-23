// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The GameStore module (modules/GameStore.h, ROOT-ORDERS-3): which keys a game may read, that the
// copy follows the store, that a program reading it as a store finds the same values, and what a
// launch is given.
#include <sys/stat.h>

#include <string>

#include "gtest/gtest.h"
#include "modules/GameStore.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
namespace gs = thimsy::session::gamestore;

namespace {

const std::string kRun = std::string(gs::kRunDir) + "/";

unsigned modeOf(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 ? static_cast<unsigned>(st.st_mode & 07777) : 0u;
}

Env launchEnv(Rig& rig) {
    Env env;
    env.set("THIMSY_RUN_DIR", "/run/thimsy/props");   // a definition's own never stands
    rig.host->gameEnvironment(GameInfo(), env);
    return env;
}

}  // namespace

TEST(GameStoreKeys, WhatRunsInsideAGameReads) {
    for (const char* key : {"persist.gammaos.shader.enable", "sys.thimsy.shader.bundle", "persist.gammaos.bfi.enable",
                            "persist.gammaos.bfi.mode", "persist.gammaos.bfi.black_floor",
                            "persist.gammaos.refresh.lock", "persist.gammaos.refresh.rate",
                            "sys.gammaos.nano.launch_app", "sys.gammaos.nano.app_launched", "sys.thimsy.audio.card",
                            "sys.thimsy.audio.a2dp", "sys.thimsy.audio.headphones", "persist.sys.gammaeq.enable",
                            "persist.sys.spk.peq.pregain"}) {
        EXPECT_TRUE(gs::shown(key)) << key;
    }
}

TEST(GameStoreKeys, NoRequestNoAccountNoNetwork) {
    for (const char* key : {"sys.thimsy.session.request", "sys.thimsy.session.done", "sys.powerctl", "sys.thimsy.game.pid",
                            "sys.gammaos.nano.osk_req", "persist.thimsy.net.proxy", "persist.gammaos.nano.system_name",
                            "persist.gammaos.nano.ss_pass", "persist.gammaos.bfi", "persist.gammaos.shaderx",
                            "persist.sys.gammaeq", "persist.sys.gammaeq.", "persist.sys.gammaeqx", "persist.sys.spkr.x",
                            "ro.product.model", ""}) {
        EXPECT_FALSE(gs::shown(key)) << key;
    }
}

TEST(GameStore, StartCopiesTheKeysAndOnlyThose) {
    Rig rig;
    rig.svc.store().set("persist.gammaos.shader.enable", "1");
    rig.svc.store().set("persist.thimsy.net.proxy", "http://user:pass@proxy:1");
    rig.svc.store().set("sys.thimsy.audio.card", "1");
    rig.svc.store().set("sys.thimsy.session.request", "1:poweroff");
    rig.start(makeGameStoreModule());
    ASSERT_TRUE(rig.running("GameStore"));
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.gammaos.shader.enable=1\n");
    EXPECT_EQ(rig.svc.read(kRun + "sys.thimsy.audio.card"), "1");
    EXPECT_FALSE(rig.svc.exists(kRun + "sys.thimsy.session.request"));
}

TEST(GameStore, EveryoneMayReadItAndOnlyItsOwnerWrite) {
    Rig rig;
    rig.svc.store().set("sys.thimsy.audio.card", "1");
    const mode_t old = umask(077);
    rig.start(makeGameStoreModule());
    umask(old);
    const std::string root = rig.svc.root();
    EXPECT_EQ(modeOf(root + gs::kDir), 0755u);
    EXPECT_EQ(modeOf(root + gs::kRunDir), 0755u);
    EXPECT_EQ(modeOf(root + kRun + "ro"), 0755u);
    EXPECT_EQ(modeOf(root + gs::kPersistFile), 0644u);
    EXPECT_EQ(modeOf(root + kRun + "sys.thimsy.audio.card"), 0644u);
}

TEST(GameStore, FollowsAChangeWhileTheGamePlays) {
    Rig rig;
    rig.start(makeGameStoreModule());
    rig.setKey("sys.thimsy.audio.card", "2");
    EXPECT_EQ(rig.svc.read(kRun + "sys.thimsy.audio.card"), "2");
    rig.setKey("sys.thimsy.audio.card", "");
    EXPECT_FALSE(rig.svc.exists(kRun + "sys.thimsy.audio.card"));
    rig.setKey("persist.gammaos.bfi.enable", "1");
    rig.advance(0);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.gammaos.bfi.enable=1\n");
    rig.setKey("persist.gammaos.bfi.enable", "");
    rig.advance(0);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "");
}

// The EQ's switch in the Control Center and a speaker effect's slider, heard in the game being played
// (CU-EQ-5), and written once for a preset of many keys.
TEST(GameStore, FollowsTheEqualizerWhileTheGamePlays) {
    Rig rig;
    rig.start(makeGameStoreModule());
    rig.setKey("persist.sys.gammaeq.enable", "1");
    rig.advance(0);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.sys.gammaeq.enable=1\n");
    rig.setKey("persist.sys.spk.peq.pregain", "-3");
    rig.setKey("persist.sys.gammaeq.enable", "0");
    rig.advance(0);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.sys.gammaeq.enable=0\npersist.sys.spk.peq.pregain=-3\n");
    rig.setKey("persist.sys.spkr.x", "1");   // another's key: not copied
    rig.advance(0);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.sys.gammaeq.enable=0\npersist.sys.spk.peq.pregain=-3\n");
}

TEST(GameStore, ReadAsAStoreItGivesTheSameValues) {
    Rig rig;
    const std::string odd = "two\nlines \\ and a = sign";
    rig.svc.store().set("persist.gammaos.shader.params", odd);
    rig.svc.store().set("sys.thimsy.shader.bundle", "/run/thimsy/shaders/1");
    rig.start(makeGameStoreModule());
    ConfigStore::Roots roots;
    roots.persistFile = rig.svc.root() + gs::kPersistFile;
    roots.runDir = rig.svc.root() + gs::kRunDir;
    std::unique_ptr<ConfigStore> game = ConfigStore::open(roots);   // as thimsy-eq opens it
    ASSERT_NE(game, nullptr);
    EXPECT_EQ(game->get("persist.gammaos.shader.params"), odd);
    EXPECT_EQ(game->get("sys.thimsy.shader.bundle"), "/run/thimsy/shaders/1");
}

TEST(GameStore, ALaunchIsGivenItWithTheNewestValues) {
    Rig rig;
    rig.start(makeGameStoreModule());
    // Written by Nano just before its launch request: no change was told yet.
    rig.svc.store().set("persist.gammaos.refresh.rate", "120");
    rig.svc.store().set("sys.gammaos.nano.launch_app", "retroarch");
    const Env env = launchEnv(rig);
    EXPECT_EQ(env.get("THIMSY_RUN_DIR"), rig.svc.root() + gs::kRunDir);
    EXPECT_EQ(env.get("THIMSY_PERSIST_FILE"), rig.svc.root() + gs::kPersistFile);
    EXPECT_EQ(rig.svc.read(gs::kPersistFile), "persist.gammaos.refresh.rate=120\n");
    EXPECT_EQ(rig.svc.read(kRun + "sys.gammaos.nano.launch_app"), "retroarch");
    rig.svc.store().set("sys.gammaos.nano.launch_app", "");
    launchEnv(rig);
    EXPECT_FALSE(rig.svc.exists(kRun + "sys.gammaos.nano.launch_app"));
}

TEST(GameStore, WhatIsWrittenThereNeverComesBack) {
    Rig rig;
    rig.start(makeGameStoreModule());
    rig.svc.write(kRun + "sys.thimsy.session.request", "9:poweroff");
    rig.svc.write(gs::kPersistFile, "persist.gammaos.bfi.enable=1\n");
    rig.advance(1000);
    EXPECT_EQ(rig.svc.store().get("sys.thimsy.session.request"), "");
    EXPECT_EQ(rig.svc.store().get("persist.gammaos.bfi.enable"), "");
    EXPECT_TRUE(rig.svc.requests.empty());
}
