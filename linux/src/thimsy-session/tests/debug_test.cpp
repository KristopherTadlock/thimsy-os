// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Debug module (parity-14): D50ssh follows the two debugging switches, one action at a time;
// the credential rule refuses both without the user's own password or key and is published for
// Nano (sys.thimsy.ssh.credential); a password Nano leaves in its folder goes to
// thimsy-ssh-passwd; an untrusted Wi-Fi network gets one adb_wifi question in NanoPrompt's own
// shape (Deny turns Wireless Debugging off, Always trusts the BSSID, a question that no longer
// matters is cancelled); dev images keep D50ssh's default.
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Debug.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
namespace debug = thimsy::session::debug;

namespace {

constexpr const char kNonce[] = "0123456789abcdef";
constexpr const char kUserHash[] = "$6$usersalt$Q0mVtH0bd6gHq3HfY6U5O1";
constexpr const char kKeysFile[] = "/storage/.config/thimsy/home/root/.ssh/authorized_keys";
constexpr const char kRequestFile[] = "/storage/.config/thimsy/data/system/nano_prompt/current.json";

struct DebugRig {
    Rig rig;
    std::pair<std::string, std::string> wifi;
    int wifiReads = 0;

    explicit DebugRig(bool userHash = true, bool dev = false) {
        debug::Hooks h;
        h.wifiNow = [this] {
            ++wifiReads;
            return wifi;
        };
        h.nonce = [] { return std::string(kNonce); };
        debug::setHooksForTest(h);
        if (userHash) rig.svc.write(debug::kHashFile, std::string(kUserHash) + "\n");
        if (dev) rig.svc.write("/usr/share/thimsy/build.props", "ro.thimsy.build.type=dev\n");
        rig.start(thimsy::session::makeDebugModule());
    }
    ~DebugRig() { debug::setHooksForTest(debug::Hooks()); }

    std::string key(const char* k) { return rig.svc.store().get(k); }
    // The D50ssh actions started so far ("start", "stop").
    std::vector<std::string> ssh() const {
        std::vector<std::string> out;
        for (const SpawnSpec& s : rig.svc.spawned) {
            if (s.argv.size() == 2 && s.argv[0].find("D50ssh") != std::string::npos) out.push_back(s.argv[1]);
        }
        return out;
    }
    // Ends the n-th child with code.
    void finish(size_t n, int code) { ASSERT_TRUE(rig.svc.finish(n, code)); }
    // The id.seq of the question shown now.
    std::string shown() { return key(debug::kReqKey); }
    // n looks at the joined network, one every kWifiPollMs.
    void looks(int n) {
        for (int i = 0; i < n; ++i) rig.advance(debug::kWifiPollMs);
    }
    // The module's step as the device goes to sleep.
    void sleep() {
        for (const ModuleStep& s : rig.host->sleepSteps()) {
            if (s.phase == SleepPhase::PreSuspend) rig.host->runSleepStep(s.hook);
        }
    }
    // The module wrote a persist key itself: the session's watch on the persist file tells the
    // modules, as here.
    void sync() { rig.host->persistChanged(); }
};

}  // namespace

// ---- pure rules ----------------------------------------------------------------------------------

TEST(DebugPure, CredentialRule) {
    EXPECT_FALSE(debug::credentialSet("", ""));
    EXPECT_FALSE(debug::credentialSet(debug::kDefaultHash, ""));
    EXPECT_FALSE(debug::credentialSet(std::string(debug::kDefaultHash) + "\n", ""));
    EXPECT_TRUE(debug::credentialSet(std::string(kUserHash) + "\n", ""));
    EXPECT_TRUE(debug::credentialSet("", "ssh-ed25519 AAAA user@host\n"));
    EXPECT_FALSE(debug::credentialSet("  \n", " \n"));
    // What D50ssh would lock (not a hash) is no password of the user's.
    EXPECT_FALSE(debug::credentialSet("not a hash\n", ""));
    EXPECT_FALSE(debug::credentialSet("$6$salt$abc:0:0\n", ""));
    // Comments alone are no key.
    EXPECT_FALSE(debug::credentialSet("", "# my laptop\n\n  # another\n"));
    EXPECT_TRUE(debug::credentialSet("", "# my laptop\nssh-rsa AAAA x\n"));
}

