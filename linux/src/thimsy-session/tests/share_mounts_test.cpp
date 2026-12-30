// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Network shares (SHARES; core/ShareMounts.h, modules/Shares.h): the slot keys, the kernel mount
// calls for SMB and NFS, thimsy-sharefs's command line and FUSE mount for WebDAV and FTP (WEBDAV,
// CU-WEBDAV), the errno classes Nano's error names come from, the mount table and network reads, the
// child's exit codes, the planner with a fake clock (settle, retry and back-off, the network's loss
// and return, sleep and wake, a config changed during an attempt, mounts left by a session
// before, a WebDAV client that ended), and the Shares module through ModuleHost with a fake ShareIo
// and a temporary config store (the error keys it publishes, an attempt that never answers, the
// sleep steps, a WebDAV share and its client's loss). Of the device's own ShareIo (io/ShareIo.h): the
// spool folder made without following links, the network read from its files, an unmount whose server has
// gone, a server's address picked, and, in a mount namespace of the test's own, the tmpfs for the shares
// and the lazy unmount. The rest of it runs in tests/e2e (the attempts, the client) and
// tests/privileges_test.cpp (nano's rights).
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Module.h"
#include "core/ShareMounts.h"
#include "core/SleepPlan.h"
#include "gtest/gtest.h"
#include "io/ShareIo.h"
#include "io/Sysfs.h"
#include "modules/Shares.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;
using namespace thimsy::session::shares;

namespace {

// ---- Helpers -----------------------------------------------------------------------------------

std::string hex(const std::string& s) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0xF]);
    }
    return out;
}

Getter getterOf(const std::map<std::string, std::string>& keys) {
    return [keys](const std::string& k) {
        auto it = keys.find(k);
        return it == keys.end() ? std::string() : it->second;
    };
}

Config smb(int slot = 1) {
    Config c;
    c.slot = slot;
    c.name = "NAS";
    c.kind = Kind::Smb;
    c.host = "192.168.1.10";
    c.path = "media";
    c.user = "kris";
    c.password = "pw";
    c.enabled = true;
    return c;
}

Config webdav(int slot = 3) {
    Config c;
    c.slot = slot;
    c.name = "Dav";
    c.kind = Kind::Webdav;
    c.host = "nas";
    c.port = 5006;
    c.path = "/dav/Games";
    c.user = "kris";
    c.password = "p w";
    c.useTls = true;
    c.allowSelfSigned = true;
    c.enabled = true;
    return c;
}

Config nfs(int slot = 2) {
    Config c;
    c.slot = slot;
    c.name = "Exports";
    c.kind = Kind::Nfs;
    c.host = "nas.local";
    c.path = "/volume1/media";
    c.enabled = true;
    return c;
}

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-shares-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    if (mkdtemp(buf.data()) == nullptr) {
        perror("mkdtemp");
        abort();   // an empty root would be this computer's own /storage and /run
    }
    return std::string(buf.data());
}

}  // namespace

// ---- Names and keys ------------------------------------------------------------------------------

TEST(ShareNames, KindsAndErrorsAsNanoStoresThem) {
    EXPECT_EQ(kindFromKey("smb"), Kind::Smb);
    EXPECT_EQ(kindFromKey("cifs"), Kind::Smb);
    EXPECT_EQ(kindFromKey("nfs"), Kind::Nfs);
    EXPECT_EQ(kindFromKey("webdav"), Kind::Webdav);
    EXPECT_EQ(kindFromKey("http"), Kind::Webdav);
    EXPECT_EQ(kindFromKey("https"), Kind::Webdav);
    EXPECT_EQ(kindFromKey("ftp"), Kind::Ftp);
    EXPECT_EQ(kindFromKey("ftps"), Kind::Ftp);
    EXPECT_EQ(kindFromKey(""), Kind::Unknown);
    EXPECT_EQ(kindFromKey("SMB"), Kind::Unknown);   // Nano stores lowercase
    // Nano's own names (NanoShareConfig.cpp kErrorNames): each picks the label the user reads.
    const std::vector<std::pair<Error, const char*>> names = {
        {Error::Unreachable, "unreachable"}, {Error::SignIn, "signin"},     {Error::NotFound, "notfound"},
        {Error::Denied, "denied"},           {Error::Certificate, "certificate"}, {Error::Tls, "tls"},
        {Error::Protocol, "protocol"},       {Error::Failed, "failed"},     {Error::None, ""}};
    for (const auto& n : names) {
        EXPECT_STREQ(errorKey(n.first), n.second);
        EXPECT_EQ(errorFromKey(n.second), n.first);
    }
    EXPECT_EQ(errorFromKey(""), Error::None);
    EXPECT_EQ(errorFromKey("from-a-newer-mounter"), Error::Failed);
}

TEST(ShareKeys, SlotKeys) {
    EXPECT_EQ(slotKey(3, "enabled"), "persist.gammaos.share.3.enabled");
    EXPECT_EQ(errorStoreKey(2), "sys.gammaos.share.2.error");
    EXPECT_EQ(slotOfKey("persist.gammaos.share.1.name"), 1);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.4.pass"), 4);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.5.name"), 0);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.0.name"), 0);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.1"), 0);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.1."), 0);
    EXPECT_EQ(slotOfKey("persist.gammaos.share.x.name"), 0);
    EXPECT_EQ(slotOfKey("persist.gammaos.shares.1.name"), 0);
    EXPECT_EQ(slotOfKey("sys.gammaos.share.1.error"), 0);
}

TEST(ShareKeys, PasswordsAreHex) {
    std::string p;
    EXPECT_TRUE(decodePassword("", &p));
    EXPECT_EQ(p, "");
    EXPECT_TRUE(decodePassword(hex("hunter2, with a comma"), &p));
    EXPECT_EQ(p, "hunter2, with a comma");
    EXPECT_TRUE(decodePassword("4A4b", &p));
    EXPECT_EQ(p, "JK");
    EXPECT_FALSE(decodePassword("abc", &p));   // odd length
    EXPECT_EQ(p, "");
    EXPECT_FALSE(decodePassword("zz", &p));
}

TEST(ShareKeys, ReadsASlot) {
    const std::map<std::string, std::string> keys = {
        {"persist.gammaos.share.2.name", "My Music"}, {"persist.gammaos.share.2.type", "smb"},
        {"persist.gammaos.share.2.host", "nas"},      {"persist.gammaos.share.2.port", "4455"},
        {"persist.gammaos.share.2.path", "music"},    {"persist.gammaos.share.2.user", "kris"},
        {"persist.gammaos.share.2.pass", hex("pw")},  {"persist.gammaos.share.2.domain", "HOME"},
        {"persist.gammaos.share.2.ro", "1"},          {"persist.gammaos.share.2.enabled", "1"},
        {"persist.gammaos.share.1.name", "Other"},
    };
    const Config c = readConfig(getterOf(keys), 2);
    EXPECT_EQ(c.slot, 2);
    EXPECT_EQ(c.name, "My Music");
    EXPECT_EQ(c.kind, Kind::Smb);
    EXPECT_EQ(c.host, "nas");
    EXPECT_EQ(c.port, 4455);
    EXPECT_EQ(c.path, "music");
    EXPECT_EQ(c.user, "kris");
    EXPECT_EQ(c.password, "pw");
    EXPECT_TRUE(c.passwordOk);
    EXPECT_EQ(c.domain, "HOME");
    EXPECT_TRUE(c.readOnly);
    EXPECT_TRUE(c.enabled);
    EXPECT_FALSE(c.useTls);
    const Config empty = readConfig(getterOf(keys), 3);
    EXPECT_FALSE(empty.present());
    EXPECT_FALSE(empty.enabled);
    std::map<std::string, std::string> bad = keys;
    bad["persist.gammaos.share.2.port"] = "70000";
    bad["persist.gammaos.share.2.pass"] = "not hex";
    const Config b = readConfig(getterOf(bad), 2);
    EXPECT_EQ(b.port, 0);
    EXPECT_FALSE(b.passwordOk);
    EXPECT_NE(configProblem(b), "");
}

// The address row takes what people type; the lookup and the kernel take only the bare address, and
// answered anything else with "not reachable" for ever.
TEST(ShareKeys, AnAddressWithItsPortOrBrackets) {
    struct Case {
        const char* type;
        const char* host;
        const char* port;
        const char* wantHost;
        int wantPort;
        bool ok;
    };
    const std::vector<Case> cases = {
        {"smb", "nas:4455", "0", "nas", 4455, true},
        {"smb", "nas:4455", "1445", "nas", 1445, true},   // the Port row was filled in: it counts
        {"webdav", "nas.local:5006", "", "nas.local", 5006, true},
        {"ftp", "[fd00::5]:2121", "0", "fd00::5", 2121, true},
        {"smb", "[fd00::5]", "0", "fd00::5", 0, true},
        {"nfs", "[fd00::5]", "0", "fd00::5", 0, true},
        {"nfs", "fd00::5", "0", "fd00::5", 0, true},
        {"nfs", "nas:2049", "0", "nas:2049", 0, false},   // NFS has no port to give
        {"nfs", "[fd00::5]:2049", "0", "[fd00::5]:2049", 0, false},
        {"smb", "nas:music", "0", "nas:music", 0, false},
        {"smb", "nas:70000", "0", "nas:70000", 0, false},
        {"smb", "nas:0", "0", "nas:0", 0, false},
        {"smb", "nas:", "0", "nas:", 0, false},
        {"smb", ":445", "0", "", 445, false},
        {"nfs", "fe80::1%wlan0", "0", "fe80::1%wlan0", 0, false},   // the zone would be lost
    };
    for (const Case& t : cases) {
        const Config c = readConfig(getterOf({{"persist.gammaos.share.1.name", "NAS"},
                                              {"persist.gammaos.share.1.type", t.type},
                                              {"persist.gammaos.share.1.host", t.host},
                                              {"persist.gammaos.share.1.port", t.port},
                                              {"persist.gammaos.share.1.path", "media"}}),
                                    1);
        EXPECT_EQ(c.host, t.wantHost) << t.type << " " << t.host;
        EXPECT_EQ(c.port, t.wantPort) << t.type << " " << t.host;
        EXPECT_EQ(configProblem(c, true).empty(), t.ok) << t.type << " " << t.host;
    }
}

