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

// The Linux Wi-Fi and Bluetooth (Network.h).

#define LOG_TAG "ThimsyNetwork"

#include "Network.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "SystemActions.h"  // validMac
#include "WpaCtrl.h"
#include "WpaJoinEvents.h"

namespace nanolinux {
namespace net {

namespace {

using actions::RunResult;

constexpr int kConnectWaitMs = 25000;   // a saved network's SELECT_NETWORK to COMPLETED
constexpr int kJoinWaitMs = 12000;      // a join's first wait (the firmware's ~12 s), then its retry's
constexpr int kJoinRetryWaitMs = 10000;
constexpr int kPollStepMs = 500;
// wpa_supplicant's replies end at 4096 bytes: a scan's list this long may lack the access points after it.
constexpr size_t kScanReplyNearFull = 4096 - 512;
constexpr const char* kBssMask = "0x21883";   // wpa_ctrl.h's WPA_BSS_MASK_: ID, BSSID, LEVEL, FLAGS, SSID, DELIM
constexpr int kBssPartsMax = 64;        // wpa_supplicant keeps 200 access points, at least 10 in a reply
constexpr int kWatchMs = 90000;         // how long a join's events are read (the watch's 70 s page limit, and more)
constexpr int kBssNameMs = 500;         // an access point's name for the watch: a new join waits for the watch to end
constexpr int kBtQuickMs = 3000;        // show, devices, info
constexpr int kBtRemoveMs = 4000;       // on the menu's input thread
constexpr int kBtConnectMs = 20000;
constexpr int kBtConnectWaitMs = 36000;       // btWizConnect's whole wait, as gammaos-net's: 30 s to switch a pad on, and the link to hold after it
constexpr int kBtHoldLooks = 3;         // looks in a row that must show the link: a pad out of range drops at once
constexpr int kBtHoldLooksUp = 12;      // the same when it was up before: a dying link takes seconds to be missed
constexpr int kBtDisconnectWaitMs = 8000;     // btWizDisconnect's, until the link has ended
constexpr int kBtPairMs = 60000;
constexpr int kBtBackoffMs = 30000;
constexpr int kBtSilentRuns = 2;        // runs in a row without a word: bluetoothd is not there
constexpr int kBtScanMax = 32;          // devices looked up after an inquiry
constexpr int kBtRescanS = 5;           // a pairing's scan for a device BlueZ no longer knows
constexpr int kBtAskPairMs = 320000;    // a pairing whose questions the user answers (gammaos-net's)
constexpr int kBtAgentAckMs = 3000;     // the pairing agent takes a pair command within this
constexpr int kBtDiscoverableMaxS = 3600;
constexpr int kActionMs = 35000;        // wifi:apply: the session ends wpa-action after 30 s
constexpr int kProbeSliceMs = 200;      // the probe's waits, so that a stop is seen soon
constexpr size_t kProbeHeadMax = 8192;  // the probe answer's head
// The User-Agent of Android's validation probes (AOSP NetworkMonitor's default captive portal
// User-Agent), so the endpoint sees the same request from both builds (OA-72).
constexpr const char* kProbeUserAgent =
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/60.0.3112.32 Safari/537.36";

// The pairing agent's keys (thimsy-btagent, linux/docs/bluetooth.md "The agent's keys").
constexpr const char* kAgentReady = "sys.thimsy.btagent.ready";
constexpr const char* kPairCmd = "sys.thimsy.bt.pair_cmd";
constexpr const char* kPairResult = "sys.thimsy.bt.pair_result";
constexpr const char* kInboundReply = "sys.thimsy.bt.inbound_reply";
constexpr const char* kPairReply = "sys.gammaos.bt.pair_reply";   // the wizard's; "cancel" is Back

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(p, e - p);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(std::move(l));
        p = e + 1;
    }
    return out;
}

std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> f;
    size_t p = 0;
    for (;;) {
        size_t t = line.find('\t', p);
        f.push_back(line.substr(p, t == std::string::npos ? std::string::npos : t - p));
        if (t == std::string::npos) return f;
        p = t + 1;
    }
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && isspace((unsigned char)s[b])) b++;
    while (e > b && isspace((unsigned char)s[e - 1])) e--;
    return s.substr(b, e - b);
}

bool readFile(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    out->clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && out->size() < (1u << 20)) out->append(buf, n);
    fclose(f);
    return true;
}

std::string baseName(const std::string& path) {
    const size_t s = path.rfind('/');
    return s == std::string::npos ? path : path.substr(s + 1);
}

// A reply of key=value lines (STATUS, SIGNAL_POLL).
std::map<std::string, std::string> keyValues(const std::string& reply) {
    std::map<std::string, std::string> kv;
    for (const std::string& l : lines(reply)) {
        const size_t eq = l.find('=');
        if (eq != std::string::npos && eq > 0) kv[l.substr(0, eq)] = l.substr(eq + 1);
    }
    return kv;
}

std::string get(const std::map<std::string, std::string>& kv, const char* key) {
    auto it = kv.find(key);
    return it == kv.end() ? std::string() : it->second;
}

bool isFail(const std::string& reply) { return reply.compare(0, 4, "FAIL") == 0; }

// A string value for SET_NETWORK: quoted; wpa_supplicant takes everything up to the last quote.
std::string quoted(const std::string& s) { return "\"" + s + "\""; }

bool allHex(const std::string& s) {
    for (char c : s)
        if (!isxdigit((unsigned char)c)) return false;
    return !s.empty();
}

// bluetoothctl's output without its colours and prompts' carriage returns.
std::string plainText(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
            i += 2;
            while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) i++;
            continue;
        }
        if (s[i] == '\r' || s[i] == '\x01' || s[i] == '\x02') continue;
        out += s[i];
    }
    return out;
}

// "Device AA:BB:CC:DD:EE:FF Name" lines, wherever bluetoothctl puts them ("[NEW] Device ...").
std::vector<nanoplat::BtDevEntry> deviceLines(const std::string& out) {
    std::vector<nanoplat::BtDevEntry> devs;
    for (const std::string& l : lines(plainText(out))) {
        const size_t p = l.find("Device ");
        if (p == std::string::npos || l.size() < p + 7 + 17) continue;
        const std::string mac = l.substr(p + 7, 17);
        if (!actions::validMac(mac)) continue;
        bool seen = false;
        for (const auto& d : devs) seen = seen || d.address == mac;
        if (seen) continue;
        nanoplat::BtDevEntry d;
        d.address = mac;
        d.name = trim(l.size() > p + 25 ? l.substr(p + 25) : std::string());
        devs.push_back(std::move(d));
    }
    return devs;
}

// "\tKey: value" lines (show, info).
std::map<std::string, std::string> fields(const std::string& out) {
    std::map<std::string, std::string> f;
    for (const std::string& raw : lines(plainText(out))) {
        const std::string l = trim(raw);
        const size_t c = l.find(": ");
        if (c != std::string::npos && c > 0 && !f.count(l.substr(0, c))) f[l.substr(0, c)] = trim(l.substr(c + 2));
    }
    return f;
}

bool btFailed(const RunResult& r) {
    const std::string t = plainText(r.out);
    return r.status != 0 || r.timedOut || t.find("Failed") != std::string::npos ||
           t.find("not available") != std::string::npos || t.find("Invalid") != std::string::npos;
}

// bluetoothctl with no bluetoothd to talk to: run with a command it waits for the daemon without a word (its
// "Waiting to connect to bluetoothd..." is the interactive prompt alone), so it is ended with nothing said.
bool btSilent(const RunResult& r) { return r.timedOut && trim(plainText(r.out)).empty(); }

// Nothing was started and nothing will come of waiting: no bluetoothctl, no controller, a controller that is
// off, or a device BlueZ does not know. Any other failure of a connect is that one attempt's (the pad was off
// or asleep; a connect was already under way).
bool btRefused(const RunResult& r) {
    const std::string t = plainText(r.out);
    auto says = [&t](const char* s) { return t.find(s) != std::string::npos; };
    return r.status == 127 || says("No default controller") || says("Error.NotReady") ||
           (says("Device ") && says(" not available"));
}

void defaultSleep(int ms) { usleep((useconds_t)ms * 1000); }

std::string defaultProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

int defaultSetProp(const char* key, const char* value) { return property_set(key, value); }

