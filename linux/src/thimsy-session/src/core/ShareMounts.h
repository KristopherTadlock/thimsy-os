// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Network shares (SHARES, FEATURE-GAPS N-1; linux/docs/session.md "Network shares"; DECISIONS.md
// CU-SHARES): the pure half of the Shares module. It reads a share slot from Nano's keys, decides the
// kernel mount calls for it, classifies a failed call into the error names Nano shows, and plans
// when each slot is mounted, retried and taken down (Planner). io/ShareIo.h does the system calls.
//
// The keys are Nano's (nano/NanoShareConfig.h, Android's share_config.h), the same on both builds:
//   persist.gammaos.share.<n>.{name,type,host,port,path,user,pass,domain,tls,insecure,ro,enabled}
//   sys.gammaos.share.<n>.error   "" or unreachable, signin, notfound, denied, certificate, tls,
//                                 protocol, failed
// for n in 1..4. This file follows that documented layout and Nano's checks; it shares no code with
// Nano (I5). The password is stored as its bytes in lowercase hex (Linux's form; Nano's
// platform/linux/ShareSecrets.cpp writes it).
//
// SMB goes to the kernel's cifs client (SMB 3, then 2.1 when the server refuses 3), NFS to its nfs
// client (version 3, as Android's libnfs, then 4.1). Both mount at /mnt/shares/<name>, SMB files owned
// by nano and group library (NFS: the server's owners), nosuid and nodev, read-only when the slot says
// so. WebDAV and FTP go to thimsy-sharefs (WEBDAV, OA-83 OQ-WEBDAV; DECISIONS.md CU-WEBDAV), a FUSE
// client on libcurl that runs as nano: the session opens /dev/fuse, starts the client with it, and
// mounts "fuse.thimsy-sharefs" at /mnt/shares/<name> once the client has reached the server
// (FuseClient below; io/ShareIo.h has the handshake). An image without thimsy-sharefs reports
// "failed" for such a slot and does not retry it.
//
// Pure: no clock, no file, no system call. Times are CLOCK_MONOTONIC milliseconds (Types.h).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/Types.h"
#include "thimsy/users.h"

namespace thimsy {
namespace session {
namespace shares {

constexpr int kMaxShares = 4;
// The directory the shares mount under: a small tmpfs the module mounts over the root's empty
// /mnt/shares (the root is read-only), so a share's mount point can be made.
constexpr const char kSharesRoot[] = "/mnt/shares";
// Who owns an SMB share's files: nano, Nano's user (OA-29's 1000), and group library, which a game or
// an app writes them with (ROOT-ORDERS-1). kNanoGid is the share client's own group.
constexpr unsigned kNanoUid = THIMSY_UID_NANO;
constexpr unsigned kNanoGid = THIMSY_GID_NANO;
constexpr unsigned kLibraryGid = THIMSY_GID_LIBRARY;
// The longest value a key holds (libthimsy's kMaxValueLength; Android's PROP_VALUE_MAX - 1).
constexpr size_t kMaxValue = 91;

enum class Kind { Unknown, Smb, Nfs, Webdav, Ftp };

// Nano's stored type names: "smb" (or "cifs"), "nfs", "webdav" (or "http", "https"), "ftp" (or
// "ftps"); anything else is Unknown.
Kind kindFromKey(const std::string& key);
const char* kindName(Kind kind);   // "SMB", "NFS", "WebDAV", "FTP", "unknown"

// Nano's error names (NanoShareConfig.h ShareError), in its order.
enum class Error { None, Unreachable, SignIn, NotFound, Denied, Certificate, Tls, Protocol, Failed };
const char* errorKey(Error e);                   // as stored: "" for None
Error errorFromKey(const std::string& key);      // an unknown name is Failed, as Nano reads it

// A slot as the keys hold it.
struct Config {
    int slot = 0;
    std::string name;
    Kind kind = Kind::Unknown;
    std::string host;          // without a port or an IPv6 address's brackets, where readConfig could tell
    int port = 0;              // 0: the protocol's default. NFS uses none: the server's portmapper says
    std::string path;          // SMB: the share name (and folders below it); NFS: the export
    std::string user;          // "" signs in as guest
    std::string password;      // decoded
    bool passwordOk = true;    // false when the stored value was not in the stored form
    std::string domain;        // SMB workgroup
    bool readOnly = false;
    bool enabled = false;
    bool useTls = false;
    bool allowSelfSigned = false;

