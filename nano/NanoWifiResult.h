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

#ifndef GAMMAOS_NANO_WIFI_RESULT_H
#define GAMMAOS_NANO_WIFI_RESULT_H

// How a Wi-Fi connect attempt ended, and what Nano tells the user about it. Pure (no Android, no
// Nano headers), so the same file serves both builds and its host test
// (test/unit/NanoWifiResult_test.cpp) needs nothing else.
//
// Android build: Nano starts a connect with `cmd wifi connect-network`, which only says the
// attempt began. The outcome is read afterwards: `cmd wifi status` says whether the link came up,
// and `dumpsys wifi` carries, for each saved network, the reason Android disabled it
// ("mNetworkSelectionDisableReason NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD" and the like) and
// whether it ever connected before. parseDump reads that one network's block, classify turns what
// was seen into a verdict, messageFor names it for the user, and the wiring in
// NanoMenuSettings.cpp (addAndConnectWifi, wifiAwaitOutcome) publishes it.
//
// Linux build (Thimsy Base): Wi-Fi runs on wpa_supplicant, which has no dump to read but reports
// the same causes as events; failFromWpaEvent maps those lines onto the same Fail values, so both
// builds show the same words. The Android-only parts are parseDump and the dumpsys wording.
//
// The rules the owner asked for (2026-12-08): a wrong password is said so, the password is asked
// for again with what was typed kept, a network that never connected is not left saved with a bad
// key, and nothing waits for ever when the system never reports.

#include <cstddef>
#include <cstdint>
#include <string>

