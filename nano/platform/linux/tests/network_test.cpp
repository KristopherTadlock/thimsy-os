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

// The Linux Wi-Fi and Bluetooth (actions/Network.cpp, G7-net): Wi-Fi against a fake wpa_supplicant
// control socket (a Unix datagram server answering from the test's script), Bluetooth against
// canned bluetoothctl output through the injectable runner, the addresses from a fake /proc and
// /etc under the test's root. NET-WIFI: the wizard's settings (the file, the id_str, the action
// script's APPLY) and the Internet Connection Test's probe against a fake HTTP server on loopback.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>

#include "NanoBtRows.h"
#include "actions/Network.h"
#include "actions/Run.h"
#include "actions/SystemActions.h"
#include "actions/WpaJoinEvents.h"
#include "compat_test_util.h"
#include "platform/seams/WiredNet.h"

using nanolinux::actions::RunResult;
using nanoplat::Network;

namespace {

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

void put(const std::string& path, const std::string& text) {
    mkdirs(path.substr(0, path.rfind('/')));
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_TRUE(f != nullptr) << path;
    fputs(text.c_str(), f);
    fclose(f);
}

// What a FakeWpaD's `answer` returns to send nothing back.
const char kNoReply[] = "no reply";

// wpa_supplicant's side of the control socket: each command is answered by `answer` ("OK\n" when it
// returns ""), and recorded.
class FakeWpaD {
 public:
    using Answer = std::function<std::string(const std::string& cmd)>;
    FakeWpaD(const std::string& path, Answer answer) : path_(path), answer_(std::move(answer)) {
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        struct sockaddr_un a;
        memset(&a, 0, sizeof(a));
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path.c_str(), sizeof(a.sun_path) - 1);
        ok_ = fd_ >= 0 && path.size() < sizeof(a.sun_path) && bind(fd_, (struct sockaddr*)&a, sizeof(a)) == 0;
        if (ok_) thread_ = std::thread([this] { loop(); });
    }
    ~FakeWpaD() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (fd_ >= 0) close(fd_);
        unlink(path_.c_str());
    }
    bool ok() const { return ok_; }
    std::vector<std::string> commands() {
        std::lock_guard<std::mutex> l(mu_);
        return commands_;
    }
    int count(const std::string& prefix) {
        int n = 0;
        for (const std::string& c : commands())
            if (c.compare(0, prefix.size(), prefix) == 0) n++;
        return n;
    }
    // Sends an event ("<3>CTRL-EVENT-...") to the client that sent ATTACH last; false when none did.
    bool push(const std::string& event) {
        std::lock_guard<std::mutex> l(mu_);
        if (!attached_) return false;
        return sendto(fd_, event.data(), event.size(), 0, (struct sockaddr*)&attachedTo_, attachedLen_) ==
               (ssize_t)event.size();
    }
    bool attached() {
        std::lock_guard<std::mutex> l(mu_);
        return attached_;
    }

 private:
    void loop() {
        while (!stop_) {
            struct pollfd p = {fd_, POLLIN, 0};
            if (poll(&p, 1, 20) <= 0) continue;
            char buf[4096];
            struct sockaddr_un from;
            socklen_t len = sizeof(from);
            ssize_t n = recvfrom(fd_, buf, sizeof(buf), 0, (struct sockaddr*)&from, &len);
            if (n <= 0) continue;
            const std::string cmd(buf, (size_t)n);
            {
                std::lock_guard<std::mutex> l(mu_);
                commands_.push_back(cmd);
                if (cmd == "ATTACH") {
                    attached_ = true;
                    attachedTo_ = from;
                    attachedLen_ = len;
                }
                if (cmd == "DETACH") attached_ = false;
            }
            std::string reply = answer_(cmd);
            if (reply == kNoReply) continue;
            if (reply.empty()) reply = "OK\n";
            sendto(fd_, reply.data(), reply.size(), 0, (struct sockaddr*)&from, len);
        }
    }

    std::string path_;
    Answer answer_;
    int fd_ = -1;
    bool ok_ = false;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex mu_;
    std::vector<std::string> commands_;
    bool attached_ = false;            // guarded by mu_, as the two below
    struct sockaddr_un attachedTo_ {};
    socklen_t attachedLen_ = 0;
};

const char kListHeader[] = "network id / ssid / bssid / flags\n";
const char kScanHeader[] = "bssid / frequency / signal level / flags / ssid\n";

class NetworkTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();   // setBtRadio writes persist.thimsy.bluetooth.enabled
        root_ = dir_ / "root";
        mkdirs(root_ + "/run/wpa_supplicant");
        mkdirs(root_ + "/tmp");
        o.root = root_;
        o.wpaReplyMs = 1000;
        o.sleep = [this](int ms) { slept += ms; };
        o.nowMs = [this] { return now; };
        // Bluetooth is on: the device has it, the switch is on, D35bluetooth's bus runs (the session
        // starts it on bt:on, W40-D14b).
        props["ro.thimsy.device.bluetooth"] = "true";
        props["persist.thimsy.bluetooth.enabled"] = "1";
        put(root_ + "/run/dbus/system_bus_socket", "");
        o.prop = [this](const char* key) { return props[key]; };
        // The Internet test's probe never looks a name up for real (ProbeTest gives addresses).
        o.resolve = [](const std::string&) { return std::vector<std::string>(); };
        o.ifaceAddress = [this](const std::string& ifname) { return ifaceAddresses[ifname]; };
        o.run = [this](const std::vector<std::string>& argv, int timeoutMs) {
            std::string key;
            for (size_t i = 1; i < argv.size(); i++) key += (i > 1 ? " " : "") + argv[i];
            runs.push_back(key);
            timeouts[key] = timeoutMs;
            if (argv.empty() || argv[0] != "bluetoothctl") return RunResult{127, false, ""};
            auto it = bt.find(key);
            if (it != bt.end()) return it->second;
            return btDefault;
        };
        // The session's answers (bt:on, wifi:apply:...), recorded with the runs as "ask <verb>".
        o.ask = [this](const std::string& verb, int timeoutMs) {
            runs.push_back("ask " + verb);
            timeouts["ask " + verb] = timeoutMs;
            return askReply;
        };
    }
    std::string sock() const { return root_ + "/run/wpa_supplicant/wlan0"; }
    std::unique_ptr<Network> make() { return nanolinux::net::create(o); }
    int ran(const std::string& key) const {
        int n = 0;
        for (const std::string& r : runs) n += r == key;
        return n;
    }

    std::string root_;
    nanolinux::net::Options o;
    int slept = 0;
    long long now = 1000;
    std::vector<std::string> runs;
    std::map<std::string, int> timeouts;
    std::map<std::string, RunResult> bt;
    RunResult btDefault{0, false, ""};
    nanolinux::actions::SessionReply askReply{nanolinux::actions::SessionReply::State::Ok, ""};
    std::map<std::string, std::string> props;
    std::map<std::string, std::string> ifaceAddresses;
};

RunResult out(const std::string& text, int status = 0) { return RunResult{status, false, text}; }

}  // namespace

// --- the helpers -------------------------------------------------------------------------------------

TEST(NetworkText, DecodesWpaSupplicantsEscapes) {
    using nanolinux::net::decodeWpaText;
    EXPECT_EQ(decodeWpaText("Home"), "Home");
    EXPECT_EQ(decodeWpaText("Caf\\xc3\\xa9 \\\"5G\\\""), "Caf\xc3\xa9 \"5G\"");
    EXPECT_EQ(decodeWpaText("a\\\\b\\tc\\nd\\e"), std::string("a\\b\tc\nd\x1b"));
    EXPECT_EQ(decodeWpaText("\\101\\0"), std::string("A\0", 2));
    EXPECT_EQ(decodeWpaText("x\\"), "x\\");        // a trailing backslash stays
    EXPECT_EQ(decodeWpaText("\\xZZ"), "\\xZZ");    // not hex: as it was
    EXPECT_EQ(nanolinux::net::hexOf("ab\x01\xff"), "616201ff");
}

TEST(NetworkText, SecurityAndBars) {
    using namespace nanolinux::net;
    EXPECT_EQ(securityOfFlags("[WPA2-PSK-CCMP][ESS]"), 2);
    EXPECT_EQ(securityOfFlags("[WPA-PSK-TKIP][WPA2-PSK+SAE-CCMP][ESS]"), 3);
    EXPECT_EQ(securityOfFlags("[RSN-OWE-CCMP][ESS]"), 4);
    EXPECT_EQ(securityOfFlags("[WEP][ESS]"), 1);
    EXPECT_EQ(securityOfFlags("[ESS]"), 0);
    EXPECT_EQ(securityOfKeyMgmt("WPA-PSK", false), 2);
    EXPECT_EQ(securityOfKeyMgmt("WPA-PSK SAE", false), 3);
    EXPECT_EQ(securityOfKeyMgmt("NONE", true), 1);
    EXPECT_EQ(securityOfKeyMgmt("NONE", false), 0);
    EXPECT_EQ(securityOfKeyMgmt("OWE", false), 4);
    EXPECT_EQ(barsOfRssi(-50), 4);
    EXPECT_EQ(barsOfRssi(-60), 3);
    EXPECT_EQ(barsOfRssi(-70), 2);
    EXPECT_EQ(barsOfRssi(-80), 1);
    EXPECT_EQ(barsOfRssi(-95), 0);
}

// --- Wi-Fi -----------------------------------------------------------------------------------------

TEST_F(NetworkTest, NoWpaSupplicantIsOff) {
    btDefault = out("", 127);   // no BlueZ either
    auto n = make();
    Network::WifiLevel w = Network::kWifiLevel_Unknown;
    Network::BtLevel b = Network::kBtLevel_Unknown;
    int bars = 0, btCount = 0;
    std::string ssid;
    n->pollState(w, bars, ssid, b, btCount);
    EXPECT_EQ(w, Network::kWifiLevel_Off);
    EXPECT_EQ(b, Network::kBtLevel_Unknown);
    EXPECT_FALSE(n->wifiRadioEnabled());
    EXPECT_FALSE(n->wifiListRadio().on);
    EXPECT_TRUE(n->wifiLists().saved.empty());
    EXPECT_FALSE(n->connectSavedWifi(0));
    n->joinWifi("Home", 2, "password1", false);   // logged; nothing to talk to
    EXPECT_EQ(n->checkWifiJoin("Home"), Network::JoinCheck::Pending);
    EXPECT_EQ(n->wifiAddresses(true).ip, "");
    n->autoEnableWifi();
    EXPECT_EQ(slept, 0);
    // bluetoothctl is missing: not run again for 30 s, then tried again.
    EXPECT_EQ(ran("show"), 1);
    n->pollState(w, bars, ssid, b, btCount);
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(ran("show"), 1);
    now += 31000;
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(ran("show"), 2);
}

TEST_F(NetworkTest, PollReadsStatusAndSignal) {
    std::mutex stateMu;
    std::string state = "COMPLETED";
    auto setState = [&](const char* s) {
        std::lock_guard<std::mutex> l(stateMu);
        state = s;
    };
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        std::lock_guard<std::mutex> l(stateMu);
        if (c == "STATUS")
            return "bssid=aa:bb:cc:00:00:01\nfreq=2412\nssid=Caf\\xc3\\xa9 \\\"5G\\\"\nid=1\nmode=station\n"
                   "wpa_state=" + state + "\nip_address=192.168.1.20\naddress=02:11:22:33:44:55\n";
        if (c == "SIGNAL_POLL") return "RSSI=-60\nLINKSPEED=72\nNOISE=9999\nFREQUENCY=2412\n";
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tName: thimsy\n\tPowered: yes\n");
    bt["devices Paired"] = out("Device 11:22:33:44:55:66 Pad\nDevice 11:22:33:44:55:77 Phones\n");
    bt["info 11:22:33:44:55:66"] = out("Device 11:22:33:44:55:66 (public)\n\tName: Pad\n\tPaired: yes\n\tConnected: yes\n");
    bt["info 11:22:33:44:55:77"] = out("Device 11:22:33:44:55:77 (public)\n\tName: Phones\n\tPaired: yes\n\tConnected: no\n");
    auto n = make();
    Network::WifiLevel w = Network::kWifiLevel_Unknown;
    Network::BtLevel b = Network::kBtLevel_Unknown;
    int bars = 0, btCount = 0;
    std::string ssid;
    n->pollState(w, bars, ssid, b, btCount);
    EXPECT_EQ(w, Network::kWifiLevel_Connected);
    EXPECT_EQ(bars, 3);
    EXPECT_EQ(ssid, "Caf\xc3\xa9 \"5G\"");
    EXPECT_EQ(b, Network::kBtLevel_Connected);
    EXPECT_EQ(btCount, 1);

    setState("SCANNING");
    w = Network::kWifiLevel_Unknown;
    b = Network::kBtLevel_Unknown;
    bars = 0;
    btCount = 0;
    ssid.clear();
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: no\n");
    n->pollState(w, bars, ssid, b, btCount);
    EXPECT_EQ(w, Network::kWifiLevel_Disconnected);
    EXPECT_EQ(ssid, "");
    EXPECT_EQ(b, Network::kBtLevel_Off);
    EXPECT_TRUE(n->wifiRadioEnabled());

    setState("INTERFACE_DISABLED");
    w = Network::kWifiLevel_Unknown;
    bt["show"] = out("No default controller available\n");
    n->pollState(w, bars, ssid, b, btCount);
    EXPECT_EQ(w, Network::kWifiLevel_Off);
    EXPECT_EQ(b, Network::kBtLevel_Off);
    EXPECT_FALSE(n->wifiRadioEnabled());
    EXPECT_FALSE(n->wifiListRadio().on);
}