TEST(ShareKeys, NamesAndProblems) {
    EXPECT_TRUE(validName("NAS"));
    EXPECT_TRUE(validName("My Music"));
    EXPECT_FALSE(validName(""));
    EXPECT_FALSE(validName("."));
    EXPECT_FALSE(validName(".."));
    EXPECT_FALSE(validName("a/b"));
    EXPECT_FALSE(validName(std::string(kMaxValue + 1, 'n')));
    EXPECT_EQ(mountPoint("My Music"), "/mnt/shares/My Music");

    EXPECT_EQ(configProblem(smb()), "");
    EXPECT_EQ(configProblem(nfs()), "");
    Config c = smb();
    c.kind = Kind::Webdav;
    EXPECT_NE(configProblem(c).find("thimsy-sharefs"), std::string::npos);
    c = smb();
    c.host.clear();
    EXPECT_NE(configProblem(c), "");
    c = smb();
    c.host = "nas/share";
    EXPECT_NE(configProblem(c), "");
    c = smb();
    c.path = "/";
    EXPECT_NE(configProblem(c), "");
    c = smb();
    c.user = "a,b";
    EXPECT_NE(configProblem(c), "");
    c = smb();
    c.domain = "W,G";
    EXPECT_NE(configProblem(c), "");
    c = smb();
    c.password = "a,b";   // a password may have commas: written twice
    EXPECT_EQ(configProblem(c), "");
    c = nfs();
    c.path.clear();
    EXPECT_NE(configProblem(c), "");
}

TEST(ShareKeys, WebdavAndFtpNeedTheClientAndCleanSignIns) {
    EXPECT_TRUE(usesFuseClient(Kind::Webdav));
    EXPECT_TRUE(usesFuseClient(Kind::Ftp));
    EXPECT_FALSE(usesFuseClient(Kind::Smb));
    EXPECT_FALSE(usesFuseClient(Kind::Nfs));
    EXPECT_NE(configProblem(webdav()).find("thimsy-sharefs"), std::string::npos);   // no client
    EXPECT_EQ(configProblem(webdav(), true), "");
    Config c = webdav();
    c.path.clear();   // the server's own folder
    EXPECT_EQ(configProblem(c, true), "");
    c = webdav();
    c.kind = Kind::Ftp;
    c.user.clear();   // anonymous
    c.password.clear();
    EXPECT_EQ(configProblem(c, true), "");
    c = webdav();
    c.host = "[fd00::5]";
    EXPECT_EQ(configProblem(c, true), "");
    for (const char* host : {"nas@evil", "nas?x", "nas#x", "nas%20", "nas/x", "nas x", ""}) {
        c = webdav();
        c.host = host;
        EXPECT_NE(configProblem(c, true), "") << host;
    }
    c = webdav();
    c.user = "a\r\nDELE x";
    EXPECT_NE(configProblem(c, true), "");
    c = webdav();
    c.password = "a\nb";
    EXPECT_NE(configProblem(c, true), "");
    c = webdav();
    c.password = std::string("a\0b", 3);
    EXPECT_NE(configProblem(c, true), "");
    c = webdav();
    c.passwordOk = false;
    EXPECT_NE(configProblem(c, true), "");
    c = webdav();
    c.path = "dav\r\n";
    EXPECT_NE(configProblem(c, true), "");
    c = webdav();
    c.user = "a,b";   // a comma is the kernel SMB client's limit, not the URL's
    EXPECT_EQ(configProblem(c, true), "");
    // SMB and NFS do not depend on the client.
    EXPECT_EQ(configProblem(smb(), true), "");
    EXPECT_EQ(configProblem(nfs(), true), "");
}

// ---- The kernel's calls --------------------------------------------------------------------------

TEST(ShareCalls, SmbThreeThenTwoPointOne) {
    Config c = smb();
    c.password = "p,w";
    c.domain = "HOME";
    const std::vector<MountCall> calls = mountCalls(c, "192.168.1.10");
    ASSERT_EQ(calls.size(), 2u);
    EXPECT_EQ(calls[0].fsType, "cifs");
    EXPECT_EQ(calls[0].source, "//192.168.1.10/media");
    EXPECT_EQ(calls[0].what, "SMB 3");
    EXPECT_EQ(calls[1].what, "SMB 2.1");
    EXPECT_EQ(calls[0].flags, static_cast<unsigned long>(MS_NOSUID | MS_NODEV));
    EXPECT_EQ(calls[0].data,
              "vers=3,ip=192.168.1.10,port=445,uid=1000,forceuid,gid=1003,forcegid,file_mode=0664,"
              "dir_mode=0775,iocharset=utf8,domain=HOME,username=kris,password=p,,w");
    EXPECT_EQ(calls[1].data.compare(0, 9, "vers=2.1,"), 0);
    EXPECT_EQ(redactData(calls[0].data),
              "vers=3,ip=192.168.1.10,port=445,uid=1000,forceuid,gid=1003,forcegid,file_mode=0664,"
              "dir_mode=0775,iocharset=utf8,domain=HOME,username=kris,password=<redacted>");
    EXPECT_EQ(redactData("password=x,y"), "password=<redacted>");
    EXPECT_EQ(redactData("vers=3"), "vers=3");
}

TEST(ShareCalls, SmbGuestPortPathAndReadOnly) {
    Config c = smb();
    c.user.clear();
    c.password = "ignored";
    c.port = 1445;
    c.readOnly = true;
    c.host = "nas";
    c.path = "\\media\\games\\";
    const std::vector<MountCall> calls = mountCalls(c, "10.0.0.2");
    ASSERT_EQ(calls.size(), 2u);
    EXPECT_EQ(calls[0].source, "//nas/media/games");
    EXPECT_NE(calls[0].data.find("ip=10.0.0.2,port=1445,"), std::string::npos);
    EXPECT_NE(calls[0].data.find(",username=guest,password="), std::string::npos);
    EXPECT_EQ(calls[0].data.find("ignored"), std::string::npos);
    EXPECT_EQ(calls[0].data.find("domain="), std::string::npos);
    EXPECT_TRUE((calls[0].flags & MS_RDONLY) != 0);
}

// The second call is tried when the first is refused, so nothing else in the suite would notice it
// mounting another share, or without the read-only or nosuid flags.
TEST(ShareCalls, TheSecondCallDiffersOnlyInItsVersion) {
    for (const Config& base : {smb(), nfs()}) {
        Config c = base;
        c.readOnly = true;
        const std::vector<MountCall> calls = mountCalls(c, "192.168.1.10");
        ASSERT_EQ(calls.size(), 2u);
        EXPECT_EQ(calls[1].source, calls[0].source);
        for (const MountCall& m : calls)
            EXPECT_EQ(m.flags, static_cast<unsigned long>(MS_NOSUID | MS_NODEV | MS_RDONLY));
        if (c.kind != Kind::Smb) continue;
        EXPECT_EQ(calls[1].fsType, "cifs");
        ASSERT_EQ(calls[0].data.compare(0, 7, "vers=3,"), 0);
        EXPECT_EQ(calls[1].data, "vers=2.1," + calls[0].data.substr(7));
    }
}

TEST(ShareCalls, NfsThreeThenFourPointOne) {
    std::vector<MountCall> calls = mountCalls(nfs(), "192.168.1.20");
    ASSERT_EQ(calls.size(), 2u);
    EXPECT_EQ(calls[0].fsType, "nfs");
    EXPECT_EQ(calls[0].source, "192.168.1.20:/volume1/media");
    EXPECT_EQ(calls[0].data,
              "vers=3,proto=tcp,mountproto=tcp,nolock,soft,timeo=100,retrans=2,addr=192.168.1.20,"
              "mountaddr=192.168.1.20");
    EXPECT_EQ(calls[1].fsType, "nfs4");
    EXPECT_EQ(calls[1].data, "vers=4.1,proto=tcp,soft,timeo=100,retrans=2,addr=192.168.1.20");
    Config c = nfs();
    c.path = "export";
    calls = mountCalls(c, "fd00::5");
    ASSERT_EQ(calls.size(), 2u);
    EXPECT_EQ(calls[0].source, "[fd00::5]:/export");
    EXPECT_NE(calls[0].data.find("proto=tcp6,mountproto=tcp6"), std::string::npos);
    EXPECT_NE(calls[1].data.find("addr=fd00::5"), std::string::npos);
    c.kind = Kind::Ftp;
    EXPECT_TRUE(mountCalls(c, "fd00::5").empty());
    EXPECT_TRUE(mountCalls(nfs(), "").empty());
}

TEST(ShareFuse, TheClientsCommandLineAndMount) {
    Config c = webdav();
    c.readOnly = true;
    FuseClient f = fuseClient(c);
    EXPECT_EQ(f.args, (std::vector<std::string>{
                          "--slot", "3", "--name", "Dav", "--type", "webdav", "--host", "nas", "--port", "5006",
                          "--path", "/dav/Games", "--user", "kris", "--fuse-fd", "3", "--password-fd", "4",
                          "--status-fd", "5", "--go-fd", "6", "--spool-dir", "/storage/.cache/thimsy-sharefs/3",
                          "--gid", "1003", "--tls", "--insecure", "--read-only"}));
    for (const std::string& a : f.args) EXPECT_EQ(a.find("p w"), std::string::npos);   // never the password
    EXPECT_EQ(f.spoolDir, "/storage/.cache/thimsy-sharefs/3");
    EXPECT_EQ(f.source, "https://nas:5006/dav/Games");
    EXPECT_EQ(f.flags, static_cast<unsigned long>(MS_NOSUID | MS_NODEV | MS_RDONLY));
    EXPECT_EQ(f.what, "WebDAV over TLS");

    c = webdav(2);
    c.kind = Kind::Ftp;
    c.useTls = false;   // Allow Self-Signed means nothing without TLS
    c.port = 0;
    c.host = "fd00::5";
    c.path.clear();
    c.user.clear();
    f = fuseClient(c);
    ASSERT_FALSE(f.args.empty());
    for (const std::string& a : f.args) EXPECT_EQ(a.find("p w"), std::string::npos);
    EXPECT_EQ(f.args[5], "ftp");
    EXPECT_EQ(f.args[9], "0");
    EXPECT_EQ(f.args[13], "");
    EXPECT_EQ(std::find(f.args.begin(), f.args.end(), "--insecure"), f.args.end());
    EXPECT_EQ(std::find(f.args.begin(), f.args.end(), "--tls"), f.args.end());
    EXPECT_EQ(f.source, "ftp://[fd00::5]/");
    EXPECT_EQ(f.flags, static_cast<unsigned long>(MS_NOSUID | MS_NODEV));
    EXPECT_EQ(f.what, "FTP");
    c.host = "[fd00::5]";
    EXPECT_EQ(fuseClient(c).source, "ftp://[fd00::5]/");

    // Not for a slot with a problem, nor for SMB and NFS.
    c = webdav();
    c.user = "a\nb";
    EXPECT_TRUE(fuseClient(c).args.empty());
    EXPECT_TRUE(fuseClient(smb()).args.empty());
    // ... and SMB's and NFS's kernel calls are not for WebDAV.
    EXPECT_TRUE(mountCalls(webdav(), "10.0.0.2").empty());

    EXPECT_EQ(fuseMountData(7), "fd=7,rootmode=40000,user_id=1000,group_id=1003,allow_other,default_permissions");
    EXPECT_STREQ(kFuseFsType, "fuse.thimsy-sharefs");
}

