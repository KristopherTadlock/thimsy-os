// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/ShareMounts.h"

#include "core/UsbGadget.h"
#include "core/VolumePolicy.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>

#include <algorithm>

namespace thimsy {
namespace session {
namespace shares {

// ---- Names -------------------------------------------------------------------------------------------

Kind kindFromKey(const std::string& key) {
    if (key == "smb" || key == "cifs") return Kind::Smb;
    if (key == "nfs") return Kind::Nfs;
    if (key == "webdav" || key == "http" || key == "https") return Kind::Webdav;
    if (key == "ftp" || key == "ftps") return Kind::Ftp;
    return Kind::Unknown;
}

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::Smb: return "SMB";
        case Kind::Nfs: return "NFS";
        case Kind::Webdav: return "WebDAV";
        case Kind::Ftp: return "FTP";
        case Kind::Unknown: break;
    }
    return "unknown";
}

namespace {

struct ErrorName {
    Error error;
    const char* key;
};

// Nano's names (NanoShareConfig.cpp kErrorNames), which its menus turn into labels and hints.
constexpr ErrorName kErrorNames[] = {
    {Error::Unreachable, "unreachable"}, {Error::SignIn, "signin"},
    {Error::NotFound, "notfound"},       {Error::Denied, "denied"},
    {Error::Certificate, "certificate"}, {Error::Tls, "tls"},
    {Error::Protocol, "protocol"},       {Error::Failed, "failed"},
};

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool hasAny(const std::string& s, const char* chars) {
    return s.find_first_of(chars) != std::string::npos;
}

// proc(5): mountinfo writes a space, tab, newline or backslash in a path as a backslash and three
// octal digits (\040, \011, \012, \134). Each such escape becomes its byte again; a backslash that
// does not start one stays as it is.
std::string decodeMountPoint(const std::string& field) {
    std::string out;
    out.reserve(field.size());
    size_t at = 0;
    for (;;) {
        const size_t slash = field.find('\\', at);
        if (slash == std::string::npos) {
            out.append(field, at, std::string::npos);
            return out;
        }
        out.append(field, at, slash - at);
        const std::string octal = field.substr(slash + 1, 3);
        const unsigned long byte = strtoul(octal.c_str(), nullptr, 8);
        if (octal.size() == 3 && octal.find_first_not_of("01234567") == std::string::npos && byte <= 0377) {
            out.push_back(static_cast<char>(byte));
            at = slash + 4;
        } else {
            out.push_back('\\');
            at = slash + 1;
        }
    }
}

// The mount point of each mountinfo line (the session's own parser, core/VolumePolicy.h), decoded.
std::vector<std::string> mountPoints(const std::string& mountinfo) {
    std::vector<std::string> out;
    for (const MountInfo& m : parseMountInfo(mountinfo)) out.push_back(decodeMountPoint(m.mountPoint));
    return out;
}

// Whitespace-separated fields of one line.
std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t') j++;
        if (j > i) out.push_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        out.push_back(text.substr(pos, eol - pos));
        pos = eol + 1;
    }
    return out;
}

bool interfaceUp(const std::string& iface, const std::function<std::string(const std::string&)>& operstate) {
    if (iface.empty() || iface == "lo") return false;
    const std::string st = operstate ? operstate(iface) : std::string();
    return st != "down" && st != "lowerlayerdown" && st != "notpresent";
}

// Whether a /proc/net/route line (its fields) is the subnet of USB Debugging's own link: the
// destination and the mask of usb::kDebugAddress. The kernel prints both as numbers in network byte
// order. Not told by the interface's name: a tethering phone is a usbN too.
bool debugLinkRoute(const std::vector<std::string>& f) {
    if (f.size() < 8) return false;
    const std::string address = usb::kDebugAddress;
    const size_t slash = address.find('/');
    if (slash == std::string::npos) return false;
    in_addr ip{};
    if (inet_pton(AF_INET, address.substr(0, slash).c_str(), &ip) != 1) return false;
    const int prefix = atoi(address.c_str() + slash + 1);
    if (prefix < 1 || prefix > 32) return false;
    const uint32_t mask = htonl(UINT32_MAX << (32 - prefix));
    return strtoul(f[1].c_str(), nullptr, 16) == (ip.s_addr & mask) && strtoul(f[7].c_str(), nullptr, 16) == mask;
}

