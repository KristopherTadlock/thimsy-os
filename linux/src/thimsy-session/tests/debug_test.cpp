// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Debug module (parity-14): D50ssh follows the two debugging switches,
// the credential rule refuses both without the user's own password or key,
// debug:password-set answers from the hash, and an untrusted Wi-Fi network
// gets one adb_wifi question (Deny turns Wireless Debugging off, Always
// trusts the BSSID).
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Debug.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
namespace debug = thimsy::session::debug;

namespace {

struct DebugRig {
    Rig rig;
    std::vector<std::string> ssh;
    std::string hash;
    std::string keys;
    std::pair<std::string, std::string> wifi;

    DebugRig() {
        debug::Hooks h;
        h.runSsh = [this](const std::string& a) { ssh.push_back(a); return 0; };
        h.hashText = [this] { return hash; };
        h.authorizedKeys = [this] { return keys; };
        h.wifiNow = [this] { return wifi; };
        debug::setHooksForTest(h);
        rig.start(thimsy::session::makeDebugModule());
    }
    ~DebugRig() { debug::setHooksForTest(debug::Hooks()); }
};

}  // namespace

TEST(DebugPure, CredentialRule) {
    EXPECT_FALSE(debug::credentialSet("", ""));
    EXPECT_FALSE(debug::credentialSet(debug::kDefaultHash, ""));
    EXPECT_TRUE(debug::credentialSet("$6$salt$hash", ""));
    EXPECT_TRUE(debug::credentialSet("", "ssh-ed25519 AAAA user@host\n"));
    EXPECT_FALSE(debug::credentialSet("  \n", " \n"));
}

TEST(DebugPure, TrustedList) {
    EXPECT_FALSE(debug::trustedContains("", "aa:bb:cc:dd:ee:ff"));
    std::string list = debug::trustedAdd("", "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(list, "aa:bb:cc:dd:ee:ff");
    EXPECT_TRUE(debug::trustedContains(list, "aa:bb:cc:dd:ee:ff"));
    EXPECT_EQ(debug::trustedAdd(list, "aa:bb:cc:dd:ee:ff"), list);
    list = debug::trustedAdd(list, "11:22:33:44:55:66");
    EXPECT_TRUE(debug::trustedContains(list, "11:22:33:44:55:66"));
}

TEST(DebugPure, PromptReplyNeedsTheNonceToAllow) {
    EXPECT_TRUE(debug::parsePromptReply("3.1|abc|answer|10|allow|20|always=1", 3, "abc").always);
    EXPECT_FALSE(debug::parsePromptReply("3.1|xyz|answer|10|allow|20|always=1", 3, "abc").answered);
    EXPECT_TRUE(debug::parsePromptReply("3.1|-|answer|10|deny|20|always=0", 3, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("4.1|abc|answer|10|allow|20|always=0", 3, "abc").answered);
}

TEST(DebugModule, SshFollowsTheSwitchesWithACredential) {
    DebugRig r;
    r.hash = "$6$salt$hash";
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.ssh, std::vector<std::string>{"start"});
    r.rig.setKey(debug::kSshEnabledKey, "1");   // already running: no second start
    EXPECT_EQ(r.ssh.size(), 1u);
    r.rig.setKey(debug::kUsbDebugKey, "0");     // wireless still on (no network yet: gate shut)
    EXPECT_EQ(r.ssh.size(), 1u);
    r.rig.setKey(debug::kSshEnabledKey, "0");
    EXPECT_EQ(r.ssh, (std::vector<std::string>{"start", "stop"}));
}

TEST(DebugModule, RefusesWithoutACredential) {
    DebugRig r;   // no hash, no key: the public default password
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_TRUE(r.ssh.empty());
    EXPECT_EQ(r.rig.svc.store().get(debug::kUsbDebugKey), "0");
    EXPECT_EQ(r.rig.ask("1:debug:password-set"), "error:no");
    r.keys = "ssh-ed25519 AAAA user@host\n";
    EXPECT_EQ(r.rig.ask("2:debug:password-set"), "ok");
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.ssh, std::vector<std::string>{"start"});
}

TEST(DebugModule, UntrustedNetworkIsAskedOnceDenyTurnsItOff) {
    DebugRig r;
    r.hash = "$6$salt$hash";
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string req = r.rig.svc.read("/storage/.config/thimsy/data/system/nano_prompt/current.json");
    EXPECT_NE(req.find("\"type\":\"adb_wifi\""), std::string::npos) << req;
    EXPECT_NE(req.find("aa:bb:cc:dd:ee:ff"), std::string::npos);
    EXPECT_EQ(r.rig.svc.store().get(debug::kTrustedNowKey), "0");
    // The reply Nano writes: the asked id, deny.
    const std::string id = r.rig.svc.store().get("sys.gammaos.prompt.req");
    r.rig.setKey("sys.gammaos.prompt.reply", id + "|-|answer|10|deny|20|always=0");
    EXPECT_EQ(r.rig.svc.store().get(debug::kSshEnabledKey), "0");
}

TEST(DebugModule, AlwaysTrustsTheNetwork) {
    DebugRig r;
    r.hash = "$6$salt$hash";
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string req = r.rig.svc.read("/storage/.config/thimsy/data/system/nano_prompt/current.json");
    const size_t np = req.find("\"nonce\":\"");
    ASSERT_NE(np, std::string::npos) << req;
    const std::string nonce = req.substr(np + 9, 16);
    const std::string id = r.rig.svc.store().get("sys.gammaos.prompt.req");
    r.rig.setKey("sys.gammaos.prompt.reply", id + "|" + nonce + "|answer|10|allow|20|always=1");
    EXPECT_EQ(r.rig.svc.store().get(debug::kTrustedNowKey), "1");
    EXPECT_TRUE(debug::trustedContains(r.rig.svc.store().get(debug::kTrustedKey), "aa:bb:cc:dd:ee:ff"));
    // Leaving the network turns Wireless Debugging off.
    r.wifi = {"", ""};
    r.rig.advance(5000);
    EXPECT_EQ(r.rig.svc.store().get(debug::kSshEnabledKey), "0");
}