TEST(ShareFuse, TheProbedLine) {
    EXPECT_TRUE(clientProbed("probed\n"));
    EXPECT_TRUE(clientProbed("thimsy-sharefs 1.0\nprobed\n"));
    EXPECT_FALSE(clientProbed("probed"));   // not a whole line yet
    EXPECT_FALSE(clientProbed("probedx\n"));
    EXPECT_FALSE(clientProbed("not probed\n"));
    EXPECT_FALSE(clientProbed(""));
}

TEST(ShareCalls, ErrnoClassesAndTheNextCall) {
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EACCES), Error::SignIn);
    EXPECT_EQ(classifyMountErrno(Kind::Nfs, EACCES), Error::Denied);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EKEYEXPIRED), Error::SignIn);
    // A Windows PC whose firewall drops the connection: cifs gives up its connect with this one.
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EINPROGRESS), Error::Unreachable);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, ENOENT), Error::NotFound);
    EXPECT_EQ(classifyMountErrno(Kind::Nfs, EPERM), Error::Denied);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EHOSTUNREACH), Error::Unreachable);
    EXPECT_EQ(classifyMountErrno(Kind::Nfs, ECONNREFUSED), Error::Unreachable);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, ETIMEDOUT), Error::Unreachable);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EOPNOTSUPP), Error::Protocol);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, ECONNRESET), Error::Protocol);
    EXPECT_EQ(classifyMountErrno(Kind::Smb, ENODEV), Error::Failed);   // no cifs in the kernel
    EXPECT_EQ(classifyMountErrno(Kind::Smb, EIO), Error::Failed);
    EXPECT_EQ(classifyResolveError(-2), Error::Unreachable);

    EXPECT_TRUE(tryNextCall(Kind::Smb, Error::Protocol));
    EXPECT_FALSE(tryNextCall(Kind::Smb, Error::SignIn));
    EXPECT_FALSE(tryNextCall(Kind::Smb, Error::Unreachable));
    EXPECT_TRUE(tryNextCall(Kind::Nfs, Error::Unreachable));   // no rpcbind on a v4-only server
    EXPECT_TRUE(tryNextCall(Kind::Nfs, Error::NotFound));
    EXPECT_FALSE(tryNextCall(Kind::Nfs, Error::Denied));

    EXPECT_EQ(moreTelling(Error::Unreachable, Error::NotFound), Error::NotFound);
    EXPECT_EQ(moreTelling(Error::Denied, Error::Unreachable), Error::Denied);
    EXPECT_EQ(moreTelling(Error::Failed, Error::Protocol), Error::Protocol);
    EXPECT_EQ(moreTelling(Error::None, Error::Failed), Error::Failed);
}

TEST(ShareCalls, RetryDelays) {
    EXPECT_EQ(retryDelay(1), 5000);
    EXPECT_EQ(retryDelay(2), 10000);
    EXPECT_EQ(retryDelay(3), 30000);
    EXPECT_EQ(retryDelay(4), 60000);
    EXPECT_EQ(retryDelay(5), 120000);
    EXPECT_EQ(retryDelay(50), 120000);
}

TEST(ShareCalls, ExitCodes) {
    bool ok = false;
    Error e = Error::None;
    resultFromExitCode(exitCodeFor(true, Error::None), &ok, &e);
    EXPECT_TRUE(ok);
    EXPECT_EQ(e, Error::None);
    // The numbers are thimsy-sharefs's too (its tests/session.rs has the same ones).
    const std::vector<std::pair<int, Error>> codes = {
        {21, Error::Unreachable}, {22, Error::SignIn}, {23, Error::NotFound}, {24, Error::Denied},
        {25, Error::Certificate}, {26, Error::Tls},    {27, Error::Protocol}, {28, Error::Failed}};
    for (const auto& c : codes) {
        EXPECT_EQ(exitCodeFor(false, c.second), c.first);
        resultFromExitCode(c.first, &ok, &e);
        EXPECT_FALSE(ok);
        EXPECT_EQ(e, c.second);
    }
    resultFromExitCode(exitCodeFor(false, Error::None), &ok, &e);
    EXPECT_EQ(e, Error::Failed);
    for (int code : {-1, 1, 126, 127, 19, 29}) {
        resultFromExitCode(code, &ok, &e);
        EXPECT_FALSE(ok);
        EXPECT_EQ(e, Error::Failed);
    }
}

// ---- What the system says --------------------------------------------------------------------------

TEST(ShareSystem, MountTable) {
    const std::string mi =
        "22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n"
        "60 22 0:50 / /mnt/shares rw,nosuid,nodev,noexec shared:30 - tmpfs thimsy-shares rw,mode=755\n"
        "61 60 0:51 / /mnt/shares/My\\040Music rw,nosuid,nodev shared:31 - cifs //nas/music rw\n"
        "62 61 0:52 / /mnt/shares/My\\040Music/inner rw - cifs //nas/x rw\n"
        "63 60 0:53 / /mnt/shares/NAS rw - nfs 1.2.3.4:/e rw";   // no newline at the end
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares"));
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/My Music"));
    EXPECT_FALSE(mountInfoHas(mi, "/mnt/shares/My\\040Music"));
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/NAS"));
    EXPECT_FALSE(mountInfoHas(mi, "/mnt/shares/Other"));
    EXPECT_FALSE(mountInfoHas("", "/"));
    EXPECT_EQ(mountCount(mi, "/mnt/shares/NAS"), 1);
    EXPECT_EQ(mountCount(mi + "\n64 63 0:54 / /mnt/shares/NAS rw - cifs //nas/y rw\n", "/mnt/shares/NAS"), 2);
    EXPECT_EQ(sharesInMountInfo(mi), (std::vector<std::string>{"/mnt/shares/My Music", "/mnt/shares/NAS"}));
}

TEST(ShareSystem, MountTableEscapes) {
    // proc(5): a backslash and three octal digits is one byte; any other backslash is itself.
    const std::string mi =
        "70 60 0:60 / /mnt/shares/Tab\\011and\\134slash rw - cifs //x/y rw\n"
        "71 60 0:61 / /mnt/shares/odd\\9x rw - cifs //x/z rw\n"
        "72 60 0:62 / /mnt/shares/big\\400 rw - cifs //x/v rw\n"
        "73 60 0:63 / /mnt/shares/end\\04 rw - cifs //x/w rw\n"
        "not a mountinfo line\n";
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/Tab\tand\\slash"));
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/odd\\9x"));
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/big\\400"));
    EXPECT_TRUE(mountInfoHas(mi, "/mnt/shares/end\\04"));
    EXPECT_EQ(sharesInMountInfo(mi).size(), 4u);
}

TEST(ShareSystem, Network) {
    const std::string header = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
    const std::string wlan = header + "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n";
    const std::string loOnly = header + "lo\t0000007F\t00000000\t0001\t0\t0\t0\t000000FF\t0\t0\t0\n";
    const std::string notUp = header + "wlan0\t00000000\t0101A8C0\t0002\t0\t0\t600\t00000000\t0\t0\t0\n";
    auto states = [](const std::map<std::string, std::string>& m) {
        return [m](const std::string& iface) {
            auto it = m.find(iface);
            return it == m.end() ? std::string() : it->second;
        };
    };
    const auto up = states({{"wlan0", "up"}});
    const auto down = states({{"wlan0", "down"}});
    const auto unknown = states({});
    EXPECT_EQ(networkFrom(&wlan, nullptr, up), NetState::Up);
    EXPECT_EQ(networkFrom(&wlan, nullptr, unknown), NetState::Up);   // no operstate: the route counts
    EXPECT_EQ(networkFrom(&wlan, nullptr, down), NetState::Down);
    EXPECT_EQ(networkFrom(&loOnly, nullptr, up), NetState::Down);
    EXPECT_EQ(networkFrom(&notUp, nullptr, up), NetState::Down);
    EXPECT_EQ(networkFrom(&header, nullptr, up), NetState::Down);
    EXPECT_EQ(networkFrom(nullptr, nullptr, up), NetState::Unknown);
    const std::string v6 =
        "00000000000000000000000000000001 01 80 10 80       lo\n"
        "fe800000000000000000000000000001 03 40 20 80    wlan0\n";
    EXPECT_EQ(networkFrom(&loOnly, &v6, up), NetState::Down);   // link-local only
    const std::string v6global = v6 + "20010db8000000000000000000000001 03 40 00 00    wlan0\n";
    EXPECT_EQ(networkFrom(&loOnly, &v6global, up), NetState::Up);
    EXPECT_EQ(networkFrom(nullptr, &v6global, down), NetState::Down);
}

// With USB Debugging on and the cable in a computer, the shares missed Wi-Fi's going and coming back.
TEST(ShareSystem, TheUsbDebuggingLinkIsNoNetwork) {
    const std::string header = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
    const std::string debugLink = "\t0000490A\t00000000\t0001\t0\t0\t0\tFCFFFFFF\t0\t0\t0      \n";
    const std::string wlan = "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n";
    const auto up = [](const std::string&) { return std::string("up"); };
    const auto wlanDown = [](const std::string& iface) { return std::string(iface == "wlan0" ? "down" : "up"); };
    const std::string cable = header + "usb0" + debugLink;
    EXPECT_EQ(networkFrom(&cable, nullptr, up), NetState::Down);
    const std::string renamed = header + "usb1" + debugLink;   // an adapter had the name usb0
    EXPECT_EQ(networkFrom(&renamed, nullptr, up), NetState::Down);
    const std::string both = header + "usb0" + debugLink + wlan;
    EXPECT_EQ(networkFrom(&both, nullptr, up), NetState::Up);
    EXPECT_EQ(networkFrom(&both, nullptr, wlanDown), NetState::Down);
    // The link's own IPv6 address is a link-local one.
    const std::string v6 = "fe800000000000000000000000000001 05 40 20 80     usb0\n";
    EXPECT_EQ(networkFrom(&cable, &v6, up), NetState::Down);
}