long long monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// mkdir -p, mode 0755; true when the folder is there afterwards.
bool makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            const std::string part = path.substr(0, i);
            if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
        }
    }
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool writeAll(int fd, const std::string& text) {
    size_t off = 0;
    while (off < text.size()) {
        const ssize_t n = write(fd, text.data() + off, text.size() - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

// --- the Internet probe (CU-NET-WIFI-6) -------------------------------------------------------------

// Waits for `events` on fd until `deadline` (CLOCK_MONOTONIC ms) or *stop, in short slices; true
// when the descriptor is ready (or failed: the next call tells).
bool waitFd(int fd, short events, long long deadline, const std::atomic<bool>* stop) {
    for (;;) {
        if (stop && stop->load()) return false;
        const long long left = deadline - monotonicMs();
        if (left <= 0) return false;
        struct pollfd p = {fd, events, 0};
        const int r = poll(&p, 1, (int)(left < kProbeSliceMs ? left : kProbeSliceMs));
        if (r > 0) return true;
        if (r < 0 && errno != EINTR) return false;
    }
}

// The host's numeric addresses (getaddrinfo, any family), in its order, without repeats.
std::vector<std::string> resolveNumeric(const std::string& host) {
    std::vector<std::string> out;
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0) return out;
    for (struct addrinfo* a = res; a != nullptr; a = a->ai_next) {
        char buf[64];
        if (getnameinfo(a->ai_addr, a->ai_addrlen, buf, sizeof(buf), nullptr, 0, NI_NUMERICHOST) != 0) continue;
        if (std::find(out.begin(), out.end(), std::string(buf)) == out.end()) out.push_back(buf);
    }
    freeaddrinfo(res);
    return out;
}

// A TCP connection to the numeric address `addr`, port `port`, made before `deadline`; -1 when none.
int connectTo(const std::string& addr, int port, long long deadline, const std::atomic<bool>* stop) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    struct addrinfo* res = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(addr.c_str(), service.c_str(), &hints, &res) != 0 || res == nullptr) return -1;
    int fd = socket(res->ai_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd >= 0) {
        int rc = connect(fd, res->ai_addr, res->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS && waitFd(fd, POLLOUT, deadline, stop)) {
            int err = 0;
            socklen_t len = sizeof(err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) rc = 0;
        }
        if (rc != 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    return fd;
}

// One probe: the name, then GET probePath from each address in turn until one answers. Blocking; the
// name lookup is the resolver's own (resolv.conf's timeouts), the rest within probeTimeoutMs.
bool runProbe(const Options& o, const std::atomic<bool>* stop) {
    const std::vector<std::string> addrs = o.resolve ? o.resolve(o.probeHost) : resolveNumeric(o.probeHost);
    if (addrs.empty()) {
        ALOGI("Internet test: %s not resolved", o.probeHost.c_str());
        return false;
    }
    const long long deadline = monotonicMs() + o.probeTimeoutMs;
    const std::string host = o.probePort == 80 ? o.probeHost : o.probeHost + ":" + std::to_string(o.probePort);
    const std::string req = "GET " + o.probePath + " HTTP/1.1\r\nHost: " + host + "\r\nUser-Agent: " +
                            kProbeUserAgent + "\r\nConnection: close\r\n\r\n";
    for (const std::string& a : addrs) {
        if (stop && stop->load()) return false;
        const int fd = connectTo(a, o.probePort, deadline, stop);
        if (fd < 0) continue;   // the next address
        bool sent = true;
        for (size_t off = 0; off < req.size() && sent;) {
            if (!waitFd(fd, POLLOUT, deadline, stop)) {
                sent = false;
                break;
            }
            const ssize_t n = send(fd, req.data() + off, req.size() - off, MSG_NOSIGNAL);
            if (n > 0) off += (size_t)n;
            else if (!(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))) sent = false;
        }
        std::string head;
        while (sent && head.size() < kProbeHeadMax && head.find("\r\n\r\n") == std::string::npos) {
            if (!waitFd(fd, POLLIN, deadline, stop)) break;
            char buf[1024];
            const ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n > 0) head.append(buf, (size_t)n);
            else if (!(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))) break;
        }
        close(fd);
        if (head.empty()) continue;   // no answer from this address
        const bool ok = probeAnswerOk(head);
        ALOGI("Internet test: %s", ok ? "passed" : "the answer was not 204 (a sign-in page or a filter)");
        return ok;
    }
    ALOGI("Internet test: no answer from %s", o.probeHost.c_str());
    return false;
}

std::string defaultIfaceAddress(const std::string& ifname) {
    struct ifreq r;
    memset(&r, 0, sizeof(r));
    if (ifname.size() >= sizeof(r.ifr_name)) return "";
    memcpy(r.ifr_name, ifname.c_str(), ifname.size());
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return "";
    const bool ok = ioctl(fd, SIOCGIFADDR, &r) == 0;
    close(fd);
    struct sockaddr_in a;
    memcpy(&a, &r.ifr_addr, sizeof(a));
    char text[INET_ADDRSTRLEN];
    return ok && inet_ntop(AF_INET, &a.sin_addr, text, sizeof(text)) ? text : "";
}

Options withDefaults(Options o) {
    if (!o.run) o.run = actions::runProgram;
    if (!o.sleep) o.sleep = defaultSleep;
    if (!o.nowMs) o.nowMs = monotonicMs;
    if (!o.prop) o.prop = defaultProp;
    if (!o.setProp) o.setProp = defaultSetProp;
    if (!o.ifaceAddress) o.ifaceAddress = defaultIfaceAddress;
    return o;
}

// Whether D35bluetooth runs the bus and bluetoothd: the device has Bluetooth, the switch is on
// and the bus's socket is there. Otherwise bluetoothctl could only fail (or abort) at once.
bool daemonsUp(const Options& o) {
    return o.prop("ro.thimsy.device.bluetooth") == "true" && o.prop("persist.thimsy.bluetooth.enabled") == "1" &&
           access((o.root + o.busSocket).c_str(), F_OK) == 0;
}

// A PIN the wizard may give: 1 to 16 printable characters, no blank (BlueZ's RequestPinCode answer;
// the agent's pair command keeps it in one tab-separated field).
bool validPin(const std::string& p) {
    if (p.empty() || p.size() > 16) return false;
    for (char c : p) {
        if (c < 0x21 || c > 0x7e) return false;
    }
    return true;
}

// The number of the next pair command: one past the current one's ("<seq>\t...").
unsigned long long nextPairSeq(const std::string& current) {
    unsigned long long seq = 0;
    size_t i = 0;
    while (i < current.size() && i < 18 && current[i] >= '0' && current[i] <= '9') seq = seq * 10 + (current[i++] - '0');
    if (i == 0 || i >= current.size() || current[i] != '\t') seq = 0;
    return seq + 1;
}

// wpa_supplicant's warnings, at most one each 30 s: the net poll asks every few seconds.
bool wpaWarnNow() {
    static std::atomic<long long> last{-1};
    const long long now = monotonicMs();
    long long prev = last.load();
    return (prev < 0 || now - prev >= 30000) && last.compare_exchange_strong(prev, now);
}

// One connection to wpa_supplicant for a call's requests.
class Wpa {
 public:
    explicit Wpa(const Options& o) : o_(o) {
        const std::vector<std::string> socks = wpa::sockets(o.root + o.wpaDir);
        if (socks.empty()) return;
        present_ = true;
        ifname_ = baseName(socks.front());
        std::string err;
        if (!c_.open(socks.front(), o.root + o.wpaLocalDir, &err) && wpaWarnNow())
            ALOGW("wpa_supplicant: %s", err.c_str());
    }
    // A control socket is there (wpa_supplicant runs), whether or not it answers.
    bool present() const { return present_; }
    const std::string& ifname() const { return ifname_; }

    // `cmd`'s reply, or false (logged with the command's first word only: SET_NETWORK carries keys).
    bool request(const std::string& cmd, std::string* reply) {
        if (!c_.isOpen()) return false;
        std::string err;
        reply->clear();
        if (c_.request(cmd, reply, o_.wpaReplyMs, &err)) return true;
        if (wpaWarnNow())
            ALOGW("wpa_supplicant %s: %s", cmd.substr(0, cmd.find(' ')).c_str(),
                  err.compare(0, 12, "no reply to ") == 0 ? "no reply" : err.c_str());
        return false;
    }
    bool ok(const std::string& cmd) {
        std::string reply;
        return request(cmd, &reply) && wpa::isOk(reply);
    }

    struct Status {
        bool answered = false;
        std::map<std::string, std::string> kv;
        std::string state() const { return get(kv, "wpa_state"); }
        bool completed() const { return state() == "COMPLETED"; }
        std::string ssid() const { return completed() ? decodeWpaText(get(kv, "ssid")) : std::string(); }
    };
    Status status() {
        Status s;
        std::string reply;
        if (request("STATUS", &reply) && !isFail(reply)) {
            s.answered = true;
            s.kv = keyValues(reply);
        }
        return s;
    }

    using Saved = wpa::Saved;
    std::vector<Saved> listNetworks() {
        std::vector<Saved> out;
        (void)listNetworks(&out);
        return out;
    }
    // false when the list could not be read, which is not an empty list.
    bool listNetworks(std::vector<Saved>* out) {
        std::string reply;
        if (!request("LIST_NETWORKS", &reply) || isFail(reply)) return false;
        *out = wpa::parseNetworks(reply);
        return true;
    }

 private:
    const Options& o_;
    wpa::Ctrl c_;
    bool present_ = false;
    std::string ifname_;
};

class LinuxNetwork : public nanoplat::Network {
 public:
    explicit LinuxNetwork(Options o) : o_(withDefaults(std::move(o))) {}

    // Stops a probe that is still running and waits for it (its waits are 200 ms slices; a name
    // lookup in progress is the resolver's own).
    ~LinuxNetwork() override {
        stopWatch();
        probe_.stop = true;
        std::thread t;
        {
            std::lock_guard<std::mutex> l(probe_.mu);
            t = std::move(probe_.worker);
        }
        if (t.joinable()) t.join();
    }

    // D30net brings Wi-Fi up at boot from persist.thimsy.wifi.enabled, which the radio toggle
    // writes: the last on/off is already remembered.
    void autoEnableWifi() override {}

    void pollState(WifiLevel& wifiLevel, int& wifiBars, std::string& wifiSsid, BtLevel& btLevel,
                   int& btConnected) override {
        {
            Wpa w(o_);
            if (!w.present()) {
                wifiLevel = kWifiLevel_Off;
            } else {
                const Wpa::Status st = w.status();
                if (st.answered) {
                    const std::string ssid = st.ssid();
                    if (st.state() == "INTERFACE_DISABLED") {
                        wifiLevel = kWifiLevel_Off;
                    } else if (!ssid.empty()) {
                        wifiLevel = kWifiLevel_Connected;
                        wifiSsid = ssid;
                        markConnected(ssid);
                        std::string sig;
                        const std::string rssi =
                                w.request("SIGNAL_POLL", &sig) && !isFail(sig) ? get(keyValues(sig), "RSSI") : "";
                        // Two bars when the level can't be read, as the firmware's poll does.
                        wifiBars = !rssi.empty() && atoi(rssi.c_str()) < 0 ? barsOfRssi(atoi(rssi.c_str())) : 2;
                    } else {
                        wifiLevel = kWifiLevel_Disconnected;
                    }
                }
            }
        }
        int on = powered();
        if (on < 0) return;   // no bluetoothctl or no bluetoothd: unknown
        if (!on) {
            btLevel = kBtLevel_Off;
            return;
        }
        bool answered = true;
        const std::vector<nanoplat::BtDevEntry> devices = paired(&answered);
        if (!answered) return;   // which devices are connected is not known: unknown, not "none"
        btLevel = kBtLevel_On;
        for (const auto& d : devices)
            if (d.connected) btConnected++;
        if (btConnected > 0) btLevel = kBtLevel_Connected;
    }

    WifiRadio wifiListRadio() override {
        Wpa w(o_);
        const Wpa::Status st = w.status();
        WifiRadio r;
        r.on = st.answered && st.state() != "INTERFACE_DISABLED";
        r.connectedSsid = st.ssid();
        return r;
    }

