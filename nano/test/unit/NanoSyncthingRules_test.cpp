// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// nano/NanoSyncthingRules.h: what the Syncthing screens send, and where their highlight stays.

#include "NanoSyncthingRules.h"

#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "nano_test_fs.h"

using namespace android;
using namespace android::nanost;

namespace {

njson::Value parsed(const std::string& text) {
    njson::Value v;
    EXPECT_TRUE(njson::parse(text, &v)) << text;
    return v;
}
std::string sent(const njson::Value& v) { return njson::serialize(v, false); }

struct Row {
    int action;
    std::string id;
};
bool sameRow(const Row& a, const Row& b) { return a.action == b.action && a.id == b.id; }
int kept(const std::vector<Row>& before, int was, const std::vector<Row>& now) { return keepRow(before, was, now, sameRow); }

}  // namespace

// A line break in an offered folder's ID would end the request line and start a header of its own.
TEST(NanoSyncthingRules, AFolderIdStaysOnePartOfTheAddress) {
    EXPECT_EQ("saves-1_a.b~c", urlPart("saves-1_a.b~c"));
    EXPECT_EQ("a%2Fb%3Fc%26d%20e%25", urlPart("a/b?c&d e%"));
    EXPECT_EQ("x%0D%0ADELETE%20%2F", urlPart("x\r\nDELETE /"));
    EXPECT_EQ("%C3%A9", urlPart("\xC3\xA9"));
}

TEST(NanoSyncthingRules, ANameWithAPlaceholderInItIsShownAsItIs) {
    EXPECT_EQ("{2} from 10.0.0.2", fillIn("{1} from {2}", "{2}", "10.0.0.2"));
    EXPECT_EQ("10.0.0.2: {1}", fillIn("{2}: {1}", "{1}", "10.0.0.2"));
}

TEST(NanoSyncthingRules, OnlyThisDevicesOwnAddressesKeepTheWebInterfaceOffTheNetwork) {
    EXPECT_FALSE(openToNetwork("127.0.0.1:8384"));
    EXPECT_FALSE(openToNetwork("127.0.1.1:8384"));
    EXPECT_FALSE(openToNetwork("localhost:8384"));
    EXPECT_FALSE(openToNetwork("[::1]:8384"));
    EXPECT_FALSE(openToNetwork(""));
    EXPECT_TRUE(openToNetwork("0.0.0.0:8384"));
    EXPECT_TRUE(openToNetwork(":8384"));
    EXPECT_TRUE(openToNetwork("[::]:8384"));
    EXPECT_TRUE(openToNetwork("192.168.1.5:8384"));
    EXPECT_TRUE(openToNetwork("localhost.example:8384"));
}

TEST(NanoSyncthingRules, TheWebInterfacesPortIsKept) {
    EXPECT_EQ(8384, guiPort("127.0.0.1:8384"));
    EXPECT_EQ(9000, guiPort("0.0.0.0:9000"));
    EXPECT_EQ(8385, guiPort("[::]:8385"));
    EXPECT_EQ(8384, guiPort(""));
    EXPECT_EQ(8384, guiPort("127.0.0.1:"));
    EXPECT_EQ(8384, guiPort("127.0.0.1:0"));
    EXPECT_EQ(8384, guiPort("127.0.0.1:70000"));
    EXPECT_EQ(8384, guiPort("127.0.0.1:123456"));
}

// The rows of /proc/net/fib_trie for `ips`, each with a network above it as the kernel writes it.
static std::string fibTrieWith(const std::vector<std::string>& ips) {
    std::string t = "Main:\n  +-- 0.0.0.0/0 3 0 5\n     |-- 0.0.0.0\n        /0 universe UNICAST\n";
    for (const std::string& ip : ips)
        t += "     |-- " + ip + "\n        /32 host LOCAL\n     |-- 192.168.1.255\n        /32 link BROADCAST\n";
    return t;
}

// The Web Interface row told the player to open the USB cable's address "from a browser on your network".
TEST(NanoSyncthingRules, TheWebInterfaceIsShownAtTheNetworksAddress) {
    EXPECT_EQ("192.168.1.5", deviceIp(fibTrieWith({"10.73.0.1", "127.0.0.1", "192.168.1.5"})));
    EXPECT_EQ("10.0.0.7", deviceIp(fibTrieWith({"10.0.0.7", "10.73.0.1", "127.0.0.1"})));
    EXPECT_EQ("10.73.0.1", deviceIp(fibTrieWith({"10.73.0.1", "127.0.0.1"})));   // the computer on the cable can open it
    EXPECT_EQ("10.73.0.12", deviceIp(fibTrieWith({"10.73.0.12", "127.0.0.1", "192.168.1.5"})));
    EXPECT_EQ("", deviceIp(fibTrieWith({"127.0.0.1"})));
    EXPECT_EQ("", deviceIp(""));
}