TEST_F(NetworkTest, ListsSavedAndScanned) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=0\n";
        if (c == "LIST_NETWORKS")
            return std::string(kListHeader) + "0\tHome\tany\t[CURRENT]\n1\tCafe\\x20Bar\tany\t[DISABLED]\n2\tOld\tany\t\n";
        if (c == "GET_NETWORK 0 key_mgmt") return "WPA-PSK";
        if (c == "GET_NETWORK 1 key_mgmt") return "NONE";
        if (c == "GET_NETWORK 1 wep_key0") return "FAIL\n";
        if (c == "GET_NETWORK 2 key_mgmt") return "NONE";
        if (c == "GET_NETWORK 2 wep_key0") return "*";
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "aa:bb:cc:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n"
                   "aa:bb:cc:00:00:02\t5180\t-70\t[RSN-SAE-CCMP][ESS]\tOffice 5G\n"
                   "aa:bb:cc:00:00:03\t2437\t-40\t[ESS]\t\n"
                   "aa:bb:cc:00:00:04\t2437\t-41\t[ESS]\t\\x00\\x00\n"
                   "aa:bb:cc:00:00:05\t2462\t0\t[ESS]\tOpen\tcafe\n";
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    const Network::WifiRadio r = n->wifiListRadio();
    EXPECT_TRUE(r.on);
    EXPECT_EQ(r.connectedSsid, "Home");
    const Network::WifiLists l = n->wifiLists();
    ASSERT_EQ(l.saved.size(), 3u);
    EXPECT_EQ(l.saved[0].ssid, "Home");
    EXPECT_EQ(l.saved[0].savedNetId, 0);
    EXPECT_EQ(l.saved[0].security, 2);
    EXPECT_EQ(l.saved[0].rssi, -127);
    EXPECT_EQ(l.saved[1].ssid, "Cafe Bar");
    EXPECT_EQ(l.saved[1].security, 0);
    EXPECT_EQ(l.saved[2].security, 1);   // a WEP key
    ASSERT_EQ(l.scanned.size(), 3u);      // the hidden networks are left out
    EXPECT_EQ(l.scanned[0].ssid, "Home");
    EXPECT_EQ(l.scanned[0].bssid, "aa:bb:cc:00:00:01");
    EXPECT_EQ(l.scanned[0].rssi, -50);
    EXPECT_EQ(l.scanned[0].security, 2);
    EXPECT_EQ(l.scanned[0].savedNetId, -1);
    EXPECT_EQ(l.scanned[1].ssid, "Office 5G");
    EXPECT_EQ(l.scanned[1].security, 3);
    EXPECT_EQ(l.scanned[2].ssid, "Open");
    EXPECT_EQ(l.scanned[2].rssi, -127);   // no level
    EXPECT_EQ(wpa.count("BSS"), 0);        // the whole list was in the one reply
    n->startWifiScan();
    EXPECT_EQ(wpa.count("SCAN"), 2);       // SCAN_RESULTS and SCAN
    EXPECT_EQ(wpa.commands().back(), "SCAN");
}

TEST_F(NetworkTest, ConnectsASavedNetwork) {
    std::atomic<bool> selected{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "SELECT_NETWORK 2") { selected = true; return ""; }
        if (c == "SELECT_NETWORK 9") return "FAIL\n";
        if (c == "STATUS") return selected ? "wpa_state=COMPLETED\nssid=Cafe\nid=2\n" : "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_TRUE(n->connectSavedWifi(2));
    EXPECT_EQ(wpa.count("ENABLE_NETWORK all"), 1);   // the others, which SELECT_NETWORK disabled
    EXPECT_EQ(wpa.commands().back(), "SAVE_CONFIG");
    EXPECT_FALSE(n->connectSavedWifi(9));
    EXPECT_FALSE(n->connectSavedWifi(-1));
    EXPECT_LE(slept, 25000);
}

TEST_F(NetworkTest, JoinsANewNetwork) {
    std::atomic<bool> selected{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "ADD_NETWORK") return "3\n";
        if (c == "SELECT_NETWORK 3") { selected = true; return ""; }
        if (c == "STATUS") return selected ? "wpa_state=COMPLETED\nssid=Caf\\xc3\\xa9\nid=3\n" : "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Caf\xc3\xa9", 2, "pass \"word\"", false);
    std::vector<std::string> sets;
    for (const std::string& c : wpa.commands())
        if (c.compare(0, 12, "SET_NETWORK ") == 0) sets.push_back(c);
    EXPECT_EQ(sets, (std::vector<std::string>{"SET_NETWORK 3 ssid 436166c3a9", "SET_NETWORK 3 key_mgmt WPA-PSK",
                                               "SET_NETWORK 3 psk \"pass \"word\"\""}));
    EXPECT_EQ(wpa.count("SELECT_NETWORK 3"), 1);
    const std::vector<std::string> c = wpa.commands();
    ASSERT_GE(c.size(), 2u);
    EXPECT_EQ(c[c.size() - 2], "ENABLE_NETWORK all");
    EXPECT_EQ(c.back(), "SAVE_CONFIG");
    EXPECT_EQ(n->checkWifiJoin("Caf\xc3\xa9"), Network::JoinCheck::Connected);
}

// The setup's scan: the first SCAN is lost while Wi-Fi is off; the same calls work once it is on. What
// Nano's connects wait for (wifiConnectReady) turns true at the same moment.
TEST_F(NetworkTest, AScanBeforeWpaSupplicantIsLostAndTheNextOneIsSent) {
    auto n = make();
    n->startWifiScan();
    EXPECT_FALSE(n->wifiListRadio().on);
    EXPECT_FALSE(n->wifiRadioEnabled());
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=INACTIVE\n";
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "aa:bb:cc:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    EXPECT_TRUE(n->wifiListRadio().on);
    EXPECT_TRUE(n->wifiRadioEnabled());
    n->startWifiScan();
    EXPECT_EQ(wpa.commands().back(), "SCAN");
    EXPECT_EQ(n->wifiLists().scanned.size(), 1u);
}

// PR 160: a hidden network is found only by a scan that asks for its name, so one the scan does not name
// (typed in under Enter Manually) is joined with scan_ssid; one it names is not asked for in every scan.
TEST_F(NetworkTest, AHiddenNetworkIsAskedForByName) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "1\n";
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "02:00:00:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tCaf\\xc3\\xa9\n" +
                   "02:00:00:00:00:02\t2437\t-55\t[WPA2-PSK-CCMP][ESS]\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Caf\xc3\xa9", 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid"), 0);
    n->joinWifi("Attic", 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid 1"), 1);
}

// The password typed wrong the first time: that join's scan asked for the hidden network, so the list names it
// when the forgotten profile is made again. Saved without scan_ssid it would not be found after a restart.
TEST_F(NetworkTest, AHiddenNetworkJoinedAgainIsStillAskedForByName) {
    std::atomic<bool> named{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "1\n";
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "02:00:00:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n" +
                   (named ? "02:00:00:00:00:02\t2437\t-55\t[WPA2-PSK-CCMP][ESS]\tAttic\n" : "");
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Attic", 2, "passwort1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid 1"), 1);
    named = true;
    EXPECT_TRUE(n->forgetFailedJoin(1, [] { return true; }));
    n->joinWifi("Attic", 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 psk"), 2);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid 1"), 2);
}

// The same after a restart of Nano, which remembers nothing: a hidden access point has two entries, its beacon's
// without the name and the answer's with it. Another access point's nameless entry says nothing about a network.
TEST_F(NetworkTest, ANamelessEntryOfTheSameAccessPointIsAHiddenNetwork) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "1\n";
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "02:00:00:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n" +
                   "02:00:00:00:00:02\t2437\t-55\t[WPA2-PSK-CCMP][ESS]\tAttic\n" +
                   "02:00:00:00:00:02\t2437\t-55\t[WPA2-PSK-CCMP][ESS]\t\\x00\\x00\\x00\\x00\\x00\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Home", 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 psk"), 1);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid"), 0);
    n->joinWifi("Attic", 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 1 scan_ssid 1"), 1);
}

// A hidden network whose security changed is made anew, and is still asked for by name; a visible one is not.
TEST_F(NetworkTest, AHiddenNetworkMadeAnewKeepsScanSsid) {
    std::atomic<bool> hidden{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "GET_NETWORK 0 key_mgmt") return "OWE";
        if (c == "GET_NETWORK 0 scan_ssid") return hidden ? "1" : "0";
        if (c == "ADD_NETWORK") return "4\n";
        if (c == "SCAN_RESULTS")
            return std::string(kScanHeader) + "02:00:00:00:00:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=4\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Home", 2, "password1", true);
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 0"), 1);
    EXPECT_EQ(wpa.count("SET_NETWORK 4 scan_ssid"), 0);
    hidden = true;
    n->joinWifi("Home", 2, "password1", true);
    EXPECT_EQ(wpa.count("SET_NETWORK 4 scan_ssid 1"), 1);
}

TEST_F(NetworkTest, JoinSecurities) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "4\tLab\tany\t\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Lab\nid=4\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    auto setsOf = [&](int security, const std::string& pw) {
        const size_t before = wpa.commands().size();
        n->joinWifi("Lab", security, pw, true);   // force: even while connected to it
        std::vector<std::string> s;
        const std::vector<std::string> all = wpa.commands();
        for (size_t i = before; i < all.size(); i++)
            if (all[i].compare(0, 12, "SET_NETWORK ") == 0) s.push_back(all[i].substr(14));
        return s;
    };
    EXPECT_EQ(setsOf(3, "correct horse"), (std::vector<std::string>{"ssid 4c6162", "key_mgmt SAE WPA-PSK", "ieee80211w 1",
                                                                     "sae_password \"correct horse\"",
                                                                     "psk \"correct horse\""}));
    EXPECT_EQ(setsOf(1, "0123456789"), (std::vector<std::string>{"ssid 4c6162", "key_mgmt NONE", "wep_key0 0123456789",
                                                                  "wep_tx_keyidx 0", "auth_alg OPEN SHARED"}));
    EXPECT_EQ(setsOf(4, "ignored"), (std::vector<std::string>{"ssid 4c6162", "key_mgmt OWE", "ieee80211w 2"}));
    EXPECT_EQ(setsOf(0, ""), (std::vector<std::string>{"ssid 4c6162", "key_mgmt NONE"}));
    EXPECT_EQ(wpa.count("ADD_NETWORK"), 0);   // the saved one is reused
    // Not forced and already connected to it: nothing is changed.
    const size_t before = wpa.commands().size();
    n->joinWifi("Lab", 2, "password1", false);
    EXPECT_EQ(wpa.commands().size(), before + 1);   // STATUS
}

TEST_F(NetworkTest, ARefusedKeyRemovesTheNewNetwork) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "5\n";
        if (c.compare(0, 17, "SET_NETWORK 5 psk") == 0) return "FAIL\n";   // under 8 characters
        if (c == "STATUS") return "wpa_state=DISCONNECTED\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    make()->joinWifi("Short", 2, "abc", false);
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 5"), 1);
    EXPECT_EQ(wpa.count("SELECT_NETWORK"), 0);
    EXPECT_EQ(wpa.count("SAVE_CONFIG"), 0);
}

TEST_F(NetworkTest, WrongPasswordIsNotRetried) {
    std::atomic<bool> tempDisabled{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS")
            return std::string(kListHeader) + "0\tHome\tany\t" + (tempDisabled ? "[TEMP-DISABLED]" : "") + "\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_EQ(n->checkWifiJoin("Home"), Network::JoinCheck::Pending);
    // No association and no refusal: one retry, both waits bounded.
    n->joinWifi("Home", 2, "password1", false);
    EXPECT_EQ(wpa.count("SELECT_NETWORK 0"), 2);
    EXPECT_EQ(slept, 22000);
    // The key was refused: no retry.
    tempDisabled = true;
    slept = 0;
    n->joinWifi("Home", 2, "password2", false);
    EXPECT_EQ(wpa.count("SELECT_NETWORK 0"), 3);
    EXPECT_EQ(slept, 12000);
    EXPECT_EQ(n->checkWifiJoin("Home"), Network::JoinCheck::WrongPassword);
    EXPECT_EQ(n->checkWifiJoin("Other"), Network::JoinCheck::Pending);
}

// PR 160: Change Password on the connected network. wpa_supplicant leaves the link alone when the network it
// is on is selected, so the new key was never tried: a wrong one was called connected and saved.
TEST_F(NetworkTest, ANewPasswordForTheConnectedNetworkIsTried) {
    std::atomic<bool> connected{true}, rightKey{true};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c.compare(0, 18, "SET_NETWORK 0 psk ") == 0) rightKey = c == "SET_NETWORK 0 psk \"right-key\"";
        if (c == "DISCONNECT") connected = false;
        if (c == "SELECT_NETWORK 0" && !connected) connected = rightKey.load();
        if (c == "STATUS") return connected ? "wpa_state=COMPLETED\nssid=Home\nid=0\n" : "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Home", 2, "wrong-key", true);
    EXPECT_NE(n->checkWifiJoin("Home"), Network::JoinCheck::Connected);
    EXPECT_TRUE(n->wifiNetState("Home").everConnected);   // the menu keeps the network and asks again
    n->joinWifi("Home", 2, "right-key", true);
    EXPECT_EQ(n->checkWifiJoin("Home"), Network::JoinCheck::Connected);
    EXPECT_EQ(wpa.count("DISCONNECT"), 1);   // the first time only: then there was no link to end
    // No key to try: the link stays.
    n->joinWifi("Home", 0, "", true);
    EXPECT_EQ(wpa.count("DISCONNECT"), 1);
}

// nano-144 wifipw-7: the cause of a failed join comes from wpa_supplicant's events, as wifiNetState's
// reason (the shared watch ends at once on it). "Not found" counts from the third scan in a row.
TEST_F(NetworkTest, JoinFailureCauseFromEvents) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Home", 2, "password1", false);
    ASSERT_TRUE(wpa.attached());
    auto reasonSoon = [&](nanowifi::Fail want) {
        for (int i = 0; i < 100; i++) {
            if (n->wifiNetState("Home").reason == want) return true;
            usleep(10000);
        }
        return false;
    };
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-NETWORK-NOT-FOUND"));
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-NETWORK-NOT-FOUND"));
    usleep(100000);
    EXPECT_EQ(n->wifiNetState("Home").reason, nanowifi::Fail::None);   // two scans: not yet
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-NETWORK-NOT-FOUND"));
    EXPECT_TRUE(reasonSoon(nanowifi::Fail::NotFound));
    EXPECT_EQ(n->wifiNetState("Other").reason, nanowifi::Fail::None);   // not the join's network

    // A new join starts again; the network disabled for no address is "no address".
    n->joinWifi("Home", 2, "password1", true);
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Other\" auth_failures=1 duration=10 reason=WRONG_KEY"));
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=NO_IP"));
    EXPECT_TRUE(reasonSoon(nanowifi::Fail::Dhcp));

    // Rejections, then the network disabled for them: the access point refused the device.
    n->joinWifi("Home", 2, "password1", true);
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-ASSOC-REJECT bssid=00:11:22:33:44:55 status_code=17"));
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=CONN_FAILED"));
    EXPECT_TRUE(reasonSoon(nanowifi::Fail::AssocRejected));
}

// PR 160: an access point that turns the device away (an address filter, no room) counts from the third
// refusal in a row, at the authentication as at the association. It was a wrong password at the first.
TEST(WpaJoinTally, AnAccessPointTurningTheDeviceAwayIsNoWrongPassword) {
    const std::string refused = "CTRL-EVENT-AUTH-REJECT 00:11:22:33:44:55 auth_type=0 auth_transaction=2 status_code=1";
    nanolinux::net::WpaJoinTally t("Home");
    t.add(refused, "");
    t.add("CTRL-EVENT-ASSOC-REJECT bssid=00:11:22:33:44:55 status_code=17", "");
    EXPECT_EQ(t.fail(), nanowifi::Fail::None);   // not yet: the join's time may run out first
    t.add(refused, "");
    EXPECT_EQ(t.fail(), nanowifi::Fail::AssocRejected);
    t.add("CTRL-EVENT-CONNECTED - Connection to 00:11:22:33:44:55 completed", "");   // let in after all
    EXPECT_EQ(t.fail(), nanowifi::Fail::None);
}