TEST(DebugPure, ValidHashIsD50sshs) {
    EXPECT_TRUE(debug::validHash(kUserHash));
    EXPECT_TRUE(debug::validHash(debug::kDefaultHash));
    // The script's pattern asks for one more character after the second '$', whatever it is.
    EXPECT_TRUE(debug::validHash("$6$x$"));
    for (const char* bad : {"", "$6$", "plain$6$x$y", "$6$s a$h", "$6$s$h\n", "$A$s$h", "$6$s$h:"})
        EXPECT_FALSE(debug::validHash(bad)) << bad;
}

TEST(DebugPure, TrustedList) {
    EXPECT_FALSE(debug::trustedContains("", "aa:bb:cc:dd:ee:ff"));
    EXPECT_FALSE(debug::trustedContains("aa:bb:cc:dd:ee:ff", ""));
    std::string list = debug::trustedAdd("", "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(list, "aa:bb:cc:dd:ee:ff\n");
    EXPECT_TRUE(debug::trustedContains(list, "aa:bb:cc:dd:ee:ff"));
    EXPECT_EQ(debug::trustedAdd(list, "aa:bb:cc:dd:ee:ff"), list);
    list = debug::trustedAdd(list, "11:22:33:44:55:66");
    EXPECT_EQ(list, "aa:bb:cc:dd:ee:ff\n11:22:33:44:55:66\n");
    EXPECT_TRUE(debug::trustedContains(list, "11:22:33:44:55:66"));
    EXPECT_TRUE(debug::trustedContains(" aa:bb:cc:dd:ee:ff , x", "AA:BB:CC:DD:EE:FF"));
    EXPECT_EQ(debug::trustedAdd("x", "11:22:33:44:55:66"), "x\n11:22:33:44:55:66\n");
    EXPECT_EQ(debug::trustedAdd("", " "), "");
    // More than a store key could hold (91 bytes: five BSSIDs) is kept.
    list.clear();
    for (int i = 0; i < 20; ++i) {
        char b[18];
        snprintf(b, sizeof b, "aa:bb:cc:dd:ee:%02x", i);
        list = debug::trustedAdd(list, b);
    }
    EXPECT_TRUE(debug::trustedContains(list, "aa:bb:cc:dd:ee:00"));
    EXPECT_TRUE(debug::trustedContains(list, "aa:bb:cc:dd:ee:13"));
}

// NanoPrompt's parseRequest (nano/NanoPrompt.cpp) needs every field, options and default
// included: the request is pinned field for field (I5: Nano's parser is not linked here).
TEST(DebugPure, PromptRequestIsNanoPromptsShape) {
    EXPECT_EQ(debug::promptRequestJson(42, kNonce, "Home \"5G\"", "aa:bb:cc:dd:ee:ff"),
              "{\"v\":1,\"id\":42,\"type\":\"adb_wifi\",\"nonce\":\"0123456789abcdef\",\"timeout_ms\":120000,"
              "\"args\":{\"ssid\":\"Home \\\"5G\\\"\",\"bssid\":\"aa:bb:cc:dd:ee:ff\"},"
              "\"checkbox\":{\"id\":\"always\"},\"options\":[\"deny\",\"allow\"],\"default\":\"deny\"}");
    // Control characters are escaped, never written raw.
    EXPECT_NE(debug::promptRequestJson(1, kNonce, "a\nb", "aa:bb:cc:dd:ee:ff").find("a\\u000ab"), std::string::npos);
}

// Nano's replyAnswer: seven fields, the always flag last.
TEST(DebugPure, PromptReplyNeedsTheNonceToAllow) {
    debug::PromptReply r = debug::parsePromptReply("3.1|abc|answer|10|allow|20|always=1", 3, 1, "abc");
    EXPECT_TRUE(r.answered);
    EXPECT_TRUE(r.allow);
    EXPECT_TRUE(r.always);
    r = debug::parsePromptReply("3.1|abc|answer|10|allow|20|always=0", 3, 1, "abc");
    EXPECT_TRUE(r.allow);
    EXPECT_FALSE(r.always);
    EXPECT_FALSE(debug::parsePromptReply("3.1|xyz|answer|10|allow|20|always=1", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|-|answer|10|allow|20|always=1", 3, 1, "").answered);
    r = debug::parsePromptReply("3.1|-|answer|10|deny|20|always=0", 3, 1, "abc");
    EXPECT_TRUE(r.answered);
    EXPECT_FALSE(r.allow);
    // Another request, another show, or not an answer at all.
    EXPECT_FALSE(debug::parsePromptReply("4.1|abc|answer|10|allow|20|always=0", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("31.1|abc|answer|10|allow|20|always=0", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.2|abc|answer|10|allow|20|always=0", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|-|shown|10", 3, 1, "abc").answered);
    // Malformed fields.
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|10|allow|20", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|10|allow|20|always=1|x", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|x|allow|20|always=1", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|10|allow||always=1", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|10|yes|20|always=1", 3, 1, "abc").answered);
    EXPECT_FALSE(debug::parsePromptReply("3.1|abc|answer|10|allow|20|always=2", 3, 1, "abc").answered);
}

TEST(DebugPure, NoncePasswordLineAndWpaStatus) {
    EXPECT_TRUE(debug::validNonce(kNonce));
    for (const char* bad : {"", "0123456789ABCDEF", "0123456789abcde", "0123456789abcdefa", "../../etc/passwdx"})
        EXPECT_FALSE(debug::validNonce(bad)) << bad;
    std::string line;
    ASSERT_TRUE(debug::passwordLine("s3cret pass\r\nignored\n", &line));
    EXPECT_EQ(line, "s3cret pass");
    EXPECT_FALSE(debug::passwordLine("\nx\n", &line));
    EXPECT_FALSE(debug::passwordLine("", &line));
    EXPECT_FALSE(debug::passwordLine(std::string("a\0b\n", 4), &line));
    const auto joined = debug::parseWpaStatus("bssid=aa:bb:cc:dd:ee:ff\nfreq=2412\nssid=Home\nid=0\n"
                                              "mode=station\nwpa_state=COMPLETED\nip_address=192.168.1.5\n");
    EXPECT_EQ(joined.first, "Home");
    EXPECT_EQ(joined.second, "aa:bb:cc:dd:ee:ff");
    EXPECT_TRUE(debug::parseWpaStatus("bssid=aa:bb:cc:dd:ee:ff\nssid=Home\nwpa_state=ASSOCIATING\n").second.empty());
    EXPECT_TRUE(debug::parseWpaStatus("wpa_state=DISCONNECTED\n").second.empty());
}

// The question names the network as the user knows it: STATUS escapes every letter that is not ASCII.
TEST(DebugPure, TheNetworksNameIsReadable) {
    const auto name = [](const std::string& escaped) {
        return debug::parseWpaStatus("bssid=aa:bb:cc:dd:ee:ff\nssid=" + escaped + "\nwpa_state=COMPLETED\n").first;
    };
    EXPECT_EQ(name("Caf\\xc3\\xa9 \\\"5G\\\""), "Caf\xc3\xa9 \"5G\"");
    EXPECT_EQ(name("a\\\\xc3"), "a\\xc3");       // a backslash in the name itself
    EXPECT_EQ(name("a\\x00\\n\\x1b"), "a\\x00\\n\\x1b");   // control characters stay escaped
    EXPECT_EQ(name("a\\xc"), "a\\xc");           // cut short: as it was
    EXPECT_EQ(name("a\\"), "a\\");
}

// ---- the module ----------------------------------------------------------------------------------

TEST(DebugModule, SshFollowsTheSwitchesOneActionAtATime) {
    DebugRig r;
    // The first look always acts: both switches off, so SSH is stopped (a session that started
    // again after a switch went off).
    EXPECT_EQ(r.ssh(), std::vector<std::string>{"stop"});
    EXPECT_EQ(r.key(debug::kCredentialKey), "1");
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.ssh().size(), 1u);   // the stop still runs: the start waits for it
    r.finish(0, 0);
    EXPECT_EQ(r.ssh(), (std::vector<std::string>{"stop", "start"}));
    r.rig.setKey(debug::kSshEnabledKey, "1");   // already starting: nothing more
    r.finish(1, 0);
    EXPECT_EQ(r.ssh().size(), 2u);
    r.rig.setKey(debug::kUsbDebugKey, "0");     // Wireless still on
    EXPECT_EQ(r.ssh().size(), 2u);
    r.rig.setKey(debug::kSshEnabledKey, "0");
    EXPECT_EQ(r.ssh(), (std::vector<std::string>{"stop", "start", "stop"}));
    // Turned on and off again while the stop runs: the latest wish wins once it ends.
    r.rig.setKey(debug::kUsbDebugKey, "1");
    r.rig.setKey(debug::kUsbDebugKey, "0");
    r.finish(2, 0);
    EXPECT_EQ(r.ssh().size(), 3u);
}

TEST(DebugModule, AStartThatFailsIsNotRetriedUntilASwitchChanges) {
    DebugRig r;
    r.finish(0, 0);
    r.rig.setKey(debug::kUsbDebugKey, "1");
    r.finish(1, 1);   // port 22 taken
    EXPECT_TRUE(r.rig.svc.logged("D50ssh start exited 1"));
    r.rig.advance(60000);
    EXPECT_EQ(r.ssh().size(), 2u);
    r.rig.setKey(debug::kSshEnabledKey, "1");
    EXPECT_EQ(r.ssh(), (std::vector<std::string>{"stop", "start", "start"}));
}

TEST(DebugModule, RefusesWithoutACredential) {
    DebugRig r(false);   // no hash, no key: the public default password
    EXPECT_EQ(r.key(debug::kCredentialKey), "0");
    r.finish(0, 0);
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.ssh(), std::vector<std::string>{"stop"});
    EXPECT_EQ(r.key(debug::kUsbDebugKey), "0");
    r.sync();
    EXPECT_EQ(r.rig.ask("1:debug:password-set"), "error:no");
    // A key the user put in root's home (the data partition's copy) is a credential.
    r.rig.svc.write(kKeysFile, "ssh-ed25519 AAAA user@host\n");
    EXPECT_EQ(r.rig.ask("2:debug:password-set"), "ok");
    EXPECT_EQ(r.key(debug::kCredentialKey), "1");
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.ssh(), (std::vector<std::string>{"stop", "start"}));
}

TEST(DebugModule, AKeysFileThroughALinkIsNoCredential) {
    DebugRig r(false);
    r.rig.svc.write("/elsewhere/authorized_keys", "ssh-ed25519 AAAA user@host\n");
    r.rig.svc.write("/storage/.config/thimsy/home/root/.keep", "");
    ASSERT_EQ(symlink((r.rig.svc.root() + "/elsewhere").c_str(),
                      (r.rig.svc.root() + "/storage/.config/thimsy/home/root/.ssh").c_str()),
              0);
    EXPECT_EQ(r.rig.ask("1:debug:password-set"), "error:no");
}

TEST(DebugModule, SetsThePasswordNanoLeftInItsFolder) {
    DebugRig r(false);
    r.finish(0, 0);
    const std::string file = std::string(debug::kNanoDir) + "/sshpw." + kNonce;
    ASSERT_TRUE(r.rig.svc.write(file, "s3cret pass\n"));
    EXPECT_EQ(r.rig.ask(std::string("5:debug:set-password:") + kNonce), "");   // answered when it ends
    EXPECT_FALSE(r.rig.svc.exists(file));   // taken at once
    ASSERT_EQ(r.rig.svc.spawned.size(), 2u);
    const SpawnSpec& s = r.rig.svc.spawned[1];
    ASSERT_EQ(s.argv.size(), 2u);
    EXPECT_NE(s.argv[0].find("/usr/sbin/thimsy-ssh-passwd"), std::string::npos);
    EXPECT_EQ(s.argv[1], "--stdin");
    EXPECT_TRUE(static_cast<bool>(s.preExec));   // the line goes on stdin
    for (const std::string& a : s.argv) EXPECT_EQ(a.find("s3cret"), std::string::npos);
    for (const std::string& e : s.env) EXPECT_EQ(e.find("s3cret"), std::string::npos);
    // A second one while it runs is refused.
    ASSERT_TRUE(r.rig.svc.write(file, "other\n"));
    EXPECT_EQ(r.rig.ask(std::string("6:debug:set-password:") + kNonce), "error:a password is being set");
    // The tool stored the hash.
    r.rig.svc.write(debug::kHashFile, std::string(kUserHash) + "\n");
    r.finish(1, 0);
    ASSERT_FALSE(r.rig.svc.answers.empty());
    EXPECT_EQ(r.rig.svc.answers.back(), "5:ok");
    EXPECT_EQ(r.key(debug::kCredentialKey), "1");
    // The tool failed: the answer says so.
    r.rig.svc.write(file, "again\n");
    EXPECT_EQ(r.rig.ask(std::string("7:debug:set-password:") + kNonce), "");
    r.finish(2, 1);
    EXPECT_EQ(r.rig.svc.answers.back(), "7:error:thimsy-ssh-passwd exited 1");
}

TEST(DebugModule, SetPasswordTakesOnlyNanosOwnFile) {
    DebugRig r(false);
    EXPECT_EQ(r.rig.ask("1:debug:set-password:0123456789ABCDEF"), "error:bad nonce");
    r.rig.svc.write(std::string(debug::kNanoDir) + "/heartbeat", "");   // Nano's folder, as the session makes it
    EXPECT_EQ(r.rig.ask(std::string("2:debug:set-password:") + kNonce), "error:no password file");
    const std::string file = std::string(debug::kNanoDir) + "/sshpw." + kNonce;
    r.rig.svc.write(file, std::string(300, 'x'));   // over 256 bytes
    EXPECT_EQ(r.rig.ask(std::string("3:debug:set-password:") + kNonce),
              "error:the password file is not one Nano made");
    EXPECT_FALSE(r.rig.svc.exists(file));
    r.rig.svc.write("/storage/secret", "root's own\n");
    ASSERT_EQ(symlink((r.rig.svc.root() + "/storage/secret").c_str(), (r.rig.svc.root() + file).c_str()), 0);
    EXPECT_EQ(r.rig.ask(std::string("4:debug:set-password:") + kNonce), "error:no password file");
    struct stat st;
    EXPECT_NE(lstat((r.rig.svc.root() + file).c_str(), &st), 0);   // the link went
    r.rig.svc.write(file, "\n");
    EXPECT_EQ(r.rig.ask(std::string("5:debug:set-password:") + kNonce), "error:empty password");
    EXPECT_EQ(r.rig.svc.spawned.size(), 1u);   // only the first look's stop
}

TEST(DebugModule, NoPollWhileWirelessDebuggingIsOff) {
    DebugRig r;
    r.finish(0, 0);
    r.rig.setKey(debug::kUsbDebugKey, "1");
    EXPECT_EQ(r.rig.host->nextDeadline(), thimsy::session::kNever);
    EXPECT_EQ(r.wifiReads, 0);
}

TEST(DebugModule, UntrustedNetworkIsAskedOnceDenyTurnsItOff) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    EXPECT_EQ(r.wifiReads, 1);   // read at once
    const std::string id = r.shown();
    ASSERT_EQ(id.substr(id.size() - 2), ".1");
    const long long n = std::stoll(id.substr(0, id.size() - 2));
    EXPECT_EQ(r.rig.svc.read(kRequestFile), debug::promptRequestJson(n, kNonce, "Home", "aa:bb:cc:dd:ee:ff"));
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.rig.advance(debug::kWifiPollMs);   // the same network: not asked again
    EXPECT_EQ(r.wifiReads, 2);
    EXPECT_EQ(r.shown(), id);
    r.rig.setKey(debug::kReplyKey, id + "|-|answer|10|deny|20|always=0");
    EXPECT_EQ(r.shown(), id + "|cancel");   // answered: no other Nano shows it again
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "0");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.rig.advance(debug::kWifiPollMs);   // off: no more reads
    EXPECT_EQ(r.wifiReads, 2);
}

