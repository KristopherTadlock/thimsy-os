/*
 * Copyright (C) 2026 GammaOS
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

// Network Shares' configuration as Nano reads and writes it: where a share is stored, its checks,
// and the reason its last connection failed. Moved into Nano from the gammaos-sharefs daemon's
// share_config.h and .cpp (SHARES, docs/linux/DECISIONS.md CU-SHARES) so both builds compile the
// same storage code; the menu is NanoMenuShares.cpp.
//
// A share is a slot of system properties, the same keys on both builds:
//
//   persist.gammaos.share.<n>.name      display name, also the directory under /mnt/shares
//   persist.gammaos.share.<n>.type      smb | nfs | webdav | ftp
//   persist.gammaos.share.<n>.host      hostname or address
//   persist.gammaos.share.<n>.port      optional, 0/unset = protocol default
//   persist.gammaos.share.<n>.path      SMB share name, or remote directory for WebDAV/FTP/NFS
//   persist.gammaos.share.<n>.user      empty = guest/anonymous
//   persist.gammaos.share.<n>.pass      the stored password (platform/seams/ShareSecrets.h)
//   persist.gammaos.share.<n>.domain    SMB workgroup, optional
//   persist.gammaos.share.<n>.tls       1 = https (WebDAV) / ftps (FTP)
//   persist.gammaos.share.<n>.insecure  1 = with tls, accept a self-signed certificate
//   persist.gammaos.share.<n>.ro        1 = mount read-only
//   persist.gammaos.share.<n>.enabled   1 = mount it
//   sys.gammaos.share.<n>.error         why the last attempt failed (ShareSecrets.h's errorKey)
//
// What mounts a share differs. On Android, init starts one gammaos-sharefs daemon per enabled slot
// (its rc triggers on .enabled) and the daemon reads the same keys through share_config.cpp, which
// Settings and TvSettings mirror in Java. On Linux, thimsy-session's Shares module watches the keys
// and mounts SMB and NFS shares with the kernel's clients (linux/docs/session.md, "Network shares").
// Either way the mount appears at /mnt/shares/<name>.
//
// Only the password's encoding and the error key's name are the platform's (ShareSecrets.h). The
// firmware's encoding is the daemon's own, called from libgammaos_sharecfg, so a share written here
// is byte for byte what the daemon, Settings and TvSettings expect. The names live in namespace
// nanoshare so they never clash with share_config.cpp's gammaos::sharefs, which the firmware links.

#ifndef NANO_SHARE_CONFIG_H
#define NANO_SHARE_CONFIG_H

#include <stddef.h>

#include <string>
#include <vector>

namespace nanoshare {

enum class ShareType {
    kUnknown = 0,
    kSmb,      // SMB2/SMB3
    kWebdav,   // WebDAV over HTTP(S)
    kFtp,      // FTP/FTPS
    kNfs,      // NFS
};

ShareType shareTypeFromString(const std::string& s);
const char* shareTypeName(ShareType t);      // "SMB", "NFS", ... for display
const char* shareTypeKey(ShareType t);       // "smb", "nfs", ... as stored

// A share as configured by the user.
struct ShareConfig {
    int         slot = 0;  // 1..kMaxShares; which persist.gammaos.share.<n>.* set this came from
    std::string name;      // display name, also the directory under /mnt/shares
    ShareType   type = ShareType::kUnknown;
    std::string host;      // hostname or address
    int         port = 0;  // 0 = protocol default
    std::string path;      // SMB share name, or the remote directory for WebDAV/FTP/NFS
    std::string user;      // empty = anonymous / guest; unused for NFS, which
                           // authorises by address rather than by credentials
    std::string password;  // plain text in memory; encoded on the way to a property
    std::string domain;    // SMB workgroup, optional
    bool        readOnly = false;
    bool        enabled = false;   // the user's intent, not whether it is mounted right now
    // Encrypt the connection: https for WebDAV, ftps for FTP. Its own flag rather than inferred from
    // the port, because a NAS commonly serves WebDAV over TLS on a port of its own (Synology's
    // default is 5006). Ignored by SMB, which negotiates its own encryption, and by NFS.
    bool        useTls = false;
    // With useTls, accept a server certificate that does not chain to a system CA or does not match
    // the host name (home NAS boxes almost always present a self-signed one).
    bool        allowSelfSigned = false;
};

// How many shares the system offers. Kept small deliberately: each one holds a connection, and
// these are memory-constrained devices.
constexpr int kMaxShares = 4;

// Read every configured share, in slot order. Passwords come back decoded.
std::vector<ShareConfig> loadShares();

// Read one slot (1..kMaxShares). Returns false if that slot has no share in it.
bool loadShare(int slot, ShareConfig* out);

// Longest value a system property holds (PROP_VALUE_MAX - 1). A longer one is not stored at all.
constexpr size_t kMaxPropValue = 91;

// The first field of cfg too long to store, as a sentence ("The password is too long."), or ""
// when everything fits. The password is stored hex-encoded, so it may be half as long.
std::string shareTooLong(const ShareConfig& cfg);

// Write a share into its slot. Encodes the password. Does not start or stop anything. False, with
// nothing written, when a field is too long (shareTooLong), or when a property write failed.
bool saveShare(const ShareConfig& cfg);

// Whether a share edited from a to b connects in another way: any field but the slot, the name (a
// rename has rules of its own in the editor) and enabled.
bool connectionChanged(const ShareConfig& a, const ShareConfig& b);

// Save an edit: before is the slot as stored, after the same slot edited. A share that is switched on
// and connects in another way now reconnects at once, on both builds: it is switched off, its keys are
// written, and it is switched on again, so whatever mounts it never sees half of an edit (the old
// password with the new server), and the old connection is gone first. An edit that leaves it
// incomplete (shareProblem) leaves it off. False when it could not be saved: nothing is written when a
// field is too long; after a failed write the old settings are put back and connected again, and a
// share whose old settings cannot be put back either stays off.
bool saveShareEdit(const ShareConfig& before, const ShareConfig& after);

// Save an edit after which the share is not to come back by itself: a rename (its folder is its name) or
// another type (the other fields were typed for the old one). A share that is switched on is switched off
// first and stays off. False as in saveShareEdit: a share whose edit was not saved is on as it was.
bool saveShareSwitchedOff(const ShareConfig& before, const ShareConfig& after);

// What Add Share makes in a free slot: a share of this type named "Share <slot>", or the first such name no
// other share has. Not stored yet.
ShareConfig newShare(int slot, ShareType type);

// Whether a and b are set up the same, name included (not whether they are on). A new share for which this
// still holds against newShare() is one nobody typed anything into.
bool sameSettings(const ShareConfig& a, const ShareConfig& b);

// Text typed into a field, without the blanks around it: a server address with one is never found, and
// nothing on the screen shows why. Not for a password.
std::string trimmed(const std::string& s);

// A port as typed: blank or 0 is the protocol's default (0). False, with *port as it was, for anything but
// a number up to 65535, so that a slip is not stored as the default.
bool parsePort(const std::string& text, int* port);

// Clear a slot completely, stopping its mount first. False when a write failed (on Linux a full disk): the
// share then still has its name, so it stays in the list and can be removed again.
bool deleteShare(int slot);

// The first unused slot, or 0 when all of them are taken.
int firstFreeSlot();

// The slot of another share with this name (onlyOn: one that is switched on), or 0. A share's folder is
// its name, so two switched-on shares of one name would be mounted over each other.
int otherShareNamed(const std::string& name, int slot, bool onlyOn);

// Set the enabled flag, which is what starts or stops the mount (init's trigger on Android,
// thimsy-session's key watch on Linux). False when it could not be written.
bool setShareEnabled(int slot, bool enabled);

// Where a share appears: the platform's mount root (ShareSecrets.h, /mnt/shares on both builds),
// then the share's name.
std::string shareMountPoint(const std::string& name);

// Is this share's mount live right now? Reads the kernel mount table, so it never blocks on an
// unreachable server the way statting the mount point would.
bool isShareMounted(const std::string& name);

// The same check on mountinfo text; the kernel writes a space in a path as \040.
bool mountInfoHasMountPoint(const std::string& mountinfo, const std::string& mountPoint);

// Whether the share a file lies on is there (Quick Resume at boot, before the network is up). From the
// kernel's mount table and the shares' keys only: never the file or its server.
enum class PathShare {
    kReady,     // on no share, or its share is mounted
    kAwaited,   // its share is switched on and not mounted yet
    kOff,       // its share is switched off or deleted: it does not come by itself
};
PathShare pathShare(const std::string& path);

// The same on mountinfo text.
PathShare pathShareIn(const std::string& path, const std::string& mountinfo);

// Everything wrong with this share that would stop it mounting, as a short sentence, or "" when it
// looks complete. Used to explain a greyed-out Enable rather than letting the mount fail silently.
std::string shareProblem(const ShareConfig& cfg);

// Why a share that is switched on is not mounted, as the mounter last recorded it in
// sys.gammaos.share.<n>.error (cleared once the share mounts and when it is switched off). It is a
// sys. property rather than persist. because it only describes this boot's attempts.
enum class ShareError {
    kNone = 0,
    kUnreachable,   // nothing answered at the address and port
    kSignIn,        // the server refused the user name or password
    kNotFound,      // no such SMB share, or no such folder on the server
    kDenied,        // signed in (or NFS) but the server refused access
    kCertificate,   // TLS certificate not trusted: self-signed or for another name
    kTls,           // the encrypted connection could not be set up at all
    kProtocol,      // something answered, but not as the chosen protocol
    kFailed,        // anything else
};

const char* shareErrorKey(ShareError e);              // as stored, "" for kNone
ShareError shareErrorFromKey(const std::string& key);
ShareError shareError(int slot);
// A short label for the status row ("Sign-in refused") and a sentence on what to do about it.
const char* shareErrorLabel(ShareError e);
std::string shareErrorHint(ShareError e, ShareType type);

}  // namespace nanoshare

#endif  // NANO_SHARE_CONFIG_H