    WifiLists wifiLists() override {
        Wpa w(o_);
        WifiLists l;
        for (const Wpa::Saved& s : w.listNetworks()) {
            if (s.ssid.empty()) continue;
            nanoplat::WifiNetEntry e;
            e.ssid = s.ssid;
            e.savedNetId = s.id;
            e.rssi = -127;
            std::string km, wep;
            const std::string id = std::to_string(s.id);
            if (!w.request("GET_NETWORK " + id + " key_mgmt", &km) || isFail(km)) km.clear();
            const bool none = trim(km) == "NONE";
            const bool hasWep = none && w.request("GET_NETWORK " + id + " wep_key0", &wep) && !isFail(wep) &&
                                !trim(wep).empty();
            e.security = securityOfKeyMgmt(trim(km), hasWep);
            l.saved.push_back(std::move(e));
        }
        std::vector<nanoplat::WifiNetEntry> heard;
        (void)lastScan(w, &heard);
        for (nanoplat::WifiNetEntry& e : heard)
            if (!e.ssid.empty()) l.scanned.push_back(std::move(e));   // a hidden network has no name to show
        return l;
    }

    void startWifiScan() override {
        Wpa w(o_);
        std::string reply;
        if (w.request("SCAN", &reply) && !wpa::isOk(reply) && reply.compare(0, 9, "FAIL-BUSY") != 0)
            ALOGW("Wi-Fi scan: %s", trim(reply).c_str());
    }

    bool connectSavedWifi(int savedNetId) override {
        if (savedNetId < 0) return false;
        std::lock_guard<std::mutex> joining(joinMu_);
        Wpa w(o_);
        const std::string id = std::to_string(savedNetId);
        for (const Wpa::Saved& s : w.listNetworks())
            if (s.id == savedNetId) { startWatch(s.ssid); break; }
        std::string reply;
        const bool answered = w.request("SELECT_NETWORK " + id, &reply);
        if (answered && !wpa::isOk(reply)) {
            ALOGW("Wi-Fi connect %d: SELECT_NETWORK failed", savedNetId);
            return false;
        }
        // No answer in time: a busy wpa_supplicant still selects it later, so the rest is done all the same.
        // One that does not answer STATUS either is not waited for.
        bool pending = answered || w.status().answered;
        bool connected = false;
        const long long until = o_.nowMs() + kConnectWaitMs;   // as waitFor
        for (int waited = 0; pending && !connected && waited < kConnectWaitMs && o_.nowMs() < until;
             waited += kPollStepMs) {
            o_.sleep(kPollStepMs);
            const Wpa::Status st = w.status();
            connected = st.completed() && get(st.kv, "id") == id;
            if (connected) {
                markConnected(st.ssid());
            } else if (st.answered && w.request("GET_NETWORK " + id + " key_mgmt", &reply) && isFail(reply)) {
                pending = false;   // forgotten meanwhile; the next connect waits for this one's lock
            }
        }
        // SELECT_NETWORK disabled every other network; they stay saved and enabled. Saved too: another network
        // forgotten during the wait saved them as disabled, and after a restart none would connect.
        (void)w.ok("ENABLE_NETWORK all");
        if (!w.ok("SAVE_CONFIG")) ALOGW("Wi-Fi connect %d: SAVE_CONFIG failed", savedNetId);
        if (!connected) ALOGW("Wi-Fi connect %d: not connected", savedNetId);
        return connected;
    }

    bool joinWifi(const std::string& ssid, int security, const std::string& password, bool force) override {
        return !join(ssid, security, password, force, nullptr);
    }

    // The WifiConfig seam's join (joinWithConfig): the settings saved for the SSID first (wpa-action
    // reads them at the connection), the network joined with its id_str naming them, then, when it is
    // connected, the action script run once more: a network that was already connected may see no new
    // connection. false when wpa_supplicant is not running or nothing could be saved or set.
    bool joinWithSettings(const std::string& ssid, int security, const std::string& key, const std::string& text) {
        if (ssid.empty()) return false;
        {
            Wpa w(o_);
            if (!w.present()) {
                ALOGW("Wi-Fi settings: wpa_supplicant is not running");
                return false;
            }
        }
        const std::string id = hexOf(ssid);
        const std::string dir = o_.root + o_.netConfDir;
        std::string before;
        const bool had = readFile(dir + "/" + id + ".conf", &before);
        if (!writeSettings(id, text)) return false;
        if (!join(ssid, security, key, true, &id)) {
            // Nothing was joined: the network keeps the settings it had, or none.
            if (had) (void)writeSettings(id, before);
            else (void)wpa::removeNetworkSettings(dir, ssid);
            return false;
        }
        Wpa w(o_);
        if (w.status().ssid() == ssid && !w.ifname().empty()) apply(w.ifname(), id);
        return true;
    }

    // joinWifi's work. idStr: the wizard's settings for this network (its file's name), set as the
    // network's id_str; nullptr for a plain join, which leaves a saved network's id_str as it is (its
    // settings stay, as an Android network's IpConfiguration does). false when wpa_supplicant is not
    // running or the network could not be added or set; true otherwise, connected or not.
    bool join(const std::string& ssid, int security, const std::string& password, bool force,
              const std::string* idStr) {
        if (ssid.empty()) return false;
        // nano-144 review50: a join holds the lock forgetFailedJoin takes, as Android's connect holds
        // the shared helper lock.
        std::lock_guard<std::mutex> joining(joinMu_);
        Wpa w(o_);
        if (!w.present()) {
            ALOGW("Wi-Fi join: wpa_supplicant is not running");
            return false;
        }
        // Not when already connected to it (force: a changed key always goes in).
        if (!force && w.status().ssid() == ssid) return true;
        // The record's first reading takes the networks saved now as connected: before one is added.
        {
            std::lock_guard<std::mutex> l(connected_.mu);
            loadConnected(&w);
        }
        int id = -1;
        for (const Wpa::Saved& s : w.listNetworks())
            if (s.ssid == ssid) { id = s.id; break; }
        // A saved WEP network joined with other security is made anew: wpa_supplicant uses any WEP key
        // still set on a network whose key_mgmt is NONE, so an open network would never connect. So is
        // an Enhanced Open one: it asks for protected frames, which a router without them refuses.
        const int replaced = id >= 0 && keepsOldSecurity(w, id, security) ? id : -1;
        if (replaced >= 0) id = -1;
        bool added = false;
        if (id < 0) {
            std::string reply;
            if (!w.request("ADD_NETWORK", &reply) || !isdigit((unsigned char)(reply.empty() ? 'x' : reply[0]))) {
                ALOGW("Wi-Fi join: ADD_NETWORK failed");
                return false;
            }
            id = atoi(reply.c_str());
            added = true;
        }
        // A network added anew is automatic, as a new Android network is: settings left for its SSID by
        // a network forgotten since are removed (the wizard's join wrote fresh ones and passes idStr).
        if (added && idStr == nullptr) removeSettings(ssid);
        // A profile made anew has never connected, as an Android network added again (wifiSavedNow).
        if (added) forgetConnected(ssid);
        const std::string set = "SET_NETWORK " + std::to_string(id) + " ";
        std::vector<std::pair<std::string, std::string>> fieldsToSet = {{"ssid", hexOf(ssid)}};
        switch (security) {
            case 1:   // WEP: 10 or 26 hex digits are the key itself, anything else its text
                fieldsToSet.push_back({"key_mgmt", "NONE"});
                fieldsToSet.push_back({"wep_key0", (password.size() == 10 || password.size() == 26) && allHex(password)
                                                           ? password : quoted(password)});
                fieldsToSet.push_back({"wep_tx_keyidx", "0"});
                fieldsToSet.push_back({"auth_alg", "OPEN SHARED"});
                break;
            case 2:   // WPA/WPA2 personal: 64 hex digits are the PSK itself
                fieldsToSet.push_back({"key_mgmt", "WPA-PSK"});
                fieldsToSet.push_back({"psk", password.size() == 64 && allHex(password) ? password : quoted(password)});
                break;
            case 3:   // WPA3 personal, with WPA2 for a transition-mode network
                fieldsToSet.push_back({"key_mgmt", "SAE WPA-PSK"});
                fieldsToSet.push_back({"ieee80211w", "1"});
                fieldsToSet.push_back({"sae_password", quoted(password)});
                if (password.size() >= 8 && password.size() <= 63) fieldsToSet.push_back({"psk", quoted(password)});
                break;
            case 4:
                fieldsToSet.push_back({"key_mgmt", "OWE"});
                fieldsToSet.push_back({"ieee80211w", "2"});
                break;
            default:
                fieldsToSet.push_back({"key_mgmt", "NONE"});
                break;
        }
        // A hidden network (Enter Manually) answers only a scan that asks for its name. Once asked, the scan
        // names it for a while, so a profile made again (the password typed wrong, the network forgotten and
        // joined again, other security) goes by what was found out before.
        std::string asked;
        if (askedByName_.count(ssid) > 0 || hiddenInScan(w, ssid) ||
            (replaced >= 0 && w.request("GET_NETWORK " + std::to_string(replaced) + " scan_ssid", &asked) &&
             trim(asked) == "1")) {
            fieldsToSet.push_back({"scan_ssid", "1"});
            askedByName_.insert(ssid);
        }
        if (idStr != nullptr) fieldsToSet.push_back({"id_str", quoted(*idStr)});
        for (const auto& f : fieldsToSet) {
            if (!w.ok(set + f.first + " " + f.second)) {
                ALOGW("Wi-Fi join: SET_NETWORK %s refused", f.first.c_str());
                if (added) (void)w.ok("REMOVE_NETWORK " + std::to_string(id));
                return false;
            }
        }
        if (replaced >= 0 && !w.ok("REMOVE_NETWORK " + std::to_string(replaced)))
            ALOGW("Wi-Fi join: the old network %d was not removed", replaced);
        // Change Password on the connected network: wpa_supplicant answers a SELECT_NETWORK of the network it is
        // on by doing nothing, and keeps the link made with the old key. A wrong new one would be called
        // connected and saved, and fail after the next sleep or start. So the link ends first and the new key
        // has to bring it up, as Android connects again with a changed key. An open network has none to try.
        const bool hasKey = security >= nanowifi::kSecWep && security <= nanowifi::kSecWpa3;
        if (force && hasKey && w.status().ssid() == ssid && !w.ok("DISCONNECT"))
            ALOGW("Wi-Fi join: DISCONNECT failed; the new key may not be tried now");
        const std::string select = "SELECT_NETWORK " + std::to_string(id);
        startWatch(ssid);
        (void)w.ok(select);
        bool connected = waitFor(w, ssid, kJoinWaitMs);
        if (!connected && !force && !tempDisabled(w, ssid)) {   // no association, and the key was not refused
            (void)w.ok(select);
            connected = waitFor(w, ssid, kJoinRetryWaitMs);
        }
        if (connected) markConnected(ssid);
        (void)w.ok("ENABLE_NETWORK all");
        if (!w.ok("SAVE_CONFIG")) ALOGW("Wi-Fi join: SAVE_CONFIG failed");
        ALOGI("Wi-Fi join: network %d %s", id, connected ? "connected" : "not connected");
        return true;
    }