    bool present() const { return !name.empty(); }
    // The fields a mount depends on, as one string: a change of it means the mount is another one.
    std::string signature() const;
};

// persist.gammaos.share.<slot>.<field>.
std::string slotKey(int slot, const char* field);
// sys.gammaos.share.<slot>.error.
std::string errorStoreKey(int slot);
// The slot a persist.gammaos.share.<n>.<field> key belongs to; 0 for any other key.
int slotOfKey(const std::string& key);

// Reads slot `slot` through get (a key's value, "" when unset).
using Getter = std::function<std::string(const std::string& key)>;
Config readConfig(const Getter& get, int slot);

// The stored password's form: two lowercase (or uppercase) hex digits per byte. False for an odd
// length or a character that is not a hex digit.
bool decodePassword(const std::string& stored, std::string* plain);

// A name Nano's editor accepts as a folder: not empty, no '/', not "." or "..", at most kMaxValue
// bytes, and (for the kernel's mount table) no newline or NUL.
bool validName(const std::string& name);
// /mnt/shares/<name>.
std::string mountPoint(const std::string& name);

// Whether a kind is mounted by thimsy-sharefs (WebDAV, FTP) rather than by a kernel client.
bool usesFuseClient(Kind kind);

// Why the slot cannot be mounted ("" when it can), for the log: Nano's own checks (its editor
// refuses to switch such a slot on) and what the clients cannot take. fuseClient: the image has
// thimsy-sharefs and /dev/fuse; without it a WebDAV or FTP slot is a problem.
std::string configProblem(const Config& c, bool fuseClient = false);

// One mount(2) call: mount(source, target, fsType, flags, data).
struct MountCall {
    std::string fsType;
    std::string source;
    unsigned long flags = 0;
    std::string data;
    std::string what;   // for the log: "SMB 3", "SMB 2.1", "NFS 3", "NFS 4.1"
};

// The calls to try, in order, for c at its server's numeric address (IPv4 or IPv6 text, as
// getaddrinfo gave it). Empty when configProblem(c) is not "".
std::vector<MountCall> mountCalls(const Config& c, const std::string& address);

// The TCP port an SMB or NFS server answers on: the slot's, else the protocol's own (445, 2049).
int servicePort(const Config& c);

// The data with the password's value replaced by "<redacted>", for logs and fake hardware.
std::string redactData(const std::string& data);

// ---- thimsy-sharefs (WebDAV, FTP) ------------------------------------------------------------------

// The client's program, its file system type and where it may keep the files being written.
constexpr const char kFuseClientPath[] = "/usr/libexec/thimsy/thimsy-sharefs";
constexpr const char kFuseFsType[] = "fuse.thimsy-sharefs";
constexpr const char kSpoolRoot[] = "/storage/.cache/thimsy-sharefs";
// The client's descriptors (its documented interface, linux/src/thimsy-sharefs/README.md): the
// opened /dev/fuse, the password (read to its end), the status line it writes once the server
// answered ("probed"), and the line the session writes once the mount is made ("go").
constexpr int kFuseFd = 3;
constexpr int kPasswordFd = 4;
constexpr int kStatusFd = 5;
constexpr int kGoFd = 6;

// How the session starts and mounts the client for a slot.
struct FuseClient {
    std::vector<std::string> args;   // after the program: no password (it goes through kPasswordFd)
    std::string spoolDir;            // kSpoolRoot/<slot>, made by the session, owned by nano
    std::string source;              // the mount's source: the server's URL, without credentials
    unsigned long flags = 0;         // nosuid, nodev, and read-only when the slot says so
    std::string what;                // for the log: "WebDAV", "WebDAV over TLS", "FTP", "FTP over TLS"
};
// Empty args when configProblem(c, true) is not "".
FuseClient fuseClient(const Config& c);
// mount(2)'s data for the opened /dev/fuse at fd: the kernel's FUSE options. Owned by nano, other
// users allowed (the session and the games' processes reach it as Nano does), the kernel checks the
// modes the client reports (0664 files, 0775 folders).
std::string fuseMountData(int fd);
// Whether the client's status text so far holds its "probed" line.
bool clientProbed(const std::string& statusText);

// What a failed call's errno means for this kind of share (a guess per errno, checked on a unit:
// TODO.md "Phase 0, network shares").
Error classifyMountErrno(Kind kind, int err);
// What a failed getaddrinfo (its EAI_* code) means: Unreachable.
Error classifyResolveError(int gaiError);
// Whether a failed call is worth the next call of the list: SMB only on a protocol answer (the
// server does not speak SMB 3); NFS on anything but a refusal of this device (version 3 needs
// rpcbind and mountd, which a version-4-only server lacks).
bool tryNextCall(Kind kind, Error e);
// The more telling of two errors (the one Nano should show): SignIn, Denied, NotFound, Certificate,
// Tls, Protocol, Unreachable, Failed, None, in that order.
Error moreTelling(Error a, Error b);

// How long to wait after the n-th failure in a row (n >= 1) before trying again: 5 s, 10 s, 30 s,
// 60 s, then every 2 minutes.
Ms retryDelay(int failures);
// How long a slot's keys must rest before a mount is tried: Nano's editor writes a slot as up to
// eleven keys, one after another.
constexpr Ms kSettleMs = 500;

// ---- What the system says --------------------------------------------------------------------------

// Whether mountinfo text (/proc/self/mountinfo) has a mount at mountPoint. The kernel writes a
// space, tab, newline and backslash in a path as three octal digits; they are decoded.
bool mountInfoHas(const std::string& mountinfo, const std::string& mountPoint);
// How many mounts it has there, one over the other.
int mountCount(const std::string& mountinfo, const std::string& mountPoint);
// The mount points one level under /mnt/shares in mountinfo text, decoded, in its order.
std::vector<std::string> sharesInMountInfo(const std::string& mountinfo);

// Whether the device has a network, from /proc/net/route (IPv4: a route that is up, through an
// interface other than lo) and /proc/net/if_inet6 (IPv6: an address of global scope on such an
// interface). operstate gives an interface's /sys/class/net/<if>/operstate ("" when unknown); an
// interface that is "down" or "lowerlayerdown" does not count. Nor does the route of USB Debugging's
// own link (UsbGadget.h kDebugAddress): it is there while a computer is on the cable, and leads to
// that computer only. A phone or an adapter on USB counts. Unknown when neither file was read.
enum class NetState { Down, Up, Unknown };
NetState networkFrom(const std::string* route, const std::string* inet6,
                     const std::function<std::string(const std::string& iface)>& operstate);

// A mount attempt's child reports its result in its exit status: 0 mounted, 20 + the Error's
// number for a failure. Any other status (an exec failure, a signal) is a failure, Failed.
int exitCodeFor(bool ok, Error e);
void resultFromExitCode(int exitCode, bool* ok, Error* e);

// ---- The planner -----------------------------------------------------------------------------------

// What the module must do now.
struct ShareStep {
    enum class Do { Mount, Unmount };
    Do what = Do::Mount;
    int slot = 0;
    std::string mountPoint;
    Config config;        // Mount: the slot as it is now
};

// One plan for the four slots. The module feeds it what happens (a slot's keys changed, a mount
// attempt ended, the network came or went, the device sleeps or wakes) and does the steps due() hands
// back; a mount attempt then runs in a child until mountDone(). Unmounts are lazy (MNT_DETACH), so
// the session never waits on a server that has gone (ShareIo::unmount).
//
// Rules:
//   - a slot is mounted while it is enabled, present, without a config problem, the network is up
//     and the device awake; else it is unmounted;
//   - an attempt that fails sets the slot's error and is tried again after retryDelay; a config
//     change, the network coming back or a wake tries again at once (the count starts again);
//   - an attempt that succeeds after its slot's keys changed mounted the share as it was before
//     (another server, another folder): down, and tried again with the new keys after kSettleMs;
//   - a config problem is reported as Failed and not retried until the config changes (a mounted
//     share edited into one is taken down);
//   - two switched-on slots with one name would be one folder: the slot that is mounted there (or
//     whose attempt runs) keeps it, else the lower one. The other is Failed until the folder is free;
//   - the network going away unmounts every share and reports Unreachable for each enabled slot;
//   - a sleep unmounts every share (the error stays as it was); the wake tries them again;
//   - a mount whose config changed while it was up is another share: down at once, and up again with
//     the new keys once they have rested kSettleMs, so never with half of an edit. TLS and Allow
//     Self-Signed count for WebDAV and FTP only (the kernel's clients take neither). Nano writes an
//     edit between enabled 0 and 1, but the session can read the off and on as one unchanged
//     "enabled"; what the mount was made with is compared instead;
//   - an attempt whose slot's keys changed is ended (takeOutdatedAttempt), and the next one starts
//     only when it is gone, so an old server's mount never lands on the new one's folder;
//   - a slot switched off, removed or renamed has its error cleared;
//   - a WebDAV or FTP mount whose client ended (lost) is taken down and tried again after
//     retryDelay, with the client's reason as the error.
class Planner {
 public:
    Planner();