TEST(ShareSystem, APhoneOrAnAdapterOnUsbIsANetwork) {
    const std::string header = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
    const auto up = [](const std::string&) { return std::string("up"); };
    const std::string phone = header + "usb0\t002AA8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n";
    EXPECT_EQ(networkFrom(&phone, nullptr, up), NetState::Up);
    // A home network that begins as the debug link's does, but is larger.
    const std::string lan = header + "eth0\t0000490A\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n";
    EXPECT_EQ(networkFrom(&lan, nullptr, up), NetState::Up);
}

// ---- The planner -----------------------------------------------------------------------------------

TEST(SharePlanner, MountsAfterTheKeysSettleAndClearsTheError) {
    Planner p;
    Ms now = 1000;
    p.update(smb(), now);
    EXPECT_TRUE(p.anyEnabled());
    EXPECT_EQ(p.nextDeadline(), now + kSettleMs);
    EXPECT_TRUE(p.due(now).empty());
    now += kSettleMs;
    std::vector<ShareStep> steps = p.due(now);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[0].slot, 1);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(steps[0].config.host, "192.168.1.10");
    EXPECT_TRUE(p.busy(1));
    EXPECT_TRUE(p.due(now).empty());   // one attempt at a time
    EXPECT_EQ(p.nextDeadline(), kNever);
    p.mountDone(1, true, Error::None, now + 300);
    EXPECT_TRUE(p.mounted(1));
    EXPECT_FALSE(p.busy(1));
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.nextDeadline(), kNever);

    // Switched off: down, and nothing to report.
    Config off = smb();
    off.enabled = false;
    p.update(off, now + 1000);
    EXPECT_FALSE(p.anyEnabled());
    steps = p.due(now + 1000);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_FALSE(p.mounted(1));
    EXPECT_EQ(p.error(1), Error::None);
}

TEST(SharePlanner, FailuresBackOffAndAChangeTriesAtOnce) {
    Planner p;
    Ms now = 0;
    p.update(smb(), now);
    now += kSettleMs;
    ASSERT_EQ(p.due(now).size(), 1u);
    p.mountDone(1, false, Error::SignIn, now);
    EXPECT_EQ(p.error(1), Error::SignIn);
    EXPECT_EQ(p.nextDeadline(), now + 5000);
    EXPECT_TRUE(p.due(now + 4999).empty());
    now += 5000;
    ASSERT_EQ(p.due(now).size(), 1u);
    p.mountDone(1, false, Error::SignIn, now);
    EXPECT_EQ(p.nextDeadline(), now + 10000);
    now += 10000;
    ASSERT_EQ(p.due(now).size(), 1u);
    p.mountDone(1, false, Error::SignIn, now);
    EXPECT_EQ(p.nextDeadline(), now + 30000);
    // The password is fixed: tried once the keys settle, the count starts again.
    Config fixed = smb();
    fixed.password = "right";
    p.update(fixed, now + 100);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.nextDeadline(), now + 100 + kSettleMs);
    now += 100 + kSettleMs;
    std::vector<ShareStep> steps = p.due(now);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].config.password, "right");
    p.mountDone(1, false, Error::Unreachable, now);
    EXPECT_EQ(p.nextDeadline(), now + 5000);   // the first failure of the new config
    // A write that changes nothing the mount uses keeps the back-off.
    p.update(fixed, now + 1);
    EXPECT_EQ(p.nextDeadline(), now + 5000);
}

// Each field of a share that failed is worth a new try at once when the user changes it; the one that is
// forgotten in Config::signature() would wait out a back-off of up to two minutes under the old error.
TEST(SharePlanner, AChangeOfAnyFieldTriesAtOnce) {
    const std::vector<std::pair<const char*, std::function<void(Config&)>>> edits = {
        {"name", [](Config& c) { c.name = "Other"; }},
        {"type", [](Config& c) { c.kind = Kind::Ftp; }},
        {"host", [](Config& c) { c.host = "nas2"; }},
        {"port", [](Config& c) { c.port = 5005; }},
        {"path", [](Config& c) { c.path = "/dav/Other"; }},
        {"user", [](Config& c) { c.user = "other"; }},
        {"password", [](Config& c) { c.password = "other"; }},
        {"domain", [](Config& c) { c.domain = "HOME"; }},
        {"read only", [](Config& c) { c.readOnly = true; }},
        {"tls", [](Config& c) { c.useTls = false; }},
        {"self-signed", [](Config& c) { c.allowSelfSigned = false; }},
    };
    for (const auto& edit : edits) {
        Planner p;
        p.setFuseClient(true);
        p.update(webdav(), 0);
        ASSERT_EQ(p.due(kSettleMs).size(), 1u);
        p.mountDone(3, false, Error::Certificate, kSettleMs);
        ASSERT_EQ(p.error(3), Error::Certificate);
        Config c = webdav();
        edit.second(c);
        p.update(c, 1000);
        EXPECT_EQ(p.error(3), Error::None) << edit.first;
        EXPECT_EQ(p.nextDeadline(), 1000 + kSettleMs) << edit.first;
    }
}

TEST(SharePlanner, AConfigProblemIsFailedAndNotRetried) {
    Planner p;
    Config c = smb();
    c.kind = Kind::Webdav;
    p.update(c, 0);
    EXPECT_EQ(p.error(1), Error::Failed);
    EXPECT_TRUE(p.due(100000).empty());
    EXPECT_EQ(p.nextDeadline(), kNever);
    // Fixed: tried.
    p.update(smb(), 10);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.due(10 + kSettleMs).size(), 1u);
}

TEST(SharePlanner, AWebdavShareNeedsTheClient) {
    Planner p;
    EXPECT_FALSE(p.fuseClient());
    p.update(webdav(), 0);
    EXPECT_EQ(p.error(3), Error::Failed);
    EXPECT_TRUE(p.due(60000).empty());
    Planner q;
    q.setFuseClient(true);
    q.update(webdav(), 0);
    EXPECT_EQ(q.error(3), Error::None);
    const std::vector<ShareStep> steps = q.due(kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Dav");
    EXPECT_TRUE(steps[0].config.kind == Kind::Webdav);
}

TEST(SharePlanner, AClientThatEndsIsTakenDownAndTriedAgain) {
    Planner p;
    p.setFuseClient(true);
    p.update(webdav(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(3, true, Error::None, 1000);
    ASSERT_TRUE(p.mounted(3));
    // Another folder's client, or a slot that is not mounted there: nothing.
    p.lost(3, "/mnt/shares/Old", Error::Failed, 2000);
    p.lost(1, "/mnt/shares/Dav", Error::Failed, 2000);
    p.lost(9, "/mnt/shares/Dav", Error::Failed, 2000);
    EXPECT_TRUE(p.mounted(3));
    // Its own client crashed: the dead mount comes down, the reason shows, tried again after 5 s.
    p.lost(3, "/mnt/shares/Dav", Error::None, 2000);
    EXPECT_FALSE(p.mounted(3));
    EXPECT_EQ(p.error(3), Error::Failed);
    std::vector<ShareStep> steps = p.due(2000);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Dav");
    EXPECT_EQ(p.nextDeadline(), 2000 + 5000);
    steps = p.due(7000);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    // A second loss right after the next mount backs off further, though that mount succeeded.
    p.mountDone(3, true, Error::None, 7100);
    p.lost(3, "/mnt/shares/Dav", Error::Unreachable, 7200);
    EXPECT_EQ(p.error(3), Error::Unreachable);
    EXPECT_EQ(p.nextDeadline(), 0);   // the unmount first
    p.due(7200);
    EXPECT_EQ(p.nextDeadline(), 7200 + 10000);
    // Switched off while it waits: no retry, no error.
    Config off = webdav();
    off.enabled = false;
    p.update(off, 8000);
    EXPECT_EQ(p.error(3), Error::None);
    EXPECT_TRUE(p.due(100000).empty());
}

TEST(SharePlanner, TheNetworkGoesAndComesBack) {
    Planner p;
    Ms now = 0;
    p.update(smb(1), now);
    p.update(nfs(2), now);
    now += kSettleMs;
    ASSERT_EQ(p.due(now).size(), 2u);
    p.mountDone(1, true, Error::None, now);
    p.mountDone(2, false, Error::NotFound, now);
    p.setNetwork(false, now + 10);
    EXPECT_FALSE(p.networkUp());
    std::vector<ShareStep> steps = p.due(now + 10);
    ASSERT_EQ(steps.size(), 1u);   // the mounted one goes
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].slot, 1);
    EXPECT_EQ(p.error(1), Error::Unreachable);
    EXPECT_EQ(p.error(2), Error::Unreachable);
    EXPECT_EQ(p.nextDeadline(), kNever);   // nothing is tried while it is away
    EXPECT_TRUE(p.due(now + 60000).empty());
    p.setNetwork(true, now + 70000);
    EXPECT_EQ(p.error(1), Error::None);
    steps = p.due(now + 70000);
    EXPECT_EQ(steps.size(), 2u);
}

TEST(SharePlanner, SleepAndWake) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    p.sleep();
    std::vector<ShareStep> steps = p.due(kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(p.error(1), Error::None);   // a sleep is no error
    EXPECT_TRUE(p.due(1000000).empty());
    p.wake(2000000);
    steps = p.due(2000000);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    // An attempt cut short by a sleep is not a failure: the wake tries again at once.
    p.sleep();
    p.mountDone(1, false, Error::Unreachable, 2000001);
    EXPECT_EQ(p.error(1), Error::None);
    p.wake(2000002);
    EXPECT_EQ(p.due(2000002).size(), 1u);
}

TEST(SharePlanner, ChangesDuringAnAttempt) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    // Renamed while it connects: the mount it made is taken down, and the new name is mounted.
    Config renamed = smb();
    renamed.name = "Media";
    p.update(renamed, 600);
    p.mountDone(1, true, Error::None, 700);
    std::vector<ShareStep> steps = p.due(700);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    steps = p.due(700 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Media");
    // A failed attempt whose keys changed meanwhile is tried again with the new keys, uncounted.
    Config other = renamed;
    other.host = "192.168.1.11";
    p.update(other, 1300);
    p.mountDone(1, false, Error::Unreachable, 1400);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.nextDeadline(), 1400 + kSettleMs);
    // Switched off while it connects: a mount that then succeeds is taken down.
    steps = p.due(1400 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    Config off = other;
    off.enabled = false;
    p.update(off, 2000);
    p.mountDone(1, true, Error::None, 2100);
    steps = p.due(2100);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(p.error(1), Error::None);
}

// The server is corrected while the wrong one still answers: its files never stay under the new address.
TEST(SharePlanner, AServerEditedWhileItConnectsIsTheOneMounted) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    Config other = smb();
    other.host = "192.168.1.11";
    p.update(other, 600);
    p.mountDone(1, true, Error::None, 700);
    EXPECT_FALSE(p.mounted(1));
    std::vector<ShareStep> steps = p.due(700);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(p.nextDeadline(), 700 + kSettleMs);
    steps = p.due(700 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[0].config.host, "192.168.1.11");
    p.mountDone(1, true, Error::None, 1500);
    EXPECT_TRUE(p.mounted(1));
    EXPECT_TRUE(p.due(100000).empty());
}