TEST(DebugModule, AlwaysTrustsTheNetworkAndLeavingTurnsItOff) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string id = r.shown();
    // A reply with another nonce is no answer.
    r.rig.setKey(debug::kReplyKey, id + "|fedcba9876543210|answer|10|allow|20|always=1");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.rig.setKey(debug::kReplyKey, id + "|" + kNonce + "|answer|10|allow|20|always=1");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
    EXPECT_TRUE(debug::trustedContains(r.rig.svc.read(debug::kTrustedFile), "aa:bb:cc:dd:ee:ff"));
    struct stat st;
    ASSERT_EQ(stat((r.rig.svc.root() + debug::kTrustedFile).c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    // Leaving the network turns Wireless Debugging off.
    r.wifi = {"", ""};
    r.looks(debug::kLeftLooks);
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "0");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.sync();
    // On again on that network: trusted, nothing asked.
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
    EXPECT_EQ(r.shown(), id + "|cancel");
}

TEST(DebugModule, AllowOnceIsForThisNetworkOnly) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string first = r.shown();
    r.rig.setKey(debug::kReplyKey, first + "|" + kNonce + "|answer|10|allow|20|always=0");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
    EXPECT_EQ(r.shown(), first + "|cancel");   // answered: a game's overlay does not ask it again
    EXPECT_EQ(r.rig.svc.read(debug::kTrustedFile), "");
    r.wifi = {"Cafe", "11:22:33:44:55:66"};
    r.rig.advance(debug::kWifiPollMs);
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    EXPECT_NE(r.shown(), first + "|cancel");   // a new question for the new network
    EXPECT_EQ(r.shown().find("cancel"), std::string::npos);
}

