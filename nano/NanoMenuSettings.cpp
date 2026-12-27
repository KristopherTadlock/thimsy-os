/*
 * Copyright (C) 2026 GammaOS
 *
 * Settings column: pseudo-system on the XMB column bar that hosts
 * Wi-Fi + Bluetooth configuration screens.
 *
 * gammaos-nano runs as root (see gammaos-nano.rc) so `cmd wifi` /
 * `cmd bluetooth_manager` / `dumpsys bluetooth_manager` accept the
 * caller uid check directly. All network calls below go through
 * runCmd() which is a thin popen() wrapper -- no shell proxy, no
 * init property triggers, no result files.
 *
 * Blocking calls (list-scan-results, dumpsys) must NOT run on the
 * render / input thread -- they can stall for hundreds of ms. The
 * screen-open paths push the initial refresh onto the existing
 * wifi/bt scan threads so the UI never freezes when opening
 * Settings -> Wi-Fi or Settings -> Bluetooth.
 */

#define LOG_TAG "GammaOSNano"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <fcntl.h>
#include <linux/input.h>   // BTN_* codes for the touch button hints
#include <unistd.h>
#include <utility>
#include <vector>
#include <sys/statvfs.h>

#include <log/log.h>
#include <cutils/properties.h>

#include <GLES2/gl2.h>

#include "NanoMenu.h"
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoMenuShaders.h"
#include "NanoPlatform.h"
#include "NanoRowFit.h"    // rowfit::shrink: a hint line no wider than the screen
#include "NanoWifiRadio.h"   // the radio just switched on, and the scan that waits for it
#include "NanoSysInfo.h"   // System Information's System Software lines
#include "platform/seams/DeviceInfo.h"   // System Information's system lines and storage places
#include "platform/seams/Debug.h"   // debugging credential rule (parity-14)
#include "platform/seams/WifiConfig.h"   // the wizard's static IP, DNS, proxy and MTU (NET-WIFI)

namespace android {

// Serialize framework shell-outs so the HUD poll thread and the
// XMB Settings threads don't pile up concurrent `cmd wifi` forks
// (each one briefly holds a WifiService binder reply slot). The firmware's
// Network::forgetFailedJoin takes it too (review50).
std::mutex& netHelperMutex() {
    static std::mutex m;
    return m;
}

// Thin popen() wrapper. gammaos-nano runs as root, so `cmd wifi` /
// `cmd bluetooth_manager` / `dumpsys bluetooth_manager` pass their
// Binder.getCallingUid() == ROOT_UID check and return real data.
// Redirects stderr into stdout so the few tools that log warnings
// on stderr (cmd wifi connect-network when the SSID is already
// saved) don't bleed onto the render thread's stderr fd.
std::string runCmdUnlocked(const std::string& cmdline, int timeoutSecs);

std::string runCmd(const std::string& cmdline, int timeoutSecs = 3) {
    std::lock_guard<std::mutex> lk(netHelperMutex());
    return runCmdUnlocked(cmdline, timeoutSecs);
}

// runCmd without the shared lock, for a helper that runs for minutes on its own worker (a pairing
// that waits on the user), which would otherwise stall every other helper call, render-path ones
// included, behind it.
std::string runCmdUnlocked(const std::string& cmdline, int timeoutSecs) {
    std::string result;
    result.reserve(4096);
    std::string full = cmdline;
    if (full.find("2>") == std::string::npos) full += " 2>&1";
    // Bound every command so a wedged service (e.g. a slow/hung `cmd wifi status` or `dumpsys wifi`
    // when system_server is busy) cannot block popen while the global netHelperMutex is held.
    // buildNetStatusBody() calls runCmd on the render/input thread, and an unbounded hang there (or
    // in a background runCmd that holds the mutex) stalls the render thread past nano's 8s watchdog
    // and SIGABRTs it. The default 3s keeps the worst-case render path (mutex wait + its two calls)
    // under the watchdog; toybox `timeout` sends SIGTERM then the child is reaped. Normal `cmd`/
    // `dumpsys` calls run <1s. BUT the `gammaos-net bt pair`/`connect`/`scan` helpers run on DETACHED
    // worker threads and BLOCK for the whole radio operation (a BT bond alone is 5-30s+, and every
    // gammaos-net call spends ~2-3s just starting app_process) - a 3s cap SIGTERMs them mid-bond, so
    // the pair returns no "OK" and the UI shows "could not be registered". Those callers pass an
    // explicit longer timeout; only the render-path callers rely on the 3s default.
    if (timeoutSecs < 1) timeoutSecs = 1;
    full = "timeout " + std::to_string(timeoutSecs) + " " + full;
    FILE* f = popen(full.c_str(), "r");
    if (!f) {
        ALOGE("NanoMenu runCmd popen failed for '%s': %s",
              full.c_str(), strerror(errno));
        return result;
    }
    char buf[4096];
    const size_t kMax = 256 * 1024;
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        result.append(buf, n);
        if (result.size() > kMax) break;
    }
    (void)pclose(f);
    return result;
}

// Is the resident NanoNetBridge live? (published at least one generation, and not disabled).
bool nanoNetBridgeUp() {
    if (!property_get_bool("persist.gammaos.net_bridge", true)) return false;
    return property_get_int32("sys.gammaos.nano.net_generation", 0) > 0
        || property_get_int32("sys.gammaos.nano.bt_generation", 0) > 0
        || property_get_int32("sys.gammaos.nano.wifi_generation", 0) > 0;
}

// Send a command to NanoNetBridge (system_server) via sys.gammaos.nano.net_cmd =
// "<seq>|<verb>|<arg>". The bridge polls the prop, dedups by strictly-increasing seq, and
// drives the live WifiManager/BluetoothAdapter; results come back through the published
// state/list files. Returns true if the bridge is live and the command was sent, so callers can
// fall back to the legacy cmd/gammaos-net path when it is not.
bool nanoNetBridgeCmd(const char* verb, const std::string& arg) {
    if (!nanoNetBridgeUp()) return false;
    static std::atomic<long long> sLast{0};
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    long long prev = sLast.load(), seq;
    do seq = (ms > prev) ? ms : prev + 1;   // strictly increasing, survives ms collisions and threads
    while (!sLast.compare_exchange_weak(prev, seq));
    std::string v = std::to_string(seq) + "|" + verb;
    if (!arg.empty()) { v += "|"; v += arg; }
    return property_set("sys.gammaos.nano.net_cmd", v.c_str()) == 0;
}

// POSIX single-quote wrap with escape for embedded single quotes.
// Used for SSID / password values that may contain shell metacharacters.
std::string shellQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out += '\'';
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += '\'';
    return out;
}