// Each field of a connected share: the old server is let go at once, and the new keys are used once
// they have rested.
TEST(SharePlanner, AnEditOfAMountedShareIsUsedAtOnce) {
    const std::vector<std::function<void(Config&)>> edits = {
        [](Config& c) { c.host = "192.168.1.11"; },
        [](Config& c) { c.port = 4455; },
        [](Config& c) { c.path = "music"; },
        [](Config& c) { c.user = "guest"; },
        [](Config& c) { c.password = "new"; },
        [](Config& c) { c.domain = "HOME"; },
        [](Config& c) { c.name = "Media"; },
    };
    for (size_t i = 0; i < edits.size(); i++) {
        Planner p;
        p.update(smb(), 0);
        ASSERT_EQ(p.due(kSettleMs).size(), 1u) << i;
        p.mountDone(1, true, Error::None, kSettleMs);
        Config c = smb();
        edits[i](c);
        p.update(c, 2000);
        EXPECT_FALSE(p.mounted(1)) << i;
        EXPECT_EQ(p.error(1), Error::None) << i;   // "Connecting..."
        std::vector<ShareStep> steps = p.due(2000);
        ASSERT_EQ(steps.size(), 1u) << i;
        EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount) << i;
        EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS") << i;
        EXPECT_EQ(p.nextDeadline(), 2000 + kSettleMs) << i;
        steps = p.due(2000 + kSettleMs);
        ASSERT_EQ(steps.size(), 1u) << i;
        EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount) << i;
        EXPECT_EQ(steps[0].config.signature(), c.signature()) << i;
    }
}

// Nano saves key by key. The server is written well before the password: nothing is tried with the
// new server and the old password, however the session's reads fall between the writes.
TEST(SharePlanner, AnEditWrittenKeyByKeyConnectsOnce) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    Config c = smb();
    c.host = "192.168.1.11";
    p.update(c, 2000);
    ASSERT_EQ(p.due(2000).size(), 1u);   // the old mount goes
    EXPECT_TRUE(p.due(2400).empty());
    c.password = "new";
    p.update(c, 2400);
    EXPECT_TRUE(p.due(2000 + kSettleMs).empty());
    std::vector<ShareStep> steps = p.due(2400 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[0].config.host, "192.168.1.11");
    EXPECT_EQ(steps[0].config.password, "new");
    // A new sign-in the server refuses is reported as ever.
    p.mountDone(1, false, Error::SignIn, 3000);
    EXPECT_EQ(p.error(1), Error::SignIn);
}

TEST(SharePlanner, AnAttemptWithOldKeysIsTakenOnce) {
    Planner p;
    EXPECT_FALSE(p.takeOutdatedAttempt(1));   // none runs
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    EXPECT_FALSE(p.takeOutdatedAttempt(1));   // it has the slot's keys
    Config other = smb();
    other.host = "192.168.1.11";
    p.update(other, 600);
    EXPECT_TRUE(p.takeOutdatedAttempt(1));
    EXPECT_FALSE(p.takeOutdatedAttempt(1));
    EXPECT_TRUE(p.busy(1));                   // until it has ended
    EXPECT_TRUE(p.due(100000).empty());
    // Changed back meanwhile: still no failure of the share's.
    p.update(smb(), 700);
    p.mountDone(1, false, Error::Failed, 800);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.nextDeadline(), 800 + kSettleMs);
    // Switched off, the attempt is left to end by itself.
    ASSERT_EQ(p.due(800 + kSettleMs).size(), 1u);
    other.enabled = false;
    p.update(other, 1400);
    EXPECT_FALSE(p.takeOutdatedAttempt(1));
}

TEST(SharePlanner, AReadOnlyChangeMountsAgain) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    // Nano writes ro, then enabled 0 and 1; the session can see only ro change, enabled still 1.
    Config ro = smb();
    ro.readOnly = true;
    p.update(ro, 2000);
    EXPECT_FALSE(p.mounted(1));
    std::vector<ShareStep> steps = p.due(2000);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(p.nextDeadline(), 2000 + kSettleMs);
    steps = p.due(2000 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_TRUE(steps[0].config.readOnly);
    p.mountDone(1, true, Error::None, 3000);
    EXPECT_TRUE(p.mounted(1));
    // The same keys written again change nothing.
    p.update(ro, 4000);
    EXPECT_TRUE(p.mounted(1));
    EXPECT_TRUE(p.due(10000).empty());
    // Read Only changed while an attempt runs: the mount it made is taken down and made again.
    Config rw = smb();
    p.update(rw, 11000);
    ASSERT_EQ(p.due(11000).size(), 1u);              // the ro mount goes
    ASSERT_EQ(p.due(11000 + kSettleMs).size(), 1u);  // the rw attempt starts
    p.update(ro, 11600);
    p.mountDone(1, true, Error::None, 11700);
    EXPECT_FALSE(p.mounted(1));
    steps = p.due(11700);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    steps = p.due(11700 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_TRUE(steps[0].config.readOnly);
}

// Nano restarts a connected share for these switches too. Missed, "Use HTTPS" would read On while the
// password still goes out in the clear, and a certificate no longer trusted would go on being accepted.
TEST(SharePlanner, AnEncryptionChangeOfAWebdavShareMountsAgain) {
    const std::vector<std::function<void(Config&)>> edits = {
        [](Config& c) { c.useTls = false; },
        [](Config& c) { c.allowSelfSigned = false; },
    };
    for (size_t i = 0; i < edits.size(); i++) {
        Planner p;
        p.setFuseClient(true);
        p.update(webdav(), 0);
        ASSERT_EQ(p.due(kSettleMs).size(), 1u) << i;
        p.mountDone(3, true, Error::None, kSettleMs);
        Config c = webdav();
        edits[i](c);
        p.update(c, 2000);
        std::vector<ShareStep> steps = p.due(2000);
        ASSERT_EQ(steps.size(), 1u) << i;
        EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount) << i;
        steps = p.due(2000 + kSettleMs);
        ASSERT_EQ(steps.size(), 1u) << i;
        EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount) << i;
        EXPECT_EQ(steps[0].config.signature(), c.signature()) << i;
    }
    // The kernel's SMB client takes neither: a connected share is left alone.
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    Config c = smb();
    c.useTls = true;
    p.update(c, 2000);
    EXPECT_TRUE(p.mounted(1));
    EXPECT_TRUE(p.due(100000).empty());
}

TEST(SharePlanner, AMountedShareEditedIntoAProblemIsTakenDown) {
    Planner p;
    p.update(smb(), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    p.mountDone(1, true, Error::None, kSettleMs);
    Config noHost = smb();
    noHost.host.clear();
    p.update(noHost, 2000);
    EXPECT_FALSE(p.mounted(1));
    EXPECT_EQ(p.error(1), Error::Failed);
    ASSERT_EQ(p.due(2000).size(), 1u);   // the unmount
    p.sleep();
    p.wake(4000);
    EXPECT_TRUE(p.due(4000).empty());
    EXPECT_EQ(p.nextDeadline(), kNever);
    EXPECT_EQ(p.error(1), Error::Failed);   // not "Connecting..." for ever
    p.setNetwork(false, 5000);
    p.setNetwork(true, 6000);
    EXPECT_EQ(p.error(1), Error::Failed);
    p.update(smb(), 7000);   // fixed: tried
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.due(7000 + kSettleMs).size(), 1u);
}

// Two switched-on shares of one name would be one folder: one mount, never one over the other.
TEST(SharePlanner, TwoSharesOfOneNameAreOneMount) {
    Planner p;
    Config second = nfs(2);
    second.name = "NAS";
    p.update(smb(1), 0);
    p.update(second, 0);
    std::vector<ShareStep> steps = p.due(kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].slot, 1);
    EXPECT_EQ(p.error(1), Error::None);
    EXPECT_EQ(p.error(2), Error::Failed);
    EXPECT_TRUE(p.nameTaken(2));
    EXPECT_FALSE(p.nameTaken(1));
    p.mountDone(1, true, Error::None, 600);
    EXPECT_TRUE(p.due(100000).empty());
    EXPECT_EQ(p.nextDeadline(), kNever);
    // The one that waits is switched off: the mount, which is the other's, stays.
    Config off = second;
    off.enabled = false;
    p.update(off, 100000);
    EXPECT_TRUE(p.due(100000).empty());
    EXPECT_TRUE(p.mounted(1));
    EXPECT_EQ(p.error(2), Error::None);
    // Both on, and the mounted one is switched off: down first, then the other goes up in its place.
    p.update(second, 200000);
    Config firstOff = smb(1);
    firstOff.enabled = false;
    p.update(firstOff, 300000);
    EXPECT_EQ(p.error(2), Error::None);
    steps = p.due(300000);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_TRUE(steps[1].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[1].slot, 2);
    p.mountDone(2, true, Error::None, 300100);
    // The lower slot is switched on again: the higher one is there, and keeps the folder.
    p.update(smb(1), 400000);
    EXPECT_TRUE(p.due(500000).empty());
    EXPECT_TRUE(p.mounted(2));
    EXPECT_EQ(p.error(1), Error::Failed);
    // A new name frees it.
    Config renamed = smb(1);
    renamed.name = "Media";
    p.update(renamed, 600000);
    EXPECT_EQ(p.error(1), Error::None);
    steps = p.due(600000 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Media");
}