// PR 160: after the join's own wait the other saved networks are tried too. A refusal or a connection of one
// of them was taken for the network being joined.
TEST(WpaJoinTally, AnotherNetworksEventsCountForNothing) {
    const std::string wrongKey = "CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=3 auth_transaction=2 status_code=15";
    const std::string full = "CTRL-EVENT-ASSOC-REJECT bssid=02:00:00:00:00:01 status_code=17";
    nanolinux::net::WpaJoinTally t("Home");
    t.add(wrongKey, "Home-5G");
    for (int i = 0; i < 3; i++) t.add(full, "Home-5G");
    EXPECT_EQ(t.fail(), nanowifi::Fail::None);
    t.add(full, "Home");
    t.add(full, "Home");
    t.add(full, "Home-5G");   // in between: neither counted nor a new start
    EXPECT_EQ(t.fail(), nanowifi::Fail::None);
    t.add(full, "Home");
    EXPECT_EQ(t.fail(), nanowifi::Fail::AssocRejected);
    t.add(wrongKey, "Home");
    EXPECT_EQ(t.fail(), nanowifi::Fail::WrongPassword);
    t.add("CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:01 completed [id=1 id_str=]", "Home-5G");
    EXPECT_EQ(t.fail(), nanowifi::Fail::WrongPassword);   // the device went back to the other network
    t.add("CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:02 completed [id=0 id_str=]", "Home");
    EXPECT_EQ(t.fail(), nanowifi::Fail::None);
}

TEST(WpaJoinTally, TheAccessPointAnEventNames) {
    using nanolinux::net::bssidOfWpaEvent;
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-AUTH-REJECT 02:00:00:00:00:01 auth_type=0 auth_transaction=2 status_code=1"),
              "02:00:00:00:00:01");
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-ASSOC-REJECT bssid=02:00:00:00:00:0a status_code=17"), "02:00:00:00:00:0a");
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:01 completed [id=0 id_str=]"),
              "02:00:00:00:00:01");
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-ASSOC-REJECT status_code=1"), "");
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-AUTH-REJECT 02:00:00:00:00"), "");
    EXPECT_EQ(bssidOfWpaEvent("CTRL-EVENT-DISCONNECTED bssid=02:00:00:00:00:01 reason=3"), "");
}

// The same from the events themselves: they give an address, wpa_supplicant its name, asked once for each. An
// access point it does not know counts as the network's own, as before.
TEST_F(NetworkTest, ARefusalBelongsToTheNetworkOfItsAccessPoint) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tCaf\\xc3\\xa9\tany\t\n1\tHome-5G\tany\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        if (c == "BSS 02:00:00:00:00:01") return "id=4\nbssid=02:00:00:00:00:01\nssid=Home-5G\nsnr=30\n";
        if (c == "BSS 02:00:00:00:00:02") return "id=5\nbssid=02:00:00:00:00:02\nssid=Caf\\xc3\\xa9\nsnr=30\n";
        if (c.compare(0, 4, "BSS ") == 0) return "FAIL\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    const std::string name = "Caf\xc3\xa9";
    auto n = make();
    auto reasonSoon = [&](nanowifi::Fail want) {
        for (int i = 0; i < 100; i++) {
            if (n->wifiNetState(name).reason == want) return true;
            usleep(10000);
        }
        return false;
    };
    auto wrongKey = [](const std::string& bssid) {
        return "<3>CTRL-EVENT-AUTH-REJECT " + bssid + " auth_type=3 auth_transaction=2 status_code=15";
    };
    EXPECT_FALSE(n->joinWifi(name, 3, "password1", true));   // false: the command did not fail
    for (int i = 0; i < 4; i++) ASSERT_TRUE(wpa.push(wrongKey("02:00:00:00:00:01")));
    for (int i = 0; i < 3; i++) ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-ASSOC-REJECT bssid=02:00:00:00:00:02 status_code=17"));
    EXPECT_TRUE(reasonSoon(nanowifi::Fail::AssocRejected));   // a wrong password, had the first four counted
    EXPECT_EQ(wpa.count("BSS 02:00:00:00:00:01"), 1);
    EXPECT_EQ(wpa.count("BSS 02:00:00:00:00:02"), 1);

    EXPECT_FALSE(n->joinWifi(name, 3, "password1", true));
    ASSERT_TRUE(wpa.push(wrongKey("02:00:00:00:00:03")));
    EXPECT_TRUE(reasonSoon(nanowifi::Fail::WrongPassword));
}

// A wrong key is the cause at once and stays it: wpa_supplicant goes on trying during the join's wait, and
// what follows (more refusals, the network disabled with CONN_FAILED) hid it.
TEST(WpaJoinTally, AWrongKeyStaysTheCause) {
    const std::string connFailed =
            "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=CONN_FAILED";
    nanolinux::net::WpaJoinTally wpa3("Home");
    wpa3.add("CTRL-EVENT-AUTH-REJECT 00:11:22:33:44:55 auth_type=3 auth_transaction=2 status_code=15", "");
    EXPECT_EQ(wpa3.fail(), nanowifi::Fail::WrongPassword);
    wpa3.add(connFailed, "Home");
    EXPECT_EQ(wpa3.fail(), nanowifi::Fail::WrongPassword);

    nanolinux::net::WpaJoinTally wpa2("Home");
    wpa2.add("CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=WRONG_KEY", "Home");
    EXPECT_EQ(wpa2.fail(), nanowifi::Fail::WrongPassword);
    wpa2.add("CTRL-EVENT-ASSOC-REJECT bssid=00:11:22:33:44:55 status_code=1", "");
    wpa2.add(connFailed, "Home");
    EXPECT_EQ(wpa2.fail(), nanowifi::Fail::WrongPassword);
}

// nano-144 wifiSavedNow: a refused key forgets only a network that never connected. Linux keeps the
// record wpa_supplicant lacks; a device with none yet counts every saved network as connected.
TEST_F(NetworkTest, EverConnectedRecord) {
    std::atomic<bool> haveCafe{false};
    std::atomic<bool> connected{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS")
            return std::string(kListHeader) + "0\tHome\tany\t\n" + (haveCafe ? "1\tCafe\tany\t\n" : "");
        if (c == "ADD_NETWORK") {
            haveCafe = true;
            return "1\n";
        }
        if (c == "STATUS") return connected ? "wpa_state=COMPLETED\nssid=Cafe\nid=1\n" : "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    // No record yet: Home, saved before, counts as connected, and the record is written.
    EXPECT_TRUE(n->wifiNetState("Home").everConnected);
    std::string text;
    if (FILE* f = fopen((root_ + o.netConfDir + "/connected").c_str(), "r")) {
        char buf[256];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        fclose(f);
    }
    EXPECT_EQ(text, nanolinux::net::hexOf("Home") + "\n");
    // A new network that does not connect never did.
    n->joinWifi("Cafe", 2, "password1", false);
    EXPECT_TRUE(n->wifiNetState("Cafe").found);
    EXPECT_FALSE(n->wifiNetState("Cafe").everConnected);
    // Once it connects, it did, and a new Network (Nano started again) reads that back.
    connected = true;
    n->joinWifi("Cafe", 2, "password1", true);
    EXPECT_TRUE(n->wifiNetState("Cafe").everConnected);
    EXPECT_TRUE(make()->wifiNetState("Cafe").everConnected);
}

// nano-144 review50: the forget after a failed join asks first, under the join lock.
TEST_F(NetworkTest, ForgetFailedJoinAsksFirst) {
    FakeWpaD wpa(sock(), [&](const std::string&) -> std::string { return ""; });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->forgetFailedJoin(3, [] { return false; }));   // a newer attempt took over
    EXPECT_EQ(wpa.count("REMOVE_NETWORK"), 0);
    EXPECT_TRUE(n->forgetFailedJoin(3, [] { return true; }));
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 3"), 1);
    EXPECT_EQ(wpa.count("SAVE_CONFIG"), 1);
    EXPECT_FALSE(n->forgetFailedJoin(-1, [] { return true; }));
}

TEST_F(NetworkTest, AddressesRouteAndDns) {
    std::atomic<bool> withAddress{true};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS")
            return std::string("wpa_state=COMPLETED\nssid=Home\nip_address=192.168.1.20\n") +
                   (withAddress ? "address=02:11:22:33:44:55\n" : "");
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    put(root_ + "/proc/net/route",
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
        "eth0\t00000000\t0102000A\t0003\t0\t0\t0\t00000000\t0\t0\t0\n"
        "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n"
        "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n");
    put(root_ + "/etc/resolv.conf", "# udhcpc\nsearch lan\nnameserver 192.168.1.1\nnameserver  9.9.9.9 \nnameserver 1.1.1.1\n");
    put(root_ + "/sys/class/net/wlan0/address", "02:aa:bb:cc:dd:ee\n");
    auto n = make();
    Network::WifiAddresses a = n->wifiAddresses(true);
    EXPECT_EQ(a.ip, "192.168.1.20");
    EXPECT_EQ(a.gw, "192.168.1.1");
    EXPECT_EQ(a.dns, "192.168.1.1");
    EXPECT_EQ(a.dns2, "9.9.9.9");
    EXPECT_EQ(a.mac, "02:11:22:33:44:55");
    a = n->wifiAddresses(false);
    EXPECT_EQ(a.gw, "");
    EXPECT_EQ(a.dns, "");
    withAddress = false;   // STATUS without it: the interface's sysfs address
    const Network::WifiMacAndIp m = n->wifiMacAndIp();
    EXPECT_EQ(m.mac, "02:aa:bb:cc:dd:ee");
    EXPECT_EQ(m.ip, "192.168.1.20");
    // The Internet test's probe (NET-WIFI) has its own tests below; here its name is not resolved.
    Network::WifiLink l = n->wifiLink();
    EXPECT_EQ(l.ip, "192.168.1.20");
}

// CU-FIRST-BOOT-11: the wired network is the one in use while it has a default route.
TEST_F(NetworkTest, AWiredNetworkGoesBeforeWifi) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nip_address=192.168.1.20\naddress=02:11:22:33:44:55\n";
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    const std::string wifiRoutes = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
                                   "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n";
    put(root_ + "/proc/net/route", wifiRoutes + "eth0\t00000000\t0100000A\t0003\t0\t0\t100\t00000000\t0\t0\t0\n");
    put(root_ + "/etc/resolv.conf", "nameserver 10.0.0.1\n");
    put(root_ + "/run/thimsy/net/resolv.wifi", "nameserver 192.168.1.1\n");
    put(root_ + "/sys/class/net/eth0/address", "00:e0:4c:68:00:01\n");
    ifaceAddresses["eth0"] = "10.0.0.20";
    auto n = make();
    const Network::WifiAddresses a = n->wiredAddresses();
    EXPECT_EQ(a.ip, "10.0.0.20");
    EXPECT_EQ(a.gw, "10.0.0.1");
    EXPECT_EQ(a.dns, "10.0.0.1");
    EXPECT_EQ(a.mac, "00:e0:4c:68:00:01");
    EXPECT_EQ(n->wifiAddresses(true).dns, "192.168.1.1");   // Wi-Fi's own, not the cable's
    EXPECT_EQ(n->wifiLink().ip, "10.0.0.20");
    EXPECT_EQ(n->wifiMacAndIp().ip, "10.0.0.20");
    EXPECT_EQ(n->wifiMacAndIp().mac, "02:11:22:33:44:55");
    // The cable is out (or its network has no way out): Wi-Fi's again.
    put(root_ + "/proc/net/route", wifiRoutes);
    EXPECT_EQ(n->wiredAddresses().ip, "");
    EXPECT_EQ(n->wiredAddresses().mac, "");
    EXPECT_EQ(n->wifiLink().ip, "192.168.1.20");
    EXPECT_EQ(n->wifiMacAndIp().ip, "192.168.1.20");
}

// Internet Connection Settings offers Wired Connection on Linux too, since thimsy-session's Wired module
// brings an adapter up by itself (CU-FIRST-BOOT-9 to 11).
TEST(WiredNet, IsAutomatic) { EXPECT_TRUE(nanoseam::wirednet::automatic()); }

// --- Bluetooth -------------------------------------------------------------------------------------

TEST_F(NetworkTest, BondedDevicesAreCheckedByInfo) {
    bt["show"] = out("\x1b[0;94m[bluetooth]\x1b[0m# Controller 00:1A:7D:DA:71:13 (public)\r\n\tPowered: yes\r\n");
    // An older bluetoothctl: no filter on devices, and paired-devices lists them all.
    bt["devices Paired"] = out("Too many arguments: 1 > 0\n", 1);
    bt["paired-devices"] = out("Device 11:22:33:44:55:66 Pad\nDevice 11:22:33:44:55:77 Speaker\n");
    bt["info 11:22:33:44:55:66"] = out("Device 11:22:33:44:55:66 (public)\n\tName: Pad Pro\n\tClass: 0x00002508\n"
                                       "\tPaired: yes\n\tConnected: yes\n");
    bt["info 11:22:33:44:55:77"] = out("Device 11:22:33:44:55:77 (public)\n\tAlias: Speaker\n\tPaired: no\n");
    auto n = make();
    const Network::BtList l = n->btListState();
    EXPECT_TRUE(l.on);
    ASSERT_EQ(l.devices.size(), 1u);
    EXPECT_EQ(l.devices[0].address, "11:22:33:44:55:66");
    EXPECT_EQ(l.devices[0].name, "Pad Pro");
    EXPECT_EQ(l.devices[0].cod, 0x2508);
    EXPECT_TRUE(l.devices[0].bonded);
    EXPECT_TRUE(l.devices[0].connected);
    EXPECT_EQ(n->bondedBt().size(), 1u);
    EXPECT_TRUE(n->btRadioOn());
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: no\n");
    EXPECT_FALSE(n->btListState().on);
    EXPECT_TRUE(n->btListState().devices.empty());
}

TEST_F(NetworkTest, InquiryListsWhatWasFound) {
    bt["devices"] = out("Device 11:22:33:44:55:66 Pad\nDevice AA:BB:CC:DD:EE:01 AA-BB-CC-DD-EE-01\nnot a device\n");
    bt["info 11:22:33:44:55:66"] = out("\tName: Pad\n\tClass: 0x00002508\n\tPaired: yes\n\tConnected: yes\n");
    bt["info AA:BB:CC:DD:EE:01"] = out("Device AA:BB:CC:DD:EE:01 not available\n", 1);
    auto n = make();
    const std::vector<nanoplat::BtDevEntry> d = n->discoverBt();
    EXPECT_EQ(ran("--timeout 8 scan on"), 1);
    EXPECT_EQ(timeouts["--timeout 8 scan on"], 13000);
    ASSERT_EQ(d.size(), 2u);
    EXPECT_TRUE(d[0].bonded);
    EXPECT_FALSE(d[0].connected);   // as an inquiry reports it
    EXPECT_EQ(d[1].name, "AA-BB-CC-DD-EE-01");
    EXPECT_FALSE(d[1].bonded);
    (void)n->btWizScan();
    EXPECT_EQ(ran("--timeout 15 scan on"), 1);
}