namespace nanowifi {

// Why an attempt failed. The order is kept (the wiring stores it in an int).
enum class Fail : int {
    None = 0,
    WrongPassword,    // the access point refused the key (authentication failed)
    BadPassword,      // the key cannot be one: a WPA2 key is 8 to 63 characters (or 64 hex digits)
    NotFound,         // the network is not in range / the system could not find it
    AssocRejected,    // the access point refused the device (full, filtered, band or security mismatch)
    Dhcp,             // joined, but no address was handed out
    Timeout,          // nothing reported in time
    Unknown,          // any other reason Android gave
};

// The Android security numbers Nano uses (NanoMenu's WifiNetEntry::security).
constexpr int kSecOpen = 0, kSecWep = 1, kSecWpa2 = 2, kSecWpa3 = 3, kSecOwe = 4;

// The kinds a saved profile is kept by: Android has one for each name and kind, WPA2 and WPA3 in one, open
// and Enhanced Open in one. A network that changed its kind of security can so have two of one name.
inline int securityKind(int security) {
    return security == kSecWpa3 ? kSecWpa2 : security == kSecOwe ? kSecOpen : security;
}

// The security of a network from what a scan or the saved list calls it: Android's and wpa_supplicant's
// flags ("[WPA2-PSK-CCMP][ESS]"), `cmd wifi list-networks`' type ("wpa3-sae"). The strongest one named;
// a company network (EAP) counts as one with a password, never as open.
inline int securityOfFlags(const std::string& flags) {
    std::string f = flags;
    for (char& c : f) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    auto has = [&](const char* s) { return f.find(s) != std::string::npos; };
    if (has("SAE") || has("WPA3")) return kSecWpa3;
    if (has("OWE")) return kSecOwe;
    if (has("WPA") || has("PSK") || has("EAP")) return kSecWpa2;
    if (has("WEP")) return kSecWep;
    return kSecOpen;
}

// A signal in dBm as 0 to 4 bars, close to Android's own steps.
inline int barsOfRssi(int rssi) {
    if (rssi >= -55) return 4;
    if (rssi >= -66) return 3;
    if (rssi >= -77) return 2;
    if (rssi >= -88) return 1;
    return 0;
}

// Whether Nano's start may switch the radio on (Android; Linux's boot script follows the switch): only
// when Android's own record of the switch says on and Airplane Mode is off. AIRPLANE and WIFION are what
// `settings get global airplane_mode_on` and `wifi_on` printed: wifi_on is 0 when the player turned it
// off, 1 to 3 when on (2 and 3: with Airplane Mode's say in it), "null" when never set. One that could
// not be read ("") leaves the radio alone.
inline bool mayStartRadio(const std::string& airplane, const std::string& wifiOn) {
    const bool airplaneOff = airplane.compare(0, 1, "0") == 0 || airplane.compare(0, 4, "null") == 0;
    return airplaneOff && !wifiOn.empty() && wifiOn[0] >= '1' && wifiOn[0] <= '3';
}

// How long an attempt may take before the system is declared silent. A network that connected
// before is only disabled after three failed authentications (Android's
// config_wifiDisableReasonAuthenticationFailureThreshold), so it gets the longer wait; a new
// network is disabled at the first (config_wifiDisableReasonByWrongPasswordThreshold = 1).
constexpr int64_t kBudgetNewMs = 25000;
constexpr int64_t kBudgetKnownMs = 45000;
// The wizard's page never waits longer than this, whatever the watch does (a watch thread that
// never returns, a stuck shell command).
constexpr int64_t kPageHardLimitMs = 70000;

inline int64_t budgetMs(bool everConnected) { return everConnected ? kBudgetKnownMs : kBudgetNewMs; }
inline bool pageExpired(int64_t elapsedMs) { return elapsedMs >= kPageHardLimitMs; }

inline bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// A password that Android would refuse before it ever tried the network. WPA2: 8 to 63 characters,
// or exactly 64 hex digits (a raw key). WPA3 (SAE): 1 to 63 characters. Open, OWE and WEP take no
// check here (a WEP key is 5, 13, 16 or 29 characters or the hex forms, left to the system).
inline bool passwordRefused(int security, const std::string& pw) {
    if (security == kSecWpa2) {
        if (pw.size() >= 8 && pw.size() <= 63) return false;
        if (pw.size() == 64) {
            for (char c : pw) if (!isHexDigit(c)) return true;
            return false;
        }
        return true;
    }
    if (security == kSecWpa3) return pw.empty() || pw.size() > 63;
    return false;
}

// What `dumpsys wifi` says about one saved network.
struct NetBlock {
    bool found = false;           // the network has an entry
    Fail reason = Fail::None;     // why Android has it disabled right now (None: enabled)
    bool everConnected = false;   // it connected at least once before
};

inline Fail failFromReasonToken(const std::string& token) {
    auto has = [&](const char* s) { return token.find(s) != std::string::npos; };
    if (has("WRONG_PASSWORD") || has("WRONG_PSWD") || has("AUTHENTICATION_FAILURE")
        || has("AUTHENTICATION_NO_CREDENTIALS")) return Fail::WrongPassword;
    if (has("NETWORK_NOT_FOUND")) return Fail::NotFound;
    if (has("ASSOCIATION_REJECTION")) return Fail::AssocRejected;
    if (has("DHCP_FAILURE")) return Fail::Dhcp;
    return Fail::Unknown;
}

// True when the SSID text at POS (the "S" of `SSID: "`) starts a saved-network entry: its line
// reads `... ID: <digits> SSID: "..."`. Scan results and status lines carry the name too, but not
// that "ID: <n> " before it.
inline bool isEntryStart(const std::string& dump, size_t pos) {
    size_t ls = dump.rfind('\n', pos);
    ls = ls == std::string::npos ? 0 : ls + 1;
    const std::string head = dump.substr(ls, pos - ls);
    const size_t idp = head.rfind("ID: ");
    if (idp == std::string::npos) return false;
    const size_t k = idp + 4;
    return k < head.size() && head[k] >= '0' && head[k] <= '9';
}

// The block of the dump for network SSID: from `SSID: "name"` to the next network's `ID: n SSID:`.
// Only this network's own "mNetworkSelectionDisableReason" line counts. The per-reason counter
// rows ("NETWORK_SELECTION_DISABLED_X counter:1") are history, and the lines of the other networks
// are never read, so another network's failure cannot be taken for this one's. A dump lists a
// network more than once (the config store, the manager); the first copy with a reason wins, and
// a copy that says "hasEverConnected: true" marks the network as known.
inline NetBlock parseDump(const std::string& dump, const std::string& ssid) {
    NetBlock out;
    if (ssid.empty()) return out;
    const std::string q = "SSID: \"" + ssid + "\"";
    size_t p = dump.find(q);
    while (p != std::string::npos) {
        if (isEntryStart(dump, p)) {
            out.found = true;
            // The block ends where the next entry starts (at most 6000 characters on).
            size_t stop = dump.size();
            for (size_t n = dump.find("SSID: \"", p + q.size()); n != std::string::npos;
                 n = dump.find("SSID: \"", n + 1)) {
                if (isEntryStart(dump, n)) { stop = n; break; }
            }
            if (stop - p > 6000) stop = p + 6000;
            const std::string block = dump.substr(p, stop - p);
            if (block.find("hasEverConnected: true") != std::string::npos) out.everConnected = true;
            const std::string key = "mNetworkSelectionDisableReason ";
            size_t r = block.find(key);
            if (r != std::string::npos && out.reason == Fail::None) {
                r += key.size();
                size_t e = r;
                while (e < block.size() && block[e] != '\n' && block[e] != '\r' && block[e] != ' ') e++;
                const std::string token = block.substr(r, e - r);
                if (token.find("NETWORK_SELECTION_") != std::string::npos
                    && token.find("NETWORK_SELECTION_ENABLE") == std::string::npos) {
                    out.reason = failFromReasonToken(token);
                }
            }
        }
        p = dump.find(q, p + q.size());
    }
    return out;
}

// Everything one look at the attempt found.
struct Observation {
    bool connected = false;          // `cmd wifi status` names this network as joined
    NetBlock block;                  // its dump entry
    bool connectCmdFailed = false;   // `cmd wifi connect-network` said "Connection failed"
    int visible = -1;                // in the scan results: 1 yes, 0 no, -1 not looked at
    int64_t elapsedMs = 0;           // since the attempt began
};

struct Verdict {
    enum State { Waiting, Connected, Failed } state = Waiting;
    Fail fail = Fail::None;
};

// What the watch should do with this look. Connected wins over any stale reason. A reason Android
// gives ends the wait at once. When time runs out: not in the scan results means not found, a
// refused connect command means "could not connect", anything else is a timeout.
inline Verdict classify(const Observation& o) {
    Verdict v;
    if (o.connected) { v.state = Verdict::Connected; return v; }
    if (o.block.reason != Fail::None) { v.state = Verdict::Failed; v.fail = o.block.reason; return v; }
    if (o.elapsedMs >= budgetMs(o.block.everConnected)) {
        v.state = Verdict::Failed;
        v.fail = o.visible == 0 ? Fail::NotFound : (o.connectCmdFailed ? Fail::Unknown : Fail::Timeout);
    }
    return v;
}

// What to do with a network that failed. A network that never connected and was refused its key
// holds a key that is wrong for good: it is forgotten, so it is not left saved and disabled. One
// that connected before keeps its profile (only its key changed, and Android may take it back).
inline bool shouldForget(Fail f, bool everConnected) {
    return f == Fail::WrongPassword && !everConnected;
}

// Ask for the password again?
inline bool shouldReprompt(Fail f) { return f == Fail::WrongPassword || f == Fail::BadPassword; }

// The words (English; Nano passes them through trDyn). FORGOTTEN: the saved profile was removed.
inline const char* messageFor(Fail f, bool forgotten) {
    switch (f) {
        case Fail::None: return "Connected";
        case Fail::WrongPassword: return forgotten ? "Wrong password. The network was not saved." : "Wrong password";
        case Fail::BadPassword: return "The password must be 8 to 63 characters";
        case Fail::NotFound: return "Network not found";
        case Fail::AssocRejected: return "The network refused the connection";
        case Fail::Dhcp: return "The network gave no address";
        case Fail::Timeout: return "Connection timed out";
        case Fail::Unknown: return "Could not connect";
    }
    return "Could not connect";
}

// The wizard's second line under a failure: what to do next.
inline const char* nextStepFor(Fail f) {
    return shouldReprompt(f) ? "Press OK to enter the password again." : "Press OK to try again.";
}

// The number after " NAME=" in a wpa_supplicant event line, -1 when there is none.
inline int wpaEventNumber(const std::string& line, const char* name) {
    const std::string key = std::string(" ") + name + "=";
    const size_t p = line.find(key);
    if (p == std::string::npos) return -1;
    int v = -1;
    for (size_t i = p + key.size(); i < line.size() && line[i] >= '0' && line[i] <= '9' && v < 100000; i++)
        v = (v < 0 ? 0 : v) * 10 + (line[i] - '0');
    return v;
}

// Whether a "CTRL-EVENT-AUTH-REJECT <bssid> auth_type=T auth_transaction=N status_code=S" line proves a
// wrong key. Open, WPA2 and OWE networks authenticate without one (auth_type=0), so there the access
// point turned the device away: an address filter (status 1), no room (17). WPA3 (auth_type=3) tries the
// key in its second step only; WEP's shared key (auth_type=1) fails with status 15. A line without one of
// these numbers proves nothing: a wrong password forgets a new network.
inline bool authRejectProvesWrongKey(const std::string& line) {
    const int type = wpaEventNumber(line, "auth_type");
    const int status = wpaEventNumber(line, "status_code");
    if (type == 3) return wpaEventNumber(line, "auth_transaction") == 2 && status > 0 && status != 17;
    return type == 1 && status == 15;
}

// The Linux build: a wpa_supplicant control-interface event line to a Fail (None: not about a
// failure). wpa_supplicant disables a network temporarily after a failed key
// ("CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=".." auth_failures=1 duration=10 reason=WRONG_KEY");
// "CTRL-EVENT-AUTH-REJECT" (above) and "CTRL-EVENT-ASSOC-REJECT status_code=N" come from the access
// point; "CTRL-EVENT-NETWORK-NOT-FOUND" when a scan finds no such network.
inline Fail failFromWpaEvent(const std::string& line) {
    auto has = [&](const char* s) { return line.find(s) != std::string::npos; };
    if (has("CTRL-EVENT-SSID-TEMP-DISABLED")) {
        if (has("reason=WRONG_KEY") || has("reason=AUTH_FAILED")) return Fail::WrongPassword;
        if (has("reason=NO_IP")) return Fail::Dhcp;
        return Fail::Unknown;
    }
    if (has("CTRL-EVENT-NETWORK-NOT-FOUND")) return Fail::NotFound;
    if (has("CTRL-EVENT-ASSOC-REJECT")) return Fail::AssocRejected;
    if (has("CTRL-EVENT-AUTH-REJECT"))
        return authRejectProvesWrongKey(line) ? Fail::WrongPassword : Fail::AssocRejected;
    return Fail::None;
}

// Wireless Debugging (Developer Options): the switch may turn on only while a Wi-Fi network is
// joined, as Android's own switch does (WirelessDebuggingEnabler: no network, no write, a toast).
// Android's AdbDebuggingManager would write the setting back to 0 on its own otherwise, with no
// word. Turning it off is always allowed.
inline bool adbWifiToggleAllowed(bool turningOn, bool wifiConnected) { return !turningOn || wifiConnected; }

}  // namespace nanowifi

#endif  // GAMMAOS_NANO_WIFI_RESULT_H