    // The slot's keys as they are now (also the first reading at start).
    void update(const Config& c, Ms now);
    // A mount found under /mnt/shares at start (a session before made it): unmounted by due(), before
    // any slot is mounted.
    void stray(const std::string& mountPoint);

    // Whether the device has a network (a route other than the loopback's).
    void setNetwork(bool up, Ms now);
    bool networkUp() const { return network_; }
    void sleep();
    void wake(Ms now);

    // The end of the attempt a Mount step started. ok: mounted at the step's mount point; else
    // error says why (an attempt ended by a sleep or the network's loss is not counted).
    void mountDone(int slot, bool ok, Error error, Ms now);
    // True once when the slot is switched on and its running attempt started with other keys than it
    // has now: the caller ends that attempt (ShareIo::cancel) and still reports its end to mountDone,
    // which starts over with the new keys, whatever the attempt came to.
    bool takeOutdatedAttempt(int slot);
    // The client serving the slot's mount at mountPoint ended on its own (thimsy-sharefs crashed or
    // was killed): its dead mount is taken down, error is shown and the slot is tried again after
    // retryDelay, as a failed attempt; a client that keeps ending backs off further each time, even
    // though each mount between succeeded. Nothing when the slot is not mounted there (a mount the
    // planner took down already, whose client ended after it).
    void lost(int slot, const std::string& mountPoint, Error error, Ms now);
    // Whether the image has thimsy-sharefs (configProblem's fuseClient). Set before the first update.
    void setFuseClient(bool available) { fuseClient_ = available; }
    bool fuseClient() const { return fuseClient_; }