TEST_F(NetworkTest, PairTrustsAndConnects) {
    const std::string mac = "11:22:33:44:55:66";
    bt["info " + mac] = out("\tName: Pad\n\tPaired: yes\n");
    auto n = make();
    EXPECT_TRUE(n->pairBt(mac));
    EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "--agent NoInputNoOutput pair " + mac, "info " + mac,
                                              "trust " + mac, "connect " + mac}));
    EXPECT_GE(timeouts["--agent NoInputNoOutput pair " + mac], 30000);
    runs.clear();
    // No pairing agent runs: a pairing that must ask, or give a PIN, never becomes one without either.
    EXPECT_FALSE(n->btWizPair(mac, "--ask"));
    EXPECT_FALSE(n->btWizPair(mac, "1234"));
    EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "info " + mac}));
    runs.clear();
    bt["info " + mac] = out("\tName: Pad\n\tPaired: no\n");
    EXPECT_FALSE(n->pairBt(mac));
    EXPECT_EQ(runs.size(), 3u);   // info, pair and info: no trust or connect
    runs.clear();
    EXPECT_FALSE(n->pairBt("11:22:33:44:55"));
    EXPECT_FALSE(n->btWizPair("11:22:33:44:55:66; reboot", ""));
    EXPECT_TRUE(runs.empty());
}

TEST_F(NetworkTest, RemoveAndAnInboundAnswerWithoutAnAgent) {
    const std::string mac = "11:22:33:44:55:66";
    bt["remove " + mac] = out("[DEL] Device 11:22:33:44:55:66 Pad\nDevice has been removed\n");
    auto n = make();
    EXPECT_TRUE(n->unpairBt(mac));
    EXPECT_LE(timeouts["remove " + mac], 4000);   // the menu's input thread waits on it
    EXPECT_TRUE(n->btWizUnpair(mac));
    const size_t before = runs.size();
    n->btConfirmInbound(mac, 0);   // no pairing agent runs: logged
    EXPECT_EQ(runs.size(), before);
    EXPECT_FALSE(n->unpairBt("not-a-mac"));
    EXPECT_FALSE(n->btWizConnect("not-a-mac"));
    EXPECT_FALSE(n->btWizDisconnect("11:22:33:44:55:66; reboot"));
    EXPECT_EQ(runs.size(), before);
}

// --- the wizard's Connect, Disconnect and list (padmerge56, BTPADS58) ---------------------------------

namespace {

// A pad as BlueZ shows it while time passes: `up` says whether its link is there at a moment of the clock
// that the waits (and a slow bluetoothctl) move.
class BtLinkTest : public NetworkTest {
 protected:
    void SetUp() override {
        NetworkTest::SetUp();
        o.sleep = [this](int ms) { now += ms; };
        const auto canned = o.run;
        o.run = [this, canned](const std::vector<std::string>& argv, int timeoutMs) {
            const std::string verb = argv.size() > 1 ? argv[1] : "";
            RunResult r = canned(argv, timeoutMs);
            if (verb == "connect") {
                connectAt = ms();
                now += connectTakes;
            }
            if (verb == "disconnect") disconnectAt = ms();
            if (argv.size() == 3 && verb == "info" && argv[2] == mac && !bt.count("info " + mac))
                return out(std::string("\tName: Pad\n\tPaired: yes\n\tConnected: ") + (up() ? "yes\n" : "no\n"));
            return r;
        };
    }
    // From fromMs on nothing answers bluetoothctl: every run takes its whole time and says nothing.
    void silentFrom(int fromMs) {
        const auto answered = o.run;
        o.run = [this, answered, fromMs](const std::vector<std::string>& argv, int timeoutMs) {
            const RunResult r = answered(argv, timeoutMs);
            if (ms() < fromMs) return r;
            now += timeoutMs;
            return RunResult{128 + 9, true, ""};
        };
    }
    int ms() const { return (int)(now - 1000); }
    const std::string mac = "11:22:33:44:55:66";
    std::function<bool()> up = [] { return false; };
    int connectTakes = 200;
    int connectAt = -1, disconnectAt = -1;
};

const char kFailed[] = "Attempting to connect to 11:22:33:44:55:66\nFailed to connect: org.bluez.Error.Failed br-connection-page-timeout\n";
const char kConnected[] = "Attempting to connect to 11:22:33:44:55:66\nConnection successful\n";

}  // namespace

TEST_F(BtLinkTest, ConnectAnswersOnceTheLinkHasHeld) {
    bt["connect " + mac] = out(kConnected);
    up = [this] { return connectAt >= 0; };
    EXPECT_TRUE(make()->btWizConnect(mac));
    EXPECT_EQ(ms(), 200 + 3 * 500);
    EXPECT_EQ(ran("connect " + mac), 1);
}

// BlueZ said "successful", and the pad is gone again: that is no connection.
TEST_F(BtLinkTest, ALinkThatDropsIsNotAConnection) {
    bt["connect " + mac] = out(kConnected);
    up = [this] { return connectAt >= 0 && ms() < 1500; };
    EXPECT_FALSE(make()->btWizConnect(mac));
    EXPECT_GE(ms(), 36000);
    EXPECT_LE(ms(), 36500);
    // It drops and comes back: the looks are counted from the start again.
    now = 1000;
    connectAt = -1;
    up = [this] { return connectAt >= 0 && (ms() < 1500 || ms() >= 4000); };
    EXPECT_TRUE(make()->btWizConnect(mac));
    EXPECT_GE(ms(), 4000 + 2 * 500);
    EXPECT_LE(ms(), 4000 + 3 * 500 + 200);
}

// Nothing there: the wizard's "could not connect", and nothing of it is left running or undone.
TEST_F(BtLinkTest, NoPadIsAFailureAfter36Seconds) {
    bt["connect " + mac] = out(kFailed, 1);
    EXPECT_FALSE(make()->btWizConnect(mac));
    EXPECT_GE(ms(), 36000);
    EXPECT_LE(ms(), 36500);
    EXPECT_EQ(ran("connect " + mac), 1);
    for (const std::string& r : runs) EXPECT_TRUE(r == "connect " + mac || r == "info " + mac) << r;
    // BlueZ's attempt itself may take most of that time: the whole wait stays 36 s.
    now = 1000;
    connectTakes = 20000;
    bt["connect " + mac] = RunResult{128 + 9, true, "Attempting to connect to 11:22:33:44:55:66\n"};
    EXPECT_FALSE(make()->btWizConnect(mac));
    EXPECT_GE(ms(), 36000);
    EXPECT_LE(ms(), 36500);
}

// Connect pressed, then the pad switched on: BlueZ's attempt has failed by then, and the pad connects itself.
TEST_F(BtLinkTest, APadSwitchedOnDuringTheWaitConnects) {
    up = [this] { return ms() >= 25000; };
    for (const RunResult& attempt : {out(kFailed, 1), out("Failed to connect: org.bluez.Error.InProgress br-connection-busy\n", 1)}) {
        now = 1000;
        bt["connect " + mac] = attempt;
        EXPECT_TRUE(make()->btWizConnect(mac));
        EXPECT_GE(ms(), 25000 + 2 * 500);
        EXPECT_LE(ms(), 25000 + 3 * 500 + 200);
    }
}

// Switched on at the very end of the 30 s the wait is for (review58-4): the link still has time to hold, also
// when each look takes a moment.
TEST_F(BtLinkTest, APadSwitchedOnAfter30SecondsStillHasTimeToHold) {
    bt["connect " + mac] = out(kFailed, 1);
    up = [this] { return ms() >= 31000; };
    const auto quick = o.run;
    o.run = [this, quick](const std::vector<std::string>& argv, int timeoutMs) {
        if (argv.size() > 1 && argv[1] == "info") now += 300;
        return quick(argv, timeoutMs);
    };
    EXPECT_TRUE(make()->btWizConnect(mac));
    EXPECT_GT(ms(), 32000);   // the wait this had before would have said it did not connect
    EXPECT_LT(ms(), 36000);
}

// Out of range, a link is still shown for some seconds: one that was up before has to hold for longer.
TEST_F(BtLinkTest, ALinkThatWasUpBeforeHasToHoldLonger) {
    bt["connect " + mac] = out(kConnected);
    up = [] { return true; };
    EXPECT_TRUE(make()->btWizConnect(mac));
    EXPECT_EQ(ms(), 200 + 12 * 500);
    now = 1000;
    up = [this] { return ms() < 4000; };
    EXPECT_FALSE(make()->btWizConnect(mac));
}

// Nothing to wait for: told at once.
TEST_F(BtLinkTest, ARefusedConnectIsToldAtOnce) {
    connectTakes = 0;
    for (const RunResult& r :
         {out("Device 11:22:33:44:55:66 not available\n", 1), out("No default controller available\n", 1),
          out("Failed to connect: org.bluez.Error.NotReady br-connection-adapter-not-powered\n", 1), out("", 127)}) {
        SCOPED_TRACE(r.out);
        now = 1000;
        bt["connect " + mac] = r;
        EXPECT_FALSE(make()->btWizConnect(mac));
        EXPECT_EQ(ms(), 0);
    }
}

// Bluetooth switched off: its daemons do not run, and nothing is asked.
TEST_F(BtLinkTest, WithBluetoothOffBothAreToldAtOnce) {
    props["persist.thimsy.bluetooth.enabled"] = "0";
    auto n = make();
    EXPECT_FALSE(n->btWizConnect(mac));
    EXPECT_FALSE(n->btWizDisconnect(mac));
    EXPECT_EQ(ms(), 0);
    EXPECT_TRUE(runs.empty());
}

// The switch is on and bluetoothd is not there (it crashed): bluetoothctl waits for it without a word until
// it is ended. Two looks of 3 s tell, not the whole wait; and the next press is answered at once.
TEST_F(BtLinkTest, ABluetoothdThatIsGoneIsToldAfterTwoLooks) {
    silentFrom(0);
    for (const bool connect : {true, false}) {
        SCOPED_TRACE(connect ? "connect" : "disconnect");
        now = 1000;
        runs.clear();
        auto n = make();
        const auto press = [&] { return connect ? n->btWizConnect(mac) : n->btWizDisconnect(mac); };
        EXPECT_FALSE(press());
        EXPECT_EQ(ms(), 6000);
        EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "info " + mac}));
        EXPECT_FALSE(press());
        EXPECT_EQ(ms(), 6000);
        EXPECT_EQ(runs.size(), 2u);
    }
}

TEST_F(BtLinkTest, ABluetoothdThatEndsDuringTheWaitEndsIt) {
    bt["connect " + mac] = out(kFailed, 1);
    silentFrom(5000);
    EXPECT_FALSE(make()->btWizConnect(mac));
    EXPECT_GE(ms(), 5000 + 2 * 3000);
    EXPECT_LE(ms(), 5000 + 2 * 3000 + 3 * 500);
}

// One look that is late while BlueZ is busy ends nothing, before the attempt or during it.
TEST_F(BtLinkTest, OneLateLookEndsNothing) {
    bt["connect " + mac] = out(kConnected);
    up = [this] { return connectAt >= 0; };
    int looks = 0;
    const auto answered = o.run;
    o.run = [&](const std::vector<std::string>& argv, int timeoutMs) {
        const RunResult r = answered(argv, timeoutMs);
        if (argv.size() < 2 || argv[1] != "info") return r;
        looks++;
        if (looks != 1 && looks != 4) return r;   // the first look, and one between two that show the link
        now += timeoutMs;
        return RunResult{128 + 9, true, ""};
    };
    EXPECT_TRUE(make()->btWizConnect(mac));
    EXPECT_EQ(looks, 7);   // late, answered; then up, late, up, up, up
}

// The list is read right after: it must not still say connected.
TEST_F(BtLinkTest, DisconnectAnswersOnceTheLinkHasEnded) {
    bt["disconnect " + mac] = out("Attempting to disconnect from 11:22:33:44:55:66\nSuccessful disconnected\n");
    bt["devices Paired"] = out("Device 11:22:33:44:55:66 Pad\n");
    up = [this] { return disconnectAt < 0 || ms() < disconnectAt + 2000; };
    auto n = make();
    EXPECT_TRUE(n->btWizDisconnect(mac));
    EXPECT_EQ(ms(), 2000);
    const std::vector<nanoplat::BtDevEntry> d = n->bondedBt();
    ASSERT_EQ(d.size(), 1u);   // its row stays, for the next Connect
    EXPECT_FALSE(d[0].connected);
    // Gone already (BlueZ: not connected): done.
    now = 1000;
    bt["disconnect " + mac] = out("Failed to disconnect: org.bluez.Error.NotConnected\n", 1);
    up = [] { return false; };
    EXPECT_TRUE(n->btWizDisconnect(mac));
    EXPECT_EQ(ms(), 0);
    // A link that will not end is said so after 8 s; a refusal at once.
    up = [] { return true; };
    EXPECT_FALSE(n->btWizDisconnect(mac));
    EXPECT_EQ(ms(), 8000);
    now = 1000;
    bt["disconnect " + mac] = out("No default controller available\n", 1);
    EXPECT_FALSE(n->btWizDisconnect(mac));
    EXPECT_EQ(ms(), 0);
}

// Backed out of one Connect, another one started: each ends by itself, and the first one's end stops nothing.
TEST_F(BtLinkTest, TwoConnectsAtOnceDoNotEndEachOther) {
    const std::string other = "11:22:33:44:55:77";
    bt["connect " + mac] = out(kFailed, 1);
    bt["connect " + other] = out(kConnected);
    bt["info " + other] = out("\tName: Pad\n\tPaired: yes\n\tConnected: yes\n");
    auto n = make();
    const auto wait = o.sleep;
    bool second = false;
    o.sleep = [&](int ms) {
        wait(ms);
        if (!second) {
            second = true;
            EXPECT_TRUE(n->btWizConnect(other));   // while the first one waits
        }
    };
    EXPECT_FALSE(make()->btWizConnect(mac));
    EXPECT_TRUE(second);
    for (const std::string& r : runs) {
        EXPECT_EQ(r.find("disconnect"), std::string::npos) << r;
        EXPECT_EQ(r.find("cancel"), std::string::npos) << r;
    }
}