// A roam, or a wpa_supplicant that starts again: a few looks without a network are no leaving, but
// nobody is admitted meanwhile.
TEST(DebugModule, AShortLossOfWifiKeepsWirelessDebuggingOn) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string id = r.shown();
    r.rig.setKey(debug::kReplyKey, id + "|" + kNonce + "|answer|10|allow|20|always=0");
    ASSERT_EQ(r.key(debug::kTrustedNowKey), "1");
    for (int round = 0; round < 2; ++round) {   // the count starts again each time
        r.wifi = {"", ""};
        r.looks(1);
        EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
        r.rig.setKey(debug::kUsbDebugKey, round == 0 ? "1" : "0");   // another look at the switches opens nothing
        EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
        r.looks(debug::kLeftLooks - 2);
        EXPECT_EQ(r.key(debug::kSshEnabledKey), "1");
        r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
        r.looks(1);
        EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
        EXPECT_EQ(r.shown(), id + "|cancel");   // allowed before: not asked again
    }
    r.wifi = {"", ""};
    r.looks(debug::kLeftLooks - 1);
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "1");
    r.looks(1);
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "0");
}

// Allowed while Wi-Fi is away for a moment: admitted only once the network is there again.
TEST(DebugModule, AnAllowWhileWifiIsAwayWaitsForTheNetwork) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    const std::string id = r.shown();
    r.wifi = {"", ""};
    r.looks(1);
    EXPECT_EQ(r.shown(), id);   // still asked
    r.rig.setKey(debug::kReplyKey, id + "|" + kNonce + "|answer|10|allow|20|always=0");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.looks(1);
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
}

