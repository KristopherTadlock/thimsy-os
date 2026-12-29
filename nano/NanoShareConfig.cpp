/*
 * Copyright (C) 2026 GammaOS
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

// Network Shares' configuration storage (NanoShareConfig.h). Moved from the gammaos-sharefs daemon's
// share_config.cpp (SHARES, docs/linux/DECISIONS.md CU-SHARES) with the same keys, checks and texts;
// the password's encoding and the error key's name come from platform/seams/ShareSecrets.h.
//
// Shares live in system properties rather than a config file: on Android that is what the daemon,
// init, Settings and TvSettings all read with no bridge in between; on Linux the properties are the
// config store's keys, which thimsy-session reads the same way.

#define LOG_TAG "GammaOSNano"

#include "NanoShareConfig.h"

#include <cutils/properties.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "platform/seams/ShareSecrets.h"

namespace nanoshare {

ShareType shareTypeFromString(const std::string& s) {
    if (s == "smb" || s == "cifs") return ShareType::kSmb;
    if (s == "webdav" || s == "http" || s == "https") return ShareType::kWebdav;
    if (s == "ftp" || s == "ftps") return ShareType::kFtp;
    if (s == "nfs") return ShareType::kNfs;
    return ShareType::kUnknown;
}

const char* shareTypeName(ShareType t) {
    switch (t) {
        case ShareType::kSmb: return "SMB";
        case ShareType::kWebdav: return "WebDAV";
        case ShareType::kFtp: return "FTP";
        case ShareType::kNfs: return "NFS";
        default: return "unknown";
    }
}

const char* shareTypeKey(ShareType t) {
    switch (t) {
        case ShareType::kSmb: return "smb";
        case ShareType::kWebdav: return "webdav";
        case ShareType::kFtp: return "ftp";
        case ShareType::kNfs: return "nfs";
        default: return "";
    }
}

namespace {

std::string shareProp(int idx, const char* field, const char* def = "") {
    char key[128];
    snprintf(key, sizeof(key), "persist.gammaos.share.%d.%s", idx, field);
    char val[PROPERTY_VALUE_MAX] = {};
    property_get(key, val, def);
    return val;
}

bool setShareProp(int idx, const char* field, const std::string& val) {
    char key[128];
    snprintf(key, sizeof(key), "persist.gammaos.share.%d.%s", idx, field);
    if (property_set(key, val.c_str()) == 0) return true;
    ALOGE("cannot set %s", key);
    return false;
}

}  // namespace

bool loadShare(int slot, ShareConfig* out) {
    if (slot < 1 || slot > kMaxShares) return false;
    ShareConfig c;
    c.slot = slot;
    c.name = shareProp(slot, "name");
    if (c.name.empty()) return false;
    c.type = shareTypeFromString(shareProp(slot, "type"));
    c.host = shareProp(slot, "host");
    c.path = shareProp(slot, "path");
    c.user = shareProp(slot, "user");
    c.domain = shareProp(slot, "domain");
    c.password = nanoseam::sharesecrets::decode(shareProp(slot, "pass"));
    c.port = atoi(shareProp(slot, "port", "0").c_str());
    c.readOnly = (shareProp(slot, "ro", "0") == "1");
    c.useTls = (shareProp(slot, "tls", "0") == "1");
    c.allowSelfSigned = (shareProp(slot, "insecure", "0") == "1");
    c.enabled = (shareProp(slot, "enabled", "0") == "1");
    *out = std::move(c);
    return true;
}

std::vector<ShareConfig> loadShares() {
    std::vector<ShareConfig> out;
    for (int i = 1; i <= kMaxShares; i++) {
        ShareConfig c;
        if (loadShare(i, &c)) out.push_back(std::move(c));
    }
    return out;
}

std::string shareTooLong(const ShareConfig& cfg) {
    if (cfg.name.size() > kMaxPropValue) return "The name is too long.";
    if (cfg.host.size() > kMaxPropValue) return "The server address is too long.";
    if (cfg.path.size() > kMaxPropValue) return "The path is too long.";
    if (cfg.user.size() > kMaxPropValue) return "The user name is too long.";
    if (cfg.password.size() * 2 > kMaxPropValue) return "The password is too long.";
    if (cfg.domain.size() > kMaxPropValue) return "The workgroup is too long.";
    return std::string();
}

bool saveShare(const ShareConfig& cfg) {
    if (cfg.slot < 1 || cfg.slot > kMaxShares) return false;
    // Checked before anything is written: a property write drops an over-long value without storing
    // it, which would leave the slot half updated.
    if (!shareTooLong(cfg).empty()) return false;
    bool ok = true;
    ok &= setShareProp(cfg.slot, "name", cfg.name);
    ok &= setShareProp(cfg.slot, "type", shareTypeKey(cfg.type));
    ok &= setShareProp(cfg.slot, "host", cfg.host);
    ok &= setShareProp(cfg.slot, "path", cfg.path);
    ok &= setShareProp(cfg.slot, "user", cfg.user);
    ok &= setShareProp(cfg.slot, "domain", cfg.domain);
    ok &= setShareProp(cfg.slot, "pass", nanoseam::sharesecrets::encode(cfg.password));
    ok &= setShareProp(cfg.slot, "port", cfg.port > 0 ? std::to_string(cfg.port) : "0");
    ok &= setShareProp(cfg.slot, "ro", cfg.readOnly ? "1" : "0");
    ok &= setShareProp(cfg.slot, "tls", cfg.useTls ? "1" : "0");
    ok &= setShareProp(cfg.slot, "insecure", cfg.allowSelfSigned ? "1" : "0");
    // enabled is written by setShareEnabled, which is also what starts and stops the mount;
    // saveShareEdit is the one that restarts a share for an edit.
    return ok;
}

bool connectionChanged(const ShareConfig& a, const ShareConfig& b) {
    return a.type != b.type || a.host != b.host || a.port != b.port || a.path != b.path ||
           a.user != b.user || a.password != b.password || a.domain != b.domain ||
           a.readOnly != b.readOnly || a.useTls != b.useTls ||
           a.allowSelfSigned != b.allowSelfSigned;
}

// The slot after, written while the switched-on share before is off. False: before is on again.
static bool saveWhileOff(const ShareConfig& before, const ShareConfig& after) {
    if (!shareTooLong(after).empty()) return false;   // refused before the connection is touched
    if (!setShareEnabled(after.slot, false)) return false;
    if (saveShare(after)) return true;
    if (saveShare(before)) setShareEnabled(before.slot, true);
    return false;
}

bool saveShareEdit(const ShareConfig& before, const ShareConfig& after) {
    if (before.slot != after.slot) return false;
    if (!before.enabled || !connectionChanged(before, after)) return saveShare(after);
    if (!saveWhileOff(before, after)) return false;
    if (shareProblem(after).empty()) setShareEnabled(after.slot, true);
    return true;
}

bool saveShareSwitchedOff(const ShareConfig& before, const ShareConfig& after) {
    if (before.slot != after.slot) return false;
    return before.enabled ? saveWhileOff(before, after) : saveShare(after);
}

ShareConfig newShare(int slot, ShareType type) {
    ShareConfig c;
    c.slot = slot;
    c.type = type;
    // One of the kMaxShares names after the slot's own is always free.
    for (int n = 0; n <= kMaxShares; n++) {
        c.name = "Share " + std::to_string(n == 0 ? slot : n);
        if (otherShareNamed(c.name, slot, false) == 0) break;
    }
    return c;
}

bool sameSettings(const ShareConfig& a, const ShareConfig& b) {
    return a.name == b.name && !connectionChanged(a, b);
}

std::string trimmed(const std::string& s) {
    static const char kBlanks[] = " \t\r\n";
    const size_t first = s.find_first_not_of(kBlanks);
    if (first == std::string::npos) return std::string();
    return s.substr(first, s.find_last_not_of(kBlanks) - first + 1);
}

bool parsePort(const std::string& text, int* port) {
    int p = 0;
    for (const char ch : trimmed(text)) {
        if (ch < '0' || ch > '9') return false;
        p = p * 10 + (ch - '0');
        if (p > 65535) return false;
    }
    *port = p;
    return true;
}

bool setShareEnabled(int slot, bool enabled) {
    if (slot < 1 || slot > kMaxShares) return false;
    // The property is the whole mechanism: Android's init has an "on property:...enabled=1" trigger
    // per slot that starts or stops the daemon, and Linux's session watches the key. Nothing here
    // needs permission to control a service.
    return setShareProp(slot, "enabled", enabled ? "1" : "0");
}

bool deleteShare(int slot) {
    if (slot < 1 || slot > kMaxShares) return false;
    // Stop the mount before the config it needs disappears. A share that is off is not written "0": for one
    // never switched on that is a new key, which a nearly full disk can refuse while it still takes the
    // clearing below, as that only makes the settings smaller.
    if (shareProp(slot, "enabled", "0") == "1" && !setShareEnabled(slot, false)) return false;
    // The password goes first and the name last, and a failed write ends it: a slot without a name counts
    // as free, so a password or a switch left in one would be seen nowhere.
    static const char* kFields[] = {"pass", "user", "domain", "host", "path", "port",
                                    "ro", "tls", "insecure", "type", "name"};
    for (const char* f : kFields)
        if (!setShareProp(slot, f, "")) return false;
    return true;
}

int firstFreeSlot() {
    for (int i = 1; i <= kMaxShares; i++) {
        if (shareProp(i, "name").empty()) return i;
    }
    return 0;
}

int otherShareNamed(const std::string& name, int slot, bool onlyOn) {
    if (name.empty()) return 0;   // a free slot's
    for (int i = 1; i <= kMaxShares; i++) {
        if (i == slot || shareProp(i, "name") != name) continue;
        if (!onlyOn || shareProp(i, "enabled", "0") == "1") return i;
    }
    return 0;
}

// The kernel escapes space, tab, newline and backslash in mountinfo paths as three octal digits.
static std::string unescapeMountPath(const char* p, size_t n) {
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\\' && i + 3 < n && p[i + 1] >= '0' && p[i + 1] <= '3' &&
            p[i + 2] >= '0' && p[i + 2] <= '7' && p[i + 3] >= '0' && p[i + 3] <= '7') {
            out.push_back(static_cast<char>((p[i + 1] - '0') * 64 + (p[i + 2] - '0') * 8 +
                                            (p[i + 3] - '0')));
            i += 3;
        } else {
            out.push_back(p[i]);
        }
    }
    return out;
}

bool mountInfoHasMountPoint(const std::string& mountinfo, const std::string& mountPoint) {
    size_t pos = 0;
    while (pos < mountinfo.size()) {
        size_t eol = mountinfo.find('\n', pos);
        if (eol == std::string::npos) eol = mountinfo.size();
        // Field 5 (1-based) is the mount point.
        size_t f = pos;
        for (int n = 0; n < 4 && f < eol; n++) {
            while (f < eol && mountinfo[f] != ' ') f++;
            while (f < eol && mountinfo[f] == ' ') f++;
        }
        size_t end = f;
        while (end < eol && mountinfo[end] != ' ') end++;
        if (end > f && unescapeMountPath(mountinfo.data() + f, end - f) == mountPoint) return true;
        pos = eol + 1;
    }
    return false;
}

std::string shareMountPoint(const std::string& name) {
    return nanoseam::sharesecrets::mountRoot() + "/" + name;
}

// The kernel's mount table ("" when unreadable).
static std::string readMountInfo() {
    std::string text;
    FILE* f = fopen("/proc/self/mountinfo", "re");
    if (!f) return text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    return text;
}

bool isShareMounted(const std::string& name) {
    if (name.empty()) return false;
    return mountInfoHasMountPoint(readMountInfo(), shareMountPoint(name));
}

// The name of the share `path` lies on, "" when it is on none.
static std::string shareNameOf(const std::string& path) {
    const std::string root = shareMountPoint("");   // with its slash
    if (path.compare(0, root.size(), root) != 0) return std::string();
    return path.substr(root.size(), path.find('/', root.size()) - root.size());
}

PathShare pathShareIn(const std::string& path, const std::string& mountinfo) {
    const std::string name = shareNameOf(path);
    if (name.empty() || mountInfoHasMountPoint(mountinfo, shareMountPoint(name))) return PathShare::kReady;
    return otherShareNamed(name, 0, true) != 0 ? PathShare::kAwaited : PathShare::kOff;
}

PathShare pathShare(const std::string& path) {
    if (shareNameOf(path).empty()) return PathShare::kReady;   // no file is read for these
    return pathShareIn(path, readMountInfo());
}

std::string shareProblem(const ShareConfig& cfg) {
    if (cfg.name.empty()) return "Give the share a name";
    const std::string tooLong = shareTooLong(cfg);
    if (!tooLong.empty()) return tooLong;
    // The name becomes a directory under /mnt/shares, so it has to be a usable one.
    if (cfg.name.find('/') != std::string::npos || cfg.name == "." || cfg.name == "..")
        return "The name cannot contain a slash";
    if (cfg.type == ShareType::kUnknown) return "Choose a share type";
    if (cfg.host.empty()) return "Enter the server address";
    // Only slashes (an NFS or WebDAV share's "/" kept by a change of type) name no share either.
    if (cfg.type == ShareType::kSmb && cfg.path.find_first_not_of("/\\") == std::string::npos)
        return "Enter the share name on the server";
    if (cfg.type == ShareType::kNfs && cfg.path.empty())
        return "Enter the exported path on the server";
    return std::string();
}

namespace {

struct ErrorName {
    ShareError  error;
    const char* key;
    const char* label;
};

constexpr ErrorName kErrorNames[] = {
    {ShareError::kUnreachable, "unreachable", "Server not reachable"},
    {ShareError::kSignIn,      "signin",      "Sign-in refused"},
    {ShareError::kNotFound,    "notfound",    "Not found"},
    {ShareError::kDenied,      "denied",      "Access denied"},
    {ShareError::kCertificate, "certificate", "Certificate not trusted"},
    {ShareError::kTls,         "tls",         "Encryption failed"},
    {ShareError::kProtocol,    "protocol",    "Unexpected answer"},
    {ShareError::kFailed,      "failed",      "Could not connect"},
};

}  // namespace

const char* shareErrorKey(ShareError e) {
    for (const ErrorName& n : kErrorNames)
        if (n.error == e) return n.key;
    return "";
}

ShareError shareErrorFromKey(const std::string& key) {
    if (key.empty()) return ShareError::kNone;
    for (const ErrorName& n : kErrorNames)
        if (key == n.key) return n.error;
    return ShareError::kFailed;   // a key from a newer mounter is still a failure
}

ShareError shareError(int slot) {
    if (slot < 1 || slot > kMaxShares) return ShareError::kNone;
    const std::string key = nanoseam::sharesecrets::errorKey(slot);
    if (key.empty()) return ShareError::kNone;
    char val[PROPERTY_VALUE_MAX] = {};
    property_get(key.c_str(), val, "");
    return shareErrorFromKey(val);
}

const char* shareErrorLabel(ShareError e) {
    for (const ErrorName& n : kErrorNames)
        if (n.error == e) return n.label;
    return "";
}

std::string shareErrorHint(ShareError e, ShareType type) {
    const bool webdav = (type == ShareType::kWebdav);
    switch (e) {
        case ShareError::kNone:
            return std::string();
        case ShareError::kUnreachable:
            return "Nothing answered at this address and port. Check the server address, the port, "
                   "and that the server is switched on and on the same network.";
        case ShareError::kSignIn:
            return "The server did not accept the user name or password.";
        case ShareError::kNotFound:
            return type == ShareType::kSmb ? "The server has no share by that name."
                                           : "The server has no folder at this path.";
        case ShareError::kDenied:
            return type == ShareType::kNfs
                       ? "The server does not export this path to this device. Allow this "
                         "device's address in the server's export settings."
                       : "The server refused access to this share or folder.";
        case ShareError::kCertificate:
            return "The server's certificate is self-signed or made for another name. Turn on "
                   "Allow Self-Signed Certificate if you trust this server.";
        case ShareError::kTls:
            return webdav ? "The secure connection could not be set up. Check that the server "
                            "offers HTTPS on this port."
                          : "The secure connection could not be set up. Check that the server "
                            "offers FTP over TLS on this port.";
        case ShareError::kProtocol:
            // Whole sentences: one put together from pieces has no translation.
            return webdav || type == ShareType::kFtp
                       ? "Something answered at this address, but it is not a server of this share "
                         "type. Check the port and the encryption setting."
                       : "Something answered at this address, but it is not a server of this share "
                         "type. Check the port.";
        case ShareError::kFailed:
            break;
    }
    return "The connection failed. Check the server address and sign-in details.";
}

}  // namespace nanoshare