// A share renamed while it connects still has the old folder until its attempt ends: another share
// that takes the old name waits for it.
TEST(SharePlanner, AFolderIsFreeOnlyOnceItsAttemptEnded) {
    Planner p;
    p.update(smb(1), 0);
    ASSERT_EQ(p.due(kSettleMs).size(), 1u);
    Config renamed = smb(1);
    renamed.name = "Media";
    p.update(renamed, 600);
    Config second = nfs(2);
    second.name = "NAS";
    p.update(second, 600);
    EXPECT_TRUE(p.due(2000).empty());
    p.mountDone(1, true, Error::None, 3000);
    std::vector<ShareStep> steps = p.due(3000);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Unmount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(steps[1].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(steps[1].slot, 2);
    steps = p.due(3000 + kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/Media");
}

TEST(SharePlanner, MountsFromASessionBefore) {
    Planner p;
    p.update(smb(1), 0);
    p.stray("/mnt/shares/NAS");
    p.stray("/mnt/shares/Old");
    std::vector<ShareStep> steps = p.due(0);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(steps[1].mountPoint, "/mnt/shares/Old");
    for (const ShareStep& s : steps) EXPECT_TRUE(s.what == ShareStep::Do::Unmount);
    steps = p.due(kSettleMs);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_TRUE(steps[0].what == ShareStep::Do::Mount);
    EXPECT_EQ(steps[0].mountPoint, "/mnt/shares/NAS");
}

// ---- The module ----------------------------------------------------------------------------------

namespace {

// The session's side, faked as in module_host_test.cpp: a real store in a temporary directory and a
// clock the test moves.
class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec, ExitFn) override { return -1; }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string&) override {}
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo&) override { return Env(); }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 100000;
    std::vector<std::string> logs;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

class FakeShareIo : public ShareIo {
 public:
    struct Start {
        Config config;
        std::string mountPoint;
        DoneFn done;
        LostFn lost;
        pid_t pid;
    };

    bool prepareRoot(std::string* err) override {
        ++roots;
        if (!rootOk) *err = "no /mnt/shares";
        return rootOk;
    }
    std::string mountInfo() override { return info; }
    pid_t startMount(const Config& c, const std::string& mp, DoneFn done, LostFn lost) override {
        if (!canStart) return -1;
        starts.push_back(Start{c, mp, done, lost, nextPid});
        return nextPid++;
    }
    bool fuseClientAvailable() override { return fuse; }
    void fdReady(int fd, int id) override { ready.push_back(std::make_pair(fd, id)); }
    void stopClients() override { ++clientsStopped; }
    void cancel(pid_t pid) override { cancelled.push_back(pid); }
    bool unmount(const std::string& mp, std::string*) override {
        unmounts.push_back(mp);
        return true;
    }
    NetState network() override {
        ++netReads;
        return net;
    }

    bool rootOk = true;
    bool canStart = true;
    bool fuse = false;
    int clientsStopped = 0;
    std::vector<std::pair<int, int>> ready;
    int roots = 0;
    int netReads = 0;
    std::string info;
    NetState net = NetState::Up;
    std::vector<Start> starts;
    std::vector<pid_t> cancelled;
    std::vector<std::string> unmounts;
    pid_t nextPid = 700;
};

class SharesModuleTest : public testing::Test {
 protected:
    void SetUp() override {}
    void TearDown() override {
        if (host) host->stop();
    }

    void start() {
        auto fake = std::unique_ptr<FakeShareIo>(new FakeShareIo());
        fake->info = info;
        fake->fuse = fuse;
        io = fake.get();
        std::vector<std::unique_ptr<Module>> mods;
        mods.emplace_back(new SharesModule(std::move(fake)));
        module = static_cast<SharesModule*>(mods.back().get());
        host.reset(new ModuleHost(std::move(mods)));
        host->start(services);
    }
    void setSlot(int slot, const std::map<std::string, std::string>& fields) {
        for (const auto& f : fields) services.store().set(slotKey(slot, f.first.c_str()), f.second);
    }
    void enableNas() {
        setSlot(1, {{"name", "NAS"}, {"type", "smb"}, {"host", "192.168.1.10"}, {"path", "media"},
                    {"user", "kris"}, {"pass", hex("pw")}, {"enabled", "1"}});
    }
    // Moves the clock and runs the module's timers.
    void advance(Ms ms) {
        services.clock += ms;
        host->tick();
    }
    std::string errorOf(int slot) { return services.store().get(errorStoreKey(slot)); }

    void enableDav() {
        setSlot(3, {{"name", "Dav"}, {"type", "webdav"}, {"host", "nas"}, {"port", "5006"}, {"path", "dav"},
                    {"user", "kris"}, {"pass", hex("pw")}, {"tls", "1"}, {"enabled", "1"}});
    }

    FakeServices services;
    std::string info;
    bool fuse = false;
    FakeShareIo* io = nullptr;
    SharesModule* module = nullptr;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

TEST_F(SharesModuleTest, DeclaresItsKeysAndSleepSteps) {
    start();
    EXPECT_EQ(host->names(), (std::vector<std::string>{"Shares"}));
    EXPECT_TRUE(host->watchesPersistKeys());
    int pre = 0;
    int post = 0;
    for (const ModuleStep& s : host->sleepSteps()) {
        if (s.phase == SleepPhase::PreSuspend) {
            ++pre;
            EXPECT_LT(s.rank, sleeprank::kWifi);
        } else {
            ++post;
            EXPECT_GT(s.rank, sleeprank::kWakeWifi);
        }
    }
    EXPECT_EQ(pre, 1);
    EXPECT_EQ(post, 1);
    // No share switched on: no timer, no network reads.
    EXPECT_EQ(host->nextDeadline(), kNever);
    EXPECT_EQ(io->netReads, 0);
}

TEST_F(SharesModuleTest, MountsAnEnabledShareAndReportsItsErrors) {
    start();
    enableNas();
    host->persistChanged();
    EXPECT_EQ(io->netReads, 1);   // the first share switched on: the network is watched
    EXPECT_TRUE(io->starts.empty());
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_EQ(io->roots, 1);
    EXPECT_EQ(io->starts[0].mountPoint, "/mnt/shares/NAS");
    EXPECT_EQ(io->starts[0].config.password, "pw");
    EXPECT_EQ(io->starts[0].config.user, "kris");
    // Refused: Nano's list shows "Sign-in refused".
    io->starts[0].done(false, Error::SignIn);
    EXPECT_EQ(errorOf(1), "signin");
    EXPECT_TRUE(module->planner().error(1) == Error::SignIn);
    advance(4000);
    EXPECT_EQ(io->starts.size(), 1u);
    advance(1000);   // 5 s after the failure
    ASSERT_EQ(io->starts.size(), 2u);
    io->starts[1].done(true, Error::None);
    EXPECT_EQ(errorOf(1), "");
    EXPECT_TRUE(module->planner().mounted(1));
    // Switched off: taken down.
    services.store().set(slotKey(1, "enabled"), "0");
    host->persistChanged();
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/NAS"}));
    EXPECT_EQ(errorOf(1), "");
}

TEST_F(SharesModuleTest, AReadOnlyRestartReadAsOneChangeMountsAgain) {
    start();
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_FALSE(io->starts[0].config.readOnly);
    io->starts[0].done(true, Error::None);
    // Nano's Read Only toggle on a mounted share: ro, then enabled 0 and 1, all before the session
    // reads the persist file once.
    setSlot(1, {{"ro", "1"}});
    setSlot(1, {{"enabled", "0"}});
    setSlot(1, {{"enabled", "1"}});
    host->persistChanged();
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/NAS"}));
    EXPECT_EQ(io->starts.size(), 1u);
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 2u);
    EXPECT_TRUE(io->starts[1].config.readOnly);
    EXPECT_EQ(io->starts[1].mountPoint, "/mnt/shares/NAS");
}

// Nano's edit of a connected share: enabled 0, the keys, enabled 1.
TEST_F(SharesModuleTest, AnEditOfAConnectedShareConnectsToTheNewServer) {
    start();
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    io->starts[0].done(true, Error::None);
    // Read in the middle of the edit: the share is off, and nothing connects with half of it.
    setSlot(1, {{"enabled", "0"}, {"host", "192.168.1.11"}});
    host->persistChanged();
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/NAS"}));
    advance(5000);
    EXPECT_EQ(io->starts.size(), 1u);
    setSlot(1, {{"pass", hex("newpw")}});
    setSlot(1, {{"enabled", "1"}});
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 2u);
    EXPECT_EQ(io->starts[1].config.host, "192.168.1.11");
    EXPECT_EQ(io->starts[1].config.password, "newpw");
    // The new server refuses it: the usual error, and no password in the log.
    io->starts[1].done(false, Error::SignIn);
    EXPECT_EQ(errorOf(1), "signin");
    EXPECT_FALSE(services.logged("newpw"));
    EXPECT_FALSE(services.logged(hex("newpw")));
    EXPECT_EQ(io->unmounts.size(), 1u);
}

// The address is corrected while the wrong one is still being tried, which can take over a minute.
TEST_F(SharesModuleTest, AnEditEndsTheAttemptWithTheOldKeys) {
    start();
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    setSlot(1, {{"host", "192.168.1.11"}, {"user", "guest"}});
    host->persistChanged();
    EXPECT_EQ(io->cancelled, (std::vector<pid_t>{700}));   // once, for both keys
    advance(5000);
    EXPECT_EQ(io->starts.size(), 1u);   // not before the old attempt is gone
    io->starts[0].done(false, Error::Failed);
    EXPECT_EQ(errorOf(1), "");
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 2u);
    EXPECT_EQ(io->starts[1].config.host, "192.168.1.11");
    EXPECT_EQ(io->starts[1].config.user, "guest");
    io->starts[1].done(true, Error::None);
    EXPECT_TRUE(module->planner().mounted(1));
}