    JoinCheck checkWifiJoin(const std::string& ssid) override {
        Wpa w(o_);
        if (w.status().ssid() == ssid && !ssid.empty()) return JoinCheck::Connected;
        return tempDisabled(w, ssid) ? JoinCheck::WrongPassword : JoinCheck::Pending;
    }

    // nano-144's wifiAwaitOutcome reads this, as it reads `dumpsys wifi` on Android (W39-SYNC035B):
    //   found: wpa_supplicant has the network saved;
    //   everConnected: Nano's record of the networks seen connected (wpa_supplicant keeps none), so a
    //     refused key forgets a network that never connected and keeps one that did, as on Android;
    //   reason: the cause from wpa_supplicant's events since the join began (wifipw-7, WpaJoinTally),
    //     else a temporarily disabled network after a refused key, as checkWifiJoin reads it.
    nanowifi::NetBlock wifiNetState(const std::string& ssid) override {
        nanowifi::NetBlock b;
        if (ssid.empty()) return b;
        Wpa w(o_);
        for (const Wpa::Saved& s : w.listNetworks())
            if (s.ssid == ssid) { b.found = true; break; }
        if (!b.found) return b;
        b.everConnected = everConnected(w, ssid);
        b.reason = watchFail(ssid);
        if (b.reason == nanowifi::Fail::None && tempDisabled(w, ssid)) b.reason = nanowifi::Fail::WrongPassword;
        return b;
    }

    // nano-144 review50: the check and the forget under the lock every join holds.
    bool forgetFailedJoin(int savedNetId, const std::function<bool()>& stillCurrent) override {
        if (savedNetId < 0) return false;
        std::lock_guard<std::mutex> joining(joinMu_);
        if (!stillCurrent()) return false;
        Wpa w(o_);
        // The wizard's settings for a network that never connected go with it, as Android drops a
        // network's IP settings (W40-D15b, CU-W40-D15-2).
        const wpa::Forgot forgot = wpa::forgetNetwork(
                [&w](const std::string& command, std::string* reply) { return w.request(command, reply); }, savedNetId,
                o_.root + o_.netConfDir);
        if (forgot == wpa::Forgot::No)
            ALOGW("Wi-Fi: forget network %d after a failed join: not removed", savedNetId);
        else if (forgot == wpa::Forgot::NotSaved)
            ALOGW("Wi-Fi: forget network %d: removed, not saved", savedNetId);
        return forgot != wpa::Forgot::No;
    }

    std::string wifiConnectedSsidNow() override {
        Wpa w(o_);
        return w.status().ssid();
    }

    // wpa_supplicant takes a raw 64-digit key: the shared rule alone (nano-144 review50).
    bool wifiRefusesKey(int security, const std::string& pw) override {
        return nanowifi::passwordRefused(security, pw);
    }

    bool wifiRadioEnabled() override {
        Wpa w(o_);
        const Wpa::Status st = w.status();
        return st.answered && st.state() != "INTERFACE_DISABLED";
    }

    WifiAddresses wifiAddresses(bool connected) override {
        Wpa w(o_);
        const Wpa::Status st = w.status();
        WifiAddresses a;
        a.ip = get(st.kv, "ip_address");
        a.mac = macOf(w, st);
        if (connected) {
            a.gw = gateway(w.ifname());
            setDns(&a, access((o_.root + o_.wifiResolv).c_str(), R_OK) == 0 ? o_.wifiResolv : o_.resolvConf);
        }
        return a;
    }

    WifiAddresses wiredAddresses() override {
        WifiAddresses a;
        for (char n = '0'; n <= '9' && a.ip.empty(); n++) {
            const std::string ifname = std::string("eth") + n;
            a.gw = gateway(ifname);
            if (a.gw.empty()) continue;
            a.ip = o_.ifaceAddress(ifname);
            std::string mac;
            if (readFile(o_.root + o_.sysNet + "/" + ifname + "/address", &mac)) a.mac = trim(mac);
        }
        if (a.ip.empty()) return {};
        setDns(&a, o_.resolvConf);
        return a;
    }

    WifiMacAndIp wifiMacAndIp() override {
        Wpa w(o_);
        const Wpa::Status st = w.status();
        WifiMacAndIp m;
        m.mac = macOf(w, st);
        m.ip = wiredAddresses().ip;
        if (m.ip.empty()) m.ip = get(st.kv, "ip_address");
        return m;
    }

    WifiLink wifiLink() override {
        WifiLink l;
        l.ip = wiredAddresses().ip;
        if (l.ip.empty()) {
            Wpa w(o_);
            const Wpa::Status st = w.status();
            l.ip = st.completed() ? get(st.kv, "ip_address") : std::string();
        }
        l.validated = !l.ip.empty() && linkValidated(l.ip);
        return l;
    }

    BtList btListState() override {
        BtList l;
        l.on = powered() == 1;
        if (l.on) l.devices = paired();
        return l;
    }

    std::vector<nanoplat::BtDevEntry> discoverBt() override { return inquiry(8); }

    bool pairBt(const std::string& mac) override { return pair(mac); }

    bool unpairBt(const std::string& mac) override {
        if (!actions::validMac(mac)) return false;
        const RunResult r = bt({"bluetoothctl", "remove", mac}, kBtRemoveMs);
        if (btFailed(r)) ALOGW("Bluetooth remove %s failed", mac.c_str());
        return !btFailed(r);
    }

    bool btRadioOn() override { return powered() == 1; }

    std::vector<nanoplat::BtDevEntry> bondedBt() override { return paired(); }

    // The whole switch, as the legacy screen's setBluetoothEnabled: `power on` alone has no
    // bluetoothd to ask while Bluetooth is off, and `power off` alone would leave the daemons running
    // and the key at 1 for the next boot. Synchronous: the wizard calls this on a thread of its own.
    void setBtRadio(bool on) override {
        actions::Options a;
        a.root = o_.root;
        a.run = o_.run;
        a.pause = o_.sleep;
        a.ask = o_.ask;
        actions::switchBluetooth(on, a);
        // The daemons just started or stopped: an earlier missing or silent bluetoothd says nothing now.
        std::lock_guard<std::mutex> l(mu_);
        btSkipUntil_ = 0;
        btSilentRuns_ = 0;
    }

    std::vector<nanoplat::BtDevEntry> btWizScan() override { return inquiry(15); }

    // The wizard's pairing: through the pairing agent, so the device's questions reach the wizard
    // ("--ask") or the PIN answers them. Without the agent such a pairing fails: bluetoothctl's own
    // would accept the device with no code shown or asked (PR 160). Only a pairing that asks for
    // neither ("") goes on without it.
    bool btWizPair(const std::string& a, const std::string& p) override {
        if (!actions::validMac(a)) return false;
        if (!p.empty() && p != "--ask" && !validPin(p)) {
            ALOGW("Bluetooth pair %s: not a PIN", a.c_str());
            return false;
        }
        lookAgain(a);
        // Back during that scan: the agent has no pairing to cancel yet, and would take the "cancel" for an
        // earlier one's when the command came. btWizPairAsync clears the key before each pairing.
        if (o_.prop(kPairReply) == "cancel") {
            (void)o_.setProp(kPairReply, "");
            ALOGI("Bluetooth pair %s: cancelled before it began", a.c_str());
            return false;
        }
        if (o_.prop(kAgentReady) == "1") {
            const int r = agentPair(a, p);
            if (r >= 0) return r == 1;
        }
        if (!p.empty()) {
            ALOGW("Bluetooth pair %s: no pairing agent for %s; not paired (switching Bluetooth off and on starts it)",
                  a.c_str(), p == "--ask" ? "the device's questions" : "the PIN");
            return false;
        }
        return pairWithoutAgent(a);
    }

    // btWizInboundAcceptAsync()'s accept, for the agent.
    void btConfirmInbound(const std::string& a, int v) override { (void)net::btConfirmInbound(a, v, true, o_); }

    // As gammaos-net's connect: true once the link is up and has held, false when it was not within 36 s.
    // BlueZ's own answer only starts the wait. A failed attempt does not end it: a pad that is off or asleep
    // connects by itself when it is switched on, for BlueZ keeps listening for a paired one. An attempt the
    // user has left goes on looking and stops nothing (the menu ignores its answer): the next one may be under way.
    bool btWizConnect(const std::string& a) override {
        if (!actions::validMac(a)) return false;
        const long long start = o_.nowMs();
        const int before = firstLook(a);
        if (before < 0) {
            ALOGW("Bluetooth connect %s: Bluetooth is off or does not answer", a.c_str());
            return false;
        }
        const int need = before == 1 ? kBtHoldLooksUp : kBtHoldLooks;
        const RunResult r = bt({"bluetoothctl", "connect", a}, kBtConnectMs);
        if (btRefused(r)) {
            ALOGW("Bluetooth connect %s: refused", a.c_str());
            return false;
        }
        int held = 0, unanswered = 0;
        for (int waited = 0; waited < kBtConnectWaitMs && o_.nowMs() - start < kBtConnectWaitMs;) {
            o_.sleep(kPollStepMs);
            waited += kPollStepMs;
            const int link = connectedNow(a);
            held = link == 1 ? held + 1 : 0;
            if (held >= need) return true;
            unanswered = link < 0 ? unanswered + 1 : 0;
            if (unanswered >= kBtSilentRuns) {   // bluetoothd ended: no look will show the link
                ALOGW("Bluetooth connect %s: Bluetooth no longer answers", a.c_str());
                return false;
            }
        }
        ALOGW("Bluetooth connect %s: no connection in %d s", a.c_str(), kBtConnectWaitMs / 1000);
        return false;
    }