// Every paired device has its row, as many as there are: the connected ones first and marked, the end of the
// address where two have one name. The rows are the menu's own (NanoBtRows.h), over this list.
TEST_F(NetworkTest, TheListShowsEveryPairedDevice) {
    std::string listed;
    for (int i = 10; i < 26; ++i) {
        const std::string a = "02:00:00:00:00:" + std::to_string(i);
        listed += "Device " + a + " x\n";
        bt["info " + a] = out(std::string("\tName: ") + (i < 25 ? "8BitDo Ultimate 2" : "Headphones") +
                              "\n\tPaired: yes\n\tConnected: " + (i == 12 || i == 25 ? "yes\n" : "no\n"));
    }
    bt["devices Paired"] = out(listed);
    const std::vector<nanoplat::BtDevEntry> d = make()->bondedBt();
    ASSERT_EQ(d.size(), 16u);
    std::vector<nanoplat::BtDevEntry> rows;
    for (size_t i : nanobt::chooserOrder(d)) rows.push_back(d[i]);
    ASSERT_EQ(rows.size(), 16u);
    EXPECT_EQ(nanobt::chooserLabel(rows, 0, "(Connected)"), "8BitDo Ultimate 2 00:12   (Connected)");
    EXPECT_EQ(nanobt::chooserLabel(rows, 1, "(Connected)"), "Headphones   (Connected)");
    EXPECT_EQ(nanobt::chooserLabel(rows, 2, "(Connected)"), "8BitDo Ultimate 2 00:10");
    EXPECT_EQ(nanobt::chooserLabel(rows, 15, "(Connected)"), "8BitDo Ultimate 2 00:24");
}

// BlueZ is busy with a connect and one info is late: the pad keeps its row.
TEST_F(NetworkTest, ALateInfoDoesNotTakeAPairedDevicesRow) {
    const std::string a = "11:22:33:44:55:66", b = "11:22:33:44:55:77";
    bt["devices Paired"] = out("Device " + a + " Pad\nDevice " + b + " Speaker\n");
    bt["info " + a] = RunResult{128 + 9, true, ""};
    bt["info " + b] = out("\tName: Speaker\n\tPaired: yes\n\tConnected: yes\n");
    std::vector<nanoplat::BtDevEntry> d = make()->bondedBt();
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d[0].name, "Pad");
    EXPECT_TRUE(d[0].bonded);
    EXPECT_FALSE(d[0].connected);
    EXPECT_TRUE(d[1].connected);
    // Unpaired in between: no row. And an older bluetoothctl's list is of every device: info alone says
    // which are paired.
    bt["info " + a] = out("Device " + a + " not available\n", 1);
    EXPECT_EQ(make()->bondedBt().size(), 1u);
    bt["info " + a] = RunResult{128 + 9, true, ""};
    bt["devices Paired"] = out("Too many arguments: 1 > 0\n", 1);
    bt["paired-devices"] = out("Device " + a + " Pad\nDevice " + b + " Speaker\n");
    EXPECT_EQ(make()->bondedBt().size(), 1u);
}

// A scan left behind (Back, then Pair Device again) runs out by itself: neither it nor its end stops the next
// one. BlueZ scans while any client asks, and each bluetoothctl is one.
TEST_F(NetworkTest, AnAbandonedScanEndsNoOther) {
    auto n = make();
    const auto canned = o.run;
    bool inside = false;
    o.run = [&](const std::vector<std::string>& argv, int timeoutMs) {
        if (!inside && argv.size() > 2 && argv[1] == "--timeout") {
            inside = true;
            EXPECT_EQ(n->btWizScan().size(), 1u);   // the second, whole, while the first one runs
        }
        return canned(argv, timeoutMs);
    };
    bt["devices"] = out("Device 11:22:33:44:55:66 Pad\n");
    EXPECT_EQ(make()->btWizScan().size(), 1u);
    EXPECT_EQ(ran("--timeout 15 scan on"), 2);
    for (const std::string& r : runs) EXPECT_EQ(r.find("scan off"), std::string::npos) << r;
}

TEST_F(NetworkTest, BluetoothdNotAnsweringBacksOff) {
    btDefault = RunResult{128 + 9, true, ""};   // what BlueZ 5.86's bluetoothctl says then: nothing
    auto n = make();
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_TRUE(n->btListState().devices.empty());
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(runs.size(), 2u);   // two silent runs, then none for 30 s
    now += 30000;
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(runs.size(), 3u);
}

// A run that was late once, between runs that were answered, stops nothing.
TEST_F(NetworkTest, OneSilentRunDoesNotBackOff) {
    auto n = make();
    for (int i = 0; i < 3; i++) {
        bt["show"] = RunResult{128 + 9, true, ""};
        EXPECT_FALSE(n->btRadioOn());
        bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: yes\n");
        EXPECT_TRUE(n->btRadioOn());
    }
    EXPECT_EQ(ran("show"), 6);
}

// w5-linux-3: with Bluetooth off (the default, and a device without it) D35bluetooth runs neither the
// bus nor bluetoothd, and the net poll asks every few seconds: no bluetoothctl then.
TEST_F(NetworkTest, NoBluetoothctlWhileTheDaemonsAreNotMeantToRun) {
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: yes\n");
    struct Case {
        const char* what;
        const char* hasBt;
        const char* enabled;
        bool bus;
    };
    for (const Case& c : {Case{"off", "true", "0", false}, Case{"unset", "true", "", false},
                          Case{"no Bluetooth", "false", "1", false}, Case{"no bus yet", "true", "1", false},
                          Case{"no Bluetooth, bus", "", "1", true},
                          Case{"off, bus left", "true", "0", true}, Case{"unset, bus left", "true", "", true}}) {
        SCOPED_TRACE(c.what);
        props["ro.thimsy.device.bluetooth"] = c.hasBt;
        props["persist.thimsy.bluetooth.enabled"] = c.enabled;
        if (c.bus)
            put(root_ + "/run/dbus/system_bus_socket", "");
        else
            unlink((root_ + "/run/dbus/system_bus_socket").c_str());
        runs.clear();
        auto n = make();
        Network::WifiLevel wl = Network::kWifiLevel_Unknown;
        Network::BtLevel bl = Network::kBtLevel_Unknown;
        int bars = 0, connected = 0;
        std::string ssid;
        n->pollState(wl, bars, ssid, bl, connected);
        EXPECT_EQ(bl, Network::kBtLevel_Off);
        EXPECT_FALSE(n->btRadioOn());
        EXPECT_FALSE(n->btListState().on);
        EXPECT_TRUE(runs.empty());
    }
    // On, with the bus: asked.
    props["ro.thimsy.device.bluetooth"] = "true";
    props["persist.thimsy.bluetooth.enabled"] = "1";
    put(root_ + "/run/dbus/system_bus_socket", "");
    EXPECT_TRUE(make()->btRadioOn());
    EXPECT_EQ(ran("show"), 1);
}

// w5-linux-1: the PS3 wizard's Turn On/Off is the whole switch (the key, D35bluetooth, the radio),
// as the legacy screen's: `power on` alone has no bluetoothd while Bluetooth is off.
TEST_F(NetworkTest, SetBtRadioIsTheWholeSwitch) {
    auto n = make();
    n->setBtRadio(true);
    EXPECT_EQ(runs, (std::vector<std::string>{"ask bt:on", "power on"}));
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("persist.thimsy.bluetooth.enabled", v, "");
    EXPECT_STREQ(v, "1");
    runs.clear();
    n->setBtRadio(false);
    EXPECT_EQ(runs, (std::vector<std::string>{"power off", "ask bt:off"}));   // the radio first
    property_get("persist.thimsy.bluetooth.enabled", v, "");
    EXPECT_STREQ(v, "0");

    // No Bluetooth on this device or image (the session's error:none): no bluetoothctl, and the key
    // goes back to 0.
    runs.clear();
    askReply = nanolinux::actions::SessionReply{nanolinux::actions::SessionReply::State::Error, "none"};
    n->setBtRadio(true);
    EXPECT_EQ(runs, (std::vector<std::string>{"ask bt:on"}));
    property_get("persist.thimsy.bluetooth.enabled", v, "");
    EXPECT_STREQ(v, "0");

    // `power on` failing at once while bluetoothd registers the controller: tried again.
    runs.clear();
    askReply = nanolinux::actions::SessionReply{nanolinux::actions::SessionReply::State::Ok, ""};
    bt["power on"] = out("No default controller available\n", 1);
    slept = 0;
    n->setBtRadio(true);
    EXPECT_EQ(ran("power on"), 5);
    EXPECT_EQ(slept, 4 * 500);
}

// The switch ends the back-off of a bluetoothd that did not answer: it was just started.
TEST_F(NetworkTest, SetBtRadioEndsTheBackOff) {
    btDefault = RunResult{128 + 9, true, ""};
    auto n = make();
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(ran("show"), 2);
    EXPECT_FALSE(n->btRadioOn());
    EXPECT_EQ(ran("show"), 2);   // backing off
    btDefault = RunResult{0, false, ""};
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: yes\n");
    n->setBtRadio(true);
    EXPECT_TRUE(n->btRadioOn());
    EXPECT_EQ(ran("show"), 3);
}

// w5-linux-9: BlueZ drops an unpaired device it found TemporaryTimeout (30 s) after it last saw it; a
// device chosen later is looked for again before the pairing.
TEST_F(NetworkTest, PairLooksAgainForADeviceBlueZDropped) {
    const std::string mac = "11:22:33:44:55:66";
    int infos = 0;
    o.run = [this, &infos, mac](const std::vector<std::string>& argv, int timeoutMs) {
        std::string key;
        for (size_t i = 1; i < argv.size(); i++) key += (i > 1 ? " " : "") + argv[i];
        runs.push_back(key);
        timeouts[key] = timeoutMs;
        if (key == "info " + mac && infos++ == 0) return out("Device " + mac + " not available\n", 1);
        if (key == "info " + mac) return out("\tName: Pad\n\tPaired: yes\n");
        return RunResult{0, false, ""};
    };
    EXPECT_TRUE(make()->btWizPair(mac, ""));
    EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "--timeout 5 scan on", "--agent NoInputNoOutput pair " + mac,
                                              "info " + mac, "trust " + mac, "connect " + mac}));
    EXPECT_EQ(timeouts["--timeout 5 scan on"], 10000);
}

// --- the pairing agent (BT-AGENT) -------------------------------------------------------------------

namespace {

// thimsy-btagent's side of sys.thimsy.bt.pair_cmd, played from the waits between Nano's looks:
// it takes the command ("<seq> pairing") at the first look, then answers with `result` (none: never).
class AgentNetworkTest : public NetworkTest {
 protected:
    void SetUp() override {
        NetworkTest::SetUp();
        props["sys.thimsy.btagent.ready"] = "1";
        o.setProp = [this](const char* key, const char* value) {
            props[key] = value;
            sets.push_back(std::string(key) + "=" + value);
            return 0;
        };
        o.sleep = [this](int ms) {
            slept += ms;
            const std::string cmd = props["sys.thimsy.bt.pair_cmd"];
            if (!agentAnswers || cmd.empty()) return;
            const std::string seq = cmd.substr(0, cmd.find('\t'));
            std::string& r = props["sys.thimsy.bt.pair_result"];
            if (r.empty()) {   // Nano clears it before each command: a new one
                r = seq + " pairing";
                looks = 0;
            } else if (r == seq + " pairing" && !result.empty() && ++looks >= 2) {
                r = seq + " " + result;
            }
        };
        bt["info " + mac] = out("\tName: Pad\n\tPaired: yes\n");
    }
    const std::string mac = "11:22:33:44:55:66";
    bool agentAnswers = true;
    std::string result = "ok";
    int looks = 0;
    std::vector<std::string> sets;
};

}  // namespace

// The wizard's "--ask" pairing goes through the agent: no NoInputNoOutput pairing of Nano's own, then
// the trust and connect as before.
TEST_F(AgentNetworkTest, WizardPairingGoesThroughTheAgent) {
    auto n = make();
    EXPECT_TRUE(n->btWizPair(mac, "--ask"));
    EXPECT_EQ(props["sys.thimsy.bt.pair_cmd"], "1\t" + mac + "\task");
    EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "info " + mac, "trust " + mac, "connect " + mac}));
    // The next command is numbered one on; a PIN goes with its command; none is "auto".
    EXPECT_TRUE(n->btWizPair(mac, "1234"));
    EXPECT_EQ(props["sys.thimsy.bt.pair_cmd"], "2\t" + mac + "\tpin\t1234");
    EXPECT_TRUE(n->btWizPair(mac, ""));
    EXPECT_EQ(props["sys.thimsy.bt.pair_cmd"], "3\t" + mac + "\tauto");
    // Not a PIN the agent could give (a blank, too long): nothing runs.
    runs.clear();
    EXPECT_FALSE(n->btWizPair(mac, "12 34"));
    EXPECT_FALSE(n->btWizPair(mac, "12345678901234567"));
    EXPECT_TRUE(runs.empty());
    EXPECT_EQ(props["sys.thimsy.bt.pair_cmd"], "3\t" + mac + "\tauto");
}

TEST_F(AgentNetworkTest, AFailedPairingIsNotTrusted) {
    result = "error:AuthenticationFailed";
    auto n = make();
    EXPECT_FALSE(n->btWizPair(mac, "--ask"));
    EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac}));   // the look before; no trust or connect
}

// An agent that does not take the command (it died with its key set): nothing is paired when the
// device's questions, or the PIN, would be left out; a pairing with neither goes on without it.
TEST_F(AgentNetworkTest, ASilentAgentPairsNothingThatAsks) {
    agentAnswers = false;
    auto n = make();
    EXPECT_FALSE(n->btWizPair(mac, "--ask"));
    EXPECT_GE(slept, 3000);
    EXPECT_LT(slept, 4000);
    EXPECT_FALSE(n->btWizPair(mac, "1234"));
    EXPECT_EQ(ran("--agent NoInputNoOutput pair " + mac), 0);
    EXPECT_EQ(ran("trust " + mac), 0);
    EXPECT_TRUE(n->btWizPair(mac, ""));
    EXPECT_EQ(ran("--agent NoInputNoOutput pair " + mac), 1);
}

// The user never answers: Nano stops waiting after gammaos-net's 320 s and cancels, as Back does.
TEST_F(AgentNetworkTest, AnUnansweredPairingIsCancelled) {
    result.clear();
    auto n = make();
    EXPECT_FALSE(n->btWizPair(mac, "--ask"));
    EXPECT_EQ(slept, 320000);
    EXPECT_EQ(props["sys.gammaos.bt.pair_reply"], "cancel");
    // Without questions it waits 60 s.
    slept = 0;
    props["sys.gammaos.bt.pair_reply"] = "";   // btWizPairAsync clears it before each pairing
    EXPECT_FALSE(n->btWizPair(mac, ""));
    EXPECT_EQ(slept, 60000);
}

