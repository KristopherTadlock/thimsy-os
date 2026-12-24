/*
 * Copyright (C) 2026 GammaOS
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

// Syncthing (Settings > Syncthing): the nano client for the Syncthing daemon.
//
// Screens are ordinary Ps3Level submenus, so every home theme (PS3 XMB, DSi, Minima, ES-DE)
// renders them with its own list renderer; nothing here draws. The screen map mirrors the real
// Syncthing web GUI: this device, folders (with status and per-folder actions), devices (with
// connection state), pending requests from other devices, daemon options, the LAN web GUI,
// restart and logs. The daemon is started and stopped off persist.gammaos.syncthing.enabled (by
// init on Android, by thimsy-session's Syncthing module on Linux); everything else goes through the
// REST client in NanoSyncthing.cpp. Where the daemon, its config and new folders are is the
// platform's (platform/seams/SyncthingPaths.h).
//
// Data flow: a worker thread (NanoSyncthingWorker.h) reads a Snapshot every couple of seconds while a
// Syncthing screen is on the nav stack, and the open screens are built again from it (stTick). Changes
// go through the same thread (stPost): the menu shows them at once and never waits for the daemon.
// Only what was changed is sent.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoI18n.h"
#include "NanoSyncthing.h"
#include "NanoSyncthingRules.h"

#include <algorithm>
#include <cutils/properties.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utils/Log.h>

#include "platform/seams/SyncthingPaths.h"

namespace android {

using nanost::Snapshot;
using nanost::FolderCfg;
using nanost::DeviceCfg;
using nanost::fmtBytes;
using nanost::fmtAgo;

// Translated text with positional placeholders, e.g. stFmt("Since {1}", when). The English key
// carries the placeholders so translators can reorder them.
static std::string stFmt(const char* key, const std::string& a, const std::string& b = std::string()) {
    return nanost::fillIn(trDyn(key), a, b);
}

// fmtAgo ("5 min ago", "never") in the user's language.
static std::string stAgo(const std::string& ts) {
    const std::string r = fmtAgo(ts);
    if (r == "never") return trDyn("never");
    size_t sp = r.find(' ');
    if (sp == std::string::npos) return r;
    return stFmt(("{1} " + r.substr(sp + 1)).c_str(), r.substr(0, sp));
}

static const char* kStEnabledProp = "persist.gammaos.syncthing.enabled";
static const char* kStRestartProp = "sys.gammaos.syncthing.restart";

// Dialog theme keys owned by these screens (applyThemeSetting routes them to stDialogResult).
enum StDlg {
    ST_DLG_FOLDER_TYPE = 50, ST_DLG_VERSIONING, ST_DLG_RESCAN, ST_DLG_COMPRESSION,
    ST_DLG_REMOVE_FOLDER, ST_DLG_REMOVE_DEVICE, ST_DLG_PENDING, ST_DLG_CONFIRM, ST_DLG_WEBGUI,
    ST_DLG_IGNORE_ROW, ST_DLG_LAST = ST_DLG_IGNORE_ROW,
};

// Chooser option orders (the index applyThemeSetting hands back).
static const char* kStFolderTypes[]    = { "sendreceive", "sendonly", "receiveonly" };
static const char* kStVersioning[]     = { "", "trashcan", "simple", "staggered" };
static const char* kStVersioningLbl[]  = { "None", "Trash Can", "Simple", "Staggered" };
static const int   kStRescanS[]        = { 60, 600, 3600, 86400, 0 };
static const char* kStRescanLbl[]      = { "1 minute", "10 minutes", "1 hour", "1 day", "Never (watch only)" };
static const char* kStCompression[]    = { "metadata", "always", "never" };
static const char* kStCompressionLbl[] = { "Metadata Only", "All Data", "Off" };

// ---- state kept on the menu (declared in NanoMenu.h) --------------------------------------
//
// mStWork        the worker, while a Syncthing screen is open or a change is under way
// mStShown       the Snapshot the screens were last built from, with the changes made since
// mStFolderDraft / mStDeviceDraft   the object an editor screen works on (a copy, or a new one)
// mStFolderIsNew / mStDeviceIsNew   the editor is creating, so nothing is sent before Save

// The platform's answer: Android's binary exists, Linux's Syncthing pack is on the card.
bool NanoMenu::stInstalled() const { return nanoseam::syncthingpaths::installed(); }
bool NanoMenu::stEnabled() const { return property_get_bool(kStEnabledProp, false); }
bool NanoMenu::stScreenOpen() const {
    if (mPs3Stack.empty()) return false;
    int k = mPs3Stack.back().screenKind;
    if (k == GS_FOLDERBROWSE && mFolderPickTarget == 6) return true;   // choosing a new folder's path
    return k >= ST_ROOT && k <= ST_LAST;
}

// ---- worker ------------------------------------------------------------------------------

// {"key": value}: a change of one member.
static njson::Value stChange(const char* key, const njson::Value& value) {
    njson::Value v = njson::Value::makeObject();
    v.set(key) = value;
    return v;
}
static njson::Value stText(const std::string& s) { return njson::Value::makeString(s); }
static njson::Value stBool(bool b) { return njson::Value::makeBool(b); }
static njson::Value stTexts(const std::vector<std::string>& all) {
    njson::Value v = njson::Value::makeArray();
    for (const std::string& s : all) v.arr.push_back(stText(s));
    return v;
}
// A typed list (commas or spaces between), or `none` when nothing was typed.
static std::vector<std::string> stList(const std::string& typed, const char* none) {
    std::vector<std::string> out; std::string tok;
    for (char ch : typed + ",") { if (ch == ',' || ch == ' ') { if (!tok.empty()) out.push_back(tok); tok.clear(); } else tok += ch; }
    if (out.empty()) out.push_back(none);
    return out;
}

// The name this device starts with: the System Name the user gave it, else the product model.
static std::string stFirstName() {
    char name[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.system_name", name, "");
    if (!name[0]) property_get("ro.product.model", name, "");
    return name;
}

// What the worker keeps between two reads.
struct StReader {
    nanost::Client client;
    std::string lastError;
    bool named = false;
    bool defaultsSent = false;
};

// Folders the daemon accepts by itself belong where the menu puts the ones the player accepts.
static void stAcceptedFolders(StReader& r, Snapshot& s) {
    const std::string root = nanoseam::syncthingpaths::defaultFolderRoot();
    if (s.defaultsRead && !r.defaultsSent) {
        const njson::Value change = nanost::newFolderDefaults(s.newFolderPath, nanost::isSupportedFolderPath(s.newFolderPath), root);
        r.defaultsSent = true;   // once: one that fails is tried again when the screens are opened again
        std::string err;
        if (!change.obj.empty() && r.client.patchFolderDefaults(change, err)) s.newFolderPath = root;
    }
    if (s.newFolderPath != root) return;   // the player's own choice
    if (std::none_of(s.devices.begin(), s.devices.end(), [](const DeviceCfg& d) { return d.autoAcceptFolders; })) return;
    // Made here, or the daemon would make it for itself alone.
    nanoseam::syncthingpaths::prepareFolderDir(root);
    for (const FolderCfg& f : s.folders)
        if (f.path.size() > root.size() + 1 && f.path.compare(0, root.size() + 1, root + "/") == 0) nanost::openAcceptedFolder(f.path);
}

static void stRead(StReader& r, bool wantLog, Snapshot& s, const std::function<bool()>& wanted) {
    if (!property_get_bool(kStEnabledProp, false)) { s.error = "off"; return; }
    if (!r.client.fetchSnapshot(s, wanted)) {
        // Log a failure once per distinct error so a broken REST path is visible in logcat without
        // flooding it at the 2 s refresh rate.
        if (!s.error.empty() && s.error != r.lastError) { r.lastError = s.error; ALOGW("syncthing: snapshot failed: %s", s.error.c_str()); }
        return;
    }
    if (wantLog) s.logRead = r.client.fetchLog(s.log, 60, s.logError);
    stAcceptedFolders(r, s);
    // First run: Syncthing names a new device after the hostname ("localhost" on Android, the image's
    // or the System Name's on Linux). It gets its own name as long as nothing is paired or shared:
    // after that the name is the user's, whatever it is.
    if (r.named || s.myID.empty() || !s.folders.empty() || !s.devices.empty()) return;
    r.named = true;
    const std::string name = stFirstName();
    if (name.empty() || name == s.options.deviceName || s.options.deviceName != nanoseam::syncthingpaths::factoryDeviceName()) return;
    std::string err;
    if (r.client.patchDevice(s.myID, stChange("name", stText(name)), err)) s.options.deviceName = name;
}

void NanoMenu::stWorkerStart() {
    if (mStWork) return;
    mStWantLog = std::make_shared<std::atomic<bool>>(false);
    auto reader = std::make_shared<StReader>();
    mStWork = std::make_unique<nanost::Worker<Snapshot>>(
        [reader, wantLog = mStWantLog](Snapshot& s, const std::function<bool()>& wanted) {
            stRead(*reader, wantLog->load(), s, wanted);
        },
        std::chrono::milliseconds(2000), [] { nanoThreadNormalPriority(); });
}

void NanoMenu::stWorkerStop(int waitMs) {
    if (!mStWork) return;
    mStWork->stop();
    if (waitMs > 0 && !mStWork->waitEnded(waitMs)) ALOGW("syncthing: the daemon does not answer; leaving the worker");
    mStWork.reset();
}

void NanoMenu::stPost(std::function<bool(nanost::Client&, std::string&)> change, const char* failText,
                      std::function<void(bool ok)> then) {
    stWorkerStart();
    mStWork->post([change](std::string& err) { nanost::Client c; return change(c, err); },
                  [this, failText, then](bool ok, const std::string& err) {
                      if (!ok) feInfoDialog(trDyn("Syncthing"), std::string(trDyn(failText)) + trDyn(err.c_str()));
                      if (then) then(ok);
                  });
}

// Per frame from the render loop. Starts the worker when a Syncthing screen is open, stops it
// (and frees the snapshot) once the user has left and the last change is made, and rebuilds the open
// screens on new data.
void NanoMenu::stTick() {
    const bool open = stScreenOpen();
    if (!open && !mStWork) return;
    stWorkerStart();
    mStWantLog->store(open && mPs3Stack.back().screenKind == ST_LOG);
    // One outcome at a time, and not under a dialog or the keyboard: it may open a dialog itself.
    bool changed = !mPs3DlgActive && !mPs3DlgClosing && !mOskActive && mStWork->deliver();
    if (mStWork->fresh()) {
        Snapshot s;
        mStWork->take(s);
        // While the daemon starts again the screens keep what it said last: an empty config would
        // show, and offer to change, settings that are not the player's.
        if (s.apiOk) mStShown = std::move(s);
        else { mStShown.apiOk = false; mStShown.error = s.error; }
        changed = true;
    }
    if (changed) { stRefreshStackLevels(); mDisplayDirty = true; }
    if (!open && mStWork->idle()) { stWorkerStop(); mStShown = Snapshot(); }
}

void NanoMenu::stRefreshStackLevels() {
    for (auto& lvl : mPs3Stack) {
        if (lvl.screenKind < ST_ROOT || lvl.screenKind > ST_LAST) continue;
        const std::vector<Ps3Item> before = lvl.items;
        const int was = lvl.sel;
        switch (lvl.screenKind) {
            case ST_ROOT:    buildStRoot(lvl); break;
            case ST_FOLDERS: buildStFolders(lvl); break;
            case ST_FOLDER:  buildStFolder(lvl); break;
            case ST_DEVICES: buildStDevices(lvl); break;
            case ST_DEVICE:  buildStDevice(lvl); break;
            case ST_PENDING: buildStPending(lvl); break;
            case ST_OPTIONS: buildStOptions(lvl); break;
            case ST_LOG:     buildStLog(lvl); break;
            case ST_SHARE:   buildStShare(lvl); break;
            case ST_IGNORES: buildStIgnores(lvl); break;
            default: break;
        }
        if (lvl.screenKind == ST_LOG && was + 1 >= (int)before.size()) continue;   // follows the newest line
        // The highlight stays on its row by what the row is, not by its place. Only the ignore
        // patterns are places: their text is what is edited.
        lvl.sel = nanost::keepRow(before, was, lvl.items, [](const Ps3Item& x, const Ps3Item& y) {
            if (x.a != y.a) return false;
            if (x.a == STR_IGNORE_ROW) return x.b == y.b;
            return x.payloadStr == y.payloadStr && (x.a != STR_INFO || x.label == y.label);
        });
    }
}

// Ask the worker for fresh data right away, instead of at the next 2 s tick.
void NanoMenu::stRefreshSoon() { if (mStWork) mStWork->refreshNow(); }

void NanoMenu::stPush(Ps3Level& lvl) {
    std::vector<Ps3Item> ps = ps3CurItems(); int pSel = ps3CurSel();
    mPs3Stack.push_back(lvl);
    mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

// One row. Rows are clean form rows (no icon) unless an icon id is given.
// A row value longer than this would run under its label in the list themes; shorten it in the
// middle (paths keep their tail, IDs their ends) and keep the full text in the description.
static std::string stFitValue(const std::string& v) {
    const size_t kMax = 26;
    if (v.size() <= kMax) return v;
    return v.substr(0, 10) + "..." + v.substr(v.size() - 13);
}

NanoMenu::Ps3Item NanoMenu::stRow(const std::string& label, int row, const std::string& value,
                                  const std::string& desc, int aux, const std::string& payload) {
    NanoMenu::Ps3Item it;
    // Fixed text is translated here (trDyn returns dynamic text such as names and paths unchanged),
    // so the rows read translated in every theme's list renderer.
    it.label = trDyn(label.c_str()); it.kind = NanoMenu::PS3_ST_ROW; it.a = row; it.b = aux;
    const std::string tv = trDyn(value.c_str());
    it.value = stFitValue(tv); it.payloadStr = payload;
    const std::string td = trDyn(desc.c_str());
    it.desc = (it.value != tv && td.empty()) ? tv : (it.value != tv ? tv + "\n" + td : td);
    it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 1.0f;
    return it;
}
NanoMenu::Ps3Item NanoMenu::stInfoRow(const std::string& label, const std::string& value, const std::string& desc) {
    NanoMenu::Ps3Item it = stRow(label, NanoMenu::STR_INFO, value, desc);
    it.iconR = it.iconG = it.iconB = 0.55f;   // greyed: not actionable
    return it;
}
NanoMenu::Ps3Item NanoMenu::stToggleRow(const std::string& label, int row, bool on, const std::string& desc, int aux) {
    NanoMenu::Ps3Item it = stRow(label, row, on ? "On" : "Off", desc, aux);   // On/Off translate through stRow
    it.checkState = on ? 1 : 0;
    return it;
}

static std::string stShortId(const std::string& id) { return id.size() > 7 ? id.substr(0, 7) : id; }
// A device ID is 8 groups of 7; two lines of four fit every dialog and list width.
static std::string stWrapId(const std::string& id) {
    if (id.size() < 63) return id;
    return id.substr(0, 31) + "\n" + id.substr(32);
}

// A folder's one-line state for list rows and the root summary.
static std::string stFolderStateText(const Snapshot& s, const FolderCfg& f) {
    if (f.paused) return "Paused";
    auto it = s.folderStatus.find(f.id);
    if (it == s.folderStatus.end()) return "Unknown";
    const nanost::FolderStatus& st = it->second;
    if (!st.error.empty()) return "Error";
    std::string txt = nanost::folderStateLabel(st.state);
    if (st.state == "syncing" && st.globalBytes > 0) {
        int pct = (int)(100.0 * (double)(st.globalBytes - st.needBytes) / (double)st.globalBytes);
        if (pct < 0) pct = 0; if (pct > 100) pct = 100;
        txt = stFmt("Syncing ({1}%)", std::to_string(pct));
    } else if (st.state == "idle" && st.needBytes > 0) {
        txt = stFmt("Out of Sync ({1})", fmtBytes(st.needBytes));
    } else if (st.state == "idle" && st.receiveOnlyChangedFiles > 0) {
        txt = "Local Additions";
    }
    return txt;
}

// A device's one-line state.
static std::string stDeviceStateText(const Snapshot& s, const DeviceCfg& d) {
    if (d.paused) return "Paused";
    auto it = s.connections.find(d.id);
    if (it == s.connections.end() || !it->second.connected) {
        std::string ls = (it != s.connections.end()) ? stAgo(it->second.lastSeen) : trDyn("never");
        return stFmt("Disconnected, last seen {1}", ls);
    }
    const nanost::DeviceConn& c = it->second;
    char buf[48]; snprintf(buf, sizeof(buf), "%.0f%%", c.completion);
    if (c.completion < 0.0) return "Connected";   // not known how much it has
    if (c.completion >= 99.95) return "Up to Date";
    return stFmt("Syncing ({1})", buf);
}

// ---- root --------------------------------------------------------------------------------

void NanoMenu::stOpenRoot() {
    Ps3Level lvl; buildStRoot(lvl);
    stPush(lvl);
    stWorkerStart();
}

void NanoMenu::buildStRoot(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_ROOT;
    out.title = trDyn("Syncthing");
    const Snapshot& s = mStShown;
    const bool enabled = stEnabled();

    if (!stInstalled()) {
        out.items.push_back(stInfoRow("Not Installed", "", "This build does not include the Syncthing service."));
        return;
    }
    out.items.push_back(stToggleRow("Syncthing", STR_ENABLED, enabled,
        "Keeps this device's folders in sync with your other devices. Runs in the background, including while games and apps are open."));

    std::string status, statusDesc;
    if (!enabled)            { status = "Stopped"; }
    else if (!s.apiOk) {
        // It runs, but its web interface's settings keep this menu out.
        status = s.error == nanost::Client::kWebGuiElsewhere ? "Unavailable" : "Starting...";
        // The platform's reason when it has one (Linux: the session could not start the daemon),
        // else the client's.
        statusDesc = nanoseam::syncthingpaths::serviceProblem();
        if (statusDesc.empty()) statusDesc = s.error == "off" ? "" : s.error;
    }
    else {
        // The version is the value; uptime goes in the description so the row stays short in
        // the list themes (the DSi list fits about twenty characters beside a label).
        status = stFmt("Running {1}", s.version);
        statusDesc = (s.uptimeS >= 3600)
            ? stFmt("Up {1} h {2} min. ", std::to_string(s.uptimeS / 3600), std::to_string((s.uptimeS % 3600) / 60))
            : stFmt("Up {1} min. ", std::to_string(s.uptimeS / 60));
        int bad = 0;
        for (const std::string& l : s.listeners) if (l.find(": ok") == std::string::npos) bad++;
        if (bad) statusDesc += stFmt("{1} listener(s) failed; see Logs. ", std::to_string(bad));
        if (!s.discoveryErrors.empty()) statusDesc += stFmt("Discovery: {1}", s.discoveryErrors.front());
    }
    out.items.push_back(stInfoRow("Status", status, statusDesc));

    if (enabled && s.apiOk) {
        out.items.push_back(stRow("This Device", STR_THISDEVICE, s.options.deviceName.empty() ? trDyn("(unnamed)") : s.options.deviceName,
                                  stFmt("ID {1}. Select to show the full ID for pairing.", s.myID)));
        int syncing = 0;
        for (const FolderCfg& f : s.folders) {
            auto st = s.folderStatus.find(f.id);
            if (!f.paused && st != s.folderStatus.end() && (st->second.state == "syncing" || st->second.state == "scanning")) syncing++;
        }
        int connected = 0; for (const DeviceCfg& d : s.devices) { auto c = s.connections.find(d.id); if (c != s.connections.end() && c->second.connected) connected++; }
        out.items.push_back(stRow("Folders", STR_FOLDERS, syncing ? stFmt("{1} ({2} active)", std::to_string(s.folders.size()), std::to_string(syncing)) : std::to_string(s.folders.size()),
                                  "Folders shared with your other devices."));
        out.items.push_back(stRow("Devices", STR_DEVICES, stFmt("{1} ({2} connected)", std::to_string(s.devices.size()), std::to_string(connected)),
                                  "Other devices this one syncs with."));
        const int pending = (int)(s.pendingDevices.size() + s.pendingFolders.size());
        out.items.push_back(stRow("Pending Requests", STR_PENDING, pending ? std::to_string(pending) : "None",
                                  "Devices that want to connect and folders offered to this device."));
        out.items.push_back(stRow("Options", STR_OPTIONS, "", "Device name, discovery, relays, bandwidth limits."));
        const bool lanGui = nanost::openToNetwork(s.gui.address);
        out.items.push_back(stRow("Web Interface", STR_WEBGUI, lanGui ? "On" : "Off",
                                  lanGui ? stFmt("Open {1} from a browser on your network (sign-in required).", "http://" + stDeviceIp() + ":" + std::to_string(nanost::guiPort(s.gui.address)))
                                         : "Turn on to manage Syncthing from a browser on your network."));
        out.items.push_back(stRow("Restart Syncthing", STR_RESTART, ""));
        out.items.push_back(stRow("Logs", STR_LOG, ""));
    }
}

std::string NanoMenu::stDeviceIp() const {
    // wlan0's IPv4 from the routing table view, without spawning a shell.
    FILE* f = fopen("/proc/net/fib_trie", "r");
    if (!f) return "<device-ip>";
    char line[256]; std::string prev, found;
    while (fgets(line, sizeof(line), f)) {
        std::string l = line;
        if (l.find("/32 host LOCAL") != std::string::npos && !prev.empty()) {
            size_t p = prev.find_last_of(' ');
            std::string ip = (p == std::string::npos) ? prev : prev.substr(p + 1);
            while (!ip.empty() && (ip.back() == '\n' || ip.back() == ' ')) ip.pop_back();
            if (ip.rfind("127.", 0) != 0 && found.empty()) found = ip;
        }
        prev = l;
    }
    fclose(f);
    return found.empty() ? "<device-ip>" : found;
}

// ---- folders -----------------------------------------------------------------------------

void NanoMenu::buildStFolders(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_FOLDERS;
    out.title = trDyn("Folders");
    const Snapshot& s = mStShown;
    for (size_t i = 0; i < s.folders.size(); i++) {
        const FolderCfg& f = s.folders[i];
        Ps3Item it = stRow(f.label.empty() ? f.id : f.label, STR_FOLDER_ROW, stFolderStateText(s, f),
                           f.path + "  (" + trDyn(nanost::folderTypeLabel(f.type)) + ", " + stFmt(f.devices.size() == 1 ? "{1} device" : "{1} devices", std::to_string(f.devices.size())) + ")",
                           (int)i, f.id);
        it.iconTex = iconTexForIcon(62); it.nmapTex = nmapForIcon(62);   // folder glyph
        out.items.push_back(it);
    }
    out.items.push_back(stRow("Add Folder", STR_FOLDER_ADD, "", "Share a folder on this device with your other devices."));
}

// The editor works on mStFolderDraft: a copy of the stored folder (edits are sent as they are
// made, like the web GUI's Save on each field) or a new folder that is only sent by Save.
void NanoMenu::stOpenFolder(const std::string& id) {
    const auto& all = mStShown.folders;
    const auto it = std::find_if(all.begin(), all.end(), [&id](const FolderCfg& f) { return f.id == id; });
    if (it == all.end()) return;   // removed meanwhile: the draft is another folder's
    mStFolderDraft = *it; mStFolderIsNew = false;
    Ps3Level lvl; buildStFolder(lvl); stPush(lvl);
}

void NanoMenu::stAddFolder(const std::string& presetId, const std::string& presetLabel, const std::string& sharedWith) {
    mStFolderDraft = FolderCfg();
    mStFolderDraft.id = presetId.empty() ? nanost::newFolderId() : presetId;
    mStFolderDraft.label = presetLabel;
    mStFolderDraft.type = "sendreceive";
    std::vector<std::string> used;
    for (const FolderCfg& f : mStShown.folders) used.push_back(nanost::canonicalFolderPath(f.path));
    mStFolderDraft.path = nanost::freePath(nanoseam::syncthingpaths::defaultFolderRoot() + "/" +
                          nanoseam::syncthingpaths::folderNameFor(presetLabel, mStFolderDraft.id), used);   // both are the peer's words
    if (!sharedWith.empty()) mStFolderDraft.devices.push_back(sharedWith);
    mStFolderIsNew = true;
    Ps3Level lvl; buildStFolder(lvl); stPush(lvl);
}

void NanoMenu::buildStFolder(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_FOLDER;
    const Snapshot& s = mStShown;
    FolderCfg& f = mStFolderDraft;
    // Keep the draft of an existing folder in step with the daemon (another client may edit it).
    if (!mStFolderIsNew) for (const FolderCfg& x : s.folders) if (x.id == f.id) { f = x; break; }
    out.title = mStFolderIsNew ? trDyn("New Folder") : (f.label.empty() ? f.id : f.label);

    if (mStFolderIsNew) out.items.push_back(stRow("Save Folder", STR_FOLDER_SAVE, "", "Create the folder with the settings below."));
    out.items.push_back(stRow("Label", STR_FOLDER_LABEL, f.label.empty() ? "(none)" : f.label, "Shown on this device only."));
    if (mStFolderIsNew) out.items.push_back(stRow("Folder ID", STR_FOLDER_ID, f.id, "Must match the ID used on the other devices."));
    else                out.items.push_back(stInfoRow("Folder ID", f.id));
    out.items.push_back(stRow("Path", STR_FOLDER_PATH, f.path, mStFolderIsNew ? "Select to browse for a folder on this device." : "The folder on this device. Cannot be changed once created."));
    out.items.push_back(stRow("Folder Type", STR_FOLDER_TYPE, nanost::folderTypeLabel(f.type)));
    std::string shared;
    for (const std::string& id : f.devices) {
        if (id == s.myID) continue;   // the daemon lists this device itself on every folder
        std::string n = stShortId(id);
        for (const DeviceCfg& d : s.devices) if (d.id == id) n = d.name;
        shared += (shared.empty() ? "" : ", ") + n;
    }
    out.items.push_back(stRow("Shared With", STR_FOLDER_SHARE, shared.empty() ? trDyn("(no devices)") : shared, "Devices this folder is synced with."));
    std::string ver = "Custom";   // a type only the web interface offers
    for (int i = 0; i < 4; i++) if (f.versioningType == kStVersioning[i]) ver = kStVersioningLbl[i];
    ver = trDyn(ver.c_str());
    if (!f.versioningType.empty() && !f.versioningParam.empty()) ver += " (" + f.versioningParam + ")";
    out.items.push_back(stRow("File Versioning", STR_FOLDER_VERSIONING, ver, "Keep old copies of changed or deleted files."));
    if (!f.versioningType.empty() && f.versioningType != "external") {
        const char* what = f.versioningType == "trashcan" ? "Clean out after (days)" : f.versioningType == "simple" ? "Versions to keep" : "Maximum age (seconds)";
        out.items.push_back(stRow(what, STR_FOLDER_VERSIONING_PARAM, f.versioningParam.empty() ? "(default)" : f.versioningParam));
    }
    std::string rescan = "Custom";
    for (int i = 0; i < 5; i++) if (f.rescanIntervalS == kStRescanS[i]) rescan = kStRescanLbl[i];
    out.items.push_back(stRow("Full Rescan Interval", STR_FOLDER_RESCAN, rescan));
    out.items.push_back(stToggleRow("Watch for Changes", STR_FOLDER_WATCH, f.fsWatcherEnabled, "Notice changes as they happen instead of only at rescans."));
    out.items.push_back(stToggleRow("Ignore Permissions", STR_FOLDER_IGNPERMS, f.ignorePerms, "Recommended on Android storage."));
    if (!mStFolderIsNew) {
        out.items.push_back(stToggleRow("Paused", STR_FOLDER_PAUSED, f.paused));
        auto st = s.folderStatus.find(f.id);
        if (st != s.folderStatus.end()) {
            const nanost::FolderStatus& x = st->second;
            out.items.push_back(stInfoRow("State", stFolderStateText(s, f), x.error.empty() ? (x.stateChanged.empty() ? "" : stFmt("Since {1}", stAgo(x.stateChanged))) : x.error));
            out.items.push_back(stInfoRow("Global State", stFmt("{1}, {2} files", fmtBytes(x.globalBytes), std::to_string(x.globalFiles))));
            out.items.push_back(stInfoRow("Local State", stFmt("{1}, {2} files", fmtBytes(x.localBytes), std::to_string(x.localFiles))));
            if (x.needBytes > 0) out.items.push_back(stInfoRow("Out of Sync", stFmt("{1}, {2} files", fmtBytes(x.needBytes), std::to_string(x.needFiles))));
            if (x.pullErrors > 0) out.items.push_back(stInfoRow("Failed Items", std::to_string(x.pullErrors), "See Logs for the file names."));
        }
        out.items.push_back(stRow("Rescan Now", STR_FOLDER_RESCAN_NOW, ""));
        if (f.type == "sendonly")    out.items.push_back(stRow("Override Changes", STR_FOLDER_OVERRIDE, "", "Make the other devices match this folder's contents."));
        if (f.type == "receiveonly") out.items.push_back(stRow("Revert Local Changes", STR_FOLDER_REVERT, "", "Discard changes made on this device."));
        out.items.push_back(stRow("Ignore Patterns", STR_FOLDER_IGNORES, "", "Files and folders that are not synced."));
        out.items.push_back(stRow("Remove Folder", STR_FOLDER_REMOVE, "", "Stops syncing. Files on this device are kept."));
    }
}

// Puts an object back as it was, when its change was refused.
template <typename T>
static void stPutBack(std::vector<T>& all, const T& before) {
    for (T& x : all) if (x.id == before.id) x = before;
}

// The draft changed: a new folder is sent by Save, an existing one now, and only what changed. The
// screens are built from mStShown, so it takes the change too.
void NanoMenu::stCommitFolder(const njson::Value& change) {
    if (mStFolderIsNew) return;
    FolderCfg before;
    for (FolderCfg& x : mStShown.folders) if (x.id == mStFolderDraft.id) { before = x; x = mStFolderDraft; }
    stPost([id = mStFolderDraft.id, change](nanost::Client& c, std::string& err) { return c.patchFolder(id, change, err); },
           "Could not update the folder: ", [this, before](bool ok) { if (!ok) stPutBack(mStShown.folders, before); });
}

// The type and its one setting are one object to the daemon.
void NanoMenu::stSetVersioning(const std::string& type, const std::string& param) {
    FolderCfg& f = mStFolderDraft;
    const njson::Value v = nanost::withVersioning(f.raw.find("versioning"), type, param);
    f.versioningType = type; f.versioningParam = param;
    if (mStFolderIsNew) return;   // sent by Save
    f.raw.set("versioning") = v;
    stCommitFolder(stChange("versioning", v));
}

void NanoMenu::stFolderPathSelect(const std::string& path) {
    mFolderPickTarget = 0;
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == GS_FOLDERBROWSE) mPs3Stack.pop_back();
    // The browser hands back the FUSE view (/storage/...); the daemon needs the raw mount behind it.
    mStFolderDraft.path = nanost::canonicalFolderPath(path);
    if (mStFolderDraft.label.empty()) {
        size_t sl = path.find_last_of('/');
        mStFolderDraft.label = (sl == std::string::npos) ? path : path.substr(sl + 1);
    }
    stRefreshStackLevels(); mDisplayDirty = true;
}

// ---- devices -----------------------------------------------------------------------------

void NanoMenu::buildStDevices(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_DEVICES;
    out.title = trDyn("Devices");
    const Snapshot& s = mStShown;
    for (size_t i = 0; i < s.devices.size(); i++) {
        const DeviceCfg& d = s.devices[i];
        std::string desc = stShortId(d.id);
        auto c = s.connections.find(d.id);
        if (c != s.connections.end() && c->second.connected)
            desc += "  " + c->second.address + " (" + c->second.type + ")  " + stFmt("down {1}, up {2}", fmtBytes(c->second.inBytesTotal), fmtBytes(c->second.outBytesTotal));
        Ps3Item it = stRow(d.name.empty() ? stShortId(d.id) : d.name, STR_DEVICE_ROW, stDeviceStateText(s, d), desc, (int)i, d.id);
        it.iconTex = iconTexForIcon(6); it.nmapTex = nmapForIcon(6);   // network glyph
        out.items.push_back(it);
    }
    out.items.push_back(stRow("Add Device", STR_DEVICE_ADD, "", "Pair with another device by its Device ID."));
}

void NanoMenu::stOpenDevice(const std::string& id) {
    const auto& all = mStShown.devices;
    const auto it = std::find_if(all.begin(), all.end(), [&id](const DeviceCfg& d) { return d.id == id; });
    if (it == all.end()) return;
    mStDeviceDraft = *it; mStDeviceIsNew = false;
    Ps3Level lvl; buildStDevice(lvl); stPush(lvl);
}

// Adding starts with the ID, since nothing else makes sense without it; the editor opens once a
// well-formed ID has been typed (or accepted from a pending request).
void NanoMenu::stAddDevice(const std::string& presetId, const std::string& presetName, const std::string& presetAddress) {
    auto open = [this](const std::string& id, const std::string& name, const std::string& addr) {
        mStDeviceDraft = DeviceCfg();
        mStDeviceDraft.id = id; mStDeviceDraft.name = name;
        mStDeviceDraft.addresses = { "dynamic" };
        if (!addr.empty() && addr != "dynamic") mStDeviceDraft.addresses.push_back(addr);
        mStDeviceDraft.compression = "metadata";
        mStDeviceIsNew = true;
        Ps3Level lvl; buildStDevice(lvl); stPush(lvl);
    };
    if (!presetId.empty()) { open(presetId, presetName, presetAddress); return; }
    // A refused ID is there again the next time, once, to be corrected: it is long to type.
    const std::string refused = mStRefusedId;
    mStRefusedId.clear();
    stOpenText("Device ID of the other device (shown in its Syncthing)", refused, [this, open](const std::string& val) {
        std::string id;
        if (!nanost::normaliseDeviceId(val, id)) { mStRefusedId = val; feInfoDialog(trDyn("Syncthing"), trDyn("That is not a valid Device ID. It is 56 letters and digits, usually shown in groups of 7.")); return; }
        for (const DeviceCfg& d : mStShown.devices) if (d.id == id) { feInfoDialog(trDyn("Syncthing"), trDyn("That device is already added.")); return; }
        if (id == mStShown.myID) { feInfoDialog(trDyn("Syncthing"), trDyn("That is this device's own ID.")); return; }
        open(id, "", "");
    });
}

void NanoMenu::buildStDevice(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_DEVICE;
    const Snapshot& s = mStShown;
    DeviceCfg& d = mStDeviceDraft;
    if (!mStDeviceIsNew) for (const DeviceCfg& x : s.devices) if (x.id == d.id) { d = x; break; }
    out.title = mStDeviceIsNew ? trDyn("New Device") : (d.name.empty() ? stShortId(d.id) : d.name);

    if (mStDeviceIsNew) out.items.push_back(stRow("Save Device", STR_DEVICE_SAVE, "", "Add the device with the settings below. The other device must add this one too."));
    out.items.push_back(stRow("Name", STR_DEVICE_NAME, d.name.empty() ? "(from the device)" : d.name, "Shown on this device only."));
    out.items.push_back(stInfoRow("Device ID", stShortId(d.id) + "...", stWrapId(d.id)));
    std::string addrs;
    for (const std::string& a : d.addresses) addrs += (addrs.empty() ? "" : ", ") + a;
    out.items.push_back(stRow("Addresses", STR_DEVICE_ADDR, addrs.empty() ? "dynamic" : addrs, "dynamic finds the device by discovery; add tcp://host:22000 for a fixed address."));
    std::string comp = "Metadata Only";
    for (int i = 0; i < 3; i++) if (d.compression == kStCompression[i]) comp = kStCompressionLbl[i];
    out.items.push_back(stRow("Compression", STR_DEVICE_COMPRESSION, comp));
    out.items.push_back(stToggleRow("Introducer", STR_DEVICE_INTRODUCER, d.introducer, "Add the devices this device is connected to automatically."));
    out.items.push_back(stToggleRow("Auto Accept Folders", STR_DEVICE_AUTOACCEPT, d.autoAcceptFolders, "Accept folders this device offers without asking."));
    std::string shared;
    for (const FolderCfg& f : s.folders) for (const std::string& id : f.devices) if (id == d.id) shared += (shared.empty() ? "" : ", ") + (f.label.empty() ? f.id : f.label);
    out.items.push_back(stRow("Shared Folders", STR_DEVICE_SHARE, shared.empty() ? "(none)" : shared, "Folders synced with this device."));
    if (!mStDeviceIsNew) {
        out.items.push_back(stToggleRow("Paused", STR_DEVICE_PAUSED, d.paused));
        auto c = s.connections.find(d.id);
        if (c != s.connections.end()) {
            const nanost::DeviceConn& x = c->second;
            out.items.push_back(stInfoRow("Connection", x.connected ? x.address + " (" + x.type + ")" : "Disconnected", x.connected ? "" : stFmt("Last seen {1}", stAgo(x.lastSeen))));
            if (x.connected) {
                out.items.push_back(stInfoRow("Version", x.clientVersion.empty() ? "(unknown)" : x.clientVersion));
                out.items.push_back(stInfoRow("Transferred", stFmt("down {1}, up {2}", fmtBytes(x.inBytesTotal), fmtBytes(x.outBytesTotal))));
                char buf[32]; snprintf(buf, sizeof(buf), "%.1f%%", x.completion);
                out.items.push_back(stInfoRow("Completion", x.completion < 0.0 ? "Unknown" : buf, "How much of the shared data this device has."));
            }
        }
        out.items.push_back(stRow("Remove Device", STR_DEVICE_REMOVE, "", "Stops syncing with this device. Folders stay on this device."));
    }
}

void NanoMenu::stCommitDevice(const njson::Value& change) {
    if (mStDeviceIsNew) return;
    DeviceCfg before;
    for (DeviceCfg& x : mStShown.devices) if (x.id == mStDeviceDraft.id) { before = x; x = mStDeviceDraft; }
    stPost([id = mStDeviceDraft.id, change](nanost::Client& c, std::string& err) { return c.patchDevice(id, change, err); },
           "Could not update the device: ", [this, before](bool ok) { if (!ok) stPutBack(mStShown.devices, before); });
}

// ---- share (multi-select) ------------------------------------------------------------------
//
// mStShareFolderMode true: choosing the devices a folder (mStFolderDraft) is shared with.
// false: choosing the folders a device (mStDeviceDraft) is shared with (edits each folder).

void NanoMenu::buildStShare(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_SHARE;
    const Snapshot& s = mStShown;
    if (mStShareFolderMode) {
        out.title = trDyn("Shared With");
        for (const DeviceCfg& d : s.devices) {
            bool on = false; for (const std::string& id : mStFolderDraft.devices) if (id == d.id) on = true;
            out.items.push_back(stToggleRow(d.name.empty() ? stShortId(d.id) : d.name, STR_SHARE_TOGGLE, on, stShortId(d.id)));
            out.items.back().payloadStr = d.id;
        }
        if (s.devices.empty()) out.items.push_back(stInfoRow("No Devices", "", "Add a device first, then share this folder with it."));
    } else {
        out.title = trDyn("Shared Folders");
        for (const FolderCfg& f : s.folders) {
            bool on = false; for (const std::string& id : f.devices) if (id == mStDeviceDraft.id) on = true;
            out.items.push_back(stToggleRow(f.label.empty() ? f.id : f.label, STR_SHARE_TOGGLE, on, f.path));
            out.items.back().payloadStr = f.id;
        }
        if (s.folders.empty()) out.items.push_back(stInfoRow("No Folders", "", "Add a folder first, then share it with this device."));
    }
}

// Opens the screen, on the row of ID when it is there.
void NanoMenu::stOpenShare(bool folderMode, const std::string& id) {
    mStShareFolderMode = folderMode;
    Ps3Level lvl; buildStShare(lvl);
    for (size_t i = 0; i < lvl.items.size() && !id.empty(); i++) if (lvl.items[i].payloadStr == id) lvl.sel = (int)i;
    stPush(lvl);
}

// Shares with the device (or, on a device's screen, the folder) of the row, or stops sharing.
void NanoMenu::stShareToggle(const std::string& id) {
    const auto flip = [](std::vector<std::string>& v, const std::string& dev) {
        const auto it = std::find(v.begin(), v.end(), dev);
        if (it != v.end()) { v.erase(it); return false; }
        v.push_back(dev);
        return true;
    };
    if (!mStShareFolderMode && mStDeviceIsNew) { feInfoDialog(trDyn("Syncthing"), trDyn("Save the device first, then choose the folders to share.")); return; }
    if (mStShareFolderMode && mStFolderIsNew) {
        flip(mStFolderDraft.devices, id);   // sent by Save
    } else {
        const std::string folder = mStShareFolderMode ? mStFolderDraft.id : id;
        const std::string device = mStShareFolderMode ? id : mStDeviceDraft.id;
        for (FolderCfg& f : mStShown.folders) {
            if (f.id != folder) continue;
            const FolderCfg before = f;
            const bool on = flip(f.devices, device);
            stPost([folder, device, on](nanost::Client& c, std::string& err) { return c.shareFolder(folder, device, on, err); },
                   "Could not update the folder: ", [this, before](bool ok) { if (!ok) stPutBack(mStShown.folders, before); });
            break;
        }
    }
    stRefreshStackLevels(); mDisplayDirty = true;
}

// ---- pending -----------------------------------------------------------------------------

void NanoMenu::buildStPending(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_PENDING;
    out.title = trDyn("Pending Requests");
    const Snapshot& s = mStShown;
    for (size_t i = 0; i < s.pendingDevices.size(); i++) {
        const nanost::PendingDevice& p = s.pendingDevices[i];
        out.items.push_back(stRow(p.name.empty() ? stShortId(p.id) : p.name, STR_PENDING_DEVICE, "Wants to connect",
                                  stFmt("{1} from {2}", stShortId(p.id), p.address) + ", " + stAgo(p.time), (int)i, p.id));
    }
    for (size_t i = 0; i < s.pendingFolders.size(); i++) {
        const nanost::PendingFolder& p = s.pendingFolders[i];
        out.items.push_back(stRow(p.label.empty() ? p.id : p.label, STR_PENDING_FOLDER, "Folder offered",
                                  stFmt("Offered by {1}", p.offeredByName) + ", " + stAgo(p.time), (int)i, p.offeredBy + " " + p.id));
    }
    if (out.items.empty()) out.items.push_back(stInfoRow("No Pending Requests", "", "Requests from other devices appear here."));
}

// ---- options -----------------------------------------------------------------------------

void NanoMenu::buildStOptions(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_OPTIONS;
    out.title = trDyn("Options");
    const nanost::Options& o = mStShown.options;
    out.items.push_back(stRow("Device Name", STR_OPT_NAME, o.deviceName.empty() ? "(unnamed)" : o.deviceName, "How this device appears on your other devices."));
    std::string listen; for (const std::string& a : o.listenAddresses) listen += (listen.empty() ? "" : ", ") + a;
    out.items.push_back(stRow("Listen Addresses", STR_OPT_LISTEN, listen.empty() ? "default" : listen, "default listens on tcp and quic port 22000 and uses relays."));
    out.items.push_back(stToggleRow("Global Discovery", STR_OPT_GLOBAL, o.globalAnnounceEnabled, "Find devices over the internet through the public discovery servers."));
    out.items.push_back(stToggleRow("Local Discovery", STR_OPT_LOCAL, o.localAnnounceEnabled, "Find devices on the same network."));
    out.items.push_back(stToggleRow("Relaying", STR_OPT_RELAYS, o.relaysEnabled, "Connect through public relays when a direct connection is not possible."));
    out.items.push_back(stToggleRow("NAT Traversal", STR_OPT_NAT, o.natEnabled, "Ask the router to forward the sync port (UPnP / NAT-PMP)."));
    out.items.push_back(stRow("Download Limit", STR_OPT_RECV, o.maxRecvKbps > 0 ? std::to_string(o.maxRecvKbps) + " KiB/s" : trDyn("Unlimited")));
    out.items.push_back(stRow("Upload Limit", STR_OPT_SEND, o.maxSendKbps > 0 ? std::to_string(o.maxSendKbps) + " KiB/s" : trDyn("Unlimited")));
    out.items.push_back(stToggleRow("Apply Limits on LAN", STR_OPT_LANLIMIT, o.limitBandwidthInLan));
    out.items.push_back(stRow("Concurrent Scans", STR_OPT_CONCURRENCY, o.maxFolderConcurrency > 0 ? std::to_string(o.maxFolderConcurrency) : "Automatic", "Folders scanned or synced at the same time. Lower saves memory."));
    out.items.push_back(stRow("Minimum Free Space", STR_OPT_MINFREE, o.minHomeDiskFree, "Pause syncing when the storage falls below this."));
    out.items.push_back(stToggleRow("Anonymous Usage Reporting", STR_OPT_UR, o.urAccepted, "Send anonymous usage statistics to the Syncthing project."));
}

// One option changed: `changed` is what the screen shows from now on, {key: value} what is sent.
void NanoMenu::stCommitOption(const nanost::Options& changed, const char* key, const njson::Value& value) {
    const nanost::Options before = mStShown.options;
    mStShown.options = changed;
    stPost([change = stChange(key, value)](nanost::Client& c, std::string& err) { return c.patchOptions(change, err); },
           "Could not save the options: ", [this, before](bool ok) { if (!ok) mStShown.options = before; });
}

// ---- ignore patterns ---------------------------------------------------------------------

void NanoMenu::buildStIgnores(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_IGNORES;
    out.title = trDyn("Ignore Patterns");
    if (!mStIgnoresRead) { out.items.push_back(stInfoRow("Loading...", "")); return; }
    for (size_t i = 0; i < mStIgnores.size(); i++)
        out.items.push_back(stRow(mStIgnores[i], STR_IGNORE_ROW, "", "", (int)i, mStIgnores[i]));
    out.items.push_back(stRow("Add Pattern", STR_IGNORE_ADD, "", "Examples: *.tmp   (?d).DS_Store   /Cache"));
}

void NanoMenu::stOpenIgnores() {
    const std::string id = mStFolderDraft.id;
    mStIgnoresOf = id; mStIgnores.clear(); mStIgnoresRead = false;
    Ps3Level lvl; buildStIgnores(lvl); stPush(lvl);
    auto lines = std::make_shared<std::vector<std::string>>();
    stPost([id, lines](nanost::Client& c, std::string& err) { return c.getIgnores(id, *lines, err); },
           "Could not read the ignore patterns: ", [this, id, lines](bool ok) {
        if (mStIgnoresOf != id) return;
        if (ok) { mStIgnores = *lines; mStIgnoresRead = true; }
        else if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == ST_IGNORES) mPs3Stack.pop_back();
    });
}

// One edit (nanost::editIgnores), made in the list as the daemon has it now. The screen shows the
// list that was saved, so a refused edit never looks made.
void NanoMenu::stEditIgnores(int at, const std::string& was, const std::string& now) {
    const std::string id = mStIgnoresOf;
    auto lines = std::make_shared<std::vector<std::string>>();
    stPost([id, lines, at, was, now](nanost::Client& c, std::string& err) {
               if (!c.getIgnores(id, *lines, err)) return false;
               return !nanost::editIgnores(*lines, at, was, now) || c.setIgnores(id, *lines, err);
           },
           "Could not save the ignore patterns: ", [this, id, lines](bool ok) {
        if (ok && mStIgnoresOf == id) mStIgnores = *lines;
    });
}

// ---- log ---------------------------------------------------------------------------------

void NanoMenu::buildStLog(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = ST_LOG;
    out.title = trDyn("Syncthing Log");
    const Snapshot& s = mStShown;
    const std::vector<std::string>& lines = s.log;
    if (!s.logRead) {   // the worker reads it while this screen is open
        const std::string& err = s.apiOk ? s.logError : s.error;
        out.items.push_back(s.apiOk && err.empty() ? stInfoRow("Loading...", "") : stInfoRow("Log unavailable", "", err));
        return;
    }
    for (size_t i = 0; i < lines.size(); i++) {
        Ps3Item it = stInfoRow(lines[i], "");
        it.iconR = it.iconG = it.iconB = 0.85f;
        out.items.push_back(it);
    }
    if (lines.empty()) out.items.push_back(stInfoRow("(empty)", ""));
    out.sel = out.items.empty() ? 0 : (int)out.items.size() - 1;   // newest at the bottom, start there
}

// ---- choosers and confirms ---------------------------------------------------------------

void NanoMenu::stOpenChooser(int key, const std::string& title, const std::vector<std::string>& opts, int sel) {
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 1; mPs3DlgThemeKey = key;
    mPs3DlgTitle = trDyn(title.c_str()); mPs3DlgBody.clear();
    for (const std::string& o : opts) { mPs3DlgOptions.push_back(trDyn(o.c_str())); mPs3DlgSwatch.push_back(-1); }
    mPs3DlgSel = (sel >= 0 && sel < (int)opts.size()) ? sel : 0; mPs3DlgOrigSel = mPs3DlgSel;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(6);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgBlurValid = false;
}

void NanoMenu::stOpenConfirm(int key, const std::string& title, const std::string& body, const char* action) {
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 1; mPs3DlgThemeKey = key;
    mPs3DlgTitle = trDyn(title.c_str()); mPs3DlgBody = trDyn(body.c_str());
    mPs3DlgOptions.push_back(trDyn("Cancel")); mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back(trDyn(action)); mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(6);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgBlurValid = false;
}

// A text field through the OSK, prefilled with the current value.
void NanoMenu::stOpenText(const std::string& prompt, const std::string& prefill, std::function<void(const std::string&)> onSubmit) {
    openOskForPassword(trDyn(prompt.c_str()), std::move(onSubmit));
    mOskPasswordMode = false; mOskPlaintext = true;
    mOskQuery = prefill; mOsk.caret = (int)mOskQuery.size();
}

static bool stHasFolder(const Snapshot& s, const std::string& id) {
    for (const FolderCfg& f : s.folders) if (f.id == id) return true;
    return false;
}

// The web interface's address or sign-in, for on and for off: the daemon may keep listening on the old
// address until it starts again.
static bool stMoveWebGui(nanost::Client& c, const njson::Value& change, std::string& err) {
    if (!c.patchGui(change, err)) return false;
    property_set(kStRestartProp, "1");
    return true;
}

// The options offered, and the current value too when it is none of them: it is highlighted, so that
// closing the chooser with A changes nothing.
static std::vector<std::string> stWithCurrent(std::vector<std::string> opts, int cur, const char* current) {
    if (cur < 0) opts.push_back(current);
    return opts;
}

bool NanoMenu::stDialogResult(int key, int sel) {
    if (key < ST_DLG_FOLDER_TYPE || key > ST_DLG_LAST) return false;
    switch (key) {
        // An option past the list's own is what the web interface set and this menu doesn't offer: it stays.
        case ST_DLG_FOLDER_TYPE:
            if (sel >= 0 && sel < 3 && mStFolderDraft.type != kStFolderTypes[sel]) {
                mStFolderDraft.type = kStFolderTypes[sel];
                stCommitFolder(stChange("type", stText(mStFolderDraft.type)));
            }
            break;
        case ST_DLG_VERSIONING:
            if (sel >= 0 && sel < 4 && mStFolderDraft.versioningType != kStVersioning[sel]) stSetVersioning(kStVersioning[sel], "");
            break;
        case ST_DLG_RESCAN:
            if (sel >= 0 && sel < 5) {
                mStFolderDraft.rescanIntervalS = kStRescanS[sel];
                stCommitFolder(stChange("rescanIntervalS", njson::Value::makeNumber(kStRescanS[sel])));
            }
            break;
        case ST_DLG_COMPRESSION:
            if (sel >= 0 && sel < 3) {
                mStDeviceDraft.compression = kStCompression[sel];
                stCommitDevice(stChange("compression", stText(mStDeviceDraft.compression)));
            }
            break;
        case ST_DLG_REMOVE_FOLDER:
            if (sel == 1) {
                const std::string id = mStFolderDraft.id;
                stPost([id](nanost::Client& c, std::string& err) { return c.removeFolder(id, err); }, "Could not remove the folder: ", [this, id](bool ok) {
                    if (ok && mStFolderDraft.id == id && !mPs3Stack.empty() && mPs3Stack.back().screenKind == ST_FOLDER) mPs3Stack.pop_back();
                });
            }
            break;
        case ST_DLG_REMOVE_DEVICE:
            if (sel == 1) {
                const std::string id = mStDeviceDraft.id;
                stPost([id](nanost::Client& c, std::string& err) { return c.removeDevice(id, err); }, "Could not remove the device: ", [this, id](bool ok) {
                    if (ok && mStDeviceDraft.id == id && !mPs3Stack.empty() && mPs3Stack.back().screenKind == ST_DEVICE) mPs3Stack.pop_back();
                });
            }
            break;
        case ST_DLG_PENDING: {
            // Options: 0 Accept, 1 Ignore, 2 Cancel, for the request the chooser was opened on (the list
            // behind it is refreshed every 2 s and may hold others by now).
            const nanost::PendingDevice& d = mStPendingDevice;
            const nanost::PendingFolder& f = mStPendingFolder;
            if (sel == 0) {
                if (mStPendingIsDevice) stAddDevice(d.id, d.name, d.address);
                else if (stHasFolder(mStShown, f.id)) { stOpenFolder(f.id); stOpenShare(true, f.offeredBy); }
                else stAddFolder(f.id, f.label, f.offeredBy);
            } else if (sel == 1) {
                stPost([isDevice = mStPendingIsDevice, d, f](nanost::Client& c, std::string& err) {
                    return isDevice ? c.dismissPendingDevice(d.id, err) : c.dismissPendingFolder(f.id, f.offeredBy, err);
                }, "");
            }
            break;
        }
        case ST_DLG_CONFIRM:
            if (sel != 1) break;
            if (mStConfirmRow == STR_RESTART) {
                stPost([](nanost::Client& c, std::string& err) { return c.restart(err); }, "Could not restart: ");
            } else {
                stPost([id = mStFolderDraft.id, revert = mStConfirmRow == STR_FOLDER_REVERT](nanost::Client& c, std::string& err) {
                    return revert ? c.revertFolder(id, err) : c.overrideFolder(id, err);
                }, "Could not update the folder: ");
            }
            break;
        case ST_DLG_WEBGUI: {
            // 0 = Off (loopback only), 1 = On (all interfaces, sign-in required), on the port it has
            const std::string port = ":" + std::to_string(nanost::guiPort(mStShown.gui.address));
            if (sel == 0) {
                stPost([change = stChange("address", stText("127.0.0.1" + port))](nanost::Client& c, std::string& err) {
                    return stMoveWebGui(c, change, err);
                }, "Could not change the web interface: ");
            } else if (sel == 1) {
                stOpenText("Username for the web interface", mStShown.gui.user.empty() ? "thimsy" : mStShown.gui.user, [this, port](const std::string& user) {
                    if (user.empty()) return;
                    stOpenText("Password for the web interface", "", [this, user, port](const std::string& pw) {
                        if (pw.size() < 8) { feInfoDialog(trDyn("Syncthing"), trDyn("The web interface needs a password of at least 8 characters when it is open to the network.")); return; }
                        njson::Value change = stChange("address", stText("0.0.0.0" + port));
                        change.set("user") = stText(user);
                        change.set("password") = stText(pw);   // the daemon hashes it
                        stPost([change](nanost::Client& c, std::string& err) { return stMoveWebGui(c, change, err); },
                               "Could not change the web interface: ");
                    });
                    mOskPasswordMode = true; mOskPlaintext = false;
                });
            }
            break;
        }
        case ST_DLG_IGNORE_ROW:
            // 0 Edit, 1 Remove, 2 Cancel for the pattern the chooser was opened on
            if (sel == 0) {
                stOpenText("Ignore pattern", mStIgnoreText, [this, at = mStIgnoreIdx, was = mStIgnoreText](const std::string& v) { stEditIgnores(at, was, v); });
            } else if (sel == 1) {
                stEditIgnores(mStIgnoreIdx, mStIgnoreText, "");
            }
            break;
        default: break;
    }
    stRefreshStackLevels(); mDisplayDirty = true;
    return true;
}

// ---- row dispatch (from ps3XmbSelect on a PS3_ST_ROW) -----------------------------------------

void NanoMenu::stSelectRow(const Ps3Item& it) {
    const Snapshot& s = mStShown;
    switch (it.a) {
        case STR_INFO: return;

        // root
        case STR_ENABLED: {
            const bool on = !stEnabled();
            property_set(kStEnabledProp, on ? "1" : "0");
            ALOGI("syncthing: %s", on ? "enabled" : "disabled");
            if (!on) mStShown = Snapshot();
            stRefreshSoon(); stRefreshStackLevels(); mDisplayDirty = true;
            return;
        }
        case STR_THISDEVICE:
            feInfoDialog(s.options.deviceName.empty() ? trDyn("This Device") : s.options.deviceName.c_str(),
                         trDyn("Device ID") + ("\n" + stWrapId(s.myID) + "\n\n") + trDyn("Enter this ID on another device to pair it. Devices that add this ID show up under Pending Requests."));
            return;
        case STR_FOLDERS: { Ps3Level lvl; buildStFolders(lvl); stPush(lvl); return; }
        case STR_DEVICES: { Ps3Level lvl; buildStDevices(lvl); stPush(lvl); return; }
        case STR_PENDING: { Ps3Level lvl; buildStPending(lvl); stPush(lvl); return; }
        case STR_OPTIONS: { Ps3Level lvl; buildStOptions(lvl); stPush(lvl); return; }
        case STR_LOG: {
            Ps3Level lvl; buildStLog(lvl); stPush(lvl);
            if (mStWantLog) mStWantLog->store(true);
            stRefreshSoon();
            return;
        }
        case STR_RESTART: mStConfirmRow = it.a; stOpenConfirm(ST_DLG_CONFIRM, "Restart Syncthing", "Syncing pauses for a few seconds while the service restarts.", "Restart"); return;
        case STR_WEBGUI: {
            stOpenChooser(ST_DLG_WEBGUI, "Web Interface", { "Off (this device only)", "On (available on the network)" }, nanost::openToNetwork(s.gui.address) ? 1 : 0);
            mPs3DlgBody = trDyn("When it is on, anyone on your network can open the sign-in page, and the connection is not encrypted. Use it only on a network you trust.");
            return;
        }

        // folders
        case STR_FOLDER_ROW: stOpenFolder(it.payloadStr); return;
        case STR_FOLDER_ADD: stAddFolder("", "", ""); return;
        case STR_FOLDER_SAVE: {
            FolderCfg& f = mStFolderDraft;
            if (f.path.empty()) { feInfoDialog(trDyn("Syncthing"), trDyn("Choose a path for the folder first.")); return; }
            f.path = nanost::canonicalFolderPath(f.path);
            if (!nanost::isSupportedFolderPath(f.path)) { feInfoDialog(trDyn("Syncthing"), trDyn("Choose a folder on internal storage or on an SD card.")); return; }
            // FAT cards store no permission bits; syncing them would flag every file as changed. A
            // pulled card leaves the folder in "path missing" until the next full rescan, so keep
            // that rescan at most ten minutes away.
            if (nanost::isRemovableFolderPath(f.path)) {
                f.ignorePerms = true;
                if (f.rescanIntervalS <= 0 || f.rescanIntervalS > 600) f.rescanIntervalS = 600;
            }
            if (mStSaving) return;
            mStSaving = true;
            stPost([f](nanost::Client& c, std::string& err) { return c.addFolder(f, err); }, "Could not create the folder: ", [this, id = f.id](bool ok) {
                mStSaving = false;
                if (!ok || !mStFolderIsNew || mStFolderDraft.id != id) return;
                mStFolderIsNew = false;
                if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == ST_FOLDER) mPs3Stack.pop_back();
            });
            return;
        }
        case STR_FOLDER_LABEL:
            stOpenText("Folder label", mStFolderDraft.label, [this](const std::string& v) { mStFolderDraft.label = v; stCommitFolder(stChange("label", stText(v))); stRefreshStackLevels(); });
            return;
        case STR_FOLDER_ID:
            stOpenText("Folder ID (letters, digits, dashes)", mStFolderDraft.id, [this](const std::string& v) {
                std::string id; for (char ch : v) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.') id += ch;
                if (id.find_first_not_of('.') != std::string::npos) mStFolderDraft.id = id;
                stRefreshStackLevels();
            });
            return;
        case STR_FOLDER_PATH:
            if (!mStFolderIsNew) return;
            mFolderPickTarget = 6;   // PS3_GS_SELFOLDER -> stFolderPathSelect
            { std::vector<Ps3Item> ps = ps3CurItems(); int pSel = ps3CurSel();
              Ps3Level lvl; buildFolderBrowser("", lvl); mPs3Stack.push_back(lvl);
              mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
              mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
              mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f; }
            return;
        case STR_FOLDER_TYPE: {
            int cur = -1; for (int i = 0; i < 3; i++) if (mStFolderDraft.type == kStFolderTypes[i]) cur = i;
            stOpenChooser(ST_DLG_FOLDER_TYPE, "Folder Type", stWithCurrent({ "Send & Receive", "Send Only", "Receive Only" }, cur, nanost::folderTypeLabel(mStFolderDraft.type)), cur < 0 ? 3 : cur);
            return;
        }
        case STR_FOLDER_SHARE: stOpenShare(true, ""); return;
        case STR_FOLDER_VERSIONING: {
            int cur = -1; for (int i = 0; i < 4; i++) if (mStFolderDraft.versioningType == kStVersioning[i]) cur = i;
            stOpenChooser(ST_DLG_VERSIONING, "File Versioning", stWithCurrent({ kStVersioningLbl[0], kStVersioningLbl[1], kStVersioningLbl[2], kStVersioningLbl[3] }, cur, "Custom"), cur < 0 ? 4 : cur);
            return;
        }
        case STR_FOLDER_VERSIONING_PARAM:
            stOpenText(it.label, mStFolderDraft.versioningParam, [this](const std::string& v) {
                std::string n; for (char ch : v) if (isdigit((unsigned char)ch)) n += ch;
                stSetVersioning(mStFolderDraft.versioningType, n); stRefreshStackLevels();
            });
            return;
        case STR_FOLDER_RESCAN: {
            int cur = -1; for (int i = 0; i < 5; i++) if (mStFolderDraft.rescanIntervalS == kStRescanS[i]) cur = i;
            stOpenChooser(ST_DLG_RESCAN, "Full Rescan Interval", stWithCurrent({ kStRescanLbl[0], kStRescanLbl[1], kStRescanLbl[2], kStRescanLbl[3], kStRescanLbl[4] }, cur, "Custom"), cur < 0 ? 5 : cur);
            return;
        }
        case STR_FOLDER_WATCH:    { bool& v = mStFolderDraft.fsWatcherEnabled; v = !v; stCommitFolder(stChange("fsWatcherEnabled", stBool(v))); break; }
        case STR_FOLDER_IGNPERMS: { bool& v = mStFolderDraft.ignorePerms; v = !v; stCommitFolder(stChange("ignorePerms", stBool(v))); break; }
        case STR_FOLDER_PAUSED:   { bool& v = mStFolderDraft.paused; v = !v; stCommitFolder(stChange("paused", stBool(v))); break; }
        case STR_FOLDER_RESCAN_NOW:
            stPost([id = mStFolderDraft.id](nanost::Client& c, std::string& err) { return c.rescanFolder(id, err); }, "Could not update the folder: ");
            break;
        // Both undo somebody's changes, on this device or on the others, so they ask first.
        case STR_FOLDER_OVERRIDE: mStConfirmRow = it.a; stOpenConfirm(ST_DLG_CONFIRM, "Override Changes", "Make the other devices match this folder's contents.", "Override Changes"); return;
        case STR_FOLDER_REVERT:   mStConfirmRow = it.a; stOpenConfirm(ST_DLG_CONFIRM, "Revert Local Changes", "Discard changes made on this device.", "Revert Local Changes"); return;
        case STR_FOLDER_IGNORES:    stOpenIgnores(); return;
        case STR_FOLDER_REMOVE:
            stOpenConfirm(ST_DLG_REMOVE_FOLDER, stFmt("Remove {1}", mStFolderDraft.label.empty() ? mStFolderDraft.id : mStFolderDraft.label),
                          "This device stops syncing the folder. The files already on this device are kept.", "Remove");
            return;

        // devices
        case STR_DEVICE_ROW: stOpenDevice(it.payloadStr); return;
        case STR_DEVICE_ADD: stAddDevice("", "", ""); return;
        case STR_DEVICE_SAVE: {
            if (mStSaving) return;
            mStSaving = true;
            stPost([d = mStDeviceDraft](nanost::Client& c, std::string& err) { return c.addDevice(d, err); }, "Could not add the device: ", [this, id = mStDeviceDraft.id](bool ok) {
                mStSaving = false;
                if (!ok || !mStDeviceIsNew || mStDeviceDraft.id != id) return;
                mStDeviceIsNew = false;
                if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == ST_DEVICE) mPs3Stack.pop_back();
            });
            return;
        }
        case STR_DEVICE_NAME:
            stOpenText("Device name", mStDeviceDraft.name, [this](const std::string& v) { mStDeviceDraft.name = v; stCommitDevice(stChange("name", stText(v))); stRefreshStackLevels(); });
            return;
        case STR_DEVICE_ADDR: {
            std::string cur; for (const std::string& a : mStDeviceDraft.addresses) cur += (cur.empty() ? "" : ", ") + a;
            stOpenText("Addresses (comma separated; dynamic or tcp://host:22000)", cur, [this](const std::string& v) {
                mStDeviceDraft.addresses = stList(v, "dynamic");
                stCommitDevice(stChange("addresses", stTexts(mStDeviceDraft.addresses))); stRefreshStackLevels();
            });
            return;
        }
        case STR_DEVICE_COMPRESSION: {
            int cur = 0; for (int i = 0; i < 3; i++) if (mStDeviceDraft.compression == kStCompression[i]) cur = i;
            stOpenChooser(ST_DLG_COMPRESSION, "Compression", { kStCompressionLbl[0], kStCompressionLbl[1], kStCompressionLbl[2] }, cur);
            return;
        }
        case STR_DEVICE_INTRODUCER: { bool& v = mStDeviceDraft.introducer; v = !v; stCommitDevice(stChange("introducer", stBool(v))); break; }
        case STR_DEVICE_AUTOACCEPT: { bool& v = mStDeviceDraft.autoAcceptFolders; v = !v; stCommitDevice(stChange("autoAcceptFolders", stBool(v))); break; }
        case STR_DEVICE_SHARE: stOpenShare(false, ""); return;
        case STR_DEVICE_PAUSED:     { bool& v = mStDeviceDraft.paused; v = !v; stCommitDevice(stChange("paused", stBool(v))); break; }
        case STR_DEVICE_REMOVE:
            stOpenConfirm(ST_DLG_REMOVE_DEVICE, stFmt("Remove {1}", mStDeviceDraft.name.empty() ? stShortId(mStDeviceDraft.id) : mStDeviceDraft.name),
                          "This device stops syncing with it. Folders and files on this device are kept.", "Remove");
            return;

        // share
        case STR_SHARE_TOGGLE: stShareToggle(std::string(it.payloadStr)); return;

        // pending
        case STR_PENDING_DEVICE: case STR_PENDING_FOLDER:
            mStPendingIsDevice = (it.a == STR_PENDING_DEVICE);
            if (it.b < 0 || it.b >= (int)(mStPendingIsDevice ? s.pendingDevices.size() : s.pendingFolders.size())) return;
            if (mStPendingIsDevice) mStPendingDevice = s.pendingDevices[it.b];
            else                    mStPendingFolder = s.pendingFolders[it.b];
            // A folder this device has already is only shared with one more device, on its own screen:
            // its path and settings stay.
            stOpenChooser(ST_DLG_PENDING, it.label, { mStPendingIsDevice ? "Add Device" : stHasFolder(s, mStPendingFolder.id) ? "Shared With" : "Add Folder", "Ignore", "Cancel" }, 0);
            return;

        // options
        case STR_OPT_NAME:
            stOpenText("Device name", s.options.deviceName, [this](const std::string& v) {
                const nanost::Options before = mStShown.options;
                mStShown.options.deviceName = v;
                stPost([id = mStShown.myID, v](nanost::Client& c, std::string& err) { return c.patchDevice(id, stChange("name", stText(v)), err); },
                       "Could not save the options: ", [this, before](bool ok) { if (!ok) mStShown.options = before; });
                stRefreshStackLevels();
            });
            return;
        case STR_OPT_LISTEN: {
            std::string cur; for (const std::string& a : s.options.listenAddresses) cur += (cur.empty() ? "" : ", ") + a;
            stOpenText("Listen addresses (comma separated)", cur, [this](const std::string& v) {
                nanost::Options o = mStShown.options; o.listenAddresses = stList(v, "default");
                stCommitOption(o, "listenAddresses", stTexts(o.listenAddresses)); stRefreshStackLevels();
            });
            return;
        }
        case STR_OPT_GLOBAL:   { nanost::Options o = s.options; bool& v = o.globalAnnounceEnabled; v = !v; stCommitOption(o, "globalAnnounceEnabled", stBool(v)); break; }
        case STR_OPT_LOCAL:    { nanost::Options o = s.options; bool& v = o.localAnnounceEnabled; v = !v; stCommitOption(o, "localAnnounceEnabled", stBool(v)); break; }
        case STR_OPT_RELAYS:   { nanost::Options o = s.options; bool& v = o.relaysEnabled; v = !v; stCommitOption(o, "relaysEnabled", stBool(v)); break; }
        case STR_OPT_NAT:      { nanost::Options o = s.options; bool& v = o.natEnabled; v = !v; stCommitOption(o, "natEnabled", stBool(v)); break; }
        case STR_OPT_LANLIMIT: { nanost::Options o = s.options; bool& v = o.limitBandwidthInLan; v = !v; stCommitOption(o, "limitBandwidthInLan", stBool(v)); break; }
        // Usage reporting: -1 declines, a positive value is the accepted report version (3 = current).
        case STR_OPT_UR:       { nanost::Options o = s.options; bool& v = o.urAccepted; v = !v; stCommitOption(o, "urAccepted", njson::Value::makeNumber(v ? 3 : -1)); break; }
        case STR_OPT_MINFREE:
            stOpenText("Minimum free space in percent", nanost::freeSpacePercent(s.options.minHomeDiskFree), [this, was = s.options.minHomeDiskFree](const std::string& v) {
                const njson::Value space = nanost::freeSpaceChange(was, v);
                if (space.obj.empty()) return;
                nanost::Options o = mStShown.options;
                o.minHomeDiskFree = nanost::freeSpaceText(&space);
                stCommitOption(o, "minHomeDiskFree", space); stRefreshStackLevels();
            });
            return;
        case STR_OPT_RECV: case STR_OPT_SEND: case STR_OPT_CONCURRENCY: {
            const int which = it.a;
            const char* prompt = which == STR_OPT_RECV ? "Download limit in KiB/s (0 = unlimited)" : which == STR_OPT_SEND ? "Upload limit in KiB/s (0 = unlimited)"
                               : "Concurrent scans (0 = automatic)";
            int cur = which == STR_OPT_RECV ? s.options.maxRecvKbps : which == STR_OPT_SEND ? s.options.maxSendKbps
                    : s.options.maxFolderConcurrency;
            stOpenText(prompt, std::to_string(cur), [this, which](const std::string& v) {
                // strtol stops at its own limit, the daemon's numbers at 2^31.
                const long typed = strtol(v.c_str(), nullptr, 10);
                const int n = (int)std::min(std::max(typed, 0L), 1000000000L);
                nanost::Options o = mStShown.options;
                (which == STR_OPT_RECV ? o.maxRecvKbps : which == STR_OPT_SEND ? o.maxSendKbps : o.maxFolderConcurrency) = n;
                stCommitOption(o, which == STR_OPT_RECV ? "maxRecvKbps" : which == STR_OPT_SEND ? "maxSendKbps" : "maxFolderConcurrency", njson::Value::makeNumber(n));
                stRefreshStackLevels();
            });
            return;
        }

        // ignore patterns
        case STR_IGNORE_ROW:
            mStIgnoreIdx = it.b; mStIgnoreText = it.payloadStr;
            stOpenChooser(ST_DLG_IGNORE_ROW, it.label, { "Edit", "Remove", "Cancel" }, 0);
            return;
        case STR_IGNORE_ADD:
            stOpenText("Ignore pattern", "", [this](const std::string& v) { if (!v.empty()) stEditIgnores(-1, "", v); });
            return;

        default: break;
    }
    stRefreshStackLevels(); mDisplayDirty = true;
}

} // namespace android