    // True once the link has ended (BlueZ ends it a moment after it answers), so the list read next is right.
    bool btWizDisconnect(const std::string& a) override {
        if (!actions::validMac(a)) return false;
        if (firstLook(a) < 0 || btRefused(bt({"bluetoothctl", "disconnect", a}, kBtConnectMs))) {
            ALOGW("Bluetooth disconnect %s: refused", a.c_str());
            return false;
        }
        for (int waited = 0;; waited += kPollStepMs) {
            if (connectedNow(a) == 0) return true;
            if (waited >= kBtDisconnectWaitMs) break;
            o_.sleep(kPollStepMs);
        }
        ALOGW("Bluetooth disconnect %s: still connected after %d s", a.c_str(), kBtDisconnectWaitMs / 1000);
        return false;
    }
    bool btWizUnpair(const std::string& a) override { return btSimple("remove", a, kBtQuickMs); }

 private:
    // One access point of a scan, its texts as wpa_supplicant wrote them; a hidden network's name is "".
    static void addScanned(std::vector<nanoplat::WifiNetEntry>* out, const std::string& bssid,
                           const std::string& level, const std::string& flags, const std::string& ssid) {
        nanoplat::WifiNetEntry e;
        e.bssid = bssid;
        e.rssi = atoi(level.c_str());
        if (e.rssi >= 0 || e.rssi < -120) e.rssi = -127;
        e.security = securityOfFlags(flags);
        e.ssid = decodeWpaText(ssid);
        if (e.ssid.find_first_not_of('\0') == std::string::npos) e.ssid.clear();   // hidden: empty or NULs
        out->push_back(std::move(e));
    }

    // Every access point of the last scan, the hidden ones too; false when it could not be read.
    static bool lastScan(Wpa& w, std::vector<nanoplat::WifiNetEntry>* out) {
        std::string reply;
        // Its header: "bssid / frequency / signal level / flags / ssid", without a tab.
        if (!w.request("SCAN_RESULTS", &reply) || reply.compare(0, 5, "bssid") != 0) return false;
        for (const std::string& line : lines(reply)) {
            const std::vector<std::string> f = splitTabs(line);
            if (f.size() >= 5) addScanned(out, f[0], f[2], f[3], f[4]);
        }
        if (reply.size() >= kScanReplyNearFull) {
            std::vector<nanoplat::WifiNetEntry> all = scannedInParts(w);
            if (all.size() > out->size()) *out = std::move(all);
        }
        return true;
    }

    // The scan's access points where SCAN_RESULTS has no room for them all: BSS lists them from a given
    // id on, as many as fit, each ended by "====" ("####" after the last one there is).
    static std::vector<nanoplat::WifiNetEntry> scannedInParts(Wpa& w) {
        std::vector<nanoplat::WifiNetEntry> out;
        unsigned long from = 0;
        for (int part = 0; part < kBssPartsMax; part++) {
            std::string reply;
            if (!w.request("BSS RANGE=" + std::to_string(from) + "- MASK=" + kBssMask, &reply) || isFail(reply)) break;
            std::map<std::string, std::string> kv;
            bool more = false;
            for (const std::string& l : lines(reply)) {
                const bool last = l.compare(0, 4, "####") == 0;
                if (!last && l.compare(0, 4, "====") != 0) {
                    const size_t eq = l.find('=');
                    if (eq != std::string::npos) kv[l.substr(0, eq)] = l.substr(eq + 1);
                    continue;
                }
                addScanned(&out, get(kv, "bssid"), get(kv, "level"), get(kv, "flags"), get(kv, "ssid"));
                const unsigned long id = strtoul(get(kv, "id").c_str(), nullptr, 10);
                more = !last && id >= from;
                if (more) from = id + 1;
                kv.clear();
            }
            if (!more) break;
        }
        return out;
    }

    // The last scan could be read and names no such network: a hidden one, or one out of range (a scan that
    // asks for it does no harm). Or it names it beside a nameless entry of the same access point: its beacon
    // hides the name, which only the answer to a scan that asked for it gave.
    static bool hiddenInScan(Wpa& w, const std::string& ssid) {
        std::vector<nanoplat::WifiNetEntry> heard;
        if (!lastScan(w, &heard)) return false;
        std::set<std::string> nameless;
        for (const nanoplat::WifiNetEntry& e : heard)
            if (e.ssid.empty()) nameless.insert(e.bssid);
        bool named = false;
        for (const nanoplat::WifiNetEntry& e : heard) {
            if (e.ssid != ssid) continue;
            if (nameless.count(e.bssid) > 0) return true;
            named = true;
        }
        return !named;
    }

    // --- "ever connected" (nano-144 wifiSavedNow): netConfDir/connected, one hex SSID a line ---------

    std::string connectedPath() const { return o_.root + o_.netConfDir + "/connected"; }

    // Read once. A device that has no record yet (updated from a build without it) takes every network
    // saved now as connected: none was forgotten for a refused key before, so none is now either.
    void loadConnected(Wpa* w) {
        if (connected_.loaded) return;
        std::string text;
        if (readFile(connectedPath(), &text)) {
            size_t p = 0;
            while (p < text.size()) {
                size_t e = text.find('\n', p);
                if (e == std::string::npos) e = text.size();
                const std::string line = trim(text.substr(p, e - p));
                if (!line.empty()) connected_.hex.insert(line);
                p = e + 1;
            }
            connected_.loaded = true;
            return;
        }
        std::vector<Wpa::Saved> saved;
        if (w == nullptr || !w->listNetworks(&saved)) return;   // read again when wpa_supplicant answers
        for (const Wpa::Saved& s : saved) connected_.hex.insert(hexOf(s.ssid));
        connected_.loaded = true;
        saveConnected();
    }