// Back while the device is looked for again, before the agent has the command: nothing is paired, and the
// "cancel" is used up, so it does not end the next pairing.
TEST_F(AgentNetworkTest, BackBeforeThePairingBeganCancelsItAndNotTheNext) {
    bt["info " + mac] = out("Device " + mac + " not available\n", 1);
    const auto canned = o.run;
    bool back = true;
    o.run = [&, canned](const std::vector<std::string>& argv, int timeoutMs) {
        if (back && argv.size() > 2 && argv[1] == "--timeout") props["sys.gammaos.bt.pair_reply"] = "cancel";
        return canned(argv, timeoutMs);
    };
    for (const char* ready : {"1", ""}) {   // with the agent, and without one
        SCOPED_TRACE(ready);
        props["sys.thimsy.btagent.ready"] = ready;
        runs.clear();
        EXPECT_FALSE(make()->btWizPair(mac, "--ask"));
        EXPECT_EQ(props["sys.thimsy.bt.pair_cmd"], "");
        EXPECT_EQ(props["sys.gammaos.bt.pair_reply"], "");
        EXPECT_EQ(runs, (std::vector<std::string>{"info " + mac, "--timeout 5 scan on"}));
    }
    back = false;
    props["sys.thimsy.btagent.ready"] = "1";
    bt["info " + mac] = out("\tName: Pad\n\tPaired: yes\n");
    EXPECT_TRUE(make()->btWizPair(mac, "--ask"));
}

TEST_F(AgentNetworkTest, DiscoverableWindow) {
    EXPECT_TRUE(nanolinux::net::btSetDiscoverable(120, o));
    EXPECT_EQ(runs, (std::vector<std::string>{"pairable on", "discoverable-timeout 120", "discoverable on"}));
    runs.clear();
    EXPECT_TRUE(nanolinux::net::btSetDiscoverable(0, o));
    EXPECT_EQ(runs, (std::vector<std::string>{"discoverable off"}));
    runs.clear();
    EXPECT_FALSE(nanolinux::net::btSetDiscoverable(-1, o));
    EXPECT_FALSE(nanolinux::net::btSetDiscoverable(3601, o));
    bt["pairable on"] = out("Failed to set pairable on: org.bluez.Error.Failed\n", 1);
    EXPECT_FALSE(nanolinux::net::btSetDiscoverable(120, o));
    EXPECT_EQ(runs, (std::vector<std::string>{"pairable on"}));
    // Bluetooth off: no bluetoothctl (the wizard's Turn Off also ends the window: the daemons stop).
    runs.clear();
    props["persist.thimsy.bluetooth.enabled"] = "0";
    EXPECT_FALSE(nanolinux::net::btSetDiscoverable(0, o));
    EXPECT_TRUE(runs.empty());
}

TEST_F(AgentNetworkTest, InboundAnswersGoToTheAgent) {
    const std::string phone = "AA:BB:CC:DD:EE:FF";
    EXPECT_TRUE(nanolinux::net::btConfirmInbound(phone, 2, false, o));
    EXPECT_EQ(props["sys.thimsy.bt.inbound_reply"], phone + " reject");
    auto n = make();
    n->btConfirmInbound(phone, 2);   // btWizInboundAcceptAsync
    EXPECT_EQ(props["sys.thimsy.bt.inbound_reply"], phone + " accept");
    EXPECT_FALSE(nanolinux::net::btConfirmInbound("AA:BB:CC:DD:EE:FF; reboot", 2, true, o));
    props["sys.thimsy.btagent.ready"] = "";
    props["sys.thimsy.bt.inbound_reply"] = "";
    EXPECT_FALSE(nanolinux::net::btConfirmInbound(phone, 2, true, o));
    EXPECT_EQ(props["sys.thimsy.bt.inbound_reply"], "");
    EXPECT_TRUE(runs.empty());
}

// --- NET-WIFI: the wizard's advanced settings ------------------------------------------------------

namespace {

std::string slurp(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return out;
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

bool exists(const std::string& path) { return access(path.c_str(), F_OK) == 0; }

nanoseam::wificonfig::IpConfig staticConfig() {
    nanoseam::wificonfig::IpConfig ip;
    ip.staticIp = true;
    ip.address = "192.168.001.050";
    ip.subnet = "255.255.255.0";
    ip.gateway = "192.168.1.1";
    ip.dns1 = "1.1.1.1";
    ip.dns2 = "";
    ip.useProxy = true;
    ip.proxyHost = "proxy.lan";
    ip.proxyPort = "3128";
    ip.manualMtu = true;
    ip.mtu = "1400";
    return ip;
}

}  // namespace

TEST(NetworkSettings, NetmaskPrefixes) {
    using nanolinux::net::prefixOfNetmask;
    EXPECT_EQ(prefixOfNetmask("255.255.255.0"), 24);
    EXPECT_EQ(prefixOfNetmask("255.255.0.0"), 16);
    EXPECT_EQ(prefixOfNetmask("255.255.255.255"), 32);
    EXPECT_EQ(prefixOfNetmask("255.255.255.252"), 30);
    EXPECT_EQ(prefixOfNetmask("128.0.0.0"), 1);
    EXPECT_EQ(prefixOfNetmask(" 24 "), 24);
    EXPECT_EQ(prefixOfNetmask("255.0.255.0"), -1);   // not contiguous
    EXPECT_EQ(prefixOfNetmask("255.255.255.1"), -1);
    EXPECT_EQ(prefixOfNetmask(" 255.255.+255.0"), 24);   // as the wizard's sscanf reads it
    EXPECT_EQ(prefixOfNetmask("0.0.0.0"), -1);
    EXPECT_EQ(prefixOfNetmask("255.255.256.0"), -1);
    EXPECT_EQ(prefixOfNetmask("33"), -1);
    EXPECT_EQ(prefixOfNetmask(""), -1);
}

TEST(NetworkSettings, TheFileText) {
    using nanolinux::net::settingsText;
    std::string text, why;
    ASSERT_TRUE(settingsText(staticConfig(), &text, &why)) << why;
    EXPECT_NE(text.find("\nip=static\naddress=192.168.1.50\nprefix=24\ngateway=192.168.1.1\n"
                        "dns1=1.1.1.1\ndns2=\nproxy=proxy.lan:3128\nmtu=1400\n"), std::string::npos) << text;
    EXPECT_EQ(text[0], '#');   // a comment line first

    // Automatic address, manual DNS: as the firmware's --dns-only, only with a primary server.
    nanoseam::wificonfig::IpConfig dhcp;
    dhcp.manualDns = true;
    dhcp.dns1 = "8.8.8.8";
    dhcp.dns2 = "8.8.4.4";
    dhcp.address = "10.0.0.1";   // ignored: the address is automatic
    ASSERT_TRUE(settingsText(dhcp, &text, &why));
    EXPECT_NE(text.find("\nip=dhcp\naddress=\nprefix=\ngateway=\ndns1=8.8.8.8\ndns2=8.8.4.4\nproxy=\nmtu=\n"),
              std::string::npos) << text;
    dhcp.dns1 = "";
    ASSERT_TRUE(settingsText(dhcp, &text, &why));
    EXPECT_NE(text.find("\ndns1=\ndns2=\n"), std::string::npos) << text;
    dhcp.manualDns = false;
    dhcp.dns1 = "8.8.8.8";
    ASSERT_TRUE(settingsText(dhcp, &text, &why));
    EXPECT_NE(text.find("\ndns1=\ndns2=\n"), std::string::npos) << text;

    // A static address without a mask: /24; a proxy without a port; an URL-like proxy.
    nanoseam::wificonfig::IpConfig s = staticConfig();
    s.subnet = "";
    s.proxyHost = "HTTP://Proxy.Example.org/";
    s.proxyPort = "";
    ASSERT_TRUE(settingsText(s, &text, &why)) << why;
    EXPECT_NE(text.find("\nprefix=24\n"), std::string::npos);
    EXPECT_NE(text.find("\nproxy=Proxy.Example.org\n"), std::string::npos) << text;
    s.proxyHost = "[fd00::1]";
    s.proxyPort = "8080";
    ASSERT_TRUE(settingsText(s, &text, &why)) << why;
    EXPECT_NE(text.find("\nproxy=[fd00::1]:8080\n"), std::string::npos) << text;
    // The modes off: their values are not written.
    s.useProxy = false;
    s.manualMtu = false;
    ASSERT_TRUE(settingsText(s, &text, &why));
    EXPECT_NE(text.find("\nproxy=\nmtu=\n"), std::string::npos) << text;
}

// Only a static address that is not IPv4 is refused (the wizard refuses it too).
TEST(NetworkSettings, OnlyABadStaticAddressIsRefused) {
    using nanolinux::net::settingsText;
    std::string text = "unchanged", why;
    auto refused = [&](const nanoseam::wificonfig::IpConfig& ip) {
        why.clear();
        const bool r = !settingsText(ip, &text, &why);
        return r && !why.empty() && text == "unchanged";
    };
    nanoseam::wificonfig::IpConfig ip = staticConfig();
    ip.address = "";
    EXPECT_TRUE(refused(ip));
    ip.address = "192.168.1.256";
    EXPECT_TRUE(refused(ip));
    ip.address = "192.168.1";
    EXPECT_TRUE(refused(ip));
    ip.address = "192.168.1.5x";
    EXPECT_TRUE(refused(ip));
    ip.address = "-1.2.3.4";
    EXPECT_TRUE(refused(ip));
}

// What the wizard's checks let through is read as they read it (sscanf "%d": blanks before a
// number, a sign, leading zeros).
TEST(NetworkSettings, NumbersAsTheWizardReadsThem) {
    using nanolinux::net::settingsText;
    std::string text, why;
    nanoseam::wificonfig::IpConfig ip = staticConfig();
    ip.address = " 192.+168.1. 050";
    ip.dns2 = "-0.0.0.0";
    ip.proxyPort = " 3128";
    ip.mtu = "+1400";
    ASSERT_TRUE(settingsText(ip, &text, &why)) << why;
    EXPECT_NE(text.find("\naddress=192.168.1.50\n"), std::string::npos) << text;
    EXPECT_NE(text.find("\ndns2=0.0.0.0\n"), std::string::npos) << text;
    EXPECT_NE(text.find("\nproxy=proxy.lan:3128\nmtu=1400\n"), std::string::npos) << text;
}

// A value Linux cannot use is left out of the file and the join goes on (PARITY.md PA-192).
TEST(NetworkSettings, WhatLinuxCannotUseIsLeftOut) {
    using nanolinux::net::settingsText;
    std::string text, why;
    auto has = [&](const nanoseam::wificonfig::IpConfig& ip, const std::string& part) {
        text.clear();
        why.clear();
        return settingsText(ip, &text, &why) && why.empty() && text.find(part) != std::string::npos;
    };
    nanoseam::wificonfig::IpConfig ip = staticConfig();
    ip.subnet = "255.255.255.1";   // the wizard checks its form only
    EXPECT_TRUE(has(ip, "\nprefix=24\n")) << text;
    ip = staticConfig();
    ip.gateway = "router";
    EXPECT_TRUE(has(ip, "\ngateway=\n")) << text;
    ip = staticConfig();
    ip.dns2 = "1.1.1.1\nip=dhcp";   // no line of its own in the file
    EXPECT_TRUE(has(ip, "\ndns2=\n")) << text;
    EXPECT_EQ(text.find("\nip=dhcp"), std::string::npos) << text;
    ip = staticConfig();
    ip.proxyPort = "65536";
    EXPECT_TRUE(has(ip, "\nproxy=proxy.lan\n")) << text;
    ip = staticConfig();
    ip.proxyHost = "proxy lan";
    EXPECT_TRUE(has(ip, "\nproxy=\n")) << text;
    ip = staticConfig();
    ip.proxyHost = "a;reboot";
    EXPECT_TRUE(has(ip, "\nproxy=\n")) << text;
    ip = staticConfig();
    ip.proxyHost = "user@proxy";
    EXPECT_TRUE(has(ip, "\nproxy=\n")) << text;
    // "host:port" in the host field: split when the port field is empty, else no proxy.
    ip = staticConfig();
    ip.proxyHost = "proxy.lan:3128";
    ip.proxyPort = "";
    EXPECT_TRUE(has(ip, "\nproxy=proxy.lan:3128\n")) << text;
    ip.proxyHost = "http://[fd00::1]:8080/";
    EXPECT_TRUE(has(ip, "\nproxy=[fd00::1]:8080\n")) << text;
    ip.proxyHost = "proxy.lan:99999";
    EXPECT_TRUE(has(ip, "\nproxy=\n")) << text;
    ip.proxyHost = "proxy.lan:3128";
    ip.proxyPort = "8080";
    EXPECT_TRUE(has(ip, "\nproxy=\n")) << text;
    ip = staticConfig();
    ip.mtu = "575";
    EXPECT_TRUE(has(ip, "\nmtu=\n")) << text;
    ip.mtu = "9001";
    EXPECT_TRUE(has(ip, "\nmtu=\n")) << text;
    // With an automatic address too.
    nanoseam::wificonfig::IpConfig dhcp;
    dhcp.manualDns = true;
    dhcp.dns1 = "dns.example";
    dhcp.dns2 = "8.8.4.4";
    EXPECT_TRUE(has(dhcp, "\nip=dhcp\naddress=\nprefix=\ngateway=\ndns1=\ndns2=8.8.4.4\n")) << text;
}

TEST_F(NetworkTest, JoinWithSettingsSavesSetsIdStrAndApplies) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=0\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    EXPECT_TRUE(nanolinux::net::joinWithConfig(*make(), "Home", 2, "password1", staticConfig()));
    const std::string file = root_ + "/storage/.config/thimsy/net/486f6d65.conf";
    const std::string text = slurp(file);
    EXPECT_NE(text.find("\nip=static\naddress=192.168.1.50\n"), std::string::npos) << text;
    EXPECT_FALSE(exists(file + ".tmp"));
    std::vector<std::string> sets;
    for (const std::string& c : wpa.commands())
        if (c.compare(0, 12, "SET_NETWORK ") == 0) sets.push_back(c.substr(14));
    EXPECT_EQ(sets, (std::vector<std::string>{"ssid 486f6d65", "key_mgmt WPA-PSK", "psk \"password1\"",
                                               "id_str \"486f6d65\""}));
    EXPECT_EQ(wpa.count("SAVE_CONFIG"), 1);
    // Connected (already, or now): the session runs the action script's APPLY at once (W40-D14b).
    EXPECT_EQ(ran("ask wifi:apply:wlan0:486f6d65"), 1);
    EXPECT_GT(timeouts["ask wifi:apply:wlan0:486f6d65"], 30000);
}

TEST_F(NetworkTest, JoinWithSettingsNotConnectedLeavesItToWpaCli) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "2\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    nanoseam::wificonfig::IpConfig ip;
    ip.manualMtu = true;
    ip.mtu = "1450";
    EXPECT_TRUE(nanolinux::net::joinWithConfig(*make(), "Cafe", 0, "", ip));
    EXPECT_TRUE(exists(root_ + "/storage/.config/thimsy/net/43616665.conf"));
    EXPECT_EQ(wpa.count("SET_NETWORK 2 id_str \"43616665\""), 1);
    for (const std::string& r : runs) EXPECT_EQ(r.find("wifi:apply"), std::string::npos) << r;
}