TEST_F(SharesModuleTest, AnAttemptThatNeverEndsIsGivenUp) {
    start();
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    advance(SharesModule::kAttemptTimeoutMs);
    EXPECT_EQ(io->cancelled, (std::vector<pid_t>{700}));
    EXPECT_EQ(errorOf(1), "unreachable");
    // Its late end changes nothing.
    io->starts[0].done(true, Error::None);
    EXPECT_FALSE(module->planner().mounted(1));
    advance(5000);
    ASSERT_EQ(io->starts.size(), 2u);
    // Nor when it comes while the next attempt runs (a child the kernel was slow to end).
    io->starts[0].done(true, Error::None);
    EXPECT_FALSE(module->planner().mounted(1));
    EXPECT_TRUE(module->planner().busy(1));
    io->starts[1].done(true, Error::None);
    EXPECT_TRUE(module->planner().mounted(1));
}

TEST_F(SharesModuleTest, AMountThatCannotStartIsTriedAgain) {
    start();
    io->canStart = false;
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    EXPECT_EQ(errorOf(1), "failed");
    EXPECT_TRUE(services.logged("cannot start the mount"));
    io->canStart = true;
    advance(5000);
    ASSERT_EQ(io->starts.size(), 1u);
    io->starts[0].done(true, Error::None);
    EXPECT_EQ(errorOf(1), "");
}

TEST_F(SharesModuleTest, TwoSharesOfOneName) {
    start();
    enableNas();
    setSlot(2, {{"name", "NAS"}, {"type", "nfs"}, {"host", "nas"}, {"path", "/e"}, {"enabled", "1"}});
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_EQ(io->starts[0].config.slot, 1);
    io->starts[0].done(true, Error::None);
    EXPECT_EQ(errorOf(1), "");
    EXPECT_EQ(errorOf(2), "failed");
    EXPECT_TRUE(services.logged("share 2 not mounted: another share has its name"));
    // The second is switched off: the first's mount is not touched.
    services.store().set(slotKey(2, "enabled"), "0");
    host->persistChanged();
    EXPECT_TRUE(io->unmounts.empty());
    EXPECT_TRUE(module->planner().mounted(1));
    EXPECT_EQ(errorOf(2), "");
}

TEST_F(SharesModuleTest, NoRootNoMount) {
    start();
    io->rootOk = false;
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    EXPECT_TRUE(io->starts.empty());
    EXPECT_EQ(errorOf(1), "failed");
    EXPECT_TRUE(services.logged("no /mnt/shares"));
}

TEST_F(SharesModuleTest, TheNetworkAndSleep) {
    start();
    enableNas();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    io->starts[0].done(true, Error::None);
    // Wi-Fi lost: down at the next read, unreachable.
    io->net = NetState::Down;
    advance(SharesModule::kNetPollMs);
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/NAS"}));
    EXPECT_EQ(errorOf(1), "unreachable");
    advance(60000);
    EXPECT_EQ(io->starts.size(), 1u);
    // Back: mounted again.
    io->net = NetState::Up;
    advance(SharesModule::kNetPollMs);
    ASSERT_EQ(io->starts.size(), 2u);
    EXPECT_EQ(errorOf(1), "");
    io->starts[1].done(true, Error::None);
    // Sleep: down before Wi-Fi stops; up after the wake.
    for (const ModuleStep& s : host->sleepSteps()) {
        if (s.phase == SleepPhase::PreSuspend) host->runSleepStep(s.hook);
    }
    EXPECT_EQ(io->unmounts.size(), 2u);
    EXPECT_FALSE(module->planner().mounted(1));
    for (const ModuleStep& s : host->sleepSteps()) {
        if (s.phase == SleepPhase::PostWake) host->runSleepStep(s.hook);
    }
    EXPECT_EQ(io->starts.size(), 3u);
}

// The mount at the share's own folder is the server the share had before it was edited.
TEST_F(SharesModuleTest, MountsFromASessionBeforeAreMountedAgain) {
    info = "22 1 179:3 / / ro - erofs /dev/root ro\n"
           "60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n"
           "61 60 0:51 / /mnt/shares/NAS rw - cifs //192.168.1.9/media rw\n"
           "62 60 0:52 / /mnt/shares/Old rw - cifs //x/y rw\n";
    enableNas();
    start();
    EXPECT_FALSE(module->planner().mounted(1));
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/NAS", "/mnt/shares/Old"}));
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_EQ(io->starts[0].config.host, "192.168.1.10");
    EXPECT_EQ(io->starts[0].mountPoint, "/mnt/shares/NAS");
}

TEST_F(SharesModuleTest, StaleErrorsAreClearedAtStartAndAWebdavShareFails) {
    services.store().set(errorStoreKey(3), "signin");
    setSlot(2, {{"name", "Dav"}, {"type", "webdav"}, {"host", "nas"}, {"enabled", "1"}});
    start();
    EXPECT_EQ(errorOf(3), "");
    EXPECT_EQ(errorOf(2), "failed");   // WebDAV needs thimsy-sharefs (WEBDAV)
    advance(60000);
    EXPECT_TRUE(io->starts.empty());
    EXPECT_TRUE(services.logged("thimsy-sharefs"));
}

TEST_F(SharesModuleTest, AWebdavShareGoesToTheClientAndALossMountsItAgain) {
    fuse = true;
    start();
    EXPECT_TRUE(module->planner().fuseClient());
    EXPECT_TRUE(services.logged("WebDAV and FTP shares: thimsy-sharefs"));
    enableDav();
    host->persistChanged();
    advance(kSettleMs);
    ASSERT_EQ(io->starts.size(), 1u);
    EXPECT_TRUE(io->starts[0].config.kind == Kind::Webdav);
    EXPECT_TRUE(io->starts[0].config.useTls);
    EXPECT_EQ(io->starts[0].config.password, "pw");
    EXPECT_EQ(io->starts[0].mountPoint, "/mnt/shares/Dav");
    ASSERT_TRUE(static_cast<bool>(io->starts[0].lost));
    // Its status pipe goes to the ShareIo.
    host->fdReady(-1);   // a descriptor nobody watches: nothing
    EXPECT_TRUE(io->ready.empty());
    io->starts[0].done(true, Error::None);
    EXPECT_TRUE(module->planner().mounted(3));
    EXPECT_EQ(errorOf(3), "");
    // The client crashed: the dead mount comes down and the share is mounted again after 5 s.
    io->starts[0].lost("/mnt/shares/Dav", Error::None);
    EXPECT_EQ(io->unmounts, (std::vector<std::string>{"/mnt/shares/Dav"}));
    EXPECT_EQ(errorOf(3), "failed");
    EXPECT_TRUE(services.logged("thimsy-sharefs serving /mnt/shares/Dav ended"));
    advance(4999);
    EXPECT_EQ(io->starts.size(), 1u);
    advance(1);
    ASSERT_EQ(io->starts.size(), 2u);
    io->starts[1].done(true, Error::None);
    EXPECT_EQ(errorOf(3), "");
    // The session stops: the clients are stopped too.
    host->stop();
    EXPECT_EQ(io->clientsStopped, 1);
    host.reset();
}

TEST_F(SharesModuleTest, AnFtpShareWithoutTheClientFails) {
    setSlot(4, {{"name", "Ftp"}, {"type", "ftp"}, {"host", "nas"}, {"enabled", "1"}});
    start();
    EXPECT_TRUE(services.logged("not on this image"));
    EXPECT_EQ(errorOf(4), "failed");
    advance(60000);
    EXPECT_TRUE(io->starts.empty());
}

// ---- The device's ShareIo ------------------------------------------------------------------------

namespace {

// Runs a function with the Context a module gets, for the real ShareIo.
class ContextProbe : public Module {
 public:
    explicit ContextProbe(std::function<void(Context&)> fn) : fn_(std::move(fn)) {}
    const char* name() const override { return "ContextProbe"; }
    bool start(Context& ctx) override {
        fn_(ctx);
        return true;
    }

 private:
    std::function<void(Context&)> fn_;
};

void withContext(Services& services, std::function<void(Context&)> fn) {
    std::vector<std::unique_ptr<Module>> mods;
    mods.emplace_back(new ContextProbe(std::move(fn)));
    ModuleHost host(std::move(mods));
    host.start(services);
    host.stop();
}

// A device's: real mounts, this computer's own paths. Only ever used inside ownNamespace().
class DeviceServices : public FakeServices {
 public:
    const Sysfs& sysfs() const override { return device_; }
    bool fakeHw() const override { return false; }