    void saveConnected() {
        std::string text;
        for (const std::string& h : connected_.hex) text += h + "\n";
        const std::string dir = o_.root + o_.netConfDir;
        const std::string path = connectedPath(), tmp = path + ".tmp";
        if (!makeDirs(dir)) return;
        const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) return;
        bool ok = writeAll(fd, text) && fsync(fd) == 0;
        if (close(fd) != 0) ok = false;
        if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
            ALOGW("Wi-Fi: cannot write %s", path.c_str());
            unlink(tmp.c_str());
        }
    }

    bool everConnected(Wpa& w, const std::string& ssid) {
        std::lock_guard<std::mutex> l(connected_.mu);
        loadConnected(&w);
        return connected_.hex.count(hexOf(ssid)) > 0;
    }

    void markConnected(const std::string& ssid) {
        if (ssid.empty()) return;
        std::lock_guard<std::mutex> l(connected_.mu);
        if (!connected_.loaded) {
            Wpa w(o_);
            loadConnected(&w);
        }
        if (connected_.hex.insert(hexOf(ssid)).second) saveConnected();
    }

    void forgetConnected(const std::string& ssid) {
        std::lock_guard<std::mutex> l(connected_.mu);
        loadConnected(nullptr);
        if (connected_.hex.erase(hexOf(ssid)) > 0) saveConnected();
    }

    // --- the join's events (nano-144 wifipw-7) ---------------------------------------------------

    // Listens to wpa_supplicant's events for a join to `ssid`, on its own thread, for kWatchMs or
    // until the next join: the attempt's cause (WpaJoinTally) is what wifiNetState reports. An event that
    // gives only an access point's address gets its name from wpa_supplicant, asked on a connection of the
    // thread's own, before watch_.mu is taken and once for each address (a refusal comes again and again).
    void startWatch(const std::string& ssid) {
        stopWatch();
        std::lock_guard<std::mutex> l(watch_.mu);
        watch_.tally = WpaJoinTally(ssid);
        const std::vector<std::string> socks = wpa::sockets(o_.root + o_.wpaDir);
        if (socks.empty()) return;
        auto ctrl = std::make_shared<wpa::Ctrl>();
        std::string err, reply;
        if (!ctrl->open(socks.front(), o_.root + o_.wpaLocalDir, &err) ||
            !ctrl->request("ATTACH", &reply, o_.wpaReplyMs, &err) || !wpa::isOk(reply)) {
            ALOGW("Wi-Fi: wpa_supplicant's events not read (%s); the cause of a failure is the timeout's",
                  err.empty() ? trim(reply).c_str() : err.c_str());
            return;
        }
        watch_.stop = false;
        watch_.worker = std::thread([this, ctrl] {
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(kWatchMs);
            wpa::Ctrl ask;
            std::map<std::string, std::string> names;   // by address; "" is not known
            while (!watch_.stop.load() && std::chrono::steady_clock::now() < until) {
                std::string msg, err;
                if (!ctrl->receive(&msg, 200, &err)) {
                    if (err == "timeout") continue;
                    break;
                }
                std::string line = trim(msg);
                if (!line.empty() && line[0] == '<') {
                    const size_t gt = line.find('>');
                    if (gt != std::string::npos) line.erase(0, gt + 1);
                }
                std::string evSsid;
                const size_t q = line.find(" ssid=\"");
                if (q != std::string::npos) {
                    size_t e = q + 7;   // the closing quote: one in the name is written \"
                    while (e < line.size() && line[e] != '"') e += line[e] == '\\' ? 2 : 1;
                    if (e < line.size()) evSsid = decodeWpaText(line.substr(q + 7, e - q - 7));
                }
                const std::string bssid = evSsid.empty() ? bssidOfWpaEvent(line) : std::string();
                if (!bssid.empty()) {
                    auto known = names.find(bssid);
                    if (known == names.end()) known = names.emplace(bssid, nameOfBss(ask, bssid)).first;
                    evSsid = known->second;
                }
                std::lock_guard<std::mutex> g(watch_.mu);
                watch_.tally.add(line, evSsid);
            }
            std::string reply, err;
            (void)ctrl->request("DETACH", &reply, 500, &err);
        });
    }

    // The network name of the access point `bssid`; "" when wpa_supplicant does not list it, does not answer
    // in time, or knows it only without a name (hidden).
    std::string nameOfBss(wpa::Ctrl& ask, const std::string& bssid) {
        std::string reply, err;
        if (!ask.isOpen()) {
            const std::vector<std::string> socks = wpa::sockets(o_.root + o_.wpaDir);
            if (socks.empty() || !ask.open(socks.front(), o_.root + o_.wpaLocalDir, &err)) return "";
        }
        if (!ask.request("BSS " + bssid, &reply, std::min(o_.wpaReplyMs, kBssNameMs), &err) || isFail(reply)) return "";
        const std::string name = decodeWpaText(get(keyValues(reply), "ssid"));
        return name.find_first_not_of('\0') == std::string::npos ? std::string() : name;   // NULs: hidden
    }

    void stopWatch() {
        std::thread t;
        {
            std::lock_guard<std::mutex> l(watch_.mu);
            watch_.stop = true;
            t = std::move(watch_.worker);
        }
        if (t.joinable()) t.join();
    }

    nanowifi::Fail watchFail(const std::string& ssid) {
        std::lock_guard<std::mutex> l(watch_.mu);
        return watch_.tally.ssid() == ssid ? watch_.tally.fail() : nanowifi::Fail::None;
    }

    // The saved network `id` is a WEP or an Enhanced Open one (as wifiLists reads it) and `security` is
    // another: what join sets would leave the old kind's key or its ieee80211w=2 on it.
    static bool keepsOldSecurity(Wpa& w, int id, int security) {
        const std::string get = "GET_NETWORK " + std::to_string(id);
        std::string km, wep;
        if (!w.request(get + " key_mgmt", &km)) return false;
        if (trim(km) == "OWE") return security != 4;
        return security != 1 && trim(km) == "NONE" && w.request(get + " wep_key0", &wep) && !isFail(wep) &&
               !trim(wep).empty();
    }

    // Looks for `ms` at most, the requests' own time included: each takes wpaReplyMs when the daemon is
    // silent, and the join lock is held.
    bool waitFor(Wpa& w, const std::string& ssid, int ms) {
        const long long until = o_.nowMs() + ms;
        for (int waited = 0; waited < ms && o_.nowMs() < until; waited += kPollStepMs) {
            o_.sleep(kPollStepMs);
            if (w.status().ssid() == ssid) return true;
        }
        return false;
    }

    // The probe's last result for `ip`, never waiting: a new probe starts on its own thread when there
    // is no result for this address or it is older than probeCacheMs, and none is running.
    bool linkValidated(const std::string& ip) {
        std::lock_guard<std::mutex> l(probe_.mu);
        const long long now = o_.nowMs();
        const bool fresh = probe_.have && probe_.resultIp == ip && now - probe_.startedAt < o_.probeCacheMs;
        if (!fresh && !probe_.running && !probe_.stop.load()) {
            if (probe_.worker.joinable()) probe_.worker.join();   // it has ended: running is false
            probe_.running = true;
            probe_.startedAt = now;
            const Options o = o_;
            probe_.worker = std::thread([this, o, ip] {
                const bool ok = runProbe(o, &probe_.stop);
                std::lock_guard<std::mutex> g(probe_.mu);
                probe_.have = true;
                probe_.ok = ok;
                probe_.resultIp = ip;
                probe_.running = false;
            });
        }
        return probe_.have && probe_.resultIp == ip && probe_.ok;
    }

    // netConfDir/<id>.conf, written whole (a temporary file renamed over it).
    bool writeSettings(const std::string& id, const std::string& text) {
        const std::string dir = o_.root + o_.netConfDir;
        if (!makeDirs(dir)) {
            ALOGW("Wi-Fi settings: cannot make %s: %s", dir.c_str(), strerror(errno));
            return false;
        }
        const std::string path = dir + "/" + id + ".conf";
        const std::string tmp = path + ".tmp";
        const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) {
            ALOGW("Wi-Fi settings: cannot write %s: %s", tmp.c_str(), strerror(errno));
            return false;
        }
        bool ok = writeAll(fd, text) && fsync(fd) == 0;
        if (close(fd) != 0) ok = false;
        if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
            ALOGW("Wi-Fi settings: cannot write %s", path.c_str());
            unlink(tmp.c_str());
            return false;
        }
        return true;
    }

    void removeSettings(const std::string& ssid) {
        if (wpa::removeNetworkSettings(o_.root + o_.netConfDir, ssid))
            ALOGI("Wi-Fi settings: a new network; the old settings for its name removed");
    }

    // wpa-action IFACE APPLY ID: applies the network's settings now (it does nothing when they are
    // what it applied last).
    void apply(const std::string& ifname, const std::string& id) {
        // Root runs it (addresses, routes, resolv.conf, udhcpc): the session's Radios module checks
        // the interface and the id, the forms wpa-action takes (OA-27, W40-D14b).
        if (!o_.ask) {
            ALOGE("Wi-Fi settings: no session to ask to apply them");
            return;
        }
        const std::string verb = "wifi:apply:" + ifname + ":" + id;
        const actions::SessionReply r = o_.ask(verb, kActionMs);
        if (r.state == actions::SessionReply::State::Error)
            ALOGW("Wi-Fi settings: %s: %s", verb.c_str(), r.error.c_str());
        else if (r.state == actions::SessionReply::State::Unanswered)
            ALOGW("Wi-Fi settings: %s: the session did not answer", verb.c_str());
    }

    bool tempDisabled(Wpa& w, const std::string& ssid) {
        for (const Wpa::Saved& s : w.listNetworks())
            if (s.ssid == ssid && s.flags.find("[TEMP-DISABLED]") != std::string::npos) return true;
        return false;
    }

    std::string macOf(Wpa& w, const Wpa::Status& st) {
        std::string mac = get(st.kv, "address");
        if (mac.empty() && !w.ifname().empty()) {
            std::string text;
            if (readFile(o_.root + o_.sysNet + "/" + w.ifname() + "/address", &text)) mac = trim(text);
        }
        return mac;
    }

    // The default route's gateway on `ifname` (/proc/net/route: Iface Destination Gateway Flags ...,
    // addresses as little-endian hex), "" when there is none.
    std::string gateway(const std::string& ifname) {
        std::string text;
        if (ifname.empty() || !readFile(o_.root + o_.procRoute, &text)) return "";
        for (const std::string& l : lines(text)) {
            char iface[64], dest[16], gw[16];
            unsigned flags = 0;
            if (sscanf(l.c_str(), "%63s %15s %15s %x", iface, dest, gw, &flags) != 4) continue;
            if (ifname != iface || strcmp(dest, "00000000") != 0 || !(flags & 0x2)) continue;   // RTF_GATEWAY
            const unsigned long g = strtoul(gw, nullptr, 16);
            char out[16];
            snprintf(out, sizeof(out), "%lu.%lu.%lu.%lu", g & 0xff, (g >> 8) & 0xff, (g >> 16) & 0xff, (g >> 24) & 0xff);
            return out;
        }
        return "";
    }

    void setDns(WifiAddresses* a, const std::string& resolvConf) {
        const std::vector<std::string> dns = nameservers(resolvConf);
        if (!dns.empty()) a->dns = dns[0];
        if (dns.size() > 1) a->dns2 = dns[1];
    }

    std::vector<std::string> nameservers(const std::string& resolvConf) {
        std::vector<std::string> out;
        std::string text;
        if (!readFile(o_.root + resolvConf, &text)) return out;
        for (const std::string& l : lines(text)) {
            const std::string t = trim(l);
            if (t.compare(0, 11, "nameserver ") != 0) continue;
            const std::string a = trim(t.substr(11));
            if (!a.empty()) out.push_back(a);
        }
        return out;
    }

    // bluetoothctl, unless it was missing or bluetoothd did not answer in the last 30 s. One silent run may
    // be a bluetoothd that is busy or just starting; a second one in a row is one that is not there.
    RunResult bt(const std::vector<std::string>& argv, int timeoutMs) {
        {
            std::lock_guard<std::mutex> l(mu_);
            if (o_.nowMs() < btSkipUntil_) return RunResult{127, false, ""};
        }
        RunResult r = o_.run(argv, timeoutMs);
        std::lock_guard<std::mutex> l(mu_);
        btSilentRuns_ = btSilent(r) ? btSilentRuns_ + 1 : 0;
        if (r.status == 127 || btSilentRuns_ >= kBtSilentRuns) {
            btSilentRuns_ = 0;
            btSkipUntil_ = o_.nowMs() + kBtBackoffMs;
            ALOGW("Bluetooth: %s; not asked again for %d s",
                  r.status == 127 ? "bluetoothctl is not on this image" : "bluetoothd does not answer",
                  kBtBackoffMs / 1000);
        }
        return r;
    }

    bool btDaemonsUp() { return daemonsUp(o_); }

    // 1 powered, 0 off or no controller (or no daemons), -1 unknown (no bluetoothctl, no answer).
    int powered() {
        if (!btDaemonsUp()) return 0;
        const RunResult r = bt({"bluetoothctl", "show"}, kBtQuickMs);
        if (r.status == 127 || r.timedOut) return -1;
        const std::string t = plainText(r.out);
        if (t.find("No default controller") != std::string::npos) return 0;
        const std::map<std::string, std::string> f = fields(r.out);
        auto it = f.find("Powered");
        if (it == f.end()) return r.status == 0 ? 0 : -1;
        return it->second == "yes" ? 1 : 0;
    }

    // Fills name, cod, bonded and connected from info: 1 filled, 0 BlueZ does not know the device, -1 no
    // answer.
    int look(nanoplat::BtDevEntry& d) {
        const RunResult r = bt({"bluetoothctl", "info", d.address}, kBtQuickMs);
        if (r.status == 127 || r.timedOut) return -1;
        const std::map<std::string, std::string> f = fields(r.out);
        if (f.empty()) return 0;
        auto field = [&](const char* k) {
            auto it = f.find(k);
            return it == f.end() ? std::string() : it->second;
        };
        if (!field("Name").empty()) d.name = field("Name");
        else if (d.name.empty() || d.name == d.address) d.name = field("Alias");
        const std::string cls = field("Class");
        if (!cls.empty()) d.cod = (int)strtol(cls.c_str(), nullptr, 0);
        d.bonded = field("Paired") == "yes" || field("Bonded") == "yes";
        d.connected = field("Connected") == "yes";
        return 1;
    }
    bool info(nanoplat::BtDevEntry& d) { return look(d) == 1; }

    // 1 connected, 0 not (a device BlueZ no longer knows is not), -1 no answer.
    int connectedNow(const std::string& mac) {
        nanoplat::BtDevEntry d;
        d.address = mac;
        const int r = look(d);
        return r < 0 ? -1 : d.connected ? 1 : 0;
    }

    // connectedNow before something is asked of the device: -1 when there is no use in asking, for
    // Bluetooth is off (the daemons do not run) or bluetoothd left two looks in a row without an answer.
    int firstLook(const std::string& mac) {
        if (!btDaemonsUp()) return -1;
        int link = -1;
        for (int i = 0; i < kBtSilentRuns && link < 0; i++) link = connectedNow(mac);
        return link;
    }

    // Every paired device, each checked by info (an older bluetoothctl lists every device). *answered: false
    // when the list or a device's info got no answer.
    std::vector<nanoplat::BtDevEntry> paired(bool* answered = nullptr) {
        auto unanswered = [answered] { if (answered != nullptr) *answered = false; };
        RunResult r = bt({"bluetoothctl", "devices", "Paired"}, kBtQuickMs);
        if (r.status == 127 || r.timedOut) {
            unanswered();
            return {};
        }
        const std::string t = plainText(r.out);
        const bool filtered = r.status == 0 && t.find("Too many arguments") == std::string::npos &&
                              t.find("Invalid") == std::string::npos;
        if (!filtered)
            r = bt({"bluetoothctl", "paired-devices"}, kBtQuickMs);   // BlueZ before 5.65
        if (r.status == 127 || r.timedOut) unanswered();
        std::vector<nanoplat::BtDevEntry> out;
        for (nanoplat::BtDevEntry& d : deviceLines(r.out)) {
            const int known = look(d);
            if (known < 0) unanswered();
            // Paired by the filter, but info did not answer in time: its row stays, as not connected.
            if (known < 0 && filtered) d.bonded = true;
            else if (known != 1 || !d.bonded) continue;
            if (d.name.empty()) d.name = d.address;
            out.push_back(std::move(d));
        }
        return out;
    }

    std::vector<nanoplat::BtDevEntry> inquiry(int secs) {
        const RunResult s = bt({"bluetoothctl", "--timeout", std::to_string(secs), "scan", "on"}, (secs + 5) * 1000);
        if (s.status == 127) return {};
        const RunResult r = bt({"bluetoothctl", "devices"}, kBtQuickMs);
        std::vector<nanoplat::BtDevEntry> out;
        for (nanoplat::BtDevEntry& d : deviceLines(r.out)) {
            if ((int)out.size() >= kBtScanMax) break;
            (void)info(d);
            d.connected = false;
            if (d.name.empty()) d.name = d.address;
            out.push_back(std::move(d));
        }
        return out;
    }

    // BlueZ drops a device it found but did not pair TemporaryTimeout (30 s) after it last saw it,
    // and a pairing then fails at once ("not available"): a device chosen from a list older than
    // that is looked for again first.
    void lookAgain(const std::string& mac) {
        nanoplat::BtDevEntry known;
        known.address = mac;
        if (!info(known))
            (void)bt({"bluetoothctl", "--timeout", std::to_string(kBtRescanS), "scan", "on"}, (kBtRescanS + 5) * 1000);
    }

    // After a pairing: bonded (info), then trusted and connected.
    bool finishPair(const std::string& mac, bool timedOut) {
        nanoplat::BtDevEntry d;
        d.address = mac;
        const bool ok = info(d) && d.bonded;
        if (!ok) {
            ALOGW("Bluetooth pair %s failed%s", mac.c_str(), timedOut ? " (timed out)" : "");
            return false;
        }
        if (btFailed(bt({"bluetoothctl", "trust", mac}, kBtQuickMs))) ALOGW("Bluetooth trust %s failed", mac.c_str());
        if (btFailed(bt({"bluetoothctl", "connect", mac}, kBtConnectMs)))
            ALOGW("Bluetooth connect %s failed after pairing", mac.c_str());
        return true;
    }

    // Without the agent: no questions (the legacy screen's pairBt, and btWizPair with neither
    // questions nor a PIN when no agent runs).
    bool pair(const std::string& mac) {
        if (!actions::validMac(mac)) return false;
        lookAgain(mac);
        return pairWithoutAgent(mac);
    }
    bool pairWithoutAgent(const std::string& mac) {
        const RunResult r = bt({"bluetoothctl", "--agent", "NoInputNoOutput", "pair", mac}, kBtPairMs);
        return finishPair(mac, r.timedOut);
    }

    // Through the agent (after lookAgain): 1 paired, 0 not, -1 the agent did not take the command.
    int agentPair(const std::string& mac, const std::string& p) {
        const std::string mode = p == "--ask" ? "ask" : p.empty() ? "auto" : "pin";
        const unsigned long long seq = nextPairSeq(o_.prop(kPairCmd));
        std::string cmd = std::to_string(seq) + "\t" + mac + "\t" + mode;
        if (mode == "pin") cmd += "\t" + p;
        (void)o_.setProp(kPairResult, "");
        if (o_.setProp(kPairCmd, cmd.c_str()) != 0) {
            ALOGW("Bluetooth pair %s: could not write the pair command", mac.c_str());
            return -1;
        }
        const std::string tag = std::to_string(seq) + " ";
        const int limit = mode == "ask" ? kBtAskPairMs : kBtPairMs;
        bool taken = false;
        std::string result;
        for (int waited = 0; waited < limit && result.empty();) {
            o_.sleep(kPollStepMs);
            waited += kPollStepMs;
            const std::string r = o_.prop(kPairResult);
            if (r.compare(0, tag.size(), tag) == 0) {
                taken = true;
                if (r.substr(tag.size()) != "pairing") result = r.substr(tag.size());
            } else if (!taken && waited >= kBtAgentAckMs) {
                ALOGW("Bluetooth pair %s: the pairing agent did not answer", mac.c_str());
                return -1;
            }
        }
        if (result.empty()) {
            ALOGW("Bluetooth pair %s: no result in %d s; cancelled", mac.c_str(), limit / 1000);
            (void)o_.setProp(kPairReply, "cancel");   // as Back: the agent cancels the pairing
            return 0;
        }
        if (result != "ok") {
            ALOGW("Bluetooth pair %s failed: %s", mac.c_str(), result.c_str());
            return 0;
        }
        return finishPair(mac, false) ? 1 : 0;
    }

    bool btSimple(const char* verb, const std::string& mac, int timeoutMs) {
        if (!actions::validMac(mac)) return false;
        const RunResult r = bt({"bluetoothctl", verb, mac}, timeoutMs);
        if (btFailed(r)) ALOGW("Bluetooth %s %s failed", verb, mac.c_str());
        return !btFailed(r);
    }

    // The Internet probe (linkValidated): one at a time, on its own thread.
    struct Probe {
        std::mutex mu;
        std::thread worker;      // guarded by mu
        bool running = false;    // guarded by mu, and the fields below
        bool have = false;       // a result exists, for resultIp
        bool ok = false;
        std::string resultIp;
        long long startedAt = 0;   // o_.nowMs() when the latest probe started
        std::atomic<bool> stop{false};
    };

    // Nano's record of the networks seen connected (everConnected).
    struct Connected {
        std::mutex mu;
        bool loaded = false;           // guarded by mu, as hex
        std::set<std::string> hex;     // hexOf(ssid)
    };
    // The events of the latest join (startWatch).
    struct Watch {
        std::mutex mu;
        std::thread worker;            // guarded by mu
        std::atomic<bool> stop{false};
        WpaJoinTally tally;            // guarded by mu
    };

    Options o_;
    std::mutex mu_;
    long long btSkipUntil_ = 0;   // guarded by mu_
    int btSilentRuns_ = 0;        // guarded by mu_: the runs in a row that bluetoothd did not answer
    Probe probe_;
    std::mutex joinMu_;           // held by every join, and by forgetFailedJoin (review50)
    std::set<std::string> askedByName_;   // guarded by joinMu_: the SSIDs joined with scan_ssid
    Connected connected_;
    Watch watch_;
};

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// One number as sscanf's "%d" reads it at s[*i] (the wizard's field checks use it): blanks skipped,
// then an optional sign and decimal digits; *i moves past it. false when there are no digits. A value
// of nine digits or more stays at least 100000000, past every range here.
bool scanDecimal(const std::string& s, size_t* i, long* out) {
    size_t p = *i;
    while (p < s.size() && isspace((unsigned char)s[p])) p++;
    bool negative = false;
    if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
        negative = s[p] == '-';
        p++;
    }
    const size_t start = p;
    long n = 0;
    while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
        if (n < 100000000L) n = n * 10 + (s[p] - '0');
        p++;
    }
    if (p == start) return false;
    *out = negative ? -n : n;
    *i = p;
    return true;
}