// The daemon's config.xml: the devices come before the web interface, each with an <address>.
static std::string configWith(const std::string& tls, const std::string& address) {
    return "<configuration version=\"51\">\n"
           "    <device id=\"AAAAAAA\" name=\"PC\">\n        <address>tcp://192.168.1.9:22000</address>\n    </device>\n"
           "    <gui enabled=\"true\" tls=\"" + tls + "\" sendBasicAuthPrompt=\"false\">\n"
           "        <address>" + address + "</address>\n        <apikey>k3y</apikey>\n        <theme>default</theme>\n"
           "    </gui>\n</configuration>\n";
}

// Another port chosen in the web interface left the Status row at "Starting..." for good.
TEST(NanoSyncthingRules, TheClientFollowsTheWebInterfaceToAnotherPort) {
    const GuiAccess a = guiAccess(configWith("false", "0.0.0.0:9000"));
    EXPECT_EQ("k3y", a.apiKey);
    EXPECT_EQ(9000, a.port);
    EXPECT_TRUE(a.reachable);
    EXPECT_TRUE(guiAccess(configWith("false", "127.0.0.1:8384")).reachable);
    EXPECT_TRUE(guiAccess(configWith("false", "[::]:8384")).reachable);
    EXPECT_TRUE(guiAccess(configWith("false", ":8384")).reachable);
}

// It cannot speak HTTPS, and its key is for this device only.
TEST(NanoSyncthingRules, HttpsOrOneNetworkAddressKeepsTheClientOut) {
    EXPECT_FALSE(guiAccess(configWith("true", "0.0.0.0:8384")).reachable);
    EXPECT_FALSE(guiAccess(configWith("false", "192.168.1.5:8384")).reachable);
    EXPECT_EQ("k3y", guiAccess(configWith("true", "0.0.0.0:8384")).apiKey);
}

TEST(NanoSyncthingRules, AConfigWithoutAWebInterfaceHasNoKey) {
    EXPECT_EQ("", guiAccess("").apiKey);
    EXPECT_EQ("", guiAccess("<configuration><gui enabled=\"true\" tls=\"false\"><apikey>k3").apiKey);   // cut off
}

// Auto Accept Folders put them in the daemon's home, where the player cannot reach them.
TEST(NanoSyncthingRules, FoldersAcceptedByThemselvesGoIntoTheSyncthingFolder) {
    const std::string root = "/data/media/0/Syncthing";
    EXPECT_EQ(R"({"path":"/data/media/0/Syncthing","ignorePerms":true})", sent(newFolderDefaults("~", false, root)));
    EXPECT_EQ(R"({"path":"/data/media/0/Syncthing","ignorePerms":true})", sent(newFolderDefaults("", false, root)));
    EXPECT_EQ("{}", sent(newFolderDefaults(root, true, root)));                             // set already
    EXPECT_EQ("{}", sent(newFolderDefaults("/mnt/media_rw/1234-ABCD/Sync", true, root)));   // the player's choice
    EXPECT_EQ("{}", sent(newFolderDefaults("~", false, "")));
}

TEST(NanoSyncthingRules, AnAcceptedFolderIsOpenedToTheGames) {
    nanotest::TempDir t("stfolder");
    const auto mode = [](const std::string& p) {
        struct stat st = {};
        return stat(p.c_str(), &st) == 0 ? (int)(st.st_mode & 0777) : -1;
    };
    const std::string own = t / "Saves", open = t / "Music", link = t / "Link";
    ASSERT_EQ(0, mkdir(own.c_str(), 0700));
    ASSERT_EQ(0, chmod(own.c_str(), 0700));
    ASSERT_EQ(0, mkdir(open.c_str(), 0750));
    ASSERT_EQ(0, chmod(open.c_str(), 0750));
    ASSERT_EQ(0, symlink(own.c_str(), link.c_str()));
    EXPECT_FALSE(openAcceptedFolder(link));   // never what a link names
    EXPECT_EQ(0700, mode(own));
    EXPECT_TRUE(openAcceptedFolder(own));
    EXPECT_EQ(0775, mode(own));
    EXPECT_FALSE(openAcceptedFolder(open));   // somebody's own bits
    EXPECT_EQ(0750, mode(open));
    EXPECT_FALSE(openAcceptedFolder(t / "gone"));
}

// Two devices offer a folder named Saves: the second gets its own directory.
TEST(NanoSyncthingRules, ANewFolderIsNotPutIntoAnotherOnesDirectory) {
    EXPECT_EQ("/s/Saves", freePath("/s/Saves", {"/s/Roms"}));
    EXPECT_EQ("/s/Saves 2", freePath("/s/Saves", {"/s/Saves"}));
    EXPECT_EQ("/s/Saves 3", freePath("/s/Saves", {"/s/saves 2", "/s/SAVES"}));
}