// Every sleep stops Wi-Fi: Wireless Debugging stays on, but a device that wakes on another network
// admits nobody there.
TEST(DebugModule, ASleepClosesWifiUntilTheAllowedNetworkIsSeenAgain) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    r.rig.setKey(debug::kReplyKey, r.shown() + "|" + kNonce + "|answer|10|allow|20|always=0");
    ASSERT_EQ(r.key(debug::kTrustedNowKey), "1");
    r.sleep();
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    r.wifi = {"", ""};   // awake, not joined yet
    r.looks(2);
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.looks(1);
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "1");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
    r.sleep();
    r.wifi = {"Cafe", "11:22:33:44:55:66"};
    r.looks(1);
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    EXPECT_EQ(r.shown().find("cancel"), std::string::npos);   // asked about this one
}

// Woken for a moment and put to sleep again, several times, before Wi-Fi is back: the looks that
// missed it do not add up over the sleeps.
TEST(DebugModule, ShortWakesWithoutWifiDoNotAddUp) {
    DebugRig r;
    r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
    r.rig.setKey(debug::kSshEnabledKey, "1");
    r.rig.setKey(debug::kReplyKey, r.shown() + "|" + kNonce + "|answer|10|allow|20|always=0");
    ASSERT_EQ(r.key(debug::kTrustedNowKey), "1");
    r.wifi = {"", ""};
    for (int wake = 0; wake < 3; ++wake) {
        r.sleep();
        r.looks(debug::kLeftLooks - 1);
        EXPECT_EQ(r.key(debug::kSshEnabledKey), "1");
        EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    }
    r.looks(1);   // awake long enough without a network: left
    EXPECT_EQ(r.key(debug::kSshEnabledKey), "0");
}