// Four numbers of 0-255 joined by dots, read as the wizard's isIpv4 reads them (sscanf
// "%d.%d.%d.%d": blanks before each number, a sign and leading zeros taken); blanks around it too.
bool ipv4Parts(const std::string& text, unsigned v[4]) {
    const std::string s = trim(text);
    size_t i = 0;
    for (int part = 0; part < 4; part++) {
        if (part > 0) {
            if (i >= s.size() || s[i] != '.') return false;
            i++;
        }
        long n = -1;
        if (!scanDecimal(s, &i, &n) || n < 0 || n > 255) return false;
        v[part] = (unsigned)n;
    }
    return i == s.size();
}

// An IPv4 address written plainly ("192.168.1.10"), or "" when `text` is not one.
std::string ipv4Text(const std::string& text) {
    unsigned v[4];
    if (!ipv4Parts(text, v)) return std::string();
    char out[16];
    snprintf(out, sizeof(out), "%u.%u.%u.%u", v[0], v[1], v[2], v[3]);
    return out;
}

// A number of `lo` to `hi` (lo >= 0), read as the wizard's sscanf "%d" reads it (blanks, a sign), or -1.
long numberIn(const std::string& text, long lo, long hi) {
    const std::string s = trim(text);
    size_t i = 0;
    long n = -1;
    if (!scanDecimal(s, &i, &n) || i != s.size()) return -1;
    return n >= lo && n <= hi ? n : -1;
}