 private:
    Sysfs device_;
};

bool makeFile(const std::string& path, const std::string& text) {
    for (size_t i = path.find('/', 1); i != std::string::npos; i = path.find('/', i + 1)) {
        if (mkdir(path.substr(0, i).c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    const bool ok = fputs(text.c_str(), f) >= 0;
    return fclose(f) == 0 && ok;
}

unsigned modeOf(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 ? static_cast<unsigned>(st.st_mode & 07777) : 0u;
}

bool putText(const char* path, const std::string& text) {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    close(fd);
    return ok;
}

// In a forked child: root of its own user and mount namespace, in which /mnt is an empty tmpfs with
// the image's empty /mnt/shares. Nothing mounted here is seen outside it, and it ends with the child.
bool ownNamespace() {
    const std::string uid = std::to_string(geteuid());
    const std::string gid = std::to_string(getegid());
    if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0) return false;
    if (!putText("/proc/self/setgroups", "deny") || !putText("/proc/self/uid_map", "0 " + uid + " 1") ||
        !putText("/proc/self/gid_map", "0 " + gid + " 1")) {
        return false;
    }
    unsigned long priv = MS_REC;
    priv |= MS_PRIVATE;
    if (mount(nullptr, "/", nullptr, priv, nullptr) != 0) return false;
    if (mount("thimsy-test", "/mnt", "tmpfs", 0, "mode=0755,size=1m") != 0) return false;
    return mkdir("/mnt/shares", 0755) == 0;
}

// The mount table's line for a mount point, "" for none; *count: how many there are.
std::string mountLine(const std::string& info, const std::string& mp, int* count) {
    std::string found;
    *count = 0;
    size_t pos = 0;
    while (pos < info.size()) {
        size_t eol = info.find('\n', pos);
        if (eol == std::string::npos) eol = info.size();
        const std::string line = info.substr(pos, eol - pos);
        if (line.find(" " + mp + " ") != std::string::npos) {
            found = line;
            ++*count;
        }
        pos = eol + 1;
    }
    return found;
}

constexpr int kNoNamespace = 77;

// 0, or the number of the check that failed.
int checkTheSharesRoot(ShareIo& io) {
    const std::string nas = std::string(kSharesRoot) + "/NAS";
    std::string err;
    int count = 0;
    if (!io.prepareRoot(&err)) return 1;
    const std::string root = mountLine(io.mountInfo(), kSharesRoot, &count);
    if (count != 1 || root.find("nosuid,nodev,noexec") == std::string::npos) return 2;
    if (root.find(" shared:") == std::string::npos) return 3;   // Nano's namespace would see no share
    if (!io.prepareRoot(&err)) return 4;
    mountLine(io.mountInfo(), kSharesRoot, &count);
    if (count != 1) return 5;   // never a second one over the shares mounted under the first
    // A share with a file open, and a mount beside the shares that is not ours.
    if (mkdir(nas.c_str(), 0755) != 0 || mount("a", nas.c_str(), "tmpfs", 0, nullptr) != 0) return 6;
    if (mkdir("/mnt/card", 0755) != 0 || mount("b", "/mnt/card", "tmpfs", 0, nullptr) != 0) return 7;
    if (!makeFile(nas + "/save", "data")) return 8;
    const int fd = open((nas + "/save").c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 9;
    if (!io.unmount(nas, &err)) return 10;
    if (access(nas.c_str(), F_OK) == 0 || mountInfoHas(io.mountInfo(), nas)) return 11;
    char buf[8];
    if (read(fd, buf, sizeof buf) != 4) return 12;   // what has a file open keeps it
    close(fd);
    // Nothing there any more, and a folder that is no mount: both are what was asked for.
    if (!io.unmount(nas, &err)) return 13;
    if (mkdir(nas.c_str(), 0755) != 0 || !io.unmount(nas, &err) || access(nas.c_str(), F_OK) == 0) return 14;
    if (!mountInfoHas(io.mountInfo(), "/mnt/card") || !mountInfoHas(io.mountInfo(), kSharesRoot)) return 15;
    // Two mounts on one folder: the first must not show again once the share is off.
    if (mkdir(nas.c_str(), 0755) != 0) return 16;
    for (const char* source : {"old", "new"}) {
        if (mount(source, nas.c_str(), "tmpfs", 0, nullptr) != 0) return 17;
    }
    if (!io.unmount(nas, &err)) return 18;
    if (access(nas.c_str(), F_OK) == 0 || mountInfoHas(io.mountInfo(), nas)) return 19;
    return 0;
}

}  // namespace

// Root makes a client's spool and gives it to nano (CU-WEBDAV-12). Here the user is the test's own.
TEST(ShareSystemIo, TheSpoolFolderIsPrivateAndNoLinkIsFollowed) {
    const std::string dir = tempDir();
    const uid_t uid = geteuid();
    const gid_t gid = getegid();
    char real[4096];
    ASSERT_TRUE(realpath(dir.c_str(), real) != nullptr);   // the temporary folder may be behind a link
    const std::string top = real;
    std::string err;
    const std::string spool = top + "/.cache/thimsy-sharefs/3";
    EXPECT_TRUE(makePrivateDir(spool, uid, gid, &err)) << err;
    EXPECT_EQ(modeOf(spool), 0700u);
    ASSERT_EQ(chmod(spool.c_str(), 0777), 0);
    EXPECT_TRUE(makePrivateDir(spool, uid, gid, &err)) << err;   // one left open is closed again
    EXPECT_EQ(modeOf(spool), 0700u);

    // A link planted as the folder, or on the way to it.
    const std::string victim = top + "/victim";
    ASSERT_EQ(mkdir(victim.c_str(), 0755), 0);
    ASSERT_EQ(chmod(victim.c_str(), 0755), 0);
    ASSERT_EQ(symlink(victim.c_str(), (top + "/.cache/thimsy-sharefs/4").c_str()), 0);
    EXPECT_FALSE(makePrivateDir(top + "/.cache/thimsy-sharefs/4", uid, gid, &err));
    EXPECT_NE(err.find("is a link"), std::string::npos) << err;
    ASSERT_EQ(symlink(victim.c_str(), (top + "/linked").c_str()), 0);
    EXPECT_FALSE(makePrivateDir(top + "/linked/3", uid, gid, &err));
    EXPECT_NE(err.find("is a link"), std::string::npos) << err;
    EXPECT_NE(access((victim + "/3").c_str(), F_OK), 0);
    EXPECT_EQ(modeOf(victim), 0755u);
    // A file in the way, a way out, a path that is not absolute.
    ASSERT_TRUE(makeFile(top + "/file", "x"));
    EXPECT_FALSE(makePrivateDir(top + "/file", uid, gid, &err));
    EXPECT_FALSE(makePrivateDir(top + "/.cache/../out", uid, gid, &err));
    EXPECT_NE(access((top + "/out").c_str(), F_OK), 0);
    EXPECT_FALSE(makePrivateDir("spool", uid, gid, &err));
    removeTree(top);
}

TEST(ShareSystemIo, TheNetworkFromItsFiles) {
    FakeServices services;
    const std::string root = services.sysfs().root();
    withContext(services, [&root](Context& ctx) {
        std::unique_ptr<ShareIo> io = makeShareIo(ctx);
        EXPECT_TRUE(io->network() == NetState::Unknown);
        EXPECT_TRUE(makeFile(root + "/proc/net/route",
                             "Iface\tDestination\tGateway \tFlags\n"
                             "wlan0\t00000000\t0101A8C0\t0003\n"));
        EXPECT_TRUE(makeFile(root + "/sys/class/net/wlan0/operstate", "up\n"));
        EXPECT_TRUE(io->network() == NetState::Up);
        EXPECT_TRUE(makeFile(root + "/sys/class/net/wlan0/operstate", "down\n"));
        EXPECT_TRUE(io->network() == NetState::Down);
        // IPv6 alone, through another interface.
        EXPECT_TRUE(makeFile(root + "/proc/net/if_inet6",
                             "20010db8000000000000000000000001 03 40 00 00    eth0\n"));
        EXPECT_TRUE(io->network() == NetState::Up);
    });
}

// Wi-Fi went away under a mounted SMB share: the unmount's goodbye to the server lasts minutes. The mount
// is off the folder at once, and the session goes on while the child still waits.
TEST(ShareSystemIo, AnUnmountDoesNotWaitForAServerThatHasGone) {
    const std::string dir = tempDir();
    const std::string mounted = dir + "/mounted";
    const std::string answered = dir + "/answered";
    ASSERT_TRUE(makeFile(mounted, "x"));
    int held[2] = {-1, -1};
    ASSERT_EQ(pipe2(held, O_CLOEXEC), 0);
    std::string err;
    const bool ok = detachAside(
        [&mounted] { return access(mounted.c_str(), F_OK) == 0 ? 1 : 0; },
        [&mounted, &answered, &held] {
            // It lives on for minutes: it must not keep a client's descriptors open.
            if (fcntl(held[1], F_GETFD) != -1) return EBUSY;
            unlink(mounted.c_str());
            for (int i = 0; i < 1000 && access(answered.c_str(), F_OK) != 0; i++) poll(nullptr, 0, 20);
            return 0;
        },
        &err);
    EXPECT_TRUE(ok) << err;
    EXPECT_EQ(waitpid(-1, nullptr, WNOHANG), 0) << "the child has ended: the unmount waited for it";
    EXPECT_TRUE(makeFile(answered, "x"));
    EXPECT_GT(waitpid(-1, nullptr, 0), 0);
    close(held[0]);
    close(held[1]);
    removeTree(dir);
}

TEST(ShareSystemIo, AnUnmountTheKernelRefusesSaysWhy) {
    std::string err;
    EXPECT_FALSE(detachAside([] { return 1; }, [] { return EPERM; }, &err));
    EXPECT_EQ(err, strerror(EPERM));
    // Nothing mounted: nothing to do, and no child for it.
    EXPECT_TRUE(detachAside([] { return 0; }, [] { return EPERM; }, &err));
    EXPECT_EQ(waitpid(-1, nullptr, WNOHANG), -1);
}

// A name with two addresses, of which the first is another network's or an old one.
TEST(ShareSystemIo, TheServersAddressThatAnswersIsTaken) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    ASSERT_GE(fd, 0);
    struct sockaddr_in at;
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof at;
    ASSERT_EQ(bind(fd, reinterpret_cast<const struct sockaddr*>(&at), sizeof at), 0);
    ASSERT_EQ(listen(fd, 4), 0);
    ASSERT_EQ(getsockname(fd, reinterpret_cast<struct sockaddr*>(&at), &len), 0);
    const int port = ntohs(at.sin_port);
    // 127.0.0.2 is this computer too, but the server listens on 127.0.0.1 alone.
    EXPECT_EQ(firstAnswering({"127.0.0.2", "127.0.0.1"}, port, 2000), "127.0.0.1");
    EXPECT_EQ(firstAnswering({"::1", "127.0.0.1"}, port, 2000), "127.0.0.1");
    EXPECT_EQ(firstAnswering({"127.0.0.1", "127.0.0.2"}, port, 2000), "127.0.0.1");
    close(fd);
    // None answers: the first, whose mount then gives the error to show.
    EXPECT_EQ(firstAnswering({"127.0.0.2", "127.0.0.1"}, port, 2000), "127.0.0.2");
    EXPECT_EQ(firstAnswering({"192.0.2.1"}, port, 2000), "192.0.2.1");
    EXPECT_EQ(firstAnswering({}, port, 2000), "");
}

// The device's own mounts, made by the kernel in a namespace of the test's own.
TEST(ShareSystemIo, TheSharesRootAndTheLazyUnmount) {
    DeviceServices services;
    const pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        if (!ownNamespace()) _exit(kNoNamespace);
        int failed = 99;
        withContext(services, [&failed](Context& ctx) { failed = checkTheSharesRoot(*makeShareIo(ctx)); });
        _exit(failed);
    }
    int st = 0;
    ASSERT_EQ(waitpid(pid, &st, 0), pid);
    ASSERT_TRUE(WIFEXITED(st));
    if (WEXITSTATUS(st) == kNoNamespace) {
        const char* need = getenv("THIMSY_NEED_USERNS");
        if (need != nullptr && strcmp(need, "1") == 0) FAIL() << "THIMSY_NEED_USERNS=1, but no user namespace to mount in";
        GTEST_SKIP() << "no user namespace to mount in: the kernel or AppArmor refuses them to this user";
    }
    EXPECT_EQ(WEXITSTATUS(st), 0) << "the number of the check in checkTheSharesRoot";
}