// The SMB share and the folders below it, as cifs wants them after "//host/": no leading slash,
// forward slashes.
std::string smbSharePath(const std::string& path) {
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    size_t i = 0;
    while (i < p.size() && p[i] == '/') i++;
    p.erase(0, i);
    while (!p.empty() && p.back() == '/') p.pop_back();
    return p;
}

std::string nfsExportPath(const std::string& path) {
    if (!path.empty() && path[0] == '/') return path;
    return "/" + path;
}

// A port as typed after an address: its digits and nothing else; 0 when it is none.
int portFrom(const std::string& s) {
    if (s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != std::string::npos) return 0;
    const long port = strtol(s.c_str(), nullptr, 10);
    return port <= 65535 ? static_cast<int>(port) : 0;
}

// The server's address as people type it can hold its port ("nas:4455", "[fd00::5]:4455"), and an IPv6
// address its brackets. The name lookup and the kernel take the bare address: the port goes to c->port
// unless Nano's Port row has one. NFS has no port to give (the server's portmapper names it). What
// stays in the address then is a configProblem.
void splitAddress(Config* c) {
    const std::string& h = c->host;
    std::string bare;
    std::string port;
    if (!h.empty() && h[0] == '[') {
        const size_t end = h.find(']');
        if (end == std::string::npos) return;
        bare = h.substr(1, end - 1);
        if (end + 1 < h.size()) {
            if (h[end + 1] != ':') return;
            port = h.substr(end + 2);
            if (portFrom(port) == 0) return;
        }
    } else {
        const size_t colon = h.find(':');
        if (colon == std::string::npos || h.find(':', colon + 1) != std::string::npos) return;   // none, or IPv6
        bare = h.substr(0, colon);
        port = h.substr(colon + 1);
        if (portFrom(port) == 0) return;
    }
    if (!port.empty()) {
        if (c->kind == Kind::Nfs) return;
        if (c->port == 0) c->port = portFrom(port);
    }
    c->host = bare;
}

bool isIpv6(const std::string& address) {
    return address.find(':') != std::string::npos;
}

// cifs's monolithic option parser takes a comma in a password written twice. The password is the
// last option, so a doubled comma at its end cannot swallow another option.
std::string escapeSmbPassword(const std::string& p) {
    std::string out;
    out.reserve(p.size() + 4);
    for (char c : p) {
        out.push_back(c);
        if (c == ',') out.push_back(',');
    }
    return out;
}

int rankOf(Error e) {
    switch (e) {
        case Error::SignIn: return 0;
        case Error::Denied: return 1;
        case Error::NotFound: return 2;
        case Error::Certificate: return 3;
        case Error::Tls: return 4;
        case Error::Protocol: return 5;
        case Error::Unreachable: return 6;
        case Error::Failed: return 7;
        case Error::None: return 8;
    }
    return 8;
}

}  // namespace

const char* errorKey(Error e) {
    for (const ErrorName& n : kErrorNames) {
        if (n.error == e) return n.key;
    }
    return "";
}

Error errorFromKey(const std::string& key) {
    if (key.empty()) return Error::None;
    for (const ErrorName& n : kErrorNames) {
        if (key == n.key) return n.error;
    }
    return Error::Failed;
}

// ---- A slot ------------------------------------------------------------------------------------------

std::string Config::signature() const {
    // Each field with its length first, so no two configs read the same.
    std::string s;
    auto add = [&s](const std::string& v) {
        s += std::to_string(v.size());
        s += ':';
        s += v;
    };
    add(name);
    add(kindName(kind));
    add(host);
    add(std::to_string(port));
    add(path);
    add(user);
    add(password);
    add(passwordOk ? "1" : "0");
    add(domain);
    add(readOnly ? "1" : "0");
    add(useTls ? "1" : "0");
    add(allowSelfSigned ? "1" : "0");
    return s;
}

std::string slotKey(int slot, const char* field) {
    char key[96];
    snprintf(key, sizeof key, "persist.gammaos.share.%d.%s", slot, field);
    return key;
}