// The proxy field without its blanks, a leading "http://" (any case) and trailing '/'.
std::string proxyBare(const std::string& text) {
    std::string h = trim(text);
    if (h.size() >= 7) {
        std::string scheme = h.substr(0, 7);
        for (char& c : scheme) c = (char)tolower((unsigned char)c);
        if (scheme == "http://") h = h.substr(7);
    }
    while (!h.empty() && h.back() == '/') h.pop_back();
    return h;
}

// The proxy's host as the key keeps it: a host name or IPv4 address (letters, digits, '.', '-', '_'),
// or an IPv6 address in brackets; a leading "http://" and trailing '/' dropped. "" when not one.
std::string proxyHostText(const std::string& text) {
    const std::string h = proxyBare(text);
    if (h.empty() || h.size() > 253) return std::string();
    if (h.front() == '[') {
        if (h.size() < 4 || h.back() != ']') return std::string();
        for (size_t i = 1; i + 1 < h.size(); i++)
            if (!isxdigit((unsigned char)h[i]) && h[i] != ':' && h[i] != '.') return std::string();
        return h;
    }
    for (char c : h)
        if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_') return std::string();
    return h;
}

// The proxy as persist.thimsy.net.proxy keeps it ("host" or "host:port") from the wizard's host and
// port fields. The wizard takes free text for the host, so: a "host:port" typed there with the port
// field empty is split; a host Linux cannot use gives "" (no proxy for this network) and a port outside
// 1-65535 is left out (the Http seam's 8080), each logged, and the join goes on (PARITY.md PA-192).
std::string proxyText(const std::string& hostField, const std::string& portField) {
    std::string host = proxyHostText(hostField);
    std::string port = trim(portField);
    if (host.empty() && port.empty()) {
        const std::string bare = proxyBare(hostField);
        const size_t colon = bare.rfind(':');
        if (colon != std::string::npos && colon > 0) {
            host = proxyHostText(bare.substr(0, colon));
            port = bare.substr(colon + 1);
            if (numberIn(port, 1, 65535) < 0) host.clear();
        }
    }
    if (host.empty()) {
        // Not the text itself: it may hold a user name and password.
        ALOGW("Wi-Fi settings: the proxy is not a host name or host:port; this network gets no proxy");
        return std::string();
    }
    if (port.empty()) return host;
    const long p = numberIn(port, 1, 65535);
    if (p < 0) {
        ALOGW("Wi-Fi settings: the proxy port is not 1-65535; the default port");
        return host;
    }
    return host + ":" + std::to_string(p);
}

}  // namespace

std::string decodeWpaText(const std::string& s) { return wpa::decodeText(s); }

std::string hexOf(const std::string& s) { return wpa::hexOf(s); }

int securityOfFlags(const std::string& flags) { return nanowifi::securityOfFlags(flags); }

int securityOfKeyMgmt(const std::string& keyMgmt, bool hasWepKey) {
    std::string k = keyMgmt;
    for (char& c : k) c = (char)toupper((unsigned char)c);
    if (k.find("SAE") != std::string::npos) return 3;
    if (k.find("OWE") != std::string::npos) return 4;
    if (k.find("WPA") != std::string::npos || k.find("PSK") != std::string::npos) return 2;
    return hasWepKey ? 1 : 0;
}

int barsOfRssi(int rssi) { return nanowifi::barsOfRssi(rssi); }

std::unique_ptr<nanoplat::Network> create(Options options) {
    return std::unique_ptr<nanoplat::Network>(new LinuxNetwork(std::move(options)));
}

int prefixOfNetmask(const std::string& mask) {
    const std::string m = trim(mask);
    if (allDigits(m) && m.size() <= 2) {
        const int n = atoi(m.c_str());
        return n >= 1 && n <= 32 ? n : -1;
    }
    unsigned v[4];
    if (!ipv4Parts(m, v)) return -1;
    const uint32_t bits = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
    const uint32_t host = ~bits;
    if (bits == 0 || (host & (host + 1)) != 0) return -1;   // the ones must come first, then only zeros
    int n = 0;
    for (uint32_t b = bits; b != 0; b <<= 1) n++;
    return n;
}

bool settingsText(const nanoseam::wificonfig::IpConfig& ip, std::string* text, std::string* why) {
    std::string address, gateway, dns1, dns2, proxy, mtu;
    int prefix = -1;
    // An optional address: "" stays ""; one Linux cannot read is left out and logged (the wizard's
    // isIpv4 lets through only what ipv4Text reads, so this is a caller other than the wizard).
    auto optional = [](const std::string& in, const char* what, std::string* out) {
        out->clear();
        if (trim(in).empty()) return;
        *out = ipv4Text(in);
        if (out->empty()) ALOGW("Wi-Fi settings: the %s is not an IPv4 address; left out", what);
    };
    if (ip.staticIp) {
        // The one value refused: a static setting needs its address, and the wizard checks it too.
        address = ipv4Text(ip.address);
        if (address.empty()) {
            if (why) *why = "the IP address is not an IPv4 address";
            return false;
        }
        if (trim(ip.subnet).empty()) {
            // No subnet mask given: a /24 (guess: the common home network; gammaos-net's own default
            // is not known).
            prefix = 24;
        } else {
            prefix = prefixOfNetmask(ip.subnet);
            if (prefix < 0) {
                // The wizard checks the mask's form only (isIpv4): 255.255.255.1 passes it.
                ALOGW("Wi-Fi settings: the subnet mask is not a netmask; /24");
                prefix = 24;
            }
        }
        optional(ip.gateway, "default router", &gateway);
        optional(ip.dns1, "primary DNS server", &dns1);
        optional(ip.dns2, "secondary DNS server", &dns2);
    } else if (ip.manualDns && !trim(ip.dns1).empty()) {
        // As the firmware's command: manual DNS with an automatic address needs the primary server.
        optional(ip.dns1, "primary DNS server", &dns1);
        optional(ip.dns2, "secondary DNS server", &dns2);
    }
    if (ip.useProxy && !trim(ip.proxyHost).empty()) proxy = proxyText(ip.proxyHost, ip.proxyPort);
    if (ip.manualMtu && !trim(ip.mtu).empty()) {
        const long m = numberIn(ip.mtu, 576, 9000);
        if (m < 0) ALOGW("Wi-Fi settings: the MTU is not 576-9000; automatic");
        else mtu = std::to_string(m);
    }
    std::string t = "# The Internet Connection wizard's settings for this network (NET-WIFI); wpa-action applies them.\n";
    t += std::string("ip=") + (ip.staticIp ? "static" : "dhcp") + "\n";
    t += "address=" + address + "\n";
    t += "prefix=" + (prefix > 0 ? std::to_string(prefix) : std::string()) + "\n";
    t += "gateway=" + gateway + "\n";
    t += "dns1=" + dns1 + "\n";
    t += "dns2=" + dns2 + "\n";
    t += "proxy=" + proxy + "\n";
    t += "mtu=" + mtu + "\n";
    if (text) *text = t;
    return true;
}

bool joinWithConfig(nanoplat::Network& net, const std::string& ssid, int security, const std::string& key,
                    const nanoseam::wificonfig::IpConfig& ip) {
    LinuxNetwork* n = dynamic_cast<LinuxNetwork*>(&net);
    std::string text, why;
    if (n == nullptr || ssid.empty()) return false;
    if (!settingsText(ip, &text, &why)) {
        ALOGW("Wi-Fi settings refused: %s", why.c_str());
        return false;
    }
    return n->joinWithSettings(ssid, security, key, text);
}

bool probeInternet(const Options& options) {
    const Options o = withDefaults(options);
    return runProbe(o, nullptr);
}

bool probeAnswerOk(const std::string& head) {
    const std::vector<std::string> ls = lines(head);
    if (ls.empty() || ls[0].compare(0, 5, "HTTP/") != 0) return false;
    const size_t sp = ls[0].find(' ');
    if (sp == std::string::npos) return false;
    const int code = atoi(ls[0].c_str() + sp + 1);
    if (code == 204) return true;
    if (code != 200) return false;
    for (size_t i = 1; i < ls.size() && !ls[i].empty(); i++) {
        const size_t c = ls[i].find(':');
        if (c == std::string::npos) continue;
        std::string name = trim(ls[i].substr(0, c));
        for (char& ch : name) ch = (char)tolower((unsigned char)ch);
        if (name == "content-length") return trim(ls[i].substr(c + 1)) == "0";
    }
    return false;
}

bool btSetDiscoverable(int seconds, Options options) {
    const Options o = withDefaults(std::move(options));
    if (seconds < 0 || seconds > kBtDiscoverableMaxS) return false;
    if (!daemonsUp(o)) {
        ALOGI("Bluetooth discoverable %d: Bluetooth is off", seconds);
        return false;
    }
    auto ctl = [&o](const std::vector<std::string>& args) {
        std::vector<std::string> argv = {"bluetoothctl"};
        argv.insert(argv.end(), args.begin(), args.end());
        return !btFailed(o.run(argv, kBtQuickMs));
    };
    if (seconds == 0) return ctl({"discoverable", "off"});
    const bool ok = ctl({"pairable", "on"}) && ctl({"discoverable-timeout", std::to_string(seconds)}) &&
                    ctl({"discoverable", "on"});
    if (!ok) ALOGW("Bluetooth discoverable %d s failed", seconds);
    return ok;
}

bool btConfirmInbound(const std::string& mac, int variant, bool accept, Options options) {
    const Options o = withDefaults(std::move(options));
    if (!actions::validMac(mac)) return false;
    if (o.prop(kAgentReady) != "1") {
        ALOGW("Bluetooth %s: no pairing agent to %s the request", mac.c_str(), accept ? "accept" : "refuse");
        return false;
    }
    const std::string v = mac + (accept ? " accept" : " reject");
    if (o.setProp(kInboundReply, v.c_str()) != 0) return false;
    ALOGI("Bluetooth %s: registration request (variant %d) %s", mac.c_str(), variant, accept ? "accepted" : "refused");
    return true;
}

}  // namespace net
}  // namespace nanolinux