TEST_F(NetworkTest, RefusedSettingsChangeNothing) {
    FakeWpaD wpa(sock(), [&](const std::string&) -> std::string { return ""; });
    ASSERT_TRUE(wpa.ok());
    nanoseam::wificonfig::IpConfig ip = staticConfig();
    ip.address = "999.1.1.1";
    EXPECT_FALSE(nanolinux::net::joinWithConfig(*make(), "Home", 2, "password1", ip));
    EXPECT_TRUE(wpa.commands().empty());
    EXPECT_FALSE(exists(root_ + "/storage/.config/thimsy/net/486f6d65.conf"));
    EXPECT_FALSE(nanolinux::net::joinWithConfig(*make(), "", 2, "password1", staticConfig()));
}

// A proxy host Linux cannot use gives the network no proxy; the network is still saved and joined.
TEST_F(NetworkTest, JoinWithSettingsGoesOnWithoutAnUnusableProxy) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=0\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    nanoseam::wificonfig::IpConfig ip = staticConfig();
    ip.proxyHost = "a;reboot";
    EXPECT_TRUE(nanolinux::net::joinWithConfig(*make(), "Home", 2, "password1", ip));
    const std::string text = slurp(root_ + "/storage/.config/thimsy/net/486f6d65.conf");
    EXPECT_NE(text.find("\naddress=192.168.1.50\n"), std::string::npos) << text;
    EXPECT_NE(text.find("\nproxy=\n"), std::string::npos) << text;
    EXPECT_EQ(wpa.count("SET_NETWORK 0 id_str \"486f6d65\""), 1);
    EXPECT_EQ(wpa.count("SAVE_CONFIG"), 1);
    EXPECT_EQ(ran("ask wifi:apply:wlan0:486f6d65"), 1);
}

TEST_F(NetworkTest, JoinWithSettingsNeedsWpaSupplicant) {
    EXPECT_FALSE(nanolinux::net::joinWithConfig(*make(), "Home", 2, "password1", staticConfig()));
    EXPECT_FALSE(exists(root_ + "/storage/.config/thimsy/net/486f6d65.conf"));
}

// A plain join of a network added anew drops settings an earlier, forgotten network of that name
// left (a new network is automatic, as on Android); a plain join of a saved network keeps them.
TEST_F(NetworkTest, PlainJoinAndTheSavedSettings) {
    const std::string cafe = root_ + "/storage/.config/thimsy/net/43616665.conf";
    const std::string home = root_ + "/storage/.config/thimsy/net/486f6d65.conf";
    put(cafe, "ip=static\naddress=10.0.0.5\n");
    put(home, "ip=static\naddress=10.0.0.6\n");
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "ADD_NETWORK") return "1\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=0\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    n->joinWifi("Cafe", 0, "", false);
    EXPECT_FALSE(exists(cafe));
    n->joinWifi("Home", 2, "password2", true);
    EXPECT_TRUE(exists(home));
    for (const std::string& c : wpa.commands()) EXPECT_EQ(c.find("id_str"), std::string::npos) << c;
}

// --- NET-WIFI: the Internet Connection Test's probe ------------------------------------------------

namespace {

// An HTTP server on 127.0.0.1: each connection's request head is recorded and answered with `reply`
// ("" holds the connection without answering, until the server stops or 2 s pass).
class FakeHttpD {
 public:
    explicit FakeHttpD(std::string reply) : reply_(std::move(reply)) {
        fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        socklen_t len = sizeof(a);
        ok_ = fd_ >= 0 && bind(fd_, (struct sockaddr*)&a, sizeof(a)) == 0 && listen(fd_, 8) == 0 &&
              getsockname(fd_, (struct sockaddr*)&a, &len) == 0;
        if (ok_) {
            port_ = ntohs(a.sin_port);
            thread_ = std::thread([this] { loop(); });
        }
    }
    ~FakeHttpD() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (fd_ >= 0) close(fd_);
    }
    bool ok() const { return ok_; }
    int port() const { return port_; }
    void setReply(const std::string& r) {
        std::lock_guard<std::mutex> l(mu_);
        reply_ = r;
    }
    std::vector<std::string> requests() {
        std::lock_guard<std::mutex> l(mu_);
        return requests_;
    }

 private:
    // A reply was set again: a held connection is let go.
    bool answering() {
        std::lock_guard<std::mutex> l(mu_);
        return !reply_.empty();
    }

    void loop() {
        while (!stop_) {
            struct pollfd p = {fd_, POLLIN, 0};
            if (poll(&p, 1, 20) <= 0) continue;
            const int c = accept(fd_, nullptr, nullptr);
            if (c < 0) continue;
            std::string req;
            char buf[1024];
            for (int i = 0; i < 50 && req.find("\r\n\r\n") == std::string::npos && !stop_; i++) {
                struct pollfd q = {c, POLLIN, 0};
                if (poll(&q, 1, 20) <= 0) continue;
                const ssize_t n = recv(c, buf, sizeof(buf), 0);
                if (n <= 0) break;
                req.append(buf, (size_t)n);
            }
            std::string reply;
            {
                std::lock_guard<std::mutex> l(mu_);
                requests_.push_back(req);
                reply = reply_;
            }
            if (!reply.empty()) {
                (void)send(c, reply.data(), reply.size(), MSG_NOSIGNAL);
            } else {
                for (int i = 0; i < 100 && !stop_ && !answering(); i++) usleep(20000);
            }
            close(c);
        }
    }

    int fd_ = -1;
    int port_ = 0;
    bool ok_ = false;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex mu_;
    std::string reply_;
    std::vector<std::string> requests_;
};

const char k204[] = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n";
const char k302[] = "HTTP/1.1 302 Found\r\nLocation: http://portal.example/\r\nContent-Length: 0\r\n\r\n";

class ProbeTest : public NetworkTest {
 protected:
    void SetUp() override {
        NetworkTest::SetUp();
        o.resolve = [this](const std::string& host) {
            asked.push_back(host);
            return addrs;
        };
        o.probeTimeoutMs = 2000;
    }
    void serve(FakeHttpD& h) { o.probePort = h.port(); }
    // wifiLink() until validated is `want`, for up to 5 s (the probe runs on its own thread).
    static bool becomes(Network& n, bool want) {
        for (int i = 0; i < 250; i++) {
            if (n.wifiLink().validated == want) return true;
            usleep(20000);
        }
        return false;
    }
    static bool requestsReach(FakeHttpD& h, size_t count) {
        for (int i = 0; i < 250 && h.requests().size() < count; i++) usleep(20000);
        return h.requests().size() >= count;
    }
    std::vector<std::string> asked;
    std::vector<std::string> addrs{"127.0.0.1"};
};

}  // namespace

TEST(NetworkProbe, AnswersThatPass) {
    using nanolinux::net::probeAnswerOk;
    EXPECT_TRUE(probeAnswerOk("HTTP/1.1 204 No Content\r\n\r\n"));
    EXPECT_TRUE(probeAnswerOk("HTTP/1.0 204 No Content\r\nDate: x\r\n\r\n"));
    EXPECT_TRUE(probeAnswerOk("HTTP/1.1 200 OK\r\ncontent-length:  0\r\n\r\n"));
    EXPECT_FALSE(probeAnswerOk("HTTP/1.1 200 OK\r\nContent-Length: 512\r\n\r\n"));   // a sign-in page
    EXPECT_FALSE(probeAnswerOk("HTTP/1.1 200 OK\r\n\r\n"));                            // no length
    EXPECT_FALSE(probeAnswerOk("HTTP/1.1 302 Found\r\nLocation: http://portal/\r\n\r\n"));
    EXPECT_FALSE(probeAnswerOk("ICY 200 OK\r\n\r\n"));
    EXPECT_FALSE(probeAnswerOk(""));
}

TEST_F(ProbeTest, AndroidsRequestStraightToTheServer) {
    FakeHttpD h(k204);
    ASSERT_TRUE(h.ok());
    serve(h);
    props["persist.thimsy.net.proxy"] = "127.0.0.1:1";   // never used by the probe
    EXPECT_TRUE(nanolinux::net::probeInternet(o));
    EXPECT_EQ(asked, (std::vector<std::string>{"connectivitycheck.gstatic.com"}));
    ASSERT_EQ(h.requests().size(), 1u);
    const std::string r = h.requests()[0];
    const std::string first = "GET /generate_204 HTTP/1.1\r\n";
    EXPECT_EQ(r.compare(0, first.size(), first), 0) << r;
    EXPECT_NE(r.find("\r\nHost: connectivitycheck.gstatic.com:" + std::to_string(h.port()) + "\r\n"),
              std::string::npos) << r;
    EXPECT_NE(r.find("\r\nUser-Agent: Mozilla/5.0 "), std::string::npos) << r;
    EXPECT_NE(r.find("\r\nConnection: close\r\n"), std::string::npos) << r;
}

TEST_F(ProbeTest, WhatFails) {
    FakeHttpD h(k302);
    ASSERT_TRUE(h.ok());
    serve(h);
    EXPECT_FALSE(nanolinux::net::probeInternet(o));   // a captive portal's redirect
    h.setReply("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
    EXPECT_TRUE(nanolinux::net::probeInternet(o));    // AOSP counts an empty 200 as no portal
    addrs.clear();
    EXPECT_FALSE(nanolinux::net::probeInternet(o));   // not resolved: nothing is sent
    EXPECT_EQ(h.requests().size(), 2u);
    // A silent server: the probe gives up at probeTimeoutMs.
    addrs = {"127.0.0.1"};
    h.setReply("");
    o.probeTimeoutMs = 300;
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_FALSE(nanolinux::net::probeInternet(o));
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(),
              1500);
    // Nothing listens on the first address: the next one is tried.
    h.setReply(k204);
    o.probeTimeoutMs = 2000;
    addrs = {"::1", "127.0.0.1"};
    EXPECT_TRUE(nanolinux::net::probeInternet(o));
}

TEST_F(ProbeTest, WifiLinkNeverWaitsAndCachesTheResult) {
    FakeHttpD h(k204);
    ASSERT_TRUE(h.ok());
    serve(h);
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nip_address=192.168.1.20\n";
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    ASSERT_TRUE(becomes(*n, true));
    EXPECT_EQ(h.requests().size(), 1u);
    // Within probeCacheMs the result is given again: no new probe.
    h.setReply(k302);
    EXPECT_TRUE(n->wifiLink().validated);
    EXPECT_TRUE(n->wifiLink().validated);
    EXPECT_EQ(h.requests().size(), 1u);
    // Older: a new probe starts; the old result stands until it ends.
    now += 6000;
    EXPECT_TRUE(n->wifiLink().validated);
    ASSERT_TRUE(becomes(*n, false));
    EXPECT_EQ(h.requests().size(), 2u);
}

TEST_F(ProbeTest, NoAddressNoProbe) {
    FakeHttpD h(k204);
    ASSERT_TRUE(h.ok());
    serve(h);
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=SCANNING\nip_address=192.168.1.20\n";   // not associated
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    for (int i = 0; i < 5; i++) EXPECT_FALSE(n->wifiLink().validated);
    usleep(200000);
    EXPECT_TRUE(h.requests().empty());
    EXPECT_TRUE(asked.empty());
}

// Destroying the Network while a probe waits on a silent server stops it at once.
TEST_F(ProbeTest, DestroyingTheNetworkStopsTheProbe) {
    FakeHttpD h("");
    ASSERT_TRUE(h.ok());
    serve(h);
    o.probeTimeoutMs = 10000;
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nip_address=192.168.1.20\n";
        return "FAIL\n";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->wifiLink().validated);
    ASSERT_TRUE(requestsReach(h, 1));
    const auto t0 = std::chrono::steady_clock::now();
    n.reset();
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(),
              1500);
}

// W40-D15b (CU-W40-D15-2): the forget after a failed join takes the wizard's settings for the SSID,
// as Android drops a network's IP settings with it; another saved network of the same name keeps them.
TEST_F(NetworkTest, ForgetFailedJoinRemovesItsSettings) {
    std::atomic<bool> twice{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS")
            return std::string(kListHeader) + "3\tCafe\tany\t[DISABLED]\n" + (twice ? "5\tCafe\tany\t\n" : "");
        return "OK\n";
    });
    ASSERT_TRUE(wpa.ok());
    const std::string file = root_ + o.netConfDir + "/" + nanolinux::net::hexOf("Cafe") + ".conf";
    put(file, "ip=static\naddress=192.168.1.10\n");
    auto n = make();
    EXPECT_TRUE(n->forgetFailedJoin(3, [] { return true; }));
    EXPECT_FALSE(exists(file));

    put(file, "ip=static\naddress=192.168.1.10\n");
    twice = true;
    EXPECT_TRUE(n->forgetFailedJoin(3, [] { return true; }));
    EXPECT_TRUE(exists(file));
}

// PR 160 N4: the wizard's join runs on the Network that reports its outcome, so the cause of a
// failure is wpa_supplicant's own word, not the timeout's.
TEST_F(NetworkTest, AJoinWithSettingsReportsItsCause) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_TRUE(nanolinux::net::joinWithConfig(*n, "Home", 2, "password1", staticConfig()));
    ASSERT_TRUE(wpa.attached());
    for (int i = 0; i < 3; i++) ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-NETWORK-NOT-FOUND"));
    nanowifi::Fail reason = nanowifi::Fail::None;
    for (int i = 0; i < 100 && reason != nanowifi::Fail::NotFound; i++) {
        usleep(10000);
        reason = n->wifiNetState("Home").reason;
    }
    EXPECT_EQ(reason, nanowifi::Fail::NotFound);
}

// PR 160 N5: a saved WEP network that is open now is made anew, without the old key: wpa_supplicant
// would go on using it.
TEST_F(NetworkTest, AWepNetworkJoinedAsOpenIsMadeAnew) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "GET_NETWORK 0 key_mgmt") return "NONE";
        if (c == "GET_NETWORK 0 wep_key0") return "*";
        if (c == "ADD_NETWORK") return "4\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=4\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->joinWifi("Home", 0, "", true));   // false: the command did not fail
    EXPECT_EQ(wpa.count("SET_NETWORK 4 key_mgmt NONE"), 1);
    EXPECT_EQ(wpa.count("SET_NETWORK 0"), 0);
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 0"), 1);
    EXPECT_EQ(wpa.count("SELECT_NETWORK 4"), 1);
    // A new WEP key goes into the saved network.
    EXPECT_FALSE(n->joinWifi("Home", 1, "0123456789", true));
    EXPECT_EQ(wpa.count("SET_NETWORK 0 wep_key0 0123456789"), 1);
}