std::string errorStoreKey(int slot) {
    char key[64];
    snprintf(key, sizeof key, "sys.gammaos.share.%d.error", slot);
    return key;
}

int slotOfKey(const std::string& key) {
    static const std::string kPrefix = "persist.gammaos.share.";
    if (key.compare(0, kPrefix.size(), kPrefix) != 0) return 0;
    size_t i = kPrefix.size();
    int slot = 0;
    size_t digits = 0;
    while (i < key.size() && key[i] >= '0' && key[i] <= '9' && digits < 3) {
        slot = slot * 10 + (key[i] - '0');
        i++;
        digits++;
    }
    if (digits == 0 || i >= key.size() || key[i] != '.' || i + 1 >= key.size()) return 0;
    return (slot >= 1 && slot <= kMaxShares) ? slot : 0;
}

bool decodePassword(const std::string& stored, std::string* plain) {
    plain->clear();
    if (stored.size() % 2 != 0) return false;
    std::string out;
    out.reserve(stored.size() / 2);
    for (size_t i = 0; i < stored.size(); i += 2) {
        const int hi = hexValue(stored[i]);
        const int lo = hexValue(stored[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    *plain = out;
    return true;
}

Config readConfig(const Getter& get, int slot) {
    Config c;
    c.slot = slot;
    if (slot < 1 || slot > kMaxShares) return c;
    c.name = get(slotKey(slot, "name"));
    c.kind = kindFromKey(get(slotKey(slot, "type")));
    c.host = get(slotKey(slot, "host"));
    const long port = strtol(get(slotKey(slot, "port")).c_str(), nullptr, 10);
    c.port = (port > 0 && port <= 65535) ? static_cast<int>(port) : 0;
    c.path = get(slotKey(slot, "path"));
    c.user = get(slotKey(slot, "user"));
    c.passwordOk = decodePassword(get(slotKey(slot, "pass")), &c.password);
    c.domain = get(slotKey(slot, "domain"));
    c.readOnly = get(slotKey(slot, "ro")) == "1";
    c.useTls = get(slotKey(slot, "tls")) == "1";
    c.allowSelfSigned = get(slotKey(slot, "insecure")) == "1";
    c.enabled = get(slotKey(slot, "enabled")) == "1";
    splitAddress(&c);
    return c;
}

bool validName(const std::string& name) {
    if (name.empty() || name.size() > kMaxValue) return false;
    if (name == "." || name == "..") return false;
    if (name.find('/') != std::string::npos) return false;
    if (name.find('\n') != std::string::npos || name.find('\0') != std::string::npos) return false;
    return true;
}

std::string mountPoint(const std::string& name) {
    return std::string(kSharesRoot) + "/" + name;
}

bool usesFuseClient(Kind kind) {
    return kind == Kind::Webdav || kind == Kind::Ftp;
}

std::string configProblem(const Config& c, bool fuseClient) {
    if (!c.present()) return "the slot has no share";
    if (!validName(c.name)) return "the name cannot be a folder under /mnt/shares";
    if (c.kind == Kind::Unknown) return "the share has no type";
    if (usesFuseClient(c.kind) && !fuseClient)
        return std::string(kindName(c.kind)) + " shares need thimsy-sharefs, which this image does not have";
    if (c.host.empty()) return "the share has no server address";
    // The address goes into the mount's source (//host/share, host:/export) or the client's URL.
    // A % is an IPv6 zone (fe80::1%wlan0), which the name lookup drops: the address then leads nowhere.
    if (hasAny(c.host, "/\\, \t\n\r%")) return "the server address has a character the mount cannot take";
    // One colon is no IPv6 address: a port splitAddress could not take (no number, or an NFS share's).
    if (std::count(c.host.begin(), c.host.end(), ':') == 1 || c.host.find("]:") != std::string::npos)
        return "the server address has a port this share cannot take";
    if (usesFuseClient(c.kind) && hasAny(c.host, "@?#"))
        return "the server address has a character a URL cannot take";
    if (c.path.find('\n') != std::string::npos || c.path.find('\r') != std::string::npos)
        return "the path has a line break";
    if (usesFuseClient(c.kind)) {
        // WebDAV and FTP take any folder, the server's own included (an empty path). A line break in
        // a name or a password would end an FTP command early, so neither client takes one.
        if (!c.passwordOk) return "the stored password is not in the store's form";
        if (hasAny(c.user, "\r\n")) return "the user name has a line break";
        if (c.password.find_first_of("\r\n") != std::string::npos || c.password.find('\0') != std::string::npos)
            return "the password has a line break, which the WebDAV and FTP sign-ins cannot send";
        return std::string();
    }
    if (c.path.empty()) return c.kind == Kind::Smb ? "the share has no share name" : "the share has no export path";
    if (c.kind == Kind::Smb) {
        if (smbSharePath(c.path).empty()) return "the share has no share name";
        if (!c.passwordOk) return "the stored password is not in the store's form";
        // cifs takes a comma in a password written twice, but not in a user name or a workgroup.
        if (hasAny(c.user, ",\n")) return "a comma in the user name cannot be passed to the kernel's SMB client";
        if (hasAny(c.domain, ",\n")) return "a comma in the workgroup cannot be passed to the kernel's SMB client";
    }
    return std::string();
}

std::vector<MountCall> mountCalls(const Config& c, const std::string& address) {
    std::vector<MountCall> out;
    if (!configProblem(c).empty() || address.empty()) return out;
    // glibc's MS_* are enumerators: combined one by one, never in a ?: with a plain number.
    unsigned long flags = MS_NOSUID;
    flags |= MS_NODEV;
    if (c.readOnly) flags |= MS_RDONLY;
    if (c.kind == Kind::Smb) {
        const std::string source = "//" + c.host + "/" + smbSharePath(c.path);
        // Owned by nano and group library, files 0664 and folders 0775, as Nano writes the drives; names in UTF-8.
        std::string opts = "ip=" + address + ",port=" + std::to_string(servicePort(c)) +
                           ",uid=" + std::to_string(kNanoUid) + ",forceuid,gid=" + std::to_string(kLibraryGid) +
                           ",forcegid,file_mode=0664,dir_mode=0775,iocharset=utf8";
        if (!c.domain.empty()) opts += ",domain=" + c.domain;
        // A blank user name is a guest: Samba's "map to guest" and Windows' guest account take the
        // name "guest" with no password (Android's libsmb2 connects the same way).
        opts += ",username=" + (c.user.empty() ? std::string("guest") : c.user);
        opts += ",password=" + (c.user.empty() ? std::string() : escapeSmbPassword(c.password));
        for (const char* vers : {"3", "2.1"}) {
            MountCall m;
            m.fsType = "cifs";
            m.source = source;
            m.flags = flags;
            m.data = std::string("vers=") + vers + "," + opts;
            m.what = std::string("SMB ") + vers;
            out.push_back(m);
        }
    } else if (c.kind == Kind::Nfs) {
        const bool v6 = isIpv6(address);
        const std::string source = (v6 ? "[" + address + "]" : address) + ":" + nfsExportPath(c.path);
        const std::string proto = v6 ? "tcp6" : "tcp";
        // soft, timeo=10 s, two retransmissions: a server that has gone returns an error to the
        // reader within about half a minute instead of hanging it, as Android's libnfs does.
        // nolock: no rpc.statd on the image; locks stay local to the device.
        MountCall v3;
        v3.fsType = "nfs";
        v3.source = source;
        v3.flags = flags;
        v3.data = "vers=3,proto=" + proto + ",mountproto=" + proto + ",nolock,soft,timeo=100,retrans=2,addr=" +
                  address + ",mountaddr=" + address;
        v3.what = "NFS 3";
        out.push_back(v3);
        MountCall v4;
        v4.fsType = "nfs4";
        v4.source = source;
        v4.flags = flags;
        v4.data = "vers=4.1,proto=" + proto + ",soft,timeo=100,retrans=2,addr=" + address;
        v4.what = "NFS 4.1";
        out.push_back(v4);
    }
    return out;
}

int servicePort(const Config& c) {
    if (c.kind == Kind::Nfs) return 2049;
    return c.port > 0 ? c.port : 445;
}

std::string redactData(const std::string& data) {
    const std::string key = "password=";
    size_t at = std::string::npos;
    if (data.compare(0, key.size(), key) == 0) {
        at = 0;
    } else {
        const size_t p = data.find("," + key);
        if (p != std::string::npos) at = p + 1;
    }
    if (at == std::string::npos) return data;
    // The password is the last option (mountCalls), so everything after it is the password.
    return data.substr(0, at + key.size()) + "<redacted>";
}

// ---- thimsy-sharefs ----------------------------------------------------------------------------------

FuseClient fuseClient(const Config& c) {
    FuseClient f;
    if (!usesFuseClient(c.kind) || !configProblem(c, true).empty()) return f;
    const bool ftp = c.kind == Kind::Ftp;
    const std::string slot = std::to_string(c.slot);
    f.spoolDir = std::string(kSpoolRoot) + "/" + slot;
    f.args = {"--slot", slot, "--name", c.name, "--type", ftp ? "ftp" : "webdav",
              "--host", c.host, "--port", std::to_string(c.port), "--path", c.path,
              "--user", c.user,
              "--fuse-fd", std::to_string(kFuseFd), "--password-fd", std::to_string(kPasswordFd),
              "--status-fd", std::to_string(kStatusFd), "--go-fd", std::to_string(kGoFd),
              "--spool-dir", f.spoolDir, "--gid", std::to_string(kLibraryGid)};
    if (c.useTls) f.args.push_back("--tls");
    if (c.useTls && c.allowSelfSigned) f.args.push_back("--insecure");
    if (c.readOnly) f.args.push_back("--read-only");
    // The source names the server as the client reaches it, never with the sign-in.
    std::string url = ftp ? (c.useTls ? "ftps://" : "ftp://") : (c.useTls ? "https://" : "http://");
    // An IPv6 address goes into a URL in brackets (the user may have typed them).
    url += (isIpv6(c.host) && c.host[0] != '[') ? "[" + c.host + "]" : c.host;
    if (c.port > 0) url += ":" + std::to_string(c.port);
    size_t lead = 0;
    while (lead < c.path.size() && c.path[lead] == '/') lead++;
    url += "/" + c.path.substr(lead);
    f.source = url;
    unsigned long flags = MS_NOSUID;
    flags |= MS_NODEV;
    if (c.readOnly) flags |= MS_RDONLY;
    f.flags = flags;
    f.what = std::string(kindName(c.kind)) + (c.useTls ? " over TLS" : "");
    return f;
}

std::string fuseMountData(int fd) {
    // rootmode: the root is a folder (S_IFDIR, octal). user_id and group_id: the mount's owner, the
    // client's user. allow_other: not only that user. default_permissions: the kernel checks the
    // modes, so the client need not.
    return "fd=" + std::to_string(fd) + ",rootmode=40000,user_id=" + std::to_string(kNanoUid) +
           ",group_id=" + std::to_string(kLibraryGid) + ",allow_other,default_permissions";
}

bool clientProbed(const std::string& statusText) {
    // Whole lines only: a line without its newline yet may still grow.
    size_t start = 0;
    for (;;) {
        const size_t eol = statusText.find('\n', start);
        if (eol == std::string::npos) return false;
        if (eol - start == 6 && statusText.compare(start, 6, "probed") == 0) return true;
        start = eol + 1;
    }
}

Error classifyMountErrno(Kind kind, int err) {
    switch (err) {
        case 0:
            return Error::None;
        case EHOSTUNREACH:
        case ENETUNREACH:
        case ENETDOWN:
        case EHOSTDOWN:
        case ECONNREFUSED:
        case ETIMEDOUT:
        case EINPROGRESS:   // cifs: nothing answered its connect in 5 s (a firewall that drops it)
            return Error::Unreachable;
        case ENOENT:
        case ENOTDIR:
        case ENXIO:
            return Error::NotFound;
        case EACCES:
            // cifs turns both a refused sign-in (STATUS_LOGON_FAILURE) and a refused share
            // (STATUS_ACCESS_DENIED) into EACCES; a refused sign-in is the common one. NFS: the
            // export does not allow this address.
            return kind == Kind::Smb ? Error::SignIn : Error::Denied;
        case EKEYEXPIRED:
        case EKEYREJECTED:
            return Error::SignIn;
        case EPERM:
            return Error::Denied;
        case EOPNOTSUPP:
        case EPROTO:
        case EPROTONOSUPPORT:
        case ECONNRESET:
        case ECONNABORTED:
            return Error::Protocol;
        default:
            return Error::Failed;
    }
}

Error classifyResolveError(int gaiError) {
    (void)gaiError;   // EAI_NONAME, EAI_AGAIN, EAI_FAIL, ...: the name does not lead to a server
    return Error::Unreachable;
}

bool tryNextCall(Kind kind, Error e) {
    if (kind == Kind::Smb) return e == Error::Protocol;
    if (kind == Kind::Nfs) return e != Error::Denied && e != Error::SignIn;
    return false;
}

Error moreTelling(Error a, Error b) {
    return rankOf(b) < rankOf(a) ? b : a;
}

Ms retryDelay(int failures) {
    switch (failures) {
        case 0:
        case 1: return 5000;
        case 2: return 10000;
        case 3: return 30000;
        case 4: return 60000;
        default: return 120000;
    }
}

// ---- What the system says --------------------------------------------------------------------------

int mountCount(const std::string& mountinfo, const std::string& mp) {
    const std::vector<std::string> all = mountPoints(mountinfo);
    return static_cast<int>(std::count(all.begin(), all.end(), mp));
}

bool mountInfoHas(const std::string& mountinfo, const std::string& mp) {
    return mountCount(mountinfo, mp) > 0;
}

std::vector<std::string> sharesInMountInfo(const std::string& mountinfo) {
    const std::string prefix = std::string(kSharesRoot) + "/";
    std::vector<std::string> out;
    for (const std::string& p : mountPoints(mountinfo)) {
        if (p.size() <= prefix.size() || p.compare(0, prefix.size(), prefix) != 0) continue;
        if (p.find('/', prefix.size()) != std::string::npos) continue;   // only the shares themselves
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}

NetState networkFrom(const std::string* route, const std::string* inet6,
                     const std::function<std::string(const std::string& iface)>& operstate) {
    if (route == nullptr && inet6 == nullptr) return NetState::Unknown;
    if (route != nullptr) {
        // Iface Destination Gateway Flags RefCnt Use Metric Mask MTU Window IRTT; a header first.
        bool header = true;
        for (const std::string& l : lines(*route)) {
            if (header) {
                header = false;
                continue;
            }
            const std::vector<std::string> f = fields(l);
            if (f.size() < 4) continue;
            const unsigned long fl = strtoul(f[3].c_str(), nullptr, 16);
            if ((fl & 0x1UL) == 0) continue;   // RTF_UP
            if (debugLinkRoute(f)) continue;
            if (interfaceUp(f[0], operstate)) return NetState::Up;
        }
    }
    if (inet6 != nullptr) {
        // address ifindex prefixlen scope flags ifname; scope 00 is global.
        for (const std::string& l : lines(*inet6)) {
            const std::vector<std::string> f = fields(l);
            if (f.size() < 6) continue;
            if (f[3] != "00") continue;
            if (interfaceUp(f[5], operstate)) return NetState::Up;
        }
    }
    return NetState::Down;
}

int exitCodeFor(bool ok, Error e) {
    if (ok) return 0;
    if (e == Error::None) e = Error::Failed;
    return 20 + static_cast<int>(e);
}

void resultFromExitCode(int exitCode, bool* ok, Error* e) {
    if (exitCode == 0) {
        *ok = true;
        *e = Error::None;
        return;
    }
    *ok = false;
    const int n = exitCode - 20;
    if (n >= static_cast<int>(Error::Unreachable) && n <= static_cast<int>(Error::Failed)) {
        *e = static_cast<Error>(n);
    } else {
        *e = Error::Failed;
    }
}

// ---- The planner -----------------------------------------------------------------------------------

Planner::Planner() {
    for (int i = 0; i < kMaxShares; i++) slots_[i].config.slot = i + 1;
}

bool Planner::wanted(const Slot& s) const {
    return s.config.enabled && s.config.present() && !s.problem && network_ && !asleep_;
}

void Planner::unmountSlot(Slot& s) {
    if (!s.mounted) return;
    unmounts_.push_back(s.mountedAt);
    s.mounted = false;
    s.mountedAt.clear();
    s.mountedConfig = Config();
}

bool Planner::nameTaken(int n) const {
    if (n < 1 || n > kMaxShares) return false;
    const Slot& s = slot(n);
    const std::string mp = mountPoint(s.config.name);
    if ((s.mounted && s.mountedAt == mp) || (s.busy && s.attemptAt == mp)) return false;   // it has it
    bool taken = false;
    for (int i = 1; i <= kMaxShares; i++) {
        const Slot& o = slot(i);
        if (i == n) continue;
        if ((o.mounted && o.mountedAt == mp) || (o.busy && o.attemptAt == mp)) return true;
        if (i < n && o.config.enabled && o.config.present() && !o.problem && o.config.name == s.config.name) taken = true;
    }
    return taken;
}

bool Planner::remountNeeded(const Config& mounted, const Config& now) {
    Config was = mounted;
    if (!usesFuseClient(now.kind)) {   // the kernel's clients take neither
        was.useTls = now.useTls;
        was.allowSelfSigned = now.allowSelfSigned;
    }
    return was.signature() != now.signature();
}

void Planner::update(const Config& c, Ms now) {
    if (c.slot < 1 || c.slot > kMaxShares) return;
    Slot& s = slot(c.slot);
    const bool wasOn = s.config.enabled && s.config.present();
    const bool changed = c.signature() != s.config.signature();
    s.config = c;
    if (!c.enabled || !c.present()) {
        // Switched off or removed: down, and nothing to report (init clears it on Android).
        unmountSlot(s);
        s.problem = false;
        s.error = Error::None;
        s.failures = 0;
        s.losses = 0;
        s.nextTry = kNever;
        return;
    }
    if (!wasOn || changed) s.losses = 0;
    s.problem = !configProblem(c, fuseClient_).empty();
    if (s.mounted) {
        // An edit of a share that is up is used at once: down, and up again after the keys settle.
        // Nano writes the new keys between enabled 0 and 1, which the session can read as one
        // unchanged value, so what the mount was made with decides (CU-SHARES-7).
        if (!remountNeeded(s.mountedConfig, c)) return;
        unmountSlot(s);
    }
    if (s.problem) {
        s.error = Error::Failed;
        s.failures = 0;
        s.nextTry = kNever;
        return;
    }
    if (s.busy) return;   // mountDone sees whether the attempt's config is still this one
    if (!wasOn || changed || s.nextTry == kNever) {
        if (!wasOn || changed) s.error = Error::None;
        s.failures = 0;
        s.nextTry = now + kSettleMs;
    }
}

void Planner::stray(const std::string& mp) {
    if (std::find(unmounts_.begin(), unmounts_.end(), mp) == unmounts_.end()) unmounts_.push_back(mp);
}

void Planner::setNetwork(bool up, Ms now) {
    if (up == network_) return;
    network_ = up;
    for (Slot& s : slots_) {
        const bool on = s.config.enabled && s.config.present() && !s.problem;
        if (!up) {
            unmountSlot(s);
            if (on) s.error = Error::Unreachable;
            continue;
        }
        if (on && !s.mounted && !s.busy) {
            s.error = Error::None;   // "Connecting..." while the attempt runs
            s.failures = 0;
            s.nextTry = now;
        }
    }
}

void Planner::sleep() {
    asleep_ = true;
    for (Slot& s : slots_) unmountSlot(s);
}

void Planner::wake(Ms now) {
    asleep_ = false;
    for (Slot& s : slots_) {
        if (wanted(s) && !s.mounted && !s.busy) {
            s.failures = 0;
            s.nextTry = now;
        }
    }
}

void Planner::mountDone(int n, bool ok, Error error, Ms now) {
    if (n < 1 || n > kMaxShares) return;
    Slot& s = slot(n);
    if (!s.busy) return;
    s.busy = false;
    if (ok) {
        s.mounted = true;
        s.mountedAt = s.attemptAt;
        s.mountedConfig = s.attemptConfig;
        if (!wanted(s) || s.attemptSig != s.config.signature()) {
            // Switched off, asleep or offline while it connected; or its keys changed, and what came
            // up is the share as it was before (another server, another folder).
            unmountSlot(s);
            if (wanted(s)) {
                s.error = Error::None;
                s.failures = 0;
                s.nextTry = now + kSettleMs;
            }
            return;
        }
        s.error = Error::None;
        s.failures = 0;
        s.nextTry = kNever;
        return;
    }
    if (!s.config.enabled || !s.config.present() || s.problem) return;   // update() said what to show
    if (asleep_) return;                                                  // wake() tries again
    if (!network_) {
        s.error = Error::Unreachable;
        return;
    }
    if (s.attemptSig != s.config.signature()) {
        // The keys changed while it connected: try what they say now.
        s.error = Error::None;
        s.failures = 0;
        s.nextTry = now + kSettleMs;
        return;
    }
    s.failures++;
    s.error = error == Error::None ? Error::Failed : error;
    s.nextTry = now + retryDelay(s.failures);
}

bool Planner::takeOutdatedAttempt(int n) {
    if (n < 1 || n > kMaxShares) return false;
    Slot& s = slot(n);
    if (!s.busy || !s.config.enabled || !s.config.present()) return false;
    if (s.attemptSig.empty() || s.attemptSig == s.config.signature()) return false;
    s.attemptSig.clear();   // no config's signature: mountDone starts over, also when the keys change back
    return true;
}

std::vector<ShareStep> Planner::due(Ms now) {
    std::vector<ShareStep> out;
    for (const std::string& mp : unmounts_) {
        ShareStep st;
        st.what = ShareStep::Do::Unmount;
        st.mountPoint = mp;
        for (int n = 1; n <= kMaxShares; n++) {
            if (mountPoint(slot(n).config.name) == mp) st.slot = n;
        }
        out.push_back(st);
    }
    unmounts_.clear();
    for (int n = 1; n <= kMaxShares; n++) {
        Slot& s = slot(n);
        if (!wanted(s) || s.mounted || s.busy || s.nextTry > now || nameTaken(n)) continue;
        s.busy = true;
        s.attemptAt = mountPoint(s.config.name);
        s.attemptSig = s.config.signature();
        s.attemptConfig = s.config;
        s.nextTry = kNever;
        ShareStep st;
        st.what = ShareStep::Do::Mount;
        st.slot = n;
        st.mountPoint = s.attemptAt;
        st.config = s.config;
        out.push_back(st);
    }
    return out;
}

void Planner::lost(int n, const std::string& mp, Error error, Ms now) {
    if (n < 1 || n > kMaxShares) return;
    Slot& s = slot(n);
    if (!s.mounted || s.mountedAt != mp) return;
    unmountSlot(s);   // the dead mount (its reads now fail at once) comes down lazily
    if (!wanted(s)) return;
    s.losses++;
    s.failures = std::max(s.failures + 1, s.losses);
    s.error = error == Error::None ? Error::Failed : error;
    s.nextTry = now + retryDelay(s.failures);
}

Ms Planner::nextDeadline() const {
    if (!unmounts_.empty()) return 0;
    Ms next = kNever;
    for (int n = 1; n <= kMaxShares; n++) {
        const Slot& s = slot(n);
        if (wanted(s) && !s.mounted && !s.busy && !nameTaken(n)) next = earliest(next, s.nextTry);
    }
    return next;
}

Error Planner::error(int n) const {
    if (n < 1 || n > kMaxShares) return Error::None;
    const Slot& s = slot(n);
    if (s.error != Error::None || s.mounted || !s.config.enabled || !s.config.present()) return s.error;
    // Down, and it stays down: edited into a config problem while it was mounted, or another share
    // has its folder.
    return s.problem || nameTaken(n) ? Error::Failed : Error::None;
}

bool Planner::mounted(int n) const {
    return n >= 1 && n <= kMaxShares && slot(n).mounted;
}

bool Planner::busy(int n) const {
    return n >= 1 && n <= kMaxShares && slot(n).busy;
}

bool Planner::anyEnabled() const {
    for (const Slot& s : slots_) {
        if (s.config.enabled && s.config.present()) return true;
    }
    return false;
}

}  // namespace shares
}  // namespace session
}  // namespace thimsy