// Sharing with one more device keeps the others' entries: without its password an untrusted device
// would get the files unencrypted.
TEST(NanoSyncthingRules, SharingKeepsTheOtherDevicesEntries) {
    const njson::Value had = parsed(R"([{"deviceID":"A","encryptionPassword":"pw"},{"deviceID":"B","introducedBy":"A"}])");
    EXPECT_EQ(R"([{"deviceID":"A","encryptionPassword":"pw"},{"deviceID":"B","introducedBy":"A"},{"deviceID":"C"}])",
              sent(withDevice(&had, "C", true)));
    EXPECT_EQ(R"([{"deviceID":"A","encryptionPassword":"pw"}])", sent(withDevice(&had, "B", false)));
    EXPECT_EQ(sent(had), sent(withDevice(&had, "A", true)));
    EXPECT_EQ(sent(had), sent(withDevice(&had, "C", false)));
    EXPECT_EQ(R"([{"deviceID":"C"}])", sent(withDevice(nullptr, "C", true)));
}

TEST(NanoSyncthingRules, AVersioningSettingKeepsTheRestOfIt) {
    const njson::Value had = parsed(R"({"type":"simple","params":{"keep":"5","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})");
    EXPECT_EQ(R"({"type":"simple","params":{"keep":"8","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "simple", "8")));
    EXPECT_EQ(R"({"type":"simple","params":{"keep":"","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "simple", "")));
    // Another type: the old one's settings mean nothing to it.
    EXPECT_EQ(R"({"type":"staggered","params":{},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "staggered", "")));
    EXPECT_EQ(R"({"type":"trashcan","params":{"cleanoutDays":"30"}})", sent(withVersioning(nullptr, "trashcan", "30")));
}

TEST(NanoSyncthingRules, AnIgnoreEditIsMadeInTheListAsItIsNow) {
    using Lines = std::vector<std::string>;
    Lines lines = {"new", "a", "b"};   // "new" came from elsewhere after "a" was shown as row 0
    EXPECT_TRUE(editIgnores(lines, 0, "a", "a2"));
    EXPECT_EQ((Lines{"new", "a2", "b"}), lines);
    EXPECT_TRUE(editIgnores(lines, 2, "b", ""));
    EXPECT_EQ((Lines{"new", "a2"}), lines);
    EXPECT_TRUE(editIgnores(lines, -1, "", "c"));
    EXPECT_EQ((Lines{"new", "a2", "c"}), lines);
    EXPECT_FALSE(editIgnores(lines, 1, "a", "a3"));   // gone meanwhile: not added again
    EXPECT_EQ((Lines{"new", "a2", "c"}), lines);
}

TEST(NanoSyncthingRules, OfTwoEqualPatternsTheChosenOneIsRemoved) {
    std::vector<std::string> lines = {"x", "!y", "x"};
    EXPECT_TRUE(editIgnores(lines, 2, "x", ""));
    EXPECT_EQ((std::vector<std::string>{"x", "!y"}), lines);
}

// The folder screen: "Out of Sync" (1) comes and goes above "Rescan Now" (2) and "Override" (3).
TEST(NanoSyncthingRules, TheHighlightStaysOnItsAction) {
    const std::vector<Row> with = {{0, ""}, {1, ""}, {2, ""}, {3, ""}}, without = {{0, ""}, {2, ""}, {3, ""}};
    EXPECT_EQ(1, kept(with, 2, without));
    EXPECT_EQ(2, kept(without, 1, with));
    EXPECT_EQ(3, kept(with, 3, with));
}

// Its own row went (another client removed the folder): the one above, or the first.
TEST(NanoSyncthingRules, TheHighlightOfARowThatWentMovesUp) {
    const std::vector<Row> had = {{5, "a"}, {5, "b"}, {5, "c"}, {6, ""}};
    EXPECT_EQ(0, kept(had, 1, {{5, "a"}, {5, "c"}, {6, ""}}));
    EXPECT_EQ(0, kept(had, 0, {{5, "b"}, {5, "c"}, {6, ""}}));
    EXPECT_EQ(0, kept(had, 3, {}));
    EXPECT_EQ(0, kept({}, 0, had));
}

// The example of Syncthing's documentation, typed without its dashes.
static const char kDeviceId[] = "P56IOI7-MZJNU2Y-IQGDREY-DM2MGTI-MGL3BXN-PQ6W5BM-TBBZ4TJ-XZWICQ2";

