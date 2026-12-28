// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The radio requests Nano sends now that root, not Nano, starts the network daemons (OA-27, OA-30;
// nonroot_nano_plan.md "New session verbs"; DECISIONS.md CU-W40-D14-7, CU-NET-WIFI-10):
//
//   wifi:on | wifi:off           D30net start | stop (wpa_supplicant, wpa_cli and udhcpc)
//   wifi:follow                  D30net follow: what runs in line with the wlan interfaces there now
//                                (the Wlan module's own, when one came or went)
//   wifi:apply:<iface>:<id>      wpa-action <iface> APPLY <id>: a saved network's settings now
//   bt:on | bt:off               D35bluetooth start | stop (D-Bus, bluetoothd, the pairing agent)
//
// The parsing, the checks and the answers are pure, so tests/radios_test.cpp checks them without a
// session; modules/Radios.cpp runs the scripts.
#pragma once

#include <string>
#include <vector>

namespace thimsy {
namespace session {
namespace radios {

constexpr const char* kNetScript = "/etc/init.d/deferred/D30net";
constexpr const char* kBtScript = "/etc/init.d/deferred/D35bluetooth";
constexpr const char* kWpaAction = "/usr/share/thimsy/net/wpa-action";
// D35bluetooth start's status when the device has no Bluetooth (device.json, the kernel, or no
// controller came up). Nano turns its switch back off on the answer error:none.
constexpr int kBtNoneStatus = 3;
// How long a script may run before the session ends it (D30net start waits for wpa_supplicant's
// socket and udhcpc; D35bluetooth start waits up to 5 s for the controller; APPLY may wait for
// udhcpc to end). Nano's own deadlines were 20 s and 30 s.
constexpr int kScriptMs = 30000;
// The Wi-Fi switch D30net follows, and Nano's first frame, after which rcD runs it.
constexpr const char* kWifiSwitchKey = "persist.thimsy.wifi.enabled";
constexpr const char* kFirstFrameKey = "sys.thimsy.nano.first_frame";

struct Job {
    enum class Kind { WifiOn, WifiOff, WifiFollow, WifiApply, BtOn, BtOff };
    Kind kind = Kind::WifiOn;
    std::string iface;   // WifiApply
    std::string id;      // WifiApply: the network's id_str, its SSID in lower-case hex
    bool operator==(const Job& o) const { return kind == o.kind && iface == o.iface && id == o.id; }
};

// A kernel interface name wpa-action takes: 1 to 15 of [A-Za-z0-9_.-], not starting with '.' or
// '-', never "." or "..".
bool validIface(const std::string& name);
// wpa-action's id: 1 to 64 lower-case hex digits (an SSID of up to 32 bytes).
bool validNetId(const std::string& id);
// "wlan0", "wlan1" ...: an interface D30net starts Wi-Fi on.
bool wifiName(const std::string& name);

// The job for a request: prefix is the claimed verb ("wifi:" or "bt:") and arg the text after it
// ("on", "off", "apply:wlan0:6869"). False with *err (the answer's text after "error:").
bool parse(const std::string& prefix, const std::string& arg, Job* job, std::string* err);

// The script's argv, its paths under root (the session's --root; "" on the device).
std::vector<std::string> argvFor(const Job& job, const std::string& root);

// The request's answer for a script that exited with code (-1: killed or it could not start),
// timedOut when the session ended it: "ok" or "error:<why>". bt:on's status 3 is "error:none".
std::string resultFor(const Job& job, int code, bool timedOut);

// "wifi:on", "wifi:apply:wlan0:6869" ...: the job as the log names it.
std::string describe(const Job& job);

}  // namespace radios
}  // namespace session
}  // namespace thimsy