// A dev image's default admits any network: a sleep changes nothing there.
TEST(DebugModule, ASleepLeavesADevImagesDefaultAlone) {
    DebugRig r(false, true);
    r.sleep();
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
}

// The question on screen is taken down when it stops mattering (NanoPrompt's "<id>.<seq>|cancel").
TEST(DebugModule, AQuestionThatNoLongerMattersIsCancelled) {
    {
        DebugRig r;
        r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
        r.rig.setKey(debug::kSshEnabledKey, "1");
        const std::string id = r.shown();
        r.rig.setKey(debug::kSshEnabledKey, "0");   // turned off while asked
        EXPECT_EQ(r.shown(), id + "|cancel");
    }
    {
        DebugRig r;
        r.wifi = {"Home", "aa:bb:cc:dd:ee:ff"};
        r.rig.setKey(debug::kSshEnabledKey, "1");
        const std::string id = r.shown();
        r.wifi = {"", ""};   // left while asked
        r.looks(debug::kLeftLooks);
        EXPECT_EQ(r.shown(), id + "|cancel");
        EXPECT_EQ(r.key(debug::kSshEnabledKey), "0");
        // A reply that comes late changes nothing.
        r.rig.setKey(debug::kReplyKey, id + "|" + kNonce + "|answer|10|allow|20|always=1");
        EXPECT_EQ(r.rig.svc.read(debug::kTrustedFile), "");
    }
}

// Dev images keep D50ssh's default: an unset switch is on, trusted on any LAN, asked nothing, and
// the public default password is not refused.
TEST(DebugModule, DevImagesKeepTheSshDefault) {
    DebugRig r(false, true);
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "1");
    EXPECT_EQ(r.ssh(), std::vector<std::string>{"start"});
    EXPECT_EQ(r.wifiReads, 0);
    EXPECT_EQ(r.key(debug::kReqKey), "");
    EXPECT_EQ(r.key(debug::kCredentialKey), "0");   // Nano still asks for a password on a toggle
    // Turned off by the user: off.
    r.finish(0, 0);
    r.rig.setKey(debug::kSshEnabledKey, "0");
    EXPECT_EQ(r.key(debug::kTrustedNowKey), "0");
    EXPECT_EQ(r.ssh(), (std::vector<std::string>{"start", "stop"}));
}