namespace {

int rssiToBars(int rssi) {
    if (rssi >= -55) return 4;
    if (rssi >= -66) return 3;
    if (rssi >= -77) return 2;
    if (rssi >= -88) return 1;
    return 0;
}

// Merge saved + scan results, dedup by SSID.
//
// `cmd wifi list-networks` emits one line per auth type a saved profile
// supports, so a single saved network that advertises WPA2-PSK and
// WPA3-SAE transition mode appears twice. Scan results are per-BSSID,
// so a mesh / multi-AP network shows up once per radio. Both need to
// collapse down to one entry per SSID before rendering, otherwise the
// list is full of apparent duplicates.
std::vector<NanoMenu::WifiNetEntry> mergeWifiLists(
        std::vector<NanoMenu::WifiNetEntry> saved,
        std::vector<NanoMenu::WifiNetEntry> scanned,
        const std::string& connectedSsid) {
    // Dedup saved by SSID: keep the lowest network id (that's what
    // connect-saved will target) and upgrade the security tier if a
    // later entry advertises a stronger one (WPA3 > WPA2 > WEP).
    std::vector<NanoMenu::WifiNetEntry> savedDedup;
    for (auto& v : saved) {
        bool merged = false;
        for (auto& keep : savedDedup) {
            if (keep.ssid == v.ssid) {
                if (v.savedNetId >= 0
                        && (keep.savedNetId < 0 || v.savedNetId < keep.savedNetId)) {
                    keep.savedNetId = v.savedNetId;
                }
                if (v.security > keep.security) keep.security = v.security;
                merged = true;
                break;
            }
        }
        if (!merged) savedDedup.push_back(std::move(v));
    }

    // Dedup scanned by SSID: keep the strongest RSSI and prefer the
    // strongest security hint across the APs.
    std::vector<NanoMenu::WifiNetEntry> scannedDedup;
    for (auto& s : scanned) {
        if (s.ssid.empty()) continue;
        bool merged = false;
        for (auto& keep : scannedDedup) {
            if (keep.ssid == s.ssid) {
                if (s.rssi > keep.rssi) {
                    keep.rssi = s.rssi;
                    keep.bssid = s.bssid;
                }
                if (s.security > keep.security) keep.security = s.security;
                merged = true;
                break;
            }
        }
        if (!merged) scannedDedup.push_back(std::move(s));
    }

    // Cross-annotate: copy saved netId onto the in-range scan entry and mark
    // connected state. Keep the SCAN security (the AP's actually-advertised
    // capability) - do NOT upgrade it from the saved profile. A saved WPA2/WPA3
    // transition profile reports wpa3-sae even for a WPA2-only AP, and connecting
    // such an AP with the SAE token then fails to associate (the AP has no SAE).
    for (auto& s : scannedDedup) {
        for (auto& v : savedDedup) {
            if (v.ssid == s.ssid) {
                s.savedNetId = v.savedNetId;
                break;
            }
        }
        if (!connectedSsid.empty() && s.ssid == connectedSsid) s.connected = true;
    }
    // Append saved networks that weren't in scan results (shown as greyed).
    for (auto& v : savedDedup) {
        bool found = false;
        for (auto& s : scannedDedup) {
            if (s.ssid == v.ssid) { found = true; break; }
        }
        if (!found) {
            if (!connectedSsid.empty() && v.ssid == connectedSsid)
                v.connected = true;
            scannedDedup.push_back(std::move(v));
        }
    }
    // Sort: connected first, then saved, then by rssi desc.
    std::sort(scannedDedup.begin(), scannedDedup.end(),
              [](const NanoMenu::WifiNetEntry& a,
                 const NanoMenu::WifiNetEntry& b) {
        if (a.connected != b.connected) return a.connected;
        bool aSaved = a.savedNetId >= 0, bSaved = b.savedNetId >= 0;
        if (aSaved != bSaved) return aSaved;
        return a.rssi > b.rssi;
    });
    return scannedDedup;
}

// The platform's entries (nanoplat::Network, G7-net) as the screens keep them.
std::vector<NanoMenu::WifiNetEntry> toMenu(std::vector<nanoplat::WifiNetEntry> in) {
    std::vector<NanoMenu::WifiNetEntry> out;
    out.reserve(in.size());
    for (auto& n : in) {
        NanoMenu::WifiNetEntry e{};
        e.ssid = std::move(n.ssid);
        e.bssid = std::move(n.bssid);
        e.rssi = n.rssi;
        e.security = n.security;
        e.savedNetId = n.savedNetId;
        e.connected = n.connected;
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<NanoMenu::BtDevEntry> toMenu(std::vector<nanoplat::BtDevEntry> in) {
    std::vector<NanoMenu::BtDevEntry> out;
    out.reserve(in.size());
    for (auto& n : in) {
        NanoMenu::BtDevEntry d{};
        d.name = std::move(n.name);
        d.address = std::move(n.address);
        d.bonded = n.bonded;
        d.connected = n.connected;
        d.cod = n.cod;
        out.push_back(std::move(d));
    }
    return out;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// Settings column lifecycle
// ---------------------------------------------------------------------------

void NanoMenu::initSettingsItems() {
    mSettingsItems.clear();
    mSettingsItems.push_back({"Settings", 2});
    mSettingsSelectedIndex = 0;
    mSettingsTreeSelected = 0;
    mSettingsTreeScrollTop = 0;
    mSettingsEditNodeIdx = -1;
    mSettingsValuesDirty = false;
    buildSettingsTree();
}

// Settings is the leftmost XMB column, identified by sentinel index -2.
// Order is: -2 Settings | -1 Recently Played | 0..N-1 Systems.
bool NanoMenu::isOnSettingsColumn() const {
    return mXmbMode
        && mXmbSystemIndex == -2
        && !mSettingsItems.empty();
}

// ---------------------------------------------------------------------------
// Wi-Fi screen
// ---------------------------------------------------------------------------

void NanoMenu::openWifiScreen() {
    mMenuState = MENU_WIFI;
    mWifiEntrySelected = 0;
    mWifiScrollTop = 0;
    // Don't block here -- list-networks + list-scan-results + status can
    // take ~300 ms cold and would visibly freeze the XMB. The existing
    // scan thread does a refresh at the end of its cycle so we get a
    // populated list with a "Scanning..." status in the meantime.
    mWifiStatusMsg = trDyn("Loading...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 4000;
    mDisplayDirty = true;
    startWifiScanAsync();
}

void NanoMenu::closeWifiScreen() {
    mWifiManageActive = false;
    mWifiRepromptPending.store(false, std::memory_order_relaxed);
    if (mWifiScanThread.joinable()) {
        mWifiScanInProgress = false;
        mWifiScanThread.detach();
    }
    if (!mSettingsNavStack.empty()) {
        mMenuState = MENU_SETTINGS;
    } else {
        mMenuState = MENU_MAIN;
    }
    mDisplayDirty = true;
}

bool NanoMenu::refreshWifiList() {
    // Bridge path: NanoNetBridge (system_server) publishes the merged saved+scan list to
    // /data/system/nano_wifi_list.txt, so read it directly - no `cmd wifi` fork, no
    // free-form text parse. Falls through to the shell path when the bridge is absent
    // (full boot / not yet published) or disabled via persist.gammaos.net_bridge.
    if (property_get_bool("persist.gammaos.net_bridge", true)
            && property_get_int32("sys.gammaos.nano.wifi_generation", 0) > 0) {
        int fd = open("/data/system/nano_wifi_list.txt", O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            std::string buf;
            char tmp[4096];
            ssize_t n;
            while ((n = read(fd, tmp, sizeof(tmp))) > 0) buf.append(tmp, (size_t)n);
            close(fd);
            bool haveRadio = false, radioOn = false;
            std::vector<NanoMenu::WifiNetEntry> body;
            size_t p = 0;
            while (p < buf.size()) {
                size_t eol = buf.find('\n', p);
                if (eol == std::string::npos) eol = buf.size();
                std::string line = buf.substr(p, eol - p);
                p = eol + 1;
                if (line.empty()) continue;
                if (line[0] == '#') {
                    if (line.rfind("#radio=", 0) == 0) {
                        radioOn = (line.substr(7) == "1");
                        haveRadio = true;
                    }
                    continue;
                }
                // ssid|bssid|rssi|security|savedNetId|connected
                std::string fld[6];
                size_t q = 0;
                for (int fi = 0; fi < 6; fi++) {
                    size_t bar = line.find('|', q);
                    if (fi == 5 || bar == std::string::npos) { fld[fi] = line.substr(q); break; }
                    fld[fi] = line.substr(q, bar - q);
                    q = bar + 1;
                }
                NanoMenu::WifiNetEntry e{};
                e.ssid = fld[0];
                e.bssid = fld[1];
                e.rssi = atoi(fld[2].c_str());
                e.security = atoi(fld[3].c_str());
                e.savedNetId = atoi(fld[4].c_str());
                e.connected = (atoi(fld[5].c_str()) != 0);
                body.push_back(std::move(e));
            }
            if (haveRadio) {
                std::vector<NanoMenu::WifiNetEntry> merged;
                NanoMenu::WifiNetEntry toggle{};
                bool shownOn;
                { std::lock_guard<std::mutex> lk(mNetStateMutex); shownOn = wifiRadioShown(radioOn); }
                toggle.ssid = std::string(trDyn("Wi-Fi")) + ": "
                            + (shownOn ? trDyn("On") : trDyn("Off"));
                toggle.bssid = "__TOGGLE__";
                toggle.rssi = -127;
                toggle.security = 0;
                toggle.savedNetId = shownOn ? -3 : -4;
                toggle.connected = false;
                merged.push_back(std::move(toggle));
                for (auto& e : body) merged.push_back(std::move(e));
                {
                    std::lock_guard<std::mutex> lk(mWifiListMutex);
                    mWifiEntries.swap(merged);
                    mWifiListDirty = true;
                }
                if (mWifiEntrySelected >= (int)mWifiEntries.size()) {
                    mWifiEntrySelected = mWifiEntries.empty() ? 0
                                       : (int)mWifiEntries.size() - 1;
                }
                if (mWifiEntrySelected < 0) mWifiEntrySelected = 0;
                mDisplayDirty = true;
                return radioOn;
            }
        }
    }

    const nanoplat::Network::WifiRadio radio = nanoplat::get().net->wifiListRadio();
    bool radioOn = radio.on;
    // Cache the authoritative radio state for the net wizard's WS_APLIST empty-state
    // (which shows "Wi-Fi is off. Press <btn> to turn it on." and enables it on A/X).
    // refreshWifiList runs on the scan worker (it shells out), so this is off the render
    // thread; the painters + wizConfirm/wizRescan only read mWifiRadioOn under the mutex.
    // Re-synced on every scan/rescan/toggle, so it also catches a radio turned off
    // mid-wizard. A radio just switched is shown as asked until it has followed.
    bool shownOn;
    {
        std::lock_guard<std::mutex> lk(mNetStateMutex);
        shownOn = wifiRadioShown(radioOn);
        mWifiRadioOn = shownOn;
    }
    std::vector<NanoMenu::WifiNetEntry> merged;
    // Prepend a synthetic toggle row. Sentinel: savedNetId == kWifiToggleSentinel,
    // bssid == "__TOGGLE__". renderWifiScreen / handleWifiScreenSelect
    // detect it via bssid.
    {
        NanoMenu::WifiNetEntry toggle{};
        toggle.ssid = std::string(trDyn("Wi-Fi")) + ": " + (shownOn ? trDyn("On") : trDyn("Off"));
        toggle.bssid = "__TOGGLE__";
        toggle.rssi = -127;
        toggle.security = 0;
        toggle.savedNetId = shownOn ? -3 : -4; // both negative so it can't match a real id
        toggle.connected = false;
        merged.push_back(std::move(toggle));
    }
    if (radioOn) {
        nanoplat::Network::WifiLists lists = nanoplat::get().net->wifiLists();
        auto saved = toMenu(std::move(lists.saved));
        auto scanned = toMenu(std::move(lists.scanned));
        std::string connSsid = radio.connectedSsid;
        auto body = mergeWifiLists(std::move(saved), std::move(scanned), connSsid);
        for (auto& e : body) merged.push_back(std::move(e));
    }
    {
        std::lock_guard<std::mutex> lk(mWifiListMutex);
        mWifiEntries.swap(merged);
        mWifiListDirty = true;
    }
    if (mWifiEntrySelected >= (int)mWifiEntries.size()) {
        mWifiEntrySelected = mWifiEntries.empty() ? 0
                           : (int)mWifiEntries.size() - 1;
    }
    if (mWifiEntrySelected < 0) mWifiEntrySelected = 0;
    // Force the render pipeline to pick up the fresh list. Without this
    // the Wi-Fi screen keeps drawing stale entries (old "(Connected)"
    // marker, missing toggle-row state flip, etc.) until the next input
    // event happens to set mDisplayDirty.
    mDisplayDirty = true;
    return radioOn;
}

int NanoMenu::wifiRealApCount(bool inRange) {
    std::lock_guard<std::mutex> lk(mWifiListMutex);
    int n = 0;
    for (auto& e : mWifiEntries)
        if (e.bssid != "__TOGGLE__" && (!inRange || e.rssi > -127)) n++;   // -127: saved, not in the scan
    return n;
}

void NanoMenu::wifiScanThreadFunc() {
    // Show the saved/last-known list immediately so the UI doesn't
    // look empty during the scan window.
    bool radioOn = refreshWifiList();
    // Then kick a fresh scan on the wifi radio and wait briefly (3 seconds) for results
    // to land before re-reading the list (from the bridge when it is live). ScanPlan
    // (NanoWifiRadio.h) says when to scan, how long to wait and when to stop.
    //
    // A radio that was only just switched on cannot scan yet: the plan looks every second
    // until it is on and scans then.
    //
    // First-boot resilience. On a fresh wipe the Wi-Fi firmware/driver takes far
    // longer than one scan window to return results (the first boot is saturated by
    // the package scan + dexopt), so the single early scan above comes back empty and
    // the setup wizard would strand the user on an empty AP list. Keep rescanning
    // until real networks appear, bounded, but only while the radio is on and nothing
    // has been found yet. Re-read list-scan-results every pass (cheap - it also picks
    // up the framework's own periodic connectivity scans) and re-issue start-scan every
    // few passes (spaced so the WifiManager scan throttle does not reject them). On a
    // normal boot the first scan already returned results so this whole block is a
    // no-op. Device-verified: the driver becomes ready on the SAME boot (no reboot),
    // just several tens of seconds in. The list populates live while the user is on the
    // AP list because it reads mWifiEntries, which each pass refreshes.
    nanowifi::ScanPlan plan;
    while (mWifiScanInProgress) {
        const nanowifi::ScanPlan::Step step = plan.next(radioOn, wifiRadioAwaited(), wifiRealApCount());
        if (step.done) break;
        if (step.scan) nanoplat::get().net->startWifiScan();
        for (int i = 0; i < step.tenths && mWifiScanInProgress; i++) {
            usleep(100 * 1000);
        }
        if (mWifiScanInProgress) radioOn = refreshWifiList();
    }
    mWifiScanInProgress = false;
    mWifiLastScanMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
}

void NanoMenu::startWifiScanAsync() {
    if (mWifiScanInProgress) return;
    if (mWifiScanThread.joinable()) mWifiScanThread.detach();
    mWifiScanInProgress = true;
    mWifiStatusMsg = trDyn("Scanning...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 4000;
    mWifiScanThread = std::thread([this]() { wifiScanThreadFunc(); });
}

void NanoMenu::connectToSavedWifi(int savedNetId, bool wizard) {
    // AOSP Android 14's `cmd wifi` has no "connect to saved network by
    // ID" subcommand. Kicking a scan and hoping auto-join picks the
    // right network doesn't actually switch between two saved networks
    // that are both in range -- the supplicant stays glued to whichever
    // one it's already associated with. We call our own helper which
    // drives WifiManager.connect(netId, ActionListener) directly, which
    // is what Settings' NetworkProviderSettings does.
    //
    // gammaos-net waits up to 35s for the actual SSID transition, so
    // dispatch it to a detached thread. Running it on the input thread
    // froze the UI until the switch completed, making it look like the
    // action had no effect. The status message sticks around for the
    // same 35s so it remains visible throughout the full
    // disconnect-scan-connect-maybe-retry cycle (cross-band switches
    // on congested 5 GHz need 20-25s end-to-end).
    //
    // The outcome is published (wifiAttemptPublish): the Wi-Fi list says why a switch failed (a
    // saved key that was refused, a network out of range), and the wizard's Save page shows it.
    const int gen = wifiAttemptBegin(std::string(), nanowifi::kSecWpa2, wizard);
    mWifiStatusMsg = trDyn("Connecting...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 35000;
    mDisplayDirty = true;
    std::thread([this, savedNetId, gen]() {
        if (!wifiConnectReady(gen)) return;
        // The saved network's name and security, to read why it failed.
        std::string ssid;
        int security = nanowifi::kSecWpa2;
        for (const auto& e : nanoplat::get().net->wifiLists().saved) {
            if (e.savedNetId == savedNetId) { ssid = e.ssid; security = e.security; break; }
        }
        {   // the outcome names the network (the Wi-Fi list's message and password prompt)
            std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
            if (mWifiAttemptGen.load() == gen) { mWifiAttemptSsid = ssid; mWifiAttemptSecurity = security; }
        }
        bool ok = nanoplat::get().net->connectSavedWifi(savedNetId);
        // Stop showing "Connecting..." the moment the helper returns.
        // Without this the HUD ran out the full 35s budget regardless
        // of how fast the real switch landed, so the UI looked frozen
        // long after the switch had already completed.
        if (ok) {
            wifiAttemptPublish(gen, true, nanowifi::Fail::None, false);
        } else if (ssid.empty()) {
            wifiAttemptPublish(gen, false, nanowifi::Fail::Unknown, false);
        } else {
            // One look at why (the helper already waited its 30 s): the saved key refused, the
            // network out of range, or nothing heard.
            wifiAwaitOutcome(gen, ssid, security, true, nullptr, true, /*keepProfile=*/true);
        }
        // Rebuild the list immediately so the connected marker and
        // selection land before the follow-up scan fires. refreshWifiList
        // sets mDisplayDirty, so the frame updates on the next tick.
        refreshWifiList();
        // Kick a scan for fresh RSSI / new networks in the background.
        startWifiScanAsync();
    }).detach();
}

// The SSID has a saved Wi-Fi profile now that has connected before (read before a connect: a wrong key
// then never forgets it). A saved network that never connected (an earlier try timed out) is not kept,
// so it is never left saved with a bad key (wifipw-4). The platform's record (Network::wifiNetState).
static bool wifiSavedNow(const std::string& ssid) {
    const nanowifi::NetBlock b = nanoplat::get().net->wifiNetState(ssid);
    return b.found && b.everConnected;
}

void NanoMenu::addAndConnectWifi(const std::string& ssid, int security,
                                 const std::string& password, bool force, bool wizard) {
    const int gen = wifiAttemptBegin(ssid, security, wizard);
    // A key the platform would refuse before it ever tried the network (a WPA2 key under 8
    // characters; review50: Network::wifiRefusesKey) is said at once, and the password asked for
    // again, instead of a connect that can only fail.
    if (nanoplat::get().net->wifiRefusesKey(security, password)) {
        wifiAttemptPublish(gen, false, nanowifi::Fail::BadPassword, false);
        return;
    }
    mWifiStatusMsg = trDyn("Connecting...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 22000;
    mDisplayDirty = true;
    std::thread([this, ssid, security, password, force, gen]() {
        if (!wifiConnectReady(gen)) return;   // before the saved networks are read
        // review50: a network saved before this attempt (Change Password, a re-entered key) keeps its
        // profile when the new key is refused: Android resets "ever connected" with the new key, so
        // the classifier alone would forget a network joined for months, with its settings.
        const bool wasSaved = wifiSavedNow(ssid);
        // The platform saves the network and starts the connect (Network::joinWifi; it leaves a
        // working link to this network alone unless force, an explicit "Change Password").
        const bool cmdFailed = nanoplat::get().net->joinWifi(ssid, security, password, force);
        // Verify the association instead of firing a scan right away. A scan kicked
        // while the supplicant is still associating can abort the association on a
        // flaky driver - exactly the first-boot setup-wizard window - which left the
        // user "saved" but never actually connected (the wizard would still show
        // "Save completed" and offer the connectivity test). wifiAwaitOutcome polls the live
        // SSID and the platform's reason for the network; if nothing associated and no reason came
        // (a silent no-association), it starts the connect once more after 12 s - the flaky
        // first-boot case. Refresh from cached results at the end (no start-scan) so the
        // (Connected) marker updates without disturbing the link.
        std::function<void()> retry;
        if (!force) retry = [ssid, security, password]() {
            (void)nanoplat::get().net->joinWifi(ssid, security, password, false);
        };
        wifiAwaitOutcome(gen, ssid, security, cmdFailed, retry ? &retry : nullptr, false, wasSaved);
        refreshWifiList();
    }).detach();
}

// Apply the Internet Connection wizard's advanced settings (static IP, DNS, proxy, MTU) and join the
// network, through the WifiConfig seam (NET-WIFI): the firmware runs the `gammaos-net wifi configure`
// command this function built before (a WifiManager IpConfiguration, a ProxyInfo and the MTU, the
// things `cmd wifi connect-network` cannot express); Linux saves them for the SSID and wpa_cli's
// action script applies them. Used by the wizard's Save step when the user chose any manual setting.
void NanoMenu::connectWithWizardSettings() {
    nanoseam::wificonfig::IpConfig ip;
    ip.staticIp = mPs3WizIpMode == "Manual";
    ip.address = mPs3WizIpAddr;
    ip.subnet = mPs3WizSubnet;
    ip.gateway = mPs3WizRouter;
    ip.manualDns = mPs3WizDnsMode == "Manual";
    ip.dns1 = mPs3WizPdns;
    ip.dns2 = mPs3WizSdns;
    ip.useProxy = mPs3WizProxyMode == "Use";
    ip.proxyHost = mPs3WizProxyAddr;
    ip.proxyPort = mPs3WizProxyPort;
    ip.manualMtu = mPs3WizMtuMode == "Manual";
    ip.mtu = mPs3WizMtu;
    const std::string ssid = mPs3WizSsid;
    const std::string key = mPs3WizKey;
    const int security = mPs3WizSecTok;
    mWifiStatusMsg = trDyn("Applying settings...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 20000;
    mDisplayDirty = true;
    // The same outcome as the plain connect (the wizard's Save page waits for it, nano-144
    // wifipw48): the platform applies the settings and associates; the look afterwards says
    // whether the network came up and, if not, why.
    const int gen = wifiAttemptBegin(ssid, security, true);
    if (nanoplat::get().net->wifiRefusesKey(security, key)) {
        wifiAttemptPublish(gen, false, nanowifi::Fail::BadPassword, false);
        return;
    }
    std::thread([this, ssid, security, key, ip, gen]() {
        if (!wifiConnectReady(gen)) return;
        const bool wasSaved = wifiSavedNow(ssid);   // review50: as addAndConnectWifi
        // static-IP apply + associate + DHCP (the firmware's command has its 30 s limit)
        (void)nanoseam::wificonfig::joinWifiWithConfig(ssid, security, key, ip);
        wifiAwaitOutcome(gen, ssid, security, false, nullptr, true, wasSaved);
        startWifiScanAsync();
    }).detach();
}

void NanoMenu::forgetWifiNetwork(int savedNetId) {
    if (savedNetId < 0) { startWifiScanAsync(); return; }
    nanoplat::get().actions->forgetWifiNetwork(savedNetId);
    // Refresh on the scan thread so we don't block the caller.
    startWifiScanAsync();
}

bool NanoMenu::wifiRadioEnabled() {
    return nanoplat::get().net->wifiRadioEnabled();
}

static int64_t wifiSteadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool NanoMenu::wifiRadioShown(bool reported) {
    const int want = mWifiWant.load();
    if (want >= 0 && reported == (want == 1)) mWifiWantUntilMs = 0;   // it has followed
    return nanowifi::radioShown(reported, want, wifiSteadyMs(), mWifiWantUntilMs.load());
}

bool NanoMenu::wifiRadioAwaited() {
    return mWifiWant.load() == 1 && nanowifi::radioPending(1, wifiSteadyMs(), mWifiWantUntilMs.load());
}

// A connect sent before the radio is on can only fail (Linux: no wpa_supplicant yet; Android: Wi-Fi
// still disabled), and the saved networks cannot be read, so a refused key would forget a good profile.
// The attempt's time starts when the wait is over.
bool NanoMenu::wifiConnectReady(int gen) {
    const auto current = [this, gen] { return mWifiAttemptGen.load() == gen; };
    if (!nanowifi::waitForRadio([this] { return wifiRadioAwaited(); },
                                [] { return nanoplat::get().net->wifiRadioEnabled(); }, current,
                                [](int ms) { usleep(ms * 1000); })) return true;
    std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
    if (!current()) return false;
    mWifiAttemptStartMs.store(wifiSteadyMs());
    return true;
}

void NanoMenu::toggleWifiRadio(bool on, bool scan) {
    // Before the switch, so that no look in between shows the old state again.
    {
        std::lock_guard<std::mutex> lk(mNetStateMutex);
        mWifiWant = on ? 1 : 0;
        mWifiWantUntilMs = wifiSteadyMs() + nanowifi::kRadioHoldMs;
        mWifiRadioOn = on;
    }
    nanoplat::get().actions->setWifiEnabled(on);
    mWifiStatusMsg = trDyn(on ? "Enabling Wi-Fi..." : "Disabling Wi-Fi...");
    mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 2000;
    if (on && scan) startWifiScanAsync();
}

void NanoMenu::handleWifiScreenUp() {
    if (mWifiEntries.empty()) return;
    if (mWifiEntrySelected > 0) mWifiEntrySelected--;
    mDisplayDirty = true;
}

void NanoMenu::handleWifiScreenDown() {
    if (mWifiEntries.empty()) return;
    if (mWifiEntrySelected + 1 < (int)mWifiEntries.size()) mWifiEntrySelected++;
    mDisplayDirty = true;
}

void NanoMenu::handleWifiScreenX() {
    if (mWifiManageActive) return;   // manage overlay owns input
    startWifiScanAsync();
}

void NanoMenu::handleWifiScreenSelect() {
    WifiNetEntry e;
    {
        std::lock_guard<std::mutex> lk(mWifiListMutex);
        if (mWifiEntries.empty()) return;
        if (mWifiEntrySelected < 0
                || mWifiEntrySelected >= (int)mWifiEntries.size()) return;
        e = mWifiEntries[mWifiEntrySelected];
    }
    if (e.bssid == "__TOGGLE__") {
        // savedNetId of -3 means the row currently shows "On" so we turn it off;
        // -4 means currently off so we turn it on.
        bool turningOn = (e.savedNetId == -4);
        toggleWifiRadio(turningOn);
        return;
    }
    if (e.savedNetId >= 0) {
        // During the first-run setup wizard, keep the simple reconnect (its input
        // routes through handleSetup*, which cannot drive the manage overlay).
        if (mSetupWizardActive) { connectToSavedWifi(e.savedNetId); return; }
        // Saved network (connected or not): open the manage dialog so the user
        // can Connect / Change Password / Forget. This replaces the old "reconnect
        // with the saved key" behaviour, which had no way to correct a wrong saved
        // password -- the framework just silently retried the bad key. See
        // wifiAwaitOutcome for the wrong-password surfacing.
        openWifiManage(e);
        return;
    }
    if (e.connected) {
        // Connected but not in the saved list (rare transient during a fresh
        // association) -- nothing to manage yet.
        mWifiStatusMsg = trDyn("Already connected");
        mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count() + 2000;
        return;
    }
    if (e.security == 0 || e.security == 4) {
        // Open / OWE net: connect directly.
        addAndConnectWifi(e.ssid, e.security, "");
        return;
    }
    // Secure unsaved net: prompt for password.
    mWifiPendingSsid = e.ssid;
    mWifiPendingSecurity = e.security;
    char promptBuf[192];
    snprintf(promptBuf, sizeof(promptBuf), trDyn("Wi-Fi password for \"%s\""), e.ssid.c_str());
    std::string prompt = promptBuf;
    openOskForPassword(prompt,
        [this](const std::string& pw) {
            if (pw.empty()) {
                mWifiStatusMsg = trDyn("Cancelled");
                mWifiStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count() + 2000;
                return;
            }
            addAndConnectWifi(mWifiPendingSsid, mWifiPendingSecurity, pw);
        });
    // Show the Wi-Fi key in the clear: a mistyped/stray character is invisible
    // behind mask dots and produces a "wrong password" that looks like a failure.
    // (mOskPasswordMode stays true so the field keeps password semantics -- no
    // search results -- it just is not visually masked.)
    mOskPlaintext = true;
}

void NanoMenu::handleWifiScreenY() {
    if (mWifiManageActive) return;   // manage overlay owns input
    WifiNetEntry e;
    {
        std::lock_guard<std::mutex> lk(mWifiListMutex);
        if (mWifiEntries.empty()
                || mWifiEntrySelected < 0
                || mWifiEntrySelected >= (int)mWifiEntries.size()) return;
        e = mWifiEntries[mWifiEntrySelected];
    }
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (e.bssid == "__TOGGLE__") return;
    if (e.savedNetId >= 0) {
        // forget-network removes the saved config (and disconnects if it is the
        // currently associated network), then a rescan repopulates the list.
        forgetWifiNetwork(e.savedNetId);
        mWifiStatusMsg = trDyn(e.connected ? "Disconnected and removed" : "Removed saved network");
    } else {
        mWifiStatusMsg = trDyn("Network is not saved");
    }
    mWifiStatusMsgUntilMs = nowMs + 2500;
    mDisplayDirty = true;
}

// ---------------------------------------------------------------------------
// Wi-Fi manage dialog (saved-network Connect / Change Password / Forget)
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// The outcome of a connect attempt (NanoWifiResult.h)
// ---------------------------------------------------------------------------

// Start an attempt: the latest one is the only one whose outcome counts, and anything left from
// the one before (a password prompt still armed, a result not yet shown) goes.
int NanoMenu::wifiAttemptBegin(const std::string& ssid, int security, bool wizard) {
    std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
    mWifiAttemptSsid = ssid;
    mWifiAttemptSecurity = security;
    mWifiAttemptWizard = wizard;
    mWifiAttemptForgotten = false;
    mWifiAttemptFail = nanowifi::Fail::None;
    mWifiAttemptState.store(WAS_PENDING);
    mWifiAttemptFresh.store(false);
    mWifiRepromptPending.store(false);
    mWifiAttemptStartMs.store(wifiSteadyMs());
    const int gen = mWifiAttemptGen.load() + 1;
    mWifiAttemptGen.store(gen);
    return gen;
}

void NanoMenu::wifiAttemptPublish(int gen, bool connected, nanowifi::Fail fail, bool forgotten) {
    {
        std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
        if (mWifiAttemptGen.load() != gen) return;   // a newer attempt began: this one is history
        mWifiAttemptFail = fail;
        mWifiAttemptForgotten = forgotten;
        mWifiAttemptState.store(connected ? WAS_CONNECTED : WAS_FAILED);
    }
    mWifiAttemptFresh.store(true);
    mDisplayDirty = true;
}

// The Wi-Fi list takes a finished attempt's outcome here, on the input thread (the worker never
// touches the list's message or the password prompt itself). The wizard's Save page draws its own
// outcome, so an attempt that began there is left to it.
void NanoMenu::wifiAttemptApply() {
    if (!mWifiAttemptFresh.load(std::memory_order_relaxed)) return;
    if (!mWifiAttemptFresh.exchange(false)) return;
    std::string ssid;
    int security, state;
    bool wizard, forgotten;
    nanowifi::Fail fail;
    {
        std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
        ssid = mWifiAttemptSsid;
        security = mWifiAttemptSecurity;
        wizard = mWifiAttemptWizard;
        forgotten = mWifiAttemptForgotten;
        fail = mWifiAttemptFail;
        state = mWifiAttemptState.load();
    }
    if (wizard) return;
    if (state == WAS_CONNECTED) {
        mWifiStatusMsg.clear();   // "Connecting..." is over
        mWifiStatusMsgUntilMs = 0;
        mDisplayDirty = true;
        return;
    }
    if (state != WAS_FAILED) return;
    std::string msg = trDyn(nanowifi::messageFor(fail, forgotten));
    if (!forgotten && !ssid.empty()) msg += ": " + ssid;
    mWifiStatusMsg = msg;
    mWifiStatusMsgUntilMs = wifiSteadyMs() + 9000;
    // Ask for the password again, with the network's name kept, when the list is what the user is
    // looking at (a prompt armed for later would pop up out of nowhere).
    if (nanowifi::shouldReprompt(fail) && mMenuState == MENU_WIFI && !ssid.empty()) {
        mWifiRepromptSsid = ssid;
        mWifiRepromptSecurity = security;
        mWifiRepromptPending.store(true);
    }
    mDisplayDirty = true;
}

int NanoMenu::wifiAttemptView(nanowifi::Fail* fail, bool* forgotten, std::string* ssid) {
    std::lock_guard<std::mutex> lk(mWifiAttemptMutex);
    if (fail) *fail = mWifiAttemptFail;
    if (forgotten) *forgotten = mWifiAttemptForgotten;
    if (ssid) *ssid = mWifiAttemptSsid;
    return mWifiAttemptState.load();
}

// Look at the attempt until it connects, fails or runs out of time, and publish how it ended.
// Once a second: the platform's connected network (is the link up on this network) and its record
// of the network (Network::wifiNetState: why it is disabled). Android decides a wrong key at once for
// a network that never connected, and after three failures for one that did, so the wait is longer
// for that one (nanowifi::budgetMs). At the end of the wait the scan results say whether the network was ever
// in range. A network that never connected and was refused its key is forgotten, so no bad key is
// left saved. FINALLOOK: one look, then a verdict whatever it finds (the helper already waited).
void NanoMenu::wifiAwaitOutcome(int gen, const std::string& ssid, int /*security*/, bool connectCmdFailed,
                                const std::function<void()>* retry, bool finalLook, bool keepProfile) {
    using nanowifi::Fail;
    bool retried = retry == nullptr || !*retry;
    const int64_t lookStartMs = wifiSteadyMs();
    for (;;) {
        if (mWifiAttemptGen.load() != gen) return;   // a newer attempt took over: nothing to say
        const int64_t elapsed = wifiSteadyMs() - mWifiAttemptStartMs.load();
        nanowifi::Observation o;
        o.connectCmdFailed = connectCmdFailed;
        o.connected = nanoplat::get().net->wifiListRadio().connectedSsid == ssid;
        // review50: the platform reads its record without the shared helper lock
        // (Network::wifiNetState): a read that the render path's helper calls must not wait behind.
        if (!o.connected) o.block = nanoplat::get().net->wifiNetState(ssid);
        o.elapsedMs = elapsed;
        if (finalLook) {
            // The helper may return before Android has reported a refused key or finished a slow
            // association, so the verdict waits a short grace period (10 s) for the connection or
            // a reason; only then does the wait count as run out.
            o.elapsedMs = (wifiSteadyMs() - lookStartMs >= 10000)
                    ? std::max<int64_t>(elapsed, nanowifi::budgetMs(o.block.everConnected)) : 0;
        }
        if (!o.connected && o.block.reason == Fail::None
                && o.elapsedMs >= nanowifi::budgetMs(o.block.everConnected)) {
            const auto scanned = nanoplat::get().net->wifiLists().scanned;
            if (!scanned.empty()) {
                o.visible = 0;
                for (const auto& s : scanned) if (s.ssid == ssid) { o.visible = 1; break; }
            }
        }
        const nanowifi::Verdict v = nanowifi::classify(o);
        if (v.state == nanowifi::Verdict::Connected) {
            wifiAttemptPublish(gen, true, Fail::None, false);
            return;
        }
        if (v.state == nanowifi::Verdict::Failed) {
            bool forgotten = false;
            if (!keepProfile && o.block.found && nanowifi::shouldForget(v.fail, o.block.everConnected)) {
                for (const auto& e : nanoplat::get().net->wifiLists().saved) {
                    if (e.ssid != ssid || e.savedNetId < 0) continue;
                    // review50: the check and the forget under the lock the platform's joins take, so
                    // a newer attempt's connect cannot slip between them and lose its profile.
                    forgotten = nanoplat::get().net->forgetFailedJoin(
                            e.savedNetId, [this, gen] { return mWifiAttemptGen.load() == gen; });
                    if (!forgotten) return;   // a newer attempt took over: nothing to say
                    break;
                }
            }
            ALOGW("wifi connect to \"%s\" failed: %s%s", ssid.c_str(), nanowifi::messageFor(v.fail, false),
                  forgotten ? " (profile removed)" : "");
            wifiAttemptPublish(gen, false, v.fail, forgotten);
            return;
        }
        if (!retried && elapsed >= 12000) {   // a silent no-association: one more try
            retried = true;
            if (mWifiAttemptGen.load() != gen) return;   // never re-add an old key over a newer attempt's
            (*retry)();
        }
        usleep(1000 * 1000);
    }
}

// Joined to a Wi-Fi network: the cached state the status poll keeps, then one live look (the cache
// lags a connection made a moment ago).
bool NanoMenu::wifiConnectedNow() {
    {
        std::lock_guard<std::mutex> lk(mNetStateMutex);
        if (mWifiLevel == kWifiLevel_Connected) return true;
    }
    // review50: without the shared lock (a worker's gammaos-net connect holds it for up to 30 s, and
    // this runs on the input thread: the switch froze Nano), bounded to 2 s.
    return !nanoplat::get().net->wifiConnectedSsidNow().empty();
}

// Wireless Debugging may turn on only on a joined network. Android's own switch refuses the same
// way (WirelessDebuggingEnabler: a toast "Please connect to a Wi-Fi network", the switch back
// Off, nothing written), and AdbDebuggingManager would write the setting back to 0 on its own
// otherwise, with no word. So nothing is written here, the switch stays as it was, and the notice
// says why. Turning it off is always allowed.
bool NanoMenu::adbWifiRefused(const char* key, const std::string& val) {
    if (strcmp(key, "adb_wifi_enabled") != 0 || val != "1") return false;
    if (nanowifi::adbWifiToggleAllowed(true, wifiConnectedNow())) return false;
    showXmbMessage(trDyn("Please connect to a Wi-Fi network"), std::string(), 240);
    return true;
}

bool NanoMenu::debugCredentialGate(const char* key, const std::string& oldVal, const std::string& val,
                                   std::function<void()> apply) {
    const std::string k = key ? key : "";
    if (!nanodebug::isDebugKey(k)) return false;
    // passwordSet reads the platform's answer without waiting (Android: always true).
    switch (mDebugGate.commit(k, val, nanoseam::debug::passwordSet(), std::move(apply))) {
        case nanodebug::Gate::Commit::Write:
            debugTransferNotice(k, oldVal, val);
            return false;
        case nanodebug::Gate::Commit::Busy:
            showXmbMessage(trDyn("Setting the password..."), std::string(), 120);
            return true;
        case nanodebug::Gate::Commit::AskPassword:
            break;
    }
    // No confirm on toggling (as Android): only the credential is asked for. Setting it blocks
    // (Linux's session runs thimsy-ssh-passwd), so a worker does it and debugGateTick applies.
    openOskForPassword(trDyn("Set an SSH password for root"), [this](const std::string& pw) {
        if (!mDebugGate.submit(
                pw, [](std::function<void()> job) { std::thread(std::move(job)).detach(); },
                [](const std::string& p) { return nanoseam::debug::setPassword(p); },
                [this] { mDisplayDirty = true; }))
            showXmbMessage(trDyn("The password was not set; debugging stays off"), std::string(), 240);
        mDisplayDirty = true;
    });
    return true;
}

void NanoMenu::debugGateTick() {
    switch (mDebugGate.tick()) {
        case nanodebug::Gate::Tick::Applied:
            mDisplayDirty = true;
            break;
        case nanodebug::Gate::Tick::Failed:
            showXmbMessage(trDyn("The password was not set; debugging stays off"), std::string(), 240);
            break;
        case nanodebug::Gate::Tick::Idle:
        case nanodebug::Gate::Tick::Running:
            break;
    }
}

void NanoMenu::debugTransferNotice(const std::string& key, const std::string& oldVal,
                                   const std::string& newVal) {
    if (!nanodebug::stopsTransfer(key, oldVal, newVal, nanoplat::get().power->fileTransferActive())) return;
    showXmbMessage(trDyn("File transfer restarts: the copy in progress stops"), std::string(), 240);
}

void NanoMenu::openWifiManage(const WifiNetEntry& e) {
    mWifiManageActive     = true;
    mWifiManageSel        = 0;
    mWifiManageNetId      = e.savedNetId;
    mWifiManageSsid       = e.ssid;
    mWifiManageSecurity   = e.security;
    mWifiManageConnected  = e.connected;
    mWifiManageActions.clear();
    // Connect only makes sense when not already on this network.
    if (!e.connected) mWifiManageActions.push_back(WMA_CONNECT);
    // Change Password only for secure networks (open / OWE have no key).
    if (e.security != 0 && e.security != 4) mWifiManageActions.push_back(WMA_CHANGE_PW);
    mWifiManageActions.push_back(WMA_FORGET);
    mDisplayDirty = true;
    ps3Sfx(PS3_SFX_OPTION);            // XMB option chime (no-op on the DSi theme)
    ndsSfxPlay(NDS_SFX_SET_ENTER);     // DSi enter chime (no-op on the XMB theme)
}

void NanoMenu::wifiManageMove(int dir) {
    if (!mWifiManageActive || mWifiManageActions.empty()) return;
    int n = (int)mWifiManageActions.size();
    int next = mWifiManageSel + (dir < 0 ? -1 : 1);
    if (next < 0) next = 0;
    if (next > n - 1) next = n - 1;
    if (next != mWifiManageSel) {
        mWifiManageSel = next;
        ps3Sfx(PS3_SFX_CURSOR);
        ndsSfxPlay(NDS_SFX_SET_NAV);
        mDisplayDirty = true;
    }
}

void NanoMenu::wifiManageClose() {
    if (!mWifiManageActive) return;
    mWifiManageActive = false;
    ps3Sfx(PS3_SFX_BACK);
    ndsSfxPlay(NDS_SFX_SET_BACK);
    mDisplayDirty = true;
}

void NanoMenu::wifiManageActivate() {
    if (!mWifiManageActive || mWifiManageActions.empty()) return;
    if (mWifiManageSel < 0) mWifiManageSel = 0;
    if (mWifiManageSel >= (int)mWifiManageActions.size())
        mWifiManageSel = (int)mWifiManageActions.size() - 1;
    const int action   = mWifiManageActions[mWifiManageSel];
    const int netId    = mWifiManageNetId;
    const std::string  ssid = mWifiManageSsid;
    const int security = mWifiManageSecurity;
    const bool wasConnected = mWifiManageConnected;
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    ps3Sfx(PS3_SFX_OK);
    ndsSfxPlay(NDS_SFX_SET_ENTER);
    mWifiManageActive = false;   // close the overlay; each action drives its own HUD
    switch (action) {
    case WMA_CONNECT:
        if (netId >= 0) {
            connectToSavedWifi(netId);   // publishes how it ended (a refused saved key shows and re-prompts)
        }
        break;
    case WMA_CHANGE_PW: {
        mWifiPendingSsid     = ssid;
        mWifiPendingSecurity = security;
        char promptBuf[192];
        snprintf(promptBuf, sizeof(promptBuf), trDyn("New Wi-Fi password \"%s\""), ssid.c_str());
        std::string prompt = promptBuf;
        openOskForPassword(prompt, [this](const std::string& pw) {
            if (pw.empty()) {
                int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                mWifiStatusMsg = trDyn("Cancelled");
                mWifiStatusMsgUntilMs = t + 2000;
                return;
            }
            // connect-network overwrites the saved profile with the new key;
            // force=true so it applies even if we are still associated.
            addAndConnectWifi(mWifiPendingSsid, mWifiPendingSecurity, pw, true);
        });
        mOskPlaintext = true;   // show the key in the clear (see handleWifiScreenSelect)
        break; }
    case WMA_FORGET:
        if (netId >= 0) {
            forgetWifiNetwork(netId);
            mWifiStatusMsg = trDyn(wasConnected ? "Disconnected and removed"
                                                : "Removed saved network");
            mWifiStatusMsgUntilMs = now + 2500;
        }
        break;
    default:
        break;
    }
    mDisplayDirty = true;
}

// One network of a drag along the Wi-Fi list (the list scrolls to keep it in view); false at either end.
bool NanoMenu::wifiTouchStep(int dir) {
    if (mMenuState != MENU_WIFI || mWifiManageActive || mOskActive) return false;
    int count;
    { std::lock_guard<std::mutex> lk(mWifiListMutex); count = (int)mWifiEntries.size(); }
    const int s = mWifiEntrySelected + dir;
    if (s < 0 || s >= count) return false;
    mWifiEntrySelected = s;
    mDisplayDirty = true;
    return true;
}

// Themed overlay drawn on top of renderWifiScreen when the manage dialog is up.
void NanoMenu::renderWifiManage() {
    if (mWifiManageActions.empty()) return;
    setUiBlend();
    auto label = [&](int a) -> std::string {
        switch (a) {
        case WMA_CONNECT:    return trDyn("Connect");
        case WMA_CHANGE_PW:  return trDyn("Change Password");
        case WMA_FORGET:     return trDyn("Forget This Network");
        case WMA_DISCONNECT: return trDyn("Disconnect");
        }
        return "";
    };
    const int n = (int)mWifiManageActions.size();
    const bool touch = !mSetupWizardActive;
    auto touchRow = [this](const TouchRect& r, int i) {
        mTouch.tap(r, [this, i]() {
            if (!mWifiManageActive || i >= (int)mWifiManageActions.size()) return;
            mWifiManageSel = i;
            wifiManageActivate();
            mDisplayDirty = true;
        });
    };

    if (mNdsTheme) {
        // DSi glossy card, DS-256x192 mapped (mirrors renderNdsNetWizardBody chrome).
        float rx = 0, ry = 0, rw = (float)mWidth, rh = (float)mHeight;
        float scale = rh / 192.0f; if (256.0f * scale > rw + 0.5f) scale = rw / 256.0f;
        if (scale < 1e-4f) return;
        float offY = ry + (rh - 192.0f * scale) * 0.5f;
        float cx = rx + rw * 0.5f;
        auto Y = [&](float d){ return offY + d * scale; };
        auto S = [&](float v){ return v * scale; };
        auto X = [&](float d){ return cx + (d - 128.0f) * scale; };
        auto fsFor = [&](float pxs){ return S(pxs) / (float)FONT_CHAR_H; };
        float el = fmaxf(1.0f, S(1.0f));
        const bool ndsPrevFont = mNdsFontPref; mNdsFontPref = true;
        const int  ndsPrevOutline = mTextOutlineMode; mTextOutlineMode = 2;
        // scanline field + header band + title
        drawQuad(rx, ry, rw, rh, 0.220f, 0.220f, 0.220f, 1.0f);
        for (float yy = ry; yy < ry + rh; yy += S(2.0f)) drawQuad(rx, yy, rw, el, 0.255f, 0.255f, 0.255f, 1.0f);
        drawQuad(rx, ry, rw, Y(23.0f) - ry, 0.188f, 0.188f, 0.188f, 1.0f);
        for (float yy = ry; yy < Y(23.0f); yy += S(2.0f)) drawQuad(rx, yy, rw, el, 0.220f, 0.220f, 0.220f, 1.0f);
        drawText(trDyn("Manage Network"), X(6.0f), Y(4.0f), fsFor(13.0f), 0.984f, 0.984f, 0.984f, 1.0f);
        for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) drawQuad(xx, Y(21.0f), fmaxf(1.0f, S(2.0f)), el, 0.510f, 0.510f, 0.510f, 1.0f);
        // SSID subtitle (centered, clipped)
        { float fs = fsFor(13.0f); std::string s = mWifiManageSsid;
          float tw = measureText(s.c_str(), fs), maxW = S(232.0f);
          if (tw > maxW && maxW > 0.0f) { fs *= maxW / tw; tw = measureText(s.c_str(), fs); }
          drawText(s.c_str(), cx - tw * 0.5f, Y(32.0f), fs, 0.93f, 0.93f, 0.93f, 1.0f); }
        // glossy option list, vertically centered in the 56..164 band
        const float LB_X = 34.0f, LB_W = 186.0f, LB_H = 24.0f, pitch = 40.0f;
        float top0 = roundf(0.5f * (56.0f + 164.0f) - (float)(n - 1) * pitch * 0.5f - 12.0f);
        if (touch) mTouch.block({rx, ry, rw, rh});
        for (int i = 0; i < n; i++) {
            float rowY = top0 + i * pitch;
            bool sel = (i == mWifiManageSel);
            drawNdsGlossyBtn(X(LB_X), Y(rowY), S(LB_W), S(LB_H), S(5.0f), sel);
            if (touch) touchRow({X(LB_X), Y(rowY), S(LB_W), S(LB_H)}, i);
            float ic = sel ? 1.0f : 0.157f, fs = fsFor(16.0f);
            std::string lbl = label(mWifiManageActions[i]);
            float tw = measureText(lbl.c_str(), fs), maxW = S(LB_W - 16.0f);
            if (tw > maxW && maxW > 0.0f) { fs *= maxW / tw; tw = measureText(lbl.c_str(), fs); }
            drawText(lbl.c_str(), cx - tw * 0.5f, Y(rowY + 6.0f), fs, ic, ic, ic, 1.0f);
        }
        // bottom Back / OK bar
        for (float xx = X(2.0f); xx < X(254.0f); xx += S(4.0f)) drawQuad(xx, Y(167.0f), fmaxf(1.0f, S(2.0f)), el, 0.510f, 0.510f, 0.510f, 1.0f);
        drawText(trDyn("Back"), X(8.0f), Y(173.0f), fsFor(12.0f), 0.90f, 0.90f, 0.90f, 1.0f);
        { std::string ok = trDyn("OK"); float fs = fsFor(12.0f), tw = measureText(ok.c_str(), fs);
          drawText(ok.c_str(), X(248.0f) - tw, Y(173.0f), fs, 0.90f, 0.90f, 0.90f, 1.0f); }
        if (touch) {   // the bottom bar's Back and OK
            touchButtonZone(BTN_EAST, {X(0.0f), Y(168.0f), S(64.0f), S(24.0f)});
            touchButtonZone(BTN_SOUTH, {X(192.0f), Y(168.0f), S(64.0f), S(24.0f)});
        }
        mTextOutlineMode = ndsPrevOutline; mNdsFontPref = ndsPrevFont;
    } else {
        // XMB dark PS3 panel, centered over the dimmed Wi-Fi list.
        float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f); if (sf < 0.5f) sf = 0.5f;
        float pw = 560.0f * sf, rowH = 56.0f * sf, titleH = 96.0f * sf;
        float ph = titleH + n * rowH + 40.0f * sf;
        float pX = ((float)mWidth - pw) * 0.5f, pY = ((float)mHeight - ph) * 0.5f;
        drawQuad(0, 0, mWidth, mHeight, 0.0f, 0.0f, 0.0f, 0.45f);
        drawRoundedRect(pX, pY, pw, ph, 14.0f * sf, 0.06f, 0.08f, 0.12f, 0.97f);
        if (touch) {   // a tap off the panel closes it
            mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight},
                         [this]() { if (mWifiManageActive) { wifiManageClose(); mDisplayDirty = true; } });
            mTouch.block({pX, pY, pw, ph});
        }
        drawRoundedRect(pX, pY, pw, 3.0f * sf, 1.5f * sf, 0.40f, 0.60f, 0.90f, 0.55f);   // top accent
        // title = SSID
        { float ts = 2.0f * sf; std::string s = mWifiManageSsid;
          float tw = measureText(s.c_str(), ts), maxW = pw - 40.0f * sf;
          if (tw > maxW) { ts *= maxW / tw; tw = measureText(s.c_str(), ts); }
          drawText(s.c_str(), pX + (pw - tw) * 0.5f, pY + 22.0f * sf, ts, 0.95f, 0.95f, 1.0f, 1.0f); }
        { std::string sub = trDyn("Manage Network"); float ss = 1.2f * sf;
          float tw = measureText(sub.c_str(), ss);
          drawText(sub.c_str(), pX + (pw - tw) * 0.5f, pY + 60.0f * sf, ss, 0.60f, 0.70f, 0.85f, 0.90f); }
        float listY = pY + titleH;
        for (int i = 0; i < n; i++) {
            float ry = listY + i * rowH; bool sel = (i == mWifiManageSel);
            if (sel) drawRoundedRect(pX + 14.0f * sf, ry + 4.0f * sf, pw - 28.0f * sf, rowH - 8.0f * sf,
                                     8.0f * sf, 0.15f, 0.35f, 0.70f, 0.85f);
            std::string lbl = label(mWifiManageActions[i]);
            float ts = 1.7f * sf, ty = ry + rowH * 0.5f - FONT_CHAR_H * ts * 0.5f;
            float c = sel ? 1.0f : 0.85f;
            drawText(lbl.c_str(), pX + 34.0f * sf, ty, ts, c, c, c, 1.0f);
            if (touch) touchRow({pX, ry, pw, rowH}, i);
        }
        std::string footer = themeButtonText(trDyn("Cross: Select | Circle: Back"));
        float fscale = 1.2f * sf, fw = measureText(footer.c_str(), fscale);
        drawText(footer.c_str(), pX + (pw - fw) * 0.5f, pY + ph - 26.0f * sf, fscale, 0.60f, 0.60f, 0.65f, 0.90f);
        if (touch) touchHintText(footer, pX + (pw - fw) * 0.5f, pY + ph - 26.0f * sf, fscale, {BTN_SOUTH, BTN_EAST});
    }
}

// ---------------------------------------------------------------------------
// Network Settings dialogs backed by the live system state
// ---------------------------------------------------------------------------

std::string NanoMenu::buildNetStatusBody() {
    std::string ssid; bool connected = false;
    {
        std::lock_guard<std::mutex> lk(mNetStateMutex);
        ssid = mWifiSsid;
        connected = (mWifiLevel == kWifiLevel_Connected);
    }
    nanoplat::Network::WifiAddresses net = nanoplat::get().net->wiredAddresses();
    const bool wired = !net.ip.empty();
    if (!wired) net = nanoplat::get().net->wifiAddresses(connected);
    auto [ip, gw, dns, dns2, mac] = net;
    auto orDash = [](const std::string& s) { return s.empty() ? std::string("-") : s; };
    std::string body;
    body += std::string(trDyn("Connection Method")) + "  " + trDyn(wired ? "Wired Connection" : "Wireless (Wi-Fi)") + "\n";
    body += std::string(trDyn("Connection Status")) + "  " + (wired || connected ? trDyn("Connected") : trDyn("Not connected")) + "\n";
    if (!wired) body += std::string(trDyn("SSID")) + "  " + orDash(connected ? ssid : std::string("")) + "\n";
    body += std::string(trDyn("IP Address")) + "  " + orDash(ip) + "\n";
    body += std::string(trDyn("Default Gateway")) + "  " + orDash(gw) + "\n";
    body += std::string(trDyn("Primary DNS")) + "  " + orDash(dns) + "\n";
    body += std::string(trDyn("Secondary DNS")) + "  " + orDash(dns2) + "\n";
    body += std::string(trDyn("MAC Address")) + "  " + orDash(mac) + "\n";
    return body;
}

// System Settings -> System Information: the real device facts (build/version,
// model, serial, Wi-Fi MAC, IP, storage), replacing the old hard-coded template. The system's own
// lines and the storage places come from the platform (platform/seams/DeviceInfo.h, CU-DEVINFO):
// Android's properties and /data on the firmware, Thimsy Base's and the data partition and games
// drive on Linux.
std::string NanoMenu::buildSysInfoBody() {
    char buf[PROPERTY_VALUE_MAX];
    auto prop = [&](const char* key, const char* def) -> std::string {
        property_get(key, buf, def);
        return std::string(buf);
    };
    auto orDash = [](const std::string& s) { return s.empty() ? std::string("-") : s; };

    std::string model = prop("ro.product.model", "");
    if (model.empty()) model = prop("ro.product.vendor.model", "");
    const nanoseam::deviceinfo::SystemLines sys = nanoseam::deviceinfo::systemLines();
    // System Software: the Thimsy release, the Thimsy commit and the LineageOS version (NanoSysInfo.h;
    // the build's version mod, mods/05-version.sh, sets ro.thimsy.*).
    nanosysinfo::VersionProps vp;
    vp.thimsyVersion = prop("ro.thimsy.version", "");
    vp.thimsyRelease = prop("ro.thimsy.release", "");
    vp.thimsyCommit = prop("ro.thimsy.commit", "");
    vp.gammaosVersion = prop("ro.gammaos.build.version", "");
    vp.gammaosVariant = prop("ro.gammaos.variant", "");
    vp.lineageBuildVersion = prop("ro.lineage.build.version", "");
    vp.lineageVersion = prop("ro.lineage.version", "");
    const std::string software = nanosysinfo::systemSoftwareLines(vp, trDyn("Commit %s"));

    auto [mac, ip] = nanoplat::get().net->wifiMacAndIp();

    // Each storage place's free space, in the platform's order (the firmware's is /data alone).
    std::vector<std::pair<const char*, std::string>> storage;
    for (const nanoseam::deviceinfo::StoragePlace& place : nanoseam::deviceinfo::storagePlaces()) {
        std::string line;
        struct statvfs vfs;
        if (statvfs(place.path.c_str(), &vfs) == 0) {
            double total = (double)vfs.f_blocks * (double)vfs.f_frsize;
            double freeb = (double)vfs.f_bavail * (double)vfs.f_frsize;
            char s[96];
            snprintf(s, sizeof(s), trDyn("%.1f GB free of %.1f GB"), freeb / 1e9, total / 1e9);
            line = s;
        }
        storage.emplace_back(place.heading, line);
    }

    std::string body;
    auto head = [](const char* label) { return std::string(trDyn(label)) + "\n"; };
    if (!software.empty()) body += head("System Software") + software + "\n\n";
    body += head(sys.osHeading) + orDash(sys.osLine) + "\n\n";
    body += head("Model") + orDash(model) + "\n\n";
    if (!sys.securityPatch.empty()) body += head("Security Patch Level") + sys.securityPatch + "\n\n";
    if (!sys.buildDate.empty()) body += head("Build Date") + sys.buildDate + "\n\n";
    body += head("Serial Number") + orDash(sys.serial) + "\n\n";
    body += head("MAC Address (Wi-Fi)") + orDash(mac) + "\n\n";
    body += head("IP Address") + orDash(ip);
    for (const auto& place : storage) body += "\n\n" + head(place.first) + orDash(place.second);
    return body;
}

void NanoMenu::stopNetTest() {
    mPs3NetTestActive = false;
    if (mPs3NetTestThread.joinable()) mPs3NetTestThread.join();
}

void NanoMenu::startNetTest() {
    stopNetTest();
    {
        std::lock_guard<std::mutex> lk(mPs3NetTestMutex);
        mPs3NetTestBody = std::string(trDyn("Testing the Internet connection.")) + "\n" + trDyn("Please wait...") + "\n";
    }
    mPs3NetTestActive = true;
    mPs3NetTestThread = std::thread([this]() {
        auto pub = [this](const std::string& s) {
            std::lock_guard<std::mutex> lk(mPs3NetTestMutex);
            mPs3NetTestBody = s;
        };
        auto alive = [this]() { return mPs3NetTestActive.load(); };
        const std::string L1 = std::string(trDyn("Obtain IP Address")) + "  ";
        const std::string L2 = std::string(trDyn("Internet Connection")) + "  ";
        const std::string L3 = std::string(trDyn("Name Resolution")) + "  ";
        // Sleep in 100ms chunks so stopNetTest() stays responsive.
        auto nap = [&](int ms) { for (int k = 0; k < ms / 100 && alive(); k++)
            std::this_thread::sleep_for(std::chrono::milliseconds(100)); };
        // 1. Address from DHCP - poll up to ~12s (a fresh connect may settle).
        // WifiInfo carries the IPv4 address; on a dual-stack or IPv6-only network
        // the OS also assigns IPv6, which WifiInfo does not surface, so a VALIDATED
        // link (it has a working v4 OR v6 address) also counts as "address obtained".
        pub(L1 + trDyn("Testing...") + "\n");
        std::string ip; bool validated = false;
        for (int t = 0; t < 24 && alive(); t++) {
            const nanoplat::Network::WifiLink link = nanoplat::get().net->wifiLink();
            ip = link.ip;
            validated = link.validated;
            if (!ip.empty() || validated) break;
            nap(500);
        }
        bool haveIp = !ip.empty() || validated;
        if (!alive()) return;
        // 2. Internet reachability - poll for the framework's VALIDATED capability
        // (Android runs its own connectivity validation a few seconds after assoc).
        pub(L1 + (haveIp ? trDyn("Succeeded") : trDyn("Failed")) + "\n" + L2 + trDyn("Testing...") + "\n");
        bool inet = validated;
        for (int t = 0; t < 16 && haveIp && alive() && !inet; t++) {
            nap(700);
            if (nanoplat::get().net->wifiLink().validated) inet = true;
        }
        if (!alive()) return;
        // 3. Name resolution - Android's validation probe resolves a hostname over
        // DNS, so a VALIDATED network has working name resolution.
        pub(L1 + (haveIp ? trDyn("Succeeded") : trDyn("Failed")) + "\n"
          + L2 + (inet ? trDyn("Succeeded") : trDyn("Failed")) + "\n" + L3 + trDyn("Testing...") + "\n");
        bool dnsOk = inet;
        if (!alive()) return;
        std::string out = L1 + (haveIp ? trDyn("Succeeded") : trDyn("Failed")) + "\n"
                        + L2 + (inet ? trDyn("Succeeded") : trDyn("Failed")) + "\n"
                        + L3 + (dnsOk ? trDyn("Succeeded") : trDyn("Failed")) + "\n"
                        + "\n" + trDyn("IP Address") + "  "
                        + (!ip.empty() ? ip : (haveIp ? std::string("(IPv6)") : std::string("-"))) + "\n";
        pub(out);
        mPs3NetTestActive = false;
    });
}

// ---------------------------------------------------------------------------
// Bluetooth screen
// ---------------------------------------------------------------------------

void NanoMenu::openBtScreen() {
    mMenuState = MENU_BT;
    mBtEntrySelected = 0;
    mBtScrollTop = 0;
    // `dumpsys bluetooth_manager` is slow (sometimes > 500 ms) so we
    // never run it inline. Show a loading state and let the scan
    // thread populate the list.
    mBtStatusMsg = trDyn("Loading...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 3000;
    mDisplayDirty = true;
    startBtScanAsync();
}

void NanoMenu::closeBtScreen() {
    if (mBtScanThread.joinable()) {
        mBtScanInProgress = false;
        mBtScanThread.detach();
    }
    if (mBtDiscoveryThread.joinable()) {
        mBtDiscoveryThread.detach();
    }
    if (!mSettingsNavStack.empty()) {
        mMenuState = MENU_SETTINGS;
    } else {
        mMenuState = MENU_MAIN;
    }
    mDisplayDirty = true;
}

void NanoMenu::refreshBtList() {
    // Bridge path: NanoNetBridge (system_server) publishes the bonded devices + the REAL
    // radio state to /data/system/nano_bt_list.txt, so read it directly - no
    // `gammaos-net bt list-bonded` JVM fork, and the toggle reflects the live adapter state
    // instead of the stale `settings get global bluetooth_on`. Non-bonded devices found by
    // an active gammaos-net discovery are preserved across refreshes, same as the shell path.
    if (property_get_bool("persist.gammaos.net_bridge", true)
            && property_get_int32("sys.gammaos.nano.bt_generation", 0) > 0) {
        int fd = open("/data/system/nano_bt_list.txt", O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            std::string buf;
            char tmp[4096];
            ssize_t n;
            while ((n = read(fd, tmp, sizeof(tmp))) > 0) buf.append(tmp, (size_t)n);
            close(fd);
            bool haveRadio = false, btOn = false;
            std::vector<NanoMenu::BtDevEntry> devs;
            size_t p = 0;
            while (p < buf.size()) {
                size_t eol = buf.find('\n', p);
                if (eol == std::string::npos) eol = buf.size();
                std::string line = buf.substr(p, eol - p);
                p = eol + 1;
                if (line.empty()) continue;
                if (line[0] == '#') {
                    if (line.rfind("#radio=", 0) == 0) {
                        btOn = (line.substr(7) == "1");
                        haveRadio = true;
                    }
                    continue;
                }
                // name|address|bonded|connected|cod
                std::string fld[5];
                size_t q = 0;
                for (int fi = 0; fi < 5; fi++) {
                    size_t bar = line.find('|', q);
                    if (fi == 4 || bar == std::string::npos) { fld[fi] = line.substr(q); break; }
                    fld[fi] = line.substr(q, bar - q);
                    q = bar + 1;
                }
                NanoMenu::BtDevEntry e{};
                e.name = fld[0];
                e.address = fld[1];
                e.bonded = (atoi(fld[2].c_str()) != 0);
                e.connected = (atoi(fld[3].c_str()) != 0);
                e.cod = atoi(fld[4].c_str());
                devs.push_back(std::move(e));
            }
            if (haveRadio) {
                // Preserve non-bonded discovered devices (from gammaos-net bt scan).
                std::vector<NanoMenu::BtDevEntry> preservedUnbonded;
                {
                    std::lock_guard<std::mutex> lk(mBtListMutex);
                    for (auto& d : mBtEntries) {
                        if (d.address == "__TOGGLE__") continue;
                        if (!d.bonded) preservedUnbonded.push_back(d);
                    }
                }
                if (btOn) {
                    for (auto& u : preservedUnbonded) {
                        bool already = false;
                        for (auto& d : devs) if (d.address == u.address) { already = true; break; }
                        if (!already) devs.push_back(std::move(u));
                    }
                }
                std::vector<NanoMenu::BtDevEntry> merged;
                NanoMenu::BtDevEntry toggle{};
                toggle.address = "__TOGGLE__";
                toggle.name = std::string(trDyn("Bluetooth")) + ": "
                            + (btOn ? trDyn("On") : trDyn("Off"));
                toggle.bonded = false;
                toggle.connected = false;
                merged.push_back(std::move(toggle));
                for (auto& d : devs) merged.push_back(std::move(d));
                {
                    std::lock_guard<std::mutex> lk(mBtListMutex);
                    mBtEntries.swap(merged);
                    mBtListDirty = true;
                }
                if (mBtEntrySelected >= (int)mBtEntries.size()) {
                    mBtEntrySelected = mBtEntries.empty() ? 0
                                     : (int)mBtEntries.size() - 1;
                }
                if (mBtEntrySelected < 0) mBtEntrySelected = 0;
                mDisplayDirty = true;
                return;
            }
        }
    }

    nanoplat::Network::BtList list = nanoplat::get().net->btListState();
    bool btOn = list.on;
    auto devs = toMenu(std::move(list.devices));
    // If an active discovery landed non-bonded devices, preserve those
    // between refreshes so the list doesn't flash back to "bonded only"
    // while the user is still deciding which result to pair with.
    std::vector<NanoMenu::BtDevEntry> preservedUnbonded;
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        for (auto& d : mBtEntries) {
            if (d.address == "__TOGGLE__") continue;
            if (!d.bonded) preservedUnbonded.push_back(d);
        }
    }
    if (btOn) {
        for (auto& u : preservedUnbonded) {
            bool alreadyBonded = false;
            for (auto& d : devs) {
                if (d.address == u.address) { alreadyBonded = true; break; }
            }
            if (!alreadyBonded) devs.push_back(std::move(u));
        }
    }
    // Prepend a synthetic toggle row. Sentinel: address == "__TOGGLE__".
    // renderBtScreen / handleBtScreenSelect detect it via address.
    std::vector<NanoMenu::BtDevEntry> merged;
    {
        NanoMenu::BtDevEntry toggle{};
        toggle.address = "__TOGGLE__";
        toggle.name = std::string(trDyn("Bluetooth")) + ": " + (btOn ? trDyn("On") : trDyn("Off"));
        toggle.bonded = false;
        toggle.connected = false;
        merged.push_back(std::move(toggle));
    }
    for (auto& d : devs) merged.push_back(std::move(d));
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        mBtEntries.swap(merged);
        mBtListDirty = true;
    }
    if (mBtEntrySelected >= (int)mBtEntries.size()) {
        mBtEntrySelected = mBtEntries.empty() ? 0
                         : (int)mBtEntries.size() - 1;
    }
    if (mBtEntrySelected < 0) mBtEntrySelected = 0;
    // Force render redraw; see refreshWifiList() for rationale.
    mDisplayDirty = true;
}

void NanoMenu::discoverBtDevices() {
    // `gammaos-net bt scan` blocks until discovery finishes or the
    // timeout elapses (~8 s by default). Must NOT run on the UI thread;
    // callers go through startBtDiscoveryAsync() which spawns a thread.
    auto scanned = toMenu(nanoplat::get().net->discoverBt());
    // Merge into the live list: update existing entries in place so
    // their connected state isn't clobbered, and append new ones.
    std::lock_guard<std::mutex> lk(mBtListMutex);
    for (auto& s : scanned) {
        bool found = false;
        for (auto& d : mBtEntries) {
            if (d.address == s.address) {
                // Don't downgrade bonded state from a live bond query.
                if (s.bonded) d.bonded = true;
                if (!s.name.empty() && d.name == d.address) d.name = s.name;
                found = true;
                break;
            }
        }
        if (!found) mBtEntries.push_back(std::move(s));
    }
    mBtListDirty = true;
    mDisplayDirty = true;
}

void NanoMenu::btScanThreadFunc() {
    // Populate the list immediately (runs on this background thread,
    // so the UI stays responsive).
    refreshBtList();
    // Idle and re-poll connected state a couple of times so devices
    // that transition from Paired to Connected after a reconnect appear
    // quickly. Real inquiry (ACL discovery) is a separate, heavier
    // path driven by startBtDiscoveryAsync().
    for (int i = 0; i < 8 && mBtScanInProgress; i++) {
        usleep(250 * 1000);
        if (!mBtScanInProgress) break;
    }
    if (mBtScanInProgress) refreshBtList();
    mBtScanInProgress = false;
    mBtLastScanMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
}

void NanoMenu::startBtScanAsync() {
    if (mBtScanInProgress) return;
    if (mBtScanThread.joinable()) mBtScanThread.detach();
    mBtScanInProgress = true;
    mBtStatusMsg = trDyn("Refreshing...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 2000;
    mBtScanThread = std::thread([this]() { btScanThreadFunc(); });
}

void NanoMenu::btDiscoveryThreadFunc() {
    // Actively inquire for nearby devices. Prefer the resident bridge: it runs
    // BluetoothAdapter.startDiscovery() in system_server and streams found devices into
    // nano_bt_list.txt (as bonded=0 rows), which refreshBtList() reads - so devices appear
    // live as they are discovered. Fall back to the one-shot gammaos-net scan otherwise.
    if (nanoNetBridgeCmd("bt_scan_start", "")) {
        for (int i = 0; i < 14 && mBtDiscoveryInProgress; i++) {
            usleep(1000 * 1000);
            if (!mBtDiscoveryInProgress) break;
            refreshBtList();
        }
        (void)nanoNetBridgeCmd("bt_scan_stop", "");
        refreshBtList();
    } else {
        discoverBtDevices();
    }
    mBtDiscoveryInProgress = false;
    mBtLastScanMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    mBtStatusMsg = trDyn("Scan complete");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 2500;
    mDisplayDirty = true;
}

void NanoMenu::startBtDiscoveryAsync() {
    if (mBtDiscoveryInProgress) return;
    if (mBtDiscoveryThread.joinable()) mBtDiscoveryThread.detach();
    mBtDiscoveryInProgress = true;
    mBtStatusMsg = trDyn("Scanning for devices...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 10000;
    mDisplayDirty = true;
    mBtDiscoveryThread = std::thread([this]() { btDiscoveryThreadFunc(); });
}

void NanoMenu::toggleBtRadio(bool on) {
    nanoplat::get().actions->setBluetoothEnabled(on);
    mBtStatusMsg = trDyn(on ? "Enabling Bluetooth..." : "Disabling Bluetooth...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 2000;
    if (on) startBtScanAsync();
}

void NanoMenu::pairBtDevice(const std::string& mac) {
    // `gammaos-net bt pair` drives BluetoothDevice.createBond() and
    // auto-accepts consent / passkey-confirmation / 0000-pin pairing
    // variants (the set Settings' BluetoothPairingController handles
    // without user input). Classic gamepads / headsets typically use
    // just-works or 0000, so this works without any extra UI from us.
    mBtStatusMsg = trDyn("Pairing...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 30000;
    mDisplayDirty = true;
    // createBond() blocks for up to ~30 s on the pairing confirmation,
    // so run it on a thread and refresh the list when it resolves so
    // the newly-bonded entry snaps into the bonded section.
    std::string macCopy = mac;
    std::thread([this, macCopy]() {
        bool ok;
        if (nanoNetBridgeUp()) {
            // Bridge drives BluetoothDevice.createBond() + auto-confirm; poll the bonded
            // list for the device to flip to bonded (createBond resolves in a few seconds).
            nanoNetBridgeCmd("bt_pair", macCopy);
            ok = false;
            for (int i = 0; i < 30 && !ok; i++) {   // up to ~15s
                usleep(500 * 1000);
                refreshBtList();   // re-read the bridge's bonded list (no lock held here)
                std::lock_guard<std::mutex> lk(mBtListMutex);
                for (auto& d : mBtEntries) if (d.address == macCopy && d.bonded) { ok = true; break; }
            }
        } else {
            ok = nanoplat::get().net->pairBt(macCopy);
        }
        mBtStatusMsg = trDyn(ok ? "Paired" : "Pair failed");
        mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count() + 3000;
        refreshBtList();
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::unpairBtDevice(const std::string& mac) {
    bool ok;
    if (nanoNetBridgeCmd("bt_unpair", mac)) {
        ok = true;   // fire-and-forget; the bond-state broadcast repopulates the list
    } else {
        ok = nanoplat::get().net->unpairBt(mac);
    }
    mBtStatusMsg = trDyn(ok ? "Removed" : "Unpair failed");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 2500;
    startBtScanAsync();
}

void NanoMenu::connectBtDevice(const std::string& mac) {
    nanoplat::get().actions->connectBluetooth(mac);
    (void)mac;
    mBtStatusMsg = trDyn("Reconnecting...");
    mBtStatusMsgUntilMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count() + 3000;
    startBtScanAsync();
}

// ---------------------------------------------------------------------------
// Accessory Settings Bluetooth wizard backend (PS3 UI). These mirror the
// legacy BT-screen helpers above but write to wizard-private lists/flags
// (mBtWiz*) so the PS3 wizard and the old settings-tree screen don't fight
// over mBtEntries. gammaos-net auto-enables the adapter, so no on/off check.
// All run on detached background threads (the gammaos-net app_process spawn +
// the radio work take seconds and must never block the render thread).
// ---------------------------------------------------------------------------
void NanoMenu::btWizRefreshBondedAsync() {
    if (mBtWizToggling) return;   // a radio toggle owns the state until it settles
    std::thread([this]() {
        // Cache the REAL radio state so the Manage chooser can show a Turn On/Off
        // toggle and hide the rest when off. Read dumpsys (not `settings global
        // bluetooth_on`, which is stale, and NOT gammaos-net, which auto-enables
        // the radio - that would re-enable BT every refresh while it is off).
        bool on = nanoplat::get().net->btRadioOn();
        mBtWizRadioOn = on;
        auto devs = on ? toMenu(nanoplat::get().net->bondedBt()) : std::vector<NanoMenu::BtDevEntry>();
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        mBtWizBondedGen++;
        mDisplayDirty = true;
    }).detach();
}

// Toggle the radio cleanly: optimistic UI immediately, then enable/disable and
// wait for the adapter to settle before re-reading the true state + bonded list.
// mBtWizToggling suspends the periodic Manage refresh so it can't fight the
// transition (or re-enable BT via list-bonded's auto-enable).
void NanoMenu::btWizToggleRadioAsync(bool on) {
    mBtWizToggling = true;
    mBtWizRadioOn = on;            // optimistic
    if (!on) { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.clear(); }
    mDisplayDirty = true;
    std::thread([this, on]() {
        nanoplat::get().net->setBtRadio(on);
        bool realOn = nanoplat::get().net->btRadioOn();
        mBtWizRadioOn = realOn;
        auto devs = realOn ? toMenu(nanoplat::get().net->bondedBt()) : std::vector<NanoMenu::BtDevEntry>();
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        mBtWizBondedGen++;
        mBtWizToggling = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::btWizScanAsync() {
    mBtWizBusy = true;
    const int op = mBtWizOpSeq.load();
    std::thread([this, op]() {
        // Merge (never replace) so a device seen in one pass does not vanish if the next
        // pass misses it (the "devices only appear after several scans" problem).
        auto mergeInto = [this](std::vector<NanoMenu::BtDevEntry>& devs) {
            std::lock_guard<std::mutex> lk(mBtWizMutex);
            for (auto& s : devs) {
                bool found = false;
                for (auto& d : mBtWizScan) {
                    if (d.address == s.address) {
                        if (!s.name.empty() && s.name != s.address &&
                            (d.name.empty() || d.name == d.address)) d.name = s.name;
                        if (s.cod != 0) d.cod = s.cod;
                        d.bonded = s.bonded;
                        found = true; break;
                    }
                }
                if (!found) mBtWizScan.push_back(std::move(s));
            }
        };
        if (nanoNetBridgeCmd("bt_scan_start", "")) {
            // Bridge runs BluetoothAdapter.startDiscovery() and streams found devices into
            // nano_bt_list.txt; read + merge each second so they appear live over ~15s.
            for (int pass = 0; pass < 16 && mBtWizBusy && op == mBtWizOpSeq.load(); pass++) {
                usleep(1000 * 1000);
                std::vector<NanoMenu::BtDevEntry> devs;
                int fd = open("/data/system/nano_bt_list.txt", O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    std::string buf; char tmp[4096]; ssize_t n;
                    while ((n = read(fd, tmp, sizeof(tmp))) > 0) buf.append(tmp, (size_t)n);
                    close(fd);
                    size_t p = 0;
                    while (p < buf.size()) {
                        size_t eol = buf.find('\n', p);
                        if (eol == std::string::npos) eol = buf.size();
                        std::string line = buf.substr(p, eol - p); p = eol + 1;
                        if (line.empty() || line[0] == '#') continue;
                        std::string f[5]; size_t q = 0;
                        for (int fi = 0; fi < 5; fi++) {
                            size_t bar = line.find('|', q);
                            if (fi == 4 || bar == std::string::npos) { f[fi] = line.substr(q); break; }
                            f[fi] = line.substr(q, bar - q); q = bar + 1;
                        }
                        NanoMenu::BtDevEntry e{};
                        e.name = f[0]; e.address = f[1];
                        e.bonded = (atoi(f[2].c_str()) != 0);
                        e.connected = (atoi(f[3].c_str()) != 0);
                        e.cod = atoi(f[4].c_str());
                        devs.push_back(std::move(e));
                    }
                }
                mergeInto(devs);
                mDisplayDirty = true;
            }
            // Not once another operation has started: this would end a newer scan's discovery.
            if (op == mBtWizOpSeq.load()) (void)nanoNetBridgeCmd("bt_scan_stop", "");
        } else {
            auto devs = toMenu(nanoplat::get().net->btWizScan());
            mergeInto(devs);
        }
        if (op != mBtWizOpSeq.load()) { mDisplayDirty = true; return; }   // backed out, and another one started
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::btWizPairAsync(const std::string& addr, const std::string& pin) {
    mBtWizBusy = true; mBtWizOpOk = false; mBtWizPairRunning = true;
    mBtWizAskSeq = 0;
    property_set("sys.gammaos.bt.pair_request", "");
    property_set("sys.gammaos.bt.pair_reply", "");
    std::string a = addr, p = pin;
    const int op = mBtWizOpSeq.load();
    std::thread([this, a, p, op]() {
        const bool ok = nanoplat::get().net->btWizPair(a, p);
        // Refresh bonded so the freshly paired device appears in Manage.
        auto devs = toMenu(nanoplat::get().net->bondedBt());
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        if (op != mBtWizOpSeq.load()) { mBtWizPairRunning = false; mDisplayDirty = true; return; }   // its wizard was closed, and another one started
        mBtWizOpOk = ok;
        mBtWizPairRunning = false;
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

// An answer to the prompt on screen carries its request's number; a plain "cancel" (Back while
// registering) cancels whatever is under way.
void NanoMenu::btWizPairReply(const std::string& reply) {
    const std::string r = mBtWizAskVariant >= 0 ? std::to_string(mBtWizAskSeq) + " " + reply : reply;
    mBtWizAskVariant = -1;
    property_set("sys.gammaos.bt.pair_reply", r.c_str());
}

// Takes the PIN keyboard down without closeOsk's step back through the wizard.
void NanoMenu::btWizCloseOsk() {
    mPs3WizPendingTextField = -1;
    if (!mOskActive) return;
    mOsk.miniOpen = false;
    mOskPasswordMode = false; mOskPlaintext = false; mOskPasswordPrompt.clear();
    mOskPasswordCallback = nullptr; mOskQuery.clear(); mOsk.caret = 0;
    closeOsk();
}

void NanoMenu::btWizInboundAcceptAsync(const std::string& addr, int variant) {
    mBtWizBusy = true; mBtWizOpOk = false;
    std::string a = addr; int v = variant;
    const int op = mBtWizOpSeq.load();
    std::thread([this, a, v, op]() {
        nanoplat::get().net->btConfirmInbound(a, v);
        // Poll for the bond to land. A real bond completes in the first couple of
        // iterations; the cap bounds the failure path (each list-bonded already
        // costs ~1.5s to spawn, so 8 iterations is ~15s worst case).
        bool ok = false;
        for (int i = 0; i < 8 && !ok; i++) {
            usleep(700 * 1000);
            auto devs = toMenu(nanoplat::get().net->bondedBt());
            bool bonded = false;
            for (auto& d : devs) if (d.address == a) { bonded = true; break; }
            { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
            if (bonded) ok = true;
        }
        if (op != mBtWizOpSeq.load()) { mDisplayDirty = true; return; }   // backed out, and another one started
        mBtWizOpOk = ok;
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::btWizConnectAsync(const std::string& addr) {
    mBtWizBusy = true; mBtWizOpOk = false;
    std::string a = addr;
    const int op = mBtWizOpSeq.load();
    std::thread([this, a, op]() {
        // Back once the device is really connected, or has not been within the platform's wait.
        const bool ok = nanoplat::get().net->btWizConnect(a);
        auto devs = toMenu(nanoplat::get().net->bondedBt());
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        mBtWizBondedGen++;
        if (op != mBtWizOpSeq.load()) { mDisplayDirty = true; return; }   // backed out, and another one started
        mBtWizOpOk = ok;
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::btWizDisconnectAsync(const std::string& addr) {
    mBtWizBusy = true; mBtWizOpOk = false;
    std::string a = addr;
    const int op = mBtWizOpSeq.load();
    std::thread([this, a, op]() {
        // Back once the link has ended, so the list read next no longer says connected.
        const bool ok = nanoplat::get().net->btWizDisconnect(a);
        auto devs = toMenu(nanoplat::get().net->bondedBt());
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        mBtWizBondedGen++;
        if (op != mBtWizOpSeq.load()) { mDisplayDirty = true; return; }   // backed out, and another one started
        mBtWizOpOk = ok;
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::btWizUnpairAsync(const std::string& addr) {
    mBtWizBusy = true; mBtWizOpOk = false;
    std::string a = addr;
    const int op = mBtWizOpSeq.load();
    std::thread([this, a, op]() {
        const bool ok = nanoplat::get().net->btWizUnpair(a);
        auto devs = toMenu(nanoplat::get().net->bondedBt());
        { std::lock_guard<std::mutex> lk(mBtWizMutex); mBtWizBonded.swap(devs); }
        if (op != mBtWizOpSeq.load()) { mDisplayDirty = true; return; }   // backed out, and another one started
        mBtWizOpOk = ok;
        mBtWizBusy = false;
        mDisplayDirty = true;
    }).detach();
}

void NanoMenu::handleBtScreenUp() {
    if (mBtEntries.empty()) return;
    if (mBtEntrySelected > 0) mBtEntrySelected--;
    mDisplayDirty = true;
}

void NanoMenu::handleBtScreenDown() {
    if (mBtEntries.empty()) return;
    if (mBtEntrySelected + 1 < (int)mBtEntries.size()) mBtEntrySelected++;
    mDisplayDirty = true;
}

void NanoMenu::handleBtScreenX() {
    // X (square) = start/refresh device discovery. The refresh for
    // bonded state happens implicitly inside the discovery thread so
    // we don't need to kick the lightweight refresh here.
    startBtDiscoveryAsync();
}

void NanoMenu::handleBtScreenY() {
    // Y (triangle) = unpair the currently-selected bonded device.
    BtDevEntry d;
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        if (mBtEntries.empty()) return;
        if (mBtEntrySelected < 0
                || mBtEntrySelected >= (int)mBtEntries.size()) return;
        d = mBtEntries[mBtEntrySelected];
    }
    if (d.address == "__TOGGLE__" || !d.bonded) return;
    unpairBtDevice(d.address);
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        for (auto it = mBtEntries.begin(); it != mBtEntries.end(); ++it) {
            if (it->address == d.address) { mBtEntries.erase(it); break; }
        }
        if (mBtEntrySelected >= (int)mBtEntries.size()) {
            mBtEntrySelected = std::max(0, (int)mBtEntries.size() - 1);
        }
    }
    startBtScanAsync();
    mDisplayDirty = true;
}

void NanoMenu::handleBtScreenSelect() {
    BtDevEntry d;
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        if (mBtEntries.empty()) return;
        if (mBtEntrySelected < 0
                || mBtEntrySelected >= (int)mBtEntries.size()) return;
        d = mBtEntries[mBtEntrySelected];
    }
    if (d.address == "__TOGGLE__") {
        bool turningOn = (d.name == std::string(trDyn("Bluetooth")) + ": " + trDyn("Off"));
        toggleBtRadio(turningOn);
        return;
    }
    if (!d.bonded) {
        // Discovered-but-not-bonded: initiate pairing. If it succeeds,
        // the bond is persisted to Android's bonded device list so the
        // device stays paired across reboots.
        pairBtDevice(d.address);
    } else {
        // Already bonded: nudge the radio so a dropped link reassociates.
        connectBtDevice(d.address);
    }
}

// ---------------------------------------------------------------------------
// OSK password prompt
// ---------------------------------------------------------------------------

// openOskForPassword + maskPassword now live in NanoOsk.cpp (the Leanback-
// derived multi-script keyboard). Callers that pre-seed mOskQuery (the settings
// text editor) must also set mOsk.caret = mOskQuery.size() after the call.

// ---------------------------------------------------------------------------
// Rendering: Settings vertical list (called from renderXmb when Settings
// column is selected)
// ---------------------------------------------------------------------------

void NanoMenu::renderSettingsList(float selIconX, float iconBarY,
                                  float iconSpacingV,
                                  float iconSize, float sf,
                                  float textScale, float selTextScale) {
    (void)selIconX; (void)iconSize;
    int numItems = (int)mSettingsItems.size();
    if (numItems == 0) return;

    float catActiveZoom = 1.0f;
    float selCatSz = iconSize * catActiveZoom;
    float itemListTop = iconBarY + selCatSz / 2.0f + FONT_CHAR_H * 1.8f * sf + 140.0f * sf;
    float itemIconBaseX = selIconX + (iconSize * catActiveZoom) / 2.0f;
    float contentRight = mWidth * 0.93f;
    (void)contentRight;

    for (int i = 0; i < numItems; i++) {
        float fy = itemListTop + (float)(i - mSettingsSelectedIndex) * iconSpacingV;
        bool isSel = (i == mSettingsSelectedIndex);
        float iAlpha = isSel ? 1.0f : 0.55f;
        float tSc = isSel ? selTextScale : textScale;

        float itemIconSz = isSel ? 50.0f * sf : 30.0f * sf;
        float iconX = itemIconBaseX - itemIconSz / 2.0f;
        float iconY = fy - itemIconSz / 2.0f;
        drawIcon(16, iconX, iconY, itemIconSz,
                 isSel ? 0.85f : 0.45f,
                 isSel ? 0.85f : 0.45f,
                 isSel ? 0.85f : 0.45f, iAlpha);
        float tx = iconX + itemIconSz + 10.0f * sf;
        float ty = fy - FONT_CHAR_H * tSc * 0.4f;
        float tr = isSel ? 1.0f : 0.6f;
        float tg = isSel ? 1.0f : 0.6f;
        float tb = isSel ? 1.0f : 0.6f;
        drawText(trDyn(mSettingsItems[i].label.c_str()), tx, ty, tSc,
                 tr, tg, tb, iAlpha);
    }
}

// ---------------------------------------------------------------------------
// Rendering: Wi-Fi screen (full-screen modal)
// ---------------------------------------------------------------------------

void NanoMenu::renderWifiScreen() {
    float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
    if (sf < 0.5f) sf = 0.5f;

    // Dim background (setup wizard draws its own dim)
    if (!mSetupWizardActive)
        drawQuad(0, 0, mWidth, mHeight, 0.0f, 0.0f, 0.0f, 0.65f);

    float pad = 20.0f * sf;
    float titleScale = 2.6f * sf;
    float rowScale = 1.9f * sf;
    float footScale = 1.3f * sf;

    if (!mSetupWizardActive) {
        const char* title = trDyn("Wi-Fi");
        drawText(title, pad, pad, titleScale, 0.95f, 0.95f, 1.0f, 1.0f);
    }

    std::vector<WifiNetEntry> entries;
    {
        std::lock_guard<std::mutex> lk(mWifiListMutex);
        entries = mWifiEntries;
    }

    // Status message (scan in progress, connecting, etc.)
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    float statusY = pad + FONT_CHAR_H * titleScale + 4.0f * sf;
    if (!mWifiStatusMsg.empty() && nowMs < mWifiStatusMsgUntilMs) {
        drawText(mWifiStatusMsg.c_str(), pad, statusY,
                 footScale, 0.80f, 0.75f, 0.15f, 0.95f);
    } else if (mWifiScanInProgress) {
        drawText(trDyn("Scanning..."), pad, statusY,
                 footScale, 0.80f, 0.75f, 0.15f, 0.95f);
    }

    float listTop = statusY + FONT_CHAR_H * footScale + 8.0f * sf;
    float rowH = FONT_CHAR_H * rowScale + 8.0f * sf;
    int visibleRows = (int)((mHeight - listTop - 60.0f * sf) / rowH);
    if (visibleRows < 4) visibleRows = 4;

    // Touch (the setup wizard drives this list with buttons only): nothing under the screen, a
    // drag moves the selection, a tap activates a row. The manage dialog registers over it.
    const bool touch = !mSetupWizardActive && !mWifiManageActive;
    if (!mSetupWizardActive) mTouch.block({0.0f, 0.0f, (float)mWidth, (float)mHeight});
    if (touch && !entries.empty())
        mTouch.scroll({0.0f, listTop - 4.0f * sf, (float)mWidth, (float)visibleRows * rowH}, TouchZones::kUpDown, rowH,
                      [this](int dir) { return wifiTouchStep(dir); });

    if (entries.empty()) {
        drawText(themeButtonText(trDyn("No Wi-Fi networks. Press Triangle to rescan.")).c_str(),
                 pad, listTop, rowScale, 0.6f, 0.6f, 0.65f, 0.85f);
    } else {
        // Ensure selection is visible.
        if (mWifiEntrySelected < mWifiScrollTop) mWifiScrollTop = mWifiEntrySelected;
        if (mWifiEntrySelected >= mWifiScrollTop + visibleRows)
            mWifiScrollTop = mWifiEntrySelected - visibleRows + 1;
        if (mWifiScrollTop < 0) mWifiScrollTop = 0;

        int end = mWifiScrollTop + visibleRows;
        if (end > (int)entries.size()) end = (int)entries.size();

        for (int i = mWifiScrollTop; i < end; i++) {
            const auto& e = entries[i];
            float y = listTop + (i - mWifiScrollTop) * rowH;
            bool sel = (i == mWifiEntrySelected);
            bool isToggle = (e.bssid == "__TOGGLE__");
            if (touch)
                mTouch.tap({pad - 6.0f * sf, y - 4.0f * sf, mWidth - pad * 2.0f + 12.0f * sf, rowH}, [this, i]() {
                    if (mMenuState != MENU_WIFI || mWifiManageActive || mOskActive) return;
                    mWifiEntrySelected = i;
                    handleWifiScreenSelect();   // toggle row / saved -> manage / unsaved secure -> OSK
                    mDisplayDirty = true;
                });

            if (sel) {
                drawQuad(pad - 6.0f * sf, y - 4.0f * sf,
                         mWidth - pad * 2.0f + 12.0f * sf,
                         rowH, 0.15f, 0.35f, 0.70f, 0.65f);
            }

            if (isToggle) {
                // Render as a simple text row with an on/off pill on the right.
                bool on = (e.savedNetId == -3);
                float textX = pad + 4.0f * sf;
                float textY = y + rowH * 0.15f;
                drawText(e.ssid.c_str(), textX, textY, rowScale,
                         sel ? 1.0f : 0.90f,
                         sel ? 1.0f : 0.90f,
                         sel ? 1.0f : 0.92f, 1.0f);
                const std::string pillS = std::string("[ ") + trDyn(on ? "On" : "Off") + " ]";
                const char* pill = pillS.c_str();
                float pScale = rowScale * 0.9f;
                float pw = measureText(pill, pScale);
                drawText(pill, mWidth - pw - pad, y + rowH * 0.18f,
                         pScale,
                         on ? 0.4f : 0.85f,
                         on ? 0.95f : 0.45f,
                         on ? 0.4f : 0.45f, 1.0f);
                continue;
            }

            // Signal bars (left side)
            int bars = rssiToBars(e.rssi);
            if (e.rssi == -127 && e.savedNetId >= 0) bars = 0; // saved but not in range
            drawWifiIcon(pad + 4.0f * sf, y + rowH * 0.22f, sf * 1.1f, bars,
                         sel ? 0.95f : 0.85f,
                         sel ? 0.95f : 0.85f,
                         sel ? 1.0f  : 0.9f,
                         sel ? 1.0f  : 0.85f);

            // SSID
            float textX = pad + 40.0f * sf;
            float textY = y + rowH * 0.15f;
            float tr = sel ? 1.0f : 0.90f;
            float tg = sel ? 1.0f : 0.90f;
            float tb = sel ? 1.0f : 0.92f;
            drawText(e.ssid.c_str(), textX, textY, rowScale, tr, tg, tb, 1.0f);

            // Security + connected markers (right side)
            const char* secLabel = trDyn("Open");
            switch (e.security) {
            case 1: secLabel = trDyn("WEP"); break;
            case 2: secLabel = trDyn("WPA2"); break;
            case 3: secLabel = trDyn("WPA3"); break;
            case 4: secLabel = trDyn("OWE"); break;
            }
            char marker[64];
            const char* status = "";
            if (e.connected) status = trDyn(" (Connected)");
            else if (e.savedNetId >= 0) status = trDyn(" (Saved)");
            snprintf(marker, sizeof(marker), "%s%s", secLabel, status);
            float mScale = rowScale * 0.7f;
            float mw = measureText(marker, mScale);
            drawText(marker, mWidth - mw - pad, y + rowH * 0.25f,
                     mScale,
                     e.connected ? 0.4f : 0.6f,
                     e.connected ? 0.95f : 0.6f,
                     e.connected ? 0.4f : 0.65f, 0.95f);
        }
    }

    // Footer (suppressed during setup wizard - it draws its own)
    if (!mSetupWizardActive) {
        // Offer "Y: Forget" only when a saved network is selected.
        bool selSaved = false;
        if (mWifiEntrySelected >= 0 && mWifiEntrySelected < (int)mWifiEntries.size()) {
            const WifiNetEntry& se = mWifiEntries[mWifiEntrySelected];
            selSaved = (se.bssid != "__TOGGLE__" && se.savedNetId >= 0);
        }
        std::string footer = themeButtonText(trDyn(selSaved
                ? "Cross: Connect | Square: Forget | Triangle: Rescan | Circle: Back"
                : "Cross: Connect | Triangle: Rescan | Circle: Back"));
        footScale *= rowfit::shrinkLine(mWidth, measureText(footer.c_str(), footScale));
        float fw = measureText(footer.c_str(), footScale);
        drawText(footer.c_str(), (mWidth - fw) / 2.0f,
                 mHeight - FONT_CHAR_H * footScale - 12.0f * sf,
                 footScale, 0.60f, 0.60f, 0.65f, 0.90f);
        if (touch) {
            const float fx = (mWidth - fw) / 2.0f, fy = mHeight - FONT_CHAR_H * footScale - 12.0f * sf;
            if (selSaved) touchHintText(footer, fx, fy, footScale, {BTN_SOUTH, BTN_WEST, BTN_NORTH, BTN_EAST});
            else          touchHintText(footer, fx, fy, footScale, {BTN_SOUTH, BTN_NORTH, BTN_EAST});
        }
    }

    // Manage dialog (Connect / Change Password / Forget) for a saved network,
    // drawn on top of the list. Themed for XMB and DSi inside renderWifiManage.
    if (mWifiManageActive) renderWifiManage();

    // The OSK (including its password preview line) is drawn last in render(),
    // on top of this screen, by NanoMenu::renderOsk().
}

// ---------------------------------------------------------------------------
// Rendering: Bluetooth screen
// ---------------------------------------------------------------------------

void NanoMenu::renderBtScreen() {
    float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
    if (sf < 0.5f) sf = 0.5f;

    if (!mSetupWizardActive)
        drawQuad(0, 0, mWidth, mHeight, 0.0f, 0.0f, 0.0f, 0.65f);

    float pad = 20.0f * sf;
    float titleScale = 2.6f * sf;
    float rowScale = 1.9f * sf;
    float footScale = 1.3f * sf;

    if (!mSetupWizardActive)
        drawText(trDyn("Bluetooth"), pad, pad, titleScale, 0.95f, 0.95f, 1.0f, 1.0f);

    std::vector<BtDevEntry> devs;
    {
        std::lock_guard<std::mutex> lk(mBtListMutex);
        devs = mBtEntries;
    }

    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    float statusY = pad + FONT_CHAR_H * titleScale + 4.0f * sf;
    if (!mBtStatusMsg.empty() && nowMs < mBtStatusMsgUntilMs) {
        drawText(mBtStatusMsg.c_str(), pad, statusY,
                 footScale, 0.80f, 0.75f, 0.15f, 0.95f);
    } else if (mBtDiscoveryInProgress) {
        drawText(trDyn("Scanning for devices..."), pad, statusY,
                 footScale, 0.80f, 0.75f, 0.15f, 0.95f);
    } else if (mBtScanInProgress) {
        drawText(trDyn("Refreshing..."), pad, statusY,
                 footScale, 0.80f, 0.75f, 0.15f, 0.95f);
    }

    float listTop = statusY + FONT_CHAR_H * footScale + 8.0f * sf;
    float rowH = FONT_CHAR_H * rowScale + 8.0f * sf;
    int visibleRows = (int)((mHeight - listTop - 60.0f * sf) / rowH);
    if (visibleRows < 4) visibleRows = 4;

    if (devs.empty()) {
        drawText(themeButtonText(trDyn("No devices.  Press Triangle to scan for nearby Bluetooth devices.")).c_str(),
                 pad, listTop, rowScale * 0.85f, 0.6f, 0.6f, 0.65f, 0.85f);
    } else {
        if (mBtEntrySelected < mBtScrollTop) mBtScrollTop = mBtEntrySelected;
        if (mBtEntrySelected >= mBtScrollTop + visibleRows)
            mBtScrollTop = mBtEntrySelected - visibleRows + 1;
        if (mBtScrollTop < 0) mBtScrollTop = 0;

        int end = mBtScrollTop + visibleRows;
        if (end > (int)devs.size()) end = (int)devs.size();

        for (int i = mBtScrollTop; i < end; i++) {
            const auto& d = devs[i];
            float y = listTop + (i - mBtScrollTop) * rowH;
            bool sel = (i == mBtEntrySelected);
            bool isToggle = (d.address == "__TOGGLE__");
            if (sel) {
                drawQuad(pad - 6.0f * sf, y - 4.0f * sf,
                         mWidth - pad * 2.0f + 12.0f * sf,
                         rowH, 0.15f, 0.35f, 0.70f, 0.65f);
            }
            if (isToggle) {
                bool on = (d.name == std::string(trDyn("Bluetooth")) + ": " + trDyn("On"));
                float textX = pad + 4.0f * sf;
                float textY = y + rowH * 0.15f;
                drawText(d.name.c_str(), textX, textY, rowScale,
                         sel ? 1.0f : 0.90f,
                         sel ? 1.0f : 0.90f,
                         sel ? 1.0f : 0.92f, 1.0f);
                const std::string pillS = std::string("[ ") + trDyn(on ? "On" : "Off") + " ]";
                const char* pill = pillS.c_str();
                float pScale = rowScale * 0.9f;
                float pw = measureText(pill, pScale);
                drawText(pill, mWidth - pw - pad, y + rowH * 0.18f,
                         pScale,
                         on ? 0.4f : 0.85f,
                         on ? 0.95f : 0.45f,
                         on ? 0.4f : 0.45f, 1.0f);
                continue;
            }
            drawBtIcon(pad + 4.0f * sf, y + rowH * 0.22f, sf * 1.05f,
                       sel ? 0.55f : 0.45f,
                       sel ? 0.80f : 0.70f,
                       sel ? 1.0f  : 0.90f,
                       sel ? 1.0f  : 0.85f);
            float textX = pad + 40.0f * sf;
            float textY = y + rowH * 0.15f;
            drawText(d.name.c_str(), textX, textY, rowScale,
                     sel ? 1.0f : 0.88f,
                     sel ? 1.0f : 0.88f,
                     sel ? 1.0f : 0.90f, 1.0f);
            const char* status = trDyn(d.connected ? "Connected"
                               : (d.bonded ? "Paired" : "Available"));
            float statusR, statusG, statusB;
            if (d.connected) { statusR = 0.4f; statusG = 0.95f; statusB = 0.4f; }
            else if (d.bonded) { statusR = 0.6f; statusG = 0.6f; statusB = 0.65f; }
            else { statusR = 0.95f; statusG = 0.75f; statusB = 0.25f; }
            float sScale = rowScale * 0.7f;
            float sw = measureText(status, sScale);
            drawText(status, mWidth - sw - pad, y + rowH * 0.25f,
                     sScale, statusR, statusG, statusB, 0.95f);
        }
    }

    bool selBonded = false;
    if (!devs.empty()
            && mBtEntrySelected >= 0
            && mBtEntrySelected < (int)devs.size()) {
        const auto& sel = devs[mBtEntrySelected];
        selBonded = sel.bonded && sel.address != "__TOGGLE__";
    }
    if (!mSetupWizardActive) {
        std::string footer = themeButtonText(trDyn(selBonded
                ? "Cross: Connect | Square: Unpair | Triangle: Scan | Circle: Back"
                : "Cross: Pair/Connect | Triangle: Scan | Circle: Back"));
        footScale *= rowfit::shrinkLine(mWidth, measureText(footer.c_str(), footScale));
        float fw = measureText(footer.c_str(), footScale);
        drawText(footer.c_str(), (mWidth - fw) / 2.0f,
                 mHeight - FONT_CHAR_H * footScale - 12.0f * sf,
                 footScale, 0.60f, 0.60f, 0.65f, 0.90f);
    }
}

// ---------------------------------------------------------------------------
// Password prompt overlay (renders above the OSK)
// ---------------------------------------------------------------------------

// renderPasswordPromptOverlay was removed: the password prompt + masked value
// are now rendered inline in the keyboard panel's preview line by renderOsk().

} // namespace android