    // The steps due at now. A Mount step marks its slot busy until mountDone().
    std::vector<ShareStep> due(Ms now);
    // When due() next has something (kNever: nothing until an input changes).
    Ms nextDeadline() const;

    // The slot's error, as Nano reads it.
    Error error(int slot) const;
    bool mounted(int slot) const;
    bool busy(int slot) const;
    // Whether another slot has this slot's folder: a mount, an attempt, or a lower switched-on slot
    // with the same name (Rules, above).
    bool nameTaken(int slot) const;
    // Whether any slot is switched on (the module watches the network only then).
    bool anyEnabled() const;

 private:
    struct Slot {
        Config config;
        bool mounted = false;
        std::string mountedAt;     // while mounted
        Config mountedConfig;      // the config it was mounted with
        bool busy = false;         // an attempt runs
        std::string attemptAt;     // its mount point
        std::string attemptSig;    // the config's signature when it started; "" once outdated
        Config attemptConfig;      // the config it started with
        bool problem = false;      // configProblem was not ""
        int failures = 0;
        int losses = 0;            // clients that ended under a mount since the config last changed
        Ms nextTry = kNever;
        Error error = Error::None;
    };
    Slot& slot(int n) { return slots_[n - 1]; }
    const Slot& slot(int n) const { return slots_[n - 1]; }
    bool wanted(const Slot& s) const;
    // Whether a share mounted with config mounted must be mounted again for now: any field a mount of
    // its kind depends on differs.
    static bool remountNeeded(const Config& mounted, const Config& now);
    void unmountSlot(Slot& s);

    Slot slots_[kMaxShares];
    std::vector<std::string> unmounts_;   // mount points to take down at the next due()
    bool network_ = true;
    bool asleep_ = false;
    bool fuseClient_ = false;
};

}  // namespace shares
}  // namespace session
}  // namespace thimsy