TEST(NanoSyncthingRules, ATypedDeviceIdGetsItsUsualForm) {
    std::string id;
    EXPECT_TRUE(normaliseDeviceId("p56ioi7mzjnu2yiqgdreydm2mgtimgl3bxnpq6w5bmtbbz4tjxzwicq2", id));
    EXPECT_EQ(kDeviceId, id);
    EXPECT_TRUE(normaliseDeviceId(kDeviceId, id));
    EXPECT_EQ(kDeviceId, id);
}

// 56 characters typed with a controller: the wrong one is told before the rest of the screen.
TEST(NanoSyncthingRules, OneWrongCharacterInADeviceIdIsNoticed) {
    std::string id;
    const std::string right = kDeviceId;
    for (size_t i = 0; i < right.size(); i++) {
        if (right[i] == '-') continue;
        std::string typed = right;
        typed[i] = right[i] == 'A' ? 'B' : 'A';
        EXPECT_FALSE(normaliseDeviceId(typed, id)) << typed;
    }
    std::string swapped = right;
    std::swap(swapped[0], swapped[1]);
    EXPECT_FALSE(normaliseDeviceId(swapped, id));
    EXPECT_FALSE(normaliseDeviceId(right.substr(0, right.size() - 1), id));
    EXPECT_FALSE(normaliseDeviceId("", id));
}

// The IDs came from the clock, with two million of them in all.
TEST(NanoSyncthingRules, NewFolderIdsAreNotRepeated) {
    std::set<std::string> ids;
    for (int i = 0; i < 1000; i++) ids.insert(newFolderId());
    EXPECT_EQ(1000u, ids.size());
    const std::string& one = *ids.begin();
    ASSERT_EQ(11u, one.size());
    EXPECT_EQ('-', one[5]);
}

// Set in the web interface: 5 GB was shown as 5%, 0.5% as 0%, and confirming the field sent that.
TEST(NanoSyncthingRules, FreeSpaceIsShownInTheUnitItHas) {
    const auto shown = [](const std::string& stored) {
        const njson::Value v = parsed(stored);
        return freeSpaceText(&v);
    };
    EXPECT_EQ("1%", shown(R"({"value":1,"unit":"%"})"));
    EXPECT_EQ("0.5%", shown(R"({"value":0.5,"unit":"%"})"));
    EXPECT_EQ("5 GB", shown(R"({"value":5,"unit":"GB"})"));
    EXPECT_EQ("1000000 B", shown(R"({"value":1000000,"unit":""})"));
    EXPECT_EQ("1%", freeSpaceText(nullptr));
}

TEST(NanoSyncthingRules, FreeSpaceLeftAsItWasIsNotSent) {
    EXPECT_EQ("", freeSpacePercent("5 GB"));
    EXPECT_EQ("{}", sent(freeSpaceChange("5 GB", "")));
    EXPECT_EQ("0.5", freeSpacePercent("0.5%"));
    EXPECT_EQ("{}", sent(freeSpaceChange("0.5%", "0.5")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "")));   // emptied: not 0, which would let the drive fill up
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "x")));
}

TEST(NanoSyncthingRules, TypedFreeSpaceIsAPercentage) {
    EXPECT_EQ(R"({"value":2,"unit":"%"})", sent(freeSpaceChange("1%", "2")));
    EXPECT_EQ(R"({"value":0.5,"unit":"%"})", sent(freeSpaceChange("1%", "0.5")));
    EXPECT_EQ(R"({"value":3,"unit":"%"})", sent(freeSpaceChange("5 GB", "3")));
    EXPECT_EQ(R"({"value":100,"unit":"%"})", sent(freeSpaceChange("1%", "250")));
    EXPECT_EQ(R"({"value":0,"unit":"%"})", sent(freeSpaceChange("1%", "0")));   // the player's own word
}

// "0,5" was sent as 0, which switches the limit off.
TEST(NanoSyncthingRules, TypedFreeSpaceMayHaveACommaAndAPercentSign) {
    EXPECT_EQ(R"({"value":0.5,"unit":"%"})", sent(freeSpaceChange("1%", "0,5")));
    EXPECT_EQ("{}", sent(freeSpaceChange("0.5%", "0,5")));
    EXPECT_EQ(R"({"value":2,"unit":"%"})", sent(freeSpaceChange("1%", "2%")));
    EXPECT_EQ(R"({"value":2,"unit":"%"})", sent(freeSpaceChange("1%", "2 % ")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "1%")));
}

// "10 GB" was sent as 10%, on a large drive far more than 10 GB.
TEST(NanoSyncthingRules, TypedFreeSpaceThatIsNoPercentageIsNotSent) {
    EXPECT_EQ("{}", sent(freeSpaceChange("5 GB", "10 GB")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "10GB")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "0x10")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "1.2.3")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", ".")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "%")));
    EXPECT_EQ("{}", sent(freeSpaceChange("1%", "-1")));
}