// An Enhanced Open network whose router now has a password: ieee80211w=2 must not stay on it.
TEST_F(NetworkTest, AnEnhancedOpenNetworkJoinedWithAPasswordIsMadeAnew) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "GET_NETWORK 0 key_mgmt") return "OWE";
        if (c == "ADD_NETWORK") return "4\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=4\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->joinWifi("Home", 2, "password", true));   // false: the command did not fail
    EXPECT_EQ(wpa.count("SET_NETWORK 4 key_mgmt WPA-PSK"), 1);
    EXPECT_EQ(wpa.count("SET_NETWORK 0"), 0);
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 0"), 1);
    // Joined as Enhanced Open again, it is the saved network.
    EXPECT_FALSE(n->joinWifi("Home", 4, "", true));
    EXPECT_EQ(wpa.count("SET_NETWORK 0 key_mgmt OWE"), 1);
    EXPECT_EQ(wpa.count("REMOVE_NETWORK 0"), 1);
}

// PR 160: the first join on a device without a record. A refused key then forgets the network: the
// record's first reading takes only the networks saved before the join as connected.
TEST_F(NetworkTest, TheFirstJoinWithoutARecordNeverConnected) {
    std::atomic<bool> haveCafe{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS")
            return std::string(kListHeader) + "0\tHome\tany\t\n" + (haveCafe ? "1\tCafe\tany\t[TEMP-DISABLED]\n" : "");
        if (c == "ADD_NETWORK") {
            haveCafe = true;
            return "1\n";
        }
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->joinWifi("Cafe", 2, "wrongpass", false));   // false: the command did not fail
    EXPECT_TRUE(n->wifiNetState("Cafe").found);
    EXPECT_FALSE(n->wifiNetState("Cafe").everConnected);
    EXPECT_TRUE(n->wifiNetState("Home").everConnected);
}

// PR 160: a list that could not be read is not "no saved networks": the record is made at the next one.
TEST_F(NetworkTest, AnUnreadListMakesNoRecord) {
    std::atomic<int> lists{0};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        // wifiNetState's own list is the first, the record's the second.
        if (c == "LIST_NETWORKS" && ++lists == 2) return "FAIL\n";
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->wifiNetState("Home").everConnected);
    EXPECT_FALSE(exists(root_ + o.netConfDir + "/connected"));
    EXPECT_TRUE(n->wifiNetState("Home").everConnected);
}

// PR 160: a join wpa_supplicant refuses leaves the network the settings it had, or none.
TEST_F(NetworkTest, ARefusedJoinPutsTheSettingsBack) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "ADD_NETWORK") return "1\n";
        if (c.compare(0, 12, "SET_NETWORK ") == 0 && c.find(" psk ") != std::string::npos) return "FAIL\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    const std::string home = root_ + o.netConfDir + "/" + nanolinux::net::hexOf("Home") + ".conf";
    const std::string cafe = root_ + o.netConfDir + "/" + nanolinux::net::hexOf("Cafe") + ".conf";
    put(home, "ip=dhcp\nmtu=1400\n");
    auto n = make();
    EXPECT_FALSE(nanolinux::net::joinWithConfig(*n, "Home", 2, "password1", staticConfig()));
    EXPECT_EQ(slurp(home), "ip=dhcp\nmtu=1400\n");
    EXPECT_FALSE(nanolinux::net::joinWithConfig(*n, "Cafe", 2, "password1", staticConfig()));
    EXPECT_FALSE(exists(cafe));
}

// PR 160: a daemon that answers slowly does not stretch the waits: the time its answers take counts.
TEST_F(NetworkTest, TheWaitsCountTheAnswersTime) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tHome\tany\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    // Each look takes 3 s of the clock, as a request without a reply does.
    o.sleep = [this](int ms) {
        slept += ms;
        now += 3000;
    };
    auto n = make();
    EXPECT_FALSE(n->connectSavedWifi(0));   // 25 s: nine looks
    EXPECT_EQ(slept, 4500);
    slept = 0;
    EXPECT_FALSE(n->joinWifi("Home", 2, "password1", true));   // 12 s, no retry: four looks
    EXPECT_EQ(slept, 2000);
}

// PR 160: a saved network that did not connect is not reported as connected because another one is.
TEST_F(NetworkTest, AnotherNetworksConnectionIsNotThisOnes) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "1\tHome\tany\t\n2\tCafe\tany\t\n";
        if (c == "STATUS") return "wpa_state=COMPLETED\nssid=Home\nid=1\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    EXPECT_FALSE(make()->connectSavedWifi(2));
    EXPECT_EQ(slept, 25000);
    EXPECT_EQ(wpa.count("ENABLE_NETWORK all"), 1);
}

// PR 160: a daemon that is there but does not say its state is not Wi-Fi off: the HUD keeps what it had.
TEST_F(NetworkTest, NoStateIsNotOff) {
    FakeWpaD wpa(sock(), [&](const std::string&) -> std::string { return "FAIL\n"; });
    ASSERT_TRUE(wpa.ok());
    btDefault = out("", 127);
    Network::WifiLevel w = Network::kWifiLevel_Unknown;
    Network::BtLevel b = Network::kBtLevel_Unknown;
    int bars = 0, btCount = 0;
    std::string ssid;
    make()->pollState(w, bars, ssid, b, btCount);
    EXPECT_EQ(w, Network::kWifiLevel_Unknown);
}

// PR 160: a quote in a network's name (written \" in the event) does not hide the failure's cause.
TEST_F(NetworkTest, TheCauseForANameWithAQuote) {
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "LIST_NETWORKS") return std::string(kListHeader) + "0\tJo\\\"s\tany\t\n";
        if (c == "STATUS") return "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    EXPECT_FALSE(n->joinWifi("Jo\"s", 2, "password1", true));   // false: the command did not fail
    ASSERT_TRUE(wpa.push("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Jo\\\"s\" auth_failures=1 duration=10 reason=NO_IP"));
    nanowifi::Fail reason = nanowifi::Fail::None;
    for (int i = 0; i < 100 && reason != nanowifi::Fail::Dhcp; i++) {
        usleep(10000);
        reason = n->wifiNetState("Jo\"s").reason;
    }
    EXPECT_EQ(reason, nanowifi::Fail::Dhcp);
}

// PR 160: a block of flats. SCAN_RESULTS ends at 4096 bytes, about 60 access points; the rest is read too.
TEST_F(NetworkTest, MoreAccessPointsThanOneReplyHolds) {
    const int kAps = 120;
    const std::string flags = "[WPA2-PSK-CCMP][WPS][ESS]";
    auto bssid = [](int i) {
        char b[32];
        snprintf(b, sizeof(b), "aa:bb:cc:00:00:%02x", (unsigned)i & 0xffu);
        return std::string(b);
    };
    std::string scan = kScanHeader;
    size_t inScan = 0;
    for (int i = 0; i < kAps; i++) {
        const std::string line = bssid(i) + "\t2412\t-60\t" + flags + "\tFlat " + std::to_string(i) + "\n";
        if (scan.size() + line.size() > 4096) break;
        scan += line;
        inScan++;
    }
    ASSERT_LT(inScan, (size_t)kAps);
    std::atomic<bool> bssKnown{true};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (c == "SCAN_RESULTS") return scan;
        if (c == "LIST_NETWORKS") return kListHeader;
        if (c == "ADD_NETWORK") return "9\n";
        if (c.compare(0, 14, "SET_NETWORK 9 ") == 0) return "OK\n";
        if (c.compare(0, 10, "BSS RANGE=") != 0) return "FAIL\n";
        if (!bssKnown) return "UNKNOWN COMMAND\n";
        const int from = atoi(c.c_str() + 10);
        std::string reply;
        for (int i = 0; i < kAps; i++) {
            const int id = 5 + 3 * i;   // ids have gaps: access points come and go
            if (id < from) continue;
            const std::string entry = "id=" + std::to_string(id) + "\nbssid=" + bssid(i) + "\nlevel=-60\nflags=" + flags +
                                      "\nssid=Flat " + std::to_string(i) + (i == kAps - 1 ? "\n####\n" : "\n====\n");
            if (reply.size() + entry.size() > 4096) break;
            reply += entry;
        }
        return reply;
    });
    ASSERT_TRUE(wpa.ok());
    auto n = make();
    const Network::WifiLists l = n->wifiLists();
    ASSERT_EQ(l.scanned.size(), (size_t)kAps);   // each once, in order
    for (int i = 0; i < kAps; i++) EXPECT_EQ(l.scanned[i].ssid, "Flat " + std::to_string(i));
    EXPECT_EQ(l.scanned.back().bssid, bssid(kAps - 1));
    EXPECT_EQ(l.scanned.back().rssi, -60);
    EXPECT_EQ(l.scanned.back().security, 2);
    EXPECT_GT(wpa.count("BSS RANGE="), 1);
    // A daemon without the command: what SCAN_RESULTS gave.
    bssKnown = false;
    EXPECT_EQ(n->wifiLists().scanned.size(), inScan);
    // One of the rest is no hidden network: its name is not sent out with every scan.
    bssKnown = true;
    n->joinWifi("Flat " + std::to_string(kAps - 1), 2, "password1", false);
    EXPECT_EQ(wpa.count("SET_NETWORK 9 psk"), 1);
    EXPECT_EQ(wpa.count("SET_NETWORK 9 scan_ssid"), 0);
}

// PR 160: Forget while a saved network is being connected must not leave the others saved as SELECT_NETWORK
// left them, disabled: none would connect after a restart. Forgetting the network itself saves them enabled at
// once (Wi-Fi may be turned off before the connect ends) and ends the wait; forgetting another one leaves the
// connect alone, whose end puts the saved list right.
TEST_F(NetworkTest, ForgetDuringAConnectLeavesTheOthersEnabled) {
    for (int forget : {2, 3}) {
        std::atomic<bool> disabled{false}, savedDisabled{false}, removed{false};
        FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
            if (c == "LIST_NETWORKS") {
                std::string l = kListHeader;
                l += std::string("1\tHome\tany\t") + (disabled ? "[DISABLED]" : "") + "\n";
                if (forget != 2 || !removed) l += "2\tCafe\tany\t\n";
                if (forget != 3 || !removed) l += std::string("3\tWork\tany\t") + (disabled ? "[DISABLED]" : "") + "\n";
                return l;
            }
            if (c == "STATUS") return "wpa_state=SCANNING\n";
            if (c == "GET_NETWORK 2 key_mgmt") return forget == 2 && removed ? "FAIL\n" : "WPA-PSK";
            if (c == "REMOVE_NETWORK " + std::to_string(forget)) removed = true;
            if (c == "SELECT_NETWORK 2") disabled = true;
            if (c == "ENABLE_NETWORK all") disabled = false;
            if (c == "SAVE_CONFIG") savedDisabled = disabled.load();
            return "";
        });
        ASSERT_TRUE(wpa.ok());
        nanolinux::actions::Options a;
        a.root = root_;
        a.background = false;
        auto actions = nanolinux::actions::create(a);
        bool forgot = false, savedInBetween = false;
        slept = 0;
        o.sleep = [&](int ms) {
            slept += ms;
            if (forgot) return;
            forgot = true;
            actions->forgetWifiNetwork(forget);
            savedInBetween = savedDisabled;
        };
        EXPECT_FALSE(make()->connectSavedWifi(2)) << forget;
        EXPECT_TRUE(removed) << forget;
        EXPECT_EQ(savedInBetween, forget == 3);
        EXPECT_FALSE(savedDisabled) << forget;
        EXPECT_EQ(slept, forget == 2 ? 500 : 25000);
    }
}

// PR 160: a SELECT_NETWORK not answered in time is still carried out and disables the others, so the connect
// goes on and enables them at its end. A daemon that answers nothing at all is not waited for.
TEST_F(NetworkTest, ASelectWithoutAnAnswerStillEnablesTheOthers) {
    std::atomic<bool> selected{false}, silent{false};
    FakeWpaD wpa(sock(), [&](const std::string& c) -> std::string {
        if (silent) return kNoReply;
        if (c == "SELECT_NETWORK 2") {
            selected = true;
            return kNoReply;
        }
        if (c == "STATUS") return selected ? "wpa_state=COMPLETED\nssid=Cafe\nid=2\n" : "wpa_state=SCANNING\n";
        return "";
    });
    ASSERT_TRUE(wpa.ok());
    EXPECT_TRUE(make()->connectSavedWifi(2));
    EXPECT_EQ(wpa.count("ENABLE_NETWORK all"), 1);
    EXPECT_EQ(wpa.count("SAVE_CONFIG"), 1);
    silent = true;
    slept = 0;
    o.wpaReplyMs = 50;
    EXPECT_FALSE(make()->connectSavedWifi(2));
    EXPECT_EQ(slept, 0);
}

// PR 160: `show` answers, but the list or a device's info is late: which devices are connected is not known. The
// poll said "on, none connected" then, and the icon of a connected pad changed for one look.
TEST_F(NetworkTest, APollWithoutTheDevicesAnswerIsUnknown) {
    const std::string pad = "11:22:33:44:55:66", phones = "11:22:33:44:55:77";
    const RunResult late{128 + 9, true, ""};
    const RunResult connected = out("\tPaired: yes\n\tConnected: yes\n");
    const RunResult list = out("Device " + pad + " Pad\nDevice " + phones + " Phones\n");
    auto ask = [this](int* count) {
        Network::WifiLevel w = Network::kWifiLevel_Unknown;
        Network::BtLevel b = Network::kBtLevel_Unknown;
        int bars = 0;
        std::string ssid;
        *count = 0;
        make()->pollState(w, bars, ssid, b, *count);
        return b;
    };
    bt["show"] = out("Controller 00:1A:7D:DA:71:13 (public)\n\tPowered: yes\n");
    bt["devices Paired"] = list;
    bt["info " + pad] = connected;
    bt["info " + phones] = connected;
    int count = 0;
    EXPECT_EQ(ask(&count), Network::kBtLevel_Connected);
    EXPECT_EQ(count, 2);

    bt["info " + pad] = late;   // nor "one connected"
    EXPECT_EQ(ask(&count), Network::kBtLevel_Unknown);
    EXPECT_EQ(count, 0);
    bt["info " + pad] = connected;

    bt["devices Paired"] = late;
    EXPECT_EQ(ask(&count), Network::kBtLevel_Unknown);
    bt["devices Paired"] = out("Too many arguments: 1 > 0\n", 1);   // BlueZ before 5.65
    bt["paired-devices"] = late;
    EXPECT_EQ(ask(&count), Network::kBtLevel_Unknown);

    // Answers all: no device paired, and one BlueZ no longer knows.
    bt["devices Paired"] = out("");
    EXPECT_EQ(ask(&count), Network::kBtLevel_On);
    bt["devices Paired"] = list;
    bt["info " + pad] = out("Device " + pad + " not available\n", 1);
    EXPECT_EQ(ask(&count), Network::kBtLevel_Connected);
    EXPECT_EQ(count, 1);
}
